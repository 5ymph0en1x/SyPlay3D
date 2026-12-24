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
#include <cassert>
#include <cstdio>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "addon/address_table.h"
#include "addon/common.h"
#include "addon/continuity_observer.h"
#include "addon/depth_order.h"
#include "addon/scene_pass.h"
#include "addon/depth_survey.h"
#include "bridge/recipe_channel.h"
#include "addon/depth_follow.h"
#include "bridge/depth_lifecycle_log.h"
#include "addon/frame_watch.h"
#include "addon/layer_watch.h"
#include "addon/kept_watch.h"
#include "addon/parts_watch.h"
#include "addon/nanite_eyes.h"
#include "addon/pass_log.h"
#include "addon/step_trace.h"
#include "addon/weapon_eyes.h"
#include "addon/plane_state.h"
#include "bridge/producer12.h"
#include "bridge/depth_copy.h"

namespace sj3d {
namespace {

using Microsoft::WRL::ComPtr;
namespace api = reshade::api;

// The engine asked how a picture is made.
std::atomic<bool> diary_on = false;
// And, with it, where in that picture a colour is born.
enum class Steps { off, learning, taking, before_only };
std::atomic<Steps> steps_on = Steps::off;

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
    bool needs_stamp=false,early=false;
};

struct Backup {
    uint64_t armed_until=0;
    uint64_t before_clear_until=0,early_until=0;
    ComPtr<ID3D12Resource> texture;
    uint64_t bytes=0;
    bool across_lists=false;
    SplitCapture split;
    RecurringTail tail;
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
    // The pictures as the game had them when it kept copies: ours of them, taken there,
    // in the order of the Kept events that name them.
    std::vector<ComPtr<ID3D12Resource>> cleans;
    void layer(uint64_t id, LayerWatch::What what, float value = 0, uint64_t on = 0,
               bool blended = false) {
        const LayerWatch::Event e{id, what, value, on, blended};
        if (!layers.empty() && layers.back() == e) return;
        if (id) keep_layer(id);
        layers.push_back(e);
    }
    // A picture put together from its views: what happens to those that may be it, and
    // our twins that got a view with it, which live as long as a list that writes them.
    std::vector<PartsWatch::Event> parts;
    std::vector<ComPtr<ID3D12Resource>> twins;
    bool numbered = false;              // a view was copied here with its number, see OrderProof
    // The steps looked at (StepTrace), and where their rows go.
    std::vector<int> steps;
    ComPtr<ID3D12Resource> steps_in;
    std::vector<Move> turns;            // the changes of state they would be told by
    void part(const PartsWatch::Event& e) {
        if (parts.empty() || !(parts.back() == e)) parts.push_back(e);
    }
    void keep_twin(const ComPtr<ID3D12Resource>& twin) {
        if (std::find(twins.begin(), twins.end(), twin) == twins.end()) twins.push_back(twin);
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
    BundleWork loose;
    bool bound_pipeline=false;
    uint32_t target_count = 0;
    uint64_t targets[4] = {};           // only known while a picture is being told
    bool untouched = false;             // the first of them: not drawn on yet since it was bound
    uint64_t depth = 0;
    uint64_t shown = 0;
    bool writable_view = false;
    uint64_t recent_write = 0;
    // A possible same-list clear/write/read sequence. ReShade does not
    // identify planes. Consume it only after the entire barrier call.
    uint64_t early_read=0;
    unsigned read_planes=0;
    bool submitted=false;
    // The only target, if it may hold an interface.
    uint64_t layer = 0;
    float layer_width = 0, layer_height = 0;
    bool elsewhere = false;             // other targets, the shown picture apart
    uint64_t elsewhere_on = 0;          // the first of them
    uint64_t spoiled[4] = {};           // those that could have held one, if bound alone
    bool veil = false;                  // one of them, beside the picture and nothing else:
                                        // a menu blurs what is behind it, and goes on
    // A game's own two views: the targets that may be the picture it puts together.
    PartsWatch::Event canvas[4] = {};
    uint32_t canvases = 0;
    bool canvas_told = false;           // several at once: said once, with the first draw
    bool dropped_at_end = false;        // the render pass does not keep its depth
    bool suspending = false;
    bool in_pass = false;
    api::viewport view = {};
    WeaponEyes::Bound held;             // for what the player holds: only with two views
    NaniteEyes::Work work;              // and what its compute shaders have bound

    explicit ListState(Capture& c) : capture(c) {}
    void reset() {
        submitted=false;
        record.output=shown=0;
        record.watch.reset();
        record.moves.clear();
        record.cuts.clear();
        record.greater.clear();
        record.log.clear();
        record.draws = record.aliases = target_count = 0;
        loose={};
        bound_pipeline=false;
        pipeline = kWrites | kTests;
        kind = Kind::Unknown;
        depth = layer = 0;
        writable_view=false;
        recent_write=early_read=0;
        read_planes=0;
        elsewhere = false;
        std::fill(std::begin(spoiled), std::end(spoiled), 0);
        dropped_at_end = false;
        suspending = false;
        in_pass = false;
        record.kept.clear();
        record.layers.clear();
        record.layer_states.clear();
        record.kept_layers.clear();
        record.cleans.clear();
        record.parts.clear();
        record.twins.clear();
        record.numbered = false;
        record.steps.clear();
        record.steps_in.Reset();
        record.turns.clear();
        untouched = false;
        canvases = 0;
        elsewhere_on = 0;
        view = {};
        held.reset();
        work.reset();
    }
};

// One per Direct3D device.
class __declspec(uuid("e2d9a7c4-61b8-4f7a-8c35-0a9f6e1d2b73")) Capture {
public:
    explicit Capture(ID3D12Device* device) : weapon(device), pieces(device), device_(device) {}

    WeaponEyes weapon;                  // what the player holds, in a game with two views
    NaniteEyes pieces;                  // and what of it the card finds by itself
    AddressTable steps_of;              // the compute pipelines that do so, and light it

    AddressTable pipelines;             // what each does
    AddressTable depths;                // the depth buffers there are
    // The textures that may hold an interface, and those that are shown.
    AddressTable layers;
    static constexpr uint8_t kMayHold = 1, kShown = 2;
    // A game's own two views: the pictures it may put together, while they live.
    AddressTable sheets;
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

    void depth_made(uint64_t id, uint32_t usage,const api::resource_desc& desc) {
        depths.put(id, 1);
        const std::lock_guard lock(mutex_);
        auto& plane=of(planes_,id);
        plane.start(usage);
        plane.id=++lifetimes_;
        plane.born=GetTickCount64();
        plane.width=desc.texture.width;
        plane.height=desc.texture.height;
        plane.format=uint32_t(desc.texture.format);
        plane.samples=desc.texture.samples;
        plane.watched=false;
    }
    void depth_gone(uint64_t id) {
        depths.remove(id);
        {
            const std::lock_guard lock(view_mutex_);
            std::erase_if(writable_views_,[id](const auto& entry){return entry.second==id;});
        }
        const std::lock_guard lock(mutex_);
        // Releasing the last reference can re-enter here during teardown.
        // Never consult the bridge or the native resource in this callback.
        if (life_generation_) {
            for (const auto& [key,plane]:planes_) if (key==id && plane.watched) {
                DepthFrame event;
                event.generation=life_generation_;
                event.tick=GetTickCount64();
                event.picture=pictures_;
                event.delivery=DepthDelivery::Destroy;
                plane.identify(event.surfaces[event.count++]);
                life_.push(event);
                break;
            }
        }
        if (focus_==id) focus_=0;
        std::erase_if(planes_, [id](const auto& s) { return s.first == id; });
        std::erase_if(touched_, [id](const auto& s) { return s.first == id; });
        route_trace_.destroy(id);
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
        for (auto& lane:lanes_) if (lane.first==uintptr_t(queue)) lane={};
        route_trace_.queues("queue-destroyed");
        // An idle challenger may also hold votes for the departing queue.
        survey_.forget_queues();
        survey_.end_recovery();
        last_render_=last_present_=nullptr;
        std::erase_if(queues_,[&](const auto& q){return q.Get()==queue;});
        std::erase_if(outputs_,[&](const auto& item){return item.second.queue==uintptr_t(queue);});
        std::erase_if(routes_,[&](const auto& item){return item.second.last.queue==uintptr_t(queue);});
    }

    // A barrier alone does not identify a plane. finish_read requires
    // complete evidence before using a shader-readable checkpoint.
    // An explicit clear, in contrast, guarantees DEPTH_WRITE for plane 0.
    // A game copy from that plane already guarantees COPY_SOURCE.
    void preserve(api::command_list* list,ListState& s,uint64_t id,DepthSite site,
                  D3D12_RESOURCE_STATES state=D3D12_RESOURCE_STATE_DEPTH_WRITE,bool early=false) {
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
        if (early && (!store.stamp_copies || !store.early_until || store.early_until<pictures_)) return;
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
        cut.needs_stamp=gpu_only || early;
        cut.early=early;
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

    // Capture a competing surface at the first safe command following
    // its transition, before later passes can alias or clear its memory.
    void finish_read(api::command_list* list,ListState& s) {
        const auto id=std::exchange(s.early_read,uint64_t{0});
        if (!id || s.in_pass || s.record.aliases || !seeking()) return;
        const auto* work=s.record.watch.content(id);
        if (!work || !work->cleared || work->work.score()<kSceneScore) return;
        const auto format=family_of(native(id)->GetDesc().Format).typeless;
        const bool stencil=format==DXGI_FORMAT_R32G8X24_TYPELESS || format==DXGI_FORMAT_R24G8_TYPELESS;
        // A single anonymous barrier on a two-plane texture is ambiguous.
        // Require independent, identical exits from DEPTH_WRITE for both.
        if (s.read_planes!=(stencil ? 2u : 1u)) return;
        preserve(list,s,id,DepthSite::AfterWrite,
                 D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
                 D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,true);
    }

    // The clear and the last geometry often live on different command lists.
    // A graphics command with an explicitly writing PSO AND a writable DSV
    // uses DEPTH_WRITE. The callback precedes the command, so defer the
    // copy to the next dispatch, rebind or list close. With no local barrier
    // the copy is provisional until the writer's predecessors are submitted.
    void after_write(api::command_list* list,ListState& s) {
        if (s.early_read) finish_read(list,s);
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
                auto& invalid=routes_[m.id];
                if (m.to==kDiscard) ++invalid.discards;
                else ++invalid.partials;
                invalid.invalidate(m.to==kDiscard?"discarded depth":"partial clear");
                continue;
            }
            auto& history=order_[m.id];
            if (m.to==kSplitCopy || m.to==kLocalCopy) {
                if (m.to==kSplitCopy) history.snapshot(lane,serial);
                const bool stamped_writer=m.to==kSplitCopy && !replay &&
                    std::any_of(list.record.cuts.begin(),list.record.cuts.end(),[&](const auto& cut) {
                        return cut.first==m.id && cut.second.site==DepthSite::AcrossLists &&
                               cut.second.stamp && cut.second.scene.work.draws;
                    });
                routes_[m.id].checkpoint(submission,m.to==kSplitCopy ?
                    history.scene_pass(lane) : DepthOrder::Chain{},stamped_writer);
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
                route.draw(submission);
                state.drawn();
                history.draw(lane,serial);
            } else {
                ++route.clears;
                route.scene_copy=0;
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
        const int first_clean = int(frame_.cleans.size());
        frame_.cleans.insert(frame_.cleans.end(), list.record.cleans.begin(),
                             list.record.cleans.end());
        for (const LayerWatch::Event& e : list.record.layers) {
            using What = LayerWatch::What;
            layer_watch_.add(e, e.id ? float(native(e.id)->GetDesc().Width) : 0.0f);
            // The same, for the picture a game keeps before it lays its interface.
            if (e.what == What::Laid || e.what == What::Covered) kept_watch_.drawn(e.id);
            else if (e.what == What::Kept) kept_watch_.kept(e.on, first_clean + int(e.value));
            else if (e.what == What::Stood) kept_watch_.stood(e.on);
            else if ((e.what == What::Elsewhere || e.what == What::Final) && e.on)
                kept_watch_.drew(e.on, e.value, e.blended);
        }
        for (const PartsWatch::Event& e : list.record.parts) parts_watch_.add(e, lane);
        for (const auto& twin : list.record.twins) frame_.keep_twin(twin);
        frame_.steps.insert(frame_.steps.end(), list.record.steps.begin(), list.record.steps.end());
        // ReShade does not tell the two halves of a change of state: a change that comes
        // twice in a row is one, and nothing may be copied between them.
        for (const Move& turn : list.record.turns) {
            Move& last = of(turned_, turn.id);
            split_ = split_ || (last.id == turn.id && last.from == turn.from && last.to == turn.to);
            last = turn;
        }
        for (const auto& [id, state] : list.record.layer_states) of(layer_states_, id) = state;
        frame_.draws += list.record.draws;
        frame_.aliases = list.record.moves.empty() ? frame_.aliases + list.record.aliases
                                                   : list.record.aliases;
        frame_.forget();
        if (diary_on) frame_.log.append(list.record.log, true);
    }

    void present(ID3D12CommandQueue* queue, uint64_t chain, int rank, ID3D12Resource* back,
                 ColorSpace space,uint32_t raw_space) {
        LARGE_INTEGER stamp;
        QueryPerformanceCounter(&stamp);
        const D3D12_RESOURCE_DESC desc = back->GetDesc();
        // Held until our copy is submitted: what the game submits meanwhile waits, and
        // comes after it, with the depth's next state.
        const std::lock_guard lock(mutex_);
        const auto previous=chains_.current();
        if (!chains_.accept(chain,desc.Width*desc.Height,rank,now_ms())) return;
        if (previous && previous!=chain) {
            boundary(DepthDelivery::Reset);
            route_trace_.reset("swapchain-changed");
            // Discard the mixed handover frame even at identical resolutions.
            active_=false;
            ++signal_epoch_;
            reset_observers();
            survey_.reset();
            end_picture();
            return;
        }
        // Even a display-only frame may contain a clear or a transition.
        // Never carry those events into the next picture's history.
        if (!frame_.draws) {
            if (!routes_.empty()) boundary(DepthDelivery::NoDraw);
            end_picture();
            ++repeated_;
            return;
        }
        ++pictures_;
        shown_is(desc);
        if (!opened_) open();
        FrameWatch::Choice choice = frame_.watch.choose();
        if (choice.depth && choice.cleared_to >= 0.0f) reversed_ = choice.cleared_to < 0.5f;
        else if (choice.depth && of(frame_.greater, choice.depth))
            reversed_ = of(frame_.greater, choice.depth) > 0;
        const bool wanted = opened_ && bridge_.wanted();
        life_generation_=wanted && life_ready_ ? bridge_.engine_generation() : 0;
        route_trace_.frame(wanted?bridge_.engine_generation():0,pictures_);
        if (width_!=desc.Width || height_!=desc.Height || active_!=wanted) {
            route_trace_.reset(active_!=wanted?"capture-state-changed":"size-changed");
            boundary(DepthDelivery::Reset);
            ++signal_epoch_;
            reset_observers();
            survey_.reset();
            skip_reported_=0;
            for (auto& b:backups_) b.second.armed_until=b.second.before_clear_until=b.second.early_until=0;
            frame_.cuts.clear();
        }
        active_=wanted;
        if (telling_==1) {
            selection_.clear();
            status_=DepthStatus::Interrupted;
            published_=false;
        }
        if (wanted && width_==desc.Width && height_==desc.Height)
            publish(queue, choice, back, stamp.QuadPart, space,raw_space,desc);

        // Lists recorded before the question say nothing: the second picture is told.
        // Asked for while a picture was being told for another reason: told anew, with them.
        if (telling_ && steps_on == Steps::off) want_steps(4);
        if (telling_ == 1) {
            told_text_ = diary(choice, back, desc, space);
            if (steps_on != Steps::off) steps_.close(queue, frame_.steps);
            diary_on = false;
            steps_on = Steps::off;
        }
        if (own_views_mode()) {
            const float share = own_views_weapon(weapon.meshes() + pieces.pieces());
            weapon.presented(share, pieces.pieces() > 0);
            pieces.presented(share);
            for (const std::string& news : {weapon.news(), pieces.news()})
                if (!news.empty()) say(reshade::log::level::info, news);
        }
        steps_.presented();
        // The steps are read once the card is done with them, some pictures later.
        std::string steps;
        if (!told_text_.empty() && (!steps_.waiting() || steps_.read(steps))) {
            const size_t passes = told_text_.find("\npasses:\n");
            if (!steps.empty() && passes != std::string::npos)
                told_text_.insert(passes, "\n" + steps + (split_ ? "  (this game changes states in two halves: nothing is looked at once written)\n" : ""));
            bridge_.write_diary(told_text_);
            told_text_.clear();
        }
        if (telling_) {
            // One picture to learn how the game changes states, before those looked at.
            if (telling_ == 3 && steps_on == Steps::learning) steps_on = split_ ? Steps::before_only : Steps::taking;
            --telling_;
        } else if (wanted && told_text_.empty() && bridge_.diary_asked()) {
            telling_ = 2;
            diary_on = true;
            want_steps(3);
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
        kept_watch_.next_frame();
        parts_watch_.next_frame();
        both_left_ = parts_watch_.both_left();
        maybe_left_ = parts_watch_.maybe_both_left();
        frame_.kept_layers.clear();
        frame_.cleans.clear();
        frame_.steps.clear();
        end_parts();
    }

    // The game is about to give its swap chain another size, or to drop it.
    void let_go(uint64_t chain) {
        const std::lock_guard lock(mutex_);
        const bool current=chain==chains_.current();
        chains_.remove(chain);
        if (!current) return;
        {
            const std::lock_guard numbers(clean_mutex_);
            order_proof_.restart();
        }
        route_trace_.reset("swapchain-released");
        boundary(DepthDelivery::Reset);
        active_=false;
        ++signal_epoch_;
        reset_observers();
        survey_.reset();
        end_picture();
        bridge_.finish();
    }

    // A game that draws its own two views lays its interface over both at once. When
    // it keeps a copy of its picture before it does (Unreal, in HDR), so do we: the
    // shown picture's twin, as it was then. Called where the game makes its own copy:
    // `from` is in the state a copy needs. Gives the address of ours, 0 without one.
    uint64_t keep_clean(api::command_list* list, ListState& s, uint64_t from) {
        // Counted since the start, for the diary: why a game's copies are of no use.
        const auto count = [](std::atomic<uint32_t>& n) {
            n.fetch_add(1, std::memory_order_relaxed);
            return uint64_t(0);
        };
        count(copies_seen_);
        auto* commands = reinterpret_cast<ID3D12GraphicsCommandList*>(uintptr_t(list->get_native()));
        if (!commands || commands->GetType() != D3D12_COMMAND_LIST_TYPE_DIRECT || s.in_pass)
            return count(copies_in_pass_);
        ID3D12Resource* const source = native(from);
        D3D12_RESOURCE_DESC d = source->GetDesc();
        const uint64_t shape = shown_shape_.load(std::memory_order_relaxed);
        if (!shape || d.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
            shape_of(d) != shape || d.SampleDesc.Count != 1 || d.DepthOrArraySize != 1 ||
            d.MipLevels != 1)
            return count(copies_other_);
        ComPtr<ID3D12Resource> texture;
        {
            // A lock of its own, held for a moment: lists are recorded while others run.
            const std::lock_guard lock(clean_mutex_);
            // Several, in turn: a game may keep more than one copy in a frame, and the
            // one the engine was last given is left alone.
            clean_turn_ = (clean_turn_ + 1) % int(std::size(clean_));
            ComPtr<ID3D12Resource>& ours = clean_[clean_turn_];
            if (ours && shape_of(ours->GetDesc()) != shape) ours.Reset();
            if (!ours && !make_twin(d, ours)) return count(copies_failed_);
            texture = ours;
        }
        commands->CopyResource(texture.Get(), source);
        // It lives as long as a list that writes it, whatever the size becomes.
        s.record.layer(0, LayerWatch::What::Kept, float(s.record.cleans.size()), from);
        s.record.cleans.push_back(texture);
        count(copies_kept_);
        return uint64_t(uintptr_t(texture.Get()));
    }

    // The steps of a picture, when the engine asks for them, `after` pictures from now.
    void want_steps(int after) {
        if (!own_views_mode() || !own_views_steps() || !steps_.begin(device_)) return;
        telling_ = after;
        split_ = false;
        turned_.clear();
        steps_on = Steps::learning;
    }
    // What a texture holds now, in a state that is certain.
    void look(api::command_list* list, ListState& s, uint64_t id, D3D12_RESOURCE_STATES state, const char* when) {
        const int step = steps_.take(
            reinterpret_cast<ID3D12GraphicsCommandList*>(uintptr_t(list->get_native())), native(id), state,
            s.record.steps_in);
        if (step < 0) return;
        s.record.steps.push_back(step);
        char text[48];
        std::snprintf(text, sizeof text, "step %d, %s:", step, when);
        s.record.log.note(text, native(id));
    }
    // The list is about to draw on the first of its targets, for the first time since it
    // was bound: what it holds now is what all before this made of it.
    void look_before(api::command_list* list, ListState& s) {
        s.untouched = false;
        look(list, s, s.targets[0], D3D12_RESOURCE_STATE_RENDER_TARGET, "before what follows");
    }
    // The list has just made something written, by a draw or a compute, something to read.
    void look_after(api::command_list* list, ListState& s, const Move& turn) {
        constexpr uint32_t reads = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_COPY_SOURCE |
                                   D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        const Steps now = steps_on;
        if (now == Steps::learning && StepTrace::fits(native(turn.id)->GetDesc())) s.record.turns.push_back(turn);
        if (now == Steps::taking && !s.in_pass && turn.to && !(turn.to & ~reads) &&
            (turn.from == D3D12_RESOURCE_STATE_RENDER_TARGET || turn.from == D3D12_RESOURCE_STATE_UNORDERED_ACCESS))
            look(list, s, turn.id, D3D12_RESOURCE_STATES(turn.to), "once written");
    }

    // A picture that may be the shown one, or be copied whole onto it.
    bool like_shown(uint64_t id, D3D12_RESOURCE_DESC& d) const {
        const uint64_t shape = shown_shape_.load(std::memory_order_relaxed);
        uint8_t bits;
        // Only one that lives is looked at: a view may outlast its picture.
        if (!shape || (!sheets.get(id, bits) && (!layers.get(id, bits) || bits != kShown)))
            return false;
        d = native(id)->GetDesc();
        return shape_of(d) == shape;
    }
    static bool one_picture(const D3D12_RESOURCE_DESC& d) {
        return d.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D && d.SampleDesc.Count == 1 &&
               d.DepthOrArraySize == 1 && d.MipLevels == 1;
    }
    // Nothing of what `id` held is left, or can be told.
    void covered(ListState& s, uint64_t id) const {
        D3D12_RESOURCE_DESC d;
        if (like_shown(id, d))
            s.record.part({PartsWatch::What::Covered, id, 0, 0, {}, int(d.Width), int(d.Height)});
    }

    // A game without HDR puts its picture together from its two views, then blends its
    // interface straight over it (see PartsWatch). Called where the game copies a region
    // of `from`, which is in the state a copy needs: the same goes into a twin of ours,
    // at the same place. No resource of the game's is touched, nor changes state; but for
    // a game that copies both views to the left, see shift_views. True: the copy is made.
    bool keep_part(api::command_list* list, ListState& s, uint64_t from, uint32_t from_part,
                   const api::subresource_box* from_box, uint64_t on,
                   const api::subresource_box* to_box) {
        const auto count = [](std::atomic<uint32_t>& n) { n.fetch_add(1, std::memory_order_relaxed); };
        const D3D12_RESOURCE_DESC a = native(from)->GetDesc();
        if (a.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D) return false;
        count(parts_seen_);
        D3D12_RESOURCE_DESC d;
        if (!like_shown(on, d)) return count(parts_other_), false;
        D3D12_BOX box = {0, 0, 0, 0, 0, 1};
        if (from_box) {
            box = {UINT(from_box->left), UINT(from_box->top), 0, UINT(from_box->right),
                   UINT(from_box->bottom), 1};
        } else {
            const uint32_t mip = from_part % (std::max)(uint32_t(a.MipLevels), 1u);
            box.right = (std::max)(UINT(a.Width >> mip), 1u);
            box.bottom = (std::max)(a.Height >> mip, 1u);
        }
        if (box.right <= box.left || box.bottom <= box.top) return false;
        PartsWatch::Event e = {PartsWatch::What::Part, on, from};
        e.at.left = to_box ? int(to_box->left) : 0;
        e.at.top = to_box ? int(to_box->top) : 0;
        e.at.right = e.at.left + int(box.right - box.left);
        e.at.bottom = e.at.top + int(box.bottom - box.top);
        e.width = int(d.Width);
        e.height = int(d.Height);
        // A piece of an interface, or of what is drawn for it: no view is so small.
        if (e.at.area() * 8 < int64_t(e.width) * e.height) return count(parts_small_), false;
        PartsWatch::Event asked = e;
        asked.what = PartsWatch::What::Asked;
        s.record.parts.push_back(asked);        // twice the same is what is looked for
        if (PartsWatch::at_left(e) && maybe_left_.load(std::memory_order_relaxed) &&
            shift_views(list, s, e, a, d, from_part, box))
            return true;
        e.twin = twin_of_part(list, s, e, a, d, from_part, box);
        if (e.twin) {
            const auto rest = beside(e);
            for (uint64_t to : {e.on, e.twin}) lay_again(list, native(from), from_part, box, native(to), rest);
            if (!rest.empty()) e.view = std::exchange(e.at, PartsWatch::half_of(e.at, e.width, e.height));
            e.number = number(list, s);
        }
        count(e.twin ? parts_kept_ : parts_missed_);
        s.record.part(e);
        return false;
    }

    // What a view smaller than its half leaves of it, see PartsWatch::beside.
    static std::vector<PartsWatch::Rect> beside(const PartsWatch::Event& e) {
        const ViewRoom r = own_views_room();
        return PartsWatch::beside(e.at, e.width, e.height, int(r.room.width), int(r.room.height),
                                  int(r.given.width), int(r.given.height));
    }
    // The view `box` of `from`, or as much of it as goes in, to each place of `on`: both
    // are in the states a copy needs.
    static void lay_again(api::command_list* list, ID3D12Resource* from, uint32_t from_part, const D3D12_BOX& box,
                          ID3D12Resource* on, const std::vector<PartsWatch::Rect>& places, int right = 0) {
        auto* commands = reinterpret_cast<ID3D12GraphicsCommandList*>(uintptr_t(list->get_native()));
        D3D12_TEXTURE_COPY_LOCATION to{}, view{};
        to.Type = view.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        to.pResource = on;
        view.pResource = from;
        view.SubresourceIndex = from_part;
        for (const auto& at : places) {
            const D3D12_BOX part = {box.left, box.top, 0, box.left + UINT(at.width()), box.top + UINT(at.height()), 1};
            commands->CopyTextureRegion(&to, UINT(at.left + right), UINT(at.top), 0, &view, &part);
        }
    }

    // For a game that copies its right view over its left one (PartsWatch::both_left). Its
    // lists are recorded in any order, on several threads: which of the two a copy is
    // cannot be told here. So each does the same in its turn on the card: the view copied
    // before it goes to the left, this one to the right, and is kept for the next. After
    // the second, both are where they belong. Until it is sure, the view is only kept, so
    // that the first picture put right is right.
    bool shift_views(api::command_list* list, ListState& s, const PartsWatch::Event& e,
                     const D3D12_RESOURCE_DESC& source, const D3D12_RESOURCE_DESC& like,
                     uint32_t from_part, const D3D12_BOX& box) {
        auto* commands = reinterpret_cast<ID3D12GraphicsCommandList*>(uintptr_t(list->get_native()));
        if (!commands || s.in_pass || source.SampleDesc.Count != 1 || !one_picture(like) ||
            family(source.Format) != family(like.Format) ||
            commands->GetType() != D3D12_COMMAND_LIST_TYPE_DIRECT)
            return false;
        const bool sure = both_left_.load(std::memory_order_relaxed);
        const UINT half = UINT(like.Width / 2);
        ComPtr<ID3D12Resource> before, ours;
        {
            const std::lock_guard lock(clean_mutex_);
            if (view_before_.texture && shape_of(view_before_.texture->GetDesc()) != shape_of(like))
                old_twins_.push_back(std::exchange(view_before_, {}));
            if (!view_before_.texture && !make_twin(like, view_before_.texture)) return false;
            view_before_.used = now_ms();
            before = view_before_.texture;
            if (sure && active_ && !layered_ && plain_) {
                const int turn = turns_.take(e.on, {0, 0, e.width, e.height}, TwinTurns::kPlaces);
                if (PartTwin* const twin = turn < 0 ? nullptr : &part_twins_[turn]) {
                    if (twin->texture && shape_of(twin->texture->GetDesc()) != shape_of(like))
                        old_twins_.push_back(std::exchange(*twin, {}));
                    if (twin->texture || make_twin(like, twin->texture)) {
                        twin->used = now_ms();
                        ours = twin->texture;
                    }
                }
            }
        }
        const auto place = [](ID3D12Resource* r, uint32_t part) {
            D3D12_TEXTURE_COPY_LOCATION l{};
            l.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            l.pResource = r;
            l.SubresourceIndex = part;
            return l;
        };
        const auto turn = [&](D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
            D3D12_RESOURCE_BARRIER b{};
            b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            b.Transition = {before.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
            commands->ResourceBarrier(1, &b);
        };
        const auto view = place(native(e.from), from_part), kept = place(before.Get(), 0);
        if (sure) {
            const D3D12_BOX all = {0, 0, 0, UINT(e.at.width()), UINT(e.at.height()), 1};
            const auto rest = ours ? beside(e) : std::vector<PartsWatch::Rect>{};
            turn(D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE);
            for (ID3D12Resource* on : {native(e.on), ours.Get()}) {
                if (!on) continue;
                const auto to = place(on, 0);
                commands->CopyTextureRegion(&to, 0, 0, 0, &kept, &all);
                commands->CopyTextureRegion(&to, half, 0, 0, &view, &box);
                lay_again(list, before.Get(), 0, all, on, rest);
                lay_again(list, native(e.from), from_part, box, on, rest, int(half));
            }
            turn(D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
            PartsWatch::Event at = e;
            at.twin = uint64_t(uintptr_t(ours.Get()));
            if (ours) at.number = number(list, s);
            if (!rest.empty()) at.view = std::exchange(at.at, PartsWatch::half_of(e.at, e.width, e.height));
            at.from = 0;
            s.record.part(at);
            at.from = e.from;
            for (PartsWatch::Rect* r : {&at.at, &at.view})
                if (r->area()) r->left += int(half), r->right += int(half);
            s.record.part(at);
            if (ours) s.record.keep_twin(ours);
            (ours ? parts_kept_ : parts_missed_).fetch_add(1, std::memory_order_relaxed);
        }
        commands->CopyTextureRegion(&kept, 0, 0, 0, &view, &box);
        return sure;
    }

    // For OrderProof, once a game was seen to use two queues. The number of the view that
    // is copied here, written by the card along with it.
    uint64_t number(api::command_list* list, ListState& s) {
        if (!crossing_.load(std::memory_order_relaxed)) return 0;
        const std::lock_guard lock(clean_mutex_);
        s.record.numbered = true;
        return numbers_.record(device_, reinterpret_cast<ID3D12GraphicsCommandList*>(uintptr_t(list->get_native())),
                               number_now_);
    }
    // Where the number there is now will be read, plus one: this list copies the game's
    // picture onto the shown one.
    int number_seen(api::command_list* list, ListState& s) {
        if (!crossing_.load(std::memory_order_relaxed) || s.record.numbered || s.in_pass) return 0;
        auto* commands = reinterpret_cast<ID3D12GraphicsCommandList*>(uintptr_t(list->get_native()));
        if (!commands || commands->GetType() != D3D12_COMMAND_LIST_TYPE_DIRECT) return 0;
        const std::lock_guard lock(clean_mutex_);
        if (!number_now_) return 0;
        if (!numbers_seen_) {
            D3D12_HEAP_PROPERTIES mem{};
            mem.Type = D3D12_HEAP_TYPE_READBACK;
            D3D12_RESOURCE_DESC d{};
            d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            d.Width = OrderProof::kSlots * kNumberBytes;
            d.Height = d.DepthOrArraySize = d.MipLevels = 1;
            d.SampleDesc.Count = 1;
            d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            void* at = nullptr;
            if (FAILED(device_->CreateCommittedResource(&mem, D3D12_HEAP_FLAG_NONE, &d,
                    D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&numbers_seen_))) ||
                FAILED(numbers_seen_->Map(0, nullptr, &at))) {
                numbers_seen_.Reset();
                return 0;
            }
            numbers_at_ = static_cast<const uint8_t*>(at);
        }
        const int slot = order_proof_.take([this](int i) { return number_at(i); });
        commands->CopyBufferRegion(numbers_seen_.Get(), UINT64(slot) * kNumberBytes, number_now_.Get(), 0,
                                   kNumberBytes);
        return slot + 1;
    }

    // Size and kind of format in one number: what a twin of the shown picture has. The
    // kind, not the format: a game may keep its twin typeless, and copies between the
    // formats of one family are whole copies all the same.
    static uint64_t shape_of(const D3D12_RESOURCE_DESC& d) {
        return (uint64_t(d.Width) & 0xFFFFFF) | (uint64_t(d.Height & 0xFFFFFF) << 24) |
               (uint64_t(family(d.Format)) << 48);
    }
    static DXGI_FORMAT family(DXGI_FORMAT f) {
        switch (f) {
        case DXGI_FORMAT_R10G10B10A2_TYPELESS: case DXGI_FORMAT_R10G10B10A2_UNORM:
            return DXGI_FORMAT_R10G10B10A2_TYPELESS;
        case DXGI_FORMAT_R8G8B8A8_TYPELESS: case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
            return DXGI_FORMAT_R8G8B8A8_TYPELESS;
        case DXGI_FORMAT_B8G8R8A8_TYPELESS: case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
            return DXGI_FORMAT_B8G8R8A8_TYPELESS;
        case DXGI_FORMAT_R16G16B16A16_TYPELESS: case DXGI_FORMAT_R16G16B16A16_FLOAT:
            return DXGI_FORMAT_R16G16B16A16_TYPELESS;
        default: return f;
        }
    }
    void shown_is(const D3D12_RESOURCE_DESC& d) {
        shown_format_.store(uint32_t(d.Format), std::memory_order_relaxed);
        shown_shape_.store(shape_of(d), std::memory_order_relaxed);
    }

private:
    // As StampWriter12 writes it: sixteen bits in each of four numbers.
    uint64_t number_at(int slot) const {
        uint32_t digits[4];
        std::memcpy(digits, numbers_at_ + size_t(slot) * kNumberBytes, sizeof digits);
        uint64_t number = 0;
        for (int i = 0; i < 4; ++i) number |= uint64_t(digits[i] & 0xffff) << (16 * i);
        return number;
    }
    // A picture put together on another queue: only once the card has shown which one the
    // game copies from there.
    void prove_order(PartsWatch::Found& made) {
        const std::lock_guard lock(clean_mutex_);
        if (made.twin) crossing_ = made.across;
        if (numbers_at_) order_proof_.picture([this](int i) { return number_at(i); });
        if (!made.across) return;
        if (made.number && made.seen) order_proof_.expect(made.seen - 1, made.number);
        if (!order_proof_.sure())
            made = {0, "its views were copied on another queue, and the card has not shown that they are of this picture"};
    }
    // Of the shown picture's own format: the game's may be the typeless one of the same
    // family, which nothing can read. Always left ready to be copied into.
    bool make_twin(D3D12_RESOURCE_DESC d, ComPtr<ID3D12Resource>& ours) {
        d.Format = DXGI_FORMAT(shown_format_.load(std::memory_order_relaxed));
        d.Alignment = 0;
        d.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        d.Flags = D3D12_RESOURCE_FLAG_NONE;
        D3D12_HEAP_PROPERTIES mem{};
        mem.Type = D3D12_HEAP_TYPE_DEFAULT;
        return SUCCEEDED(device_->CreateCommittedResource(&mem, D3D12_HEAP_FLAG_NONE, &d,
            D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&ours)));
    }
    uint64_t twin_of_part(api::command_list* list, ListState& s, const PartsWatch::Event& e,
                          const D3D12_RESOURCE_DESC& source, const D3D12_RESOURCE_DESC& like,
                          uint32_t from_part, const D3D12_BOX& box) {
        auto* commands = reinterpret_cast<ID3D12GraphicsCommandList*>(uintptr_t(list->get_native()));
        // Nobody to show it to; or the interface comes apart by itself, which is better;
        // or the numbers are those of an HDR screen, where a difference is no interface.
        if (!active_ || layered_ || !plain_ || !commands || s.in_pass || source.SampleDesc.Count != 1 ||
            family(source.Format) != family(like.Format) ||
            commands->GetType() != D3D12_COMMAND_LIST_TYPE_DIRECT)
            return 0;
        ComPtr<ID3D12Resource> texture;
        {
            const std::lock_guard lock(clean_mutex_);
            const int turn = turns_.take(e.on, e.at);
            if (turn < 0) return 0;
            PartTwin& ours = part_twins_[turn];
            if (ours.texture && shape_of(ours.texture->GetDesc()) != shape_of(like))
                old_twins_.push_back(std::exchange(ours, {}));
            if (!ours.texture && !make_twin(like, ours.texture)) return 0;
            ours.used = now_ms();
            texture = ours.texture;
        }
        D3D12_TEXTURE_COPY_LOCATION to{}, from{};
        to.Type = from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        to.pResource = texture.Get();
        from.pResource = native(e.from);
        from.SubresourceIndex = from_part;
        commands->CopyTextureRegion(&to, UINT(e.at.left), UINT(e.at.top), 0, &from, &box);
        s.record.keep_twin(texture);
        return uint64_t(uintptr_t(texture.Get()));
    }
    // The picture was shown: our twins that got its views are free for the next one. A
    // list may be reset while the card still runs it, so none is given back before it was
    // of no use for long.
    void end_parts() {
        const double now = now_ms();
        const std::lock_guard lock(clean_mutex_);
        uint32_t used = 0;
        for (const auto& twin : frame_.twins) {
            const auto ours = std::find_if(std::begin(part_twins_), std::end(part_twins_),
                [&](const PartTwin& t) { return t.texture == twin; });
            if (ours == std::end(part_twins_)) {
                old_twins_.push_back({twin, now});
                continue;
            }
            ours->used = now;
            used |= 1u << (ours - std::begin(part_twins_));
        }
        frame_.twins.clear();
        uint32_t busy = 0;
        for (PartTwin& t : part_twins_)
            if (t.read && !bridge_.done(t.read)) busy |= 1u << (&t - part_twins_);
            else t.read = 0;
        turns_.shown(used, busy);
        const auto idle = [&](const PartTwin& t) { return now - t.used > kTwinIdleMs; };
        for (PartTwin& t : part_twins_)
            if (t.texture && idle(t)) t = {};
        if (view_before_.texture && idle(view_before_)) view_before_ = {};
        std::erase_if(old_twins_, idle);
    }

    void reset_observers() {
        passive_.reset();
        corner_.reset();
        follow_.reset();
        last_gate_token_=0;
    }
    void reset_order() {
        submitted_=0;
        order_.clear();
        routes_.clear();
        outputs_.clear();
        queues_.clear();
        frame_.cuts.clear();
    }

    void open() {
        const double now = now_ms();
        if (now < retry_at_) return;
        retry_at_ = now + 5000.0;
        std::string err;
        opened_ = bridge_.open(device_, bridge_name(), err);
        if (opened_) {
            life_ready_=life_.create(bridge_.producer_id());
            if(route_trace_.create(bridge_.producer_id())) bridge_.observe_receipts(route_trace_);
            else say(reshade::log::level::warning,"SyPlay3D: route diagnostics unavailable");
            passive_ready_=passive_log_.create(bridge_.producer_id());
            corner_ready_=corner_log_.create(bridge_.producer_id());
            if(!probes_.create(bridge_.producer_id()) || !scouts_.create(bridge_.producer_id()))
                say(reshade::log::level::warning,"SyPlay3D: grid diagnostics unavailable");
            if (!corner_ready_)
                say(reshade::log::level::warning,"SyPlay3D: bottom-left diagnostics unavailable");
            if (!bridge_.start_signals(true))
                say(reshade::log::level::warning,"SyPlay3D: depth signal diagnostics unavailable");
            if (!life_ready_)
                say(reshade::log::level::warning,"SyPlay3D: depth lifecycle log unavailable");
            recipes_.create(bridge_.producer_id());     // without it, nothing is remembered
            if (!scores_.create(bridge_.producer_id()))
                say(reshade::log::level::warning,"SyPlay3D: depth score log unavailable");
            say(reshade::log::level::info, "SyPlay3D: ready for the engine (Direct3D 12)");
        }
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
        if (t.thread != GetCurrentThreadId()) {
            const double start=now_ms(), safe=t.at+0.3;
            if (start<safe) {
                ++spin_count_;
                double now=start;
                do {
                    YieldProcessor();
                    now=now_ms();
                } while (now<safe);
                const double elapsed=now-start;
                spin_ms_+=elapsed;
                worst_spin_ms_=std::max(worst_spin_ms_,elapsed);
            }
        }
        return of(planes_, id).certain(usage);
    }

    // The game's interface, when it was drawn apart: something over all of the picture,
    // and ready to be read, as the game has just done.
    LayerWatch::Layer layer_for(ID3D12Resource* back) {
        const LayerWatch::Layer layer = layer_watch_.choose();
        if (!layer.id || native(layer.id) == back) return {};
        const D3D12_RESOURCE_DESC ours = native(layer.id)->GetDesc(), shown = back->GetDesc();
        // The producer lends itself a layer whose state it is told; otherwise the
        // layer has to be readable as it is.
        const uint32_t state = of(layer_states_, layer.id);
        if (ours.Width != shown.Width || ours.Height != shown.Height ||
            !(own_views_mode() ? state != 0 : (state & kShaderReads) != 0))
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

    void arm(uint64_t id,bool clear=false,bool stamp=false,bool early=false) {
        uint8_t bits;
        if (!id || !depths.get(id,bits) || !eligible(native(id)->GetDesc())) return;
        auto& store=of(backups_,id);
        store.stamp_copies|=stamp;
        if (early && stamp) store.early_until=pictures_+8;
        store.armed_until=pictures_+120;
        if (clear) store.before_clear_until=store.armed_until;
        // Avoid copying every geometry list when a later local checkpoint
        // already captures this entire scene (e.g. the outdoor path).
        const auto* end=frame_.watch.content(id);
        const auto cut=std::find_if(frame_.cuts.begin(),frame_.cuts.end(),
            [&](const auto& entry){return entry.first==id;});
        const bool complete=cut!=frame_.cuts.end() && end &&
            end->work.draws==cut->second.scene.work.draws;
        const bool split=complete && cut->second.site==DepthSite::AcrossLists;
        store.across_lists=store.split.enable(pictures_,clear,complete && !split,split && !stamp);
        armed_=true;
    }

    // QueuePairOrder checks the exact write/copy order, even within a list.
    // Also require that the surviving cut covers the whole scene and that
    // no later copy to the same allocation replaced it with a different cut.
    ID3D12Resource* saved_writer(const FrameWatch::Choice& scene,ID3D12CommandQueue* queue,
                                Stamp12* proof,bool scene_pass=false) {
        const auto cut=std::find_if(frame_.cuts.begin(),frame_.cuts.end(),
            [&](const auto& e){return e.first==scene.depth;});
        if (cut==frame_.cuts.end() || cut->second.queue!=queue ||
            (cut->second.needs_stamp && !proof) ||
            (cut->second.site!=DepthSite::AcrossLists && cut->second.site!=DepthSite::AfterWrite) ||
            cut->second.scene.work.draws!=scene.work.draws) return nullptr;
        const auto store=std::find_if(backups_.begin(),backups_.end(),
            [&](const auto& e){return e.first==scene.depth;});
        if (store==backups_.end() || store->second.armed_until<pictures_) return nullptr;
        if (scene_pass && (!proof || !cut->second.stamp || !store->second.marker)) return nullptr;
        const bool repeated=store->second.tail.observe(pictures_,uintptr_t(queue),scene_pass);
        if (scene_pass && !repeated) return nullptr;
        if (proof && cut->second.stamp && store->second.marker)
            *proof={store->second.marker.Get(),cut->second.stamp};
        return store->second.texture.Get();
    }

    // Called with mutex_ held. Only compare queue identities, never add a
    // reference, query a device, synthesize a route or wait for a receipt.
    uint32_t lane_number(uintptr_t key) {
        if (!key) return 0;
        for (const auto& lane:lanes_) if (lane.first==key) return lane.second;
        for (auto& lane:lanes_) if (!lane.first) {
            lane={key,++next_lane_};
            return lane.second;
        }
        return 0;
    }

    // Which routes may inherit the evidence of the last pictures. Every depth
    // buffer of this one has its say, even those that were refused.
    template<class Sources>
    void name_heirs(const std::vector<FrameWatch::Choice>& all,
                    std::vector<DepthSurvey::Candidate>& options,const Sources& sources) {
        std::vector<DepthRival> picture;
        for (const auto& c:all) {
            const auto desc=native(c.depth)->GetDesc();
            const auto o=std::find_if(options.begin(),options.end(),
                [&](const auto& option){return option.scene.depth==c.depth;});
            const auto route=routes_.find(c.depth);
            const bool known=route!=routes_.end();
            const bool uncleared=known && !route->second.clear.queue && !route->second.clears &&
                !route->second.partials && !route->second.discards && !route->second.invalid &&
                !c.work.indirect && route->second.write.queue==route->second.last.queue;
            picture.push_back({c.shape.width,c.shape.height,uint32_t(desc.Format),desc.SampleDesc.Count,
                c.work.draws,c.work.vertices,o!=options.end(),known ? route->second.write.queue : 0,
                o!=options.end() && sources[o-options.begin()].proof.expected!=0,uncleared});
        }
        for (auto& o:options) for (size_t i=0;i<all.size();++i) if (all[i].depth==o.scene.depth) {
            o.format=picture[i].format;
            o.samples=picture[i].samples;
            o.heir=across_queues(o.site) && depth_heir(picture,i);
        }
    }

    // What the engine remembers of an earlier play goes to the survey, what
    // has proved itself here goes back. Neither decides anything alone.
    void remember(uint32_t width,uint32_t height,double now) {
        const auto generation=bridge_.engine_generation();
        survey_.output(width,height);
        if (const auto r=recipes_.offered(generation); r.valid() && (generation!=told_by_ || !(r==told_))) {
            told_=r;
            told_by_=generation;
            survey_.expect(r);
        }
        if (const auto r=survey_.learned(now); r.valid() && (generation!=heard_by_ || !(r==learned_))) {
            learned_=r;
            heard_by_=generation;
            recipes_.report(r,generation);
        }
    }

    // One line when a lineage earns its relief, one when it loses it.
    void tell_lineages(const std::vector<DepthSurvey::Candidate>& options,double now) {
        if (!route_trace_.enabled()) return;
        for (const auto& o:options) {
            const auto* t=survey_.track(o.token);
            if (!t) continue;
            const auto it=std::find(open_lineages_.begin(),open_lineages_.end(),t->lineage);
            const bool known=it!=open_lineages_.end(),open=t->shown(now);
            if (known==open) continue;
            if (open) open_lineages_.push_back(t->lineage);
            else open_lineages_.erase(it);
            char detail[56];
            std::snprintf(detail,sizeof detail,"tex %u, %s, %d/%d, %.3f/%.3f %s",t->textures,
                t->validated?"votes":open?"witness":"none",t->witness.agreements(now),t->witness.against(),
                t->reading.centre,t->reading.rival,t->reading.winner);
            route_trace_.tracking(o.token,open?"lineage-open":"lineage-closed",detail);
        }
        std::erase_if(open_lineages_,[&](uint64_t id) {
            if (survey_.lineage(id)) return false;
            route_trace_.tracking(0,"lineage-closed",("lineage "+std::to_string(id)+" forgotten").c_str());
            return true;
        });
    }

    DepthSurface* inspect(DepthFrame& f,uint64_t id) {
        if (!id || !life_generation_) return nullptr;
        const auto plane=std::find_if(planes_.begin(),planes_.end(),[&](const auto& p){return p.first==id;});
        if (plane==planes_.end() || !plane->second.id) return nullptr;
        for (uint32_t i=0;i<f.count;++i)
            if (f.surfaces[i].id==plane->second.id) return &f.surfaces[i];
        if (f.count==f.surfaces.size()) return nullptr;
        auto& b=f.surfaces[f.count++];
        plane->second.identify(b);
        plane->second.watched=true;
        const auto& lost=frame_.watch.lost();
        b.lost=lost.depth==id;
        if (b.lost) b.lost_draws=lost.work.draws;
        const auto* content=frame_.watch.content(id);
        if (content && content->touched) {
            b.draws=content->work.draws;
            b.indirect=content->work.indirect;
            b.vertices=content->work.vertices;
            b.clear_value=content->cleared_to;
        }
        if (const auto it=routes_.find(id);it!=routes_.end()) {
            const auto& r=it->second;
            b.clear=r.clear.serial; b.write=r.write.serial; b.copy=r.copy;
            b.alias=r.alias; b.last=r.last.serial; b.mixed=r.mixed;
            b.clears=r.clears; b.partials=r.partials; b.discards=r.discards;
            b.writer=lane_number(r.write.queue);
            b.tail=lane_number(r.last.queue);
            if (r.invalid) strncpy_s(b.reason,r.invalid,_TRUNCATE);
        }
        for (const auto& [key,cut]:frame_.cuts) if (key==id) {
            b.cut=true;
            b.stamp=cut.stamp;
            b.cut_site=cut.site;
            b.cut_draws=cut.scene.work.draws;
            b.early=cut.early;
            break;
        }
        for (const auto& [key,store]:backups_) if (key==id) {
            b.armed=store.armed_until>=pictures_;
            break;
        }
        return &b;
    }

    void boundary(DepthDelivery kind) {
        if (!life_generation_) return;
        DepthFrame event;
        event.picture=pictures_;
        event.generation=life_generation_;
        event.tick=GetTickCount64();
        event.delivery=kind;
        inspect(event,focus_);
        life_.push(event);
    }

    void publish(ID3D12CommandQueue* queue, FrameWatch::Choice& choice,
                 ID3D12Resource* back, int64_t qpc, ColorSpace space,uint32_t raw_space,
                 const D3D12_RESOURCE_DESC& colour_desc) {
        const double before=now_ms();
        DepthFrame trace;
        // Finished by another thread since an earlier picture.
        if (const auto said=bridge_.poll_witness())
            survey_.testify(said->token,said->reading,before);
        if (const auto result=bridge_.poll_probe()) {
            auto& sample=pending_score_;
            const auto* signal=result->signals ? &*result->signals : nullptr;
            if (signal && (signal->picture!=sample.picture || sample.token!=signal->token ||
                signal->generation!=sample.generation || signal->generation!=bridge_.engine_generation() ||
                GetTickCount64()-signal->tick>=95 || bridge_.mismatches()!=last_mismatches_))
                signal=nullptr;
            const auto prior=TrustWindow::read(survey_.track(result->token));
            const auto* t=survey_.observe(result->token,result->geometry,before,signal);
            // A pool may have given the lineage another texture meanwhile.
            const bool current=t && t->token==result->token;
            if (current) {
                const auto& a=result->geometry;
                const bool usable=signal && corner_epoch_==signal_epoch_ &&
                    signal->resource==pending_grid_.resource && signal->flip==(t->orientation<0) &&
                    a.edges>=100 && a.coverage<.5f &&
                    (signal->flip ? !a.normal_regions.mask && a.flipped>a.upright :
                                    !a.inverted_regions.mask && a.upright>a.flipped);
                follow_.checked(*t,before,usable);
            }
            const auto grid_cursor=probes_.writer_cursor();
            const auto grid_generation=sample.generation;
            if (sample.token==result->token) {
                route_trace_.observed(sample.generation,result->token,sample.picture,pending_submit_ms_,
                                      before,prior,TrustWindow::read(t));
                if (signal) sample.tick=signal->tick;
                sample.upright=result->geometry.upright;
                sample.flipped=result->geometry.flipped;
                sample.edges=result->geometry.edges;
                sample.coverage=result->geometry.coverage;
                sample.normal=result->geometry.normal_regions.mask;
                sample.inverted=result->geometry.inverted_regions.mask;
                if (t) {
                    sample.evidence=t->decision.evidence;
                    sample.floor=t->decision.floor;
                    sample.anchors=t->decision.anchors;
                    sample.score=t->score;
                    sample.good=t->votes.good();
                    sample.bad=t->bad;
                    sample.state=t->state();
                }
                trace.feedback=sample.picture;
                trace.state=sample.state;
                scores_.push(sample);
                // Observe the completed vote and the same vetted, causal signal.
                // No access to routing, probe scheduling or publication.
                const auto tagged=[&] {
                    auto tag=pending_grid_;
                    tag.tick=sample.tick;
                    tag.state=uint32_t(sample.state);
                    tag.evidence=uint32_t(sample.evidence);
                    tag.upright=sample.upright;
                    tag.flipped=sample.flipped;
                    tag.edges=uint32_t(sample.edges);
                    return tag;
                };
                if (scouts_.requested(sample.generation)) {
                    auto tag=tagged();
                    if (!t) tag.state=uint32_t(GeometryState::Sampling);
                    bridge_.scout(scouts_,tag);
                }
                if (passive_ready_)
                    passive_log_.push(passive_.observe(sample,result->geometry,signal,t ? t->orientation : 0));
                if (signal && signal->resource && (corner_ready_ || probes_.requested(signal->generation))) {
                    const bool blocked=!t || corner_epoch_!=signal_epoch_ ||
                        sample.state==GeometryState::Expired ||
                        (t->orientation && (t->orientation<0)!=signal->flip) ||
                        result->geometry.coverage>=.5f || DepthConfidence::featureless(result->geometry,*signal);
                    // Copy only the vetted readback after all live decisions. A
                    // fade is an important control even when corner motion is blocked.
                    auto tag=tagged();
                    tag.dark=DepthConfidence::featureless(result->geometry,*signal);
                    const bool vetted=current && tag.epoch==signal_epoch_ && tag.flip==uint32_t(signal->flip) &&
                        sample.state!=GeometryState::Expired && tag.resource==signal->resource;
                    const auto row=bridge_.inspect_corner(corner_,*signal,blocked,vetted?&probes_:nullptr,tag);
                    if(corner_ready_) corner_log_.push(row);
                } else corner_.reset();
                sample={};
            } else reset_observers();
            probes_.gap_if_unchanged(grid_generation,grid_cursor);
            if (t && (t->validated || t->rejected)) {
                say(reshade::log::level::info,std::string("SyPlay3D: depth geometry ")+
                    (t->validated?"validated at ":"rejected at ")+site_name(t->site));
            }
        }
        if (bridge_.mismatches()!=last_mismatches_ || survey_.expired_gap(before)) {
            const bool wrong=bridge_.mismatches()!=last_mismatches_;
            reset_observers();
            route_trace_.queues(wrong?"stamp-mismatch":"hold-expired");
            last_mismatches_=bridge_.mismatches();
            survey_.end_recovery();
            survey_.forget_queues(!wrong);
        }
        // An early copy is armed only after seeing a real loss. A start-of-frame
        // clear alone cannot produce a candidate: the current frame must have
        // substantial scene draws before the cut, in submission order.
        if (choice.saved) arm(choice.depth,true);
        if (const auto& lost=frame_.watch.lost(); lost.depth && lost.work.score()>=kSceneScore &&
            scene_shaped(lost.shape,width_,height_)) arm(lost.depth,true);

        using Picture=BridgeProducer12::Picture;
        std::vector<DepthSurvey::Candidate> options;
        struct Source {
            Picture texture;
            ID3D12CommandQueue* queue;
            Stamp12 proof;
        };
        std::vector<Source> sources;
        unsigned foreign=0, surveyed=0;
        const auto reversed_for=[&](const FrameWatch::Choice& c) {
            const int votes=of(frame_.greater,c.depth);
            return c.cleared_to>=0 ? c.cleared_to<.5f : votes ? votes>0 : reversed_;
        };
        const auto add=[&](const FrameWatch::Choice& c,DepthSite site,Picture texture,bool primary,
                           ID3D12CommandQueue* writer=nullptr,Stamp12 proof={}) {
            options.push_back({c,site,reversed_for(c),primary,0,uintptr_t(writer)});
            sources.push_back({texture,writer,proof});
            if (writer) ++foreign;
        };
        unsigned unknown=0,skipped=0,reasons=0;
        uint64_t uncertain_primary=0;
        std::string skip_details;
        const auto output=of(outputs_,uint64_t(uintptr_t(back)));
        const auto candidates=frame_.watch.candidates();
        // The last delivered resource stays visible when it falls below
        // the scene threshold. Fill remaining slots in existing score order.
        if (auto* b=inspect(trace,choice.depth)) b->primary=true;
        inspect(trace,focus_);
        const auto record=[&](DepthDelivery delivery) {
            if (!life_generation_) return;
            trace.generation=life_generation_;
            trace.picture=pictures_;
            trace.tick=GetTickCount64();
            trace.present=lane_number(uintptr_t(queue));
            trace.output=output.serial;
            trace.candidates=uint32_t(candidates.size());
            trace.options=uint32_t(options.size());
            trace.skipped=skipped;
            trace.unknown=unknown;
            trace.delivery=delivery;
            trace.verified=bridge_.verified();
            trace.mismatches=bridge_.mismatches();
            trace.failed_picture=bridge_.last_bad_picture();
            inspect(trace,frame_.watch.lost().depth);
            life_.push(trace);
        };
        const bool relay=bridge_.inertia_requested();
        const auto account=[&](Publish result,bool flat,bool apart) {
            CaptureStats stats=ledger_.add(result,now_ms()-before,0.0,flat,apart);
            stats.flat+=bridge_.forced_flat()+bridge_.relayed_trials();
            stats.sent+=bridge_.additional_pairs()+bridge_.relayed_trials();
            stats.repeated=uint32_t(repeated_);
            bridge_.tell(stats);
        };
        // The survey can retain evidence without freezing the display.
        // Send only the back buffer, without touching any rejected texture
        // or renewing the time of the last verified pair.
        const auto gap=[&](DepthDelivery reason) {
            if (!relay) { record(reason); return; }
            FrameInfo current{pictures_,qpc,reversed_};
            current.color_space=space;
            current.relayed=true;
            const auto sent=bridge_.publish(queue,{back,D3D12_RESOURCE_STATE_PRESENT},{},current);
            if (sent==Publish::Done) ++relayed_;
            if (sent==Publish::Failed) reset_observers();
            record(sent==Publish::Done ? DepthDelivery::Colour :
                   sent==Publish::Busy ? DepthDelivery::Busy :
                   sent==Publish::Settling ? DepthDelivery::Settling :
                   sent==Publish::Idle ? DepthDelivery::Idle : DepthDelivery::Failed);
            account(sent,true,false);
        };
        // A game that draws its own two views: no depth is of any use, and its
        // interface lies across both. When it drew that apart and laid it over a
        // picture it had kept a copy of, the picture goes as it was before, with
        // the interface beside it.
        over_=without_=false;
        views_note_.clear();
        if (own_views_mode()) {
            const LayerWatch::Layer layer=layer_for(back);
            KeptWatch::Found found;
            if (!layer.id)
                found.why=layer_watch_.choose().id ? "its layer cannot be read"
                                                   : "no layer of an interface was found";
            else
                found=kept_watch_.under(layer.id,float(native(layer.id)->GetDesc().Width),
                                        uint64_t(uintptr_t(back)));
            if (found.copy>=int(frame_.cleans.size())) found={-1,false,"the copy kept is gone"};
            layered_=found.copy>=0;
            plain_=space==ColorSpace::Sdr;
            // Without HDR: the picture as its views were put together, before the interface
            // was blended over them.
            PartsWatch::Found made;
            if (found.copy<0) made=plain_ ? parts_watch_.under(uint64_t(uintptr_t(back)),uintptr_t(queue))
                                          : PartsWatch::Found{0,"nothing is taken back from an HDR picture"};
            const bool across=made.across;
            prove_order(made);
            ID3D12Resource* twin=nullptr;       // of its two views, or of the picture whole
            for (const auto* ours : {&frame_.twins,&frame_.cleans})
                for (const auto& t : *ours)
                    if (made.twin && made.twin==uint64_t(uintptr_t(t.Get()))) twin=t.Get();
            views_note_=found.copy>=0 ? std::string("interface apart, over the picture kept before it")+
                                        (found.same ? "" : " (kept from another picture)")
                        : twin ? std::string("interface blended over its two views, which go "
                                              "without it too")
                                : std::string("interface in the picture: ")+found.why+"; "+
                                  (made.twin ? "our copy of its views is gone" : made.why);
            views_note_+=" ("+kept_watch_.account()+"; "+parts_watch_.account()+")";
            if (across || order_proof_.agreed() || order_proof_.against()) {
                char proof[120];
                std::snprintf(proof,sizeof proof,"; two queues: the card agrees with their order in %u pictures, %u against",
                              order_proof_.agreed(),order_proof_.against());
                views_note_+=proof;
            }
            {
                // Half taken apart is worse than whole: only when all of it can be.
                const uint64_t shown=uint64_t(uintptr_t(back));
                const auto view=twin || !parts_watch_.opened(shown) ? parts_watch_.filled(shown) : PartsWatch::Size{};
                own_views_filled(view.width,view.height);
                const auto copied=parts_watch_.copied();
                own_views_copied(copied.width,copied.height);
                const ViewRoom r=own_views_room();
                char smaller[140]="";
                if (view.width)
                    std::snprintf(smaller,sizeof smaller,"; each view, %dx%d, copied again into the rest of its half",
                                  view.width,view.height);
                else if (r.given.width<r.room.width || r.given.height<r.room.height)
                    std::snprintf(smaller,sizeof smaller,"; views of %ux%u in halves of %ux%u, none copied again beside",
                                  r.given.width,r.given.height,r.room.width,r.room.height);
                views_note_+=smaller;
            }
            if (both_left_) views_note_+="; the game copies both views to the left: each is put back in its half";
            {
                char since[160];
                std::snprintf(since,sizeof since,"; since the start %u whole copies of pictures "
                              "seen: %u kept, %u not twins of the shown picture, %u in a pass, "
                              "%u not made",copies_seen_.load(),copies_kept_.load(),
                              copies_other_.load(),copies_in_pass_.load(),copies_failed_.load());
                views_note_+=since;
                std::snprintf(since,sizeof since,"; %u copies of regions: %u made into ours too, "
                              "%u not, %u too small, %u onto no twin of the shown picture",
                              parts_seen_.load(),parts_kept_.load(),parts_missed_.load(),
                              parts_small_.load(),parts_other_.load());
                views_note_+=since;
            }
            if (twin) {
                FrameInfo current{pictures_,qpc,reversed_};
                current.color_space=space;
                const Publish sent=bridge_.publish(queue,{back,D3D12_RESOURCE_STATE_PRESENT},{},
                    current,Extra::Clean,{twin,D3D12_RESOURCE_STATE_COPY_DEST});
                if (sent==Publish::Failed) {
                    reset_observers();
                    say(reshade::log::level::error, "SyPlay3D: " + bridge_.last_error());
                }
                record(sent==Publish::Done ? DepthDelivery::Flat :
                       sent==Publish::Busy ? DepthDelivery::Busy :
                       sent==Publish::Settling ? DepthDelivery::Settling :
                       sent==Publish::Idle ? DepthDelivery::Idle : DepthDelivery::Failed);
                without_=sent==Publish::Done;
                if (without_ && across) {
                    // The queue that writes it does not wait for the one that reads it now.
                    const std::lock_guard twins(clean_mutex_);
                    for (PartTwin& t : part_twins_) if (t.texture.Get()==twin) t.read=bridge_.submitted();
                }
                account(sent,true,without_);
                return;
            }
            if (found.copy>=0) {
                ID3D12Resource* const clean=frame_.cleans[size_t(found.copy)].Get();
                FrameInfo current{pictures_,qpc,reversed_};
                current.color_space=space;
                const Publish sent=bridge_.publish(queue,
                    {clean,D3D12_RESOURCE_STATE_COPY_DEST},{},current,Extra::Over,
                    {native(layer.id),state_of_usage(of(layer_states_,layer.id))},layer.empty_alpha);
                if (sent==Publish::Failed) {
                    reset_observers();
                    say(reshade::log::level::error, "SyPlay3D: " + bridge_.last_error());
                }
                record(sent==Publish::Done ? DepthDelivery::Flat :
                       sent==Publish::Busy ? DepthDelivery::Busy :
                       sent==Publish::Settling ? DepthDelivery::Settling :
                       sent==Publish::Idle ? DepthDelivery::Idle : DepthDelivery::Failed);
                over_=sent==Publish::Done;
                account(sent,true,over_);
                return;
            }
        }
        for (const auto& c:candidates) {
            auto* observed=inspect(trace,c.depth);
            const bool primary=!choice.saved && c.depth==choice.depth;
            const auto touch=of(touched_,c.depth);
            const auto desc=native(c.depth)->GetDesc();
            auto mask=exclusions(desc);
            const char* refused=nullptr;
            const char* scene_detail=nullptr;
            ID3D12Resource* saved_depth=nullptr;
            const FrameWatch::Choice* scene_pass=nullptr;
            Stamp12 proof;
            const auto it=routes_.find(c.depth);
            if (!touch.queue || !queue) mask|=NoQueue;
            else if (touch.queue==queue && touch.picture+1==pictures_ && touch.writer &&
                     (touch.writer!=queue || (it!=routes_.end() && it->second.foreign))) {
                mask|=OtherQueue;
                refused="mixed depth submissions";
            }
            else if (touch.queue!=queue) {
                // Each candidate must independently prove a complete route.
                // Bound the number of copies armed even in reflection-heavy scenes.
                if (mask || choice.saved || !choice.depth) {
                    refused="no current scene";
                    scene_detail=RouteTrace::scene_reason(mask,choice.saved,choice.depth!=0);
                }
                else if (++surveyed>4) refused="cross-queue survey limit";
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
                    if (preserve_scene && !route.invalid && !route.mixed &&
                        route.clear.queue && route.write.serial) {
                        arm(c.depth,false,confirm,candidates.size()>1);
                        if (route.copy) saved_depth=saved_writer(c,touch.queue,confirm?&proof:nullptr);
                    }
                    refused=route.refused(output,uintptr_t(queue),thread,proof.expected && saved_depth);
                    if (preserve_scene && !refused && !saved_depth) refused="saved depth incomplete";
                    // A recording thread can miss the non-blocking backup.
                    // The missing copy must never supply depth.
                    // A second eligible surface must not inherit the win
                    // just because the better copy missed one recording.
                    if (refused && preserve_scene && !route.invalid_order(output,uintptr_t(queue)) &&
                        touch.queue==last_render_ && queue==last_present_ && chains_.current()==last_chain_ &&
                        survey_.skip_missing_copy(c.depth,reversed_for(c),before,uintptr_t(touch.queue))) {
                        if (observed) {
                            observed->mask=mask|OtherQueue;
                            strncpy_s(observed->reason,refused,_TRUNCATE);
                        }
                        gap(DepthDelivery::MissingCopy);
                        follow_.held(pictures_);
                        if (!relay) ++missing_copies_;
                        if (telling_==1)
                            selection_=std::string(relay?"depth survey: colour only, ":"depth survey: holding stereo pair, ")+refused+"\n";
                        return;
                    }
                    // Give a transient loss of the complete copy its usual
                    // grace period first. Never pass an earlier checkpoint
                    // off as a full copy or reuse its motion history.
                    if (refused && confirm && !saved_depth) {
                        const auto cut=std::find_if(frame_.cuts.begin(),frame_.cuts.end(),
                            [&](const auto& entry){return entry.first==c.depth;});
                        if (cut!=frame_.cuts.end() && cut->second.site==DepthSite::AcrossLists &&
                            cut->second.stamp) {
                            if (!route.scene_copy) ++scene_unordered_;
                            else if (!can_probe_foreign_pass(route,output,uintptr_t(queue),
                                uintptr_t(touch.queue),cut->second.scene.work,c.work)) ++scene_ineligible_;
                            else {
                                Stamp12 receipt{};
                                auto* snapshot=saved_writer(cut->second.scene,touch.queue,&receipt,true);
                                if (snapshot && receipt.expected && receipt.buffer) {
                                    ++scene_candidates_;
                                    scene_pass=&cut->second.scene;
                                    proof=receipt;
                                    saved_depth=snapshot;
                                    refused=nullptr;
                                } else ++scene_wait_;
                            }
                        }
                    }
                }
                if (refused) mask|=OtherQueue;
            }
            if (refused && (!std::strcmp(refused,"mixed depth submissions") ||
                            !std::strcmp(refused,"depth after colour"))) survey_.disorder(c.depth);
            if (mask) {
                route_trace_.refused(c.depth,mask,scene_detail?scene_detail:refused);
                ++skipped;
                if (observed) {
                    observed->mask=mask;
                    if (refused) strncpy_s(observed->reason,refused,_TRUNCATE);
                }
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
                add(scene_pass ? *scene_pass : c,
                    scene_pass ? DepthSite::AcrossQueuesScene : DepthSite::AcrossQueuesSaved,
                    {saved_depth,D3D12_RESOURCE_STATE_COPY_DEST},primary,touch.queue,proof);
                continue;
            }
            uint32_t usage=0;
            constexpr auto depth_access=uint32_t(api::resource_usage::depth_stencil);
            const bool cross=touch.queue!=queue;
            const bool certain=cross ? of(planes_,c.depth).certain(usage) : sure_of(c.depth,usage);
            if (!certain || !usage || usage==PlaneState::kUnknown ||
                (usage&depth_access)==depth_access) {
                route_trace_.refused(c.depth,0,"uncertain resource state");
                if (observed) observed->uncertain=true;
                ++unknown;
                ++unsure_;
                if (primary && !cross) uncertain_primary=c.depth;
                if (!cross) arm(c.depth);
                continue;
            }
            add(c,cross?DepthSite::AcrossQueues:DepthSite::Present,
                {native(c.depth),state_of_usage(usage)},primary,cross?touch.queue:nullptr);
        }
        name_heirs(candidates,options,sources);
        const bool output_changed=queue!=last_present_ || last_chain_!=chains_.current();
        // A genuinely empty frame can keep the votes for the same short
        // gap as the displayed pair. An unsafe or mixed writer never can.
        const bool absent=candidates.empty() && !skipped && !unknown && routes_.empty() &&
                          !frame_.watch.lost().depth && survey_.recent(before);
        if (output_changed || (!foreign && !absent)) {
            if (output_changed) survey_.end_recovery();
            route_trace_.queues(output_changed?"output-changed":"no-eligible-foreign",!output_changed);
            survey_.forget_queues(!output_changed);
        }
        if (foreign && (!last_render_ || output_changed))
            say(reshade::log::level::info,"SyPlay3D: checking depth geometry across direct queues");
        last_present_=queue;
        last_chain_=chains_.current();
        for (const auto& [id,cut]:frame_.cuts) {
            if (foreign) break;
            if (cut.needs_stamp) continue;
            const auto& c=cut.scene;
            if (cut.queue!=queue || of(touched_,id).queue!=queue ||
                c.work.score()<kSceneScore || !scene_shaped(c.shape,width_,height_)) continue;
            const auto* end=frame_.watch.content(id);
            auto site=cut.site;
            if (site==DepthSite::AcrossLists) {
                const auto it=order_.find(id);
                const auto lane=reinterpret_cast<uintptr_t>(queue);
                if (!end || it==order_.end()) continue;
                if (!it->second.saved(lane)) {
                    const auto route=routes_.find(id);
                    if (uncertain_primary!=id || route==routes_.end() ||
                        !can_probe_scene_pass(it->second,route->second,lane,c.work,end->work)) continue;
                    site=DepthSite::ScenePass;
                }
            }
            if (site!=DepthSite::BeforeClear && site!=DepthSite::ScenePass &&
                (!end || end->work.draws!=c.work.draws)) continue;
            const auto saved=std::find_if(backups_.begin(),backups_.end(),
                [&](const auto& b){return b.first==id;});
            if (saved==backups_.end() || !saved->second.texture || saved->second.armed_until<pictures_)
                continue;
            add(c,site,{saved->second.texture.Get(),D3D12_RESOURCE_STATE_COPY_DEST},false);
        }

        // A route owns its own texture and proof. Never take the queue from
        // the last loop iteration or attach another candidate's GPU stamp.
        bool valid=options.size()==sources.size();
        for (size_t i=0;valid && i<options.size();++i) {
            const auto& src=sources[i];
            valid=src.texture.resource && options[i].queue==uintptr_t(src.queue) &&
                  (src.proof.expected!=0)==(src.proof.buffer!=nullptr) &&
                  DepthSurvey::valid_source(options[i],src.proof.expected!=0);
        }
        assert(valid && "depth source, queue and stamp must agree");
        if (!valid) {
            route_trace_.reset("inconsistent-source");
            ++signal_epoch_;
            reset_observers();
            survey_.reset();
            options.clear();
            sources.clear();
            ++skipped;
            say(reshade::log::level::error,"SyPlay3D: inconsistent depth source, discarding evidence");
        }
        const bool single=sources.size()==1 && sources[0].queue;
        const bool changed=single && last_render_ &&
            (sources[0].queue!=last_render_ || options[0].reversed!=last_reversed_);
        if (changed) survey_.end_recovery();
        const bool recovering=single && sources[0].proof.expected && survey_.recent(before);
        if (options.empty() && survey_.wait_for_route(before)) {
            follow_.held(pictures_);
            gap(DepthDelivery::NoRoute);
            if (!relay) ++empty_routes_;
            if (telling_==1) selection_=(relay?"depth survey: colour only, route lost\n":
                "depth survey: holding stereo pair, route lost\n")+skip_details;
            return;
        }
        // Depths saved before a clear: name_heirs() knows nothing of them.
        for (auto& o:options) if (!o.format)
            for (const auto& [id,plane]:planes_) if (id==o.scene.depth) { o.format=plane.format; o.samples=plane.samples; }
        remember(uint32_t(colour_desc.Width),colour_desc.Height,before);
        const auto local_main=foreign || output_changed ? 0 : uncertain_primary;
        auto pick=survey_.choose(options,before,!bridge_.probing(),recovering,local_main);
        // Observe the actual result of choose. Never retain a native reference
        // or modify an option, token, clock, vote or receipt.
        if(route_trace_.enabled()) {
            for(const auto& o:options) if(!route_trace_.known(o.token))
                route_trace_.alternative(o.scene.depth,o.site,o.reversed,lane_number(o.queue));
            route_trace_.prune([&](uint64_t token){return survey_.track(token)!=nullptr;});
            for(const auto& o:options) {
                if(route_trace_.known(o.token)) {
                    route_trace_.chosen(o.token,before,TrustWindow::read(survey_.track(o.token)));
                    continue;
                }
                const auto plane=std::find_if(planes_.begin(),planes_.end(),
                    [&](const auto& p){return p.first==o.scene.depth;});
                route_trace_.begin(o.scene.depth,plane==planes_.end()?0:plane->second.id,
                    o.token,o.site,o.reversed,lane_number(o.queue),lane_number(uintptr_t(queue)));
            }
        }
        tell_lineages(options,before);
        const auto* selected_track=survey_.tracked(options,pick.show);
        const auto* route_track=recovering ? survey_.tracked(options,0) : nullptr;
        const bool consistent=(!recovering || route_track) &&
            (pick.show<0 || selected_track) && (pick.probe<0 || survey_.tracked(options,pick.probe));
        assert(consistent && "survey must resolve every selected token");
        if (!consistent) {
            route_trace_.reset("unresolved-token");
            ++signal_epoch_;
            reset_observers();
            survey_.reset();
            pick={};
            selected_track=route_track=nullptr;
            ++skipped;
        }
        // The bridge can join one foreign source per submission. Probe a
        // challenger privately, relaying only colour to a willing engine.
        // On the first good frame after a gap, display the winner first.
        bool competing=DepthSurvey::separate_probe(options,pick);
        if (competing && !survey_.recent(before)) {
            pick.probe=-1;
            competing=false;
        }
        // A single saved source may still be observed when neither publishing
        // nor probing. Never route a competing resource through this path.
        const bool denied=last_denied_!=bridge_.denied();
        if (denied) {
            last_denied_=bridge_.denied();
            follow_.disarm();
        }
        const auto* sole=single ? survey_.tracked(options,0) : nullptr;
        const bool eligible=sole && sole->site==DepthSite::AcrossQueuesSaved &&
                            options[0].primary && sources[0].proof.expected &&
                            !unknown && !changed && !output_changed && bridge_.can_watch();
        const bool probe_only=pick.hold || competing || (route_track && pick.show<0 && !route_track->rejected);
        const char* gate=nullptr;
        // The bridge knows a texture by its lifetime, not by its address.
        const auto life=std::find_if(planes_.begin(),planes_.end(),
            [&](const auto& p){return eligible && p.first==sole->resource;});
        const bool believed=life!=planes_.end() && bridge_.believes(life->second.id,sole->reversed);
        const auto way=follow_.choose(sole,eligible,pick.show>=0,pick.probe>=0,pictures_,before,
                                      bridge_.ready_to_recover(),bridge_.continuous(),probe_only,&gate,
                                      eligible && bridge_.mapped(sole->token),
                                      believed,denied);
        auto follow=way.mode;
        if (pick.show>=0 && !way.direct) { pick.show=-1; selected_track=nullptr; }
        // Explain an unrequested handover once per replacement or withdrawal.
        // A requested handover gets its own result after the GPU join.
        if (route_trace_.enabled()) {
            const auto token=sole && pick.show<0 && gate ? sole->token : 0;
            if (token && token!=last_gate_token_)
                route_trace_.tracking(token,"surface-gate",gate);
            last_gate_token_=token;
        }
        const bool maintaining=conditional(follow);
        if (follow==FollowMode::Watch && (pick.hold || (route_track && !route_track->rejected)))
            follow=FollowMode::Off;
        const bool watching=follow==FollowMode::Watch || (follow==FollowMode::Search && pick.probe<0);
        const int use=maintaining || watching ? 0 : (competing || pick.show<0 ? pick.probe : pick.show);
        ID3D12CommandQueue* render=use>=0 ? sources[use].queue : nullptr;
        const Stamp12 stamp=use>=0 ? sources[use].proof : Stamp12{};
        if (!competing && (use>=0 || !foreign)) {
            last_render_=render;
            last_reversed_=use>=0 && render && options[use].reversed;
        }
        FrameInfo info{pictures_,qpc,reversed_};
        info.color_space=space;
        Picture depth;
        if (maintaining || pick.show>=0) {
            // The producer can release a maintained pair only after both
            // its receipt and its motion proof. No delivery credit below.
            const int display=maintaining ? 0 : pick.show;
            const auto& selected=options[display];
            if (!maintaining) choice=selected.scene;
            info.reversed_depth=selected.reversed;
            depth=sources[display].texture;
            if (DepthRange own; own_range(selected.scene,info.reversed_depth,own)) {
                info.own_from=own.from;
                info.own_to=own.to;
            }
        } else if (unknown) {
            say(reshade::log::level::warning,
                "SyPlay3D: depth state uncertain, searching for a verified alternative");
        }

        DepthProbe12 probe;
        if (pick.probe>=0) {
            const auto& test=options[pick.probe];
            const auto& texture=sources[pick.probe].texture;
            probe={test.token,texture.resource,texture.state,test.reversed};
        }
        if (telling_==1) {
            const bool rejected=!options.empty() && std::all_of(options.begin(),options.end(),
                [&](const auto& o){ const auto* t=survey_.track(o.token); return t && t->rejected; });
            status_=depth_status(depth.resource!=nullptr,!options.empty(),rejected,unknown!=0,
                                 skipped!=0,frame_.watch.lost().depth!=0);
            published_=pick.show>=0;
            published_reversed_=info.reversed_depth;
            char line[480];
            std::snprintf(line,sizeof line,
                "depth survey: %zu candidates, %u uncertain, %u skipped, selected %s #%llu%s\n",
                options.size(),unknown,skipped,pick.show<0?"flat":site_name(options[pick.show].site),
                pick.show<0?0ull:static_cast<unsigned long long>(options[pick.show].token),
                !selected_track?"":selected_track->validated?" validated":
                selected_track->witness.open(before)?" witnessed":" provisional");
            selection_=line;
            if (foreign>1 || competing) {
                std::snprintf(line,sizeof line,
                    "  cross-queue candidates %u, measuring #%llu%s\n",foreign,
                    static_cast<unsigned long long>(probe.token),competing?" privately, keeping last pair":"");
                selection_+=line;
            }
            const auto route_id=use>=0 ? options[use].scene.depth : 0;
            if (const auto it=routes_.find(route_id); render && it!=routes_.end()) {
                const auto& route=it->second;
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
                if (cut.early) selection_+="  early capture: complete shader read transition, stamp required\n";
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
                const auto* entry=survey_.track(o.token);
                if (!entry) { selection_+="  expired depth track\n"; continue; }
                const auto& t=*entry;
                std::snprintf(line,sizeof line,
                    "  #%llu %ux%u %s: %u draws, alignment %.3f, %s (%d positive, %d negative)%s"
                    ", %d edges, upright %.3f, flip %.3f, HUD %.1f%%, evidence %s, floor %.3f, anchors %u"
                    ", lineage %llu, textures %u, witness %.3f/%.3f (%s, %d agree, %d against)\n",
                    static_cast<unsigned long long>(o.token),o.scene.shape.width,o.scene.shape.height,
                    site_name(o.site),o.scene.work.draws,t.score,
                    geometry_state(t.state()),t.votes.good(),t.bad,
                    o.primary?", primary":"",t.edges,t.upright,t.flipped,t.coverage*100,
                    evidence_name(t.decision.evidence),t.decision.floor,t.decision.anchors,
                    static_cast<unsigned long long>(t.lineage),t.textures,t.reading.centre,t.reading.rival,
                    t.reading.winner,t.witness.agreements(before),t.witness.against());
                selection_+=line;
            }
        }
        if (life_generation_) {
            trace.selected=selected_track ? selected_track->token : 0;
            trace.probe=probe.token;
            trace.stamp=stamp.expected;
            for (const auto& o:options) if (auto* b=inspect(trace,o.scene.depth)) {
                if (!b->token || o.token==trace.selected || (o.token==trace.probe && b->token!=trace.selected)) {
                    b->reversed=o.reversed;
                    b->site=o.site;
                    b->token=o.token;
                }
            }
        }
        if (probe_only && !probe.token && !maintaining) { gap(DepthDelivery::Hold); return; }
        // Wait for evidence without starving a new geometric measurement.
        if (!depth.resource && !probe.token && unknown && survey_.brief_gap(before)) {
            gap(DepthDelivery::Uncertain);
            return;
        }
        const LayerWatch::Layer layer=!render && (depth.resource || probe.token) ?
            layer_for(back) : LayerWatch::Layer{};
        Picture extra;
        if (layer.id) extra={native(layer.id),state_of_usage(of(layer_states_,layer.id))};
        SignalOrigin origin{signal_epoch_};
        const int observation=maintaining || watching ? 0 : pick.probe>=0 ? pick.probe : pick.show;
        if (observation>=0) {
            const auto& candidate=options[observation];
            const auto buffer=std::find_if(planes_.begin(),planes_.end(),
                [&](const auto& p){return p.first==candidate.scene.depth;});
            if (buffer!=planes_.end()) {
                const auto* entry=survey_.track(candidate.token);
                origin={signal_epoch_,buffer->second.id,candidate.token,candidate.reversed,
                        entry && entry->orientation<0};
                if (eligible && entry==sole && (pick.show>=0 || follow==FollowMode::Map || follow_.observable(*entry,before)))
                    origin.writer=sole->queue;
            }
        }
        if (follow!=FollowMode::Off && (!origin.token || !origin.resource || !origin.epoch)) {
            follow_.reset();
            if (maintaining) depth={};
            follow=FollowMode::Off;
            if (probe_only && !probe.token) { gap(DepthDelivery::Hold); return; }
        }
        const bool split=watching && follow!=FollowMode::Off;
        const bool join=depth.resource || probe.token || split;
        info.relayed=relay && probe_only && !maintaining && follow==FollowMode::Off;
        const Publish result=bridge_.publish(queue,{back,D3D12_RESOURCE_STATE_PRESENT},
                                             probe_only && !maintaining ? Picture{} : depth,info,Extra::Layer,extra,layer.empty_alpha,probe,
                                             join ? render : nullptr,join ? stamp : Stamp12{},probe_only,origin,
                                             use>=0?options[use].token:0,follow,
                                             split?sources[0].texture:Picture{});
        if (result==Publish::Failed) reset_observers();
        record(result==Publish::Busy ? DepthDelivery::Busy :
               result==Publish::Settling ? DepthDelivery::Settling :
               result==Publish::Idle ? DepthDelivery::Idle :
               result==Publish::Failed ? DepthDelivery::Failed :
               conditional(follow) ? DepthDelivery::Tracking :
               info.relayed ? DepthDelivery::Colour : probe_only ? DepthDelivery::Private :
               depth.resource ? DepthDelivery::Depth : DepthDelivery::Flat);
        if (result==Publish::Done && !probe_only && pick.show>=0) focus_=choice.depth;
        if (render && telling_==1 && (depth.resource || probe.token))
            selection_+=result==Publish::Done ? "  both copies queued, private GPU join\n" :
                                               "  pair not submitted\n";
        // Even a probe that exceeded the temporary texture budget must yield
        // its turn to the next candidate.
        if (probe.token && result==Publish::Done) {
            if (options[pick.probe].site==DepthSite::AcrossQueuesScene) ++scene_probes_;
            survey_.submitted(probe.token,before);
            // At most one readback is in flight. Failed receipts are
            // discarded by the bridge and never become measurements.
            if (bridge_.probing()) {
                const auto& c=options[pick.probe];
                corner_epoch_=signal_epoch_;
                pending_submit_ms_=before;
                pending_score_={{c.token,pictures_,selected_track ? selected_track->token : 0,
                    GetTickCount64(),bridge_.engine_generation(),c.scene.shape.width,
                    c.scene.shape.height,uint32_t(c.primary),c.site}};
                pending_score_.early=stamp.expected && std::any_of(frame_.cuts.begin(),frame_.cuts.end(),
                    [&](const auto& cut){return cut.first==c.scene.depth && cut.second.early &&
                                              cut.second.stamp==stamp.expected;});
                pending_grid_={pictures_,0,origin.resource,c.token,origin.epoch,
                    pending_score_.generation,uint32_t(colour_desc.Format),
                    uint32_t(BridgeProducer12::shareable(colour_desc.Format)),uint32_t(space),raw_space,
                    uint32_t(colour_desc.Width),colour_desc.Height,c.scene.shape.width,c.scene.shape.height,
                    uint32_t(c.reversed),uint32_t(origin.flip)};
                pending_grid_.site=uint32_t(c.site);
            }
        }
        if (result==Publish::Done) {
            if (probe_only) {
                ++private_probes_;
                if (info.relayed) { ++relayed_; account(result,true,false); }
                return;
            }
            if (pick.show>=0) {
                if (options[pick.show].site==DepthSite::AcrossQueuesScene) ++scene_submissions_;
                survey_.delivered(before);
            }
            else survey_.end_recovery();
        }
        if (result == Publish::Failed)
            say(reshade::log::level::error, "SyPlay3D: " + bridge_.last_error());
        account(result,!depth.resource,layer.id!=0);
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
        add("depth status: %s\n",depth_code(status_));
        add("submission wait: %llu spins, %.3f ms total, %.3f ms max\n",
            static_cast<unsigned long long>(spin_count_),spin_ms_,worst_spin_ms_);
        add("stereo continuity: %u missed copies held, %u missing routes held, %u private rechecks, %llu GPU mismatches"
            " | tracking: %llu maintained, %llu denied, %llu flat watches\n",
            missing_copies_,empty_routes_,private_probes_,static_cast<unsigned long long>(bridge_.mismatches()),
            bridge_.maintained(),bridge_.denied(),bridge_.watched());
        add("colour relay: %s, %u submitted during depth checks\n",
            bridge_.inertia_requested()?"engine controls inertia":"legacy hold",relayed_+bridge_.relayed_trials());
        add("stamped scene pass: %u candidates, %u probes submitted, %u pairs submitted, %u unordered, %u ineligible, %u pending\n",
            scene_candidates_,scene_probes_,scene_submissions_,scene_unordered_,scene_ineligible_,scene_wait_);
        add("depth recovery: %llu searched, %llu recovered, %llu refused\n",
            bridge_.searched(),bridge_.recovered(),bridge_.refused());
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
                of(layer_states_, layer.id),
                over_ ? ", laid over the picture kept before it"
                      : layer_for(back).id ? "" : ": NOT TAKEN");
        } else if (!without_) {
            out += "interface: left in the picture\n";
        }
        if (without_) out += "interface: in the picture, which goes without it too\n";
        if (!views_note_.empty()) out += "two views: " + views_note_ + "\n";
        if (own_views_mode()) out += weapon.report() + pieces.report();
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
    RecipeChannel recipes_;
    DepthRecipe told_,learned_;
    uint32_t told_by_=0,heard_by_=0;
    DepthFollow follow_;
    std::vector<uint64_t> open_lineages_;
    uint64_t last_gate_token_=0;
    uint64_t last_denied_=0;
    // Observations are attached to existing lifetime and per-picture entries.
    struct ObservedPlane : PlaneState {
        uint64_t id=0,born=0;
        uint32_t width=0,height=0,samples=0,format=0;
        bool watched=false;
        void identify(DepthSurface& b) const {
            b.id=id; b.born=born; b.width=width; b.height=height;
            b.samples=samples; b.format=format;
        }
    };
    DepthLifecycleLog life_;
    bool life_ready_=false;
    uint32_t life_generation_=0,next_lane_=0;
    uint64_t lifetimes_=0,focus_=0,signal_epoch_=1;
    std::array<std::pair<uintptr_t,uint32_t>,16> lanes_{};
    GeometryLog scores_;
    ProbeChannel probes_;
    ScoutChannel scouts_;
    ProbeTag pending_grid_{};
    double pending_submit_ms_=-1;
    ContinuityLog passive_log_;
    ContinuityObserver passive_;
    bool passive_ready_=false;
    CornerLog corner_log_;
    CornerObserver corner_;
    uint64_t corner_epoch_=0;
    bool corner_ready_=false;
    GeometrySample pending_score_;
    unsigned missing_copies_=0,empty_routes_=0,private_probes_=0,relayed_=0;
    unsigned scene_candidates_=0,scene_probes_=0,scene_submissions_=0;
    unsigned scene_unordered_=0,scene_ineligible_=0,scene_wait_=0;
    uint64_t last_mismatches_=0;
    uint64_t submitted_=0;
    std::unordered_map<uint64_t,DepthOrder> order_;
    std::unordered_map<uint64_t,ObservedRoute> routes_;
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
    // For a game that draws its own two views: our twins of its picture before its
    // interface, what the shown picture is like, and whether the last one went so.
    ComPtr<ID3D12Resource> clean_[4];
    int clean_turn_=0;
    std::mutex clean_mutex_;
    std::atomic<uint32_t> copies_seen_{0}, copies_kept_{0}, copies_other_{0}, copies_in_pass_{0},
                          copies_failed_{0};
    KeptWatch kept_watch_;
    // The same for a game without HDR: ours, that get its two views as it copies them.
    struct PartTwin {
        ComPtr<ID3D12Resource> texture;
        double used = 0;
        uint64_t read = 0;          // the submission of ours that reads it on another queue
    };
    static constexpr double kTwinIdleMs = 2000;
    PartTwin part_twins_[TwinTurns::kPlaces];   // these three under clean_mutex_
    std::vector<PartTwin> old_twins_;           // of another size: the card may not be done
    TwinTurns turns_;
    PartTwin view_before_;                      // the last view copied, for shift_views
    PartsWatch parts_watch_;
    // The views copied on one queue and shown by another, under clean_mutex_ too.
    static constexpr UINT kNumberBytes = 16;
    std::atomic<bool> crossing_=false;
    StampWriter12 numbers_;
    ComPtr<ID3D12Resource> number_now_, numbers_seen_;
    const uint8_t* numbers_at_ = nullptr;
    OrderProof order_proof_;
    std::atomic<bool> both_left_=false, maybe_left_=false;     // what it says, for whoever records
    std::atomic<uint32_t> parts_seen_{0}, parts_kept_{0}, parts_missed_{0}, parts_small_{0},
                          parts_other_{0};
    std::atomic<bool> layered_=false;   // the last picture's interface was apart
    std::atomic<bool> plain_=true;      // and it was one for an ordinary screen
    std::string views_note_;        // two views: how the interface went, for the diary
    std::atomic<uint64_t> shown_shape_{0};
    std::atomic<uint32_t> shown_format_{0};
    bool over_=false, without_=false;
    uint32_t height_=0;
    std::vector<std::pair<uint64_t, ObservedPlane>> planes_;       // of every depth buffer
    std::vector<std::pair<uint64_t, Touch>> touched_;
    std::vector<std::pair<uint64_t, uint32_t>> layer_states_;   // what each was last put in
    RouteTrace route_trace_; // outlives the bridge, including its final receipt drain
    BridgeProducer12 bridge_;
    bool opened_ = false;
    double retry_at_ = 0;
    Record frame_;                      // everything submitted since the last picture
    LayerWatch layer_watch_;
    bool reversed_ = false;
    int telling_ = 0;
    StepTrace steps_;
    std::vector<std::pair<uint64_t, Move>> turned_;     // the last change of state of each
    bool split_ = false;                // some come in two halves
    std::string told_text_;             // written, but for the steps the card still copies
    uint64_t pictures_ = 0, repeated_ = 0;
    uint32_t unsure_ = 0;
    uint64_t spin_count_=0;
    double spin_ms_=0, worst_spin_ms_=0;
    DepthStatus status_=DepthStatus::Absent;
    unsigned skip_reported_=0;
    uint32_t width_ = 0;                // of the last picture
    MainChain chains_;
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

ID3D12GraphicsCommandList* commands_of(api::command_list* list) {
    return reinterpret_cast<ID3D12GraphicsCommandList*>(uintptr_t(list->get_native()));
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
        if (!is_d3d12(device)) return;
        if (Capture* c = capture_of(device)) c->pieces.end();
        device->destroy_private_data<Capture>();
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
        if (graphics || !compute || !own_views_mode()) return;
        for (uint32_t i = 0; i < count; ++i) {
            if (parts[i].type != api::pipeline_subobject_type::compute_shader || !parts[i].count || !parts[i].data) continue;
            const auto& shader = *static_cast<const api::shader_desc*>(parts[i].data);
            // One may take the place of another that is gone.
            if (const auto step = nanite_step(shader.code, shader.code_size); step != NaniteStep::none)
                c->steps_of.put(pipeline.handle, uint8_t(step));
        }
    });
}
void on_destroy_pipeline(api::device* device, api::pipeline pipeline) {
    guarded([&] {
        if (Capture* c = capture_of(device)) {
            c->pipelines.remove(pipeline.handle);
            c->steps_of.remove(pipeline.handle);
        }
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
        if (own_views_mode() && desc.type == api::resource_type::buffer &&
            (desc.usage & api::resource_usage::unordered_access) != api::resource_usage::undefined)
            if (Capture* c = capture_of(device)) c->pieces.buffer_made(native(resource.handle));
        if (own_views_mode() && desc.type == api::resource_type::texture_2d &&
            (desc.usage & api::resource_usage::render_target) != api::resource_usage::undefined &&
            Capture::one_picture(native(resource.handle)->GetDesc()))
            if (Capture* c = capture_of(device)) c->sheets.put(resource.handle, 1);
        if (desc.type != api::resource_type::texture_2d ||
            (desc.usage & api::resource_usage::depth_stencil) == api::resource_usage::undefined)
            return;
        if (Capture* c = capture_of(device)) c->depth_made(resource.handle, uint32_t(usage),desc);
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
        if (c) c->sheets.remove(resource.handle);
        if (c && own_views_mode()) {
            c->weapon.buffer_gone(resource.handle);
            c->pieces.buffer_gone(resource.handle);
        }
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
    const Steps looking = steps_on;
    s.untouched = (looking == Steps::taking || looking == Steps::before_only) && s.target_count && s.targets[0];
    s.depth = next ? s.record.introduce(next) : 0;
    s.writable_view=s.depth && (s.capture.seeking() || diary_on) && s.capture.writable(depth.handle,s.depth);
    s.record.watch.bind(s.depth);

    s.layer = 0;
    s.shown = 0;
    s.elsewhere = false;
    s.elsewhere_on = 0;
    std::fill(std::begin(s.spoiled), std::end(s.spoiled), 0);
    s.canvases = 0;
    s.canvas_told = false;
    const bool alone = count == 1 && !s.depth, views = own_views_mode();
    int spoiled = 0;
    for (uint32_t i = 0; i < (std::min)(count, 4u); ++i) {
        if (!targets[i].handle) continue;
        const uint64_t target = list->get_device()->get_resource_from_view(targets[i]).handle;
        uint8_t bits;
        D3D12_RESOURCE_DESC like;
        if (views && s.capture.like_shown(target, like))
            s.canvas[s.canvases++] = {count == 1 ? PartsWatch::What::Drew : PartsWatch::What::Covered,
                                      target, 0, 0, {}, int(like.Width), int(like.Height)};
        if (!s.capture.layers.get(target, bits)) {
            if (!s.elsewhere) s.elsewhere_on = target;
            s.elsewhere = true;
        } else if (bits == Capture::kShown) {
            s.shown=target;
        } else if (bits == Capture::kMayHold && !alone) {
            if (!s.elsewhere) s.elsewhere_on = target;
            s.elsewhere = true;
            s.spoiled[i] = target;
            ++spoiled;
        } else if (bits == Capture::kMayHold) {
            const D3D12_RESOURCE_DESC d = native(target)->GetDesc();
            s.layer = target;
            s.layer_width = float(d.Width);
            s.layer_height = float(d.Height);
        }
    }
    // Unreal blurs the picture and empties the layer there by one draw onto both.
    s.veil = views && count == 2 && !s.depth && s.canvases == 1 && spoiled == 1;
}

// What this draw means for the textures that may hold an interface.
void tell_layers(ListState& s, uint64_t vertices) {
    using What = LayerWatch::What;
    if (s.target_count && (s.pipeline & kMasked)) return;
    for (const uint64_t id : s.spoiled)
        if (id) s.record.layer(id, s.veil ? What::Laid : What::Covered);
    const bool views = own_views_mode(), blended = views && (s.pipeline & kBlends);
    if (s.elsewhere)
        s.record.layer(0, What::Elsewhere, s.view.width, views ? s.elsewhere_on : 0, blended);
    // A game that draws its own two views may lay its interface on the shown picture
    // itself: told too, for the picture it kept before.
    if (s.shown && views) s.record.layer(0, What::Final, s.view.width, s.shown, blended);
    if (over_all_of_the_layer(s))
        s.record.layer(s.layer, s.pipeline & kBlends || vertices != 3 ? What::Laid
                                                                      : What::Covered);
}

// And for the picture a game puts together from its two views. `corners` is 0 when only
// the card knows how many there are.
void tell_parts(ListState& s, uint64_t corners, bool blended) {
    if (!s.canvases || (s.pipeline & kMasked)) return;
    if (s.canvas[0].what == PartsWatch::What::Drew) {
        PartsWatch::Event e = s.canvas[0];
        e.at = {int(s.view.x), int(s.view.y), int(s.view.x + s.view.width),
                int(s.view.y + s.view.height)};
        e.corners = uint8_t((std::min)(corners, uint64_t(7)));
        e.blended = blended;
        s.record.part(e);
    } else if (!s.canvas_told) {
        for (uint32_t i = 0; i < s.canvases; ++i) s.record.part(s.canvas[i]);
        s.canvas_told = true;
    }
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
            s->capture.weapon.close(commands_of(list), s->held, !s->in_pass && !s->suspending);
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
        // Never inject a copy inside, or between two halves of, a render pass.
        s->early_read=0;
        api::resource_view views[4] = {};
        for (uint32_t i = 0; i < count && i < 4; ++i) views[i] = targets[i].view;
        bind(list, *s, count, views, depth ? depth->view : api::resource_view{});
        if (s->untouched && (flags & api::render_pass_flags::resume) == api::render_pass_flags::none)
            s->capture.look_before(list, *s);
        s->untouched = false;           // no copy inside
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
        // A pass that does not begin with what a target held.
        if (own_views_mode() &&
            (flags & api::render_pass_flags::resume)==api::render_pass_flags::none)
            for (uint32_t i = 0; i < count && i < 4; ++i)
                if (targets[i].view.handle && targets[i].load_op != api::render_pass_load_op::load)
                    s->capture.covered(
                        *s, list->get_device()->get_resource_from_view(targets[i].view).handle);
        if (s->layer && targets[0].load_op == api::render_pass_load_op::clear)
            s->record.layer(s->layer, LayerWatch::What::Emptied, targets[0].clear_color[3]);
    });
    return false;
}
bool on_clear_target(api::command_list* list, api::resource_view view, const float color[4],
                     uint32_t rects, const api::rect*) {
    guarded([&] {
        const bool views = own_views_mode();
        ListState* s = view.handle && (!rects || views) ? list_of(list) : nullptr;
        if (!s) return;
        const uint64_t id = list->get_device()->get_resource_from_view(view).handle;
        if (views) s->capture.covered(*s, id);      // in part: which one is not worth telling
        if (rects) return;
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
        if (s->early_read==id) s->early_read=0;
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
        s->bound_pipeline=true;
        s->work.pipeline = pipeline.handle;
        s->work.step = s->capture.steps_of.get(pipeline.handle, bits) ? NaniteStep(bits) : NaniteStep::none;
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

// What WeaponEyes needs to know of a list: only listened to in a game with two views.
bool for_graphics(api::shader_stage stages) {
    return (stages & api::shader_stage::vertex) != static_cast<api::shader_stage>(0);
}
bool for_compute(api::shader_stage stages) {
    return (stages & api::shader_stage::compute) != static_cast<api::shader_stage>(0);
}
void on_lay_out(api::command_list* list, api::shader_stage stages, api::pipeline_layout layout, uint32_t first,
                uint32_t count, const api::descriptor_table* tables, uint32_t, const uint32_t*) {
    guarded([&] {
        ListState* s = list_of(list);
        if (!s) return;
        if (!count && for_graphics(stages)) s->held.lay_out(layout.handle);
        if (!for_compute(stages)) return;
        s->work.lay_out(layout.handle);
        for (uint32_t i = 0; i < count; ++i)
            if (auto* const p = s->work.param(first + i)) p->kind = NaniteEyes::Work::table, p->value = tables[i].handle;
    });
}
// What NaniteEyes puts back after itself.
void on_words(api::command_list* list, api::shader_stage stages, api::pipeline_layout, uint32_t place, uint32_t first,
              uint32_t count, const void* values) {
    if (!for_compute(stages)) return;
    guarded([&] { if (ListState* s = list_of(list)) s->work.set_words(place, first, count, values); });
}
void on_address(NaniteEyes::Work& work, uint32_t place, const api::descriptor_table_update& update) {
    using Work = NaniteEyes::Work;
    Work::Param* const p = work.param(place);
    if (!p) return;
    p->kind = Work::nothing;
    if (update.count != 1 || !update.descriptors) {
        work.odd = true;
        return;
    }
    switch (update.type) {
    case api::descriptor_type::constant_buffer: p->kind = Work::constants; break;
    case api::descriptor_type::buffer_shader_resource_view: p->kind = Work::read; break;
    case api::descriptor_type::buffer_unordered_access_view: p->kind = Work::written; break;
    default: work.odd = true; return;           // rays, or what comes after them
    }
    const auto& at = *static_cast<const api::buffer_range*>(update.descriptors);
    p->buffer = at.buffer.handle ? native(at.buffer.handle) : nullptr;
    p->offset = at.offset;
}
void on_init_layout(api::device* device, uint32_t count, const api::pipeline_layout_param* params,
                    api::pipeline_layout layout) {
    guarded([&] {
        Capture* c = capture_of(device);
        if (!c || !layout.handle) return;
        int resources = -1;
        int8_t constants[4] = {-1, -1, -1, -1};
        for (uint32_t i = 0; i < count && i < NaniteEyes::Work::kMost; ++i) {
            const api::pipeline_layout_param& p = params[i];
            const auto its = [&](const api::descriptor_range& r) {
                const bool table = p.type == api::pipeline_layout_param_type::descriptor_table ||
                                   p.type == api::pipeline_layout_param_type::descriptor_table_with_flags;
                if (r.dx_register_space) return;
                if (table && resources < 0 && !r.binding && !r.dx_register_index && r.count >= 5 &&
                    (r.type == api::descriptor_type::buffer_shader_resource_view ||
                     r.type == api::descriptor_type::texture_shader_resource_view))
                    resources = int(i);
                if (!table && r.type == api::descriptor_type::constant_buffer && r.dx_register_index < 4)
                    constants[r.dx_register_index] = int8_t(i);
            };
            switch (p.type) {
            case api::pipeline_layout_param_type::push_descriptors: its(p.push_descriptors); break;
            case api::pipeline_layout_param_type::descriptor_table:
            case api::pipeline_layout_param_type::push_descriptors_with_ranges:
                for (uint32_t k = 0; k < p.descriptor_table.count; ++k) its(p.descriptor_table.ranges[k]);
                break;
            case api::pipeline_layout_param_type::descriptor_table_with_flags:
            case api::pipeline_layout_param_type::push_descriptors_with_ranges_and_flags:
                for (uint32_t k = 0; k < p.descriptor_table_with_flags.count; ++k) its(p.descriptor_table_with_flags.ranges[k]);
                break;
            default: break;
            }
        }
        c->pieces.laid_out(layout.handle, resources, constants);
    });
}
void on_constants(api::command_list* list, api::shader_stage stages, api::pipeline_layout, uint32_t place,
                  const api::descriptor_table_update& update) {
    if (for_compute(stages)) guarded([&] { if (ListState* s = list_of(list)) on_address(s->work, place, update); });
    if (!for_graphics(stages)) return;
    guarded([&] {
        ListState* s = list_of(list);
        if (!s) return;
        if (update.type != api::descriptor_type::constant_buffer || update.count != 1 || !update.descriptors)
            return s->held.unset(place);
        const auto& at = *static_cast<const api::buffer_range*>(update.descriptors);
        if (at.buffer.handle) s->held.set(place, native(at.buffer.handle), at.offset);
        else s->held.unset(place);
    });
}
void on_index_buffer(api::command_list* list, api::resource buffer, uint64_t offset, uint32_t) {
    guarded([&] {
        if (ListState* s = list_of(list)) s->held.index_buffer = buffer.handle, s->held.index_offset = offset;
    });
}
void on_scissors(api::command_list* list, uint32_t first, uint32_t count, const api::rect* rects) {
    guarded([&] {
        ListState* s = list_of(list);
        if (!s) return;
        s->held.one_scissor = !first && count == 1;
        if (s->held.one_scissor) s->held.scissor = {rects->left, rects->top, rects->right, rects->bottom};
    });
}

void on_barrier(api::command_list* list, uint32_t count, const api::resource* resources,
                const api::resource_usage* from, const api::resource_usage* to) {
    guarded([&] {
        ListState* s = list_of(list);
        if (!s) return;
        const bool views = own_views_mode();
        for (uint32_t i = 0; i < count; ++i) {
            // Another takes its place, or a shader may write anywhere in it.
            if (views && (from[i] == api::resource_usage::undefined ||
                          (to[i] & api::resource_usage::unordered_access) != 0))
                s->capture.covered(*s, resources[i].handle);
            // Not a change of state: another resource takes the place in memory, or this
            // one begins there.
            if (from[i] == api::resource_usage::undefined) {
                s->early_read=s->recent_write=0;
                s->record.worked_on(resources[i].handle,kAlias);
                ++s->record.aliases;
                continue;
            }
            uint8_t bits;
            if (from[i] == to[i] || !resources[i].handle) continue;
            if (views) s->capture.pieces.moved(resources[i].handle, uint32_t(to[i]));
            const auto id=resources[i].handle;
            // Said after the whole call: one that changes twice in it is no longer as told here.
            if (steps_on != Steps::off && std::count_if(resources, resources + count, [&](api::resource r) { return r.handle == id; }) == 1)
                s->capture.look_after(list, *s, {id, uint32_t(from[i]), uint32_t(to[i])});
            constexpr uint32_t shader_read=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
                                           D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
            const bool exit_write=uint32_t(from[i])==kWritten && uint32_t(to[i])==shader_read;
            if (s->recent_write==id) {
                s->early_read=exit_write && !s->in_pass && !s->record.aliases ? id : 0;
                s->read_planes=1;
                s->recent_write=0;
            } else if (s->early_read==id) {
                if (!exit_write || ++s->read_planes>2) s->early_read=0;
            }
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
        if (s->early_read) s->capture.finish_read(list,*s);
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
        if (s->untouched && !s->in_pass && !(s->pipeline & kMasked)) s->capture.look_before(list, *s);
        ++s->record.draws;
        if (s->shown && !(s->pipeline & kMasked)) s->record.output=s->shown;
        tell_layers(*s, vertices);
        tell_parts(*s, indirect ? 0 : vertices, (s->pipeline & kBlends) != 0);
        if (!s->depth) {
            const int compare=s->pipeline>>4;
            const int sign=(compare==D3D12_COMPARISON_FUNC_GREATER ||
                            compare==D3D12_COMPARISON_FUNC_GREATER_EQUAL) ? 1 :
                           (compare==D3D12_COMPARISON_FUNC_LESS ||
                            compare==D3D12_COMPARISON_FUNC_LESS_EQUAL) ? -1 : 0;
            s->loose.record(vertices,indirect,(s->pipeline & kWrites)!=0,
                            !(s->pipeline & kMasked),sign);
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
bool on_draw_indexed(api::command_list* list, uint32_t indices, uint32_t instances, uint32_t first,
                     int32_t base, uint32_t first_instance) {
    drawn(list, uint64_t(indices) * instances, 0);
    bool made = false;
    if (own_views_mode())
        guarded([&] {
            ListState* s = list_of(list);
            if (s && s->depth)
                made = s->capture.weapon.draw(commands_of(list), s->held,
                                              {indices, instances, first, base, first_instance});
        });
    if (made) return true;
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
        if (s->work.step != NaniteStep::none && own_views_mode() && !s->in_pass && !s->suspending) {
            struct Binder final : NaniteEyes::Binder {
                api::command_list* const list;
                explicit Binder(api::command_list* l) : list(l) {}
                void lay(uint64_t layout) override {
                    list->bind_descriptor_tables(api::shader_stage::all_compute, {layout}, 0, 0, nullptr);
                }
                void bind(uint64_t layout, uint32_t place, uint64_t table) override {
                    const api::descriptor_table its = {table};
                    list->bind_descriptor_tables(api::shader_stage::all_compute, {layout}, place, 1, &its);
                }
            } binder(list);
            s->capture.pieces.before(commands_of(list), s->work, binder, s->capture.weapon);
        }
        if (!diary_on) return;
        PassLog::State state;
        state.compute = true;
        s->record.log.pass(state, 0);
    });
    return false;
}
bool on_indirect(api::command_list* list, api::indirect_command type, api::resource arguments, uint64_t offset,
                 uint32_t count, uint32_t) {
    // Direct3D 12 does not say what an indirect command is: the pipeline does. How many
    // there really are is only known to the card; `count` is the most there can be.
    ListState* s = list_of(list);
    if (!s) return false;
    if (type != api::indirect_command::dispatch && type != api::indirect_command::dispatch_rays &&
        s->kind == ListState::Kind::Draws) {
        drawn(list, 0, std::clamp(count, 1u, 64u));
        // The weapon may be among these too: seen when it comes through to the card's list.
        if (own_views_mode() && s->depth)
            guarded([&] { s->capture.weapon.indirect(commands_of(list), s->held, native(arguments.handle), offset); });
    } else {
        on_dispatch(list, 0, 0, 0);
    }
    return false;
}

void note_copy(api::command_list* list, const char* what, api::resource from, api::resource to,
               bool whole = false, const char* arrow = " ->") {
    guarded([&] {
        ListState* s = to.handle ? list_of(list) : nullptr;
        uint8_t bits;
        const bool shown = s && s->capture.layers.get(to.handle,bits) && bits==Capture::kShown;
        if (shown) s->record.output=to.handle;
        // A game that draws its own two views: a picture copied whole onto the shown
        // one stood for it, and one copied elsewhere before that was kept as it was.
        if (s && whole && from.handle && own_views_mode()) {
            uint64_t twin = 0;
            // Kept from any picture that cannot hold an interface: the shown one too.
            if (shown) s->record.layer(0, LayerWatch::What::Stood, 0, from.handle);
            else if (!s->capture.layers.get(from.handle, bits) || bits == Capture::kShown)
                twin = s->capture.keep_clean(list, *s, from.handle);
            D3D12_RESOURCE_DESC d;
            if (s->capture.like_shown(to.handle, d))
                s->record.part({PartsWatch::What::Whole, to.handle, from.handle, twin, {},
                                int(d.Width), int(d.Height), 0, false, 0,
                                shown ? s->capture.number_seen(list, *s) : 0});
        }
        if (s && diary_on && native(to.handle)->GetDesc().Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D)
            s->record.log.note(what, native(from.handle), arrow, native(to.handle));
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
    note_copy(list, "copy", from, to, true);
    return false;
}
bool on_copy_region(api::command_list* list, api::resource from, uint32_t subresource,
                    const api::subresource_box* from_box, api::resource to, uint32_t to_part,
                    const api::subresource_box* to_box, api::filter_mode) {
    if (!subresource) watch_depth_copy(list,from);
    // A game that draws its own two views: all of one picture onto all of another of
    // the same size is a whole copy by another name, with boxes or without.
    bool whole = false;
    if (!subresource && !to_part && from.handle && to.handle && own_views_mode())
        guarded([&] {
            const D3D12_RESOURCE_DESC a = native(from.handle)->GetDesc(),
                                      b = native(to.handle)->GetDesc();
            const auto all = [&](const api::subresource_box* box) {
                return !box || (!box->left && !box->top && !box->front && box->right == a.Width &&
                                box->bottom == a.Height && box->back <= 1);
            };
            whole = a.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D &&
                    b.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D && a.Width == b.Width &&
                    a.Height == b.Height && a.MipLevels == 1 && b.MipLevels == 1 &&
                    a.DepthOrArraySize == 1 && b.DepthOrArraySize == 1 && all(from_box) &&
                    all(to_box);
        });
    char arrow[64] = " ->";
    if (!whole && from_box)
        std::snprintf(arrow, sizeof arrow, " (%ux%u to %u,%u) ->", from_box->right - from_box->left,
                      from_box->bottom - from_box->top, to_box ? to_box->left : 0, to_box ? to_box->top : 0);
    note_copy(list, whole ? "copy" : "copy part of", from, to, whole, arrow);
    bool made = false;
    if (!whole && !to_part && from.handle && to.handle && own_views_mode())
        guarded([&] {
            if (ListState* s = list_of(list))
                made = s->capture.keep_part(list, *s, from.handle, subresource, from_box, to.handle,
                                            to_box);
        });
    return made;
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
        // The bundle can be replayed against several parents. Never mutate it.
        if (s->shown && b->loose.colour) s->record.output=s->shown;
        if (b->loose.colour) tell_parts(*s, 0, false);
        if (s->depth && b->loose.written.draws) {
            s->record.worked_on(s->depth,kDrawnWith);
            s->record.watch.draw_bundle(b->loose.written);
            of(s->record.greater,s->depth)+=b->loose.direction;
            s->record.aliases=0;
            // Do not certify a saved pre-bundle snapshot as the last writer.
            s->recent_write=0;
        }
        // An explicitly bound PSO persists on the calling command list.
        if (b->bound_pipeline) {
            s->kind=b->kind;
            s->pipeline=b->pipeline;
        }
    });
}

void on_destroy_swapchain(api::swapchain* chain, bool) {
    guarded([&] {
        Capture* c = capture_of(chain->get_device());
        if (!c) return;
        for (uint32_t i = 0; i < chain->get_back_buffer_count(); ++i)
            c->layers.remove(chain->get_back_buffer(i).handle);
        c->let_go(chain->get_native());
    });
}

void on_present(api::command_queue* queue, api::swapchain* chain, const api::rect*,
                const api::rect*, uint32_t, const api::rect*) {
    guarded([&] {
        Capture* c = capture_of(chain->get_device());
        ID3D12Resource* back = c ? native(chain->get_current_back_buffer().handle) : nullptr;
        if (back) {
            uint32_t raw_space=0;
            const auto space=color_space_of(chain,&raw_space);
            c->present(reinterpret_cast<ID3D12CommandQueue*>(
                           static_cast<uintptr_t>(queue->get_native())),
                       chain->get_native(), window_rank(chain), back, space,raw_space);
        }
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
    if (!own_views_mode()) return;
    reshade::register_event<addon_event::bind_descriptor_tables>(on_lay_out);
    reshade::register_event<addon_event::push_descriptors>(on_constants);
    reshade::register_event<addon_event::push_constants>(on_words);
    reshade::register_event<addon_event::init_pipeline_layout>(on_init_layout);
    reshade::register_event<addon_event::bind_index_buffer>(on_index_buffer);
    reshade::register_event<addon_event::bind_scissor_rects>(on_scissors);
}

}  // namespace sj3d
