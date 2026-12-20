// Adds a frame-packing mode to one screen through the NVIDIA driver, as its control
// panel does for a custom resolution. The method is SyLC's (src/sylc/nvidia_display.py),
// proven there on this projector for 1080p at 24 Hz.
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

// Variable refresh (G-Sync), as the driver tells it for one screen. While a screen
// is in it, it is refreshed when the game in front presents and no longer at its
// own rate: nothing can then be placed refresh by refresh.
struct VariableRefresh {
    bool known = false;       // an NVIDIA card drives this screen and answered
    bool possible = false, requested = false, enabled = false, in_mode = false;
    // The screen is being refreshed at a game's pace now.
    bool on() const { return known && enabled; }
    // It will be as soon as a game is in front.
    bool armed() const { return known && in_mode; }
    std::string text() const;
};

class VariableRefreshWatch {
public:
    explicit VariableRefreshWatch(const wchar_t* device);
    ~VariableRefreshWatch();
    VariableRefreshWatch(const VariableRefreshWatch&) = delete;
    VariableRefreshWatch& operator=(const VariableRefreshWatch&) = delete;
    VariableRefresh look() const;

private:
    struct Held;
    Held* held_;
};

}  // namespace sj3d
