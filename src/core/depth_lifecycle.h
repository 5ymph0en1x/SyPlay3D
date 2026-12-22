#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>
#include "core/depth_geometry.h"

namespace sj3d {

// Wire format. Device-local counters only. A surface lives from init_resource
// to destroy_resource. A survey token may change within that lifetime.
struct DepthSurface {
    uint64_t id=0,born=0,token=0,vertices=0;
    uint64_t clear=0,write=0,copy=0,alias=0,last=0,stamp=0;
    uint32_t width=0,height=0,samples=0,format=0,draws=0,indirect=0;
    uint32_t clears=0,discards=0,partials=0,lost_draws=0,cut_draws=0,writer=0,tail=0,mask=0;
    float clear_value=-1;
    DepthSite site{},cut_site{};
    bool cut=false,early=false,armed=false,mixed=false,primary=false,lost=false,uncertain=false,reversed=false;
    char reason[40]{}; // static refusal text, never an address or a game string
};

enum class DepthDelivery : uint32_t {
    Depth, Flat, Private, MissingCopy, NoRoute, Hold, Uncertain, Busy, Settling, Idle, Failed,
    Destroy, NoDraw, Reset, Tracking, Colour
};
struct DepthFrame {
    uint32_t generation=0,present=0,candidates=0,options=0,skipped=0,unknown=0,count=0;
    uint64_t picture=0,tick=0,output=0,selected=0,probe=0,stamp=0;
    uint64_t verified=0,mismatches=0,failed_picture=0,feedback=0;
    GeometryState state{};
    DepthDelivery delivery{};
    std::array<DepthSurface,4> surfaces{};
};

inline const char* delivery_name(DepthDelivery d) {
    switch (d) {
    case DepthDelivery::Depth: return "depth";
    case DepthDelivery::Tracking: return "tracking";
    case DepthDelivery::Colour: return "relay-colour";
    case DepthDelivery::Flat: return "flat";
    case DepthDelivery::Private: return "private-probe";
    case DepthDelivery::MissingCopy: return "hold-copy";
    case DepthDelivery::NoRoute: return "hold-route";
    case DepthDelivery::Hold: return "hold";
    case DepthDelivery::Uncertain: return "hold-state";
    case DepthDelivery::Busy: return "busy";
    case DepthDelivery::Settling: return "settling";
    case DepthDelivery::Idle: return "idle";
    case DepthDelivery::Failed: return "failed";
    case DepthDelivery::Destroy: return "destroy";
    case DepthDelivery::NoDraw: return "no-draw";
    case DepthDelivery::Reset: return "reset";
    }
    return "unknown";
}

// The engine owns the history. Only an original actually presented flat
// after stereo starts an incident. A private probe or an unshown producer
// frame cannot do so. Frames can already be ahead of the displayed picture.
class DepthHistory {
    static constexpr size_t capacity=512;
    std::vector<DepthFrame> history_;
    std::array<bool,capacity> keep_{};
    uint64_t head_=0,read_=0,previous_=0,start_=0,tail_=0,last_=0,window_=0;
    uint32_t incidents_=0,lines_=0,details_=0,suppressed_=0;
    uint32_t short_=0,medium_=0,extended_=0,long_=0;
    uint64_t elapsed_=0,longest_=0;
    bool stereo_=false,open_=false;
    GeometryState last_feedback_{};

    static std::string describe(const DepthFrame& f) {
        std::ostringstream s;
        s<<"picture "<<f.picture<<" tick "<<f.tick<<" "<<delivery_name(f.delivery);
        if (f.delivery!=DepthDelivery::Destroy) {
            s<<" selected #"<<f.selected<<" probe #"<<f.probe<<" candidates "<<f.candidates
             <<" options "<<f.options<<" skipped "<<f.skipped<<" uncertain "<<f.unknown
             <<" present Q"<<f.present<<" colour "<<f.output<<" expected "<<f.stamp
             <<" GPU ok/bad "<<f.verified<<"/"<<f.mismatches;
            if (f.mismatches) s<<" last-bad-picture "<<f.failed_picture;
            if (f.feedback) s<<" result-for "<<f.feedback<<" "<<geometry_state(f.state);
        }
        for (size_t i=0;i<f.count && i<f.surfaces.size();++i) {
            const auto& b=f.surfaces[i];
            s<<" | R"<<b.id<<" born "<<b.born<<" "<<b.width<<"x"<<b.height
             <<" fmt "<<b.format<<" msaa "<<b.samples;
            if (f.delivery==DepthDelivery::Destroy) continue;
            if (b.primary) s<<" primary";
            if (b.lost) s<<" lost-draws "<<b.lost_draws;
            if (b.token) s<<" #"<<b.token<<" "<<site_name(b.site)<<" reversed "<<b.reversed;
            s<<" draws "<<b.draws<<" indirect "<<b.indirect<<" vertices "<<b.vertices
             <<" clears "<<b.clears<<" value "<<b.clear_value
             <<" partial/discard "<<b.partials<<"/"<<b.discards
             <<" writer Q"<<b.writer<<" last Q"<<b.tail<<(b.mixed?" mixed":"")
             <<" clear/write/copy/alias/last "<<b.clear<<"/"<<b.write<<"/"<<b.copy
             <<"/"<<b.alias<<"/"<<b.last<<" armed "<<b.armed;
            if (b.cut) s<<" cut "<<site_name(b.cut_site)<<" draws "<<b.cut_draws
                        <<" early "<<b.early<<" stamp "<<b.stamp;
            if (b.mask) s<<" excluded "<<b.mask;
            if (b.uncertain) s<<" unknown-state";
            if (*b.reason) s<<" ("<<std::string(b.reason,strnlen(b.reason,sizeof b.reason))<<")";
        }
        return s.str();
    }

public:
    void record(const DepthFrame& f) {
        if (history_.empty()) history_.resize(capacity);
        // Pin both ends of a delayed measurement. The offending picture
        // can precede the first flat original by more than the hold time.
        const bool alert=f.feedback && f.state!=last_feedback_ &&
            (f.state==GeometryState::Rejected || f.state==GeometryState::Rechecking);
        if (f.feedback) last_feedback_=f.state;
        if (alert) {
            for (auto n=head_;n && head_-n<capacity;) {
                const auto i=--n%capacity;
                if (history_[i].picture<f.feedback) break;
                if (history_[i].picture==f.feedback && history_[i].probe) {
                    keep_[i]=true;
                    break;
                }
            }
        }
        const auto i=head_%capacity;
        const auto& prior=history_[(head_+capacity-1)%capacity];
        keep_[i]=alert || f.delivery==DepthDelivery::Destroy || f.delivery==DepthDelivery::Reset ||
            (head_ && f.mismatches>prior.mismatches);
        history_[i]=f;
        ++head_;
    }

    template<class Write>
    void shown(uint64_t picture,uint64_t tick,bool depth,Write write) {
        if (history_.empty()) return;
        const bool loss=stereo_ && !depth;
        const bool recovered=open_ && depth;
        stereo_=depth;
        if (!loss && !open_ && !tail_) return;
        using std::to_string;
        // Limit even pathological on/off flicker. Keep the count of omissions.
        if (!window_ || tick-window_>=10000) {
            if (suppressed_) write("rate limited "+to_string(suppressed_)+" entries");
            window_=tick;
            lines_=details_=suppressed_=0;
        }
        const auto emit=[&](const std::string& line) {
            if (lines_<48) { ++lines_; write(line); }
            else ++suppressed_;
        };
        // Reserve at least sixteen of the 48 lines for display boundaries.
        // A long incident can no longer consume the next loss and recovery.
        const auto detail=[&](const std::string& line) {
            if (details_<32) { ++details_; emit(line); }
            else ++suppressed_;
        };
        const auto earliest=head_>capacity ? head_-capacity : 0;
        if (loss) {
            open_=true;
            tail_=last_=0;
            start_=tick;
            emit("loss "+to_string(++incidents_)+" shown "+to_string(picture)+" tick "+to_string(tick)+
                 (previous_ ? " interval_ms "+to_string(tick-previous_) : ""));
            previous_=tick;
            read_=earliest;
            // Keep the 1.5 s lead-in, with the final few pictures at full resolution.
            while (read_<head_ && history_[read_%capacity].tick+1500<tick) ++read_;
        }
        if (read_<earliest) {
            detail("history overrun "+to_string(earliest-read_));
            read_=earliest;
        }
        if (recovered) {
            const auto dt=tick>=start_ ? tick-start_ : 0;
            if (dt<=33) ++short_;
            else if (dt<=95) ++medium_;
            else if (dt<1000) ++extended_;
            else ++long_;
            elapsed_+=dt;
            if (dt>longest_) longest_=dt;
            emit("recovery "+to_string(incidents_)+" shown "+to_string(picture)+" tick "+to_string(tick)+
                 " duration_ms "+to_string(dt));
            open_=false;
            tail_=tick+500;
        }
        while (read_<head_) {
            const auto i=read_%capacity;
            const auto& f=history_[i];
            if (f.picture>picture) break;
            ++read_;
            const bool edge=(loss || recovered) && picture-f.picture<=3;
            const auto spacing=(f.tick<start_ || tail_) ? 200u : 500u;
            if (!edge && !keep_[i] && last_ && f.tick<last_+spacing) continue;
            if (details_<32 && lines_<48) detail(describe(f));
            else ++suppressed_;
            last_=f.tick;
        }
        if (tail_ && tick>=tail_) tail_=0;
    }

    template<class Write>
    void finish(Write write) {
        if (open_) write("loss "+std::to_string(incidents_)+" still open at disconnect");
        // The per-window detail budget must never hide the actual totals.
        if (incidents_) {
            std::ostringstream s;
            s<<"summary losses "<<incidents_<<" open "<<unsigned(open_)
             <<" recovered_ms 0-33 "<<short_<<" 34-95 "<<medium_<<" 96-999 "<<extended_
             <<" 1000+ "<<long_<<" total_ms "<<elapsed_<<" longest_ms "<<longest_;
            if (suppressed_) s<<" rate limited "<<suppressed_<<" entries";
            write(s.str());
        }
        *this=DepthHistory{};
    }
};

} // namespace sj3d
