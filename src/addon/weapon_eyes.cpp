#include "addon/weapon_eyes.h"

#include <smmintrin.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <utility>

namespace sj3d {
namespace {

using Microsoft::WRL::ComPtr;

float dot(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
void cross(const float* a, const float* b, float* out) {
    out[0] = a[1] * b[2] - a[2] * b[1];
    out[1] = a[2] * b[0] - a[0] * b[2];
    out[2] = a[0] * b[1] - a[1] * b[0];
}
bool unit(float* v) {
    const float length = std::sqrt(dot(v, v));
    if (!(length > 1e-6f)) return false;
    for (int i = 0; i < 3; ++i) v[i] /= length;
    return true;
}

// From the world around the eye to its picture, for a depth of near / distance:
//   . . 0 fx / . . 0 fy / . . 0 fz / 0 0 near 0, where f is straight ahead.
bool is_projection(const float* m) {
    if (m[2] != 0 || m[6] != 0 || m[10] != 0 || m[12] != 0 || m[13] != 0 || m[15] != 0 ||
        !(m[14] > 0 && m[14] < 1e6f))
        return false;
    const float ahead[3] = {m[3], m[7], m[11]};
    return std::fabs(dot(ahead, ahead) - 1.0f) < 1e-3f;
}

// The engine keeps a place as two floats: the nearest one, and what it lacks.
struct Split { float high[3], low[3]; };
Split split(const double* at, double sign) {
    Split s;
    for (int i = 0; i < 3; ++i) {
        s.high[i] = float(sign * at[i]);
        s.low[i] = float(sign * at[i] - double(s.high[i]));
    }
    return s;
}
bool same(const float* a, const float* b) { return a[0] == b[0] && a[1] == b[1] && a[2] == b[2]; }

// A place made of zeroes would be found everywhere.
bool can_be_told(const EyeStand& s) {
    int some = 0;
    for (double v : s.at) some += std::isfinite(v) && std::fabs(v) > 0.01;
    return some >= 2;
}

// Whether a number may begin one of the places looked for: almost none does.
class Sieve {
public:
    void add(float v) { bits_[place(v) >> 6] |= 1ull << (place(v) & 63); }
    bool may(float v) const { return bits_[place(v) >> 6] >> (place(v) & 63) & 1; }
private:
    static uint32_t place(float v) {
        uint32_t b;
        std::memcpy(&b, &v, 4);
        return (b * 0x9E3779B1u) >> 20;
    }
    uint64_t bits_[64] = {};
};

// Straight from the memory the card reads: slow to read in any other way.
void read_shared(void* to, const uint8_t* from, size_t bytes) {
    auto* out = static_cast<__m128i*>(to);
    for (size_t i = 0; i + 16 <= bytes; i += 16)
        _mm_storeu_si128(out++, _mm_stream_load_si128(
                                    reinterpret_cast<__m128i*>(const_cast<uint8_t*>(from + i))));
}

uint64_t mixed(uint64_t h, uint64_t v) {
    h = (h ^ v) * 0x9E3779B97F4A7C15ull;
    return h ^ h >> 29;
}

constexpr size_t kGlance = 1024;            // bytes: where a view has its projection

}  // namespace

ViewSeen see_view(const float* data, size_t floats, const EyeStand* stands, size_t count) {
    ViewSeen v;
    const size_t first = (std::min)(floats, kGlance / 4);
    size_t at = 0;
    while (at + 16 <= first && !is_projection(data + at)) at += 4;
    if (at + 16 > first) return v;
    v.matrix = uint32_t(at);
    v.near_plane = data[at + 14];
    for (int i = 0; i < 3; ++i) v.forward[i] = data[at + 4 * i + 3];
    unit(v.forward);
    // Across, less what the horizon of the view leans it ahead.
    float across[3] = {data[at], data[at + 4], data[at + 8]};
    const float ahead = dot(across, v.forward);
    for (int i = 0; i < 3; ++i) v.right[i] = across[i] - ahead * v.forward[i];
    if (!unit(v.right)) return v;
    cross(v.forward, v.right, v.up);

    v.why = "a view whose eye is not one of those the game placed";
    Sieve sieve;
    std::vector<std::pair<Split, const EyeStand*>> places;
    for (size_t i = count; i-- > 0;)
        if (can_be_told(stands[i])) {
            places.push_back({split(stands[i].at, -1), &stands[i]});
            sieve.add(places.back().first.high[0]);
        }
    for (size_t o = 0; o + 3 <= floats; ++o) {
        if (!sieve.may(data[o])) continue;
        for (const auto& [place, stand] : places)
            if (same(data + o, place.high)) {
                v.stand = *stand;
                v.known = true;
                v.why = "";
                return v;
            }
    }
    return v;
}

int stand_closer(float* data, size_t floats, const EyeStand* stands, size_t count, float share) {
    struct Move { Split from, to; };
    std::vector<Move> moves;
    Sieve sieve;
    for (size_t i = count; i-- > 0;) {
        if (!can_be_told(stands[i])) continue;
        double there[3];
        for (int k = 0; k < 3; ++k)
            there[k] = stands[i].at[k] - stands[i].aside[k] * (1.0 - double(share));
        for (double sign : {-1.0, 1.0}) {
            moves.push_back({split(stands[i].at, sign), split(there, sign)});
            sieve.add(moves.back().from.high[0]);
        }
    }
    int found = 0;
    for (size_t o = 0; o + 3 <= floats; ++o) {
        if (!sieve.may(data[o])) continue;
        for (const Move& m : moves) {
            if (!same(data + o, m.from.high)) continue;
            std::memcpy(data + o, m.to.high, sizeof m.to.high);
            // What it lacks is right behind, when it is kept at all.
            if (o + 7 <= floats && same(data + o + 4, m.from.low))
                std::memcpy(data + o + 4, m.to.low, sizeof m.to.low);
            ++found;
            o += 2;
            break;
        }
    }
    return found;
}

void look_beyond(float* data, size_t floats, const ViewSeen& v, int side, float distance) {
    const float* const axes[3] = {v.forward, v.right, v.up};
    const float* const along = axes[side / 2];
    const float sign = side % 2 ? -1.0f : 1.0f;
    const float *const u = axes[(side / 2 + 1) % 3], *const w = axes[(side / 2 + 2) % 3];
    for (size_t at = v.matrix; at + 16 <= floats; at += 4) {
        float* const m = data + at;
        if (at != v.matrix) {
            if (!is_projection(m)) continue;
            const float ahead[3] = {m[3], m[7], m[11]};
            if (dot(ahead, v.forward) < 0.9999f) continue;
        }
        for (int i = 0; i < 3; ++i) {
            // Nearly no width, so that everything on that side is inside; not none, so that
            // a triangle stays one.
            m[4 * i] = 1e-3f * u[i];
            m[4 * i + 1] = 1e-3f * w[i];
            m[4 * i + 2] = 0;
            m[4 * i + 3] = sign * along[i];
        }
        m[12] = m[13] = m[15] = 0;
        m[14] = distance;
        at += 12;
    }
}

bool Attached::Look::deaf() const {
    return in_sight && std::all_of(std::begin(beyond), std::end(beyond), [&](uint64_t n) { return n == in_sight; });
}

void Attached::told(const Look& look, bool handy) {
    if (look.deaf()) return;
    uint64_t outside = 0;
    for (uint64_t n : look.beyond) outside += n;
    if (outside) {
        // A weapon that leaves: several times in a row, before it is believed.
        if (state == weapon && ++misses < (std::min)(kDoubts + sure, kMostDoubts)) return;
        state = far_off;
        misses = sure = 0;
        return;
    }
    // Close, and not in the picture: that says nothing of what it goes with.
    if (!look.in_sight) return;
    misses = 0;
    if (state == weapon) {
        if (sure < kMostDoubts) ++sure;
        return;
    }
    if (state != close) {
        state = close;
        was_close = true;
        passed = 0;
        come = 0, turned = 1;
        std::copy(look.at, look.at + 3, at);
        std::copy(look.forward, look.forward + 3, forward);
        return;
    }
    double way = 0, ahead = 0, back = 0;
    for (int i = 0; i < 3; ++i) {
        const double by = look.at[i] - at[i];
        way += by * by, ahead += by * double(look.forward[i]), back -= by * double(forward[i]);
    }
    way = std::sqrt(way);
    const double metre = look.metre, cosine = (std::min)(std::fabs(double(dot(look.forward, forward))), 1.0);
    come = (std::max)(come, float(way / metre)), turned = (std::min)(turned, dot(look.forward, forward));
    if (way >= kWalk * metre || dot(look.forward, forward) <= float(kTurned)) {
        state = weapon;
        return;
    }
    // Some of it is in sight now, so ahead; and all of it was within reach of the eye then,
    // as far as its corners go along this look. Once the eye has gone further than that,
    // nothing of the world can be both. The same going back, for what was in sight then.
    const double corner = kReach * metre * (cosine + std::sqrt(2 * (1 - cosine * cosine)));
    if ((std::max)(ahead, back) <= corner) return;
    // Somebody may walk along: once more, from here.
    if (handy || ++passed > 1) {
        state = weapon;
        return;
    }
    std::copy(look.at, look.at + 3, at);
    std::copy(look.forward, look.forward + 3, forward);
}

// ---- in the game --------------------------------------------------------------------

struct WeaponEyes::Ready {
    ViewSeen view;
    uint32_t picture = 0;
    std::vector<float> data;                // the view's constants, and what is behind them
    std::vector<EyeStand> stands;
    float share = 1;
    D3D12_GPU_VIRTUAL_ADDRESS closer = 0, side[kSides] = {};
};

uint32_t WeaponEyes::cell_of(uint64_t id, uint64_t buffer, uint32_t indices) {
    const uint32_t first = uint32_t(id >> 40) & (kCells - 1);
    uint32_t room = kCells;
    for (uint32_t i = 0; i < kWindow; ++i) {
        const uint32_t at = (first + i) & (kCells - 1);
        const uint64_t v = ids_[at].load(std::memory_order_acquire);
        if (v == id) return at;
        if (!v && room == kCells) room = at;
    }
    if (room == kCells) return kCells;
    uint64_t none = 0;
    if (!ids_[room].compare_exchange_strong(none, id)) return none == id ? room : kCells;
    cells_[room].buffer.store(buffer, std::memory_order_relaxed);
    cells_[room].indices.store(indices, std::memory_order_relaxed);
    return room;
}

const uint8_t* WeaponEyes::mapped(ID3D12Resource* buffer, uint64_t& size) {
    const std::lock_guard lock(maps_mutex_);
    if (const auto known = maps_.find(buffer); known != maps_.end()) {
        size = known->second.second;
        return known->second.first;
    }
    const uint8_t* at = nullptr;
    size = 0;
    const D3D12_RESOURCE_DESC d = buffer->GetDesc();
    D3D12_HEAP_PROPERTIES heap = {};
    if (d.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER &&
        SUCCEEDED(buffer->GetHeapProperties(&heap, nullptr)) &&
        (heap.Type == D3D12_HEAP_TYPE_UPLOAD ||
         heap.CPUPageProperty == D3D12_CPU_PAGE_PROPERTY_WRITE_COMBINE ||
         heap.CPUPageProperty == D3D12_CPU_PAGE_PROPERTY_WRITE_BACK)) {
        // The game wrote it through a mapping of its own; this one ends with the buffer.
        const D3D12_RANGE nothing = {0, 0};
        void* p = nullptr;
        if (SUCCEEDED(buffer->Map(0, &nothing, &p))) at = static_cast<const uint8_t*>(p), size = d.Width;
    }
    maps_[buffer] = {at, size};
    return at;
}

void WeaponEyes::buffer_gone(uint64_t id) {
    {
        const std::lock_guard lock(maps_mutex_);
        maps_.erase(reinterpret_cast<ID3D12Resource*>(uintptr_t(id)));
    }
    if (!meshes()) return;
    for (uint32_t i = 0; i < kCells; ++i)
        if (cells_[i].role.load(std::memory_order_relaxed) & kWeapon &&
            cells_[i].buffer.load(std::memory_order_relaxed) == id)
            cells_[i].role.store(0, std::memory_order_relaxed);
}

bool WeaponEyes::open() {
    if (opened_ || failed_) return opened_;
    failed_ = true;
    const auto buffer = [&](D3D12_HEAP_TYPE type, UINT64 bytes, D3D12_RESOURCE_STATES state,
                            ComPtr<ID3D12Resource>& out) {
        const D3D12_HEAP_PROPERTIES heap = {type, D3D12_CPU_PAGE_PROPERTY_UNKNOWN,
                                            D3D12_MEMORY_POOL_UNKNOWN, 0, 0};
        D3D12_RESOURCE_DESC d = {};
        d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        d.Width = bytes;
        d.Height = d.DepthOrArraySize = d.MipLevels = 1;
        d.SampleDesc.Count = 1;
        d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        return SUCCEEDED(device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, state,
                                                          nullptr, IID_PPV_ARGS(&out)));
    };
    const D3D12_QUERY_HEAP_DESC q = {D3D12_QUERY_HEAP_TYPE_PIPELINE_STATISTICS, kLooks * kCounts, 0};
    const D3D12_RANGE nothing = {0, 0};
    void *blocks = nullptr, *counts = nullptr;
    if (!buffer(D3D12_HEAP_TYPE_UPLOAD, UINT64(kBlock) * kBlocks, D3D12_RESOURCE_STATE_GENERIC_READ, blocks_) ||
        !buffer(D3D12_HEAP_TYPE_READBACK, UINT64(kStride) * kLooks, D3D12_RESOURCE_STATE_COPY_DEST, counts_) ||
        FAILED(device_->CreateQueryHeap(&q, IID_PPV_ARGS(&queries_))) ||
        FAILED(blocks_->Map(0, &nothing, &blocks)) || FAILED(counts_->Map(0, nullptr, &counts)))
        return false;
    blocks_at_ = static_cast<uint8_t*>(blocks);
    counts_at_ = static_cast<const uint8_t*>(counts);
    block_used_.assign(kBlocks, 0);
    failed_ = false;
    return opened_ = true;
}

D3D12_GPU_VIRTUAL_ADDRESS WeaponEyes::block(const void* data, size_t bytes, Use use) {
    const uint32_t now = picture_.load(std::memory_order_relaxed);
    const uint32_t at = (use == kCounted ? kRoom[kDrawn] : 0) + block_next_[use];
    if (block_used_[at] && now - block_used_[at] < kAhead) {
        ++no_room_[use];
        return 0;
    }
    block_used_[at] = now;
    block_next_[use] = (block_next_[use] + 1) % kRoom[use];
    std::memcpy(blocks_at_ + size_t(at) * kBlock, data, (std::min)(bytes, size_t(kBlock)));
    return blocks_->GetGPUVirtualAddress() + UINT64(at) * kBlock;
}

// Of a view already seen in this picture there is a copy; of a new one, all is read.
std::shared_ptr<WeaponEyes::Ready> WeaponEyes::prepare(const Bound::Constants& c) {
    uint64_t size = 0;
    const uint8_t* const at = mapped(c.buffer, size);
    if (!at || c.offset % 16 || c.offset + kGlance > size) return nullptr;
    alignas(16) float glance[kGlance / 4];
    read_shared(glance, at + c.offset, kGlance);
    bool view = false;
    for (size_t o = 0; o + 16 <= kGlance / 4 && !view; o += 4) view = is_projection(glance + o);
    if (!view) return nullptr;

    uint64_t key = mixed(mixed(0, uint64_t(uintptr_t(c.buffer))), c.offset);
    for (size_t i = 0; i < kGlance / 8; ++i) {
        uint64_t v;
        std::memcpy(&v, reinterpret_cast<const uint8_t*>(glance) + 8 * i, 8);
        key = mixed(key, v);
    }
    const uint32_t now = picture_.load(std::memory_order_relaxed);
    {
        const std::lock_guard lock(mutex_);
        if (const auto known = ready_.find(key); known != ready_.end() && now - known->second->picture < 2)
            return known->second->view.known ? known->second : nullptr;
    }
    auto r = std::make_shared<Ready>();
    r->picture = now;
    r->data.resize((std::min)(uint64_t(kBlock), (size - c.offset) & ~uint64_t(15)) / 4);
    read_shared(r->data.data(), at + c.offset, r->data.size() * 4);
    r->stands = eye_stands().kept();
    r->view = see_view(r->data.data(), r->data.size(), r->stands.data(), r->stands.size());
    r->share = share_.load(std::memory_order_relaxed);
    const std::lock_guard lock(mutex_);
    ++(r->view.known ? views_known_ : no_eye_);
    if (!r->view.known && !views_known_ && sample_.empty()) {
        // What a game whose eye is not found has in its view, once: to learn from.
        char line[160];
        sample_ = "  a view whose eye is not one of those placed. The last of these:\n";
        for (size_t i = r->stands.size() - (std::min)(r->stands.size(), size_t(4)); i < r->stands.size(); ++i) {
            const EyeStand& s = r->stands[i];
            std::snprintf(line, sizeof line, "    %.6f %.6f %.6f, aside %.6f %.6f %.6f, %g to a metre\n",
                          s.at[0], s.at[1], s.at[2], s.aside[0], s.aside[1], s.aside[2], s.metre);
            sample_ += line;
        }
        for (size_t row = 0; row < 192 && row * 4 + 4 <= r->data.size(); ++row) {
            const float* v = &r->data[row * 4];
            std::snprintf(line, sizeof line, "    %3zu: %.9g %.9g %.9g %.9g\n", row, v[0], v[1], v[2], v[3]);
            sample_ += line;
        }
    }
    ready_[key] = r;
    return r->view.known ? r : nullptr;
}

std::shared_ptr<WeaponEyes::Ready> WeaponEyes::view_at(Bound& bound, const Bound::Constants& c) {
    for (const auto& v : bound.views)
        if (v.buffer == c.buffer && v.offset == c.offset) return v.ready;
    bound.views.push_back({c.buffer, c.offset, prepare(c)});
    return bound.views.back().ready;
}

bool WeaponEyes::eye_of(Bound& bound, ID3D12Resource* buffer, uint64_t offset, EyeStand& eye) {
    const auto view = view_at(bound, {buffer, offset});
    if (view) eye = view->view.stand;
    return view != nullptr;
}
bool WeaponEyes::read(ID3D12Resource* buffer, uint64_t offset, void* to, size_t bytes) {
    uint64_t size = 0;
    const uint8_t* const at = mapped(buffer, size);
    if (!at || offset % 16 || bytes % 16 || offset + bytes > size) return false;
    read_shared(to, at + offset, bytes);
    return true;
}

// Both under the lock: a view is shared between the lists of a picture.
bool WeaponEyes::closer(Ready& r) {
    const std::lock_guard lock(mutex_);
    if (r.closer) return true;
    if (!open()) return false;
    std::vector<float> data = r.data;
    return stand_closer(data.data(), data.size(), r.stands.data(), r.stands.size(), r.share) &&
           (r.closer = block(data.data(), data.size() * 4, kDrawn)) != 0;
}
bool WeaponEyes::sides(Ready& r) {
    const std::lock_guard lock(mutex_);
    if (!open()) return false;
    for (int i = 0; i < kSides; ++i) {
        if (r.side[i]) continue;
        std::vector<float> data = r.data;
        look_beyond(data.data(), data.size(), r.view, i, float(Attached::kReach * r.view.stand.metre));
        if (!(r.side[i] = block(data.data(), data.size() * 4, kCounted))) return false;
    }
    return true;
}

// `side`: -1 the eyes closer, -2 the game's own again.
void WeaponEyes::replace(ID3D12GraphicsCommandList* list, const Bound& bound, int side) {
    for (uint32_t i = 0; i < Bound::kMost; ++i) {
        if (!(bound.used >> i & 1)) continue;
        const auto& c = bound.constants[i];
        for (const auto& v : bound.views) {
            if (v.buffer != c.buffer || v.offset != c.offset) continue;
            if (v.ready)
                list->SetGraphicsRootConstantBufferView(
                    i, side == -2   ? c.buffer->GetGPUVirtualAddress() + c.offset
                       : side == -1 ? v.ready->closer : v.ready->side[side]);
            break;
        }
    }
}

bool WeaponEyes::draw(ID3D12GraphicsCommandList* list, Bound& bound, const Draw& d) {
    if (!bound.index_buffer || d.indices < 3 || !d.instances) return false;
    struct Direct final : Again {
        const Draw& d;
        explicit Direct(const Draw& of) : d(of) {}
        void make(ID3D12GraphicsCommandList* to) const override {
            to->DrawIndexedInstanced(d.indices, d.instances, d.first, d.base, d.first_instance);
        }
    };
    return meet(list, bound, Direct(d),
                mixed(mixed(mixed(1, bound.index_buffer), bound.index_offset),
                      uint64_t(d.first) << 32 | d.indices) | 1, d.indices);
}

void WeaponEyes::indirect(ID3D12GraphicsCommandList* list, Bound& bound, const ID3D12Resource* arguments,
                          uint64_t offset) {
    if (!bound.index_buffer) return;
    if (!indirect_.load(std::memory_order_relaxed)) indirect_ = true;
    IndirectHook::expect(list, arguments, offset, this, &bound);
}
bool WeaponEyes::come_through(ID3D12GraphicsCommandList* list, void* with, const IndirectHook::Call& call) {
    struct Indirect final : Again {
        const IndirectHook::Call& call;
        explicit Indirect(const IndirectHook::Call& c) : call(c) {}
        void make(ID3D12GraphicsCommandList* to) const override { IndirectHook::make(to, call); }
    };
    if (!came_.load(std::memory_order_relaxed)) came_ = true;
    Bound& bound = *static_cast<Bound*>(with);
    // The signature says what kind of draw it is. One without indices leaves those of the
    // draw before it bound: never taken for that mesh.
    return meet(list, bound, Indirect(call),
                mixed(mixed(mixed(2, bound.index_buffer), bound.index_offset),
                      uint64_t(uintptr_t(call.commands))) | 1, 0);
}

bool WeaponEyes::meet(ID3D12GraphicsCommandList* list, Bound& bound, const Again& again, uint64_t id,
                      uint32_t indices) {
    const uint32_t cell = cell_of(id, bound.index_buffer, indices);
    if (cell == kCells) return false;
    Cell& mesh = cells_[cell];
    const uint32_t now = picture_.load(std::memory_order_relaxed);
    if (mesh.seen.load(std::memory_order_relaxed) != now) mesh.seen.store(now, std::memory_order_relaxed);
    const uint8_t role = mesh.role.load(std::memory_order_relaxed);
    const bool wanted = role & kWeapon && share_.load(std::memory_order_relaxed) < 1;
    if (!(role & kAsked) && !wanted) return false;
    if (list->GetType() != D3D12_COMMAND_LIST_TYPE_DIRECT) return false;

    Ready* view = nullptr;
    std::shared_ptr<Ready> held;
    for (uint32_t i = 0; i < Bound::kMost; ++i)
        if (bound.used >> i & 1)
            if (auto r = view_at(bound, bound.constants[i]); r && !view) held = r, view = r.get();
    if (!view) {
        const std::lock_guard lock(mutex_);
        ++no_view_;
        if (!views_known_ && !no_eye_ && sample_.empty() && no_view_ > 500) sample(bound);
        return false;
    }
    if (role & kAsked && !bound.one_scissor) uncut_.fetch_add(1, std::memory_order_relaxed);
    if (role & kAsked && bound.one_scissor &&
        !(mesh.skip.load(std::memory_order_relaxed) > 0 && mesh.skip.fetch_sub(1, std::memory_order_relaxed) > 0) &&
        mesh.role.fetch_and(uint8_t(~kAsked), std::memory_order_relaxed) & kAsked)
        look(list, bound, again, cell);
    if (!wanted) return false;
    for (const auto& v : bound.views)
        if (v.ready && !closer(*v.ready)) return false;
    replace(list, bound, -1);
    again.make(list);
    replace(list, bound, -2);
    drawn_.fetch_add(1, std::memory_order_relaxed);
    return true;
}

// The same draw, again and again, cut to a place outside of any picture: only counted.
void WeaponEyes::look(ID3D12GraphicsCommandList* list, Bound& bound, const Again& again, uint32_t cell) {
    const Ready* first = nullptr;
    for (const auto& v : bound.views)
        if (v.ready) {
            if (!sides(*v.ready)) return;
            if (!first) first = v.ready.get();
        }
    int slot = -1;
    {
        const std::lock_guard lock(mutex_);
        for (int i = 0; i < kLooks && slot < 0; ++i)
            if (!looks_[i].serial) slot = i;
        if (slot < 0) return;
        if (!++serial_) ++serial_;
        looks_[slot] = {serial_, picture_.load(std::memory_order_relaxed), cell,
                        ids_[cell].load(std::memory_order_relaxed), first->view};
    }
    const D3D12_RECT nowhere = {32000, 32000, 32001, 32001};
    list->RSSetScissorRects(1, &nowhere);
    for (int i = 0; i < kCounts; ++i) {
        if (i) replace(list, bound, i - 1);
        const UINT query = UINT(slot * kCounts + i);
        list->BeginQuery(queries_.Get(), D3D12_QUERY_TYPE_PIPELINE_STATISTICS, query);
        again.make(list);
        list->EndQuery(queries_.Get(), D3D12_QUERY_TYPE_PIPELINE_STATISTICS, query);
    }
    replace(list, bound, -2);
    list->RSSetScissorRects(1, &bound.scissor);
    bound.looks.push_back(slot);
}

void WeaponEyes::close(ID3D12GraphicsCommandList* list, Bound& bound, bool outside) {
    if (bound.looks.empty()) return;
    ComPtr<ID3D12GraphicsCommandList2> marks;
    if (outside && SUCCEEDED(list->QueryInterface(IID_PPV_ARGS(&marks))))
        for (int slot : bound.looks) {
            const UINT64 at = UINT64(slot) * kStride;
            list->ResolveQueryData(queries_.Get(), D3D12_QUERY_TYPE_PIPELINE_STATISTICS,
                                   UINT(slot * kCounts), UINT(kCounts), counts_.Get(), at);
            uint32_t serial;
            {
                const std::lock_guard lock(mutex_);
                serial = looks_[slot].serial;
            }
            const D3D12_WRITEBUFFERIMMEDIATE_PARAMETER mark = {
                counts_->GetGPUVirtualAddress() + at + kStride - 4, serial};
            const auto after = D3D12_WRITEBUFFERIMMEDIATE_MODE_MARKER_OUT;
            marks->WriteBufferImmediate(1, &mark, &after);
        }
    bound.looks.clear();
}

void WeaponEyes::presented(float share, bool handy) {
    const uint32_t now = picture_.load(std::memory_order_relaxed);
    handy = handy || meshes();
    share_.store(share, std::memory_order_relaxed);
    {
        const std::lock_guard lock(mutex_);
        for (int i = 0; i < kLooks && opened_; ++i) {
            Look& l = looks_[i];
            if (!l.serial) continue;
            const uint8_t* const at = counts_at_ + size_t(i) * kStride;
            uint32_t mark;
            std::memcpy(&mark, at + kStride - 4, 4);
            // The mark says the card is done; one picture more, for what is on its way.
            if (mark != l.serial) {
                if (now - l.picture > 240) l.serial = 0, ++lost_;
                continue;
            }
            if (now - l.picture < 2) continue;
            D3D12_QUERY_DATA_PIPELINE_STATISTICS counts[kCounts];
            std::memcpy(counts, at, sizeof counts);
            Cell& mesh = cells_[l.cell];
            if (ids_[l.cell].load(std::memory_order_relaxed) == l.id) {
                Attached::Look look;
                look.in_sight = counts[0].CPrimitives;
                for (int k = 0; k < kSides; ++k) look.beyond[k] = counts[1 + k].CPrimitives;
                std::copy(l.view.stand.at, l.view.stand.at + 3, look.at);
                std::copy(l.view.forward, l.view.forward + 3, look.forward);
                look.metre = l.view.stand.metre;
                mesh.attached.told(look, handy);
                deaf_ += look.deaf();
                if (mesh.attached.state == Attached::weapon) mesh.role.fetch_or(kWeapon);
                else mesh.role.fetch_and(uint8_t(~kWeapon));
                ++told_;
            }
            l.serial = 0;
        }
        for (auto it = ready_.begin(); it != ready_.end();)
            it = now - it->second->picture > 3 ? ready_.erase(it) : std::next(it);
    }
    ask();
    picture_.store(now + 1, std::memory_order_relaxed);
}

// Which meshes are to be looked at next: those that may be the weapon again and again,
// the others once, and seldom after that.
void WeaponEyes::ask() {
    static_assert(sizeof(D3D12_QUERY_DATA_PIPELINE_STATISTICS) * kCounts + 4 <= kStride);
    const uint32_t now = picture_.load(std::memory_order_relaxed);
    int weapon = 0, waiting = 0, room = 16;
    for (uint32_t i = 0; i < kCells; ++i) {
        const uint64_t id = ids_[i].load(std::memory_order_relaxed);
        if (!id) continue;
        Cell& mesh = cells_[i];
        const uint32_t unseen = now - mesh.seen.load(std::memory_order_relaxed);
        const uint8_t role = mesh.role.load(std::memory_order_relaxed);
        if (role & kWeapon) weapon += unseen < 3;
        if (role & kAsked) {
            // Drawn for no view that is known: a shadow, or something not looked for.
            if (now - mesh.asked > 30) mesh.role.fetch_and(uint8_t(~kAsked));
            else ++waiting;
            // It has no more draws than were passed over: from the first again.
            if (mesh.turn && now - mesh.asked > 3) mesh.turn = 0, mesh.skip = 0;
        }
        // Long gone. The weapon is remembered: it comes back.
        if (unseen > (role & kWeapon ? 200000u : 3000u)) {
            mesh.role.store(0);
            mesh.attached = {};
            mesh.asked = 0;
            mesh.turn = 0;
            ids_[i].store(0, std::memory_order_release);
        }
    }
    meshes_.store(weapon, std::memory_order_relaxed);
    room = (std::min)(room, 48 - waiting);
    // First those already close, then those never looked at, a weapon just drawn among them,
    // then the rest: from where the last picture stopped.
    for (int turn = 0; turn < 3; ++turn)
        for (uint32_t k = 0; k < kCells && room > 0; ++k) {
            const uint32_t i = (now * 1021u + k) & (kCells - 1);
            if (!ids_[i].load(std::memory_order_relaxed)) continue;
            Cell& mesh = cells_[i];
            const auto state = mesh.attached.state;
            const bool near_by = state == Attached::close || state == Attached::weapon;
            if (turn != (near_by ? 0 : mesh.asked ? 2 : 1) || mesh.role.load(std::memory_order_relaxed) & kAsked ||
                now - mesh.seen.load(std::memory_order_relaxed) > 2)
                continue;
            const uint32_t pause = near_by ? 10 : state != Attached::far_off ? 45 : mesh.attached.was_close ? 120 : 300;
            if (mesh.asked && now - mesh.asked < pause) continue;
            mesh.asked = now;
            mesh.skip = mesh.turn;
            if (++mesh.turn > 60) mesh.turn = 0;
            mesh.role.fetch_or(kAsked);
            --room;
        }
}

// No constants of a view were ever found: what the game binds instead.
void WeaponEyes::sample(const Bound& bound) {
    char line[200];
    sample_ = "  no constants of a view at a draw. What it has bound:\n";
    if (!bound.used) sample_ += "    no constants by address\n";
    for (uint32_t i = 0; i < Bound::kMost; ++i) {
        if (!(bound.used >> i & 1)) continue;
        const auto& c = bound.constants[i];
        uint64_t size = 0;
        const uint8_t* const at = mapped(c.buffer, size);
        std::snprintf(line, sizeof line, "    %u: %llu bytes at %llu, %s", i,
                      static_cast<unsigned long long>(size), static_cast<unsigned long long>(c.offset),
                      at ? "" : "not readable here");
        sample_ += line;
        alignas(16) float v[16];
        if (at && c.offset % 16 == 0 && c.offset + sizeof v <= size) {
            read_shared(v, at + c.offset, sizeof v);
            for (float f : v) {
                std::snprintf(line, sizeof line, " %.6g", f);
                sample_ += line;
            }
        }
        sample_ += "\n";
    }
}

std::string WeaponEyes::report() {
    char line[400];
    int all = 0, states[4] = {};
    std::string which, count;
    const uint32_t now = picture_.load(std::memory_order_relaxed);
    for (uint32_t i = 0; i < kCells; ++i) {
        if (!ids_[i].load(std::memory_order_relaxed)) continue;
        const Cell& mesh = cells_[i];
        ++all;
        ++states[mesh.attached.state];
        if (mesh.attached.state < Attached::close || which.size() > 4000) continue;
        const uint32_t indices = mesh.indices.load(std::memory_order_relaxed);
        count = indices ? std::to_string(indices) + " indices" : "counted by the card";
        std::snprintf(line, sizeof line, "  %s: %s, drawn %u pictures ago; the player came %.1f m and turned %.0f degrees\n",
                      mesh.attached.state == Attached::weapon ? "goes with the player" : "close, not yet known",
                      count.c_str(), now - mesh.seen.load(std::memory_order_relaxed), double(mesh.attached.come),
                      std::acos(std::clamp(double(mesh.attached.turned), -1.0, 1.0)) * 57.29577951);
        which += line;
    }
    const std::lock_guard lock(mutex_);
    std::snprintf(line, sizeof line,
                  "held by the player: %d meshes, drawn with the eyes %.0f %% as far apart as the scene's; %u draws\n",
                  meshes(), 100.0f * share_.load(std::memory_order_relaxed), drawn_.load(std::memory_order_relaxed));
    std::string out = line;
    std::snprintf(line, sizeof line,
                  "  of %d meshes: %d not measured, %d far, %d close, %d held; %u measures, %u lost, %u of what does not "
                  "follow the view; views %u known, "
                  "%u with another eye; %u draws without a view; no room %u times to draw, %u to count; "
                  "%u draws not cut to one place%s\n",
                  all, states[0], states[1], states[2], states[3], told_, lost_, deaf_, views_known_, no_eye_, no_view_,
                  no_room_[kDrawn], no_room_[kCounted], uncut_.load(), failed_ ? "; NO MEMORY" : "");
    out += line;
    if (indirect_) out += came_ ? "  some draws are known to the card alone, and come through\n"
                                : "  some draws are known to the card alone, and DO NOT COME THROUGH\n";
    return out + which + sample_;
}

std::string WeaponEyes::news() {
    const uint32_t now = picture_.load(std::memory_order_relaxed);
    if (meshes()) {
        if (std::exchange(told_known_, true)) return {};
        return "SyPlay3D: what the player holds is known: " + std::to_string(meshes()) + " meshes";
    }
    if (!begun_) {
        for (uint32_t i = 0; i < kCells && !begun_; ++i)
            if (ids_[i].load(std::memory_order_relaxed)) begun_ = now;
        return {};
    }
    // Two minutes or so with a scene, and nothing in the hand: what there is, once.
    if (told_known_ || told_unknown_ || now - begun_ < 6000) return {};
    told_unknown_ = true;
    return "SyPlay3D: " + report();
}

}  // namespace sj3d
