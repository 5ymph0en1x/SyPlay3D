#pragma once
#include "apps/grid_archive.h"
#include "apps/motion_archive.h"
#include "apps/grid_assist.h"
#include "bridge/probe_channel.h"
#include "bridge/surface_channel.h"
#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
#include <vector>

namespace sj3d {
// Never write from the game's Present hook. Only the engine main thread
// touches its journal. The worker releases the shared slot before any I/O.
class GridDiagnostics {
    ProbeChannel channel_;
    std::mutex lock_;
    std::vector<std::string> pending_;
    unsigned dropped_=0;
    std::atomic<bool> failed_=false;
    std::jthread worker_;

    void post(std::string line) {
        std::lock_guard guard(lock_);
        if(pending_.size()<256) pending_.push_back(std::move(line));
        else ++dropped_;
    }
    void run(std::stop_token stop,const std::filesystem::path& folder,LONG64 id,uint32_t generation) {
        SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
        auto grid=std::make_unique<ProbeGrid>();
        GridArchive archive;
        GridAssist assist;
        MotionChannel channel;
        BubbleChannel bubbles;
        bubbles.create(BubbleChannel::key(id,generation));
        std::unique_ptr<MotionArchive> motion;
        std::unique_ptr<MotionGrid> frame;
        uint64_t missing=0;
        bool recording=false;
        const auto gap=[&]{
            archive.gap(); assist.gap();
            bubbles.gap_if_unchanged(generation,bubbles.writer_cursor());
        };
        if(!folder.empty()) {
            if(archive.open(folder)) {
                post("Depth grid: recording "+folder.filename().string()+" limit 48");
                recording=true;
            }
            else post("Depth grid: cannot create new session, saving disabled");
        }
        uint64_t processed=0,invalid=0,lost=0,epoch=0,last=0;
        const auto receive=[&](const ProbeGrid& g){
            const auto& t=g.tag;
            if(t.epoch!=epoch) gap();
            epoch=t.epoch;
            if(t.valid() && t.picture>last) {
                const auto c=compare_grid(g);
                if(c.matches(t)) {
                    last=t.picture;
                    ++processed;
                    post(grid_report(t,c));
                    const SpatialChecks checks(g,c);
                    post(relative_report(g,c,checks.outside));
                    post(checks.report(t));
                    if(checks.both && !checks.consistent) assist.gap();
                    const auto result=assist.observe(t,checks.both && checks.consistent,checks.strict,checks.quiet);
                    if(bubbles.send(t,result.anchor,result.strict,result.paced,checks.quiet))
                        post("Depth bubble: candidate "+std::to_string(t.picture)+" anchor "+std::to_string(result.anchor));
                    post(result.report(t));
                    archive.observe(g,[&](std::string line){post(std::move(line));});
                    return;
                }
            }
            gap();
            ++invalid;
            post("Depth contrast: rejected identity or centre mismatch, picture "+std::to_string(t.picture));
        };
        uint64_t retry=0;
        for(;;) {
            const bool final=stop.stop_requested();
            // The survey opens before the signal shaders finish compiling.
            // A late tap must not cost us the entire diagnostic session.
            if(recording && !motion && GetTickCount64()>=retry) {
                if(channel.attach(id,generation)) {
                    motion=std::make_unique<MotionArchive>(folder);
                    frame=std::make_unique<MotionGrid>();
                    post("Depth motion: recording consecutive originals, limit "+std::to_string(MotionArchive::limit));
                } else retry=GetTickCount64()+250;
            }
            if(motion && !motion->failed() && motion->saved()<MotionArchive::limit) {
                missing+=channel.drain(*frame,[&](const MotionGrid& g){motion->observe(g);},[&]{motion->gap();});
                if(motion->failed() || motion->saved()==MotionArchive::limit)channel.close();
            }
            const auto missed=channel_.drain(*grid,receive,gap);
            if(missed) {
                lost+=missed;
                post("Depth contrast: "+std::to_string(missed)+" grids missed");
            }
            if(final) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        bubbles.gap_if_unchanged(generation,bubbles.writer_cursor());
        if(motion) {
            motion->gap();
            post("Depth motion: saved "+std::to_string(motion->saved())+", missed "+std::to_string(missing)+
                 (motion->failed()?", write failed":""));
        } else if(recording)post("Depth motion: channel unavailable");
        post("Depth contrast: checked "+std::to_string(processed)+", invalid "+std::to_string(invalid)+
             ", missed "+std::to_string(lost)+", saved "+std::to_string(archive.saved()));
    }
public:
    ~GridDiagnostics() { close(); }
    bool running() const { return worker_.joinable(); }
    bool start(LONG64 id,uint32_t generation,const std::filesystem::path& root) {
        if(running() || !channel_.attach(id,generation)) return false;
        try {
            std::filesystem::path folder;
            if(!root.empty()) folder=root/("session-"+std::to_string(id)+"-"+std::to_string(generation)+
                "-"+std::to_string(GetTickCount64()));
            worker_=std::jthread([this,folder,id,generation](std::stop_token stop){
                try { run(stop,folder,id,generation); }
                catch(...) { channel_.close(); failed_=true; }
            });
            return true;
        } catch(...) {
            channel_.close();
            failed_=true;
            return false;
        }
    }
    void close() {
        if(running()) {
            worker_.request_stop();
            worker_.join();
        }
        channel_.close();
    }
    template<class Emit>
    void flush(Emit emit) {
        std::vector<std::string> batch;
        unsigned dropped=0;
        {
            std::lock_guard guard(lock_);
            pending_.swap(batch);
            dropped=dropped_;
            dropped_=0;
        }
        for(const auto& line:batch) emit(line);
        if(dropped) emit("Depth contrast: "+std::to_string(dropped)+" journal lines missed");
        if(failed_.exchange(false)) emit("Depth contrast: worker unavailable");
    }
};
} // namespace sj3d
