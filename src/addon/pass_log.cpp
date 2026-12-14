#include "addon/pass_log.h"

#include <wrl/client.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <map>

namespace sj3d {
namespace {

using Microsoft::WRL::ComPtr;

const char* format_name(DXGI_FORMAT format, char (&spare)[16]) {
    switch (format) {
        case DXGI_FORMAT_R8G8B8A8_TYPELESS: return "rgba8-typeless";
        case DXGI_FORMAT_R8G8B8A8_UNORM: return "rgba8";
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: return "rgba8-srgb";
        case DXGI_FORMAT_B8G8R8A8_TYPELESS: return "bgra8-typeless";
        case DXGI_FORMAT_B8G8R8A8_UNORM: return "bgra8";
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: return "bgra8-srgb";
        case DXGI_FORMAT_R10G10B10A2_TYPELESS:
        case DXGI_FORMAT_R10G10B10A2_UNORM: return "rgb10a2";
        case DXGI_FORMAT_R11G11B10_FLOAT: return "r11g11b10f";
        case DXGI_FORMAT_R16G16B16A16_TYPELESS:
        case DXGI_FORMAT_R16G16B16A16_FLOAT: return "rgba16f";
        case DXGI_FORMAT_R16G16B16A16_UNORM: return "rgba16";
        case DXGI_FORMAT_R16G16_FLOAT: return "rg16f";
        case DXGI_FORMAT_R16G16_UNORM: return "rg16";
        case DXGI_FORMAT_R8G8_UNORM: return "rg8";
        case DXGI_FORMAT_R8_UNORM: return "r8";
        case DXGI_FORMAT_R16_FLOAT: return "r16f";
        case DXGI_FORMAT_R16_UNORM: return "r16";
        case DXGI_FORMAT_R32_FLOAT: return "r32f";
        case DXGI_FORMAT_R32_TYPELESS: return "r32-typeless";
        case DXGI_FORMAT_D32_FLOAT: return "d32f";
        case DXGI_FORMAT_D24_UNORM_S8_UINT: return "d24s8";
        case DXGI_FORMAT_R24G8_TYPELESS: return "r24g8-typeless";
        case DXGI_FORMAT_R24_UNORM_X8_TYPELESS: return "r24x8";
        case DXGI_FORMAT_D32_FLOAT_S8X24_UINT: return "d32fs8";
        case DXGI_FORMAT_R32G8X24_TYPELESS: return "r32g8-typeless";
        case DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS: return "r32fx8";
        case DXGI_FORMAT_D16_UNORM: return "d16";
        case DXGI_FORMAT_BC1_UNORM:
        case DXGI_FORMAT_BC1_UNORM_SRGB: return "bc1";
        case DXGI_FORMAT_BC3_UNORM:
        case DXGI_FORMAT_BC3_UNORM_SRGB: return "bc3";
        default:
            std::snprintf(spare, sizeof spare, "format%d", int(format));
            return spare;
    }
}

const char* compare_name(int func) {
    constexpr const char* kNames[] = {"?",  "never", "<",  "==",    "<=",
                                      ">",  "!=",    ">=", "always"};
    return func >= 0 && func <= 8 ? kNames[func] : "?";
}

void print(std::string& out, const char* format, ...) {
    char text[512];
    va_list args;
    va_start(args, format);
    std::vsnprintf(text, sizeof text, format, args);
    va_end(args);
    out += text;
}

}  // namespace

PassLog::Surface PassLog::describe(ID3D11Resource* resource) {
    Surface s;
    if (!resource) return s;
    s.resource = uint64_t(uintptr_t(resource));
    ComPtr<ID3D11Texture2D> texture;
    if (SUCCEEDED(resource->QueryInterface(IID_PPV_ARGS(&texture)))) {
        D3D11_TEXTURE2D_DESC desc;
        texture->GetDesc(&desc);
        s.width = desc.Width;
        s.height = desc.Height;
        s.samples = desc.SampleDesc.Count;
        s.format = desc.Format;
    }
    return s;
}

PassLog::Surface PassLog::describe(ID3D11View* view) {
    if (!view) return {};
    ComPtr<ID3D11Resource> resource;
    view->GetResource(&resource);
    Surface s = describe(resource.Get());
    // The view's format says more than a typeless texture's.
    ComPtr<ID3D11RenderTargetView> target;
    ComPtr<ID3D11ShaderResourceView> read;
    if (SUCCEEDED(view->QueryInterface(IID_PPV_ARGS(&target)))) {
        D3D11_RENDER_TARGET_VIEW_DESC desc;
        target->GetDesc(&desc);
        s.format = desc.Format;
    } else if (SUCCEEDED(view->QueryInterface(IID_PPV_ARGS(&read)))) {
        D3D11_SHADER_RESOURCE_VIEW_DESC desc;
        read->GetDesc(&desc);
        s.format = desc.Format;
    }
    return s;
}

bool PassLog::pass(const State& state, uint64_t vertices) {
    const bool begins =
        lines_.empty() || !lines_.back().note.empty() || lines_.back().state != state;
    if (begins) {
        Line line;
        line.state = state;
        lines_.push_back(std::move(line));
    }
    ++lines_.back().calls;
    lines_.back().vertices += vertices;
    return begins;
}

void PassLog::add_reads(const Surface (&reads)[4]) {
    std::copy(std::begin(reads), std::end(reads), lines_.back().reads);
}

void PassLog::draw(ID3D11DeviceContext* ctx, uint64_t vertices) {
    State state;
    ComPtr<ID3D11RenderTargetView> targets[4];
    ComPtr<ID3D11DepthStencilView> depth;
    ctx->OMGetRenderTargets(4, targets[0].ReleaseAndGetAddressOf(), &depth);
    for (int i = 0; i < 4; ++i)
        if (targets[i]) {
            state.targets[i] = describe(targets[i].Get());
            state.target_count = i + 1;
        }
    state.depth = describe(depth.Get());

    ComPtr<ID3D11BlendState> blend;
    float factor[4];
    UINT mask = 0, reference = 0;
    ctx->OMGetBlendState(&blend, factor, &mask);
    if (blend) {
        D3D11_BLEND_DESC desc;
        blend->GetDesc(&desc);
        state.blend = desc.RenderTarget[0].BlendEnable != FALSE;
        state.masked = state.targets[0].resource && !desc.RenderTarget[0].RenderTargetWriteMask;
    }
    ComPtr<ID3D11DepthStencilState> test;
    ctx->OMGetDepthStencilState(&test, &reference);
    D3D11_DEPTH_STENCIL_DESC desc = {};
    if (test) {
        test->GetDesc(&desc);
    } else {
        desc.DepthEnable = TRUE;
        desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        desc.DepthFunc = D3D11_COMPARISON_LESS;
    }
    if (state.depth.resource) {
        state.test = desc.DepthEnable != FALSE;
        state.write = state.test && desc.DepthWriteMask == D3D11_DEPTH_WRITE_MASK_ALL;
        state.compare = state.test ? int(desc.DepthFunc) : 0;
    }
    UINT count = 1;
    D3D11_VIEWPORT view = {};
    ctx->RSGetViewports(&count, &view);
    const float place[6] = {view.TopLeftX, view.TopLeftY, view.Width,
                            view.Height,   view.MinDepth, view.MaxDepth};
    std::copy(std::begin(place), std::end(place), state.view);

    if (pass(state, vertices)) {
        ComPtr<ID3D11ShaderResourceView> views[4];
        ctx->PSGetShaderResources(0, 4, views[0].ReleaseAndGetAddressOf());
        Surface reads[4];
        for (int i = 0; i < 4; ++i) reads[i] = describe(views[i].Get());
        add_reads(reads);
    }
}

void PassLog::dispatch(ID3D11DeviceContext* ctx) {
    State state;
    state.compute = true;
    ComPtr<ID3D11UnorderedAccessView> targets[4];
    ctx->CSGetUnorderedAccessViews(0, 4, targets[0].ReleaseAndGetAddressOf());
    for (int i = 0; i < 4; ++i)
        if (targets[i]) {
            state.targets[i] = describe(targets[i].Get());
            state.target_count = i + 1;
        }
    if (pass(state, 0)) {
        ComPtr<ID3D11ShaderResourceView> views[4];
        ctx->CSGetShaderResources(0, 4, views[0].ReleaseAndGetAddressOf());
        Surface reads[4];
        for (int i = 0; i < 4; ++i) reads[i] = describe(views[i].Get());
        add_reads(reads);
    }
}

void PassLog::note(const char* what, const void* a, const char* then, const void* b) {
    Line line;
    line.note = what;
    line.a = uint64_t(uintptr_t(a));
    line.then = then;
    line.b = uint64_t(uintptr_t(b));
    lines_.push_back(std::move(line));
}

void PassLog::append(const PassLog& list, bool marked) {
    if (marked) note("--- a list recorded apart begins");
    lines_.insert(lines_.end(), list.lines_.begin(), list.lines_.end());
    if (marked) note("--- and ends");
}

std::string PassLog::text(const void* back_buffer, const void* scene_depth) const {
    std::map<uint64_t, int> numbers;
    char spare[16], label[48];
    const auto name = [&](uint64_t resource) -> const char* {
        if (resource == uint64_t(uintptr_t(back_buffer))) return "BACK";
        if (!numbers.count(resource)) numbers.emplace(resource, int(numbers.size()) + 1);
        std::snprintf(label, sizeof label, "#%d%s", numbers[resource],
                      resource == uint64_t(uintptr_t(scene_depth)) ? "(SCENE)" : "");
        return label;
    };
    const auto surface = [&](std::string& out, const Surface& s) {
        if (s.width)
            print(out, "%s %ux%u %s%s", name(s.resource), s.width, s.height,
                  format_name(s.format, spare), s.samples > 1 ? " multisampled" : "");
        else
            print(out, "%s", name(s.resource));
    };
    std::string out;
    int index = 0;
    for (const Line& line : lines_) {
        print(out, "%4d  ", ++index);
        if (!line.note.empty()) {
            out += line.note;
            if (line.a) print(out, " %s", name(line.a));
            out += line.then;
            if (line.b) print(out, " %s", name(line.b));
            out += "\n";
            continue;
        }
        const State& s = line.state;
        print(out, "%s ", s.compute ? "compute" : "draw   ");
        for (int i = 0; i < s.target_count; ++i) {
            if (i) out += " + ";
            if (s.targets[i].resource) surface(out, s.targets[i]);
            else out += "-";
        }
        if (s.depth.resource) {
            out += " | depth ";
            surface(out, s.depth);
            print(out, " %s%s", s.test ? compare_name(s.compare) : "untested",
                  s.write ? " write" : "");
            if (s.write && s.depth_view!=State::DepthView::Unspecified)
                out += s.depth_view==State::DepthView::Writable ? " (DSV writable)" : " (DSV unconfirmed)";
        }
        if (!s.compute) {
            print(out, " | view %g,%g %gx%g z %g..%g%s | %u draws", s.view[0],
                  s.view[1], s.view[2], s.view[3], s.view[4], s.view[5],
                  s.masked ? " | no colour" : s.blend ? " | BLEND" : "", line.calls);
            if (s.gpu_counted) out+=" (GPU vertex count)";
            else print(out," %llu vertices",static_cast<unsigned long long>(line.vertices));
        } else {
            print(out, " | %u calls", line.calls);
        }
        bool first = true;
        for (const Surface& r : line.reads) {
            if (!r.resource) continue;
            out += first ? " | reads " : ", ";
            first = false;
            surface(out, r);
        }
        out += "\n";
    }
    return out;
}

}  // namespace sj3d
