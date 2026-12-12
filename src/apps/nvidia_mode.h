// Adds a frame-packing mode to one screen through the NVIDIA driver, as its control
// panel does for a custom resolution. Tested at 1080p and 24 Hz.
#pragma once

#include <cstdint>
#include <string>

namespace sj3d {

// HDMI 1.4a: the 2D timing of CTA-861 with its vertical active and total doubled, the
// two eyes separated by its vertical blanking, and the pixel clock doubled.
struct PackedTiming {
    int width, height;
    int h_front, h_sync, h_total;
    int v_front, v_sync, v_total;
    int hz;
    uint32_t clock_10khz() const {
        return uint32_t((int64_t(h_total) * v_total * hz + 5000) / 10000);
    }
};

// The formats every HDMI 3D display must accept: 1280x1470 at 50 and 60 Hz, 1920x2205
// at 24 Hz. Null for any other.
const PackedTiming* packed_timing(int width, int height, int hz);

// Tries the timing on the screen, keeps it, and leaves the trial: the screen blinks
// for some seconds, and is left in whatever mode the driver chose. Nothing is done
// when the driver already has it.
bool add_packed_mode(const wchar_t* device, const PackedTiming& timing, std::string& err);

}  // namespace sj3d
