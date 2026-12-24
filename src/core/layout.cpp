#include "core/layout.h"

#include <algorithm>
#include <cmath>

namespace sj3d {
namespace {

// HDMI 1.4a frame packing: the two eyes of a 2D timing one above the other,
// separated by that timing's vertical blanking (750 - 720, 1125 - 1080).
// 720p goes at 50 or 60 Hz; 50 by default, 60 unsettles the wireless link of the
// projector this is made for.
constexpr SignalLayout kLayouts[] = {
    {"fp720", 1280, 1470, 50000, {{0, 0, 1280, 720}, {0, 750, 1280, 720}}},
    {"fp1080", 1920, 2205, 24000, {{0, 0, 1920, 1080}, {0, 1125, 1920, 1080}}},
    {"tab1080", 1920, 1080, 60000, {{0, 0, 1920, 540}, {0, 540, 1920, 540}}},
    {"sbs1080", 1920, 1080, 60000, {{0, 0, 960, 1080}, {960, 0, 960, 1080}}},
    {"anaglyph", 1920, 1080, 60000, {{0, 0, 1920, 1080}, {0, 0, 1920, 1080}}},
    {"fsbs", 3840, 1080, 60000, {{0, 0, 1920, 1080}, {1920, 0, 1920, 1080}}},
};

}  // namespace

const SignalLayout& layout_of(Signal signal) {
    return kLayouts[static_cast<int>(signal)];
}

bool parse_signal(std::string_view name, Signal& out) {
    for (int i = 0; i < int(std::size(kLayouts)); ++i) {
        if (name == kLayouts[i].name) {
            out = static_cast<Signal>(i);
            return true;
        }
    }
    return false;
}

Rect fit_content(const Rect& eye, double source_aspect) {
    constexpr double kEyeAspect = 16.0 / 9.0;
    if (!(source_aspect > 0.0)) return eye;
    Rect r = eye;
    if (source_aspect > kEyeAspect) {
        r.h = int(std::lround(eye.h * kEyeAspect / source_aspect));
        r.y += (eye.h - r.h) / 2;
    } else {
        r.w = int(std::lround(eye.w * source_aspect / kEyeAspect));
        r.x += (eye.w - r.w) / 2;
    }
    return r;
}

SignalLayout desktop_sbs(int width, int height) {
    const int half = width / 2;
    const int w = std::min(half, int(std::lround(height * 16.0 / 9)));
    const int h = std::min(height, int(std::lround(half * 9.0 / 16)));
    const int x = (half - w) / 2, y = (height - h) / 2;
    return {"fsbs-desktop", width, height, 0,
            {{x, y, w, h}, {width - half + x, y, w, h}}};
}

Rect whole_eye(Signal signal, const SignalLayout* desktop) {
    if (desktop) return {0, 0, desktop->eye[0].w, desktop->eye[0].h};
    return signal == Signal::Fp720 ? Rect{0, 0, 1280, 720} : Rect{0, 0, 1920, 1080};
}

}  // namespace sj3d
