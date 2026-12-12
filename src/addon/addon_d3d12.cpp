// The capture in a Direct3D 12 game.
//
// The game records its command lists on several threads and submits them in another
// order: what each list does to the depth buffers is written down with the list, and
// counted when it is submitted. Nothing of ours is recorded in them. When the picture
// is presented, the scene's depth is copied from where it is, in the state the game's
// own barriers have left it.
#include <windows.h>

#include <d3d12.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "addon/address_table.h"
#include "addon/common.h"
#include "addon/frame_watch.h"
#include "addon/layer_watch.h"
#include "addon/pass_log.h"
#include "addon/plane_state.h"
#include "bridge/producer12.h"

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

// The states a shader can read in.
constexpr uint32_t kShaderReads = uint32_t(api::resource_usage::shader_resource);

// What is known of some command lists: of one, or of all those of a picture.
struct Record {
    FrameWatch watch;
    std::vector<Move> moves;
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
    // The only target, if it may hold an interface.
    uint64_t layer = 0;
    float layer_width = 0, layer_height = 0;
    bool elsewhere = false;             // other targets, the shown picture apart
    uint64_t spoiled[4] = {};           // those that could have held one, if bound alone
    bool dropped_at_end = false;        // the render pass does not keep its depth
    api::viewport view = {};

    explicit ListState(Capture& c) : capture(c) {}
    void reset() {
        record.watch.reset();
        record.moves.clear();
        record.greater.clear();
        record.log.clear();
        record.draws = record.aliases = loose_draws = target_count = 0;
        pipeline = kWrites | kTests;
        kind = Kind::Unknown;
        depth = layer = 0;
        elsewhere = false;
        std::fill(std::begin(spoiled), std::end(spoiled), 0);
        dropped_at_end = false;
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

    void depth_made(uint64_t id, uint32_t usage) {
        depths.put(id, 1);
        const std::lock_guard lock(mutex_);
        of(planes_, id).start(usage);
    }
    void depth_gone(uint64_t id) {
        depths.remove(id);
        const std::lock_guard lock(mutex_);
        std::erase_if(planes_, [id](const auto& s) { return s.first == id; });
        std::erase_if(touched_, [id](const auto& s) { return s.first == id; });
    }

    void layer_gone(uint64_t id) {
        layers.remove(id);
        const std::lock_guard lock(mutex_);
        std::erase_if(layer_states_, [id](const auto& s) { return s.first == id; });
    }

    // A list is about to be submitted.
    void submit(const ListState& list) {
        const std::lock_guard lock(mutex_);
        for (const auto& r : list.record.kept) frame_.keep(uint64_t(uintptr_t(r.Get())));
        frame_.watch.merge(list.record.watch, [](uint64_t) {});
        const Touch touch{now_ms(), GetCurrentThreadId()};
        for (const Move& m : list.record.moves) {
            PlaneState& state = of(planes_, m.id);
            if (m.from != m.to) state.barrier(m.from, m.to);
            else if (m.to == kDrawnWith) state.drawn();
            else state.is_now(m.to);
            of(touched_, m.id) = touch;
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
        // Nothing was drawn since the last one: a picture made up between two others, or
        // the same again. It has no depth of its own.
        if (!frame_.draws) {
            ++repeated_;
            return;
        }
        ++pictures_;
        if (!opened_) open();
        const FrameWatch::Choice choice = frame_.watch.choose();
        if (choice.depth && choice.cleared_to >= 0.0f) reversed_ = choice.cleared_to < 0.5f;
        else if (choice.depth && of(frame_.greater, choice.depth))
            reversed_ = of(frame_.greater, choice.depth) > 0;
        const bool wanted = opened_ && bridge_.wanted();
        if (wanted && width_) publish(queue, choice, back, stamp.QuadPart, space);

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
        frame_.log.clear();
        frame_.greater.clear();
        frame_.draws = frame_.aliases = 0;
        frame_.watch.set_output(uint32_t(desc.Width), desc.Height);
        frame_.watch.next_frame();
        frame_.forget();
        layer_watch_.next_frame();
        frame_.kept_layers.clear();
    }

    // The game is about to give its swap chain another size, or to drop it.
    void let_go() {
        const std::lock_guard lock(mutex_);
        bridge_.finish();
    }

private:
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
            say(reshade::log::level::info, "SyPlay 3D: ready for the engine (Direct3D 12)");
        else
            say(reshade::log::level::error, "SyPlay 3D: " + err);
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

    void publish(ID3D12CommandQueue* queue, const FrameWatch::Choice& choice,
                 ID3D12Resource* back, int64_t stamp, ColorSpace space) {
        const double before = now_ms();
        FrameInfo info{pictures_, stamp, reversed_};
        info.color_space = space;
        BridgeProducer12::Picture depth;
        uint32_t usage = 0;
        if (choice.depth && !choice.saved && !sure_of(choice.depth, usage)) {
            ++unsure_;
            // Now and then: the engine keeps the picture before. Always: flat.
            if (before - sure_at_ < 1000.0) return;
            say(reshade::log::level::warning,
                "SyPlay 3D: the state of this game's depth cannot be told: it is shown flat");
        } else if (choice.depth && !choice.saved) {
            sure_at_ = before;
            depth = {frame_.keep(choice.depth), state_of_usage(usage)};
            if (DepthRange own; own_range(choice, reversed_, own)) {
                info.own_from = own.from;
                info.own_to = own.to;
            }
        } else if (choice.saved) {
            say(reshade::log::level::warning,
                "SyPlay 3D: this game clears its scene's depth before it shows the "
                "picture: it is shown flat");
        }
        const LayerWatch::Layer layer = depth.resource ? layer_for(back) : LayerWatch::Layer{};
        BridgeProducer12::Picture extra;
        if (layer.id) extra = {native(layer.id), state_of_usage(of(layer_states_, layer.id))};
        const Publish result = bridge_.publish(queue, {back, D3D12_RESOURCE_STATE_PRESENT},
                                               depth, info, Extra::Layer, extra,
                                               layer.empty_alpha);
        if (result == Publish::Failed)
            say(reshade::log::level::error, "SyPlay 3D: " + bridge_.last_error());
        CaptureStats stats = ledger_.add(result, now_ms() - before, 0.0, !depth.resource, layer.id != 0);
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
                choice.saved ? " (cleared since: LOST)" : "", choice.work.draws,
                static_cast<unsigned long long>(choice.work.vertices),
                reversed_ ? "reversed" : "not reversed", told_state(choice.depth));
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
    };

    ID3D12Device* const device_;        // outlives us
    // Of all that follows. Recursive: to let go of a depth buffer may be what destroys
    // it, and ReShade then tells us so at once. For the same reason what depth_gone()
    // uses is destroyed last.
    std::recursive_mutex mutex_;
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
        int compare = D3D12_COMPARISON_FUNC_LESS;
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
          const api::resource_view* targets, api::resource_view depth) {
    s.target_count = (std::min)(count, 4u);
    // Now: the game may put another view in the same place right after.
    for (uint32_t i = 0; i < s.target_count; ++i)
        s.targets[i] = diary_on && targets[i].handle
                           ? list->get_device()->get_resource_from_view(targets[i]).handle
                           : 0;
    s.depth = depth.handle ? s.record.introduce(
                                 list->get_device()->get_resource_from_view(depth).handle)
                           : 0;
    s.record.watch.bind(s.depth);

    s.layer = 0;
    s.elsewhere = false;
    std::fill(std::begin(s.spoiled), std::end(s.spoiled), 0);
    const bool alone = count == 1 && !s.depth;
    for (uint32_t i = 0; i < (std::min)(count, 4u); ++i) {
        if (!targets[i].handle) continue;
        const uint64_t target = list->get_device()->get_resource_from_view(targets[i]).handle;
        uint8_t bits;
        if (!s.capture.layers.get(target, bits)) {
            s.elsewhere = true;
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
        if (ListState* s = list_of(list)) bind(list, *s, count, targets, depth);
    });
}

void clear_depth(ListState& s, uint64_t id, float value) {
    s.record.watch.clear(id, value);
    s.record.worked_on(id, kWritten);
    if (!diary_on) return;
    char text[48];
    std::snprintf(text, sizeof text, "clear depth to %g:", value);
    s.record.log.note(text, native(id));
}

bool on_begin_pass(api::command_list* list, uint32_t count,
                   const api::render_pass_render_target_desc* targets,
                   const api::render_pass_depth_stencil_desc* depth, api::render_pass_flags) {
    guarded([&] {
        ListState* s = list_of(list);
        if (!s) return;
        api::resource_view views[4] = {};
        for (uint32_t i = 0; i < count && i < 4; ++i) views[i] = targets[i].view;
        bind(list, *s, count, views, depth ? depth->view : api::resource_view{});
        s->dropped_at_end =
            s->depth && depth->depth_store_op == api::render_pass_store_op::discard;
        if (s->depth && depth->depth_load_op == api::render_pass_load_op::clear)
            clear_depth(*s, s->depth, depth->clear_depth);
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
        if (s->dropped_at_end) s->record.watch.clear(s->depth, -1.0f);
        s->dropped_at_end = false;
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
                rect->right < int32_t(d.Width) || rect->bottom < int32_t(d.Height))
                return;
        }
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
                ++s->record.aliases;
                continue;
            }
            uint8_t bits;
            if (from[i] == to[i] || !resources[i].handle) continue;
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
        ++s->record.draws;
        tell_layers(*s, vertices);
        if (!s->depth) {
            ++s->loose_draws;
        } else if (s->pipeline & kWrites) {
            if (indirect) s->record.watch.draw_indirect(indirect);
            else s->record.watch.draw(vertices);
            s->record.worked_on(s->depth, kDrawnWith);
            s->record.aliases = 0;
            const int compare = s->pipeline >> 4;
            if (compare == D3D12_COMPARISON_FUNC_GREATER ||
                compare == D3D12_COMPARISON_FUNC_GREATER_EQUAL)
                ++of(s->record.greater, s->depth);
            else if (compare == D3D12_COMPARISON_FUNC_LESS ||
                     compare == D3D12_COMPARISON_FUNC_LESS_EQUAL)
                --of(s->record.greater, s->depth);
        }
        if (!diary_on) return;
        PassLog::State state;
        state.target_count = int(s->target_count);
        for (uint32_t i = 0; i < s->target_count; ++i)
            state.targets[i] = surface_of(s->targets[i]);
        state.depth = surface_of(s->depth);
        state.blend = (s->pipeline & kBlends) != 0;
        state.masked = s->target_count && (s->pipeline & kMasked);
        if (s->depth) {
            state.test = (s->pipeline & kTests) != 0;
            state.write = (s->pipeline & kWrites) != 0;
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
        ListState* s = diary_on ? list_of(list) : nullptr;
        if (!s) return;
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
        ListState* s = diary_on ? list_of(list) : nullptr;
        if (s && native(to.handle)->GetDesc().Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D)
            s->record.log.note(what, native(from.handle), " ->", native(to.handle));
    });
}
bool on_copy(api::command_list* list, api::resource from, api::resource to) {
    note_copy(list, "copy", from, to);
    return false;
}
bool on_copy_region(api::command_list* list, api::resource from, uint32_t,
                    const api::subresource_box*, api::resource to, uint32_t,
                    const api::subresource_box*, api::filter_mode) {
    note_copy(list, "copy part of", from, to);
    return false;
}

void on_execute_list(api::command_queue* queue, api::command_list* list) {
    guarded([&] {
        Capture* c = capture_of(queue->get_device());
        const ListState* s = c ? list_of(list) : nullptr;
        if (s) c->submit(*s);
    });
}

// A bundle: it draws into what the list has bound.
void on_execute_bundle(api::command_list* list, api::command_list* bundle) {
    guarded([&] {
        ListState *s = list_of(list), *b = s ? list_of(bundle) : nullptr;
        if (!s || !b) return;
        s->record.draws += b->record.draws;
        if (s->depth && b->loose_draws && (b->pipeline & kWrites))
            s->record.watch.draw_indirect(b->loose_draws);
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
    reshade::register_event<addon_event::init_pipeline>(on_init_pipeline);
    reshade::register_event<addon_event::destroy_pipeline>(on_destroy_pipeline);
    reshade::register_event<addon_event::init_resource>(on_init_resource);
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
    reshade::register_event<addon_event::execute_secondary_command_list>(on_execute_bundle);
    reshade::register_event<addon_event::init_swapchain>(on_init_swapchain);
    reshade::register_event<addon_event::destroy_swapchain>(on_destroy_swapchain);
    reshade::register_event<addon_event::present>(on_present);
}

}  // namespace sj3d
