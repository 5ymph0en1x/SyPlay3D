// The sequential output: both eyes shown in turn on a fast screen, for shutter
// glasses that another screen makes beat (core/sequential.h).
//
// A thread of its own presents at the screen's cadence, on a graphics device of its
// own: on the engine's device its copies would queue behind the relief, which takes
// milliseconds, when a refresh lasts less than three. The engine hands over each
// pair of eyes in textures the two devices share.
#pragma once

#include <windows.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "apps/eye_light.h"
#include "apps/vblank_clock.h"
#include "core/gpu.h"
#include "core/sequential.h"

namespace sj3d {

struct SequentialError : GpuError { using GpuError::GpuError; };

// What covers the middle of a window, if anything does: the first window above it
// that is seen there, as "class of process N". Empty when the window is on top.
std::string window_above(HWND window);
// Puts a window back above the others that stay on top. A game played full screen
// takes the top when it comes in front, and the output must be over it.
void raise_window(HWND window);

// The way the pictures reach the screen, as Windows tells it, in words.
const char* way_to_the_screen(int mode);

struct Slip {
    double at = 0, sleep_ms = 0;
    int refreshes = 0, gpu_pending = 0;
    double present_ms = 0;               // the longest Present lately: the driver holds it while our copies wait
};

struct SequentialStats {
    static constexpr int kSlips = 64;
    Slip slip[kSlips]{};
    long long slips = 0, superseded = 0;
    double capture_ms = -1, input_ms = -1; // first observed scan of a new pair
    float gain = 1;
    bool relief = false;                 // false: the same picture in both eyes
    double oled_hz = 0, clock_hz = 0;    // 0 while a clock is not heard
    double slide = 0;                    // ms per second between the two clocks
    double place = 0;                    // of the screen's blank against the clock's, ms
    long long pictures = 0, hitches = 0, pairs = 0;
    long long dropped = 0;               // pairs let go: nowhere to write, or the card too late
    long long stale = 0;                 // pictures shown while a clock was not heard in time
    long long oled_restarts = 0;         // times the screen's own beat was lost and caught again
    double shown_ms = 0;                 // time spent presenting
    long long kept[3] = {};              // of the hitches: pictures kept 2, 3, 4 refreshes or more
    long long unfinished = 0;            // pictures the card finished copying only after the refresh they were for
    // Pictures by how many refreshes after the one they were made for they were seen:
    // before it, at it, one after, two or more.
    long long landed[4] = {};
    int lag = -1;                        // refreshes the way to the screen takes; -1: not measured
    int way = -1;                        // how the pictures reach the screen: DXGI_FRAME_PRESENTATION_MODE, -1: not told
    double eyes_apart = -1;              // mean difference between the two eyes given, 0..255; -1: not read
};

class SequentialOutput {
public:
    static constexpr int kBands = 96;
    // Pictures that wait in line for their refresh. A game's long pieces of work keep
    // the card for several milliseconds, when a refresh lasts less than three: with a
    // single picture, one in two was late; with four, none (spikes/charge12).
    static constexpr int kAhead = 4;

    // `engine`: the device the eyes come from. `width`, `height`: the screen's.
    // `oled`: the clock of the screen the window is on. `clock`: the glasses'.
    // `ahead`: how many pictures may wait for their refresh, 1 to 4.
    // `shared_light`: see light_at; otherwise refreshes are lit whole or not at all, and
    // a line is seen where the rounding changes side.
    SequentialOutput(ID3D11Device* engine, HWND window, int width, int height,
                     std::unique_ptr<VBlankClock> oled, std::unique_ptr<VBlankClock> clock,
                     const Shutter& shutter, int ahead = kAhead, bool shared_light = true, bool hdr = false);
    ~SequentialOutput();
    SequentialOutput(const SequentialOutput&) = delete;
    SequentialOutput& operator=(const SequentialOutput&) = delete;

    // Called at the game's cadence, on the engine's thread, with the engine's
    // full-size RGBA8 or linear FP16 eyes. Shown from the next beat of the glasses on. Eyes of
    // another size than the screen are centred, never stretched. Never waits for the
    // card: the presenter takes the pair once the card has finished it.
    void update(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* left,
                ID3D11ShaderResourceView* right, double capture_ms = 0, float gain = 1);
    // The screen's size: an eye of that size is shown as it is.
    int width() const { return width_; }
    int height() const { return height_; }
    bool hdr() const { return hdr_; }
    // Signalled once per beat of the glasses: the moment to prepare the next pair. Later
    // when the card is still at the last one: more work would only put it further behind.
    HANDLE beat() const { return beat_; }
    // The window is being hidden: nothing is presented until a pair is taken again,
    // and the output then starts flat again. The beat goes on, more slowly.
    void suspend();
    // False while suspended, and until the card has finished a pair given since: there
    // is nothing behind the window to show.
    bool showing() const { return !parked_; }

    void set(const Shutter& shutter);
    Shutter shutter() const;
    // In place of the game: white for the left eye, black for the right. With one
    // eye shut, the offset is right when each eye sees its own field only.
    // Once a second, reads a few rows of the pair it is given and tells how far
    // apart the two eyes are: nothing between them, and there is no relief to see.
    // Told at a later pair, when the card has answered.
    void probe(bool on) { probe_ = on; }
    // It needs no game: asking for it shows it.
    void show_card(bool on);
    bool card() const { return card_; }
    SequentialStats stats() const;
    // The presenter met an error and stopped. Never thrown from its thread.
    bool failed() const { return failed_; }
    std::string failure() const;
    // What Windows granted of the priority asked for on the graphics card.
    int gpu_priority() const { return priority_; }

private:
    void run();
    void settle(ID3D11Fence* finished);
    void ask_for_a_pair();
    void ask_after(ID3D11Fence* finished);
    void tell_rows(ID3D11DeviceContext* ctx);

    const bool hdr_;
    const int width_, height_;
    struct PairInfo {
        double capture_ms = 0, input_ms = 0;
        float gain = 1;
    };
    PairInfo info_[PairSlots::kSlots]; // written only in a free slot, immutable until released
    std::unique_ptr<VBlankClock> oled_, clock_;
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> ctx_;
    ComPtr<IDXGISwapChain2> chain_;
    ComPtr<ID3D11DeviceContext4> ctx4_;
    ComPtr<ID3D11Fence> copied_;
    const int ahead_;
    ComPtr<IDXGISwapChainMedia> media_;  // null where Windows does not tell the way taken
    ComPtr<ID3D11Texture2D> back_;
    ComPtr<ID3D11RenderTargetView> view_;
    int back_width_ = 0, back_height_ = 0, priority_ = 0;
    HANDLE ready_ = nullptr, beat_ = nullptr, wake_ = nullptr;

    // Each pair: as the engine writes it, and as the presenter reads it.
    Texture written_[PairSlots::kSlots][2];
    ComPtr<ID3D11Texture2D> read_[PairSlots::kSlots][2];
    ComPtr<ID3D11Texture2D> field_[2];   // the card's two eyes, on the presenter's device
    std::unique_ptr<EyeLight> light_;    // null: refreshes lit whole or not at all
    ComPtr<ID3D11ShaderResourceView> read_view_[PairSlots::kSlots][2], field_view_[2];
    std::atomic<bool> card_ = false;
    // How far the card is with the engine's pairs, counted from 1: the same fence, as
    // each device knows it.
    ComPtr<ID3D11Fence> finished_, finished_here_;
    ComPtr<ID3D11DeviceContext4> theirs4_;   // engine's thread only
    UINT64 given_ = 0;                   // engine's thread only: the last pair given
    ComPtr<ID3D11Texture2D> rows_;       // engine's device: four rows of each eye, to read back
    UINT64 rows_of_ = 0;                 // engine's thread only: the pair they come from, until read
    std::atomic<bool> probe_ = false;
    double probed_at_ = 0;               // engine's thread only
    std::atomic<double> eyes_apart_ = -1;
    std::atomic<long long> dropped_ = 0;
    mutable PairSlots slots_;

    mutable std::mutex m_;   // held for a few instructions only
    int writing_ = -1;       // the slot of a pair the card has not been seen to finish
    UINT64 writing_no_ = 0;  // and its number
    UINT64 asked_after_ = 0; // the pair whose end will ask for the next one
    Shutter shutter_;
    SequentialStats stats_;
    std::string failure_;
    std::atomic<bool> quit_ = false, failed_ = false, parked_ = false;
    std::thread thread_;
};

}  // namespace sj3d
