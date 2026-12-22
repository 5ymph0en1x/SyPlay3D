#include "bridge/producer_base.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace sj3d {
namespace {

bool alive(HANDLE process) {
    return process && WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
}

void close_handle(HANDLE& h) {
    if (h) CloseHandle(h);
    h = nullptr;
}

}  // namespace

void ProducerBase::Handles::close() {
    for (int i = 0; i < kSlots; ++i) {
        close_handle(color[i]);
        close_handle(depth[i]);
        close_handle(extra[i]);
    }
    close_handle(written);
    close_handle(read);
}

DXGI_FORMAT ProducerBase::shareable(DXGI_FORMAT format) {
    switch (format) {
        case DXGI_FORMAT_R8G8B8A8_TYPELESS:
        case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
            return DXGI_FORMAT_R8G8B8A8_UNORM;
        case DXGI_FORMAT_B8G8R8A8_TYPELESS:
        case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
            return DXGI_FORMAT_B8G8R8A8_UNORM;
        case DXGI_FORMAT_R10G10B10A2_TYPELESS:
        case DXGI_FORMAT_R10G10B10A2_UNORM:
            return DXGI_FORMAT_R10G10B10A2_UNORM;
        case DXGI_FORMAT_R16G16B16A16_TYPELESS:
        case DXGI_FORMAT_R16G16B16A16_FLOAT:
            return DXGI_FORMAT_R16G16B16A16_FLOAT;
        default:
            return DXGI_FORMAT_UNKNOWN;
    }
}

bool ProducerBase::fail(const char* what, HRESULT hr) {
    char text[160];
    std::snprintf(text, sizeof text, "%s failed (0x%08lX)", what,
                  static_cast<unsigned long>(hr));
    error_ = text;
    return false;
}

bool ProducerBase::open_memory(const LUID& adapter, const std::wstring& name,
                               std::string& err) {
    const auto give_up = [&](const char* what, HRESULT hr) {
        fail(what, hr);
        err = error_;
        close_memory();
        return false;
    };
    mapping_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                  sizeof(BridgeShared),
                                  bridge_mapping_name(name).c_str());
    const bool existed = GetLastError() == ERROR_ALREADY_EXISTS;
    if (mapping_)
        shared_ = static_cast<BridgeShared*>(MapViewOfFile(
            mapping_, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(BridgeShared)));
    if (!shared_)
        return give_up("the shared memory", HRESULT_FROM_WIN32(GetLastError()));

    const DWORD self = GetCurrentProcessId();
    if (existed && shared_->magic == kBridgeMagic && shared_->producer_pid != 0 &&
        shared_->producer_pid != self) {
        // The memory outlives a dead game as long as the engine holds it.
        HANDLE other = OpenProcess(SYNCHRONIZE, FALSE, shared_->producer_pid);
        const bool taken = alive(other);
        close_handle(other);
        if (taken) {
            UnmapViewOfFile(shared_);
            shared_ = nullptr;
            return give_up("another game already feeds the engine",
                           HRESULT_FROM_WIN32(ERROR_BUSY));
        }
    }
    // Generations go on counting over the previous game's: an engine that
    // stayed connected must see that its textures are gone.
    generation_ = existed ? uint32_t(shared_->generation) | 1u : 1u;
    shared_->adapter = adapter;
    shared_->producer_pid = self;
    shared_->stats = {};
    static volatile LONG64 opened = 0;
    id_ = (LONG64(self) << 32) | (InterlockedIncrement64(&opened) & 0xFFFFFFFF);
    InterlockedExchange64(&shared_->producer, id_);
    shared_->version = kBridgeVersion;
    InterlockedExchange(&shared_->generation, LONG(generation_));
    seen_engines_ = 0;
    settled_at_ = 0;
    shared_->width = shared_->height = 0;
    announce();
    shared_->magic = kBridgeMagic;
    return true;
}

void ProducerBase::close_memory() {
    close_handle(consumer_process_);
    if (shared_) {
        if (ours()) shared_->producer_pid = 0;
        UnmapViewOfFile(shared_);
        shared_ = nullptr;
    }
    id_ = 0;
    close_handle(mapping_);
}

bool ProducerBase::ours() const {
    return shared_ && InterlockedCompareExchange64(&shared_->producer, 0, 0) == id_;
}

// True when an engine is there to take pictures. A newly connected engine
// cannot know which slot the previous one held: it gets a new set.
bool ProducerBase::engine_present() {
    if (!ours()) {
        // Another capture of this game speaks to the engine now.
        close_handle(consumer_process_);
        drop_textures();
        return false;
    }
    const LONG64 engine = read_word(shared_->engine);
    if (engine_count(engine) != seen_engines_) {
        seen_engines_ = engine_count(engine);
        close_handle(consumer_process_);
        drop_textures();
        settled_at_ = 0;
        if (engine_pid(engine))
            consumer_process_ = OpenProcess(SYNCHRONIZE, FALSE, engine_pid(engine));
    }
    if (!consumer_process_) return false;
    if (engine_pid(engine) != 0 && alive(consumer_process_)) return true;
    // The engine left: give its memory back to the game.
    close_handle(consumer_process_);
    drop_textures();
    return false;
}

// Empty slots under a new, even generation: the description is complete.
void ProducerBase::announce() {
    ++generation_;
    for (SlotState& slot : shared_->slot) {
        InterlockedExchange64(&slot.released, pack_released(generation_, 0));
        InterlockedExchange64(&slot.word, pack({0, Owner::Nobody, generation_}));
    }
    written_value_ = 0;
    InterlockedExchange(&shared_->generation, LONG(generation_));
}

// The oldest slot we may write over, now ours; -1 when there is none. Two sorts
// of pictures are never written over, so that the engine always has one to take
// however late the card is: those the card has not finished, and the newest of
// those it has.
int ProducerBase::take_slot(uint64_t read, uint64_t finished) {
    for (int attempt = 0; attempt < kSlots; ++attempt) {
        uint64_t newest_finished = 0;
        for (SlotState& slot : shared_->slot) {
            const uint64_t written = peek(slot).written;
            if (written <= finished && written > newest_finished)
                newest_finished = written;
        }
        int oldest = -1;
        SlotWord oldest_word = {};
        for (int i = 0; i < kSlots; ++i) {
            const SlotWord word = peek(shared_->slot[i]);
            if (word.owner != Owner::Nobody ||
                !is_free(read_word(shared_->slot[i].released), generation_, read))
                continue;
            if (word.written > finished || (word.written && word.written == newest_finished))
                continue;
            if (oldest < 0 || word.written < oldest_word.written) {
                oldest = i;
                oldest_word = word;
            }
        }
        if (oldest < 0) return -1;
        // The engine may take it under our nose: then look again. It may even
        // have taken it AND handed it back, which leaves the same word: only now
        // that the slot is ours does `released` stand still.
        SlotState& slot = shared_->slot[oldest];
        const SlotWord ours{oldest_word.written, Owner::Game, generation_};
        if (!swap_owner(slot, oldest_word, ours)) continue;
        if (is_free(read_word(slot.released), generation_, read)) return oldest;
        swap_owner(slot, ours, oldest_word);
    }
    return -1;
}

bool ProducerBase::wanted() { return shared_ && engine_present(); }

bool ProducerBase::diary_asked() const {
    return shared_ && shared_->diary_asked != shared_->diary_ready;
}

void ProducerBase::write_diary(const std::string& text) {
    if (!shared_) return;
    const LONG asked = InterlockedCompareExchange(&shared_->diary_asked, 0, 0);
    const uint32_t size = uint32_t((std::min)(text.size(), size_t(kDiaryBytes)));
    std::memcpy(shared_->diary, text.data(), size);
    shared_->diary_size = size;
    InterlockedExchange(&shared_->diary_ready, asked);
}

void ProducerBase::tell(const CaptureStats& stats) {
    if (!ours()) return;
    CaptureStats& told = shared_->stats;
    const CaptureStats before = told;
    told = stats;
    if (before.worst_us > stats.worst_us) {
        told.worst_us = before.worst_us;
        told.worst_copy_us = before.worst_copy_us;
    }
}

void ProducerBase::give_back(int index) {
    SlotState& slot = shared_->slot[index];
    const SlotWord word = peek(slot);
    swap_owner(slot, word, {word.written, Owner::Nobody, word.generation});
}

bool ProducerBase::may_rebuild() {
    // A dozen textures to make, on the game's own thread. A game that hesitates
    // between two sizes, or a card without memory left, must not pay for it at
    // every picture.
    const uint64_t now = GetTickCount64();
    if (settled_at_ && now - settled_at_ < kRebuildPauseMs) return false;
    settled_at_ = now;
    return true;
}

void ProducerBase::describe(const Shape& shape, const Handles& handles) {
    // The consumer reads the description, opens everything, then checks that
    // the generation has not moved: odd while we describe, even after.
    ++generation_;
    InterlockedExchange(&shared_->generation, LONG(generation_));
    shared_->width = shape.width;
    shared_->height = shape.height;
    shared_->depth_width = shape.depth_width;
    shared_->depth_height = shape.depth_height;
    shared_->color_format = uint32_t(shape.format);
    for (int i = 0; i < kSlots; ++i) {
        shared_->color_handle[i] = uint64_t(uintptr_t(handles.color[i]));
        shared_->depth_handle[i] = uint64_t(uintptr_t(handles.depth[i]));
        shared_->extra_handle[i] = uint64_t(uintptr_t(handles.extra[i]));
    }
    shared_->written_fence = uint64_t(uintptr_t(handles.written));
    shared_->read_fence = uint64_t(uintptr_t(handles.read));
    announce();
}

void ProducerBase::hand_over(int index, uint64_t value, const FrameInfo& info, bool flat,
                             Extra extra) {
    SlotState& slot = shared_->slot[index];
    InterlockedExchange64(&slot.released, pack_released(generation_, 0));
    slot.frame_id = info.frame_id;
    slot.qpc = info.qpc;
    slot.reversed_depth = info.reversed_depth ? 1 : 0;
    slot.flat = flat && info.relayed ? kRelayedColour :
        depth_status(flat,info.excluded_region,info.double_exclusion);
    slot.own_from = info.own_from;
    slot.own_to = info.own_to;
    slot.extra = uint32_t(extra);
    slot.color_space = uint32_t(info.color_space);
    InterlockedExchange64(&slot.word, pack({value, Owner::Nobody, generation_}));
}

}  // namespace sj3d
