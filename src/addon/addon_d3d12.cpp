// The capture in a Direct3D 12 game.
//
// The game records its command lists on several threads and submits them in another
// order: what each list does to the depth buffers is written down with the list, and
// counted when it is submitted. Presentation uses our own list. For a repeatedly
// lost depth only, preserve its first plane at a proven point on the recording
// list, restoring its exact state before the next game command.
#include <windows.h>

#include <d3d12.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "addon/address_table.h"
#include "addon/common.h"
#include "addon/depth_order.h"
#include "addon/depth_survey.h"
#include "addon/frame_watch.h"
#include "addon/layer_watch.h"
#include "addon/pass_log.h"
#include "addon/plane_state.h"
#include "bridge/producer12.h"
#include "bridge/depth_copy.h"

namespace sj3d {
namespace {

using Microsoft::WRL::ComPtr;
namespace api = reshade::api;

// The engine asked how a picture is made.
std::atomic<bool> diary_on = false;

// What a pipeline does, in AddressTable's bits; the comparison is in the upper four.
constexpr uint8_t kWrites = 1, kTests = 2, kBlends = 4, kMasked = 8;
constexpr uint8_t kCompute = 0xF0;       // not a comparison: it draws nothing

ID3D12Resource* native(uint64_t id) {
    return reinterpret_cast<ID3D12Resource*>(static_cast<uintptr_t>(id));
}

// ReShade's usages are Direct3D 12's states, "common" apart.
D3D12_RESOURCE_STATES state_of_usage(uint32_t usage) {
    return D3D12_RESOURCE_STATES(usage & 0x3FFF);
}

PassLog::Surface surface_of(uint64_t id) {
    PassLog::Surface s;
    if (!id) return s;
    const D3D12_RESOURCE_DESC d = native(id)->GetDesc();
    s.resource = id;
    if (d.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D) {
        s.width = uint32_t(d.Width);
        s.height = d.Height;
        s.samples = d.SampleDesc.Count;
        s.format = d.Format;
    }
    return s;
}

// Something kept for each depth buffer: there are few, and few are used at once.
template <class T>
T& of(std::vector<std::pair<uint64_t, T>>& all, uint64_t id) {
    for (auto& [known, value] : all)
        if (known == id) return value;
    return all.emplace_back(id, T{}).second;
}

// What a list says of a depth buffer's state, in order: a barrier; or a clear or a
// draw, which tell something of it too.
struct Move {
    uint64_t id;
    uint32_t from, to;                  // the same = not a barrier
};
constexpr uint32_t kWritten = uint32_t(api::resource_usage::depth_stencil_write);
constexpr uint32_t kDrawnWith = 0xFFFFFFFE;     // no state: see PlaneState::drawn()
constexpr uint32_t kSplitCopy = 0xFFFFFFFD;     // provisional copy, in this list's command order
constexpr uint32_t kInvalidate = 0xFFFFFFFC;    // partial clear
constexpr uint32_t kDiscard = 0xFFFFFFFB;
constexpr uint32_t kAlias = 0xFFFFFFFA;
constexpr uint32_t kLocalCopy = 0xFFFFFFF9;

// The states a shader can read in.
constexpr uint32_t kShaderReads = uint32_t(api::resource_usage::shader_resource_non_pixel);

struct Cut {
    FrameWatch::Choice scene;
    DepthSite site=DepthSite::BeforeClear;
    bool include_prior=false;
    ID3D12CommandQueue* queue=nullptr;
    uint64_t stamp=0;
    bool needs_stamp=false;
};

struct Backup {
    uint64_t armed_until=0;
    uint64_t before_clear_until=0;
    ComPtr<ID3D12Resource> texture;
    uint64_t bytes=0;
    bool across_lists=false;
    bool stamp_copies=false;
    ComPtr<ID3D12Resource> marker;
};

// What is known of some command lists: of one, or of all those of a picture.
struct Record {
    FrameWatch watch;
    uint64_t output=0;                  // identity only, never retain a swap-chain buffer
    std::vector<Move> moves;
    std::vector<std::pair<uint64_t,Cut>> cuts;
    // Draws that keep what is greater, less those that keep what is less: which end is
    // near, for a game whose clears are not seen.
    std::vector<std::pair<uint64_t, int>> greater;
    PassLog log;
    uint32_t draws = 0;                 // with a depth buffer or not
    uint32_t aliases = 0;               // times a resource took another's place in memory
    // The watch knows depth buffers by their address: while it does, they live.
    std::vector<ComPtr<ID3D12Resource>> kept;
    // What happens to the textures that may hold an interface, and the state each is
    // left in. They live as long as they are named here.
    std::vector<LayerWatch::Event> layers;
    std::vector<std::pair<uint64_t, uint32_t>> layer_states;
    std::vector<ComPtr<ID3D12Resource>> kept_layers;

    ID3D12Resource* keep(uint64_t id) {
        for (const auto& r : kept)
            if (r.Get() == native(id)) return r.Get();
        kept.emplace_back(native(id));
        return kept.back().Get();
    }
    uint64_t introduce(uint64_t id) {
        if (!id || watch.knows(id)) return id;
        const D3D12_RESOURCE_DESC d = native(id)->GetDesc();
        if (d.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D) return 0;
        watch.add(id, {uint32_t(d.Width), d.Height, d.SampleDesc.Count});
        keep(id);
        return id;
    }
    // Cleared (kWritten) or drawn with (kDrawnWith).
    void worked_on(uint64_t id, uint32_t how) {
        if (moves.empty() || moves.back().id != id || moves.back().from != how ||
            moves.back().to != how)
            moves.push_back({id, how, how});
    }
    void keep_layer(uint64_t id) {
        for (const auto& r : kept_layers)
            if (r.Get() == native(id)) return;
        kept_layers.emplace_back(native(id));
    }
    void layer(uint64_t id, LayerWatch::What what, float value = 0) {
        const LayerWatch::Event e{id, what, value};
        if (!layers.empty() && layers.back() == e) return;
        if (id) keep_layer(id);
        layers.push_back(e);
    }
    void forget() {
        std::erase_if(kept, [this](const ComPtr<ID3D12Resource>& r) {
            return !watch.knows(uint64_t(uintptr_t(r.Get())));
        });
    }
};

class Capture;

// What goes with each command list. One thread records it; the one that submits it
// comes after.
struct __declspec(uuid("b7c1a5f2-3f0e-4c3d-9a61-5d2d4b7e8f10")) ListState {
    Capture& capture;
    Record record;
    uint8_t pipeline = kWrites | kTests;
    enum class Kind { Unknown, Draws, Computes } kind = Kind::Unknown;
    uint32_t loose_draws = 0;           // without a depth buffer of its own
    uint32_t target_count = 0;
    uint64_t targets[4] = {};           // only known while a picture is being told
    uint64_t depth = 0;
    uint64_t shown = 0;
    bool writable_view = false;
    uint64_t recent_write = 0;
    bool submitted=false;
    // The only target, if it may hold an interface.
    uint64_t layer = 0;
    float layer_width = 0, layer_height = 0;
    bool elsewhere = false;             // other targets, the shown picture apart
    uint64_t spoiled[4] = {};           // those that could have held one, if bound alone
    bool dropped_at_end = false;        // the render pass does not keep its depth
    bool suspending = false;
    bool in_pass = false;
    api::viewport view = {};

    explicit ListState(Capture& c) : capture(c) {}
    void reset() {
        submitted=false;
        record.output=shown=0;
        record.watch.reset();
        record.moves.clear();
        record.cuts.clear();
        record.greater.clear();
        record.log.clear();
        record.draws = record.aliases = loose_draws = target_count = 0;
        pipeline = kWrites | kTests;
        kind = Kind::Unknown;
        depth = layer = 0;
        writable_view=false;
        recent_write=0;
        elsewhere = false;
        std::fill(std::begin(spoiled), std::end(spoiled), 0);
        dropped_at_end = false;
        suspending = false;
        in_pass = false;
        record.kept.clear();
        record.layers.clear();
        record.layer_states.clear();
        record.kept_layers.clear();
        view = {};
    }
};

// One per Direct3D device.
class __declspec(uuid("e2d9a7c4-61b8-4f7a-8c35-0a9f6e1d2b73")) Capture {
public:
    explicit Capture(ID3D12Device* device) : device_(device) {}

    AddressTable pipelines;             // what each does
    AddressTable depths;                // the depth buffers there are
    // The textures that may hold an interface, and those that are shown.
    AddressTable layers;
    static constexpr uint8_t kMayHold = 1, kShown = 2;
    bool seeking() const { return armed_ && active_; }

    // At DSV creation ReShade distinguishes a view with no read-only flags
    // from one with either flag. Only the former proves depth is writable.
    // A CPU descriptor can be overwritten or point at a different resource.
    void depth_view(uint64_t view,uint64_t depth) {
        const std::lock_guard lock(view_mutex_);
        if (depth) writable_views_[view]=depth;
        else writable_views_.erase(view);
    }
    bool writable(uint64_t view,uint64_t depth) {
        const std::lock_guard lock(view_mutex_);
        const auto it=writable_views_.find(view);
        return it!=writable_views_.end() && it->second==depth;
    }

    void depth_made(uint64_t id, uint32_t usage) {
        depths.put(id, 1);
        const std::lock_guard lock(mutex_);
        of(planes_, id).start(usage);
    }
    void depth_gone(uint64_t id) {
        depths.remove(id);
        {
            const std::lock_guard lock(view_mutex_);
            std::erase_if(writable_views_,[id](const auto& entry){return entry.second==id;});
        }
        const std::lock_guard lock(mutex_);
        std::erase_if(planes_, [id](const auto& s) { return s.first == id; });
        std::erase_if(touched_, [id](const auto& s) { return s.first == id; });
        survey_.forget(id);
        order_.erase(id);
        routes_.erase(id);
        std::erase_if(backups_,[id](const auto& s){return s.first==id;});
        armed_=!backups_.empty();
    }

    void layer_gone(uint64_t id) {
        layers.remove(id);
        const std::lock_guard lock(mutex_);
        std::erase_if(layer_states_, [id](const auto& s) { return s.first == id; });
    }

    void queue_gone(ID3D12CommandQueue* queue) {
        const std::lock_guard lock(mutex_);
        if (queue==last_render_ || queue==last_present_) {
            survey_.forget_queues();
            survey_.end_recovery();
            last_render_=last_present_=nullptr;
        }
        std::erase_if(queues_,[&](const auto& q){return q.Get()==queue;});
        std::erase_if(outputs_,[&](const auto& item){return item.second.queue==uintptr_t(queue);});
        std::erase_if(routes_,[&](const auto& item){return item.second.last.queue==uintptr_t(queue);});
    }

    // ReShade announces barriers after they run, without identifying the
    // plane. Never attempt to insert a guessed transition at such an event.
    // An explicit clear, in contrast, guarantees DEPTH_WRITE for plane 0.
    // A game copy from that plane already guarantees COPY_SOURCE.
    void preserve(api::command_list* list,ListState& s,uint64_t id,DepthSite site,
                  D3D12_RESOURCE_STATES state=D3D12_RESOURCE_STATE_DEPTH_WRITE) {
        if (!seeking() || !id || s.in_pass || s.record.aliases) return;
        const auto* work=s.record.watch.content(id);
        if (!work) return;
        auto* commands=reinterpret_cast<ID3D12GraphicsCommandList*>(uintptr_t(list->get_native()));
        if (!commands || commands->GetType()!=D3D12_COMMAND_LIST_TYPE_DIRECT) return;
        const std::unique_lock lock(mutex_,std::try_to_lock);
        if (!lock) return;
        auto entry=std::find_if(backups_.begin(),backups_.end(),[&](const auto& v){return v.first==id;});
        if (entry==backups_.end() || entry->second.armed_until<pictures_) return;
        auto& store=entry->second;
        if (site==DepthSite::BeforeClear && store.before_clear_until<pictures_) return;
        if (site==DepthSite::AcrossLists && !store.across_lists) return;
        // An indirect-only list is not proof of a scene. Limit this extra
        // checkpoint to a resource already armed for GPU-verified copies.
        const bool gpu_only=(site==DepthSite::AcrossLists || site==DepthSite::AfterWrite) &&
                            !work->work.vertices && work->work.indirect;
        if (gpu_only && !store.stamp_copies) return;
        // Never save a second empty clear or sample a new surface immediately
        // after its initial transition into DEPTH_WRITE.
        if (site==DepthSite::BeforeClear && !work->work.draws &&
            (work->cleared || std::any_of(s.record.moves.begin(),s.record.moves.end(),
                [id](const Move& m){return m.id==id && m.to==kWritten;}))) return;
        auto* source=native(id);
        if (!store.texture) {
            auto d=source->GetDesc();
            if (!eligible(d)) return;
            d.Format=family_of(d.Format).typeless;
            d.Alignment=0;
            d.Layout=D3D12_TEXTURE_LAYOUT_UNKNOWN;
            d.Flags=d.SampleDesc.Count>1 ? D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL :
                                           D3D12_RESOURCE_FLAG_NONE;
            uint64_t budget=192ull*1024*1024;
            for (const auto& b:backups_) budget-=b.second.bytes;
            const auto bytes=device_->GetResourceAllocationInfo(0,1,&d).SizeInBytes;
            if (bytes>budget) return;
            D3D12_HEAP_PROPERTIES mem{};
            mem.Type=D3D12_HEAP_TYPE_DEFAULT;
            if (FAILED(device_->CreateCommittedResource(&mem,D3D12_HEAP_FLAG_NONE,&d,
                D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&store.texture)))) return;
            store.bytes=bytes;
        }
        // One private texture per live resource. It outlives every list
        // referencing its source. At submission only the last copy counts.
        auto& cut=of(s.record.cuts,id);
        if (site==DepthSite::AcrossLists) s.record.worked_on(id,kSplitCopy);
        else if (site==DepthSite::AfterWrite) s.record.worked_on(id,kLocalCopy);
        cut={{id,true,work->work,work->shape,work->cleared_to,{}},site,!work->cleared};
        cut.needs_stamp=gpu_only;
        std::copy(std::begin(work->ranges),std::end(work->ranges),cut.scene.ranges);
        D3D12_RESOURCE_BARRIER b{};
        b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition={source,0,state,D3D12_RESOURCE_STATE_COPY_SOURCE};
        D3D12_TEXTURE_COPY_LOCATION a{},to{};
        a.Type=to.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        a.pResource=source;
        to.pResource=store.texture.Get();
        if (state!=D3D12_RESOURCE_STATE_COPY_SOURCE) commands->ResourceBarrier(1,&b);
        commands->CopyTextureRegion(&to,0,0,0,&a,nullptr);
        if (store.stamp_copies && (site==DepthSite::AcrossLists || site==DepthSite::AfterWrite))
            cut.stamp=stamps_.record(device_,commands,store.marker);
        std::swap(b.Transition.StateBefore,b.Transition.StateAfter);
        if (state!=D3D12_RESOURCE_STATE_COPY_SOURCE) commands->ResourceBarrier(1,&b);
        if (diary_on) s.record.log.note(site_name(site),source);
    }

    // The clear and the last geometry often live on different command lists.
    // A graphics command with an explicitly writing PSO AND a writable DSV
    // uses DEPTH_WRITE. The callback precedes the command, so defer the
    // copy to the next dispatch, rebind or list close. With no local barrier
    // the copy is provisional until the writer's predecessors are submitted.
    void after_write(api::command_list* list,ListState& s) {
        if (!s.recent_write || s.in_pass) return;
        const auto id=std::exchange(s.recent_write,uint64_t{0});
        const auto* work=s.record.watch.content(id);
        if (!work || !work->work.draws || work->cleared) return;
        for (auto it=s.record.moves.rbegin();it!=s.record.moves.rend();++it) {
            if (it->id!=id || it->to==kDrawnWith || it->to==kSplitCopy || it->to==kLocalCopy)
                continue;
            if (it->from!=it->to && it->to==kWritten && work->work.score()>=kSceneScore)
                preserve(list,s,id,DepthSite::AfterWrite);
            return;
        }
        preserve(list,s,id,DepthSite::AcrossLists);
    }

    // Keep an earlier write before a rebind or list close only when this
    // very list established the state with an explicit depth clear.
    void checkpoint(api::command_list* list,ListState& s) {
        if (!seeking() || !s.depth || s.in_pass) return;
        const auto* work=s.record.watch.content(s.depth);
        if (!work || !work->cleared || work->work.score()<kSceneScore) return;
        for (auto it=s.record.moves.rbegin();it!=s.record.moves.rend();++it) {
            if (it->id!=s.depth || it->to==kDrawnWith) continue;
            if (it->from==kWritten && it->to==kWritten)
                preserve(list,s,s.depth,DepthSite::BeforeChange);
            return;
        }
    }

    // ReShade reports the lists of ExecuteCommandLists in array order. Do
    // not modify list.record here: the game may submit that list again.
    void submit(ListState& list,ID3D12CommandQueue* queue) {
        const std::lock_guard lock(mutex_);
        const bool replay=std::exchange(list.submitted,true);
        const auto serial=++submitted_;
        const auto lane=reinterpret_cast<uintptr_t>(queue);
        const QueuePairOrder::Submission submission{lane,serial,GetCurrentThreadId()};
        if (list.record.output) of(outputs_,list.record.output)=submission;
        if (queue && !list.record.moves.empty() &&
            std::none_of(queues_.begin(),queues_.end(),[&](const auto& q){return q.Get()==queue;}))
            queues_.emplace_back(queue);
        for (const auto& r : list.record.kept) frame_.keep(uint64_t(uintptr_t(r.Get())));
        // A later list can clear and redraw the same number of primitives.
        // A snapshot of the last write would then belong to the wrong pass.
        std::erase_if(frame_.cuts,[&](const auto& entry) {
            const auto* c=list.record.watch.content(entry.first);
            return entry.second.site!=DepthSite::BeforeClear && c && c->cleared;
        });
        for (const auto& [id,recorded]:list.record.cuts) {
            auto& cut=of(frame_.cuts,id);
            cut=recorded;
            cut.queue=queue;
            if (replay) cut.stamp=0;
            if (const auto* prior=frame_.watch.content(id); cut.include_prior && prior &&
                of(touched_,id).queue==queue) {
                cut.scene.work+=prior->work;
                cut.scene.cleared_to=prior->cleared_to;
                if (!recorded.scene.work.draws)
                    std::copy(std::begin(prior->ranges),std::end(prior->ranges),cut.scene.ranges);
            }
        }
        frame_.watch.merge(list.record.watch, [](uint64_t) {});
        const Touch touch{now_ms(), GetCurrentThreadId(),queue};
        for (const Move& m : list.record.moves) {
            if (m.to==kAlias) {
                order_.clear();
                for (auto& [id,route]:routes_) route.reuse(serial,id==m.id);
                continue;
            }
            if (m.to==kInvalidate || m.to==kDiscard) {
                order_.erase(m.id);
                routes_[m.id].invalidate(m.to==kDiscard?"discarded depth":"partial clear");
                continue;
            }
            auto& history=order_[m.id];
            if (m.to==kSplitCopy || m.to==kLocalCopy) {
                if (m.to==kSplitCopy) history.snapshot(lane,serial);
                routes_[m.id].snapshot(submission);
                continue;
            }
            PlaneState& state = of(planes_, m.id);
            auto& route=routes_[m.id];
            if (m.from != m.to) {
                route.touch(submission,false);
                state.barrier(m.from, m.to);
                uint32_t usage=0;
                history.transition(lane,serial,m.to==kWritten && state.certain(usage) && usage==kWritten);
            } else if (m.to == kDrawnWith) {
                route.touch(submission,true);
                state.drawn();
                history.draw(lane,serial);
            } else {
                route.start(submission);
                state.is_now(m.to);
                history.clear(lane,serial);
            }
            auto& last=of(touched_,m.id);
            // Record the last list that drew the depth separately. The last
            // transition may be on a third queue. Never dereference old queues.
            const auto writer=m.to==kDrawnWith ? queue :
                (last.picture==pictures_ ? last.writer : nullptr);
            last=touch;
            last.writer=writer;
            last.picture=pictures_;
        }
        for (const auto& [id, votes] : list.record.greater) of(frame_.greater, id) += votes;
        for (const auto& r : list.record.kept_layers)
            frame_.keep_layer(uint64_t(uintptr_t(r.Get())));
        for (const LayerWatch::Event& e : list.record.layers)
            layer_watch_.add(e, e.id ? float(native(e.id)->GetDesc().Width) : 0.0f);
        for (const auto& [id, state] : list.record.layer_states) of(layer_states_, id) = state;
        frame_.draws += list.record.draws;
        frame_.aliases = list.record.moves.empty() ? frame_.aliases + list.record.aliases
                                                   : list.record.aliases;
        frame_.forget();
        if (diary_on) frame_.log.append(list.record.log, true);
    }

    void present(ID3D12CommandQueue* queue, uint64_t chain, ID3D12Resource* back,
                 ColorSpace space) {
        LARGE_INTEGER stamp;
        QueryPerformanceCounter(&stamp);
        const D3D12_RESOURCE_DESC desc = back->GetDesc();
        // Held until our copy is submitted: what the game submits meanwhile waits, and
        // comes after it, with the depth's next state.
        const std::lock_guard lock(mutex_);
        if (!is_main(chain, desc.Width * desc.Height)) return;
        // Even a display-only frame may contain a clear or a transition.
        // Never carry those events into the next picture's history.
        if (!frame_.draws) {
            if (!routes_.empty()) survey_.forget_queues();
            end_picture();
            ++repeated_;
            return;
        }
        ++pictures_;
        if (!opened_) open();
        FrameWatch::Choice choice = frame_.watch.choose();
        if (choice.depth && choice.cleared_to >= 0.0f) reversed_ = choice.cleared_to < 0.5f;
        else if (choice.depth && of(frame_.greater, choice.depth))
            reversed_ = of(frame_.greater, choice.depth) > 0;
        const bool wanted = opened_ && bridge_.wanted();
        if (width_!=desc.Width || height_!=desc.Height || active_!=wanted) {
            survey_.reset();
            skip_reported_=0;
            for (auto& b:backups_) b.second.armed_until=b.second.before_clear_until=0;
            frame_.cuts.clear();
        }
        active_=wanted;
        if (telling_==1) selection_.clear();
        if (wanted && width_==desc.Width && height_==desc.Height)
            publish(queue, choice, back, stamp.QuadPart, space);

        // Lists recorded before the question say nothing: the second picture is told.
        if (telling_ == 1) {
            bridge_.write_diary(diary(choice, back, desc, space));
            diary_on = false;
        }
        if (telling_) {
            --telling_;
        } else if (wanted && bridge_.diary_asked()) {
            telling_ = 2;
            diary_on = true;
        }
        width_ = uint32_t(desc.Width);
        height_ = desc.Height;
        end_picture();
    }

    void end_picture() {
        reset_order();
        frame_.log.clear();
        frame_.greater.clear();
        frame_.draws = frame_.aliases = 0;
        frame_.watch.set_output(width_,height_);
        frame_.watch.next_frame();
        frame_.forget();
        layer_watch_.next_frame();
        frame_.kept_layers.clear();
    }

    // The game is about to give its swap chain another size, or to drop it.
    void let_go() {
        const std::lock_guard lock(mutex_);
        active_=false;
        survey_.reset();
        end_picture();
        bridge_.finish();
    }

private:
    void reset_order() {
        submitted_=0;
        order_.clear();
        routes_.clear();
        outputs_.clear();
        queues_.clear();
        frame_.cuts.clear();
    }

    // A game may have other windows: the largest one that is alive is the game.
    bool is_main(uint64_t chain, uint64_t area) {
        const double now = now_ms();
        if (chain != main_ && area <= main_area_ && now - main_seen_ < 1000.0) return false;
        main_ = chain;
        main_area_ = area;
        main_seen_ = now;
        return true;
    }

    void open() {
        const double now = now_ms();
        if (now < retry_at_) return;
        retry_at_ = now + 5000.0;
        std::string err;
        opened_ = bridge_.open(device_, bridge_name(), err);
        if (opened_)
            say(reshade::log::level::info, "SyPlay3D: ready for the engine (Direct3D 12)");
        else
            say(reshade::log::level::error, "SyPlay3D: " + err);
    }

    // Is the depth where our copy will find it? Not when its state is a guess.
    bool sure_of(uint64_t id, uint32_t& usage) {
        // ReShade tells of a submission before it is done. If another thread made one an
        // instant ago, it may still be on its way to the card, and our copy would go
        // first: it is given the time, less than a third of a millisecond. (What comes
        // after waits for our lock.)
        const Touch& t = of(touched_, id);
        if (t.thread != GetCurrentThreadId())
            while (now_ms() - t.at < 0.3) YieldProcessor();
        return of(planes_, id).certain(usage);
    }

    // The game's interface, when it was drawn apart: something over all of the picture,
    // and ready to be read, as the game has just done.
    LayerWatch::Layer layer_for(ID3D12Resource* back) {
        const LayerWatch::Layer layer = layer_watch_.choose();
        if (!layer.id || native(layer.id) == back) return {};
        const D3D12_RESOURCE_DESC ours = native(layer.id)->GetDesc(), shown = back->GetDesc();
        if (ours.Width != shown.Width || ours.Height != shown.Height ||
            !(of(layer_states_, layer.id) & kShaderReads))
            return {};
        return layer;
    }

    enum Skip : unsigned {
        NoQueue=1, OtherQueue=2, Dimension=4, Array=8, Mips=16, Samples=32, Flags=64, Format=128
    };
    static unsigned exclusions(const D3D12_RESOURCE_DESC& d) {
        unsigned reasons=0;
        if (d.Dimension!=D3D12_RESOURCE_DIMENSION_TEXTURE2D) reasons|=Dimension;
        if (d.DepthOrArraySize!=1) reasons|=Array;
        if (d.MipLevels!=1) reasons|=Mips;
        if (!depth_samples(d.SampleDesc.Count)) reasons|=Samples;
        if (!(d.Flags&D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL)) reasons|=Flags;
        if (family_of(d.Format).typeless==DXGI_FORMAT_UNKNOWN) reasons|=Format;
        return reasons;
    }
    static bool eligible(const D3D12_RESOURCE_DESC& d) { return !exclusions(d); }

    static std::string skip_reason(unsigned mask) {
        std::string text;
        const auto append=[&](Skip bit,const char* label) {
            if (!(mask&bit)) return;
            if (!text.empty()) text+=",";
            text+=label;
        };
        append(NoQueue,"no-queue");
        append(OtherQueue,"other-queue");
        append(Dimension,"dimension");
        append(Array,"array");
        append(Mips,"mips");
        append(Samples,"samples");
        append(Flags,"flags");
        append(Format,"format");
        return text;
    }

    void arm(uint64_t id,bool clear=false,bool stamp=false) {
        uint8_t bits;
        if (!id || !depths.get(id,bits) || !eligible(native(id)->GetDesc())) return;
        auto& store=of(backups_,id);
        store.stamp_copies|=stamp;
        store.armed_until=pictures_+120;
        if (clear) store.before_clear_until=store.armed_until;
        // Avoid copying every geometry list when a later local checkpoint
        // already captures this entire scene (e.g. the outdoor path).
        const auto* end=frame_.watch.content(id);
        store.across_lists=!clear && !std::any_of(frame_.cuts.begin(),frame_.cuts.end(),
            [&](const auto& entry) {
                const auto& c=entry.second;
                return entry.first==id && c.site!=DepthSite::AcrossLists &&
                       end && end->work.draws==c.scene.work.draws;
            });
        armed_=true;
    }

    // QueuePairOrder checks the exact write/copy order, even within a list.
    // Also require that the surviving cut covers the whole scene and that
    // no later copy to the same allocation replaced it with a different cut.
    ID3D12Resource* saved_writer(const FrameWatch::Choice& scene,ID3D12CommandQueue* queue,
                                Stamp12* proof) {
        const auto cut=std::find_if(frame_.cuts.begin(),frame_.cuts.end(),
            [&](const auto& e){return e.first==scene.depth;});
        if (cut==frame_.cuts.end() || cut->second.queue!=queue ||
            (cut->second.needs_stamp && !proof) ||
            (cut->second.site!=DepthSite::AcrossLists && cut->second.site!=DepthSite::AfterWrite) ||
            cut->second.scene.work.draws!=scene.work.draws) return nullptr;
        const auto store=std::find_if(backups_.begin(),backups_.end(),
            [&](const auto& e){return e.first==scene.depth;});
        if (store==backups_.end() || store->second.armed_until<pictures_) return nullptr;
        if (proof && cut->second.stamp && store->second.marker)
            *proof={store->second.marker.Get(),cut->second.stamp};
        return store->second.texture.Get();
    }

    void publish(ID3D12CommandQueue* queue, FrameWatch::Choice& choice,
                 ID3D12Resource* back, int64_t qpc, ColorSpace space) {
        const double before=now_ms();
        if (const auto result=bridge_.poll_probe()) {
            const auto* t=survey_.observe(result->token,result->geometry);
            if (t && across_queues(t->site) && t->bad) survey_.end_recovery();
            if (t && (t->validated || t->rejected)) {
                say(reshade::log::level::info,std::string("SyPlay3D: depth geometry ")+
                    (t->validated?"validated at ":"rejected at ")+site_name(t->site));
            }
        }
        if (bridge_.mismatches()!=last_mismatches_ || survey_.expired_gap(before)) {
            last_mismatches_=bridge_.mismatches();
            survey_.end_recovery();
            survey_.forget_queues();
        }
        // An early copy is armed only after seeing a real loss. A start-of-frame
        // clear alone cannot produce a candidate: the current frame must have
        // substantial scene draws before the cut, in submission order.
        if (choice.saved) arm(choice.depth,true);
        if (const auto& lost=frame_.watch.lost(); lost.depth && lost.work.score()>=kSceneScore &&
            scene_shaped(lost.shape,width_,height_)) arm(lost.depth,true);

        using Picture=BridgeProducer12::Picture;
        std::vector<DepthSurvey::Candidate> options;
        std::vector<Picture> textures;
        const auto add=[&](const FrameWatch::Choice& c,DepthSite site,Picture texture,bool primary) {
            const int votes=of(frame_.greater,c.depth);
            const bool reversed=c.cleared_to>=0 ? c.cleared_to<.5f : votes ? votes>0 : reversed_;
            options.push_back({c,site,reversed,primary});
            textures.push_back(texture);
        };
        unsigned unknown=0,skipped=0,reasons=0;
        std::string skip_details;
        ID3D12CommandQueue* render=nullptr;
        Stamp12 stamp;
        const auto output=of(outputs_,uint64_t(uintptr_t(back)));
        const auto candidates=frame_.watch.candidates();
        for (const auto& c:candidates) {
            const bool primary=!choice.saved && c.depth==choice.depth;
            const auto touch=of(touched_,c.depth);
            const auto desc=native(c.depth)->GetDesc();
            auto mask=exclusions(desc);
            const char* refused=nullptr;
            ID3D12Resource* saved_depth=nullptr;
            const auto it=routes_.find(c.depth);
            if (!touch.queue || !queue) mask|=NoQueue;
            else if (touch.queue==queue && touch.picture+1==pictures_ && touch.writer &&
                     (touch.writer!=queue || (it!=routes_.end() && it->second.foreign))) {
                mask|=OtherQueue;
                refused="mixed depth submissions";
            }
            else if (touch.queue!=queue) {
                if (mask || !primary || candidates.size()!=1) refused="not a unique primary";
                else if (it==routes_.end() || touch.picture+1!=pictures_ || touch.writer!=touch.queue)
                    refused="no current single writer queue";
                else if (std::none_of(queues_.begin(),queues_.end(),
                            [&](const auto& q){return q.Get()==touch.queue;}) ||
                         touch.queue->GetDesc().Type!=D3D12_COMMAND_LIST_TYPE_DIRECT ||
                         queue->GetDesc().Type!=D3D12_COMMAND_LIST_TYPE_DIRECT)
                    refused="expected two direct queues";
                else {
                    const auto& route=it->second;
                    const auto thread=GetCurrentThreadId();
                    const bool confirm=route.needs_stamp(output,thread);
                    const bool preserve_scene=route.alias || confirm;
                    Stamp12 proof;
                    if (preserve_scene && !route.invalid && !route.mixed &&
                        route.clear.queue && route.write.serial) {
                        arm(c.depth,false,confirm);
                        if (route.copy) saved_depth=saved_writer(c,touch.queue,confirm?&proof:nullptr);
                    }
                    refused=route.refused(output,uintptr_t(queue),thread,proof.expected && saved_depth);
                    if (preserve_scene && !refused && !saved_depth) refused="saved depth incomplete";
                    // A recording thread can miss the non-blocking backup.
                    // Leave the entire previous pair on screen. Nothing from
                    // this interval (including its depth) is ever submitted.
                    if (refused && preserve_scene && !route.invalid_order(output,uintptr_t(queue)) &&
                        touch.queue==last_render_ && queue==last_present_ && main_==last_chain_ &&
                        survey_.skip_missing_copy(c.depth,reversed_,before)) {
                        ++missing_copies_;
                        if (telling_==1)
                            selection_=std::string("depth survey: holding stereo pair, ")+refused+"\n";
                        return;
                    }
                    if (!refused) stamp=proof;
                }
                if (refused) mask|=OtherQueue;
            }
            if (mask) {
                ++skipped;
                reasons|=mask;
                // A flat menu may be surveyed before the first scene. Also
                // report the first real exclusion without waiting for a hotkey.
                if (telling_==1 || (mask&~skip_reported_)) {
                    char detail[384];
                    std::snprintf(detail,sizeof detail,
                        "depth skipped: %s%s, %ux%u format %u, mips %u, array %u, samples %u, flags 0x%X, "
                        "writer vs present %s, last use vs present %s%s%s",
                        skip_reason(mask).c_str(),primary?" (primary)":"",
                        unsigned(desc.Width),unsigned(desc.Height),unsigned(desc.Format),
                        unsigned(desc.MipLevels),unsigned(desc.DepthOrArraySize),
                        unsigned(desc.SampleDesc.Count),unsigned(desc.Flags),
                        !touch.writer || touch.picture+1!=pictures_ ? "unknown" :
                            touch.writer==queue?"same":"different",
                        !touch.queue?"unknown":touch.queue==queue?"same":"different",
                        refused?", ":"",refused?refused:"");
                    if (mask&~skip_reported_) {
                        skip_reported_|=mask;
                        say(reshade::log::level::info,std::string("SyPlay3D: ")+detail);
                    }
                    if (telling_==1 && skip_details.size()<2048) {
                        skip_details+="  ";
                        skip_details+=detail;
                        skip_details+='\n';
                        if (it!=routes_.end() && (mask&OtherQueue)) {
                            const auto& r=it->second;
                            std::snprintf(detail,sizeof detail,
                                "  lists: clear %llu, writer %llu, saved %llu, alias %llu, "
                                "last depth %llu, back buffer %llu\n",
                                static_cast<unsigned long long>(r.clear.serial),
                                static_cast<unsigned long long>(r.write.serial),
                                static_cast<unsigned long long>(r.copy),
                                static_cast<unsigned long long>(r.alias),
                                static_cast<unsigned long long>(r.last.serial),
                                static_cast<unsigned long long>(output.serial));
                            skip_details+=detail;
                        }
                    }
                }
                continue;
            }
            if (saved_depth) {
                render=touch.queue;
                add(c,DepthSite::AcrossQueuesSaved,
                    {saved_depth,D3D12_RESOURCE_STATE_COPY_DEST},primary);
                continue;
            }
            uint32_t usage=0;
            constexpr auto depth_access=uint32_t(api::resource_usage::depth_stencil);
            const bool cross=touch.queue!=queue;
            const bool certain=cross ? of(planes_,c.depth).certain(usage) : sure_of(c.depth,usage);
            if (!certain || !usage || usage==PlaneState::kUnknown ||
                (usage&depth_access)==depth_access) {
                ++unknown;
                ++unsure_;
                if (!cross) arm(c.depth);
                continue;
            }
            if (cross) render=touch.queue;
            add(c,cross?DepthSite::AcrossQueues:DepthSite::Present,
                {native(c.depth),state_of_usage(usage)},primary);
        }
        // Never allow evidence, including a delayed probe, to cross routes.
        if (!render || render!=last_render_ || queue!=last_present_ || last_chain_!=main_ ||
            options.front().reversed!=last_reversed_) {
            if (last_present_!=queue || last_chain_!=main_ ||
                (render && last_render_ && (render!=last_render_ || options.front().reversed!=last_reversed_)))
                survey_.end_recovery();
            survey_.forget_queues();
            if (render)
                say(reshade::log::level::info,"SyPlay3D: two direct queues, checking depth geometry");
        }
        last_render_=render;
        last_present_=queue;
        last_chain_=main_;
        last_reversed_=render && options.front().reversed;
        for (const auto& [id,cut]:frame_.cuts) {
            if (render) break;
            if (cut.needs_stamp) continue;
            const auto& c=cut.scene;
            if (cut.queue!=queue || of(touched_,id).queue!=queue ||
                c.work.score()<kSceneScore || !scene_shaped(c.shape,width_,height_)) continue;
            if (cut.site==DepthSite::AcrossLists) {
                const auto it=order_.find(id);
                if (it==order_.end() || !it->second.saved(reinterpret_cast<uintptr_t>(queue))) continue;
            }
            const auto* end=frame_.watch.content(id);
            if (cut.site!=DepthSite::BeforeClear && (!end || end->work.draws!=c.work.draws)) continue;
            const auto saved=std::find_if(backups_.begin(),backups_.end(),
                [&](const auto& b){return b.first==id;});
            if (saved==backups_.end() || !saved->second.texture || saved->second.armed_until<pictures_)
                continue;
            add(c,cut.site,{saved->second.texture.Get(),D3D12_RESOURCE_STATE_COPY_DEST},false);
        }

        const bool recovering=stamp.expected && survey_.recent(before);
        if (options.empty() && survey_.wait_for_route(before)) {
            ++empty_routes_;
            if (telling_==1) selection_="depth survey: holding stereo pair, route lost\n"+skip_details;
            return;
        }
        const auto pick=survey_.choose(options,before,!bridge_.probing(),recovering);
        FrameInfo info{pictures_,qpc,reversed_};
        info.color_space=space;
        Picture depth;
        if (pick.show>=0) {
            const auto& selected=options[pick.show];
            choice=selected.scene;
            info.reversed_depth=selected.reversed;
            depth=textures[pick.show];
            if (DepthRange own; own_range(choice,info.reversed_depth,own)) {
                info.own_from=own.from;
                info.own_to=own.to;
            }
            sure_at_=before;
        } else if (unknown) {
            say(reshade::log::level::warning,
                "SyPlay3D: depth state uncertain, searching for a verified alternative");
        }

        DepthProbe12 probe;
        if (pick.probe>=0) {
            const auto& test=options[pick.probe];
            const auto& texture=textures[pick.probe];
            probe={test.token,texture.resource,texture.state,test.reversed};
        }
        if (telling_==1) {
            published_=pick.show>=0;
            published_reversed_=info.reversed_depth;
            char line[240];
            std::snprintf(line,sizeof line,
                "depth survey: %zu candidates, %u uncertain, %u skipped, selected %s #%llu%s\n",
                options.size(),unknown,skipped,pick.show<0?"flat":site_name(options[pick.show].site),
                pick.show<0?0ull:static_cast<unsigned long long>(options[pick.show].token),
                pick.show<0?"":survey_.track(options[pick.show].token)->validated?" validated":" provisional");
            selection_=line;
            if (render) {
                const auto& route=routes_.at(choice.depth);
                std::snprintf(line,sizeof line,
                    "  two direct queues: clear %llu, writer %llu, last depth %llu, back buffer %llu, "
                    "colour on %s queue, picture %llu\n",
                    static_cast<unsigned long long>(route.clear.serial),
                    static_cast<unsigned long long>(route.write.serial),
                    static_cast<unsigned long long>(route.last.serial),
                    static_cast<unsigned long long>(output.serial),
                    output.queue==uintptr_t(queue)?"presentation":"render",
                    static_cast<unsigned long long>(pictures_));
                selection_+=line;
                if (route.alias || stamp.expected) {
                    std::snprintf(line,sizeof line,"  last alias list %llu, saved writer list %llu\n",
                        static_cast<unsigned long long>(route.alias),
                        static_cast<unsigned long long>(route.copy));
                    selection_+=line;
                }
                if (stamp.expected) {
                    std::snprintf(line,sizeof line,
                        "  GPU stamp %llu, confirmed %llu, mismatches %llu (completed copies)\n",
                        static_cast<unsigned long long>(stamp.expected),
                        static_cast<unsigned long long>(bridge_.verified()),
                        static_cast<unsigned long long>(bridge_.mismatches()));
                    selection_+=line;
                }
            }
            if (reasons) {
                selection_.pop_back();
                selection_+=", excluded "+skip_reason(reasons)+"\n"+skip_details;
            }
            for (const auto& [id,cut]:frame_.cuts) {
                if (cut.site!=DepthSite::AcrossLists) continue;
                const auto it=order_.find(id);
                const auto chain=it==order_.end() ? DepthOrder::Chain{} :
                    it->second.saved(reinterpret_cast<uintptr_t>(queue));
                std::snprintf(line,sizeof line,
                    "  across lists %ux%u: origin %llu, writer %llu, submitted %llu, %s\n",
                    cut.scene.shape.width,cut.scene.shape.height,
                    static_cast<unsigned long long>(chain.origin),
                    static_cast<unsigned long long>(chain.writer),
                    static_cast<unsigned long long>(submitted_),chain?"ordered":"invalidated");
                selection_+=line;
            }
            for (const auto& o:options) {
                const auto& t=*survey_.track(o.token);
                std::snprintf(line,sizeof line,
                    "  #%llu %ux%u %s: %u draws, alignment %.3f, %s (%d positive, %d negative)%s"
                    ", %d edges, upright %.3f, flip %.3f, HUD %.1f%%\n",
                    static_cast<unsigned long long>(o.token),o.scene.shape.width,o.scene.shape.height,
                    site_name(o.site),o.scene.work.draws,t.score,
                    t.validated?"validated":t.rejected?"rejected":"sampling",t.good,t.bad,
                    o.primary?", primary":"",t.edges,t.upright,t.flipped,t.coverage*100);
                selection_+=line;
            }
        }
        const bool probe_only=recovering && !depth.resource && !survey_.track(options.front().token)->rejected;
        if (probe_only && !probe.token) return;
        // Short gaps in certainty can reuse the previous displayed picture,
        // but must never starve a new geometric measurement.
        if (!depth.resource && !probe.token && unknown && before-sure_at_<1000.) return;
        const LayerWatch::Layer layer=!render && (depth.resource || probe.token) ?
            layer_for(back) : LayerWatch::Layer{};
        Picture extra;
        if (layer.id) extra={native(layer.id),state_of_usage(of(layer_states_,layer.id))};
        const Publish result=bridge_.publish(queue,{back,D3D12_RESOURCE_STATE_PRESENT},
                                             depth,info,Extra::Layer,extra,layer.empty_alpha,probe,
                                             depth.resource || probe.token ? render : nullptr,
                                             depth.resource || probe.token ? stamp : Stamp12{},probe_only);
        if (render && telling_==1 && (depth.resource || probe.token))
            selection_+=result==Publish::Done ? "  both copies queued, private GPU join\n" :
                                               "  pair not submitted\n";
        // Even a probe that exceeded the temporary texture budget must yield
        // its turn to the next candidate.
        if (probe.token && result==Publish::Done)
            survey_.submitted(probe.token,before);
        if (result==Publish::Done) {
            if (probe_only) { ++private_probes_; return; }
            if (render && depth.resource) survey_.delivered(before);
            else survey_.end_recovery();
        }
        if (result == Publish::Failed)
            say(reshade::log::level::error, "SyPlay3D: " + bridge_.last_error());
        CaptureStats stats = ledger_.add(result, now_ms() - before, 0.0, !depth.resource, layer.id != 0);
        stats.flat+=bridge_.forced_flat();
        stats.repeated = uint32_t(repeated_);
        bridge_.tell(stats);
    }

    uint32_t told_state(uint64_t id) {
        uint32_t usage = 0;
        return of(planes_, id).certain(usage) ? usage : PlaneState::kUnknown;
    }

    std::string diary(const FrameWatch::Choice& choice, ID3D12Resource* back,
                      const D3D12_RESOURCE_DESC& desc, ColorSpace space) {
        char line[400];
        std::string out;
        const auto add = [&](const char* format, auto... values) {
            std::snprintf(line, sizeof line, format, values...);
            out += line;
        };
        add("%s, Direct3D 12, picture %llu (and %llu without a draw)\n", program_name().c_str(),
            static_cast<unsigned long long>(pictures_),
            static_cast<unsigned long long>(repeated_));
        add("stereo continuity: %u missed copies held, %u missing routes held, %u private rechecks, %llu GPU mismatches\n",
            missing_copies_,empty_routes_,private_probes_,static_cast<unsigned long long>(bridge_.mismatches()));
        add("state unsure %u times%s; resources that took another's place since the last work on "
            "a depth buffer: %u\n",
            unsure_,
            choice.depth && of(planes_, choice.depth).split() ? ", depth and stencil move apart"
                                                              : "",
            frame_.aliases);
        add("shown: %ux%u, format %d, colours %s\n", uint32_t(desc.Width), desc.Height,
            int(desc.Format),
            space == ColorSpace::Pq ? "HDR10" : space == ColorSpace::ScRgb ? "scRGB" : "SDR");
        if (choice.depth)
            add("scene: depth %ux%u%s, %u draws, %llu vertices, %s, state 0x%X\n",
                choice.shape.width, choice.shape.height,
                choice.saved ? (published_?" (preserved)":" (cleared since: LOST)") : "", choice.work.draws,
                static_cast<unsigned long long>(choice.work.vertices),
                (published_?published_reversed_:reversed_) ? "reversed" : "not reversed", told_state(choice.depth));
        else
            out += "scene: none\n";
        if (DepthRange own; choice.depth && own_range(choice, reversed_, own))
            add("weapon: in depths %g to %g\n", own.from, own.to);
        if (const LayerWatch::Layer layer = layer_watch_.choose(); layer.id) {
            const D3D12_RESOURCE_DESC d = native(layer.id)->GetDesc();
            add("interface: apart, %ux%u, format %d, %u kinds of draws, alpha %g where empty, "
                "state 0x%X%s\n",
                uint32_t(d.Width), d.Height, int(d.Format), layer.draws, layer.empty_alpha,
                of(layer_states_, layer.id), layer_for(back).id ? "" : ": NOT TAKEN");
        } else {
            out += "interface: left in the picture\n";
        }
        out += selection_;
        out += ledger_.text();
        if (!bridge_.last_error().empty()) add("last error: %s\n", bridge_.last_error().c_str());
        out += "\ndepth buffers at the end of the picture:\n";
        for (const FrameWatch::Content& c : frame_.watch.contents())
            if (c.touched)
                add("  %ux%u%s%s: %u draws (%u indirect), %llu vertices since its last clear, "
                    "cleared to %g\n",
                    c.shape.width, c.shape.height, c.shape.samples > 1 ? " multisampled" : "",
                    c.depth == choice.depth && !choice.saved ? " = scene" : "", c.work.draws,
                    c.work.indirect, static_cast<unsigned long long>(c.work.vertices),
                    c.cleared_to);
        if (const auto& lost = frame_.watch.lost(); lost.depth)
            add("  LOST: %ux%u with %llu vertices, drawn and cleared in one list\n",
                lost.shape.width, lost.shape.height,
                static_cast<unsigned long long>(lost.work.vertices));
        out += "\npasses:\n";
        out += frame_.log.text(back, native(choice.depth));
        return out;
    }

    struct Touch {
        double at = 0;                  // when work on it was last submitted
        DWORD thread = 0;
        ID3D12CommandQueue* queue=nullptr;
        ID3D12CommandQueue* writer=nullptr;
        uint64_t picture=0;
    };

    ID3D12Device* const device_;        // outlives us
    // Of all that follows. Recursive: to let go of a depth buffer may be what destroys
    // it, and ReShade then tells us so at once. For the same reason what depth_gone()
    // uses is destroyed last.
    std::recursive_mutex mutex_;
    std::mutex view_mutex_;
    std::unordered_map<uint64_t,uint64_t> writable_views_;
    DepthSurvey survey_;
    unsigned missing_copies_=0,empty_routes_=0,private_probes_=0;
    uint64_t last_mismatches_=0;
    uint64_t submitted_=0;
    std::unordered_map<uint64_t,DepthOrder> order_;
    std::unordered_map<uint64_t,QueuePairOrder> routes_;
    std::vector<std::pair<uint64_t,QueuePairOrder::Submission>> outputs_;
    std::vector<ComPtr<ID3D12CommandQueue>> queues_;
    ID3D12CommandQueue *last_render_=nullptr,*last_present_=nullptr; // identity only
    uint64_t last_chain_=0;
    bool last_reversed_=false;
    std::vector<std::pair<uint64_t,Backup>> backups_;
    StampWriter12 stamps_;
    std::atomic<bool> armed_=false,active_=false;
    std::string selection_;
    bool published_=false,published_reversed_=false;
    uint32_t height_=0;
    std::vector<std::pair<uint64_t, PlaneState>> planes_;       // of every depth buffer
    std::vector<std::pair<uint64_t, Touch>> touched_;
    std::vector<std::pair<uint64_t, uint32_t>> layer_states_;   // what each was last put in
    BridgeProducer12 bridge_;
    bool opened_ = false;
    double retry_at_ = 0;
    Record frame_;                      // everything submitted since the last picture
    LayerWatch layer_watch_;
    bool reversed_ = false;
    int telling_ = 0;
    uint64_t pictures_ = 0, repeated_ = 0;
    uint32_t unsure_ = 0;
    unsigned skip_reported_=0;
    double sure_at_ = -1e9;
    uint32_t width_ = 0;                // of the last picture
    uint64_t main_ = 0, main_area_ = 0;
    double main_seen_ = -1e9;
    Ledger ledger_;
};

// --- ReShade's events -------------------------------------------------------

bool is_d3d12(api::device* device) { return device->get_api() == api::device_api::d3d12; }

Capture* capture_of(api::device* device) {
    return is_d3d12(device) ? device->get_private_data<Capture>() : nullptr;
}

ListState* list_of(api::command_list* list) {
    return is_d3d12(list->get_device()) ? list->get_private_data<ListState>() : nullptr;
}

void on_init_device(api::device* device) {
    guarded([&] {
        if (is_d3d12(device))
            device->create_private_data<Capture>(
                reinterpret_cast<ID3D12Device*>(static_cast<uintptr_t>(device->get_native())));
    });
}
void on_destroy_device(api::device* device) {
    guarded([&] {
        if (is_d3d12(device)) device->destroy_private_data<Capture>();
    });
}

void on_init_command_list(api::command_list* list) {
    guarded([&] {
        if (Capture* c = capture_of(list->get_device())) list->create_private_data<ListState>(*c);
    });
}
void on_destroy_command_list(api::command_list* list) {
    guarded([&] {
        if (list_of(list)) list->destroy_private_data<ListState>();
    });
}
void on_reset_command_list(api::command_list* list) {
    guarded([&] {
        if (ListState* s = list_of(list)) s->reset();
    });
}

void on_init_pipeline(api::device* device, api::pipeline_layout, uint32_t count,
                      const api::pipeline_subobject* parts, api::pipeline pipeline) {
    guarded([&] {
        Capture* c = capture_of(device);
        if (!c || !pipeline.handle) return;
        // What a description that says nothing means.
        uint8_t bits = kWrites | kTests;
        int compare = 0; // only an explicit depth state can establish a write
        bool graphics = false, compute = false;
        for (uint32_t i = 0; i < count; ++i) {
            compute = compute || (parts[i].type == api::pipeline_subobject_type::compute_shader &&
                                  parts[i].count);
            if (parts[i].type == api::pipeline_subobject_type::vertex_shader ||
                parts[i].type == api::pipeline_subobject_type::mesh_shader)
                graphics = graphics || parts[i].count != 0;
            if (!parts[i].count || !parts[i].data) continue;
            if (parts[i].type == api::pipeline_subobject_type::depth_stencil_state) {
                const auto& d = *static_cast<const api::depth_stencil_desc*>(parts[i].data);
                bits &= uint8_t(~(kWrites | kTests));
                if (d.depth_enable) bits |= kTests;
                if (d.depth_enable && d.depth_write_mask) bits |= kWrites;
                compare = int(d.depth_func) + 1;        // ReShade counts from zero
            } else if (parts[i].type == api::pipeline_subobject_type::blend_state) {
                const auto& b = *static_cast<const api::blend_desc*>(parts[i].data);
                if (b.blend_enable[0]) bits |= kBlends;
                if (!b.render_target_write_mask[0]) bits |= kMasked;
            }
        }
        if (graphics) c->pipelines.put(pipeline.handle, uint8_t(bits | compare << 4));
        else if (compute) c->pipelines.put(pipeline.handle, kCompute);
    });
}
void on_destroy_pipeline(api::device* device, api::pipeline pipeline) {
    guarded([&] {
        if (Capture* c = capture_of(device)) c->pipelines.remove(pipeline.handle);
    });
}

// Four channels, the last one for what is seen through. Smaller than any picture: no
// use to follow it.
bool may_hold_an_interface(ID3D12Resource* r) {
    const D3D12_RESOURCE_DESC d = r->GetDesc();
    return (d.Format == DXGI_FORMAT_R16G16B16A16_TYPELESS ||
            d.Format == DXGI_FORMAT_R16G16B16A16_FLOAT || d.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS || d.Format == DXGI_FORMAT_R8G8B8A8_UNORM ||
            d.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
            d.Format == DXGI_FORMAT_B8G8R8A8_TYPELESS || d.Format == DXGI_FORMAT_B8G8R8A8_UNORM ||
            d.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB) &&
           d.SampleDesc.Count == 1 && d.DepthOrArraySize == 1 && d.Width >= 320 &&
           d.Height >= 180;
}

void on_init_resource(api::device* device, const api::resource_desc& desc,
                      const api::subresource_data*, api::resource_usage usage,
                      api::resource resource) {
    guarded([&] {
        if (desc.type == api::resource_type::texture_2d &&
            (desc.usage & api::resource_usage::render_target) != api::resource_usage::undefined &&
            may_hold_an_interface(native(resource.handle)))
            if (Capture* c = capture_of(device))
                c->layers.put(resource.handle, Capture::kMayHold);
        if (desc.type != api::resource_type::texture_2d ||
            (desc.usage & api::resource_usage::depth_stencil) == api::resource_usage::undefined)
            return;
        if (Capture* c = capture_of(device)) c->depth_made(resource.handle, uint32_t(usage));
    });
}
void on_depth_view(api::device* device,api::resource resource,api::resource_usage usage,
                   const api::resource_view_desc&,api::resource_view view) {
    if (!view.handle || (usage & api::resource_usage::depth_stencil)==api::resource_usage::undefined)
        return;
    guarded([&] {
        if (auto* c=capture_of(device))
            c->depth_view(view.handle,usage==api::resource_usage::depth_stencil ? resource.handle : 0);
    });
}
void on_remove_view(api::device* device,api::resource_view view) {
    guarded([&] { if (auto* c=capture_of(device)) c->depth_view(view.handle,0); });
}
void on_destroy_resource(api::device* device, api::resource resource) {
    guarded([&] {
        Capture* c = capture_of(device);
        uint8_t bits;
        if (c && c->depths.get(resource.handle, bits)) c->depth_gone(resource.handle);
        if (c && c->layers.get(resource.handle, bits)) c->layer_gone(resource.handle);
    });
}
// What is shown is never a layer, and must not be held: the game could not resize it.
void on_init_swapchain(api::swapchain* chain, bool) {
    guarded([&] {
        Capture* c = capture_of(chain->get_device());
        for (uint32_t i = 0; c && i < chain->get_back_buffer_count(); ++i)
            c->layers.put(chain->get_back_buffer(i).handle, Capture::kShown);
    });
}

// Is the whole of it drawn on, and not one of its smaller copies?
bool over_all_of_the_layer(const ListState& s) {
    return s.layer && s.view.x <= 0 && s.view.y <= 0 && s.view.width >= s.layer_width &&
           s.view.height >= s.layer_height;
}

void bind(api::command_list* list, ListState& s, uint32_t count,
          const api::resource_view* targets, api::resource_view depth, bool allow_checkpoint=false) {
    const uint64_t next=depth.handle ? list->get_device()->get_resource_from_view(depth).handle : 0;
    if (allow_checkpoint && s.depth!=next) {
        s.capture.after_write(list,s);
        s.capture.checkpoint(list,s);
    }
    s.target_count = (std::min)(count, 4u);
    // Now: the game may put another view in the same place right after.
    for (uint32_t i = 0; i < s.target_count; ++i)
        s.targets[i] = diary_on && targets[i].handle
                           ? list->get_device()->get_resource_from_view(targets[i]).handle
                           : 0;
    s.depth = next ? s.record.introduce(next) : 0;
    s.writable_view=s.depth && (s.capture.seeking() || diary_on) && s.capture.writable(depth.handle,s.depth);
    s.record.watch.bind(s.depth);

    s.layer = 0;
    s.shown = 0;
    s.elsewhere = false;
    std::fill(std::begin(s.spoiled), std::end(s.spoiled), 0);
    const bool alone = count == 1 && !s.depth;
    for (uint32_t i = 0; i < (std::min)(count, 4u); ++i) {
        if (!targets[i].handle) continue;
        const uint64_t target = list->get_device()->get_resource_from_view(targets[i]).handle;
        uint8_t bits;
        if (!s.capture.layers.get(target, bits)) {
            s.elsewhere = true;
        } else if (bits == Capture::kShown) {
            s.shown=target;
        } else if (bits == Capture::kMayHold && !alone) {
            s.elsewhere = true;
            s.spoiled[i] = target;
        } else if (bits == Capture::kMayHold) {
            const D3D12_RESOURCE_DESC d = native(target)->GetDesc();
            s.layer = target;
            s.layer_width = float(d.Width);
            s.layer_height = float(d.Height);
        }
    }
}

// What this draw means for the textures that may hold an interface.
void tell_layers(ListState& s, uint64_t vertices) {
    using What = LayerWatch::What;
    if (s.target_count && (s.pipeline & kMasked)) return;
    for (const uint64_t id : s.spoiled)
        if (id) s.record.layer(id, What::Covered);
    if (s.elsewhere) s.record.layer(0, What::Elsewhere, s.view.width);
    if (over_all_of_the_layer(s))
        s.record.layer(s.layer, s.pipeline & kBlends || vertices != 3 ? What::Laid
                                                                      : What::Covered);
}

void on_bind_targets(api::command_list* list, uint32_t count, const api::resource_view* targets,
                     api::resource_view depth) {
    guarded([&] {
        if (ListState* s = list_of(list)) bind(list,*s,count,targets,depth,true);
    });
}

void on_close_list(api::command_list* list) {
    guarded([&] {
        if (auto* s=list_of(list)) {
            s->capture.after_write(list,*s);
            s->capture.checkpoint(list,*s);
        }
    });
}

void clear_depth(ListState& s, uint64_t id, float value) {
    if (s.recent_write==id) s.recent_write=0;
    s.record.watch.clear(id, value);
    s.record.worked_on(id, kWritten);
    if (!diary_on) return;
    char text[48];
    std::snprintf(text, sizeof text, "clear depth to %g:", value);
    s.record.log.note(text, native(id));
}

bool on_begin_pass(api::command_list* list, uint32_t count,
                   const api::render_pass_render_target_desc* targets,
                   const api::render_pass_depth_stencil_desc* depth, api::render_pass_flags flags) {
    guarded([&] {
        ListState* s = list_of(list);
        if (!s) return;
        api::resource_view views[4] = {};
        for (uint32_t i = 0; i < count && i < 4; ++i) views[i] = targets[i].view;
        bind(list, *s, count, views, depth ? depth->view : api::resource_view{});
        s->suspending=(flags & api::render_pass_flags::suspend)!=api::render_pass_flags::none;
        s->dropped_at_end =
            s->depth && depth->depth_store_op == api::render_pass_store_op::discard;
        if (s->depth && (flags & api::render_pass_flags::resume)==api::render_pass_flags::none) {
            if (depth->depth_load_op == api::render_pass_load_op::clear) {
                s->capture.preserve(list,*s,s->depth,DepthSite::BeforeClear);
                clear_depth(*s, s->depth, depth->clear_depth);
            } else if (depth->depth_load_op == api::render_pass_load_op::discard) {
                s->recent_write=0;
                s->record.worked_on(s->depth,kDiscard);
                s->record.watch.clear(s->depth,-1.0f);
            }
        }
        s->in_pass=true;
        if (s->layer && targets[0].load_op == api::render_pass_load_op::clear)
            s->record.layer(s->layer, LayerWatch::What::Emptied, targets[0].clear_color[3]);
    });
    return false;
}
bool on_clear_target(api::command_list* list, api::resource_view view, const float color[4],
                     uint32_t rects, const api::rect*) {
    guarded([&] {
        ListState* s = view.handle && !rects ? list_of(list) : nullptr;
        if (!s) return;
        const uint64_t id = list->get_device()->get_resource_from_view(view).handle;
        uint8_t bits;
        if (!s->capture.layers.get(id, bits) || bits != Capture::kMayHold) return;
        s->record.layer(id, LayerWatch::What::Emptied, color[3]);
        if (!diary_on) return;
        char text[80];
        std::snprintf(text, sizeof text, "clear to %g, %g, %g, %g:", color[0], color[1],
                      color[2], color[3]);
        s->record.log.note(text, native(id));
    });
    return false;
}
bool on_end_pass(api::command_list* list) {
    guarded([&] {
        ListState* s = list_of(list);
        if (!s) return;
        // What it held is gone, as after a clear, and nothing tells what is there now.
        if (s->suspending) {
            // No copy or transition between suspended and resumed passes.
            s->recent_write=0;
        } else if (s->dropped_at_end) {
            s->recent_write=0;
            s->record.worked_on(s->depth,kDiscard);
            s->record.watch.clear(s->depth, -1.0f);
        }
        s->dropped_at_end = false;
        s->suspending=false;
        s->in_pass=false;
        bind(list, *s, 0, nullptr, {});
    });
    return false;
}

bool on_clear_depth(api::command_list* list, api::resource_view view, const float* depth,
                    const uint8_t*, uint32_t rects, const api::rect* rect) {
    guarded([&] {
        ListState* s = depth && view.handle ? list_of(list) : nullptr;
        if (!s) return;
        const uint64_t id =
            s->record.introduce(list->get_device()->get_resource_from_view(view).handle);
        if (!id) return;
        if (rects) {
            // Part of it, which says nothing; or all of it, said the long way.
            const D3D12_RESOURCE_DESC d = native(id)->GetDesc();
            if (rects != 1 || !rect || rect->left > 0 || rect->top > 0 ||
                rect->right < int32_t(d.Width) || rect->bottom < int32_t(d.Height)) {
                if (s->recent_write==id) s->recent_write=0;
                s->record.worked_on(id,kInvalidate);
                return;
            }
        }
        s->capture.preserve(list,*s,id,DepthSite::BeforeClear);
        clear_depth(*s, id, *depth);
    });
    return false;
}

void on_bind_pipeline(api::command_list* list, api::pipeline_stage, api::pipeline pipeline) {
    guarded([&] {
        ListState* s = list_of(list);
        if (!s) return;
        uint8_t bits;
        if (!s->capture.pipelines.get(pipeline.handle, bits)) {
            s->kind = ListState::Kind::Unknown;
        } else if (bits == kCompute) {
            s->kind = ListState::Kind::Computes;
        } else {
            s->kind = ListState::Kind::Draws;
            s->pipeline = bits;
        }
    });
}

void on_bind_viewports(api::command_list* list, uint32_t first, uint32_t count,
                       const api::viewport* views) {
    guarded([&] {
        ListState* s = !first && count ? list_of(list) : nullptr;
        if (!s) return;
        s->view = views[0];
        s->record.watch.set_range({views[0].min_depth, views[0].max_depth});
    });
}

void on_barrier(api::command_list* list, uint32_t count, const api::resource* resources,
                const api::resource_usage* from, const api::resource_usage* to) {
    guarded([&] {
        ListState* s = list_of(list);
        if (!s) return;
        for (uint32_t i = 0; i < count; ++i) {
            // Not a change of state: another resource takes the place in memory, or this
            // one begins there.
            if (from[i] == api::resource_usage::undefined) {
                s->recent_write=0;
                s->record.worked_on(resources[i].handle,kAlias);
                ++s->record.aliases;
                continue;
            }
            uint8_t bits;
            if (from[i] == to[i] || !resources[i].handle) continue;
            if (s->recent_write==resources[i].handle) s->recent_write=0;
            if (s->capture.layers.get(resources[i].handle, bits)) {
                of(s->record.layer_states, resources[i].handle) = uint32_t(to[i]);
                continue;
            }
            if (!s->capture.depths.get(resources[i].handle, bits)) continue;
            s->record.moves.push_back(
                {resources[i].handle, uint32_t(from[i]), uint32_t(to[i])});
            s->record.aliases = 0;
            if (diary_on) {
                char text[64];
                std::snprintf(text, sizeof text, "depth from 0x%X to 0x%X:", uint32_t(from[i]),
                              uint32_t(to[i]));
                s->record.log.note(text, native(resources[i].handle));
            }
        }
    });
}

void drawn(api::command_list* list, uint64_t vertices, uint32_t indirect) {
    guarded([&] {
        ListState* s = list_of(list);
        if (!s) return;
        // The last depth writer can be followed by a read-only draw on the
        // same DSV, then a barrier. This pre-draw callback is the last safe
        // point before the transition, which ReShade reports after the fact.
        if (s->recent_write && !(s->pipeline & kWrites) && s->kind==ListState::Kind::Draws)
            s->capture.after_write(list,*s);
        // A direct zero vertex/index/instance count cannot overwrite an
        // earlier snapshot. ExecuteIndirect is different: its CPU vertex
        // count is unknown, even when it actually renders geometry.
        if (!vertices && !indirect) {
            if (diary_on) s->record.log.note("empty direct draw ignored");
            return;
        }
        ++s->record.draws;
        if (s->shown && !(s->pipeline & kMasked)) s->record.output=s->shown;
        tell_layers(*s, vertices);
        if (!s->depth) {
            ++s->loose_draws;
        } else if (s->pipeline & kWrites) {
            if (indirect) s->record.watch.draw_indirect(indirect);
            else s->record.watch.draw(vertices);
            s->record.worked_on(s->depth, kDrawnWith);
            s->record.aliases = 0;
            const int compare = s->pipeline >> 4;
            if (s->writable_view && compare &&
                s->kind==ListState::Kind::Draws && (s->pipeline & kTests))
                s->recent_write=s->depth;
            if (compare == D3D12_COMPARISON_FUNC_GREATER ||
                compare == D3D12_COMPARISON_FUNC_GREATER_EQUAL)
                ++of(s->record.greater, s->depth);
            else if (compare == D3D12_COMPARISON_FUNC_LESS ||
                     compare == D3D12_COMPARISON_FUNC_LESS_EQUAL)
                --of(s->record.greater, s->depth);
        }
        if (!diary_on) return;
        PassLog::State state;
        state.gpu_counted=indirect!=0;
        state.target_count = int(s->target_count);
        for (uint32_t i = 0; i < s->target_count; ++i)
            state.targets[i] = surface_of(s->targets[i]);
        state.depth = surface_of(s->depth);
        state.blend = (s->pipeline & kBlends) != 0;
        state.masked = s->target_count && (s->pipeline & kMasked);
        if (s->depth) {
            state.test = (s->pipeline & kTests) != 0;
            state.write = (s->pipeline & kWrites) != 0;
            state.depth_view=s->writable_view ? PassLog::State::DepthView::Writable :
                                                 PassLog::State::DepthView::Unconfirmed;
            state.compare = state.test ? s->pipeline >> 4 : 0;
        }
        const float view[6] = {s->view.x,      s->view.y,         s->view.width,
                               s->view.height, s->view.min_depth, s->view.max_depth};
        std::copy(std::begin(view), std::end(view), state.view);
        s->record.log.pass(state, vertices);
    });
}

bool on_draw(api::command_list* list, uint32_t vertices, uint32_t instances, uint32_t, uint32_t) {
    drawn(list, uint64_t(vertices) * instances, 0);
    return false;
}
bool on_draw_indexed(api::command_list* list, uint32_t indices, uint32_t instances, uint32_t,
                     int32_t, uint32_t) {
    drawn(list, uint64_t(indices) * instances, 0);
    return false;
}
bool on_mesh(api::command_list* list, uint32_t, uint32_t, uint32_t) {
    drawn(list, 0, 1);
    return false;
}
bool on_dispatch(api::command_list* list, uint32_t, uint32_t, uint32_t) {
    guarded([&] {
        ListState* s = list_of(list);
        if (!s) return;
        s->capture.after_write(list,*s);
        if (!diary_on) return;
        PassLog::State state;
        state.compute = true;
        s->record.log.pass(state, 0);
    });
    return false;
}
bool on_indirect(api::command_list* list, api::indirect_command type, api::resource, uint64_t,
                 uint32_t count, uint32_t) {
    // Direct3D 12 does not say what an indirect command is: the pipeline does. How many
    // there really are is only known to the card; `count` is the most there can be.
    const ListState* s = list_of(list);
    if (!s) return false;
    if (type != api::indirect_command::dispatch && type != api::indirect_command::dispatch_rays &&
        s->kind == ListState::Kind::Draws)
        drawn(list, 0, std::clamp(count, 1u, 64u));
    else
        on_dispatch(list, 0, 0, 0);
    return false;
}

void note_copy(api::command_list* list, const char* what, api::resource from, api::resource to) {
    guarded([&] {
        ListState* s = to.handle ? list_of(list) : nullptr;
        uint8_t bits;
        if (s && s->capture.layers.get(to.handle,bits) && bits==Capture::kShown)
            s->record.output=to.handle;
        if (s && diary_on && native(to.handle)->GetDesc().Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D)
            s->record.log.note(what, native(from.handle), " ->", native(to.handle));
    });
}
void watch_depth_copy(api::command_list* list, api::resource from) {
    guarded([&] {
        ListState* s=from.handle ? list_of(list) : nullptr;
        uint8_t bits;
        if (s && s->capture.seeking() && s->capture.depths.get(from.handle,bits)) {
            const auto id=s->record.introduce(from.handle);
            s->capture.preserve(list,*s,id,DepthSite::BeforeChange,D3D12_RESOURCE_STATE_COPY_SOURCE);
        }
    });
}
bool on_copy(api::command_list* list, api::resource from, api::resource to) {
    watch_depth_copy(list,from);
    note_copy(list, "copy", from, to);
    return false;
}
bool on_copy_region(api::command_list* list, api::resource from, uint32_t subresource,
                    const api::subresource_box*, api::resource to, uint32_t,
                    const api::subresource_box*, api::filter_mode) {
    if (!subresource) watch_depth_copy(list,from);
    note_copy(list, "copy part of", from, to);
    return false;
}

void on_execute_list(api::command_queue* queue, api::command_list* list) {
    guarded([&] {
        Capture* c = capture_of(queue->get_device());
        ListState* s = c ? list_of(list) : nullptr;
        if (s) c->submit(*s,reinterpret_cast<ID3D12CommandQueue*>(uintptr_t(queue->get_native())));
    });
}
void on_destroy_queue(api::command_queue* queue) {
    guarded([&] {
        if (auto* c=capture_of(queue->get_device()))
            c->queue_gone(reinterpret_cast<ID3D12CommandQueue*>(uintptr_t(queue->get_native())));
    });
}

// A bundle: it draws into what the list has bound.
void on_execute_bundle(api::command_list* list, api::command_list* bundle) {
    guarded([&] {
        ListState *s = list_of(list), *b = s ? list_of(bundle) : nullptr;
        if (!s || !b) return;
        s->record.draws += b->record.draws;
        if (s->depth && b->loose_draws && (b->pipeline & kWrites)) {
            s->record.worked_on(s->depth,kDrawnWith);
            s->record.watch.draw_indirect(b->loose_draws);
        }
    });
}

void on_destroy_swapchain(api::swapchain* chain, bool) {
    guarded([&] {
        Capture* c = capture_of(chain->get_device());
        if (!c) return;
        for (uint32_t i = 0; i < chain->get_back_buffer_count(); ++i)
            c->layers.remove(chain->get_back_buffer(i).handle);
        c->let_go();
    });
}

void on_present(api::command_queue* queue, api::swapchain* chain, const api::rect*,
                const api::rect*, uint32_t, const api::rect*) {
    guarded([&] {
        Capture* c = capture_of(chain->get_device());
        ID3D12Resource* back = c ? native(chain->get_current_back_buffer().handle) : nullptr;
        if (back)
            c->present(reinterpret_cast<ID3D12CommandQueue*>(
                           static_cast<uintptr_t>(queue->get_native())),
                       chain->get_native(), back, color_space_of(chain));
    });
}

}  // namespace

void register_d3d12() {
    using reshade::addon_event;
    reshade::register_event<addon_event::init_device>(on_init_device);
    reshade::register_event<addon_event::destroy_device>(on_destroy_device);
    reshade::register_event<addon_event::init_command_list>(on_init_command_list);
    reshade::register_event<addon_event::destroy_command_list>(on_destroy_command_list);
    reshade::register_event<addon_event::reset_command_list>(on_reset_command_list);
    reshade::register_event<addon_event::close_command_list>(on_close_list);
    reshade::register_event<addon_event::init_pipeline>(on_init_pipeline);
    reshade::register_event<addon_event::destroy_pipeline>(on_destroy_pipeline);
    reshade::register_event<addon_event::init_resource>(on_init_resource);
    reshade::register_event<addon_event::init_resource_view>(on_depth_view);
    reshade::register_event<addon_event::destroy_resource_view>(on_remove_view);
    reshade::register_event<addon_event::destroy_resource>(on_destroy_resource);
    reshade::register_event<addon_event::bind_render_targets_and_depth_stencil>(on_bind_targets);
    reshade::register_event<addon_event::begin_render_pass>(on_begin_pass);
    reshade::register_event<addon_event::end_render_pass>(on_end_pass);
    reshade::register_event<addon_event::clear_depth_stencil_view>(on_clear_depth);
    reshade::register_event<addon_event::clear_render_target_view>(on_clear_target);
    reshade::register_event<addon_event::bind_pipeline>(on_bind_pipeline);
    reshade::register_event<addon_event::bind_viewports>(on_bind_viewports);
    reshade::register_event<addon_event::barrier>(on_barrier);
    reshade::register_event<addon_event::draw>(on_draw);
    reshade::register_event<addon_event::draw_indexed>(on_draw_indexed);
    reshade::register_event<addon_event::dispatch>(on_dispatch);
    reshade::register_event<addon_event::dispatch_mesh>(on_mesh);
    reshade::register_event<addon_event::draw_or_dispatch_indirect>(on_indirect);
    reshade::register_event<addon_event::copy_resource>(on_copy);
    reshade::register_event<addon_event::copy_texture_region>(on_copy_region);
    reshade::register_event<addon_event::execute_command_list>(on_execute_list);
    reshade::register_event<addon_event::destroy_command_queue>(on_destroy_queue);
    reshade::register_event<addon_event::execute_secondary_command_list>(on_execute_bundle);
    reshade::register_event<addon_event::init_swapchain>(on_init_swapchain);
    reshade::register_event<addon_event::destroy_swapchain>(on_destroy_swapchain);
    reshade::register_event<addon_event::present>(on_present);
}

}  // namespace sj3d
