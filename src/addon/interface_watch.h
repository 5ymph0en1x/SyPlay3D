// When does a game begin to draw its interface? When it draws over a finished
// picture: the shown picture is first covered whole, opaque, then drawn on with
// transparency. Pure logic, like FrameWatch.
#pragma once

#include <cstdint>

namespace sj3d {

class InterfaceWatch {
public:
    // Just before a draw on the shown picture. True: copy the picture now, it is
    // the last moment without the interface.
    bool draw(uint64_t vertices, bool blended, bool whole_view) {
        if (!blended) {
            // One triangle over everything is always a new picture. Two may be a
            // mere mask of the interface, unless nothing was there before.
            if (whole_view && (vertices == 3 || (state_ == State::Nothing &&
                                                 (vertices == 4 || vertices == 6))))
                state_ = State::Picture;
            return false;
        }
        if (state_ != State::Picture) return false;
        state_ = State::Interface;
        return true;
    }
    // The shown picture was copied from another.
    void replaced() { state_ = State::Picture; }
    void with_interface() { state_ = State::Interface; }

    // The copy asked for is the picture without its interface.
    bool known() const { return state_ == State::Interface; }
    void next_frame() { state_ = State::Nothing; }

private:
    enum class State { Nothing, Picture, Interface } state_ = State::Nothing;
};

// Some renderers composite several UI batches on the last colour target
// and only sample that target in the draw to the swap chain. Follow one
// candidate per picture. A blended post-process by itself is insufficient.
class IntermediateWatch {
public:
    static bool quad(uint64_t n) { return n == 3 || n == 4 || n == 6; }
    bool tracks(uint64_t target) const { return target && target == target_; }
    void discard(uint64_t target) { if (tracks(target)) *this = {}; }
    bool draw(uint64_t target, uint64_t vertices, bool blend, bool whole, bool overlay) {
        if (!target || !overlay || !vertices) {
            discard(target);
            return false;
        }
        if (!blend) {
            discard(target);
            if (whole && quad(vertices)) {
                target_ = target;
                batches_ = 0;
            }
            return false;
        }
        // Copy immediately before the first blend. Decide whether to use
        // the copy only when the game actually presents this texture.
        return tracks(target) && ++batches_ == 1;
    }
    bool ready() const { return batches_ >= 2; }
    bool accepts(uint64_t source) const { return ready() && tracks(source); }
private:
    uint64_t target_ = 0;
    unsigned batches_ = 0;
};

}  // namespace sj3d
