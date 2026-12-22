#pragma once
#include "addon/depth_order.h"
#include "addon/frame_watch.h"

namespace sj3d {

// start() resets only the base. Count every clear in this picture.
struct ObservedRoute : QueuePairOrder {
    uint32_t clears=0,partials=0,discards=0;
    // At submission, before an alias barrier can discard the live plane's
    // history, record which split copy actually had an ordered writer.
    // This is separate from QueuePairOrder::copy (the final writer only).
    uint64_t scene_copy=0;
    bool alias_after_copy=false;
    void reuse(uint64_t serial,bool activates_scene) {
        QueuePairOrder::reuse(serial,activates_scene);
        if (scene_copy) alias_after_copy=true;
    }
    void checkpoint(Submission s,DepthOrder::Chain split,bool stamped_writer=false) {
        snapshot(s);
        alias_after_copy=false;
        // A transition of one unidentified depth/stencil plane or an
        // unrelated alias can end the live-state proof. A private copy
        // immediately after a known writable draw already has its own
        // ordering. Never use that proof to access the live plane.
        const bool ordered=split && split.writer==copy && clear.serial<=split.origin;
        const bool private_draw=stamped_writer && clear.serial<copy && clear.queue==s.queue &&
                                clear.thread==s.thread && !foreign;
        scene_copy=copy && (ordered || private_draw) && clear.serial &&
                   !mixed && !invalid ? copy : 0;
    }
    void draw(Submission s) {
        // A barrier earlier on the very same list has the same serial.
        if (alias_after_copy) scene_copy=0;
        touch(s,true);
    }
};

// A single missed final copy is common in pools. Let the complete path
// keep its sampling slots. A repeated tail may start a separate survey.
// The count is per allocation and writer and confers no depth votes.
struct RecurringTail {
    uint64_t last=0;
    uintptr_t queue=0;
    bool observe(uint64_t picture,uintptr_t writer,bool tail) {
        const bool repeat=tail && writer && queue==writer && last &&
                          picture>last && picture-last<=8;
        last=tail ? picture : 0;
        queue=tail ? writer : 0;
        return repeat;
    }
};

// Only a stamped, private checkpoint can survive a small late pass on
// another queue. No access to the aliased live resource is involved.
// The GPU receipt and an independent geometry survey are still mandatory.
inline bool can_probe_foreign_pass(const ObservedRoute& r,QueuePairOrder::Submission colour,
                                   uintptr_t present,uintptr_t writer,const Work& cut,const Work& end) {
    if (!writer || !r.scene_copy || r.copy || r.invalid_order(colour,present) ||
        r.foreign || r.clears!=1 || r.partials || r.discards ||
        r.clear.queue!=writer || r.write.queue!=writer || r.last.queue!=writer ||
        r.scene_copy<r.clear.serial || r.scene_copy>r.write.serial) return false;
    return cut.vertices>=kSceneScore && cut.vertices<=end.vertices &&
           cut.vertices>=end.vertices-end.vertices/10 && cut.indirect==end.indirect &&
           cut.draws>=4 && cut.draws<end.draws && end.draws-cut.draws<=2;
}

// A local copy at the end of one frame does not predict where the writer
// will be in the next. Keep recording split lists briefly if they were
// actually needed, then return to the cheaper single checkpoint.
struct SplitCapture {
    uint64_t needed_until=0;
    bool enable(uint64_t frame,bool before_clear,bool complete_local,bool split_used) {
        if (before_clear) return false;
        if (split_used) needed_until=frame+120;
        return !complete_local || (needed_until && frame<=needed_until);
    }
};

// A scene followed by a late depth-writing pass. Only consider the private
// copy already made on this frame, never the ambiguous live depth buffer.
// The submission evidence is destroyed with the frame. Geometric validation
// is separate, and mandatory even if the full depth was previously trusted.
inline bool can_probe_scene_pass(const DepthOrder& order,const ObservedRoute& route,
                                 uintptr_t queue,const Work& cut,const Work& end) {
    const auto saved=order.scene_pass(queue);
    if (!saved || order.saved(queue) || route.invalid || route.alias || route.foreign ||
        route.clears!=1 || route.partials || route.discards || route.clear.queue!=queue || !route.clear.serial ||
        route.clear.serial>saved.origin || route.write.queue!=queue ||
        route.write.serial<saved.writer || route.last.queue!=queue) return false;
    // A cut on the same list as the final draw must also precede it in
    // command order. snapshot() and draw() provide that distinction.
    if (!cut.draws || cut.draws>=end.draws || cut.vertices<kSceneScore ||
        cut.vertices>end.vertices || cut.indirect!=end.indirect) return false;
    return cut.vertices>=end.vertices-end.vertices/10 &&
           cut.draws>=end.draws-end.draws/2;
}

// While a local plane is unknown, two 60 Hz beats are enough to cover
// a transient gap. Afterwards continue delivering live colour.
inline bool briefly_hold_local_depth(double now,double last) {
    return now>=last && now-last<1000./30.;
}

} // namespace sj3d
