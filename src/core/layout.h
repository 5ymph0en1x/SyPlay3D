// Geometry of the fixed-size stereo outputs. Pure arithmetic.
#pragma once

#include <string_view>

namespace sj3d {

enum class Signal { Fp720, Fp1080, Tab1080, Sbs1080, Anaglyph, FullSbs };

struct Rect {
    int x, y, w, h;
    bool operator==(const Rect&) const = default;
};

struct SignalLayout {
    const char* name;
    int width, height;
    int millihz;      // the refresh the signal is defined at
    Rect eye[2];      // left, right; what lies outside them is black
};

// Anaglyph is not a signal of the projector: both eyes on one 1080p picture,
// to check a relief on an ordinary screen with red-cyan glasses.
const SignalLayout& layout_of(Signal signal);
bool parse_signal(std::string_view name, Signal& out);

// Where a picture of `source_aspect` goes inside one eye. An eye always shows
// a 16:9 picture, squeezed or not, so a 16:9 game fills it.
Rect fit_content(const Rect& eye, double source_aspect);

// For streamers that split the entire desktop at its midpoint.
SignalLayout desktop_sbs(int width, int height);

// An eye's picture as it is seen, from (0, 0): whole again for the formats that squeeze
// it on the way. `desktop`: Full-SBS laid on the main screen, see desktop_sbs.
Rect whole_eye(Signal signal, const SignalLayout* desktop = nullptr);

}  // namespace sj3d
