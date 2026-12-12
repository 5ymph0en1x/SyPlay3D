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

    // The copy asked for is the picture without its interface.
    bool known() const { return state_ == State::Interface; }
    void next_frame() { state_ = State::Nothing; }

private:
    enum class State { Nothing, Picture, Interface } state_ = State::Nothing;
};

}  // namespace sj3d
