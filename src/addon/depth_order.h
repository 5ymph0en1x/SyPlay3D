#pragma once
#include <cstdint>

namespace sj3d {

// Evidence for a pair within one Present interval. ReShade reports a list
// BEFORE ExecuteCommandLists. A later call on the same thread to a different
// queue, or Present itself on that thread, proves the submission has returned.
// The GPU completion of our two copies is checked independently in the bridge.
struct QueuePairOrder {
    struct Submission {
        uintptr_t queue=0;
        uint64_t serial=0;
        uint32_t thread=0;
    };
    Submission clear,write,last;
    bool mixed=false,foreign=false;
    uint64_t alias=0,copy=0;
    const char* invalid=nullptr;

    void start(Submission s) { *this={}; clear=last=s; }
    void invalidate(const char* reason) { invalid=reason; copy=0; }
    // The destination in an alias barrier need not share memory with
    // this scene. Keep the chronology, but never read the live texture
    // across that uncertainty. A private copy has its own allocation.
    void reuse(uint64_t serial,bool activates_scene) {
        alias=serial;
        if (activates_scene) invalidate("scene reactivated without clear");
    }
    void touch(Submission s,bool draws) {
        if (clear.queue && s.queue!=clear.queue) foreign=true;
        if (foreign || s.thread!=clear.thread) mixed=true;
        if (draws) { write=s; copy=0; }
        last=s;
    }
    void snapshot(Submission s) {
        copy=(!invalid && write.serial==s.serial && write.queue==s.queue &&
              write.thread==s.thread) ? s.serial : 0;
    }
    bool needs_stamp(Submission colour,uint32_t thread) const {
        return last.thread!=thread && (colour.thread!=last.thread || colour.queue==last.queue);
    }
    const char* invalid_order(Submission colour,uintptr_t present) const {
        if (invalid) return invalid;
        if (!clear.queue) return "no full clear";
        if (!write.serial || write.serial<clear.serial) return "no draw after clear";
        if (mixed || !present || last.queue==present) return "mixed depth submissions";
        if (!colour.queue || (colour.queue!=present && colour.queue!=last.queue))
            return "unmatched back buffer";
        if (colour.serial<=last.serial) return "depth after colour";
        return nullptr;
    }
    const char* refused(Submission colour,uintptr_t present,uint32_t thread,
                        bool stamped_snapshot=false) const {
        if (const auto* reason=invalid_order(colour,present)) return reason;
        if (needs_stamp(colour,thread) && !(copy && stamped_snapshot))
            return "unconfirmed submission";
        if (alias && !copy) return "alias requires saved depth";
        return nullptr;
    }
};

// One resource in one picture. Only the queue submission callback advances
// this history. A command list can be recorded before its predecessors,
// replayed, or discarded without being submitted at all.
class DepthOrder {
public:
    using Queue = uintptr_t;
    struct Chain {
        uint64_t origin=0, writer=0;
        explicit operator bool() const { return origin && writer>origin; }
    };

    // An observed full clear establishes both new contents and DEPTH_WRITE.
    void clear(Queue queue,uint64_t serial) {
        *this={};
        queue_=queue;
        origin_=serial;
    }
    // A subsequent transition can close the window for future snapshots.
    // It does not erase the bytes of a snapshot already taken.
    void transition(Queue queue,uint64_t serial,bool definitely_writable) {
        follow(queue);
        origin_=definitely_writable ? serial : 0;
    }
    void draw(Queue queue,uint64_t serial) {
        follow(queue);
        writer_=serial;
        saved_={};
    }
    void snapshot(Queue queue,uint64_t serial) {
        follow(queue);
        // Every submitted copy overwrites the same private texture. Even an
        // unusable copy invalidates the previously submitted one.
        saved_={};
        if (origin_ && origin_<serial && writer_==serial) saved_={origin_,serial};
        pass_=saved_;
    }
    Chain saved(Queue queue) const { return queue && queue_==queue ? saved_ : Chain{}; }
    // The full-depth proof above expires on the very next write. A copy
    // of an earlier scene pass keeps its own identity within this frame.
    // A clear, a new copy, or a queue change invalidates both proofs.
    Chain scene_pass(Queue queue) const { return queue && queue_==queue ? pass_ : Chain{}; }
private:
    void follow(Queue queue) {
        if (queue_!=queue) {
            *this={};
            queue_=queue;
        }
    }
    Queue queue_=0;
    uint64_t origin_=0,writer_=0;
    Chain saved_,pass_;
};

} // namespace sj3d
