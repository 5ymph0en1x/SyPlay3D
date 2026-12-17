// The capture in a Direct3D 11 game: its pictures, with the depth of their scene,
// handed to the engine's bridge.
//
// It changes nothing in the game: no resource is altered, no draw is skipped, and
// the pipeline state is put back. Without an engine it only counts draws.
#include <windows.h>

#include <d3d11_4.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <string>
#include <vector>

#include "addon/common.h"
#include "addon/depth_snapshot.h"
#include "addon/frame_watch.h"
#include "addon/interface_watch.h"
#include "addon/pass_log.h"
#include "bridge/producer.h"

namespace sj3d {
namespace {

using Microsoft::WRL::ComPtr;
namespace api = reshade::api;

// The engine asked how the picture now being made is made.
std::atomic<bool> diary_on = false;

ID3D11Resource* native(api::resource r) {
    return reinterpret_cast<ID3D11Resource*>(static_cast<uintptr_t>(r.handle));
}

// What goes with each context and each recorded command list. A context belongs to
// one thread at a time, except the immediate one when the game has asked Direct3D
// to protect it: another thread may then be presenting while this one draws.
struct __declspec(uuid("7a0f5c0e-93a1-4c55-8a5f-0d6a1f5b7c21")) ListState {
    SRWLOCK lock = SRWLOCK_INIT;
    const bool immediate;
    FrameWatch watch;
    PassLog log;
    // Does the bound state write depth? Asked again only when it may have changed.
    bool writes = false, writes_known = false;
    bool on_shown = false;              // drawing on the picture that will be shown
    uint64_t intermediate = 0;          // non-owning, only compared on this context
    bool has_depth = false;
    // The watch knows depth buffers by their address: while it does, they live.
    std::vector<ComPtr<ID3D11Texture2D>> kept;

    explicit ListState(bool immediate_) : immediate(immediate_) {}

    void forget() {
        std::erase_if(kept, [this](const ComPtr<ID3D11Texture2D>& t) {
            return !watch.knows(uint64_t(uintptr_t(t.Get())));
        });
    }
    ID3D11Texture2D* texture(uint64_t id) const {
        for (const auto& t : kept)
            if (uint64_t(uintptr_t(t.Get())) == id) return t.Get();
        return nullptr;
    }
    void keep(ID3D11Texture2D* t) {
        if (!texture(uint64_t(uintptr_t(t)))) kept.push_back(t);
    }
    bool writes_depth(ID3D11DeviceContext* ctx) {
        if (!writes_known) {
            ComPtr<ID3D11DepthStencilState> bound;
            UINT reference;
            ctx->OMGetDepthStencilState(&bound, &reference);
            D3D11_DEPTH_STENCIL_DESC desc = {};
            desc.DepthEnable = TRUE;
            desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;   // when none is bound
            if (bound) bound->GetDesc(&desc);
            writes = desc.DepthEnable && desc.DepthWriteMask == D3D11_DEPTH_WRITE_MASK_ALL;
            writes_known = true;
        }
        return writes;
    }
    // The watch's name for this depth buffer, 0 when it is none of our business.
    uint64_t introduce(ID3D11Resource* resource) {
        if (!resource) return 0;
        const uint64_t id = uint64_t(uintptr_t(resource));
        if (watch.knows(id)) return id;
        ComPtr<ID3D11Texture2D> found;
        if (FAILED(resource->QueryInterface(IID_PPV_ARGS(&found)))) return 0;
        D3D11_TEXTURE2D_DESC desc;
        found->GetDesc(&desc);
        const uint64_t name = uint64_t(uintptr_t(found.Get()));
        watch.add(name, {desc.Width, desc.Height, desc.SampleDesc.Count});
        keep(found.Get());
        return name;
    }
};

// Null for what ReShade did not announce: it is then left alone.
ListState* state_of(api::command_list* list) { return list->get_private_data<ListState>(); }

class Held {
public:
    explicit Held(ListState& state) : lock_(state.lock) { AcquireSRWLockExclusive(&lock_); }
    ~Held() { ReleaseSRWLockExclusive(&lock_); }
    Held(const Held&) = delete;
    Held& operator=(const Held&) = delete;

private:
    SRWLOCK& lock_;
};

// One per Direct3D device, always under the lock of its immediate context.
class __declspec(uuid("2f2c8a44-5d0b-4a5e-9a0c-61b7f0f3a9d2")) Capture {
public:
    // Direct3D's own device. A texture's GetDevice() answers with ReShade's stand-in
    // for it, and to hold that one would keep the game's device alive for ever.
    explicit Capture(ID3D11Device* device) : device_(device) {}

    // A scene about to be cleared: the engine will want it.
    void save(ID3D11DeviceContext* ctx, ID3D11Texture2D* depth) {
        if (!wanted_ || !depth) return;
        std::string err;
        saved_ = snapshot_.take(device_, ctx, depth, err);
        if (!saved_) say(reshade::log::level::warning, "SyPlay3D: " + err);
    }

    bool is_shown(ID3D11Resource* resource) const {
        return resource && uint64_t(uintptr_t(resource)) == shown_;
    }

    uint64_t intermediate_target(ID3D11Resource* resource) const {
        if (!wanted_ || !resource || !shown_width_) return 0;
        ComPtr<ID3D11Texture2D> texture;
        if (FAILED(resource->QueryInterface(IID_PPV_ARGS(&texture)))) return 0;
        D3D11_TEXTURE2D_DESC d{};
        texture->GetDesc(&d);
        if (d.Width != shown_width_ || d.Height != shown_height_ || d.ArraySize != 1 ||
            d.MipLevels != 1 || d.SampleDesc.Count != 1 || !(d.BindFlags & D3D11_BIND_SHADER_RESOURCE) ||
            (d.BindFlags & D3D11_BIND_UNORDERED_ACCESS) ||
            BridgeProducer::shareable(d.Format) != shown_format_) return 0;
        return uint64_t(uintptr_t(resource));
    }

    static bool over_scene(ID3D11DeviceContext* ctx, bool has_depth) {
        if (!has_depth) return true;
        ComPtr<ID3D11DepthStencilState> state;
        UINT ref;
        ctx->OMGetDepthStencilState(&state, &ref);
        if (!state) return false;
        D3D11_DEPTH_STENCIL_DESC d{};
        state->GetDesc(&d);
        return !d.DepthEnable || d.DepthFunc == D3D11_COMPARISON_ALWAYS;
    }

    void invalidate(uint64_t target) {
        candidate_.discard(target);
        if (target == shown_) {
            interface_.next_frame();
            clean_taken_ = via_intermediate_ = false;
        }
    }
    void forget_intermediate() { candidate_ = {}; }

    // At most one extra colour copy per candidate, never a readback. Verify
    // the actual bound views before handing a clean picture to the bridge.
    void draw_colour(ID3D11DeviceContext* ctx, const ListState& state, uint64_t vertices) {
        const uint64_t id = state.intermediate;
        if (!wanted_ || (id && !IntermediateWatch::quad(vertices) && !candidate_.tracks(id))) return;
        ComPtr<ID3D11BlendState> blend;
        float factor[4];
        UINT mask = 0, count = 1;
        ctx->OMGetBlendState(&blend, factor, &mask);
        D3D11_BLEND_DESC desc = {};
        desc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        if (blend) blend->GetDesc(&desc);
        if (!desc.RenderTarget[0].RenderTargetWriteMask) return;   // leaves no trace
        D3D11_VIEWPORT view = {};
        ctx->RSGetViewports(&count, &view);
        const bool whole = view.TopLeftX <= 0 && view.TopLeftY <= 0 &&
                           view.TopLeftX + view.Width >= float(shown_width_) &&
                           view.TopLeftY + view.Height >= float(shown_height_);
        const bool blended = desc.RenderTarget[0].BlendEnable != FALSE;
        if (id) {
            if (!candidate_.draw(id, vertices, blended, whole, over_scene(ctx, state.has_depth))) return;
            ComPtr<ID3D11RenderTargetView> bound;
            ctx->OMGetRenderTargets(1, &bound, nullptr);
            ComPtr<ID3D11Resource> resource;
            ComPtr<ID3D11Texture2D> texture;
            if (bound) bound->GetResource(&resource);
            if (id != uint64_t(uintptr_t(resource.Get())) || intermediate_target(resource.Get()) != id ||
                FAILED(resource.As(&texture)) || !before_blend_.take(device_, ctx, texture.Get()))
                candidate_ = {};
            return;
        }
        if (!blended && whole && IntermediateWatch::quad(vertices) && candidate_.ready() &&
            over_scene(ctx, state.has_depth)) {
            ComPtr<ID3D11ShaderResourceView> source;
            ComPtr<ID3D11RenderTargetView> target;
            ctx->PSGetShaderResources(0, 1, &source);
            ctx->OMGetRenderTargets(1, &target, nullptr);
            ComPtr<ID3D11Resource> from, to;
            if (source) source->GetResource(&from);
            if (target) target->GetResource(&to);
            if (is_shown(to.Get()) && candidate_.accepts(uint64_t(uintptr_t(from.Get())))) {
                D3D11_SHADER_RESOURCE_VIEW_DESC s{};
                D3D11_RENDER_TARGET_VIEW_DESC t{};
                source->GetDesc(&s);
                target->GetDesc(&t);
                if (s.Format == t.Format && s.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2D) {
                    use_intermediate();
                    return;
                }
            }
        }
        if (via_intermediate_ && !blended && whole && IntermediateWatch::quad(vertices))
            invalidate(shown_);
        if (!interface_.draw(vertices, blended, whole)) return;
        via_intermediate_ = false;
        ComPtr<ID3D11RenderTargetView> target;
        ctx->OMGetRenderTargets(1, &target, nullptr);
        ComPtr<ID3D11Resource> resource;
        ComPtr<ID3D11Texture2D> picture;
        if (target) target->GetResource(&resource);
        clean_taken_ = resource && SUCCEEDED(resource.As(&picture)) &&
                       clean_.take(device_, ctx, picture.Get());
    }
    void use_intermediate() {
        std::swap(clean_, before_blend_);
        candidate_ = {};
        clean_taken_ = via_intermediate_ = true;
        interface_.with_interface();
    }
    void copied_to(uint64_t from, uint64_t to, bool entire) {
        invalidate(to);
        if (to != shown_) return;
        if (entire && candidate_.accepts(from)) use_intermediate();
        else interface_.replaced();
    }

    void present(ID3D11DeviceContext* ctx, ListState& state, uint64_t chain, int rank,
                 ID3D11Texture2D* back, ColorSpace space) {
        LARGE_INTEGER stamp;
        QueryPerformanceCounter(&stamp);
        D3D11_TEXTURE2D_DESC desc;
        back->GetDesc(&desc);
        const auto previous=chains_.current();
        if (!chains_.accept(chain,uint64_t(desc.Width)*desc.Height,rank,now_ms())) return;
        const bool changed=previous && previous!=chain;
        if (changed) {
            state.watch.reset();
            interface_={};
            clean_taken_=saved_=false;
            status_=DepthStatus::Interrupted;
            shown_width_=shown_height_=0;
        }
        ++pictures_;
        if (!opened_) open();
        const FrameWatch::Choice choice = state.watch.choose();
        if (choice.depth && choice.cleared_to >= 0.0f) reversed_ = choice.cleared_to < 0.5f;
        if (const auto& lost = state.watch.lost(); lost.depth && !choice.depth)
            say(reshade::log::level::warning,
                "SyPlay3D: this game draws and clears its scene inside one recorded "
                "command list: its depth cannot be saved");

        const bool wanted = opened_ && bridge_.wanted();
        // While the very first picture was drawn its size was not known: nothing could
        // be told of its scene, and it would be shown flat.
        if (wanted && shown_ && !changed) publish(ctx, state, choice, back, stamp.QuadPart, space);
        if (!wanted) {
            snapshot_.drop();
            clean_.drop();
            before_blend_.drop();
        }
        wanted_ = wanted;

        if (writing_) {
            bridge_.write_diary(diary(state, choice, back, desc));
            writing_ = false;
            diary_on = false;
        } else if (wanted && bridge_.diary_asked()) {
            writing_ = true;
            diary_on = true;
        }
        shown_ = uint64_t(uintptr_t(static_cast<ID3D11Resource*>(back)));
        shown_width_ = desc.Width;
        shown_height_ = desc.Height;
        shown_format_ = BridgeProducer::shareable(desc.Format);
        candidate_ = {};
        via_intermediate_ = false;
        interface_.next_frame();
        clean_taken_ = false;
        state.writes_known = false;
        state.log.clear();
        state.watch.set_output(desc.Width, desc.Height);
        state.watch.next_frame();
        state.forget();
        saved_ = false;
    }

private:
    void open() {
        const double now = now_ms();
        if (now < retry_at_) return;
        retry_at_ = now + 5000.0;
        std::string err;
        opened_ = bridge_.open(device_, bridge_name(), err);
        if (opened_) say(reshade::log::level::info, "SyPlay3D: ready for the engine");
        else say(reshade::log::level::error, "SyPlay3D: " + err);
    }

    void publish(ID3D11DeviceContext* ctx, ListState& state,
                 const FrameWatch::Choice& choice, ID3D11Texture2D* back, int64_t stamp,
                 ColorSpace space) {
        const double before = now_ms();
        ID3D11ShaderResourceView* depth = nullptr;
        FrameInfo info{pictures_, stamp, reversed_};
        info.color_space = space;
        if (choice.depth) {
            // The scene is gone and nobody saved it: the engine has only just come.
            if (choice.saved && !wanted_) return;
            // A depth that cannot be read is said, and its picture shown flat.
            std::string err;
            if (choice.saved ? saved_
                             : snapshot_.take(device_, ctx, state.texture(choice.depth), err))
                depth = snapshot_.view();
            else if (!err.empty())
                say(reshade::log::level::warning, "SyPlay3D: " + err);
            if (DepthRange own; own_range(choice, reversed_, own)) {
                info.own_from = own.from;
                info.own_to = own.to;
            }
        }
        status_=depth_status(depth!=nullptr,false,false,false,choice.depth!=0,
                             state.watch.lost().depth!=0);
        const double copied = now_ms();
        const bool apart = depth && clean_taken_ && interface_.known() && is_shown(back);
        const Publish result =
            bridge_.publish(ctx, back, depth, info, apart ? clean_.texture() : nullptr);
        apart_ = apart;
        if (result == Publish::Failed)
            say(reshade::log::level::error, "SyPlay3D: " + bridge_.last_error());
        bridge_.tell(ledger_.add(result, now_ms() - before, copied - before, !depth, apart));
    }

    std::string diary(const ListState& state, const FrameWatch::Choice& choice,
                      ID3D11Texture2D* back, const D3D11_TEXTURE2D_DESC& desc) {
        char line[400];
        std::string out;
        const auto add = [&](const char* format, auto... values) {
            std::snprintf(line, sizeof line, format, values...);
            out += line;
        };
        add("%s, picture %llu\n", program_name().c_str(),
            static_cast<unsigned long long>(pictures_));
        add("depth status: %s\n",depth_code(status_));
        add("shown: %ux%u, format %d, %u samples\n", desc.Width, desc.Height,
            int(desc.Format), desc.SampleDesc.Count);
        if (choice.depth)
            add("scene: depth %ux%u%s, %u draws, %llu vertices, %s\n", choice.shape.width,
                choice.shape.height, choice.saved ? " (saved before a clear)" : "",
                choice.work.draws, static_cast<unsigned long long>(choice.work.vertices),
                reversed_ ? "reversed" : "not reversed");
        else
            out += "scene: none\n";
        if (DepthRange own; choice.depth && own_range(choice, reversed_, own))
            add("weapon: in depths %g to %g\n", own.from, own.to);
        add("interface: %s\n", !apart_ ? "left in the picture" :
            via_intermediate_ ? "apart, intermediate colour target" : "apart");
        out += ledger_.text();
        if (!bridge_.last_error().empty()) add("last error: %s\n", bridge_.last_error().c_str());
        out += "\ndepth buffers at the end of the picture:\n";
        for (const FrameWatch::Content& c : state.watch.contents())
            if (c.touched)
                add("  %ux%u%s%s: %u draws (%u indirect), %llu vertices since its last "
                    "clear, cleared to %g\n",
                    c.shape.width, c.shape.height, c.shape.samples > 1 ? " multisampled" : "",
                    c.depth == choice.depth && !choice.saved ? " = scene" : "", c.work.draws,
                    c.work.indirect, static_cast<unsigned long long>(c.work.vertices),
                    c.cleared_to);
        if (const auto& lost = state.watch.lost(); lost.depth)
            add("  LOST: %ux%u with %llu vertices, drawn and cleared in one recorded list\n",
                lost.shape.width, lost.shape.height,
                static_cast<unsigned long long>(lost.work.vertices));
        out += "\npasses:\n";
        out += state.log.text(back, state.texture(choice.depth));
        return out;
    }

    ID3D11Device* const device_;        // outlives us
    BridgeProducer bridge_;
    bool opened_ = false;
    double retry_at_ = 0;
    DepthSnapshot snapshot_;
    PictureCopy clean_;                 // the picture before its interface
    bool clean_taken_ = false, apart_ = false;
    InterfaceWatch interface_;
    IntermediateWatch candidate_;
    PictureCopy before_blend_;
    bool via_intermediate_ = false;
    DXGI_FORMAT shown_format_ = DXGI_FORMAT_UNKNOWN;
    uint64_t shown_ = 0;                // the picture being made, only compared
    uint32_t shown_width_ = 0, shown_height_ = 0;
    bool saved_ = false;                // the snapshot is of this picture
    bool wanted_ = false;               // an engine was there at the last present
    bool reversed_ = false;
    bool writing_ = false;              // this picture is being described
    uint64_t pictures_ = 0;
    MainChain chains_;
    DepthStatus status_=DepthStatus::Absent;
    Ledger ledger_;
};

// --- ReShade's events -------------------------------------------------------

bool is_d3d11(api::device* device) { return device->get_api() == api::device_api::d3d11; }

ID3D11DeviceContext* context_of(api::command_list* list) {
    return reinterpret_cast<ID3D11DeviceContext*>(static_cast<uintptr_t>(list->get_native()));
}

void on_init_device(api::device* device) {
    guarded([&] {
        if (is_d3d11(device))
            device->create_private_data<Capture>(
                reinterpret_cast<ID3D11Device*>(static_cast<uintptr_t>(device->get_native())));
        else if (device->get_api() != api::device_api::d3d12)
            say(reshade::log::level::warning,
                "SyPlay3D: only Direct3D 11 and 12 games are handled");
    });
}

void on_destroy_device(api::device* device) {
    guarded([&] {
        if (is_d3d11(device)) device->destroy_private_data<Capture>();
    });
}

void on_init_command_list(api::command_list* list) {
    guarded([&] {
        if (is_d3d11(list->get_device())) list->create_private_data<ListState>(false);
    });
}

void on_destroy_command_list(api::command_list* list) {
    guarded([&] {
        if (is_d3d11(list->get_device())) list->destroy_private_data<ListState>();
    });
}

// The immediate context is announced as a queue. Other interfaces have queues
// without one.
void on_init_command_queue(api::command_queue* queue) {
    guarded([&] {
        api::command_list* list = queue->get_immediate_command_list();
        if (list && is_d3d11(queue->get_device())) list->create_private_data<ListState>(true);
    });
}

void on_destroy_command_queue(api::command_queue* queue) {
    if (api::command_list* list = queue->get_immediate_command_list())
        on_destroy_command_list(list);
}

void on_reset_command_list(api::command_list* list) {
    guarded([&] {
        if (!is_d3d11(list->get_device())) return;
        if (ListState* state = state_of(list)) {
            const Held held(*state);
            state->watch.reset();
            state->kept.clear();
            state->log.clear();
            state->writes_known = false;
            state->on_shown = false;
            state->intermediate = 0;
        }
    });
}

void on_bind_targets(api::command_list* list, uint32_t count, const api::resource_view* targets,
                     api::resource_view depth) {
    guarded([&] {
        api::device* device = list->get_device();
        if (!is_d3d11(device)) return;
        ListState* state = state_of(list);
        if (!state) return;
        const Held held(*state);
        state->writes_known = false;    // ClearState() is not announced otherwise
        state->watch.bind(depth.handle
                              ? state->introduce(native(device->get_resource_from_view(depth)))
                              : 0);
        if (!state->immediate) return;
        const auto* capture = device->get_private_data<Capture>();
        auto* target = count && targets[0].handle ?
            native(device->get_resource_from_view(targets[0])) : nullptr;
        state->on_shown = capture && capture->is_shown(target);
        state->has_depth = depth.handle != 0;
        state->intermediate = capture && !state->on_shown && count == 1 ?
            capture->intermediate_target(target) : 0;
    });
}

void on_bind_pipeline(api::command_list* list, api::pipeline_stage stages, api::pipeline) {
    guarded([&] {
        if ((stages & api::pipeline_stage::depth_stencil) == 0 || !is_d3d11(list->get_device()))
            return;
        if (ListState* state = state_of(list)) {
            const Held held(*state);
            state->writes_known = false;
        }
    });
}

void on_bind_viewports(api::command_list* list, uint32_t first, uint32_t count,
                       const api::viewport* views) {
    guarded([&] {
        if (first || !count || !is_d3d11(list->get_device())) return;
        if (ListState* state = state_of(list)) {
            const Held held(*state);
            state->watch.set_range({views[0].min_depth, views[0].max_depth});
        }
    });
}

void drawn(api::command_list* list, uint64_t vertices, uint32_t indirect) {
    guarded([&] {
        api::device* device = list->get_device();
        if (!is_d3d11(device)) return;
        ListState* state = state_of(list);
        if (!state) return;
        const Held held(*state);
        ID3D11DeviceContext* ctx = context_of(list);
        if (state->watch.bound() && state->writes_depth(ctx)) {
            if (indirect) state->watch.draw_indirect(indirect);
            else state->watch.draw(vertices);
        }
        if (state->on_shown || state->intermediate)
            if (auto* capture = device->get_private_data<Capture>())
                capture->draw_colour(ctx, *state, vertices);
        if (diary_on) state->log.draw(ctx, vertices);
    });
}

bool on_draw(api::command_list* list, uint32_t vertices, uint32_t instances, uint32_t,
             uint32_t) {
    drawn(list, uint64_t(vertices) * instances, 0);
    return false;
}

bool on_draw_indexed(api::command_list* list, uint32_t indices, uint32_t instances, uint32_t,
                     int32_t, uint32_t) {
    drawn(list, uint64_t(indices) * instances, 0);
    return false;
}

bool on_dispatch(api::command_list* list, uint32_t, uint32_t, uint32_t) {
    guarded([&] {
        if (!diary_on || !is_d3d11(list->get_device())) return;
        if (ListState* state = state_of(list)) {
            const Held held(*state);
            state->log.dispatch(context_of(list));
        }
    });
    return false;
}

bool on_indirect(api::command_list* list, api::indirect_command type, api::resource, uint64_t,
                 uint32_t count, uint32_t) {
    if (type == api::indirect_command::dispatch) return on_dispatch(list, 0, 0, 0);
    drawn(list, 0, (std::max)(count, 1u));
    return false;
}

bool on_clear_depth(api::command_list* list, api::resource_view view, const float* depth,
                    const uint8_t*, uint32_t rects, const api::rect*) {
    guarded([&] {
        api::device* device = list->get_device();
        if (!depth || rects || !view.handle || !is_d3d11(device)) return;
        ListState* state = state_of(list);
        if (!state) return;
        const Held held(*state);
        const uint64_t id = state->introduce(native(device->get_resource_from_view(view)));
        const bool scene = state->watch.clear(id, *depth);
        if (diary_on) {
            char text[64];
            std::snprintf(text, sizeof text, "%sclear depth to %g:",
                          scene ? "SCENE SAVED, then " : "", *depth);
            state->log.note(text, state->texture(id));
        }
        if (scene)
            if (auto* capture = device->get_private_data<Capture>())
                capture->save(context_of(list), state->texture(id));
    });
    return false;
}

bool on_clear_target(api::command_list* list, api::resource_view view, const float color[4],
                     uint32_t, const api::rect*) {
    guarded([&] {
        api::device* device = list->get_device();
        if (!is_d3d11(device)) return;
        ListState* state = state_of(list);
        if (!state) return;
        const Held held(*state);
        auto* resource = native(device->get_resource_from_view(view));
        if (state->immediate)
            if (auto* capture = device->get_private_data<Capture>())
                capture->invalidate(uint64_t(uintptr_t(resource)));
        if (!diary_on) return;
        char text[96];
        std::snprintf(text, sizeof text, "clear target to %g %g %g %g:", color[0], color[1],
                      color[2], color[3]);
        state->log.note(text, resource);
    });
    return false;
}

void copied(api::command_list* list, const char* what, api::resource from, api::resource to,
            bool entire = false) {
    guarded([&] {
        api::device* device = list->get_device();
        if (!is_d3d11(device)) return;
        ListState* state = state_of(list);
        if (!state) return;
        auto* capture = state->immediate ? device->get_private_data<Capture>() : nullptr;
        if (!capture && !diary_on) return;
        const Held held(*state);
        if (capture) capture->copied_to(from.handle, to.handle, entire);
        ComPtr<ID3D11Texture2D> texture;
        if (diary_on && SUCCEEDED(native(to)->QueryInterface(IID_PPV_ARGS(&texture))))
            state->log.note(what, native(from), " ->", native(to));
    });
}

bool on_copy(api::command_list* list, api::resource from, api::resource to) {
    copied(list, "copy", from, to, true);
    return false;
}

bool on_copy_region(api::command_list* list, api::resource from, uint32_t,
                    const api::subresource_box*, api::resource to, uint32_t,
                    const api::subresource_box*, api::filter_mode) {
    copied(list, "copy part of", from, to);
    return false;
}

bool on_resolve(api::command_list* list, api::resource from, uint32_t,
                const api::subresource_box*, api::resource to, uint32_t, uint32_t, uint32_t,
                uint32_t, api::format) {
    copied(list, "resolve", from, to);
    return false;
}

// Before a recorded list runs on the immediate context, and after one is finished
// (then `list` is the new command list, and `source` the context it came from).
void on_execute_list(api::command_list* list, api::command_list* source) {
    guarded([&] {
        api::device* device = list->get_device();
        if (!is_d3d11(device)) return;
        ListState *ours = state_of(list), *theirs = state_of(source);
        if (!ours || !theirs || ours == theirs) return;
        const Held held(*ours), held_too(*theirs);
        if (ours->immediate)
            if (auto* capture = device->get_private_data<Capture>())
                capture->forget_intermediate();
        ours->writes_known = false;
        for (const auto& texture : theirs->kept) ours->keep(texture.Get());
        ours->watch.merge(theirs->watch, [&](uint64_t id) {
            if (auto* capture = device->get_private_data<Capture>())
                capture->save(context_of(list), ours->texture(id));
        });
        ours->forget();
        if (diary_on) ours->log.append(theirs->log, ours->immediate);
    });
}

void on_present(api::command_queue* queue, api::swapchain* chain, const api::rect*,
                const api::rect*, uint32_t, const api::rect*) {
    guarded([&] {
        api::device* device = chain->get_device();
        if (!is_d3d11(device)) return;
        auto* capture = device->get_private_data<Capture>();
        ID3D11Resource* resource = native(chain->get_current_back_buffer());
        ComPtr<ID3D11Texture2D> back;
        if (!capture || !resource || FAILED(resource->QueryInterface(IID_PPV_ARGS(&back))))
            return;
        api::command_list* list = queue->get_immediate_command_list();
        ListState* state = list ? state_of(list) : nullptr;
        if (!state) return;
        const Held held(*state);
        capture->present(context_of(list), *state, chain->get_native(), window_rank(chain), back.Get(),
                         color_space_of(chain));
    });
}

}  // namespace

void register_d3d11() {
    using reshade::addon_event;
    reshade::register_event<addon_event::init_device>(on_init_device);
    reshade::register_event<addon_event::destroy_device>(on_destroy_device);
    reshade::register_event<addon_event::init_command_list>(on_init_command_list);
    reshade::register_event<addon_event::destroy_command_list>(on_destroy_command_list);
    reshade::register_event<addon_event::init_command_queue>(on_init_command_queue);
    reshade::register_event<addon_event::destroy_command_queue>(on_destroy_command_queue);
    reshade::register_event<addon_event::reset_command_list>(on_reset_command_list);
    reshade::register_event<addon_event::execute_secondary_command_list>(on_execute_list);
    reshade::register_event<addon_event::bind_render_targets_and_depth_stencil>(
        on_bind_targets);
    reshade::register_event<addon_event::bind_pipeline>(on_bind_pipeline);
    reshade::register_event<addon_event::bind_viewports>(on_bind_viewports);
    reshade::register_event<addon_event::draw>(on_draw);
    reshade::register_event<addon_event::draw_indexed>(on_draw_indexed);
    reshade::register_event<addon_event::draw_or_dispatch_indirect>(on_indirect);
    reshade::register_event<addon_event::dispatch>(on_dispatch);
    reshade::register_event<addon_event::clear_depth_stencil_view>(on_clear_depth);
    reshade::register_event<addon_event::clear_render_target_view>(on_clear_target);
    reshade::register_event<addon_event::copy_resource>(on_copy);
    reshade::register_event<addon_event::copy_texture_region>(on_copy_region);
    reshade::register_event<addon_event::resolve_texture_region>(on_resolve);
    reshade::register_event<addon_event::present>(on_present);
}

}  // namespace sj3d
