#include "bridge/consumer.h"

#include <algorithm>
#include <cstdio>

namespace sj3d {
namespace {

void close_handle(HANDLE& h) {
    if (h) CloseHandle(h);
    h = nullptr;
}

double now_ms() {
    LARGE_INTEGER t, f;
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&f);
    return double(t.QuadPart) * 1000.0 / double(f.QuadPart);
}

// The whole memory, whatever its size: only `magic` and `version` may be read
// before the version is known.
BridgeShared* map_bridge(const std::wstring& name, HANDLE& mapping) {
    mapping = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE,
                               bridge_mapping_name(name).c_str());
    if (!mapping) return nullptr;
    auto* shared = static_cast<BridgeShared*>(
        MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, 0));
    if (!shared) close_handle(mapping);
    return shared;
}

}  // namespace

BridgeConsumer::~BridgeConsumer() { disconnect(); }

BridgeConsumer::Game BridgeConsumer::find_game(const std::wstring& name, LUID& adapter) {
    HANDLE mapping = nullptr;
    BridgeShared* shared = map_bridge(name, mapping);
    if (!shared) return Game::None;
    Game game = Game::None;
    if (shared->magic == kBridgeMagic) {
        if (shared->version != kBridgeVersion) {
            game = Game::OtherVersion;
        } else if (shared->producer_pid != 0) {
            game = Game::There;
            adapter = shared->adapter;
        }
    }
    UnmapViewOfFile(shared);
    close_handle(mapping);
    return game;
}

bool BridgeConsumer::connect(ID3D11Device5* device, const std::wstring& name,
                             std::string& err) {
    disconnect();
    const auto give_up = [&](const char* why) {
        err = error_ = why;
        disconnect();
        return false;
    };
    shared_ = map_bridge(name, mapping_);
    if (!shared_ || shared_->magic != kBridgeMagic) return give_up("no game is connected");
    if (shared_->version != kBridgeVersion) {
        // Nothing of it may be touched: its layout is another.
        UnmapViewOfFile(shared_);
        shared_ = nullptr;
        return give_up("the capture in the game's folder is of another version: "
                       "install it again");
    }
    if (shared_->producer_pid == 0) return give_up("no game is connected");
    producer_ = OpenProcess(PROCESS_DUP_HANDLE | SYNCHRONIZE, FALSE,
                            shared_->producer_pid);
    if (!producer_) return give_up("the game's process cannot be opened");
    if (!producer_alive()) return give_up("the game has closed");
    event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!event_) return give_up("CreateEvent");
    device_ = device;
    LONG64 before = read_word(shared_->engine);
    for (;;) {
        engine_ = pack_engine(engine_count(before) + 1, GetCurrentProcessId());
        const LONG64 seen =
            InterlockedCompareExchange64(&shared_->engine, engine_, before);
        if (seen == before) return true;
        before = seen;
    }
}

void BridgeConsumer::regional_depth(bool enable) {
    regional_=enable && in_charge();
    if(!shared_ || !engine_)return;
    if(regional_)InterlockedExchange(&shared_->regional_engine,LONG(engine_generation()));
    else InterlockedCompareExchange(&shared_->regional_engine,0,LONG(engine_generation()));
}

void BridgeConsumer::inertia(bool enable) {
    if (enable==inertia_) return;
    inertia_=enable && in_charge();
    if (!shared_ || !engine_) return;
    if (inertia_) InterlockedExchange(&shared_->inertia_engine,LONG(engine_generation()));
    else InterlockedCompareExchange(&shared_->inertia_engine,0,LONG(engine_generation()));
}

void BridgeConsumer::disconnect() {
    if(inertia_)inertia(false);
    if(regional_)regional_depth(false);
    drop_textures();
    if (shared_) {
        // Only if the place is still ours.
        if (engine_)
            InterlockedCompareExchange64(&shared_->engine,
                                         pack_engine(engine_count(engine_), 0), engine_);
        UnmapViewOfFile(shared_);
        shared_ = nullptr;
    }
    close_handle(mapping_);
    close_handle(producer_);
    close_handle(event_);
    device_.Reset();
    engine_ = 0;
    diary_ = 0;
    refused_ = 0;
}

bool BridgeConsumer::producer_alive() const {
    return producer_ && WaitForSingleObject(producer_, 0) == WAIT_TIMEOUT &&
           shared_ && shared_->producer_pid != 0;
}

bool BridgeConsumer::in_charge() const {
    return shared_ && read_word(shared_->engine) == engine_;
}

void BridgeConsumer::ask_diary() {
    if (shared_) diary_ = InterlockedIncrement(&shared_->diary_asked);
}

bool BridgeConsumer::read_diary(std::string& text) const {
    if (!shared_ || !diary_ ||
        InterlockedCompareExchange(&shared_->diary_ready, 0, 0) != diary_)
        return false;
    text.assign(shared_->diary, (std::min)(shared_->diary_size, kDiaryBytes));
    return true;
}

CaptureStats BridgeConsumer::take_stats() {
    if (!shared_) return {};
    const CaptureStats stats = shared_->stats;
    shared_->stats.worst_us = shared_->stats.worst_copy_us = 0;
    return stats;
}

std::string BridgeConsumer::game_name() const {
    if (!shared_) return "";
    HANDLE game = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, shared_->producer_pid);
    if (!game) return "";
    char path[MAX_PATH] = "";
    DWORD size = MAX_PATH;
    const bool known = QueryFullProcessImageNameA(game, 0, path, &size) != FALSE;
    CloseHandle(game);
    const std::string name = known ? path : "";
    return name.substr(name.find_last_of('\\') + 1);
}

void BridgeConsumer::drop_textures() {
    for (int i = 0; i < kSlots; ++i) {
        color_[i].Reset();
        depth_[i].Reset();
        extra_[i].Reset();
    }
    written_fence_.Reset();
    read_fence_.Reset();
    generation_ = 0;
    held_ = -1;
    last_ = read_value_ = 0;
    last_live_ = false;
}

// Our slot goes back to the game, once our card is done reading it.
void BridgeConsumer::hand_back(ID3D11DeviceContext4* ctx) {
    if (held_ < 0) return;
    SlotState& slot = shared_->slot[held_];
    ctx->Signal(read_fence_.Get(), ++read_value_);
    ctx->Flush();
    const SlotWord word = peek(slot);
    if (word.owner == Owner::Engine && word.generation == (generation_ & 0xFFFF)) {
        InterlockedExchange64(&slot.released, pack_released(generation_, read_value_));
        swap_owner(slot, word, {word.written, Owner::Nobody, generation_});
    }
    held_ = -1;
}

bool BridgeConsumer::open_textures(uint32_t generation) {
    drop_textures();
    width_ = shared_->width;
    height_ = shared_->height;
    depth_width_ = shared_->depth_width;
    depth_height_ = shared_->depth_height;
    if (width_ == 0 || height_ == 0) return false;   // nothing published yet

    const auto borrow = [&](uint64_t remote) {
        HANDLE local = nullptr;
        DuplicateHandle(producer_, HANDLE(uintptr_t(remote)), GetCurrentProcess(),
                        &local, 0, FALSE, DUPLICATE_SAME_ACCESS);
        return local;
    };
    const auto open_view = [&](uint64_t remote,
                               ComPtr<ID3D11ShaderResourceView>& view) {
        HANDLE local = borrow(remote);
        if (!local) return false;
        ComPtr<ID3D11Texture2D> texture;
        const bool ok =
            SUCCEEDED(device_->OpenSharedResource1(local, IID_PPV_ARGS(&texture))) &&
            SUCCEEDED(device_->CreateShaderResourceView(texture.Get(), nullptr, &view));
        CloseHandle(local);
        return ok;
    };
    const auto open_fence = [&](uint64_t remote, ComPtr<ID3D11Fence>& fence) {
        HANDLE local = borrow(remote);
        if (!local) return false;
        const bool ok =
            SUCCEEDED(device_->OpenSharedFence(local, IID_PPV_ARGS(&fence)));
        CloseHandle(local);
        return ok;
    };
    bool ok = open_fence(shared_->written_fence, written_fence_) &&
              open_fence(shared_->read_fence, read_fence_);
    for (int i = 0; ok && i < kSlots; ++i)
        ok = open_view(shared_->color_handle[i], color_[i]) &&
             open_view(shared_->depth_handle[i], depth_[i]) &&
             (!shared_->extra_handle[i] || open_view(shared_->extra_handle[i], extra_[i]));
    MemoryBarrier();
    if (!ok || uint32_t(shared_->generation) != generation) {
        // The game replaced its textures while we were opening them, or they
        // live on another card. The next call tries again.
        error_ = "the game's textures could not be opened";
        drop_textures();
        refused_ = generation;
        retry_at_ = now_ms() + 50.0;
        return false;
    }
    generation_ = generation;
    error_.clear();
    return true;
}

// The game makes several pictures for one that is shown: the newest may be flat
// when another, finished since the last one shown, has its own verified depth.
// That one is shown whole, with its own colour, but only to carry on the relief
// already on the screen: alone between flat ones, it would be a flash. Taking the slot afterwards fails
// if the game has written over it since `word` was read.
void BridgeConsumer::prefer_verified(int& chosen, SlotWord& chosen_word,
                                     uint64_t finished) const {
    const auto live = [&](const SlotState& slot) {
        return !slot.flat || excluded_tile(slot.flat, true, true);
    };
    const SlotState& last = shared_->slot[chosen];
    if (live(last) || (inertia_ && last.flat==kRelayedColour)) return;
    const int64_t shown_at = last.qpc;
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    uint64_t written = last_;
    for (int i = 0; i < kSlots; ++i) {
        SlotState& slot = shared_->slot[i];
        const SlotWord word = peek(slot);
        if (word.owner != Owner::Nobody || word.written <= written ||
            word.written > finished || word.generation != (generation_ & 0xFFFF) || !live(slot))
            continue;
        const int64_t age = shown_at - slot.qpc;
        if (age < 0 || age * 1000 > int64_t(kVerifiedAgeMs) * f.QuadPart) continue;
        chosen = i;
        chosen_word = word;
        written = word.written;
    }
}

bool BridgeConsumer::acquire(ID3D11DeviceContext4* ctx, BridgeFrame& out,
                             uint32_t timeout_ms) {
    if (!in_charge()) return false;
    const double deadline = now_ms() + timeout_ms;
    for (;;) {
        const uint32_t generation = uint32_t(shared_->generation);
        if (generation & 1) return false;        // being replaced right now
        if (generation != generation_) {
            if (generation == refused_ && now_ms() < retry_at_) return false;
            if (!open_textures(generation)) return false;
        }

        const uint64_t finished = written_fence_->GetCompletedValue();
        int newest = -1;
        SlotWord newest_word = {};
        uint64_t under_way = 0;                  // the next one to be finished
        for (int i = 0; i < kSlots; ++i) {
            const SlotWord word = peek(shared_->slot[i]);
            if (word.owner != Owner::Nobody || word.written <= last_ ||
                word.generation != (generation_ & 0xFFFF))
                continue;
            if (word.written > finished) {
                if (!under_way || word.written < under_way) under_way = word.written;
            } else if (newest < 0 || word.written > newest_word.written) {
                newest = i;
                newest_word = word;
            }
        }
        if (newest >= 0 && regional_ && last_live_) prefer_verified(newest, newest_word, finished);
        if (newest >= 0) {
            if (!swap_owner(shared_->slot[newest], newest_word,
                            {newest_word.written, Owner::Engine, generation_}))
                continue;                        // the game writes over it already
            hand_back(ctx);
            held_ = newest;
            last_ = newest_word.written;
            const SlotState& slot = shared_->slot[newest];
            out.color = color_[newest];
            out.depth = depth_[newest];
            out.color_format = DXGI_FORMAT(shared_->color_format);
            out.width = width_;
            out.height = height_;
            out.depth_width = depth_width_;
            out.depth_height = depth_height_;
            out.info.frame_id = slot.frame_id;
            out.info.qpc = slot.qpc;
            out.info.reversed_depth = slot.reversed_depth != 0;
            out.info.excluded_region = excluded_tile(slot.flat,regional_,true);
            out.info.double_exclusion = two_regions(out.info.excluded_region);
            out.info.flat = slot.flat != 0 && !out.info.excluded_region;
            out.info.relayed = inertia_ && slot.flat==kRelayedColour;
            if (out.info.relayed) out.depth.Reset();
            last_live_ = !out.info.flat;
            out.info.own_from = slot.own_from;
            out.info.own_to = slot.own_to;
            out.info.color_space = ColorSpace(slot.color_space);
            out.clean.Reset();
            out.layer.Reset();
            out.over.Reset();
            if (Extra(slot.extra) == Extra::Clean) out.clean = extra_[newest];
            if (Extra(slot.extra) == Extra::Layer) out.layer = extra_[newest];
            if (Extra(slot.extra) == Extra::Over) out.over = extra_[newest];
            return true;
        }
        const double left = deadline - now_ms();
        if (!under_way || left <= 0.0 ||
            FAILED(written_fence_->SetEventOnCompletion(under_way, event_)))
            return false;
        WaitForSingleObject(event_, DWORD(left) + 1);
    }
}

}  // namespace sj3d
