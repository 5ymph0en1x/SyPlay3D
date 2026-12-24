#include "addon/nanite_eyes.h"

#include <d3dcompiler.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <utility>

namespace sj3d {
namespace {

using Microsoft::WRL::ComPtr;

// ---- what the card does ---------------------------------------------------------------

// The engine's tables, as its own shaders read them. Of a piece (the scene): its row says
// what it belongs to, and as which of its pieces; two columns further, where it is from
// there; one column further, how it is turned. Of what it belongs to: 51 rows; the first of
// its pieces, its place, whether Nanite draws it. Of a view: in its rows 12 to 15 the way from
// the world around the eye to the picture, and the eye's place in two floats, turned around.
constexpr char kCard[] = R"(
struct View { float4 row[59]; };
struct Slot { uint id, primitive, serial, held; };
cbuffer Told : register(b0) {
    uint4 told;                                 // how many eyes
    float4 stand_high[48], stand_low[48], stand_by[48];
    Slot slots[64];
};
cbuffer Now : register(b1) { uint stride, rows, first, phase; float4 by; };
StructuredBuffer<float4> Scene : register(t0);
StructuredBuffer<float4> Primitives : register(t2);
#if BEHIND
StructuredBuffer<View> Views : register(t4);
#else
StructuredBuffer<View> Views : register(t3);
#endif
StructuredBuffer<float4> Table : register(t8);              // the same as Scene, if all is well
RWStructuredBuffer<float4> Memory : register(u0);           // of a slot: as it was, as written, to write
RWStructuredBuffer<uint4> Found : register(u1);
RWStructuredBuffer<float4> Places : register(u2);

static const uint kNone = 0xFFFFF, kHidden = 0x40000000, kPrimitive = 51;
bool same(float3 a, float3 b) { return all(asuint(a) == asuint(b)); }

#ifdef FIND
[numthreads(64, 1, 1)]
void Find(uint i : SV_DispatchThreadID) {
    uint total, size, at;
    Scene.GetDimensions(total, size);
    if (phase == 0) {
        if (i < 6) Found[i] = 0;
        return;
    }
    const View v = Views[0];
    if (phase == 1) {
        if (i == 0) {
            Found[0].xyz = asuint(float3(v.row[12].x, v.row[13].x, v.row[14].x));       // across
            Found[1].xyz = asuint(float3(v.row[12].w, v.row[13].w, v.row[14].w));       // ahead
            Found[3].xyz = asuint(v.row[43].xyz);
            Found[3].w = total;
            Found[4].xyz = asuint(v.row[50].xyz);
        }
        // Is this the table? Read here and there, by both ways.
        const uint row = (i & 1 ? 2 * stride : 0) + (i * (stride / 64) + first) % stride;
        if (!rows || row >= min(rows, total)) return;
        const uint4 a = asuint(Scene[row]), b = asuint(Table[row]);
        if (any(a != b)) InterlockedAdd(Found[5].y, 1, at);
        else if (any(a != 0)) InterlockedAdd(Found[5].x, 1, at);
        return;
    }
    const uint id = first + i;
    if (id >= stride || id + 2 * stride >= total) return;
    const uint4 its = asuint(Scene[id]);
    const uint primitive = its.x & kNone;
    if (primitive == kNone || its.x & kHidden) return;
    const uint owner = asuint(Primitives[primitive * kPrimitive].y);
    const bool named = owner + (its.y & 0xFFFFFF) == id;
    if (named) InterlockedAdd(Found[1].w, 1, at);
    else InterlockedAdd(Found[2].w, 1, at);
    if (asuint(Primitives[primitive * kPrimitive + 24].w) == 0xFFFFFFFF) return;
    float3 place = Scene[id + 2 * stride].xyz;
    precise const float3 around = (Primitives[primitive * kPrimitive + 1].xyz + v.row[43].xyz) + v.row[50].xyz;
    if (dot(around + place, around + place) > by.x * by.x) return;
    for (uint k = 0; k < 64; ++k)
        if (slots[k].serial && slots[k].id == id && asuint(Memory[3 * k].w) == slots[k].serial &&
            same(place, Memory[3 * k + 1].xyz))
            place = Memory[3 * k].xyz;
    if (named) {
        InterlockedAdd(Found[0].w, 1, at);
        if (at >= NAMED) return;
    } else {
        InterlockedAdd(Found[4].w, 1, at);
        at += NAMED;
        if (at >= 250) return;
    }
    Found[6 + 2 * at] = uint4(id, primitive, asuint(Scene[id + stride].xy));
    Found[7 + 2 * at] = asuint(float4(around + place, 0));
}
#endif

#ifdef CHOOSE
[numthreads(64, 1, 1)]
void Choose(uint k : SV_DispatchThreadID) {
    const Slot s = slots[k];
    Memory[3 * k + 2] = 0;
    const uint at = s.id + 2 * stride;
    if (!s.serial || s.id >= stride || at >= rows) return;
    const float3 now = Table[at].xyz;
    const bool ours = asuint(Memory[3 * k].w) == s.serial && same(now, Memory[3 * k + 1].xyz);
    float3 aside = by.xyz;
#if TOLD
    // Not as it was left: the game has written there, for a reason not known here.
    if (!ours) return;
#else
    // What the game is about to read is what will be written, and still that piece.
    const uint its = asuint(Table[s.id].x);
    if (!same(Scene[at].xyz, now) || asuint(Scene[s.id].x) != its || (its & kNone) != s.primitive) return;
    // The eye is one of those the game placed, the nearest one. If it is none, this is the
    // picture of somebody else: the pieces are where they really are.
    const View v = Views[0];
    float nearest = told.y ? asfloat(told.y) : 0;
    aside = 0;
    for (uint e = 0; e < told.x; ++e) {
        precise const float3 off = (v.row[43].xyz - stand_high[e].xyz) + (v.row[50].xyz - stand_low[e].xyz);
        const float far = max(abs(off.x), max(abs(off.y), abs(off.z)));
        if (far >= nearest) continue;
        nearest = far;
        aside = stand_by[e].xyz;
    }
#endif
    if (!s.held) {
        if (!ours) return;
        aside = 0;
    }
    const float3 was = ours ? Memory[3 * k].xyz : now;
    Memory[3 * k] = float4(was, asfloat(s.serial));
    Memory[3 * k + 1] = float4(was + aside, 0);
    Memory[3 * k + 2] = float4(was + aside, 1);
}
#endif

#ifdef WRITE
[numthreads(64, 1, 1)]
void Write(uint k : SV_DispatchThreadID) {
    const float4 to = Memory[3 * k + 2];
    if (to.w == 1) Places[slots[k].id + 2 * stride].xyz = to.xyz;
}
#endif
)";

struct Told {
    uint32_t eyes, reach, none[2];
    float high[48][4], low[48][4], by[48][4];
    uint32_t slots[HeldPieces::kMost][4];
};
struct Now { uint32_t stride, rows, first, phase; float by[4]; };
// Where all of it is bound: its own way, but for the game's table.
enum Place : UINT { kTheirs, kTold, kNow, kTable, kMemory, kFoundAt, kPlaces, kAll };

constexpr uint32_t kReadable = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;

double length(const double* v) { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }

uint32_t word(const uint8_t* at) {
    uint32_t v;
    std::memcpy(&v, at, 4);
    return v;
}

}  // namespace

// The container's part for the driver, "PSV0": its size, what every shader has of it, the
// resources one by one, then names; the entry's among them since its fourth version.
NaniteStep nanite_step(const void* code, size_t size) {
    const auto* const all = static_cast<const uint8_t*>(code);
    if (!all || size < 32 || std::memcmp(all, "DXBC", 4)) return NaniteStep::none;
    const uint32_t parts = word(all + 28);
    const uint8_t* psv = nullptr;
    size_t long_ = 0;
    for (uint32_t i = 0; i < parts && i < 64 && 36 + size_t(i) * 4 <= size; ++i) {
        const size_t at = word(all + 32 + size_t(i) * 4);
        if (at + 8 > size || std::memcmp(all + at, "PSV0", 4)) continue;
        long_ = word(all + at + 4);
        if (at + 8 + long_ > size) return NaniteStep::none;
        psv = all + at + 8;
    }
    if (!psv || long_ < 60) return NaniteStep::none;
    const size_t info = word(psv);
    if (info < 52 || info + 12 > long_) return NaniteStep::none;
    const uint32_t entry = word(psv + 4 + 48), resources = word(psv + 4 + info);
    size_t at = 8 + info, each = 0;
    if (resources) {
        each = word(psv + at);
        at += 4;
        if (each < 24 || resources > 1024) return NaniteStep::none;
    }
    const uint8_t* const bound = psv + at;
    at += each * resources;
    if (at + 4 > long_) return NaniteStep::none;
    const size_t names = word(psv + at);
    at += 4;
    if (names > long_ - at || entry >= names) return NaniteStep::none;
    const char* const name = reinterpret_cast<const char*>(psv + at + entry);
    const auto called = [&](const char* what) {
        const size_t n = std::strlen(what) + 1;
        return entry + n <= names && !std::memcmp(name, what, n);
    };
    if (called("MainCS")) return NaniteStep::shade;
    if (called("InstanceCullVSM")) return NaniteStep::other_view;
    if (!called("InstanceCull")) return NaniteStep::none;
    // Its resources by register, in the first space: a table of structures, or a picture.
    enum { kUnknown, kStructures, kPicture, kBytes };
    int what[5] = {};
    for (uint32_t i = 0; i < resources; ++i) {
        const uint8_t* const r = bound + each * i;
        const uint32_t type = word(r), space = word(r + 4), low = word(r + 8), kind = word(r + 16);
        if (space || low >= 5) continue;
        if (type == 5 && kind == 12) what[low] = kStructures;
        else if (type == 3 && kind == 2) what[low] = kPicture;
        else if (type == 4) what[low] = kBytes;
    }
    if (what[0] != kStructures || what[2] != kStructures) return NaniteStep::none;
    if (what[3] == kStructures) return NaniteStep::cull;
    if (what[3] == kPicture && what[4] == kStructures) return NaniteStep::cull_behind;
    return what[3] == kBytes ? NaniteStep::other_view : NaniteStep::none;
}

// ---- what goes with the player ----------------------------------------------------------

void HeldPieces::let_go(Piece& p, uint32_t picture) {
    if (p.slot < 0) return;
    // Put back where it is, for a while: the card may be some pictures behind.
    slots_[p.slot].held = false;
    slots_[p.slot].until = picture + 120;
    p.slot = -1;
}

void HeldPieces::saw(const Eyes& eyes, uint32_t id, uint32_t primitive, const float* from, uint32_t picture, bool named,
                      uint64_t pose) {
    const float* const axes[3] = {eyes.right, eyes.up, eyes.forward};
    const auto [it, fresh] = all_.try_emplace(uint64_t(id) << 32 | primitive);
    Piece& p = it->second;
    p.seen = picture;
    p.named = named;
    const auto keep = [&] {
        for (int i = 0; i < 3; ++i) {
            p.world[i] = eyes.middle[i] + double(from[i]);
            p.around[i] = from[i];
            p.view[i] = from[0] * axes[i][0] + from[1] * axes[i][1] + from[2] * axes[i][2];
        }
        p.pose = pose;
    };
    if (fresh) return keep();
    // Where it would be now as a thing of the world, as one that is held, and as one that
    // goes along but does not turn with the eye: a lift.
    double off_world[3], off_view[3], off_along[3], apart[3], turned[3];
    for (int i = 0; i < 3; ++i) {
        const double world = p.world[i] - eyes.middle[i];
        const double view = double(p.view[0]) * axes[0][i] + double(p.view[1]) * axes[1][i] + double(p.view[2]) * axes[2][i];
        off_world[i] = from[i] - world, off_view[i] = from[i] - view, off_along[i] = double(from[i]) - p.around[i];
        apart[i] = world - view, turned[i] = view - p.around[i];
    }
    const double metre = eyes.metre, way = length(apart) / metre, near_by = length(off_view) / metre;
    if (way < (known_ ? 0.6 * kClear : kClear)) return;
    // It went along and did not turn, neither around the eye nor by itself.
    const bool lift = length(turned) < 0.25 * metre && p.pose == pose && way < 6;
    if (near_by <= (std::min)(double(kApart), 0.5 * way) && near_by < length(off_world) / metre) {
        // As a lift would be, so far: to be seen once more, further on.
        if (lift && p.slot < 0) return;
        p.misses = 0;
        if (p.proofs < 8) ++p.proofs;
        if (p.slot < 0 && (p.proofs > 1 || known_)) {
            for (int i = 0; i < kMost && p.slot < 0; ++i)
                if (!slots_[i].serial) p.slot = i;
            if (p.slot >= 0) {
                if (!++serial_) ++serial_;
                slots_[p.slot] = {id, primitive, serial_, true, 0};
                known_ = true;
            }
        }
    } else {
        // Swung, thrown, reloaded, or not held at all.
        p.proofs = 0;
        if (p.misses < 200) ++p.misses;
        if (p.misses > 2) let_go(p, picture);
    }
    keep();
}

void HeldPieces::turn(uint32_t picture, uint32_t lap) {
    for (auto it = all_.begin(); it != all_.end();) {
        if (picture - it->second.seen <= 3 * lap + 8) {
            ++it;
            continue;
        }
        let_go(it->second, picture);
        it = all_.erase(it);
    }
    for (Slot& s : slots_)
        if (s.serial && !s.held && int32_t(picture - s.until) > 0) s = {};
}

void HeldPieces::clear() {
    all_.clear();
    for (Slot& s : slots_) s = {};
}

int HeldPieces::held() const {
    int n = 0;
    for (const Slot& s : slots_) n += s.serial && s.held;
    return n;
}
std::vector<HeldPieces::Known> HeldPieces::known() const {
    std::vector<Known> out;
    out.reserve(all_.size());
    for (const auto& [key, p] : all_)
        out.push_back({uint32_t(key >> 32), uint32_t(key), {p.view[0], p.view[1], p.view[2]}, p.proofs, p.misses, p.slot >= 0, p.named});
    const auto off = [](const Known& k) { return k.view[0] * k.view[0] + k.view[1] * k.view[1] + k.view[2] * k.view[2]; };
    std::sort(out.begin(), out.end(), [&](const Known& a, const Known& b) { return off(a) < off(b); });
    return out;
}
bool HeldPieces::busy() const {
    return std::any_of(std::begin(slots_), std::end(slots_), [](const Slot& s) { return s.serial != 0; });
}

// ---- what a list has bound --------------------------------------------------------------

void NaniteEyes::Work::lay_out(uint64_t signature) {
    if (signature == layout) return;
    layout = signature;
    for (Param& p : params) p.kind = nothing;
    odd = false;
}
NaniteEyes::Work::Param* NaniteEyes::Work::param(uint32_t place) {
    if (place < kMost) return &params[place];
    odd = true;
    return nullptr;
}
void NaniteEyes::Work::set_words(uint32_t place, uint32_t first, uint32_t count, const void* values) {
    Param* const p = param(place);
    if (!p) return;
    if (first + count > kWords || !values) {
        odd = true;
        return;
    }
    if (p->kind != words) p->kind = words, p->count = 0;
    std::memcpy(p->word + first, values, size_t(count) * 4);
    p->count = uint8_t((std::max)(uint32_t(p->count), first + count));
}
void NaniteEyes::Work::reset() {
    for (Param& p : params) p.kind = nothing;
    layout = pipeline = 0;
    step = NaniteStep::none;
    odd = put = false;
    seen.reset();
    view = nullptr;
}

// ---- in the game --------------------------------------------------------------------------

void NaniteEyes::laid_out(uint64_t layout, int resources, const int8_t (&constants)[4]) {
    const std::lock_guard lock(mutex_);
    Layout& l = layouts_[layout];
    l.resources = resources;
    std::copy(std::begin(constants), std::end(constants), l.constants);
}
void NaniteEyes::buffer_made(ID3D12Resource* buffer) {
    const D3D12_RESOURCE_DESC d = buffer->GetDesc();
    D3D12_HEAP_PROPERTIES heap = {};
    if (d.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER || d.Width < kLeast ||
        !(d.Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) ||
        FAILED(buffer->GetHeapProperties(&heap, nullptr)) || heap.Type != D3D12_HEAP_TYPE_DEFAULT)
        return;
    const std::lock_guard lock(mutex_);
    buffers_[buffer] = {d.Width};
}
void NaniteEyes::buffer_gone(uint64_t id) {
    const std::lock_guard lock(mutex_);
    auto* const buffer = reinterpret_cast<ID3D12Resource*>(uintptr_t(id));
    if (!buffers_.erase(buffer) || buffer != scene_) return;
    scene_ = nullptr;
    scene_id_ = 0;
    told_state_ = 0;
}

bool NaniteEyes::open() {
    if (opened_ || failed_) return opened_;
    failed_ = true;
    const auto buffer = [&](D3D12_HEAP_TYPE type, UINT64 bytes, D3D12_RESOURCE_STATES state, D3D12_RESOURCE_FLAGS flags,
                            ComPtr<ID3D12Resource>& out) {
        const D3D12_HEAP_PROPERTIES heap = {type, D3D12_CPU_PAGE_PROPERTY_UNKNOWN, D3D12_MEMORY_POOL_UNKNOWN, 0, 0};
        D3D12_RESOURCE_DESC d = {};
        d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        d.Width = bytes;
        d.Height = d.DepthOrArraySize = d.MipLevels = 1;
        d.SampleDesc.Count = 1;
        d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        d.Flags = flags;
        return SUCCEEDED(device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, state, nullptr,
                                                          IID_PPV_ARGS(&out)));
    };
    const D3D12_DESCRIPTOR_RANGE theirs = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 5, 0, 0, 0};
    D3D12_ROOT_PARAMETER p[kAll] = {};
    p[kTheirs].DescriptorTable = {1, &theirs};
    const auto by_address = [&](Place place, D3D12_ROOT_PARAMETER_TYPE type, UINT where) {
        p[place].ParameterType = type;
        p[place].Descriptor = {where, 0};
    };
    by_address(kTold, D3D12_ROOT_PARAMETER_TYPE_CBV, 0);
    p[kNow].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    p[kNow].Constants = {1, 0, sizeof(Now) / 4};
    by_address(kTable, D3D12_ROOT_PARAMETER_TYPE_SRV, 8);
    by_address(kMemory, D3D12_ROOT_PARAMETER_TYPE_UAV, 0);
    by_address(kFoundAt, D3D12_ROOT_PARAMETER_TYPE_UAV, 1);
    by_address(kPlaces, D3D12_ROOT_PARAMETER_TYPE_UAV, 2);
    // As elsewhere: a game on Direct3D 11 must not be made to load the library.
    const HMODULE library = GetModuleHandleW(L"d3d12.dll");
    const auto serialize = library ? reinterpret_cast<PFN_D3D12_SERIALIZE_ROOT_SIGNATURE>(reinterpret_cast<void*>(
                                         GetProcAddress(library, "D3D12SerializeRootSignature"))) : nullptr;
    if (!serialize) return false;
    const D3D12_ROOT_SIGNATURE_DESC root = {kAll, p, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
    ComPtr<ID3DBlob> blob;
    if (FAILED(serialize(&root, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr)) ||
        FAILED(device_->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&signature_))))
        return false;
    const struct { const char *kind, *entry, *behind, *told; } made[kShaders] = {
        {"FIND", "Find", "0", "0"},     {"FIND", "Find", "1", "0"},     {"CHOOSE", "Choose", "0", "0"},
        {"CHOOSE", "Choose", "1", "0"}, {"CHOOSE", "Choose", "0", "1"}, {"WRITE", "Write", "0", "0"}};
    for (int i = 0; i < kShaders; ++i) {
        const std::string names = std::to_string(kNamed);
        const D3D_SHADER_MACRO macros[] = {{made[i].kind, "1"}, {"BEHIND", made[i].behind}, {"TOLD", made[i].told},
                                           {"NAMED", names.c_str()}, {}};
        ComPtr<ID3DBlob> code;
        if (FAILED(D3DCompile(kCard, sizeof kCard - 1, "nanite_eyes", macros, nullptr, made[i].entry, "cs_5_0",
                              0, 0, &code, nullptr)))
            return false;
        D3D12_COMPUTE_PIPELINE_STATE_DESC d = {};
        d.pRootSignature = signature_.Get();
        d.CS = {code->GetBufferPointer(), code->GetBufferSize()};
        if (FAILED(device_->CreateComputePipelineState(&d, IID_PPV_ARGS(&pipelines_[i])))) return false;
    }
    static_assert(sizeof(Told) <= kBlock);
    const D3D12_RANGE nothing = {0, 0};
    void *blocks = nullptr, *back = nullptr;
    if (!buffer(D3D12_HEAP_TYPE_UPLOAD, UINT64(kBlock) * kBlocks, D3D12_RESOURCE_STATE_GENERIC_READ,
                D3D12_RESOURCE_FLAG_NONE, blocks_) ||
        !buffer(D3D12_HEAP_TYPE_DEFAULT, UINT64(kFindBytes) * kFinds, D3D12_RESOURCE_STATE_COMMON,
                D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, found_) ||
        !buffer(D3D12_HEAP_TYPE_READBACK, UINT64(kFindBytes) * kFinds, D3D12_RESOURCE_STATE_COPY_DEST,
                D3D12_RESOURCE_FLAG_NONE, back_) ||
        !buffer(D3D12_HEAP_TYPE_DEFAULT, HeldPieces::kMost * 48, D3D12_RESOURCE_STATE_COMMON,
                D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, memory_) ||
        FAILED(blocks_->Map(0, &nothing, &blocks)) || FAILED(back_->Map(0, nullptr, &back)))
        return false;
    blocks_at_ = static_cast<uint8_t*>(blocks);
    back_at_ = static_cast<const uint8_t*>(back);
    block_used_.assign(kBlocks, 0);
    failed_ = false;
    return opened_ = true;
}

// How far apart the columns of the table are: the engine says it next to what it binds.
bool NaniteEyes::scene_of(const Work& work, const Layout& layout, WeaponEyes& eyes) {
    const int place = layout.constants[1];
    if (layout.resources < 0 || work.params[layout.resources].kind != Work::table || place < 0 ||
        work.params[place].kind != Work::constants)
        return false;
    alignas(16) uint32_t row[4];
    if (!eyes.read(work.params[place].buffer, work.params[place].offset + 32, row, sizeof row)) return false;
    if (row[2] < 64 || row[2] > 1u << 24) return false;
    stride_ = row[2];
    return true;
}

// The table itself, once known; until then, the next buffer that may be it: the engine
// reads all of it, so it is as long as what is read, or the least longer.
ID3D12Resource* NaniteEyes::guess(uint32_t now) {
    if (scene_) return scene_;
    if (!rows_) return nullptr;
    ID3D12Resource* best = nullptr;
    uint64_t least = ~0ull;
    for (const auto& [buffer, b] : buffers_) {
        if (b.width < uint64_t(rows_) * 16 || b.width >= least || (b.no && now - b.no < 600) || !b.used ||
            now - b.used > 2)
            continue;
        best = buffer;
        least = b.width;
    }
    return best;
}

void NaniteEyes::in_use(uint64_t id) {
    const std::lock_guard lock(mutex_);
    if (const auto b = buffers_.find(reinterpret_cast<ID3D12Resource*>(uintptr_t(id))); b != buffers_.end())
        b->second.used = picture_.load(std::memory_order_relaxed);
}

D3D12_GPU_VIRTUAL_ADDRESS NaniteEyes::told(const std::vector<EyeStand>& stands) {
    const uint32_t now = picture_.load(std::memory_order_relaxed);
    if (block_used_[block_next_] && now - block_used_[block_next_] < kAhead) {
        ++no_room_;
        return 0;
    }
    const uint32_t at = block_next_;
    block_used_[at] = now;
    block_next_ = (at + 1) % kBlocks;
    Told t = {};
    for (const EyeStand& s : stands) {
        if (t.eyes == std::size(t.high)) break;
        const float reach = 0.002f * s.metre;       // two millimetres
        std::memcpy(&t.reach, &reach, 4);
        for (int i = 0; i < 3; ++i) {
            t.high[t.eyes][i] = float(-s.at[i]);
            t.low[t.eyes][i] = float(-s.at[i] - double(t.high[t.eyes][i]));
            // The eye does not come closer to the middle: the piece goes the other way.
            t.by[t.eyes][i] = float(s.aside[i] * (1.0 - double(share_)));
        }
        ++t.eyes;
    }
    for (int i = 0; i < HeldPieces::kMost; ++i) {
        const HeldPieces::Slot& s = held_.slots()[i];
        const uint32_t its[4] = {s.id, s.primitive, s.serial, s.held};
        std::copy(its, its + 4, t.slots[i]);
    }
    std::memcpy(blocks_at_ + size_t(at) * kBlock, &t, sizeof t);
    return blocks_->GetGPUVirtualAddress() + UINT64(at) * kBlock;
}

namespace {
void turn_over(ID3D12GraphicsCommandList* list, ID3D12Resource* r, uint32_t from, uint32_t to) {
    D3D12_RESOURCE_BARRIER b = {};
    b.Transition = {r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATES(from), D3D12_RESOURCE_STATES(to)};
    list->ResourceBarrier(1, &b);
}
void wait_for(ID3D12GraphicsCommandList* list, ID3D12Resource* r) {
    D3D12_RESOURCE_BARRIER b = {};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    b.UAV.pResource = r;
    list->ResourceBarrier(1, &b);
}
}  // namespace

// The pieces near the eye, and whether the table is the one that is read.
void NaniteEyes::look(ID3D12GraphicsCommandList* list, bool behind, uint32_t which, std::vector<EyeStand> stands) {
    ComPtr<ID3D12GraphicsCommandList2> marks;
    int slot = -1;
    for (int i = 0; i < int(kFinds) && slot < 0; ++i)
        if (!finds_[i].serial) slot = i;
    if (slot < 0 || stands.empty() || FAILED(list->QueryInterface(IID_PPV_ARGS(&marks)))) return;
    const uint32_t now = picture_.load(std::memory_order_relaxed);
    Find& f = finds_[slot];
    f.guess = guess(now);
    // Alive for as long as the card may read it; not one the game is letting go right now.
    if (f.guess) {
        if (f.guess->AddRef() < 2) f.guess = nullptr;
        else f.kept.Attach(f.guess);
    }
    if (!++serial_) ++serial_;
    f.serial = serial_;
    f.picture = now;
    f.which = which;
    f.part = lap_;
    const float metre = stands.back().metre;
    f.stands = std::move(stands);

    const uint64_t rows = f.guess ? f.guess->GetDesc().Width / 16 : 0;
    const uint32_t part = (stride_ + kLaps * 64 - 1) / (kLaps * 64);            // groups
    Now n = {stride_, uint32_t((std::min)(rows, uint64_t(0xFFFFFFFF))), 0, 0, {float(Attached::kReach) * metre}};
    const UINT64 at = UINT64(slot) * kFindBytes;
    list->SetPipelineState(pipelines_[behind ? find_behind : find_after].Get());
    // Never read past its end: its length is told with it.
    list->SetComputeRootShaderResourceView(kTable, (f.guess ? f.guess : blocks_.Get())->GetGPUVirtualAddress());
    list->SetComputeRootUnorderedAccessView(kFoundAt, found_->GetGPUVirtualAddress() + at);
    for (n.phase = 0; n.phase < 3; ++n.phase) {
        n.first = n.phase == 1 ? now * 7 : n.phase == 2 ? lap_ * part * 64 : 0;
        list->SetComputeRoot32BitConstants(kNow, sizeof n / 4, &n, 0);
        list->Dispatch(n.phase < 2 ? 1 : part, 1, 1);
        if (n.phase == 0) wait_for(list, found_.Get());
    }
    turn_over(list, found_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
    list->CopyBufferRegion(back_.Get(), at, found_.Get(), at, UINT64(kRows) * 16);
    turn_over(list, found_.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    const D3D12_WRITEBUFFERIMMEDIATE_PARAMETER mark = {back_->GetGPUVirtualAddress() + at + kFindBytes - 4, f.serial};
    const auto after = D3D12_WRITEBUFFERIMMEDIATE_MODE_MARKER_OUT;
    marks->WriteBufferImmediate(1, &mark, &after);
    lap_ = (lap_ + 1) % kLaps;
    ++looks_;
}

bool NaniteEyes::can_shift(uint32_t now) const {
    return scene_ && stride_ && held_.busy() && told_state_.load(std::memory_order_relaxed) & kReadable &&
           eye_at_[0] && eye_at_[1] && now - eye_at_[0] < kRecent && now - eye_at_[1] < kRecent;
}

// First chosen while the table is as the game left it, then written.
void NaniteEyes::shift(ID3D12GraphicsCommandList* list, Shader how, const float* by, uint32_t state) {
    Now n = {stride_, uint32_t((std::min)(scene_->GetDesc().Width / 16, UINT64(0xFFFFFFFF))), 0, 0, {}};
    if (by) std::copy(by, by + 3, n.by);
    const auto table = scene_->GetGPUVirtualAddress();
    list->SetComputeRoot32BitConstants(kNow, sizeof n / 4, &n, 0);
    list->SetComputeRootShaderResourceView(kTable, table);
    list->SetPipelineState(pipelines_[how].Get());
    list->Dispatch(1, 1, 1);
    wait_for(list, memory_.Get());
    turn_over(list, scene_, state, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    list->SetComputeRootUnorderedAccessView(kPlaces, table);
    list->SetPipelineState(pipelines_[write_places].Get());
    list->Dispatch(1, 1, 1);
    turn_over(list, scene_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, state);
    wait_for(list, memory_.Get());
    ++shifts_;
}

void NaniteEyes::put_back(ID3D12GraphicsCommandList* list, const Work& work, Binder& binder) {
    binder.lay(work.layout);
    list->SetComputeRootSignature(reinterpret_cast<ID3D12RootSignature*>(uintptr_t(work.layout)));
    for (uint32_t i = 0; i < Work::kMost; ++i) {
        const Work::Param& p = work.params[i];
        const auto at = p.kind >= Work::constants && p.kind <= Work::written && p.buffer
                            ? p.buffer->GetGPUVirtualAddress() + p.offset : 0;
        if (p.kind == Work::table) binder.bind(work.layout, i, p.value);
        else if (p.kind == Work::constants) list->SetComputeRootConstantBufferView(i, at);
        else if (p.kind == Work::read) list->SetComputeRootShaderResourceView(i, at);
        else if (p.kind == Work::written) list->SetComputeRootUnorderedAccessView(i, at);
        else if (p.kind == Work::words) list->SetComputeRoot32BitConstants(i, p.count, p.word, 0);
    }
    list->SetPipelineState(reinterpret_cast<ID3D12PipelineState*>(uintptr_t(work.pipeline)));
}

void NaniteEyes::before(ID3D12GraphicsCommandList* list, Work& work, Binder& binder, WeaponEyes& eyes) {
    const NaniteStep step = work.step;
    if (step == NaniteStep::none) return;
    const bool direct = list->GetType() == D3D12_COMMAND_LIST_TYPE_DIRECT;
    const uint32_t now = picture_.load(std::memory_order_relaxed);
    const bool cull = step == NaniteStep::cull || step == NaniteStep::cull_behind;
    if (cull) (direct ? here_at_ : beside_at_).store(now, std::memory_order_relaxed);
    if (!direct || (!cull && !busy_.load(std::memory_order_relaxed)) || !work.layout) return;

    float by[3] = {};
    if (step == NaniteStep::shade) {
        // Whose picture it lights: the constants of the view say it.
        const auto its = [&](const Work::Param& p) { return p.kind == Work::constants && p.buffer; };
        bool known = false;
        for (const Work::Param& p : work.params)
            known = known || (work.view && its(p) && p.buffer == work.view && p.offset == work.view_at);
        if (known && work.put) return;
        EyeStand eye;
        for (const Work::Param& p : work.params) {
            if (!its(p) || (known && (p.buffer != work.view || p.offset != work.view_at)) ||
                !eyes.eye_of(work.seen, p.buffer, p.offset, eye))
                continue;
            work.view = p.buffer, work.view_at = p.offset;
            known = true;
            break;
        }
        if (!known) return;
        const std::lock_guard lock(mutex_);
        for (int i = 0; i < 3; ++i) by[i] = float(eye.aside[i] * (1.0 - double(share_)));
    }

    const std::lock_guard lock(mutex_);
    if (work.odd) {
        ++odd_;
        return;
    }
    const uint32_t state = told_state_.load(std::memory_order_relaxed);
    if (!cull) {
        if (work.put && std::equal(by, by + 3, work.by)) return;
        if (!opened_ || !can_shift(now)) return;
        const auto block = told({});
        if (!block) return;
        list->SetComputeRootSignature(signature_.Get());
        list->SetComputeRootConstantBufferView(kTold, block);
        list->SetComputeRootUnorderedAccessView(kMemory, memory_->GetGPUVirtualAddress());
        shift(list, choose_told, by, state);
        put_back(list, work, binder);
        work.put = true;
        std::copy(by, by + 3, work.by);
        return;
    }

    ++culls_;
    const uint32_t which = culls_now_++;
    const auto known = layouts_.find(work.layout);
    if (known == layouts_.end() || !scene_of(work, known->second, eyes)) {
        ++odd_;
        return;
    }
    if (!open()) return;
    std::vector<EyeStand> stands = eye_stands().kept();
    const bool looks = std::find(std::begin(next_), std::end(next_), which) != std::end(next_);
    const bool shifts = can_shift(now);
    if (!looks && !shifts) return;
    const auto block = told(stands);
    if (!block) return;
    binder.bind(uint64_t(uintptr_t(signature_.Get())), kTheirs, work.params[known->second.resources].value);
    list->SetComputeRootConstantBufferView(kTold, block);
    list->SetComputeRootUnorderedAccessView(kMemory, memory_->GetGPUVirtualAddress());
    const bool behind = step == NaniteStep::cull_behind;
    if (looks) look(list, behind, which, std::move(stands));
    if (shifts) shift(list, behind ? choose_behind : choose_after, nullptr, state);
    put_back(list, work, binder);
    work.put = false;
}

// What the card found, some pictures ago.
void NaniteEyes::read(const Find& f, const uint8_t* at) {
    float head[kHead][4];
    uint32_t tail[kHead];
    std::memcpy(head, at, sizeof head);
    for (uint32_t i = 0; i < kHead; ++i) std::memcpy(&tail[i], at + i * 16 + 12, 4);
    const uint32_t same = word(at + 5 * 16), other = word(at + 5 * 16 + 4), now = picture_.load(std::memory_order_relaxed);
    if (tail[3]) rows_ = tail[3];
    const auto buffer = buffers_.find(f.guess);
    if (f.guess && buffer != buffers_.end()) {
        if (other) {
            buffer->second.no = now;
            ++tried_;
            if (scene_ == f.guess) scene_ = nullptr, scene_id_ = 0, told_state_ = 0;
        } else if (same >= 8 && !scene_) {
            scene_ = f.guess;
            told_state_ = tried_ = 0;
            scene_id_ = uint64_t(uintptr_t(scene_));
        }
    }
    // Whose picture it was: an eye's, or not one of those.
    const EyeStand* eye = nullptr;
    double nearest = 0;
    for (const EyeStand& s : f.stands) {
        double off = 0;
        for (int i = 0; i < 3; ++i) off = (std::max)(off, std::fabs(double(head[3][i]) + double(head[4][i]) + s.at[i]));
        if (off < 0.002 * s.metre && (!eye || off < nearest)) eye = &s, nearest = off;
    }
    const uint32_t bit = 1u << (f.which & 31);
    if (!eye) {
        others_ |= bit;
        return;
    }
    others_ &= ~bit;
    ++own_views_;
    HeldPieces::Eyes eyes = {};
    // Across the picture is to the right, but for what its horizon leans it ahead.
    float *const right = eyes.right, *const ahead = eyes.forward;
    const auto unit = [](float* v) {
        const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        for (int i = 0; i < 3; ++i) v[i] /= l;
        return l > 0 && std::isfinite(l);
    };
    std::copy(head[1], head[1] + 3, ahead);
    bool straight = unit(ahead);
    const float leans = head[0][0] * ahead[0] + head[0][1] * ahead[1] + head[0][2] * ahead[2];
    for (int i = 0; i < 3; ++i) right[i] = head[0][i] - leans * ahead[i];
    straight = unit(right) && straight;
    double side = 0;
    for (int i = 0; i < 3; ++i) {
        eyes.middle[i] = eye->at[i] - eye->aside[i];
        eyes.up[i] = ahead[(i + 1) % 3] * right[(i + 2) % 3] - ahead[(i + 2) % 3] * right[(i + 1) % 3];
        side += eye->aside[i] * double(right[i]);
    }
    eyes.metre = eye->metre;
    // An eye stands to the side of where it looks, within fourteen degrees. If not, that was
    // not where it looks.
    if (!straight || std::fabs(side) < 0.97 * length(eye->aside)) {
        ++crooked_;
        return;
    }
    eye_at_[side > 0] = now;
    fits_ += tail[1], misfits_ += tail[2], close_ = tail[0], close_too_ = tail[4], metre_ = eyes.metre;
    // The tables are not laid out as they are known here: nothing in them means anything. That is
    // judged on all of them. A part may hold little else than grass, whose blades go by other numbers.
    part_fits_[f.part] = tail[1], part_misfits_[f.part] = tail[2];
    uint64_t fit = 0, unfit = 0;
    for (uint32_t i = 0; i < kLaps; ++i) fit += part_fits_[i], unfit += part_misfits_[i];
    if (unfit > 4 * fit) return;
    if (tail[0] > kNamed || tail[4] > kFound - kNamed) ++full_;
    const auto saw = [&](uint32_t first, uint32_t count) {
        for (uint32_t i = first; i < first + count; ++i) {
            const uint8_t* const its = at + size_t(kHead + 2 * i) * 16;
            float from[3];
            std::memcpy(from, its + 16, sizeof from);
            for (int k = 0; k < 3; ++k) from[k] += float(eye->aside[k]);
            held_.saw(eyes, word(its), word(its + 4), from, f.picture, first == 0,
                      uint64_t(word(its + 12)) << 32 | word(its + 8));
        }
    };
    saw(0, (std::min)(tail[0], kNamed));
    saw(kNamed, (std::min)(tail[4], kFound - kNamed));
}

void NaniteEyes::end() {
    std::vector<ComPtr<ID3D12Resource>> gone;
    const std::lock_guard lock(mutex_);
    for (Find& f : finds_)
        if (f.kept) gone.push_back(std::move(f.kept));
    failed_ = true;
    opened_ = false;
}

void NaniteEyes::presented(float share) {
    const uint32_t now = picture_.load(std::memory_order_relaxed);
    // Let go last, and not under the lock: with it a buffer may end, which is told here.
    std::vector<ComPtr<ID3D12Resource>> gone;
    const std::lock_guard lock(mutex_);
    share_ = share;
    for (uint32_t i = 0; i < kFinds && opened_; ++i) {
        Find& f = finds_[i];
        if (!f.serial) continue;
        const uint8_t* const at = back_at_ + size_t(i) * kFindBytes;
        const bool done = word(at + kFindBytes - 4) == f.serial;
        if (!done && now - f.picture <= 240) continue;
        if (done) read(f, at);
        else ++lost_;
        f.serial = 0;
        if (f.kept) gone.push_back(std::move(f.kept));
        f.stands.clear();
    }
    held_.turn(now, kLaps + 16);
    if (culls_now_) culls_last_ = culls_now_;
    culls_now_ = 0;
    // The culls of the next picture that are looked at: those of an eye in turn, and now
    // and then the others again.
    for (uint32_t& next : next_) {
        next = turn_ % (std::max)(culls_last_, 1u);
        for (uint32_t i = 0; i < culls_last_ && others_ >> (next & 31) & 1 && now % 60; ++i)
            next = (next + 1) % culls_last_;
        turn_ = next + 1;
    }
    searching_.store(rows_ && !scene_ && tried_ < kTries, std::memory_order_relaxed);
    pieces_.store(held_.held(), std::memory_order_relaxed);
    busy_.store(held_.busy(), std::memory_order_relaxed);
    const uint32_t beside = beside_at_.load(std::memory_order_relaxed), here = here_at_.load(std::memory_order_relaxed);
    beside_.store(beside && now - beside < kRecent && (!here || now - here > kRecent), std::memory_order_relaxed);
    picture_.store(now + 1, std::memory_order_relaxed);
}

std::string NaniteEyes::report() {
    const std::lock_guard lock(mutex_);
    if (beside_) return "  pieces drawn by Nanite: found by the card BESIDE the drawing (the game's \"Async compute\"): left alone\n";
    if (!culls_) return {};
    char line[600];
    const uint32_t now = picture_.load(std::memory_order_relaxed);
    const auto lately = [&](uint32_t at) { return at && now - at < kRecent; };
    std::snprintf(line, sizeof line,
                  "  pieces drawn by Nanite: %d held by the player, moved aside for each eye %u times\n"
                  "    %u culls, %u in the last picture, %u not understood; %u looks, %u of them at an eye (left %s, right %s), "
                  "%u crooked, %u lost; %llu pieces fit, %llu go by another number, %u and %u close to the eye, %zu followed%s\n"
                  "    the table: %s, %u rows, %u apart, state 0x%X, %u others tried; no room %u times%s\n",
                  held_.held(), shifts_, culls_, culls_last_, odd_, looks_, own_views_, lately(eye_at_[0]) ? "yes" : "NO",
                  lately(eye_at_[1]) ? "yes" : "NO", crooked_, lost_, static_cast<unsigned long long>(fits_),
                  static_cast<unsigned long long>(misfits_), close_, close_too_, held_.near_by(),
                  full_ ? ", TOO MANY at times" : "", scene_ ? "found" : "NOT FOUND", rows_, stride_, told_state_.load(),
                  tried_, no_room_, failed_ ? "; NOT POSSIBLE on this card" : "");
    std::string all = line;
    const auto known = held_.known();
    for (size_t i = 0; i < known.size() && i < 24; ++i) {
        const auto& k = known[i];
        std::snprintf(line, sizeof line, "    piece %u of %u%s: %.2f m forward, %.2f right, %.2f up; %s, %u times with the player, %u not\n",
                      k.id, k.primitive, k.named ? "" : ", by another number", double(k.view[2] / metre_), double(k.view[0] / metre_),
                      double(k.view[1] / metre_), k.held ? "HELD" : "left", unsigned(k.proofs), unsigned(k.misses));
        all += line;
    }
    return all;
}

std::string NaniteEyes::news() {
    if (beside() && !std::exchange(said_beside_, true))
        return "SyPlay3D: this game has its finest pieces found beside the drawing: what the player holds cannot be "
               "brought together there. Its graphics option \"Async compute\", turned off, cures it";
    if (pieces() && !std::exchange(said_held_, true))
        return "SyPlay3D: of what the player holds, Nanite draws " + std::to_string(pieces()) + " pieces: known";
    return {};
}

}  // namespace sj3d
