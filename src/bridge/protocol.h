// The shared memory between a game (producer) and the engine (consumer).
//
// A ring of slots, each a colour and a depth texture living on the GPU. The
// engine reads the newest picture that is FINISHED: a demanding game runs its
// processor several pictures ahead of its graphics card, so the newest picture
// published is usually not finished, and may never be at the moment one looks.
// (An engine that reads regional depths may take a slightly older one instead,
// see BridgeConsumer::kVerifiedAgeMs.)
// The game writes over the oldest picture, but never over one the engine reads,
// one the card has not finished, or the newest finished one: when nothing else
// is left, it skips the picture. Neither side ever waits for the other.
//
// Who owns a slot is one 64-bit word, changed only by compare-and-swap: from
// the low bits, the picture's number in the `written` fence (46), the owner
// (2), and the generation of the textures (16), which makes every change fail
// once the textures have been replaced.
#pragma once

#include <windows.h>

#include <cstdint>
#include <cstddef>
#include <string>

#include "core/color_space.h"

namespace sj3d {

constexpr uint32_t kBridgeMagic = 0x44334A53;   // "SJ3D"
constexpr uint32_t kBridgeVersion = 9;
// One being read, three the card has not finished (what DXGI lets a game queue),
// one finished, one being written.
constexpr int kSlots = 6;
constexpr uint32_t kDiaryBytes = 256 * 1024;

struct FrameInfo {
    uint64_t frame_id = 0;
    int64_t qpc = 0;               // when the game presented the picture
    bool reversed_depth = false;
    // The depth range that things held against the camera have for themselves, in
    // the depth's own values; equal = none.
    float own_from = 0.0f, own_to = 0.0f;
    bool flat = false;             // no scene in it (menu, film): no depth came
    ColorSpace color_space = ColorSpace::Sdr;
    uint32_t excluded_region = 0; // current 4x3 mask only
    bool double_exclusion = false; // only the separate checked encoding may set this
    bool relayed = false;          // current colour supplied during a sensor hold
};

// What comes with a picture to tell its interface from its scene.
enum class Extra : uint32_t {
    None,
    Clean,                         // the same picture before its interface
    Layer,                         // the interface alone: its colour, its opacity
    Over,                          // the same, and the picture comes without it
};
// Read by a shader into a picture of its own, not copied as it is.
inline bool is_layer(Extra kind) { return kind == Extra::Layer || kind == Extra::Over; }

struct SlotState {
    alignas(8) volatile LONG64 word;   // see SlotWord
    volatile LONG64 released;      // pack_released(): the `read` value that frees it
    uint64_t frame_id;
    int64_t qpc;
    uint32_t reversed_depth;
    uint32_t flat;
    float own_from, own_to;
    uint32_t extra;                // an Extra
    uint32_t color_space;
};

// What the capture has done and what it cost the game, since it opened.
struct CaptureStats {
    uint32_t sent = 0, busy = 0, settling = 0, failed = 0;
    uint32_t flat = 0;             // sent without a scene
    uint32_t apart = 0;            // sent with their interface apart
    uint32_t slow = 0;             // cost the game more than 4 ms
    uint32_t repeated = 0;         // shown without a draw: generated, or the same again
    float mean_ms = 0;             // of late
    uint32_t worst_us = 0;         // since it was last read ...
    uint32_t worst_copy_us = 0;    // ... and the depth's copy in it
};

struct BridgeShared {
    uint32_t magic, version;       // first in every version
    uint32_t producer_pid;
    // Previously unused alignment word in v9. Opt-in belongs to exactly
    // one engine generation. An old consumer reads any masked slot as flat.
    volatile LONG regional_engine;
    // Which of the game's captures feeds the bridge: a game may make a new device
    // before it lets the old one go. The last one to open wins.
    volatile LONG64 producer;
    LUID adapter;
    // The engine in charge: its process (low half, 0 = it has left) and how many
    // engines have connected so far (high half). The last one to connect wins; one
    // word, so that an engine leaving can never take away the next one's place.
    alignas(8) volatile LONG64 engine;
    uint32_t width, height;
    uint32_t depth_width, depth_height;
    uint32_t color_format;
    // v9 padding. Only the requesting engine generation owns presentation
    // during gaps. The sensor still owns proof of every depth measurement.
    volatile LONG inertia_engine;
    // Handles valid in the producer's process; the consumer duplicates them.
    uint64_t color_handle[kSlots], depth_handle[kSlots];
    uint64_t extra_handle[kSlots];  // 0 = this game's interface is not told apart
    uint64_t written_fence, read_fence;
    // Of the textures described above. Odd while they are being replaced.
    volatile LONG generation;
    SlotState slot[kSlots];
    // How the game made one picture, in words, for whoever tunes the capture: the
    // engine raises `diary_asked`, the game writes the text, then the same number
    // in `diary_ready`.
    volatile LONG diary_asked, diary_ready;
    CaptureStats stats;            // numbers to look at: torn ones do no harm
    uint32_t diary_size;
    char diary[kDiaryBytes];
};

static_assert(offsetof(BridgeShared,producer)==16 && sizeof(SlotState)==56);
static_assert(offsetof(BridgeShared,inertia_engine)==60 && offsetof(BridgeShared,color_handle)==64 &&
              offsetof(BridgeShared,slot)==232);
// Always flat to v9 readers, including readers of either mask encoding.
inline constexpr uint32_t kRelayedColour=0x524c5901u;
inline bool single_region(uint32_t mask) {
    return mask && mask<=0xfff && !(mask&(mask-1));
}
inline bool two_regions(uint32_t mask) {
    return mask && mask<=0xfff && single_region(mask&(mask-1));
}
// Only 0 means unconditionally valid. All other encodings fail closed
// unless an opted-in reader verifies the marker, mask and its complement.
inline uint32_t depth_status(bool flat,uint32_t mask,bool two=false) {
    if(flat)return 1;
    // The slot layout stays unchanged. An older reader sees flat.
    if(two)return two_regions(mask)?0x6a000000u | ((mask^0xfffu)<<12) | mask:1;
    if(mask && !single_region(mask))return 1;
    return mask ? 0xb7000000u | ((mask^0xfffu)<<12) | mask : 0;
}
inline uint32_t excluded_tile(uint32_t status,bool opted_in,bool allow_two=false) {
    const auto mask=status&0xfffu;
    if(opted_in && allow_two && two_regions(mask) && status==depth_status(false,mask,true))
        return mask;
    return opted_in && single_region(mask) && status==depth_status(false,mask) ? mask : 0;
}

enum class Owner : uint32_t { Nobody, Game, Engine };

struct SlotWord {
    uint64_t written;              // `written` fence value that finishes it, 0 = empty
    Owner owner;
    uint32_t generation;
};

inline LONG64 pack(const SlotWord& w) {
    return LONG64((uint64_t(w.generation & 0xFFFF) << 48) |
                  (uint64_t(w.owner) << 46) | (w.written & ((1ull << 46) - 1)));
}

inline SlotWord unpack(LONG64 word) {
    const uint64_t v = uint64_t(word);
    return {v & ((1ull << 46) - 1), Owner((v >> 46) & 3), uint32_t(v >> 48)};
}

inline LONG64 read_word(volatile LONG64& word) {
    return InterlockedCompareExchange64(&word, 0, 0);
}

inline SlotWord peek(SlotState& slot) { return unpack(read_word(slot.word)); }

// A value of the `read` fence means nothing to the next generation's fence: it
// carries its own, and any other counts as "free".
inline LONG64 pack_released(uint32_t generation, uint64_t value) {
    return pack({value, Owner::Nobody, generation});
}
inline bool is_free(LONG64 released, uint32_t generation, uint64_t read) {
    const SlotWord r = unpack(released);
    return r.generation != (generation & 0xFFFF) || r.written <= read;
}

inline uint32_t engine_pid(LONG64 engine) { return uint32_t(uint64_t(engine)); }
inline uint32_t engine_count(LONG64 engine) { return uint32_t(uint64_t(engine) >> 32); }
inline LONG64 pack_engine(uint32_t count, uint32_t pid) {
    return LONG64((uint64_t(count) << 32) | pid);
}

inline bool swap_owner(SlotState& slot, const SlotWord& from, const SlotWord& to) {
    return InterlockedCompareExchange64(&slot.word, pack(to), pack(from)) == pack(from);
}

inline std::wstring bridge_mapping_name(const std::wstring& name) {
    return L"Local\\SyLCJeux3D." + name;
}

constexpr wchar_t kDefaultBridge[] = L"main";

}  // namespace sj3d
