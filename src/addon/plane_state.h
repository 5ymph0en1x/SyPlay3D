// The state a depth buffer is in, from what ReShade tells of the game's barriers.
//
// A depth buffer with a stencil has two planes, which a game may move separately, and
// ReShade does not say which one a barrier is about. As long as both are always moved
// together there is nothing to guess. The first barrier that does not follow from the
// others shows that they are not: from then on every explanation is kept that fits
// what the game does, and the state is only given when they all agree. A copy made in
// the wrong state would damage the game's own picture. Pure logic.
#pragma once

#include <cstdint>

namespace sj3d {

class PlaneState {
public:
    static constexpr uint32_t kUnknown = 0xFFFFFFFF;

    // The state both planes were created in.
    void start(uint32_t usage) {
        split_ = false;
        count_ = 1;
        may_[0] = {usage, usage};
        left_ = 0;
    }

    void barrier(uint32_t from, uint32_t to) {
        if (!split_) {
            Pair& p = may_[0];
            if (!count_ || p.depth == kUnknown || p.depth == from) {
                if (open_to_draws(from)) leave(from);
                count_ = 1;
                p = {to, to};
                return;
            }
            split_ = true;
            const uint32_t other = p.depth;
            count_ = 0;
            add({to, other});
            add({other, to});
            return;
        }
        const Pair old[kMost] = {may_[0], may_[1], may_[2], may_[3],
                                 may_[4], may_[5], may_[6], may_[7]};
        const int n = count_;
        count_ = 0;
        for (int i = 0; i < n; ++i) {
            const bool depth = fits(old[i].depth, from), stencil = fits(old[i].stencil, from);
            if (depth && stencil) add({to, to});
            if (depth) add({to, old[i].stencil});
            if (stencil) add({old[i].depth, to});
        }
    }

    // The game clears the depth: it can only be in this state.
    void is_now(uint32_t usage) {
        if (!split_) {
            left_ = 0;
            if (count_ && may_[0].depth == usage) return;
            const uint32_t other = count_ ? may_[0].depth : kUnknown;
            split_ = other != kUnknown;
            count_ = 1;
            may_[0] = {usage, split_ ? other : usage};
            return;
        }
        const Pair old[kMost] = {may_[0], may_[1], may_[2], may_[3],
                                 may_[4], may_[5], may_[6], may_[7]};
        const int n = count_;
        count_ = 0;
        for (int i = 0; i < n; ++i)
            if (fits(old[i].depth, usage)) add({usage, old[i].stencil});
        if (!count_) add({usage, kUnknown});
    }

    // The game draws with it bound as its depth buffer: it is open to that, for writing
    // or only for reading. (A pipeline that writes is no proof that it is the first: the
    // writes are ignored in the second, and games count on it.)
    void drawn() {
        if (!split_) {
            if (!count_ || open_to_draws(may_[0].depth)) return;
            // The stencil had moved alone: the depth has stayed in one of the states they
            // seemed to leave together.
            const uint32_t stencil = may_[0].stencil;
            split_ = true;
            count_ = 0;
            for (int i = 0; i < left_; ++i) add({states_left_[i], stencil});
            if (!count_) add({kUnknown, stencil});
            return;
        }
        int n = 0;
        for (int i = 0; i < count_; ++i)
            if (open_to_draws(may_[i].depth)) may_[n++] = may_[i];
        if (n) count_ = n;
        else count_ = 0, add({kUnknown, kUnknown});
    }

    // Of the depth alone. False when it cannot be told.
    bool certain(uint32_t& usage) const {
        if (!count_ || may_[0].depth == kUnknown) return false;
        for (int i = 1; i < count_; ++i)
            if (may_[i].depth != may_[0].depth) return false;
        usage = may_[0].depth;
        return true;
    }
    bool split() const { return split_; }

private:
    static constexpr int kMost = 8;
    static constexpr uint32_t kWritten = 0x10, kReadAsDepth = 0x20;    // Direct3D 12's
    static bool open_to_draws(uint32_t state) {
        return state == kUnknown || state == kWritten || (state & kReadAsDepth);
    }
    void leave(uint32_t state) {
        for (int i = 0; i < left_; ++i)
            if (states_left_[i] == state) return;
        // Too many to tell one from the other: none.
        if (left_ == kLeft) states_left_[0] = kUnknown;
        else states_left_[left_++] = state;
    }
    struct Pair {
        uint32_t depth = kUnknown, stencil = kUnknown;
    };
    static bool fits(uint32_t state, uint32_t wanted) {
        return state == wanted || state == kUnknown;
    }
    void add(const Pair& p) {
        for (int i = 0; i < count_; ++i)
            if (may_[i].depth == p.depth && may_[i].stencil == p.stencil) return;
        // Too many explanations is no explanation: unknown until the next draw.
        if (count_ == kMost) may_[0].depth = kUnknown;
        else may_[count_++] = p;
    }

    Pair may_[kMost];
    int count_ = 0;
    bool split_ = false;
    // While both seem to move together: the states left since the depth was last sure,
    // of those one can draw in.
    static constexpr int kLeft = 4;
    uint32_t states_left_[kLeft] = {};
    int left_ = 0;
};

}  // namespace sj3d
