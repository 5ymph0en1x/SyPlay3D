// What the two kinds of capture (Direct3D 11 and 12) have in common: the shared
// memory, who feeds it, who reads it, and which slot may be written over. It runs
// inside a game: it never waits and never throws.
#pragma once

#include <windows.h>

#include <dxgiformat.h>

#include <cstdint>
#include <string>

#include "bridge/protocol.h"

namespace sj3d {

// Following a new size costs the game a dozen textures: not more often.
constexpr uint32_t kRebuildPauseMs = 250;

enum class Publish {
    Done,     // the engine can take this picture
    Idle,     // no engine is connected: nothing was done
    Busy,     // no slot is free: this picture is skipped
    Settling, // the size changed again too soon: this picture is skipped
    Failed,   // see last_error()
};

class ProducerBase {
public:
    ProducerBase(const ProducerBase&) = delete;
    ProducerBase& operator=(const ProducerBase&) = delete;

    // Is an engine there to take the next picture? Everything the capture costs
    // the game can be spared when not.
    bool wanted();
    LONG64 producer_id() const { return id_; }
    uint32_t engine_generation() const { return seen_engines_; }
    bool inertia_requested() const {
        if (!shared_ || !seen_engines_ || uint32_t(InterlockedCompareExchange(
            &shared_->inertia_engine,0,0))!=seen_engines_) return false;
        const auto engine=read_word(shared_->engine);
        return engine_pid(engine)!=0 && engine_count(engine)==seen_engines_;
    }
    bool regional_requested() const {
        return shared_ && seen_engines_ && uint32_t(InterlockedCompareExchange(
            &shared_->regional_engine,0,0))==seen_engines_ &&
            engine_count(read_word(shared_->engine))==seen_engines_;
    }

    // The engine wants to know how the next picture is made (see protocol.h).
    bool diary_asked() const;
    void write_diary(const std::string& text);

    // `worst` fields: of this picture; the worst is kept until the engine reads it.
    void tell(const CaptureStats& stats);

    const std::string& last_error() const { return error_; }
    // The member of a format's family that can be shared and sampled.
    static DXGI_FORMAT shareable(DXGI_FORMAT format);

protected:
    struct Shape {
        uint32_t width = 0, height = 0, depth_width = 0, depth_height = 0;
        DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
        // Of the extra picture: once a game has sent one, its place is kept.
        DXGI_FORMAT extra = DXGI_FORMAT_UNKNOWN;
        bool operator==(const Shape&) const = default;
    };
    // Of what the engine opens, valid in this process.
    struct Handles {
        HANDLE color[kSlots] = {}, depth[kSlots] = {}, extra[kSlots] = {};
        HANDLE written = nullptr, read = nullptr;
        void close();
    };

    ProducerBase() = default;
    ~ProducerBase() = default;      // the two captures close themselves first

    bool open_memory(const LUID& adapter, const std::wstring& name, std::string& err);
    void close_memory();
    bool is_open() const { return shared_ != nullptr; }

    bool engine_present();
    // A new size: may its textures be made now? Said once for each pause.
    bool may_rebuild();
    // The textures are ready: the engine is told of them, all slots empty.
    void describe(const Shape& shape, const Handles& handles);

    // The oldest slot we may write over, now ours; -1 when there is none. `read` and
    // `finished` are where the two fences are.
    int take_slot(uint64_t read, uint64_t finished);
    // After all, no picture for this slot.
    void give_back(int slot);
    uint64_t next_value() { return ++written_value_; }
    // The slot's picture will be finished when the `written` fence reaches `value`.
    void hand_over(int slot, uint64_t value, const FrameInfo& info, bool flat, Extra extra);

    // Forgets every texture and handle. The base calls it when the engine leaves.
    virtual void drop_textures() = 0;

    bool fail(const char* what, HRESULT hr);

    std::string error_;

private:
    bool ours() const;              // false once a newer capture has opened
    void announce();

    HANDLE mapping_ = nullptr;
    BridgeShared* shared_ = nullptr;
    LONG64 id_ = 0;                 // what we wrote in BridgeShared::producer
    HANDLE consumer_process_ = nullptr;
    uint32_t seen_engines_ = 0;
    uint64_t settled_at_ = 0;       // GetTickCount64 of the last set of textures
    uint32_t generation_ = 0;
    uint64_t written_value_ = 0;
};

}  // namespace sj3d
