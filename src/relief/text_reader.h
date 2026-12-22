#pragma once

#include <cstdint>
#include <span>
#include <vector>

namespace sj3d {

// Coordinates in the monochrome guide. Right and bottom are exclusive.
// The renderer never needs a transcription or a language-specific dictionary.
struct TextBox {
    uint32_t left, top, right, bottom;
};
static_assert(sizeof(TextBox)==16);
inline constexpr unsigned kMaxTextBoxes=128;

struct TextReading {
    std::vector<TextBox> boxes;
    unsigned windows_boxes=0;
    bool windows_available=false;
};

// Only called on a background thread. Layout detection also runs when the
// OS recogniser is absent, unavailable to an unpackaged app, or misses ink.
TextReading read_text(std::span<const uint8_t> grey, unsigned width, unsigned height,
                      bool try_windows=true);

} // namespace sj3d
