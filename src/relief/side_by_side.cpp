#include "relief/side_by_side.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#include "relief/relief.h"

namespace sj3d {
namespace {

struct SideBySideCB {   // mirrors shaders/side_by_side.hlsl
    int32_t size[2];
    int32_t eye_size[2];
    float x0[2];
    float width, y0;
    int32_t first[2], last[2];
    float box[4];
    float height, over_white, over_shift;
    int32_t over_on;
    int32_t over_size[2], last_row, pad;
};
static_assert(sizeof(SideBySideCB) == 96);

// What the shader is told of an interface to lay: `light`, the eyes hold light.
void tell_over(SideBySideCB& cb, const InterfaceOver& over, bool light) {
    if (!over.layer) return;
    ComPtr<ID3D11Resource> resource;
    over.layer->GetResource(&resource);
    ComPtr<ID3D11Texture2D> texture;
    if (FAILED(resource.As(&texture))) return;
    D3D11_TEXTURE2D_DESC desc;
    texture->GetDesc(&desc);
    cb.over_on = 1;
    cb.over_size[0] = int32_t(desc.Width);
    cb.over_size[1] = int32_t(desc.Height);
    // scRGB: 1 is 80 nits.
    cb.over_white = light ? std::clamp(over.nits, 40.0f, 2000.0f) / 80.0f : 0.0f;
    // In front of the screen: further right for the left eye, by half each.
    cb.over_shift = 0.5f * std::clamp(over.depth, -0.05f, 0.05f);
}

// The picture as the measure reads it: 128 cells across each view, and as many again
// for what lies under the views when they do not fill their halves.
constexpr int kSmallW = 256, kSmallH = 48, kSmallAll = 2 * kSmallH;
// A clear change of light from one cell to the next, in the measure's own scale.
constexpr float kClear = 0.2f;

// The share of `w` x `h` cells, rows `width` long, where the light changes clearly.
float detail_of(const float* light, int width, int w, int h) {
    int clear = 0;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const float* at = light + size_t(y) * width + x;
            float most = x + 1 < w ? std::fabs(at[1] - at[0]) : 0.0f;
            if (y + 1 < h) most = (std::max)(most, std::fabs(at[width] - at[0]));
            clear += most > kClear;
        }
    return float(clear) / float(w * h);
}

float tangent(float degrees) {
    // Short of a right angle: a view never sees beside itself.
    return std::tan(std::clamp(degrees, 1.0f, 88.0f) * 3.14159265f / 180.0f);
}

}  // namespace

SideBySideWindow side_by_side_window(const SideBySideSettings& settings, float room) {
    if (settings.whole || settings.plain) {
        SideBySideWindow all{};
        all.u1[0] = all.u1[1] = all.v1 = 1.0f;
        all.aspect = settings.shape >= 0.5f && settings.shape <= 4.0f ? settings.shape
                                                                      : 16.0f / 9.0f;
        return all;
    }
    const float fov = std::clamp(settings.fov, 20.0f, 170.0f);
    const float difference = std::clamp(settings.difference, -0.9f, 0.9f);
    const float top = std::clamp(settings.top, 0.05f, 0.95f);
    const float horizon = std::clamp(settings.horizon, -0.2f, 0.2f);
    // The left view, as the engine frames it, in tangents: straight ahead is 0. The
    // right view is its mirror.
    const float outer = tangent(fov * (1.0f + difference) * 0.5f);
    const float inner = tangent(fov * (1.0f - difference) * 0.5f);
    const float up = tangent(top * fov), down = tangent((1.0f - top) * fov);
    // Both eyes keep a field as wide, each moved towards its inner side by `horizon`
    // of it: what is straight ahead, at the horizon, then shows that far apart.
    const float reach = (std::min)(inner / (1.0f + horizon), outer / (1.0f - horizon));
    const float across = outer + inner;
    SideBySideWindow w{};
    w.u0[0] = (outer + horizon * reach - reach) / across;
    w.u1[0] = (outer + horizon * reach + reach) / across;
    w.u0[1] = (inner - horizon * reach - reach) / across;
    w.u1[1] = (inner - horizon * reach + reach) / across;
    w.v0 = 0;
    w.v1 = 1;
    w.aspect = 2.0f * reach / (up + down);
    const float tall = room > 0 ? 2.0f * reach / room : up + down;
    if (settings.fill && tall < up + down) {
        // As many rows above straight ahead as below, as far as the view has them.
        const float middle = std::clamp(0.0f, tall * 0.5f - down, up - tall * 0.5f);
        w.v0 = (up - middle - tall * 0.5f) / (up + down);
        w.v1 = (up - middle + tall * 0.5f) / (up + down);
        w.aspect = room;
    }
    return w;
}

SideBySideCut side_by_side_cut(uint32_t width, uint32_t height, uint32_t eye_width,
                               uint32_t eye_height, const SideBySideSettings& settings) {
    const float half = float(width / 2);
    const float room = eye_height ? float(eye_width) / float(eye_height) : 0.0f;
    SideBySideWindow window = side_by_side_window(settings, room);
    if (settings.plain && height) window.aspect = float(width) / float(height);
    SideBySideCut cut{};
    if (settings.plain) {
        cut.width = float(width);
        cut.height = float(height);
        cut.last[0] = cut.last[1] = int(width) - 1;
        cut.last_row = int(height) - 1;
    } else {
        // What the views fill of their halves, in whole pixels.
        const float wide = std::floor(half * std::clamp(settings.used_x, 0.05f, 1.0f) + 0.5f);
        const float tall = std::floor(float(height) * std::clamp(settings.used_y, 0.05f, 1.0f) + 0.5f);
        cut.width = (window.u1[0] - window.u0[0]) * wide;
        cut.y0 = window.v0 * tall;
        cut.height = (window.v1 - window.v0) * tall;
        cut.last_row = int(tall) - 1;
        for (int eye = 0; eye < 2; ++eye) {
            // The plain picture: the left camera's, twice; or the one good view, twice.
            const int camera = settings.only >= 0 ? settings.only & 1 : settings.flat ? 0 : eye;
            cut.first[eye] = (camera == (settings.swapped ? 1 : 0)) ? 0 : int(half);
            cut.last[eye] = cut.first[eye] + int(wide) - 1;
            cut.x0[eye] = float(cut.first[eye]) + window.u0[camera] * wide;
        }
    }
    cut.box[0] = cut.box[1] = 0;
    cut.box[2] = float(eye_width);
    cut.box[3] = float(eye_height);
    if (room > 0 && std::abs(window.aspect - room) > 1e-4f * room) {
        if (window.aspect < room) {
            const float w = float(eye_height) * window.aspect;
            cut.box[0] = std::floor((float(eye_width) - w) * 0.5f + 0.5f);
            cut.box[2] = cut.box[0] + w;
        } else {
            const float h = float(eye_width) / window.aspect;
            cut.box[1] = std::floor((float(eye_height) - h) * 0.5f + 0.5f);
            cut.box[3] = cut.box[1] + h;
        }
    }
    return cut;
}

float side_by_side_offset(float fov, float difference) {
    fov = std::clamp(fov, 20.0f, 170.0f);
    difference = std::clamp(difference, -0.9f, 0.9f);
    const float outer = tangent(fov * (1.0f + difference) * 0.5f);
    const float inner = tangent(fov * (1.0f - difference) * 0.5f);
    return (outer - inner) / (outer + inner);
}

float side_by_side_difference(float fov, float offset) {
    float low = -0.9f, high = 0.9f;
    for (int i = 0; i < 30; ++i) {
        const float middle = (low + high) * 0.5f;
        (side_by_side_offset(fov, middle) < offset ? low : high) = middle;
    }
    return (low + high) * 0.5f;
}

SideBySideMeasure side_by_side_measure(const float* light, int width, int height, bool swapped) {
    const int w = width / 2;
    if (w < 16 || height < 1) return {};
    SideBySideMeasure out;
    for (int view = 0; view < 2; ++view)
        out.detail[view] = detail_of(light + ((view == 1) != swapped ? w : 0), width, w, height);
    // Each view without what a whole row shares: sky above and ground below are alike
    // in any two pictures, what stands beside what is not.
    std::vector<float> left(size_t(w) * height), right(left.size());
    double energy = 0;
    for (int y = 0; y < height; ++y) {
        const float* row = light + size_t(y) * width;
        for (int half = 0; half < 2; ++half) {
            const float* from = row + ((half == 1) != swapped ? w : 0);
            float* to = (half ? right : left).data() + size_t(y) * w;
            double mean = 0;
            for (int x = 0; x < w; ++x) mean += from[x];
            mean /= w;
            for (int x = 0; x < w; ++x) {
                to[x] = float(from[x] - mean);
                energy += double(to[x]) * to[x];
            }
        }
    }
    if (energy < 1e-4 * double(left.size())) return out;   // a plain picture tells nothing
    const int first = -w / 8, last = w * 5 / 8;
    std::vector<float> alike(size_t(last - first + 1));
    int best = first;
    for (int s = first; s <= last; ++s) {
        // The right view's column x shows what the left view's column x + s shows.
        double lr = 0, ll = 0, rr = 0;
        const int from = (std::max)(0, -s), to = (std::min)(w, w - s);
        for (int y = 0; y < height; ++y) {
            const float* l = left.data() + size_t(y) * w + s;
            const float* r = right.data() + size_t(y) * w;
            for (int x = from; x < to; ++x) {
                lr += double(l[x]) * r[x];
                ll += double(l[x]) * l[x];
                rr += double(r[x]) * r[x];
            }
        }
        alike[size_t(s - first)] = float(lr / std::sqrt(ll * rr + 1e-12));
        if (alike[size_t(s - first)] > alike[size_t(best - first)]) best = s;
    }
    float fine = float(best);
    if (best > first && best < last) {
        const float a = alike[size_t(best - 1 - first)], b = alike[size_t(best - first)];
        const float c = alike[size_t(best + 1 - first)];
        const float bend = a - 2 * b + c;
        if (bend < 0) fine += std::clamp(0.5f * (a - c) / bend, -0.5f, 0.5f);
    }
    out.offset = fine / float(w);
    out.score = std::clamp(alike[size_t(best - first)], 0.0f, 1.0f);
    return out;
}

bool SideBySideWitness::see(const SideBySideMeasure& look, const float* known, int count) {
    if (!(look.score >= kAlike)) {   // nor when it is no number
        count_ = 0;   // in a row, or not at all
        return false;
    }
    looks_[count_ % kLooks] = look.offset;
    if (++count_ < kLooks) return false;
    count_ = kLooks + count_ % kLooks;   // stays full, keeps its place in the ring
    float sorted[kLooks];
    std::copy(looks_, looks_ + kLooks, sorted);
    std::sort(sorted, sorted + kLooks);
    if (sorted[kLooks - 1] - sorted[0] > 0.03f) return false;
    const float seen = 0.5f * (sorted[kLooks / 2 - 1] + sorted[kLooks / 2]);
    // Near things add a little to the offset, never a framing's worth: what is close
    // to a known framing is that framing, exactly.
    int verdict = kAsSeen;
    for (int i = 0; i < count && verdict == kAsSeen; ++i)
        if (std::fabs(seen - known[i]) <= kSame) verdict = i;
    const bool changed = verdict != verdict_ ||
                         (verdict == kAsSeen && std::fabs(seen - offset_) > 0.03f);
    if (changed) offset_ = seen;
    verdict_ = verdict;
    return changed;
}

SideBySide::SideBySide(ID3D11Device* device, const ShaderLibrary& shaders)
    : device_(device), cs_(shaders.compute(device, "side_by_side.hlsl", "CS_Halves")),
      laid_cs_(shaders.compute(device, "side_by_side.hlsl", "CS_Laid")),
      small_cs_(shaders.compute(device, "side_by_side.hlsl", "CS_Small")) {
    small_ = make_texture(device, kSmallW, kSmallAll, DXGI_FORMAT_R32_FLOAT,
                          D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE);
    D3D11_TEXTURE2D_DESC copy = {kSmallW, kSmallAll, 1, 1, DXGI_FORMAT_R32_FLOAT, {1, 0},
                                 D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
    check(device->CreateTexture2D(&copy, nullptr, &small_copy_), "side-by-side measure");
    const D3D11_BUFFER_DESC desc = {sizeof(SideBySideCB), D3D11_USAGE_DEFAULT,
                                    D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    check(device->CreateBuffer(&desc, nullptr, &cb_), "side-by-side constants");
}

ID3D11ShaderResourceView* SideBySide::laid(ID3D11DeviceContext* ctx,
                                           ID3D11ShaderResourceView* whole,
                                           const InterfaceOver& over) {
    if (!over.layer) return whole;
    ComPtr<ID3D11Resource> resource;
    whole->GetResource(&resource);
    ComPtr<ID3D11Texture2D> texture;
    check(resource.As(&texture), "a 2D picture");
    D3D11_TEXTURE2D_DESC desc;
    texture->GetDesc(&desc);
    D3D11_SHADER_RESOURCE_VIEW_DESC view;
    whole->GetDesc(&view);
    const bool light = view.Format == DXGI_FORMAT_R16G16B16A16_FLOAT;
    const DXGI_FORMAT format = light ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM;
    if (desc.Width != laid_width_ || desc.Height != laid_height_ || format != laid_format_) {
        laid_ = make_texture(device_.Get(), desc.Width, desc.Height, format,
                             D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS);
        laid_width_ = desc.Width;
        laid_height_ = desc.Height;
        laid_format_ = format;
    }
    SideBySideCB cb{};
    cb.size[0] = int32_t(desc.Width);
    cb.size[1] = int32_t(desc.Height);
    tell_over(cb, over, light);
    cb.over_shift = 0;
    ctx->ClearState();
    ctx->UpdateSubresource(cb_.Get(), 0, nullptr, &cb, 0, 0);
    ctx->CSSetConstantBuffers(0, 1, cb_.GetAddressOf());
    ID3D11ShaderResourceView* const read[] = {whole, over.layer};
    ctx->CSSetShaderResources(0, 2, read);
    ctx->CSSetUnorderedAccessViews(0, 1, laid_.uav.GetAddressOf(), nullptr);
    ctx->CSSetShader(laid_cs_.Get(), nullptr, 0);
    ctx->Dispatch((desc.Width + 7) / 8, (desc.Height + 7) / 8, 1);
    ctx->ClearState();
    return laid_.srv.Get();
}

void SideBySide::render(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* whole,
                        const SideBySideSettings& settings, uint32_t eye_width,
                        uint32_t eye_height, const InterfaceOver& over) {
    ComPtr<ID3D11Resource> resource;
    whole->GetResource(&resource);
    ComPtr<ID3D11Texture2D> texture;
    check(resource.As(&texture), "a 2D picture");
    D3D11_TEXTURE2D_DESC desc;
    texture->GetDesc(&desc);
    D3D11_SHADER_RESOURCE_VIEW_DESC view;
    whole->GetDesc(&view);
    const bool hdr = view.Format == DXGI_FORMAT_R16G16B16A16_FLOAT;
    if (!eye_width || !eye_height) {
        eye_width = desc.Width;
        eye_height = desc.Height;
    }
    if (eye_width != width_ || eye_height != height_ || hdr != hdr_) {
        for (int i = 0; i < 2; ++i)
            eye_[i] = make_eye(device_.Get(), eye_width, eye_height, eye_linear_[i], hdr);
        width_ = eye_width;
        height_ = eye_height;
        hdr_ = hdr;
    }
    const SideBySideCut cut = side_by_side_cut(desc.Width, desc.Height, width_, height_, settings);
    SideBySideCB cb{};
    cb.size[0] = int32_t(desc.Width);
    cb.size[1] = int32_t(desc.Height);
    cb.eye_size[0] = int32_t(width_);
    cb.eye_size[1] = int32_t(height_);
    cb.width = cut.width;
    cb.y0 = cut.y0;
    cb.height = cut.height;
    cb.last_row = cut.last_row;
    for (int i = 0; i < 2; ++i) {
        cb.x0[i] = cut.x0[i];
        cb.first[i] = cut.first[i];
        cb.last[i] = cut.last[i];
    }
    std::copy(std::begin(cut.box), std::end(cut.box), cb.box);
    tell_over(cb, over, hdr_);
    // The plain picture asked for: the interface on the screen as well, or it would be the
    // one thing left in relief.
    if (settings.flat) cb.over_shift = 0;
    ctx->ClearState();
    ctx->UpdateSubresource(cb_.Get(), 0, nullptr, &cb, 0, 0);
    ctx->CSSetConstantBuffers(0, 1, cb_.GetAddressOf());
    ID3D11ShaderResourceView* const read[] = {whole, cb.over_on ? over.layer : nullptr};
    ctx->CSSetShaderResources(0, 2, read);
    ID3D11UnorderedAccessView* eyes[] = {eye_[0].uav.Get(), eye_[1].uav.Get()};
    ctx->CSSetUnorderedAccessViews(0, 2, eyes, nullptr);
    ctx->CSSetShader(cs_.Get(), nullptr, 0);
    ctx->Dispatch((width_ + 7) / 8, (height_ + 7) / 8, 1);
    ctx->ClearState();
}

std::optional<SideBySideMeasure> SideBySide::watch(ID3D11DeviceContext* ctx,
                                                   ID3D11ShaderResourceView* whole,
                                                   bool swapped, int rest, float used_x,
                                                   float used_y) {
    std::optional<SideBySideMeasure> seen;
    if (asked_) {
        D3D11_MAPPED_SUBRESOURCE map;
        const HRESULT hr = ctx->Map(small_copy_.Get(), 0, D3D11_MAP_READ,
                                    D3D11_MAP_FLAG_DO_NOT_WAIT, &map);
        if (hr == DXGI_ERROR_WAS_STILL_DRAWING) return seen;
        asked_ = false;
        if (FAILED(hr)) return seen;
        std::vector<float> light(size_t(kSmallW) * kSmallAll);
        for (int y = 0; y < kSmallAll; ++y)
            std::memcpy(&light[size_t(y) * kSmallW],
                        static_cast<const uint8_t*>(map.pData) + size_t(y) * map.RowPitch,
                        kSmallW * sizeof(float));
        ctx->Unmap(small_copy_.Get(), 0);
        seen = side_by_side_measure(light.data(), kSmallW, kSmallH, asked_swapped_);
        seen->used[0] = asked_used_[0], seen->used[1] = asked_used_[1];
        const float* const under = light.data() + size_t(kSmallW) * kSmallH;
        seen->rest_detail = (std::max)(detail_of(under, kSmallW, kSmallW / 2, kSmallH),
                                       detail_of(under + kSmallW / 2, kSmallW, kSmallW / 2, kSmallH));
        if (last_look_.size() == light.size() && last_used_[0] == asked_used_[0] &&
            last_used_[1] == asked_used_[1]) {
            const auto moved = [&](size_t from) {
                double sum = 0;
                for (size_t i = 0; i < size_t(kSmallW) * kSmallH; ++i)
                    sum += std::fabs(light[from + i] - last_look_[from + i]);
                return float(sum / (double(kSmallW) * kSmallH));
            };
            seen->change = moved(0);
            seen->rest_change = moved(size_t(kSmallW) * kSmallH);
            seen->compared = true;
        }
        last_look_ = std::move(light);
        last_used_[0] = asked_used_[0], last_used_[1] = asked_used_[1];
        rest_ = rest;
        return seen;
    }
    if (rest_ > rest) rest_ = rest;   // looks were asked closer together since
    if (rest_ > 0) {
        --rest_;
        return seen;
    }
    ComPtr<ID3D11Resource> resource;
    whole->GetResource(&resource);
    ComPtr<ID3D11Texture2D> texture;
    check(resource.As(&texture), "a 2D picture");
    D3D11_TEXTURE2D_DESC desc;
    texture->GetDesc(&desc);
    SideBySideCB cb{};
    cb.size[0] = int32_t(desc.Width);
    cb.size[1] = int32_t(desc.Height);
    // Whole pixels, as the cut has them.
    const float half = float(desc.Width / 2);
    cb.width = std::floor(half * std::clamp(used_x, 0.05f, 1.0f) + 0.5f);
    cb.height = std::floor(float(desc.Height) * std::clamp(used_y, 0.05f, 1.0f) + 0.5f);
    ctx->ClearState();
    ctx->UpdateSubresource(cb_.Get(), 0, nullptr, &cb, 0, 0);
    ctx->CSSetConstantBuffers(0, 1, cb_.GetAddressOf());
    ctx->CSSetShaderResources(0, 1, &whole);
    ctx->CSSetUnorderedAccessViews(2, 1, small_.uav.GetAddressOf(), nullptr);
    ctx->CSSetShader(small_cs_.Get(), nullptr, 0);
    ctx->Dispatch(kSmallW / 8, kSmallAll / 8, 1);
    ctx->ClearState();
    ctx->CopyResource(small_copy_.Get(), small_.tex.Get());
    asked_ = true;
    asked_swapped_ = swapped;
    asked_used_[0] = used_x, asked_used_[1] = used_y;
    return seen;
}

}  // namespace sj3d
