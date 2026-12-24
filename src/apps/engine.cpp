// sj3d_engine: takes a game's pictures from the bridge, makes the two eyes, and
// shows them in one of the projector's signals.
//
// It lives in a window of the main screen, or covers another one whole (--screen).
// No display mode is created: with --hz, that screen goes to one it already has,
// for as long as the engine runs.
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <sstream>
#include <vector>

#include "apps/args.h"
#include "apps/grid_diagnostics.h"
#include "apps/calibration_display.h"
#include "apps/screen_card.h"
#include "apps/flat_capture.h"
#include "apps/leia_output.h"
#include "apps/katanga_output.h"
#include "apps/nvidia_mode.h"
#include "apps/own_views_route.h"
#include "apps/sequential_journal.h"
#include "apps/sequential_output.h"
#include "apps/shutter_display.h"
#include "apps/live_calibration.h"
#include "apps/relief_share.h"
#include "apps/screen.h"
#include "apps/views_of.h"
#include "apps/stable_depth.h"
#include "apps/game_framegen.h"
#include "bridge/consumer.h"
#include "bridge/depth_lifecycle_log.h"
#include "bridge/route_trace.h"
#include "core/relief_scanner.h"
#include "bridge/surface_channel.h"
#include "apps/bubble_lab_panel.h"
#include "core/capture.h"
#include "core/auto_budget.h"
#include "core/layout.h"
#include "core/pacer.h"
#include "core/profile.h"
#include "relief/autocorrect.h"
#ifdef SJ3D_CUDA_GAPS
#include "relief/cuda_gap.h"
#endif
#include "relief/colour.h"
#include "relief/embedded_hud.h"
#include "relief/hud_route.h"
#include "apps/learned_memory.h"
#include "bridge/recipe_channel.h"
#include "relief/framegen.h"
#include "relief/interface.h"
#include "relief/interface_lift.h"
#include "relief/inertia.h"
#include "relief/layers.h"
#include "relief/packer.h"
#include "core/process.h"
#include "core/unreal_stereo.h"
#include "relief/relief.h"

#include <timeapi.h>

using namespace sj3d;

namespace {

double qpc_per_ms() {
    static const double value = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return double(f.QuadPart) / 1000.0;
    }();
    return value;
}

int64_t qpc() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

// The GPU time of the engine's own work, a few frames late.
class GpuTimer {
public:
    explicit GpuTimer(ID3D11Device* device) {
        const D3D11_QUERY_DESC clock = {D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
        const D3D11_QUERY_DESC stamp = {D3D11_QUERY_TIMESTAMP, 0};
        for (auto& s : sets_) {
            check(device->CreateQuery(&clock, &s.clock), "timer query");
            check(device->CreateQuery(&stamp, &s.begin), "timer query");
            check(device->CreateQuery(&stamp, &s.end), "timer query");
            for (auto& marker:s.markers)
                if (FAILED(device->CreateQuery(&stamp,&marker))) detailed_=false;
        }
    }
    const ReliefRenderer::Markers* markers() const {
        const auto& s=sets_[next_];
        return detailed_ && s.scene ? &s.markers : nullptr;
    }
    bool economy() const { return budget_.light(); }
    std::string report() const {
        if (!measured_) return "GPU passes: no completed stereo timestamps";
        char text[320];
        std::snprintf(text,sizeof text,
            "GPU passes: %s, %llu samples, mean ms setup %.3f, disparity %.3f, matte %.3f, left %.3f, right %.3f, transitions %u",
            economy()?"economy":"full",static_cast<unsigned long long>(measured_),
            totals_[0]/measured_,totals_[1]/measured_,totals_[2]/measured_,totals_[3]/measured_,
            totals_[4]/measured_,changes_);
        return text;
    }
    void begin(ID3D11DeviceContext* ctx, bool scene,double period,bool adapt) {
        Set& s = sets_[next_];
        if (s.pending) collect(ctx, s);
        s.scene = scene;
        s.period=period;
        s.adapt=adapt;
        s.light=economy();
        ctx->Begin(s.clock.Get());
        ctx->End(s.begin.Get());
    }
    void end(ID3D11DeviceContext* ctx) {
        Set& s = sets_[next_];
        ctx->End(s.end.Get());
        ctx->End(s.clock.Get());
        s.pending = true;
        next_ = (next_ + 1) % kSets;
    }
    double mean_ms() const { return count_ ? sum_ / count_ : 0.0; }
    double recent_ms() const { return recent_; }
    void reset() {
        sum_ = recent_ = 0;
        count_ = 0;
        samples_ = 0;
        totals_={};
        measured_=changes_=0;
        budget_.reset();
        for (auto& s : sets_) s.scene = false;
    }

private:
    static constexpr int kSets = 8;
    struct Set {
        ComPtr<ID3D11Query> clock, begin, end;
        ReliefRenderer::Markers markers;
        double period=0;
        bool pending = false, scene = false, adapt=false, light=false;
    };
    AutoBudget budget_;
    bool detailed_=true;
    std::array<double,5> totals_{};
    uint64_t measured_=0;
    unsigned changes_=0;
    void collect(ID3D11DeviceContext* ctx, Set& s) {
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT clock;
        UINT64 a = 0, b = 0;
        s.pending = false;
        constexpr UINT flags = D3D11_ASYNC_GETDATA_DONOTFLUSH;
        if (ctx->GetData(s.clock.Get(), &clock, sizeof clock, flags) != S_OK ||
            ctx->GetData(s.begin.Get(), &a, sizeof a, flags) != S_OK ||
            ctx->GetData(s.end.Get(), &b, sizeof b, flags) != S_OK ||
            clock.Disjoint || !clock.Frequency || b <= a)
            return;
        const double ms = double(b - a) * 1000.0 / double(clock.Frequency);
        sum_ += ms;
        ++count_;
        if (s.scene && detailed_) {
            UINT64 marks[6]={};
            bool valid=true;
            for (size_t i=0;i<6;++i) {
                if (ctx->GetData(s.markers[i].Get(),&marks[i],sizeof(UINT64),flags)!=S_OK ||
                    marks[i]<(i?marks[i-1]:a) || marks[i]>b) { valid=false; break; }
            }
            if (valid) {
                ++measured_;
                const double tick=1000.0/double(clock.Frequency);
                for (size_t i=0;i<5;++i) totals_[i]+=double(marks[i+1]-marks[i])*tick;
                // Eight frames can still be in flight when the policy changes.
                if (s.adapt && s.light==economy()) {
                    budget_.observe(ms,double(marks[5]-marks[2])*tick,s.period);
                    if (s.light!=economy()) ++changes_;
                }
            }
        }
        // A single slow picture (a shader reload, for instance) cannot set
        // the budget for the following ones. Flat pictures never set it.
        if (s.scene) {
            times_[samples_++ % times_.size()] = ms;
            if (samples_ >= times_.size()) {
                auto sorted = times_;
                std::sort(sorted.begin(), sorted.end());
                recent_ = sorted[sorted.size() / 2];
            }
        }
    }
    Set sets_[kSets];
    int next_ = 0, count_ = 0;
    std::array<double, 7> times_{};
    size_t samples_ = 0;
    double sum_ = 0, recent_ = 0;
};

// Only pairs actually reported by DXGI. Keep the two stages on the very
// same sample, and keep loading screens out of the gameplay figures.
struct Latency {
    double before = 0, after = 0;
    int late = 0, flat = 0;
    int flat_run=0, recoveries=0, longest=0;
    bool seen_scene=false;
    std::vector<double> ages;

    void add(Pacer::Sample s) {
        if (!s.scene) {
            ++flat;
            if (seen_scene) ++flat_run;
            return;
        }
        seen_scene=true;
        if (flat_run) {
            ++recoveries;
            longest=(std::max)(longest,flat_run);
            flat_run=0;
        }
        before += s.before;
        after += s.after;
        late += int(s.late);
        ages.push_back(s.before + s.after);
    }
    void report() {
        if (!ages.empty()) {
            const double n = double(ages.size());
            const auto p95 = ages.begin() + (ages.size() * 95 - 1) / 100;
            std::nth_element(ages.begin(), p95, ages.end());
            journal("    DXGI: %zu scenes, %.1f ms at pickup + %.1f ms to refresh = %.1f ms, "
                    "p95 %.1f ms, late %d, flat %d", ages.size(), before / n, after / n,
                    (before + after) / n, *p95, late, flat);
        } else {
            journal("    DXGI: no matched scene, flat %d", flat);
        }
        if (recoveries)
            journal("    DXGI: stereo restored %d times, longest interruption %d flat pictures",
                    recoveries,longest);
        recoveries=longest=0;
        before = after = 0;
        late = flat = 0;
        ages.clear();
    }
};

struct Stats {
    int shown = 0, missed = 0;
    double age_sum = 0, age_worst = 0, age_worst_lately = 0;
    void add(double age_ms, int skipped) {
        ++shown;
        missed += skipped;
        age_sum += age_ms;
        age_worst = (std::max)(age_worst, age_ms);
        age_worst_lately = (std::max)(age_worst_lately, age_ms);
    }
};

// The game keeps the card busy all the time, and our four milliseconds wait for their
// turn behind it: the picture then has to be taken much earlier, and is older when it is
// seen. For the whole program, "high" is as far as it is safe to go: above it, NVIDIA cards
// that plan their own work have been seen to hang. Our devices alone go higher.
std::string go_first(ID3D11Device* device) {
    using SetClass = LONG(APIENTRY*)(HANDLE, int);
    constexpr int kHigh = 4;                // D3DKMT_SCHEDULINGPRIORITYCLASS_HIGH
    LONG status = -1;
    if (const HMODULE gdi = GetModuleHandleW(L"gdi32.dll"))
        if (const auto set = reinterpret_cast<SetClass>(reinterpret_cast<void*>(
                GetProcAddress(gdi, "D3DKMTSetProcessSchedulingPriorityClass"))))
            status = set(GetCurrentProcess(), kHigh);
    const int priority = go_before_the_game(device);
    char text[96];
    std::snprintf(text, sizeof text, "before the game on the card: %s (priority %d, program %s)",
                  priority >= kBeforeTheGame ? "yes" : "not when it fills the card", priority,
                  status == 0 ? "high" : "ordinary");
    return text;
}

// What the keys change.
struct Controls {
    ReliefSettings relief;
    InterfaceSettings hud;
    HdrSettings hdr;
    bool hud_in_relief = false;   // H: left in the picture, as the game drew it
    bool hud_ocr = true;
    Signal signal = Signal::Sbs1080;
    std::optional<SignalLayout> desktop;
    bool full_quality = false;
    bool cuda_gaps = false;
    bool leia = false;         // display-dependent output, never a fixed HDMI timing
    LeiaTuning leia_tuning;
    bool leia_compare = false;
    bool katanga = false;
    bool sequential = false;
    int sequential_nudge = 0;        // asked by a key: tenths of a millisecond
    bool sequential_swap = false;    // asked by a key: the other eye first
    bool sequential_card = false;    // a key: white for the left eye, black for the right
    bool flat = false;         // 0: the plain picture in both eyes
    bool changed = true;       // redraw even without a new picture
    bool capture = false;
    bool incident = false;
    bool plane_adjusted = false, markers_adjusted = false;
    bool quit = false;
} controls;

// A game that draws its own two views, side by side: S, or the way it was started.
// What a key of the two eyes just did, in the player's language, until it is on the screen.
struct { bool french = false; std::optional<ScreenCard::Text> card; } views_told;

OwnViewsRoute& own_views() {
    static OwnViewsRoute route({[](const std::string& line) { journal("%s", line.c_str()); },
                                [](const std::string& line) {
                                    std::puts(line.c_str());
                                    std::fflush(stdout);
                                },
                                [](const OwnViewsNote& n) { views_told.card = views_card(n, views_told.french); }},
                               captures());
    return route;
}

struct SequentialPlan {
    std::wstring oled, clock;        // `clock` empty: no screen, a simulated beat
    double oled_period = 0, clock_period = 0;
    Shutter shutter;
    std::filesystem::path file;      // where the calibration is kept
    int ahead = SequentialOutput::kAhead;
    bool shared_light = true;        // false: refreshes lit whole, to compare
    bool row_short = false;          // the window leaves the screen's last row uncovered
    bool leap = false, boost = true;
    BeatOf ratio;
} sequential_plan;

bool fixed_output() {
    return controls.sequential || controls.leia || controls.katanga || controls.signal == Signal::FullSbs;
}

const char* output_name() {
    if (controls.katanga) return "katanga";
    if (controls.sequential) return "sequential";
    if (controls.desktop) return controls.desktop->name;
    return controls.leia ? "leiasr" : layout_of(controls.signal).name;
}

constexpr char kSequentialKeys[] =
    "sequential: Ctrl+Alt+End to quit | Ctrl+Alt+, and Ctrl+Alt+. move the glasses' offset  "
    "Ctrl+Alt+X the other eye first  Ctrl+Alt+T card (white left, black right)  Ctrl+Alt+0 flat  "
    "Ctrl+Alt+S the game's own two views, side by side: then Ctrl+Alt+left/right its horizon, "
    "Ctrl+Alt+up/down how far apart its eyes are (or, where the capture cannot frame them, "
    "fill the screen or the whole height), Ctrl+Alt+page up/down its interface";

constexpr char kKeys[] =
    "1 fp720  2 fp1080  3 tab1080  4 sbs1080  A anaglyph | up/down relief  "
    "left/right convergence  F it follows | page up/down interface depth  H interface in the "
    "relief | M info bubbles on what they cover  0 flat  L two layers  C capture  S the game's own two "
    "views, side by side  Esc quit";

// Fixed, or following: then it is a preference on top of what it finds.
void move_plane(float by) {
    ReliefSettings& r = controls.relief;
    if (r.follow) r.closer = std::clamp(r.closer * by, 0.2f, 5.0f);
    else r.convergence_q = std::clamp(r.convergence_q * by, 1e-5f, 1.0f);
}

void on_key(WPARAM key) {
    if (controls.leia && key == 'G' && controls.leia_tuning != LeiaTuning{}) {
        controls.leia_compare = !controls.leia_compare;
        controls.changed = true;
        return;
    }
    if (fixed_output() && ((key >= '1' && key <= '4') || key == 'A')) return;
    if (controls.sequential &&
        (key == VK_OEM_COMMA || key == VK_OEM_PERIOD || key == 'X' || key == 'T')) {
        if (key == 'T') controls.sequential_card = !controls.sequential_card;
        else if (key == 'X') controls.sequential_swap = !controls.sequential_swap;
        else controls.sequential_nudge += key == VK_OEM_COMMA ? -1 : 1;
        return;
    }
    if (own_views().key(key)) {
        controls.changed = true;
        return;
    }
    ReliefSettings& r = controls.relief;
    InterfaceSettings& hud = controls.hud;
    if (key == 'F' || key == VK_LEFT || key == VK_RIGHT) controls.plane_adjusted = true;
    if (key == 'M') controls.markers_adjusted = true;
    switch (key) {
        case '1': controls.signal = Signal::Fp720; break;
        case '2': controls.signal = Signal::Fp1080; break;
        case '3': controls.signal = Signal::Tab1080; break;
        case '4': controls.signal = Signal::Sbs1080; break;
        case 'A': controls.signal = Signal::Anaglyph; break;
        case 'L': r.two_layers = !r.two_layers; break;
        case 'F': r.follow = !r.follow; break;
        case '0': controls.flat = !controls.flat; break;
        case 'C': controls.capture = controls.incident = true; break;
        case 'H': controls.hud_in_relief = !controls.hud_in_relief; break;
        case 'O':
            controls.hud_ocr = !controls.hud_ocr;
            journal("HUD OCR %s",controls.hud_ocr ? "on" : "off");
            break;
        case 'M':
            hud.markers = !hud.markers;
            journal("Info bubbles: %s", hud.markers ? "on what they cover" : "with the interface");
            break;
        case VK_PRIOR: hud.depth = (std::min)(hud.depth + 0.001f, hud.limit); own_views().interface_moved(); break;
        case VK_NEXT: hud.depth = (std::max)(hud.depth - 0.001f, -hud.limit); own_views().interface_moved(); break;
        case VK_UP: r.relief = (std::min)(r.relief + 0.001f, 0.04f); break;
        case VK_DOWN: r.relief = (std::max)(r.relief - 0.001f, 0.0f); break;
        // Right: the screen plane moves away, the scene comes out.
        case VK_RIGHT: move_plane(1.0f / 1.05f); break;
        case VK_LEFT: move_plane(1.05f); break;
        case VK_END: if (fixed_output()) controls.quit = true; break;
        case VK_ESCAPE: controls.quit = true; break;
        default: return;
    }
    controls.changed = true;
    char plane[48];
    if (r.follow) std::snprintf(plane, sizeof plane, "follows, x%.2f", r.closer);
    else std::snprintf(plane, sizeof plane, "%.5f", r.convergence_q);
    std::printf("relief %.3f  convergence %s  interface %s%.3f  %s%s  signal %s\n", r.relief,
                plane, controls.hud_in_relief ? "IN THE RELIEF " : "", hud.depth,
                r.two_layers ? "two layers" : "hard cut", controls.flat ? "  FLAT" : "",
                output_name());
}

// The same keys, with Ctrl and Alt, work while the game has the keyboard.
constexpr UINT kEverywhere[] = {VK_UP, VK_DOWN, VK_LEFT, VK_RIGHT, VK_PRIOR, VK_NEXT,
                                '0',   'H',     'L',     'C',      'F', 'M', 'O', 'S', 'W'};

void listen_everywhere(HWND window) {
    if (controls.leia && controls.leia_tuning != LeiaTuning{} &&
        !RegisterHotKey(window, 'G', MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'G'))
        journal("LeiaSR: Ctrl+Alt+G already taken");
    if (fixed_output())
        RegisterHotKey(window, VK_END, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, VK_END);
    if (controls.sequential) {
        // The two keys right of M on a QWERTY keyboard, right of N on an AZERTY one.
        bool heard = true;
        const UINT keys[] = {VK_OEM_COMMA, VK_OEM_PERIOD, 'X', 'T'};
        for (const UINT key : keys)
            if (!RegisterHotKey(window, int(key), MOD_CONTROL | MOD_ALT |
                (key == 'X' || key == 'T' ? MOD_NOREPEAT : 0), key)) heard = false;
        if (!heard)
            std::printf("a key of the sequential output is taken by another program: the offset is "
                        "then set with --seq-offset\n");
    }
    int taken = 0;
    for (const UINT key : kEverywhere)
        if (!RegisterHotKey(window, int(key), MOD_CONTROL | MOD_ALT |
                            (key == 'M' || key == 'O' || key == 'S' || key == 'W' ? MOD_NOREPEAT : 0), key)) {
            ++taken;
            std::printf("Ctrl+Alt+%c (key %u) is taken by another program\n",
                        key >= '0' && key <= 'Z' ? char(key) : '?', key);
        }
    // Said where it is read afterwards: a key that does nothing leaves no other trace.
    if (taken)
        journal("Keys: %d of the Ctrl+Alt keys are taken by another program, another engine "
                "perhaps: they do nothing here", taken);
}

// Ctrl+C, or the console being closed: leave by the door, so that the screen gets
// its mode back.
std::atomic<bool> asked_to_stop = false;
HANDLE gone = nullptr;

BOOL WINAPI on_console(DWORD event) {
    asked_to_stop = true;
    if (event != CTRL_C_EVENT && event != CTRL_BREAK_EVENT) WaitForSingleObject(gone, 4000);
    return TRUE;
}

std::function<void()> at_end_of_session;

LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM w, LPARAM l) {
    switch (message) {
        case WM_KEYDOWN: on_key(w); return 0;
        case WM_HOTKEY: on_key(w); return 0;
        case WM_CLOSE: controls.quit = true; return 0;
        // Windows is being shut down: the screen's mode is in the registry, and there
        // will be no other moment to give it back.
        case WM_ENDSESSION:
            if (w && at_end_of_session) at_end_of_session();
            return 0;
        case WM_ERASEBKGND: return 1;
        default: return DefWindowProcW(window, message, w, l);
    }
}

// Full-SBS window capture needs all 3840 columns, even on a smaller desktop.
// Ordinary previews fit in 70% of the work area.
void fit_window(HWND window, const SignalLayout& l, const Screen* own) {
    if (own) {
        const RECT& r = own->place;
        const int rows = int(r.bottom - r.top);
        SetWindowPos(window, HWND_TOPMOST, r.left, r.top, r.right - r.left,
                     controls.sequential ? rows_of_output(rows, sequential_plan.row_short) : rows, SWP_NOACTIVATE);
        if (!controls.leia && !controls.sequential &&
            (own->width() != l.width || own->height() != l.height))
            std::printf("this screen is in %dx%d, the signal %s is %dx%d: it is stretched, "
                        "and the projector will not read it right\n",
                        own->width(), own->height(), l.name, l.width, l.height);
        return;
    }
    RECT desk = {};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &desk, 0);
    if (controls.signal == Signal::FullSbs) {
        if (controls.desktop) {
            if (!SetWindowPos(window, HWND_TOPMOST, 0, 0, controls.desktop->width,
                              controls.desktop->height, SWP_NOACTIVATE))
                throw GpuError("Full-SBS desktop placement failed");
        } else {
            RECT client{};
            if (!SetWindowPos(window, nullptr, (desk.left + desk.right - l.width) / 2,
                              (desk.top + desk.bottom - l.height) / 2, l.width, l.height,
                              SWP_NOZORDER | SWP_NOACTIVATE) ||
                !GetClientRect(window, &client) || client.right != l.width || client.bottom != l.height)
                throw GpuError("Full-SBS window placement failed");
        }
        return;
    }
    const double scale = (std::min)({0.7 * (desk.right - desk.left) / l.width,
                                     0.7 * (desk.bottom - desk.top) / l.height, 1.0});
    RECT r = {0, 0, LONG(std::lround(l.width * scale)),
              LONG(std::lround(l.height * scale))};
    AdjustWindowRect(&r, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE);
    SetWindowPos(window, nullptr, 0, 0, r.right - r.left, r.bottom - r.top,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

// Everything that lives on one graphics card.
struct Stage {
    Gpu gpu;
    LUID adapter;
    ShaderLibrary shaders;
    std::filesystem::file_time_type stamp;
    std::unique_ptr<ReliefRenderer> relief;
    std::unique_ptr<AdaptiveRelief> inertia;
    std::unique_ptr<InterfaceLayer> hud;
    std::unique_ptr<LayerProbe> layers;
    unsigned layer_reports = 0;
    std::optional<LayerAnalysis> layer_sample;
    LayerChoice applied_layers;
    std::unique_ptr<EmbeddedHud> embedded;
    LearnedMemory* lessons = nullptr;       // of the game being shown
    std::unique_ptr<AutoCorrect> autocorrect;
    bool steady = true;
#ifdef SJ3D_CUDA_GAPS
    std::unique_ptr<CudaGap> gaps;
    unsigned gap_pairs = 0;
    bool last_gap = false;
    void start_gaps() {
        gaps.reset();
        if (!controls.cuda_gaps || gpu.warp) return;
        try {
            gaps = std::make_unique<CudaGap>(gpu.device.Get(), shaders);
            journal("CUDA stereo: ready on the rendering adapter");
        } catch (const std::exception& e) {
            journal("CUDA stereo unavailable: %s", e.what());
        }
    }
#endif
    std::filesystem::path correction_file;
    double frame_budget = 1000.0 / 60;
    bool embedded_failed = false;
    bool native_reported = false;
    std::unique_ptr<ColourConverter> colour;
    std::unique_ptr<FrameGenerator> generator;
    FrameCadence cadence;
    int64_t real_due = 0;
    unsigned midpoints = 0, originals = 0;
    int history_kind = -1;
    int64_t last_draw = 0, last_interface = 0;
    std::unique_ptr<Packer> packer;
    std::unique_ptr<OwnViewsPictures> two_views;  // of a game that draws them itself
    std::unique_ptr<InterfaceLift> lift;          // its interface, blended over them
    bool lift_failed = false;                     // said once, and done without
    bool views_log_wanted = false;                // the capture is to say what the game draws
    bool halves_shown = false;
    CalibrationDisplay calibration_display;
    ScreenCard key_card;                          // over it, for a moment
    GpuTimer timer;
    ComPtr<IDXGISwapChain2> chain;
    HANDLE can_present = nullptr;
    Signal signal = Signal::Anaglyph;
    std::unique_ptr<LeiaOutput> leia;
    std::unique_ptr<KatangaOutput> katanga;
    std::unique_ptr<SequentialOutput> sequential;
    // The glasses beaten by a Leap Motion on the screen's own refreshes. After the
    // output, whose clocks it reads: gone before it.
    std::unique_ptr<LeapGlasses> leap;
    unsigned weaves = 0;

    static LUID luid_of(ID3D11Device* device) {
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> adapter;
        DXGI_ADAPTER_DESC desc = {};
        check(device->QueryInterface(IID_PPV_ARGS(&dxgi)), "IDXGIDevice");
        check(dxgi->GetAdapter(&adapter), "GetAdapter");
        check(adapter->GetDesc(&desc), "GetDesc");
        return desc.AdapterLuid;
    }

    ShutterDisplay display;
    void open_shutter(HWND window, const Screen* panel, ShutterDisplay next) {
        if (sequential) {
            sequential_plan.shutter = sequential->shutter();
            leap.reset(); // the pilot reads the presenter's clock
            sequential.reset();
            can_present = nullptr;
        }
        display = next;
        const auto start = [&](bool hdr) {
            const SequentialPlan& plan = sequential_plan;
            if (hdr) colour->prepare_scrgb(shaders);
            auto oled = std::make_unique<VBlankClock>(plan.oled.c_str(), plan.oled_period, 0.05);
            const VBlankClock* const screen = oled.get();
            auto clock = plan.leap ? VBlankClock::divided(*screen, plan.ratio)
                         : plan.clock.empty()
                             ? VBlankClock::simulated(plan.clock_period)
                             : std::make_unique<VBlankClock>(plan.clock.c_str(), plan.clock_period, 0.2);
            auto* leap_beat = clock.get();
            if (plan.leap) {
                leap_beat->silence(true);   // until the glasses follow
            }
            sequential = std::make_unique<SequentialOutput>(
                gpu.device.Get(), window, panel->width(), panel->height(), std::move(oled), std::move(clock),
                plan.shutter, plan.ahead, plan.shared_light, hdr);
            if (plan.leap)
                leap = std::make_unique<LeapGlasses>(
                    leap_over_usb(leap_emitter(captures(), program_folder())),
                    [screen, count = plan.ratio] { return divided(screen->now(), count); });
            if (leap) {
                leap_beat->follow(leap->followed());
                leap_beat->silence(false);
            }
            // Nothing is presented before the first pair of eyes.
            sequential->suspend();
            can_present = sequential->beat();
        };
        try {
            start(next.hdr);
        } catch (const GpuError& error) {
            if (!next.hdr) throw;
            journal("sequential: HDR refused (%s), falling back to SDR", error.what());
            start(false);
        }
        journal("sequential: %s, Windows white %.0f nits, peak %.0f nits, SDR boost %s",
                sequential->hdr() ? "FP16 scRGB" : "SDR", next.white, next.peak,
                sequential_plan.boost ? "enabled" : "off");
    }

    void tune_leia(bool opening) {
        const auto next = controls.leia_compare ? LeiaTuning{} : controls.leia_tuning;
        if (!opening && next == leia->tuning()) return;
        const bool available = leia->adjustable();
        if (opening) {
            const auto& d = leia->defaults();
            journal("LeiaSR: panel defaults %s, mode %d static %.7g dynamic %.7g contrast %.5g",
                    available ? "available" : "unavailable", d.mode, d.fixed, d.dynamic, d.contrast);
        }
        leia->configure(next, shaders);
        const auto& p = leia->applied();
        if (leia->adjustable())
            journal("LeiaSR: mode %d static %.7g dynamic %.7g contrast %.5g", p.mode, p.fixed, p.dynamic, p.contrast);
        else if (available)
            journal("LeiaSR: panel rejected settings, requested defaults and disabled further writes");
        journal("LeiaSR: %s, SDR squeeze %.3f black lift %.3f",
                controls.leia_compare ? "comparison" : "profile", next.squeeze, next.lift);
        if (opening || available != leia->adjustable()) {
            std::puts(leia->adjustable() ? "SYPLAY LEIA PANEL" : "SYPLAY LEIA IMAGE");
            std::fflush(stdout);
        }
    }

    Stage(HWND window, bool warp, const LUID* on, Signal first, const Screen* panel,
          LeiaPtr device)
        : gpu(make_gpu(warp, on)),
          adapter(luid_of(gpu.device.Get())),
          stamp(shaders.stamp()),
          relief(std::make_unique<ReliefRenderer>(gpu.device.Get(), shaders)),
          hud(std::make_unique<InterfaceLayer>(gpu.device.Get(), shaders)),
          layers(std::make_unique<LayerProbe>(gpu.device.Get(), shaders)),
          colour(std::make_unique<ColourConverter>(gpu.device.Get(), shaders)),
          packer(std::make_unique<Packer>(gpu.device.Get(), shaders)),
          timer(gpu.device.Get()),
          signal(first) {
        if (controls.relief.bubbles) relief->prepare_bubbles();
        if (controls.sequential) {
            // Compile before the first capture so the game cannot fill the bridge while we wait.
            relief->prepare_steady();
            open_shutter(window, panel, shutter_display(sequential_plan.oled.c_str()));
#ifdef SJ3D_CUDA_GAPS
            start_gaps();
#endif
            return;
        }
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> card;
        ComPtr<IDXGIFactory2> factory;
        check(gpu.device.As(&dxgi), "IDXGIDevice");
        check(dxgi->GetAdapter(&card), "GetAdapter");
        check(card->GetParent(IID_PPV_ARGS(&factory)), "IDXGIFactory2");
        const SignalLayout& l = controls.desktop ? *controls.desktop : layout_of(signal);
        DXGI_SWAP_CHAIN_DESC1 desc = {};
        desc.Width = panel ? panel->width() : l.width;
        desc.Height = panel ? panel->height() : l.height;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.Scaling = panel ? DXGI_SCALING_NONE : DXGI_SCALING_STRETCH;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        desc.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
        ComPtr<IDXGISwapChain1> made;
        check(factory->CreateSwapChainForHwnd(gpu.device.Get(), window, &desc, nullptr,
                                              nullptr, &made),
              "the window's swap chain");
        factory->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER);
        check(made.As(&chain), "IDXGISwapChain2");
        check(chain->SetMaximumFrameLatency(1), "frame latency");
        if (panel) {
            leia = std::make_unique<LeiaOutput>(std::move(device), gpu.ctx.Get(), window, panel->place);
            tune_leia(true);
        }
        if (controls.katanga)
            katanga = std::make_unique<KatangaOutput>(gpu.ctx.Get(), shaders);
        can_present = chain->GetFrameLatencyWaitableObject();
        if (!can_present) throw GpuError("no frame latency waitable object");
#ifdef SJ3D_CUDA_GAPS
        start_gaps();
#endif
    }
    ~Stage() {
        if (can_present && !sequential) CloseHandle(can_present);
    }
    Stage(const Stage&) = delete;
    Stage& operator=(const Stage&) = delete;

    void finish_corrections() {
        if (!autocorrect) return;
        try {
            const auto decisions = autocorrect->take_decisions();
            if (!decisions.empty()) journal("AutoCorrect decisions: %s", decisions.c_str());
            if (!autocorrect->save()) journal("AutoCorrect: memory not saved");
        } catch (const std::exception& e) {
            journal("AutoCorrect: memory unavailable (%s)",e.what());
        }
        autocorrect.reset();
    }

    void start_corrections(const std::filesystem::path& file) {
        finish_corrections();
        try {
            correction_file = file;
            autocorrect = std::make_unique<AutoCorrect>(gpu.device.Get(), shaders, file);
            journal("AutoCorrect: observing original pairs, %s",file.empty()?"session only":"local memory");
        } catch (const std::exception& e) {
            journal("AutoCorrect unavailable: %s",e.what());
        }
    }

    void start_inertia() {
        try {
            inertia=std::make_unique<AdaptiveRelief>(gpu.device.Get(),shaders);
            journal("Relief inertia: binary lock, measured acquisition, 150 ms tracking, 180 ms maximum in bursts");
        } catch (const std::exception& e) {
            inertia.reset();
            journal("Relief inertia unavailable: %s",e.what());
        }
    }

    void reset_history() {
        if (inertia) inertia->reset();
        if (autocorrect) autocorrect->reset();
        cadence.reset();
        if (generator) generator->reset();
        real_due = 0;
        history_kind = -1;
    }

    void disable_framegen(const GpuError& error) {
        reset_history();
        generator.reset();
        journal("FrameGen unavailable: %s",error.what());
        std::puts("SYPLAY FRAMEGEN UNAVAILABLE");
        std::fflush(stdout);
    }

    void set_signal(Signal next) {
        if (next == signal) return;
        if (embedded) embedded->reset();
        signal = next;
        const SignalLayout& l = layout_of(signal);
        gpu.ctx->ClearState();
        check(chain->ResizeBuffers(0, l.width, l.height, DXGI_FORMAT_UNKNOWN,
                                   DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT),
              "ResizeBuffers");
    }

    // A shader being edited: the old one stays until the new one compiles.
    bool reload() {
        const auto now = shaders.stamp();
        if (now == stamp) return false;
        stamp = now;
        try {
            auto r = std::make_unique<ReliefRenderer>(gpu.device.Get(), shaders);
            if (controls.relief.bubbles) r->prepare_bubbles();
            auto p = std::make_unique<Packer>(gpu.device.Get(), shaders);
            auto h = std::make_unique<InterfaceLayer>(gpu.device.Get(), shaders);
            auto probe = std::make_unique<LayerProbe>(gpu.device.Get(), shaders);
            if (layers) probe->reset(layers->choice());
            auto c = std::make_unique<ColourConverter>(gpu.device.Get(), shaders);
            if (generator) generator = std::make_unique<FrameGenerator>(gpu.device.Get(), shaders);
            reset_history();
            embedded.reset();
            if (lessons) lessons->detach();
            embedded_failed = false;
            relief = std::move(r);
            if (inertia) start_inertia();
            packer = std::move(p);
            hud = std::move(h);
            layers = std::move(probe);
            layer_reports = 0;
            colour = std::move(c);
            if (autocorrect) start_corrections(correction_file);
#ifdef SJ3D_CUDA_GAPS
            start_gaps();
#endif
            std::printf("shaders reloaded\n");
            return true;
        } catch (const GpuError& e) {
            std::printf("shaders kept as they were: %s\n", e.what());
            return false;
        }
    }

    // How many pixels an eye of the output really has: what a game may draw exactly.
    // The fast screen's; the main screen's for what is read from a texture or woven; a
    // 720 or 1080 picture for the projectors, squeezed or not, and for Full-SBS; half of
    // the desktop when Full-SBS is laid on it.
    ViewSize eye_of_output() const {
        if (sequential) return {uint32_t(sequential->width()), uint32_t(sequential->height())};
        if (katanga || leia)
            return {uint32_t(GetSystemMetrics(SM_CXSCREEN)), uint32_t(GetSystemMetrics(SM_CYSCREEN))};
        const Rect eye = whole_eye(signal, controls.desktop ? &*controls.desktop : nullptr);
        return {uint32_t(eye.w), uint32_t(eye.h)};
    }

    void draw(const BridgeFrame& frame, const ReliefSettings& settings,
              ID3D11RenderTargetView* target, double refresh_ms = 0, bool original = false) {
        const DepthLayout layout(frame.info.reversed_depth, frame.info.own_from,
                                 frame.info.own_to);
        const bool apart = (frame.clean || frame.layer) && !frame.info.flat &&
                           !controls.flat && !controls.hud_in_relief;
        if (apart && !native_reported) {
            journal("Native HUD: %s",frame.clean ? "scene before interface" : "separate layer");
            native_reported = true;
        }
        // A floating-point picture that says nothing of itself is scRGB.
        ColorSpace space = frame.info.color_space;
        if (frame.color_format == DXGI_FORMAT_R16G16B16A16_FLOAT && space == ColorSpace::Sdr)
            space = ColorSpace::ScRgb;
        const bool hdr_scene = sequential && sequential->hdr() && space != ColorSpace::Sdr;
        const auto convert = [&](ID3D11ShaderResourceView* view, int slot) {
            return hdr_scene ? colour->to_scrgb(gpu.ctx.Get(), view, space, display.white, slot)
                             : colour->to_sdr(gpu.ctx.Get(), view, space, controls.hdr, slot);
        };
        // The game's interface alone, beside a picture that came without it: laid whole
        // over each eye of a game's own two views; laid back as it was otherwise.
        OwnViewsRoute& own = own_views();
        InterfaceOver over{frame.over.Get(), own.halves.interface_nits, controls.hud.depth};
        // Or blended straight over them, as on an ordinary screen: the picture came with it
        // and without it, and the difference is the interface.
        bool lifted = false;
        if (own.on && !over.layer && frame.clean && space == ColorSpace::Sdr) {
            // Without it there is still a picture: half an interface in each eye.
            try {
                if (!lift && !lift_failed)
                    lift = std::make_unique<InterfaceLift>(gpu.device.Get(), shaders);
                if (lift)
                    over.layer = lift->layer(gpu.ctx.Get(), frame.color.Get(), frame.clean.Get());
            } catch (const std::exception& e) {
                // A card that is gone is not the interface's affair: begun again above.
                if (FAILED(gpu.device->GetDeviceRemovedReason())) throw;
                lift.reset(), lift_failed = true, over.layer = nullptr;
                gpu.ctx->ClearState();
                journal("Interface: it cannot be taken back from the picture, and stays in it: %s", e.what());
            }
            lifted = over.layer != nullptr;
        }
        if (!two_views) two_views = std::make_unique<OwnViewsPictures>(gpu.device.Get(), shaders);
        if (two_views->interface_seen(own, over.layer != nullptr, !frame.info.flat, over, lifted))
            views_log_wanted = true;
        ID3D11ShaderResourceView* const whole = [&] {
            ID3D11ShaderResourceView* const picture =
                convert(lifted ? frame.clean.Get() : frame.color.Get(), 0);
            if (!over.layer || own.on) return picture;
            return two_views->laid(gpu.ctx.Get(), picture, over);
        }();
        ID3D11ShaderResourceView* const clean =
            !apart ? nullptr
            : frame.clean
                ? convert(frame.clean.Get(), 1)
                : hud->under(gpu.ctx.Get(), whole, frame.layer.Get(), controls.hud);
        const int64_t now = qpc();
        const double since = double(now - last_draw) / qpc_per_ms();
        last_draw = now;
        if (own.on) {
            // Two views the game drew: no depth is read, nothing of the one-picture
            // path may carry over to the picture that follows it.
            if (!halves_shown) {
                relief->restart();
                reset_history();
                hud->restart();
                if (embedded) embedded->reset();
                halves_shown = true;
            }
            OwnViewsPictures::Frame two;
            two.whole = whole;
            two.over = over;
            two.lifted = lifted;
            two.scene = !frame.info.flat;
            two.flat = controls.flat;
            two.output = eye_of_output();
            // The fast screen shows an eye as it is; and views asked at the eye's own size
            // are not enlarged on the way.
            if (sequential || own.exact)
                two.eye_width = two.output.width, two.eye_height = two.output.height;
            two.now_ms = double(now) / qpc_per_ms();
            two_views->draw(gpu.ctx.Get(), own, two);
            show(frame, target, hdr_scene, two_views->eye(0), two_views->eye(1),
                 two_views->eye_linear(0), two_views->eye_linear(1), now);
            return;
        }
        halves_shown = false;
        // A missing map pauses convergence. Flat slots may have stale bytes.
        ReliefSettings s = settings;
        if (since > 500.0) relief->restart();
        auto* scene = apart ? clean : whole;
        auto* z = frame.info.flat ? nullptr : frame.depth.Get();
        bool linear_hud=false;
        applied_layers={};
        layer_sample.reset();
        if (layers && z && !frame.info.flat && !s.excluded_region && s.relief>0) {
            const auto prior=layers->choice();
            try {
                const auto source=!apart ? LayerSource::Composite :
                                  frame.clean ? LayerSource::Clean : LayerSource::Alpha;
                layer_sample=layers->tick(gpu.ctx.Get(),whole,z,
                    source==LayerSource::Clean ? clean : frame.layer.Get(),source,
                    layout.reversed,space==ColorSpace::Sdr,frame.info.frame_id,double(now)/qpc_per_ms());
                const auto choice=layers->choice();
                z=layers->orient(gpu.ctx.Get(),z,choice.flip_y);
                linear_hud=source==LayerSource::Clean && space==ColorSpace::Sdr && choice.linear;
                applied_layers={choice.flip_y,linear_hud};
                if (layer_sample && (layer_reports++<3 || prior!=choice))
                    journal("%s. Applied: depth %s, HUD %s",layer_sample->report().c_str(),
                            choice.flip_y?"flip Y":"upright",linear_hud?"linear":"encoded");
            } catch (const std::exception& e) {
                journal("Layer analysis disabled: %s",e.what());
                layers.reset();
            }
            if (!layers || prior!=layers->choice()) {
                reset_history();
                relief->restart();
                hud->restart();
                if (embedded) embedded->reset();
            }
        }
        const auto route = hud_route(apart,native_reported,!controls.hud_in_relief && !embedded_failed,
                                     !frame.info.flat && !s.excluded_region && z && s.relief > 0);
        const bool infer = route.separate, detect = route.separate || route.observe;
        const auto remember = [&](EmbeddedHud* eyes) {
            if (lessons && lessons->picture(eyes,frame.width,frame.height))
                journal("Learned game: %u interface cells, %s depth recipe",lessons->hud().count(1),
                        lessons->recipe().valid() ? "a" : "no");
        };
        if (!detect) remember(nullptr);
        if (detect) {
            try {
                if (!embedded) {
                    embedded = std::make_unique<EmbeddedHud>(gpu.device.Get(),shaders);
                    journal("Embedded HUD: analysing composited images");
                }
                if (since > 2000) embedded->reset();
                embedded->set_text_assist(controls.hud_ocr,shaders);
                remember(embedded.get());
                // A flat picture still tells what stays still on the screen.
                if (infer) scene = embedded->separate(gpu.ctx.Get(),whole,z,layout.reversed,frame.info.frame_id);
                else embedded->observe(gpu.ctx.Get(),whole,frame.info.frame_id);
            } catch (const GpuError& e) {
                embedded_failed = true;
                embedded.reset();
                journal("Embedded HUD disabled: %s",e.what());
            }
        } else if (embedded) embedded->reset();
        if (lessons) {
            lessons->tick(gpu.ctx.Get(),embedded.get(),double(now)/qpc_per_ms());
            if (const auto why=lessons->trouble(); !why.empty()) journal("Learned game not saved: %s",why.c_str());
        }
        const bool protected_hud = infer && embedded;
        // Only a newly acquired original may advance the history. Repaints,
        // captures and the second presentation of B must never feed back.
        if (generator && refresh_ms > 0) {
            const int kind = int(space)*4 + (apart ? (frame.clean ? 1 : 2) : protected_hud ? 3 : 0);
            if (history_kind != kind || since > 150) reset_history();
            history_kind = kind;
            if (frame.info.flat || !z || s.relief <= 0) {
                reset_history();
            } else {
                using Action = FrameCadence::Action;
                const auto action = cadence.next(frame.info.frame_id,
                    double(frame.info.qpc)/qpc_per_ms(),refresh_ms);
                const bool room = !real_due && timer.recent_ms() < cadence.delay_ms()*.8;
                real_due = 0;
                if (action == Action::Skip) generator->reset();
                else try {
                    if (generator->push(gpu.ctx.Get(),scene,z,layout,room && action==Action::Interpolate)) {
                        scene = generator->color().srv.Get();
                        z = generator->depth().srv.Get();
                        original = false;
                        real_due = now + int64_t((cadence.delay_ms()-.3*refresh_ms)*qpc_per_ms());
                        if (!midpoints) journal("FrameGen: NVIDIA Optical Flow 5.0 active");
                        ++midpoints;
                    }
                } catch (const GpuError& e) {
                    disable_framegen(e);
                }
            }
        }
        s.economy=timer.economy() && s.two_layers && !s.fixed_point;
        // A generated midpoint has no independent capture or source time.
        // Keep both halves of a generated pair on the same legacy path.
        s.bubbles = s.bubbles && !generator;
        if(applied_layers.flip_y || !s.bubbles || frame.info.flat || !z)s.surfaces=nullptr;
        // Use the same unaltered guide on either side of an exclusion.
        // Toggling embedded HUD separation must not restart all 12 regions.
        const unsigned source_kind = unsigned(space)*4 +
            (apart ? (frame.clean ? 1u : 2u) : protected_hud && !s.regional ? 3u : 0u);
        // A generated picture sits between two trembles: it has none of its own.
        s.steady = steady && !generator;
        AdaptiveRelief* pursuit=nullptr;
        if (inertia) {
            // A user-requested 2D view, uncertified mask, or generated
            // midpoint must never be treated as a loss of scene depth.
            if (original && since>180) inertia->reset();
            if (generator || controls.flat || !(controls.relief.relief>0) ||
                s.excluded_region || s.double_exclusion || s.fixed_point ||
                (!frame.info.flat && (!z || !(s.relief>0)))) {
                inertia->reset();
            } else try {
                using Hud=AdaptiveRelief::Hud;
                inertia->begin(frame.info.frame_id,double(frame.info.qpc)/qpc_per_ms(),
                    !frame.info.flat,unsigned(space),timer.recent_ms(),frame_budget,
                    frame.width,frame.height,whole,
                    apart ? Hud::Native : protected_hud ? Hud::Embedded : Hud::None,frame.info.relayed,original);
                pursuit=inertia.get();
            } catch (const std::exception& e) {
                journal("Relief inertia disabled: %s",e.what());
                inertia.reset();
            }
        }
        relief->render(gpu.ctx.Get(), scene, z, layout, s, float(since),timer.markers(),
                       {frame.info.frame_id, double(frame.info.qpc)/qpc_per_ms(),source_kind,original},
                       s.regional && !apart ? whole : nullptr,pursuit);
#ifdef SJ3D_CUDA_GAPS
        // Only refine a protected stereo pair. Keep the same path for both
        // halves of a frame-generation sequence. AutoCorrect observes the
        // result and remains the last repair before HUD composition.
        bool refined = false;
        if (!hdr_scene && gaps && !generator && z && !s.excluded_region && !frame.info.flat && !controls.flat && s.relief > 0 &&
            s.two_layers && !s.fixed_point && !s.economy && !controls.hud_in_relief &&
            (apart || protected_hud)) {
            try {
                gaps->process(gpu.ctx.Get(), *relief, s,
                              protected_hud ? embedded->scene().srv.Get() : nullptr);
                refined = true;
                if (++gap_pairs == 1) journal("CUDA stereo: first pair processed");
            } catch (const std::exception& e) {
                gpu.ctx->ClearState();
                gaps.reset();
                journal("CUDA stereo disabled: %s", e.what());
            }
        }
        if (last_gap != refined && autocorrect) autocorrect->reset();
        last_gap = refined;
#endif
        if (autocorrect) {
            // AutoCorrect stores sampled colours in packed eight-bit channels.
            if (hdr_scene || !z || frame.info.flat || s.excluded_region || s.relief <= 0 || !s.two_layers || s.fixed_point ||
                controls.hud_in_relief || (!apart && !protected_hud)) {
                autocorrect->reset();
            } else try {
                const unsigned kind = (s.economy?256u:0u) + unsigned(space)*16 + (layout.reversed ? 8u : 0u) +
                    (applied_layers.flip_y ? 4u : 0u) + (apart ? (frame.clean ? 1u : 2u) : 0u);
                autocorrect->process(gpu.ctx.Get(),
                    {whole, z, protected_hud ? embedded->scene().srv.Get() : nullptr,
                     relief->disparity().srv.Get(), relief->eye(0), relief->eye(1),
                     frame.info.frame_id, double(now)/qpc_per_ms(), kind, s.relief, original},
                    gpu.warp || timer.recent_ms() < frame_budget * .8);
            } catch (const std::exception& e) {
                journal("AutoCorrect disabled: %s",e.what());
                gpu.ctx->ClearState();
                autocorrect.reset();
            }
        }
        if (protected_hud) embedded->restore(gpu.ctx.Get(),whole,*relief);
        if (apart) {
            const double without = double(now - last_interface) / qpc_per_ms();
            if (without > 500.0) hud->restart();
            auto mode=controls.hud;
            mode.linear_hud=linear_hud;
            hud->render(gpu.ctx.Get(), whole, clean, *relief, mode, float(without));
            last_interface = now;
        }
        show(frame, target, hdr_scene, apart ? hud->eye(0) : relief->eye(0),
             apart ? hud->eye(1) : relief->eye(1),
             apart ? hud->eye_linear(0) : relief->eye_linear(0),
             apart ? hud->eye_linear(1) : relief->eye_linear(1), now);
    }

    // Two finished eyes, to whichever output the player chose.
    void show(const BridgeFrame& frame, ID3D11RenderTargetView* target, bool hdr_scene,
              const Texture& left_eye, const Texture& right_eye,
              ID3D11ShaderResourceView* left, ID3D11ShaderResourceView* right, int64_t now) {
        calibration_display.draw(gpu, left_eye, right_eye, double(now)/qpc_per_ms());
        if (const auto card = std::exchange(views_told.card, {})) key_card.set(*card, 2500);
        key_card.draw(gpu, left_eye, right_eye, double(now)/qpc_per_ms());
        if (leia) {
            tune_leia(false);
            leia->update(left_eye, right_eye);
        }
        else if (sequential) {
            float gain = 1;
            if (sequential->hdr() && !hdr_scene) {
                const auto& plan = sequential_plan;
                const Shutter timing = sequential->shutter();
                const float white = display.white > 0 ? display.white : 80.0f;
                left = colour->to_scrgb(gpu.ctx.Get(), left, ColorSpace::Sdr, white, 0);
                right = colour->to_scrgb(gpu.ctx.Get(), right, ColorSpace::Sdr, white, 1);
                gain = display.gain(plan.boost && (plan.leap || !plan.clock.empty()),
                                    beat_ms(plan.clock_period, timing) / plan.oled_period, timing.lit);
            }
            sequential->update(gpu.ctx.Get(), left, right, double(frame.info.qpc)/qpc_per_ms(), gain);
        }
        else if (katanga) {
            const auto* previous = katanga->pair();
            katanga->update(left_eye, right_eye);
            if (previous != katanga->pair()) {
                D3D11_TEXTURE2D_DESC desc{};
                katanga->pair()->GetDesc(&desc);
                journal("Katanga: Full-SBS %ux%u BGRA8 on adapter %08lx:%08lx",
                        desc.Width, desc.Height, DWORD(adapter.HighPart), adapter.LowPart);
                std::printf("SYPLAY KATANGA %u %u\n", desc.Width, desc.Height);
                std::fflush(stdout);
            }
            // Both channels from the same eye give a mono desktop preview.
            if (target) packer->render(gpu.ctx.Get(), target, Signal::Anaglyph, left, left);
        }
        else packer->render(gpu.ctx.Get(), target, signal, left, right,
                            controls.desktop ? &*controls.desktop : nullptr);
    }

    // What the screen says of its refreshes, and of the pictures made for them.
    bool learn(Pacer& pacer, Latency& latency) {
        DXGI_FRAME_STATISTICS s = {};
        if (FAILED(chain->GetFrameStatistics(&s)) || !s.SyncQPCTime.QuadPart) return false;
        const bool changed = pacer.saw_refresh(s.SyncRefreshCount,
                                               double(s.SyncQPCTime.QuadPart) / qpc_per_ms());
        if (auto sample = pacer.displayed(s.PresentCount, s.PresentRefreshCount, timer.recent_ms()))
            latency.add(*sample);
        return changed;
    }

    HRESULT present(const BridgeFrame* frame, const ReliefSettings& settings, UINT interval,
                    bool refresh_pair, double refresh_ms, bool original) {
        if (sequential) {
            // The pair is handed over; the output shows it at the glasses' next beat.
            if (frame && refresh_pair) {
                timer.begin(gpu.ctx.Get(), !frame->info.flat && settings.relief > 0 && frame->depth,
                            frame_budget, !controls.full_quality && settings.two_layers &&
                                          !settings.fixed_point && original);
                draw(*frame, settings, nullptr, refresh_ms, original);
                timer.end(gpu.ctx.Get());
                // No Present here to send the timer's last stamp to the card: left
                // waiting, it would count the whole time until the next pair.
                gpu.ctx->Flush();
            }
            return S_OK;
        }
        // A busy or minimized desktop preview must never pace the VR stream.
        ComPtr<ID3D11RenderTargetView> target;
        if (!katanga || WaitForSingleObject(can_present, 0) == WAIT_OBJECT_0) {
            ComPtr<ID3D11Texture2D> back;
            check(chain->GetBuffer(0, IID_PPV_ARGS(&back)), "GetBuffer");
            D3D11_RENDER_TARGET_VIEW_DESC view = {};
            view.Format = leia ? DXGI_FORMAT_R8G8B8A8_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
            view.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
            check(gpu.device->CreateRenderTargetView(back.Get(), &view, &target), "target");
        }
        if (frame) {
            if (refresh_pair) {
                timer.begin(gpu.ctx.Get(), !frame->info.flat && settings.relief > 0 && frame->depth,
                            frame_budget,!gpu.warp && !controls.full_quality && settings.two_layers &&
                                         !settings.fixed_point && original);
                draw(*frame, settings, target.Get(), refresh_ms, original);
            }
            if (leia) {
                leia->present(target.Get());
                ++weaves;
            }
            if (refresh_pair) timer.end(gpu.ctx.Get());
        } else if (target) {
            const float black[4] = {0, 0, 0, 1};
            gpu.ctx->ClearRenderTargetView(target.Get(), black);
        }
        if (katanga) {
            if (!target) {
                gpu.ctx->Flush(); // submit the timer's end timestamp as well
                return S_OK;
            }
            const HRESULT result = chain->Present(0, DXGI_PRESENT_DO_NOT_WAIT);
            return result == DXGI_ERROR_WAS_STILL_DRAWING || result == DXGI_STATUS_OCCLUDED ? S_OK : result;
        }
        return chain->Present(interval, 0);
    }

    void dump(const BridgeFrame& frame, const ReliefSettings& settings,
              const std::filesystem::path& path) {
        if (leia || katanga) {
            const auto capture_pair = leia ? leia->capture() : ComPtr<ID3D11Texture2D>{};
            auto* pair = leia ? capture_pair.Get() : katanga->pair();
            if (!pair) return;
            D3D11_TEXTURE2D_DESC desc{};
            pair->GetDesc(&desc);
            auto pixels = read_back(gpu.device.Get(), gpu.ctx.Get(), pair);
            if (katanga)
                for (size_t i = 0; i < pixels.size(); i += 4) std::swap(pixels[i], pixels[i + 2]);
            save_png(path, desc.Width, desc.Height, pixels.data());
            return;
        }
        const SignalLayout& l = controls.desktop ? *controls.desktop : layout_of(signal);
        const Texture out = make_texture(gpu.device.Get(), l.width, l.height,
                                         DXGI_FORMAT_R8G8B8A8_UNORM_SRGB,
                                         D3D11_BIND_RENDER_TARGET);
        draw(frame, settings, out.rtv.Get());
        save_png(path, l.width, l.height,
                 read_back(gpu.device.Get(), gpu.ctx.Get(), out.tex.Get()).data());
    }
};

ReliefSettings effective(const std::optional<BridgeFrame>& frame) {
    ReliefSettings s = controls.relief;
    if(frame) {
        s.excluded_region=frame->info.excluded_region;
        s.double_exclusion=frame->info.double_exclusion;
    }
    if (controls.flat || (frame && frame->info.flat)) s.relief = 0.0f;
    return s;
}

// Says a thing once, until something else has to be said.
void say_once(const std::string& text) {
    static std::string last;
    if (text != last && !text.empty()) std::printf("%s\n", text.c_str());
    last = text;
}

// captures/<game>/, so that the pictures of two games never mix.
std::filesystem::path capture_name(const std::string& game) {
    SYSTEMTIME t;
    GetLocalTime(&t);
    char name[64];
    std::snprintf(name, sizeof name, "capture_%04d%02d%02d_%02d%02d%02d_%03d.sj3d",
                  t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond,
                  t.wMilliseconds);
    // Wherever the program was started from.
    const std::filesystem::path folder = captures() /
                                         std::filesystem::path(game).stem();
    std::filesystem::create_directories(folder);
    return folder / name;
}

}  // namespace

int main(int argc, char** argv) try {
    // Before anything is asked about the screens: their true sizes.
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    Args args(argc, argv);
    // What a game's program can do, read from its file: nothing else is touched.
    if (args.value("--views-of")) return answer_views_of();
    // Read-only inventory for the launcher, including the driver's hidden modes.
    // Listing screens must never restore or change a mode.
    const bool leia_info = args.flag("--leiasr-info");
    if (args.flag("--outputs") || leia_info) {
        const char* reason = nullptr;
        auto device = !leia_info && args.flag("--no-leiasr") ? LeiaPtr{} : open_leia(reason);
        if (leia_info) {
            std::printf("LeiaSR: %s\n", reason);
            if (!device) return 10;
        }
        int index = 0;
        auto all = screens();
        const bool edid = args.flag("--edid");
        const auto keys = edid ? display_keys(all) : std::vector<std::string>{};
        for (auto& s : all) {
            ++index;
            const bool panel = device && matches_panel(*device, s.place, s.width(), s.height());
            if (leia_info) {
                if (!panel) continue;
                std::printf("screen %d: %dx%d at %d Hz\n", index, s.width(), s.height(), s.hz());
                return 0;
            }
            BorrowedMode mode(s);
            std::printf("%d %llu %d %d %d %d %d %d %d %d %d %d %d", index, s.identity,
                        int(s.main), s.width(), s.height(), s.hz(),
                        int(mode.has(1920,2205,24)), int(mode.has(1280,1470,50)),
                        int(mode.has(1920,1080,24)), int(mode.has(1920,1080,50)), int(panel),
                        int(mode.has(1280,1470,60)), int(mode.has(1920,1080,60)));
            if (edid) std::printf(" %s %d",keys[index-1].empty() ? "-" : keys[index-1].c_str(),
                                  int(mode.has(3840,1080,60)));
            std::putchar('\n');
        }
        if (leia_info) std::puts("No matching Windows monitor in physical pixels");
        return leia_info ? 10 : 0;
    }
    if (args.flag("--restore-packing")) {
        const auto* rates = args.value("--restore-packing");
        const auto* monitor = args.value("--monitor");
        const auto* key = args.value("--edid");
        if (!rates || !monitor || !key || argc != 7 || !args.rest().empty()) return 2;
        return restore_packing(monitor,key,rates);
    }
    if (const char* name = args.value("--signal")) {
        controls.leia = std::strcmp(name, "leiasr") == 0;
        controls.katanga = std::strcmp(name, "katanga") == 0;
        controls.sequential = std::strcmp(name, "sequential") == 0;
        if (!controls.sequential && !controls.leia && !controls.katanga && !parse_signal(name, controls.signal)) {
            std::fprintf(stderr, "unknown signal: %s\n", name);
            return 2;
        }
    }
    const char* session = args.value("--session");
    // A folder game may have a generic basename shared by several installations.
    // Only the launcher's fixed-format identifier may become a profile filename.
    const char* local_profile = args.value("--local-profile");
    if (local_profile && (!session || std::strlen(local_profile) != 38 ||
        std::strncmp(local_profile, "local-", 6) ||
        std::strspn(local_profile + 6, "0123456789ABCDEF") != 32)) return 2;
    const char* monitor = args.value("--monitor");
    const bool full_sbs = controls.signal == Signal::FullSbs;
    const bool capture_window = full_sbs && !monitor && !args.flag("--screen");
    const bool fit_desktop = args.flag("--fit-desktop");
    if (fit_desktop && !capture_window) return 2;
    if (controls.katanga && (monitor || args.flag("--screen") || args.flag("--hz") || args.flag("--create-mode"))) {
        std::fprintf(stderr, "Katanga shares the pair without a display mode\n");
        return 2;
    }
    const char* expected_edid = args.value("--display-edid");
    if (expected_edid && (!monitor || std::strlen(expected_edid) != 64)) return 2;
    const bool no_markers = args.flag("--no-markers");
    controls.hud_ocr = !args.flag("--no-hud-ocr");
    const bool auto_requested = args.flag("--autocalibrate");
    const bool auto_disabled = args.flag("--no-autocalibrate");
    const bool correct = !args.flag("--no-autocorrect");
    const bool steady = !args.flag("--no-steady");
    const bool inertia_enabled = !args.flag("--no-inertia");
    const bool retrain = args.flag("--retrain");
    const bool framegen = args.flag("--framegen");
    const bool french = args.flag("--fr");
    if ((auto_requested && auto_disabled) || (retrain && !auto_requested)) return 2;
    // The launcher identifies its expected producer by executable basename.
    // This is a comparison key only. Never accept a command or a path here.
    if (session) {
        const size_t n = std::strlen(session);
        if (n <= 4 || n >= MAX_PATH || *session == '-' ||
            std::strpbrk(session, "\\/:*?\"<>|\r\n\t") || _stricmp(session+n-4, ".exe")) return 2;
    }
    const auto owner_id = DWORD(args.number("--owner", 0));
    const HANDLE owner = owner_id ? OpenProcess(SYNCHRONIZE, FALSE, owner_id) : nullptr;
    if (owner_id && !owner) return 2;
    const bool hidden_test = args.flag("--test-session");
    char requested_game[MAX_PATH]{};
    const auto requested_length=GetEnvironmentVariableA("SYPLAY_GRID_SESSION",requested_game,MAX_PATH);
    const bool archive_grids=!hidden_test && (args.flag("--depth-grids") ||
        (session && requested_length && requested_length<MAX_PATH && !_stricmp(session,requested_game)));
    if (hidden_test) disable_test_journal();
    else if (!controls.leia && (!controls.sequential || args.flag("--clock-screen")) && !capture_window && !controls.katanga) {
        return_forgotten_mode();
        if (packing_in_progress()) return 3;
    }
    const int frames = int(args.number("--frames", 0));
    const double patience = args.number("--wait", 0);   // seconds without a game
    const bool show_stats = args.flag("--stats");
    const bool warp = args.flag("--warp");
    if (hidden_test && (!warp || monitor || !session || std::strcmp(session,"sj3d_source.exe"))) return 2;
    const bool in_turn = args.flag("--in-turn");          // not before the game: to compare
    // Given here, they win over the game's profile.
    const double wanted_relief = args.number("--relief", -1);
    const double wanted_convergence = args.number("--convergence", -1);
    controls.relief.regional = args.flag("--regional-depth") && !framegen;
    controls.relief.bubbles = args.flag("--relief-bubbles") || controls.relief.regional;
    controls.relief.audit_power = controls.relief.regional && archive_grids;
    char scanner_game[MAX_PATH]{};
    const auto scanner_length=GetEnvironmentVariableA("SYPLAY_SCANNER_SESSION",scanner_game,MAX_PATH);
    const bool adaptive=controls.relief.regional && (args.flag("--relief-scanner") ||
        (session && scanner_length && scanner_length<MAX_PATH && !_stricmp(session,scanner_game)));
    if(adaptive) journal("Relief scanner: adaptive damping enabled, current originals only");
    char surface_game[MAX_PATH]{};
    const auto surface_length=GetEnvironmentVariableA("SYPLAY_SURFACE_SESSION",surface_game,MAX_PATH);
    const bool remember=controls.relief.regional && (args.flag("--surface-memory") ||
        (session && surface_length && surface_length<MAX_PATH && !_stricmp(session,surface_game)));
    if(remember)journal("Surface memory: requested, fresh regional originals only");
    if(controls.relief.regional) journal("Regional depth enabled: progressive 74 ms, local exclusion");
    if (controls.relief.bubbles) journal("Surface-local relief enabled for original pairs without FrameGen");
    const auto settle_controls = [&](const Profile& p) {
        controls.plane_adjusted = controls.markers_adjusted = false;
        const ReliefSettings relief;
        const InterfaceSettings hud;
        controls.relief.relief =
            wanted_relief >= 0 ? float(wanted_relief) : p.relief.value_or(relief.relief);
        controls.relief.convergence_q = wanted_convergence >= 0
                                            ? float(wanted_convergence)
                                            : p.convergence.value_or(relief.convergence_q);
        controls.hud.depth = p.interface_depth.value_or(hud.depth);
        controls.hud.sight_x = p.sight_x.value_or(hud.sight_x);
        controls.hud.sight_y = p.sight_y.value_or(hud.sight_y);
        controls.hud.curve_x = p.curve_x.value_or(hud.curve_x);
        controls.hud.curve_y = p.curve_y.value_or(hud.curve_y);
        controls.hud.markers = !no_markers && markers_wanted(p);
        controls.relief.follow = wanted_convergence < 0 && p.follow.value_or(0.0f) > 0.5f;
        controls.relief.closer = 1.0f;
        controls.hdr.white = p.hdr_white.value_or(HdrSettings().white);
        controls.hdr.peak = p.hdr_peak.value_or(HdrSettings().peak);
    };
    settle_controls({});
    // Apply just the validated fields. Keep manual settings for everything
    // else, including paper white, relief and any changes made while playing.
    const auto apply_calibration = [&](const Profile& measured) {
        Profile p;
        p.hdr_white = controls.hdr.white;
        overlay_calibration(p, measured);
        if (p.sight_x && p.sight_y) {
            controls.hud.sight_x = *p.sight_x;
            controls.hud.sight_y = *p.sight_y;
        }
        if (p.curve_x && p.curve_y) {
            controls.hud.curve_x = *p.curve_x;
            controls.hud.curve_y = *p.curve_y;
        }
        if (p.objective_markers && !no_markers && !controls.markers_adjusted)
            controls.hud.markers = *p.objective_markers > .5f;
        if (p.convergence && wanted_convergence < 0 && !controls.plane_adjusted) {
            controls.relief.convergence_q = *p.convergence;
            controls.relief.follow = p.follow.value_or(0.f) > .5f;
        }
        if (p.hdr_peak) controls.hdr.peak = *p.hdr_peak;
        controls.changed = true;
    };
    controls.full_quality=args.flag("--full-quality");
    // A game started with its engine's own stereo: Unreal's -emulatestereo, for one.
    views_told.french=french;
    own_views().load();
    own_views().interface_depth=&controls.hud.depth;
    own_views().forced=own_views().on=args.flag("--side-by-side");
    own_views().exact=args.flag("--exact-eyes");
    // The launcher can opt into a local comparison without changing a game profile.
    char cuda_env[2]{};
    controls.cuda_gaps=args.flag("--cuda-gaps") ||
        (GetEnvironmentVariableA("SYPLAY_CUDA_GAPS",cuda_env,2)==1 && cuda_env[0]=='1');
#ifdef SJ3D_CUDA_GAPS
    if (controls.cuda_gaps && (warp || framegen)) {
        journal("CUDA stereo bypassed with WARP or FrameGen");
        controls.cuda_gaps = false;
    }
#else
    if (controls.cuda_gaps) journal("CUDA stereo unavailable in this build");
#endif
    const char* dump = args.value("--dump");
    const char* capture = args.value("--capture");
    const double record_every = args.number("--record", 0);     // seconds
    int wanted_screen = int(args.number("--screen", 0));
    const int hz = int(args.number("--hz", 0));
    const bool args_create = args.flag("--create-mode");
    if (full_sbs && (args_create || (capture_window ? args.flag("--hz") : hz != 60))) {
        std::fprintf(stderr, "Full-SBS uses a desktop window or an existing secondary 3840x1080 mode at --hz 60\n");
        return 2;
    }
    if (controls.leia && (args.flag("--hz") || args_create || warp)) {
        std::fprintf(stderr, "LeiaSR uses the current display mode and hardware GPU only\n");
        return 2;
    }
    for (const char* option : {"--leia-mode", "--leia-strength", "--leia-contrast", "--leia-squeeze", "--leia-lift"}) {
        if (args.flag(option) && (!controls.leia || !args.value(option))) {
            std::fprintf(stderr, "%s requires a value and --signal leiasr\n", option);
            return 2;
        }
    }
    auto& tuning = controls.leia_tuning;
    if (const char* mode = args.value("--leia-mode")) {
        if (!std::strcmp(mode, "off")) tuning.mode = 0;
        else if (!std::strcmp(mode, "static")) tuning.mode = 1;
        else if (!std::strcmp(mode, "dynamic")) tuning.mode = 2;
        else if (std::strcmp(mode, "panel")) return 2;
    }
    tuning.strength = float(args.number("--leia-strength", 1));
    tuning.contrast = float(args.number("--leia-contrast", 1));
    tuning.squeeze = float(args.number("--leia-squeeze", 1));
    tuning.lift = float(args.number("--leia-lift", 0));
    if (!tuning.valid()) {
        std::fprintf(stderr, "LeiaSR: strength 0..3, contrast 0.5..1, squeeze 0.7..1, lift 0..0.1\n");
        return 2;
    }
    // The sequential signal: which screen makes the glasses beat, and how the main
    // screen's refreshes are given to the eyes.
    const int clock_screen = int(args.number("--clock-screen", 0));
    const double clock_simulated = args.number("--clock-simulated", 0);
    const bool clock_leap = args.flag("--clock-leap");
    const char* const shutter_file = args.value("--seq-file");
    // The card from the start, for when its key is taken by another program.
    controls.sequential_card = args.flag("--seq-card");
    // The launcher owns a short, card-only session. Its controls must remain
    // above the card and it must never attach to an unrelated running game.
    const bool launcher_card = owner && !session && controls.sequential_card && clock_leap;
    // Reads the eyes back once a second, which holds the relief up for a moment:
    // only to find out why no relief is seen.
    const bool probe_eyes = args.flag("--seq-probe");
    // To compare: how many pictures wait in line for their refresh, and the window
    // one row short from the start, composed by Windows.
    sequential_plan.row_short = args.flag("--seq-short-window");
    sequential_plan.ahead = int(args.number("--seq-ahead", sequential_plan.ahead));
    sequential_plan.shared_light = !args.flag("--seq-hard-cut");
    const char* const shutter_names[] = {"--seq-offset", "--seq-lit", "--seq-scan", "--seq-swap",
                                         "--seq-cycles"};
    const char* shutter_args[5];
    const double beat_target = args.number("--seq-hz", 60);
    sequential_plan.boost = !args.flag("--no-seq-boost");
    bool shutter_given = shutter_file || controls.sequential_card || probe_eyes || sequential_plan.row_short ||
        !sequential_plan.boost || !sequential_plan.shared_light || args.flag("--seq-hz") || args.flag("--seq-ahead");
    for (int i = 0; i < 5; ++i) {
        shutter_args[i] = args.value(shutter_names[i]);
        shutter_given = shutter_given || shutter_args[i];
        if (shutter_args[i]) args.number(shutter_names[i], 0);   // a number, or the program ends
    }
    if (!controls.sequential && (args.value("--clock-screen") || clock_simulated != 0 || clock_leap || shutter_given)) {
        std::fprintf(stderr, "--clock-screen, --clock-leap, --clock-simulated and --seq-... belong to --signal sequential\n");
        return 2;
    }
    if (controls.sequential && (args.flag("--hz") || warp || framegen || monitor || dump || (args_create && !clock_screen)
        || (session && (!clock_leap || args.flag("--screen") || shutter_file || controls.sequential_card)))) {
        std::fprintf(stderr, "the sequential signal takes the screen as it is, on the graphics card: "
                             "not with --hz, --warp, --framegen or --dump. Launcher sessions use the primary Leap output.\n");
        return 2;
    }
    auto all_screens = screens();
    // On the main screen, unless another is named.
    if (controls.sequential && !wanted_screen && !all_screens.empty()) wanted_screen = 1;
    if (monitor) {
        if (wanted_screen || args_create) return 2;
        for (size_t i = 0; i < all_screens.size(); ++i) {
            const auto& s = all_screens[i];
            if (!s.identity || std::to_string(s.identity) != monitor) continue;
            if ((!controls.leia && s.main) || wanted_screen) return 3;
            wanted_screen = int(i + 1);
        }
        if (!wanted_screen || (!controls.leia && hz != 24 && hz != 50 && hz != 60)) return 3;
        if (controls.signal==Signal::Fp1080 && hz==60) return 3;
        if (expected_edid && display_keys(all_screens)[wanted_screen-1] != expected_edid) return 3;
    }
    if (args.flag("--screens") || wanted_screen < 0 ||
        wanted_screen > int(all_screens.size())) {
        for (size_t i = 0; i < all_screens.size(); ++i)
            std::printf("screen %zu: %dx%d at %d Hz%s; variable refresh: %s; device %ls\n", i + 1, all_screens[i].width(),
                        all_screens[i].height(), all_screens[i].hz(),
                        all_screens[i].main ? ", the main one" : "",
                        VariableRefreshWatch(all_screens[i].device).look().text().c_str(), all_screens[i].device);
        return wanted_screen ? 2 : 0;
    }
    if (controls.sequential) {
        if (int(clock_screen != 0) + int(clock_simulated != 0) + int(clock_leap) != 1) {
            std::fprintf(stderr, "the sequential signal needs what makes the glasses beat, and one only: "
                                 "--clock-screen N (see --screens), --clock-leap for a Leap Motion, or "
                                 "--clock-simulated HZ to try without it\n");
            return 2;
        }
        if (!wanted_screen || (!clock_leap && args.flag("--seq-hz")) ||
            (beat_target != 48 && beat_target != 60) || !std::isfinite(clock_simulated)) return 2;
        if (clock_leap) {
            const int rate = all_screens[size_t(wanted_screen) - 1].hz();
            sequential_plan.leap = true;
            sequential_plan.ratio = leap_ratio(rate, int(beat_target));
            if (!sequential_plan.ratio.refreshes) {
                std::fprintf(stderr, "--clock-leap: need at least four refreshes per beat at %d Hz\n", rate);
                return 2;
            }
        }
        if (clock_screen && (clock_screen < 1 || clock_screen > int(all_screens.size()) ||
                             all_screens[size_t(clock_screen) - 1].main || clock_screen == wanted_screen)) {
            std::fprintf(stderr, "--clock-screen: another screen than the main one and than the one "
                                 "the picture is shown on (see --screens)\n");
            return 2;
        }
        if (clock_simulated != 0 && (clock_simulated < 20 || clock_simulated > 240)) {
            std::fprintf(stderr, "--clock-simulated: between 20 and 240 Hz\n");
            return 2;
        }
    }
    if (session && !controls.sequential && (args_create || (wanted_screen && !monitor) ||
                    (!monitor && !capture_window && !controls.katanga &&
                     (controls.leia || controls.signal != Signal::Anaglyph)))) return 3;
    if (!args.rest().empty()) {
        std::fprintf(stderr,
                     "sj3d_engine [--signal fp720|fp1080|tab1080|sbs1080|fsbs|katanga|anaglyph|leiasr|sequential] [--fit-desktop] "
                     "[--relief 0.015] [--regional-depth [--relief-scanner] [--surface-memory]] [--convergence 0.025]\n            [--screen N [--hz 24|50|60] [--create-mode]] [--screens] [--record seconds] [--frames N] "
                     "[--full-quality] [--cuda-gaps] [--side-by-side] [--wait seconds] [--dump file.png] [--capture file.sj3d] "
                     "[--stats] [--warp] [--framegen] [--leiasr-info] [--no-autocorrect] [--no-steady] [--no-inertia] [--autocalibrate [--retrain] | --no-autocalibrate]\n"
                     "[--leia-mode panel|off|static|dynamic] [--leia-strength n] [--leia-contrast n] [--leia-squeeze n] [--leia-lift n]\n"
                     "            sequential: --clock-screen N [--create-mode] | --clock-leap [--seq-hz 48|60] [--no-seq-boost] | --clock-simulated HZ  "
                     "[--seq-offset ms] [--seq-lit 0..3] [--seq-scan 0..1] [--seq-swap 0|1] [--seq-cycles 1..3] [--seq-file path] [--seq-card]\n%s\n%s\n",
                     kKeys, kSequentialKeys);
        return 2;
    }

    Screen* own_screen = wanted_screen ? &all_screens[wanted_screen - 1] : nullptr;
    if (full_sbs && !capture_window && (!own_screen || own_screen->main || hidden_test)) return 3;
    LeiaPtr device;
    if (controls.leia) {
        const char* reason = nullptr;
        device = open_leia(reason);
        if (!device) throw LeiaError(reason);
        Screen* match = nullptr;
        for (auto& s : all_screens) {
            if (!matches_panel(*device, s.place, s.width(), s.height())) continue;
            if (match) throw LeiaError("ambiguous SR display");
            match = &s;
        }
        if (!match || (own_screen && own_screen != match))
            throw LeiaError("selected monitor does not match the active SR display");
        own_screen = match;
        journal("LeiaSR display %dx%d at %d Hz, %s", match->width(), match->height(),
                match->hz(), match->main ? "primary" : "secondary");
    }
    const Screen* panel = controls.leia || controls.sequential ? own_screen : nullptr;
    if (fit_desktop) {
        if (all_screens.empty() || !all_screens.front().main) return 3;
        controls.desktop = desktop_sbs(all_screens.front().width(), all_screens.front().height());
    }
    const bool overlay = panel || fit_desktop;
    gone = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    SetConsoleCtrlHandler(on_console, TRUE);
    std::optional<BorrowedMode> borrowed;
    // The main screen is the player's desk: its mode is never touched.
    if (!panel && own_screen && !own_screen->main) borrowed.emplace(*own_screen);
    // The sequential signal: the screen whose glasses beat is lent frame packing at
    // 60 Hz and shown black. Its glasses then open each eye sixty times a second.
    Screen* const clock_on = controls.sequential && clock_screen ? &all_screens[size_t(clock_screen) - 1]
                                                                : nullptr;
    std::optional<BorrowedMode> clock_mode;
    if (clock_on) {
        constexpr int kWidth = 1280, kHeight = 1470, kRate = 60;
        clock_mode.emplace(*clock_on);
        if (!clock_mode->has(kWidth, kHeight, kRate) && args_create)
            clock_mode->create(kWidth, kHeight, kRate);
        if (!clock_mode->has(kWidth, kHeight, kRate)) {
            std::fprintf(stderr, "screen %d has no %dx%d mode at %d Hz: add --create-mode once, to ask "
                                 "the NVIDIA driver for it\n", clock_screen, kWidth, kHeight, kRate);
            return 3;
        }
        if (!clock_mode->want(kWidth, kHeight, kRate) || !clock_on->look()) {
            std::fprintf(stderr, "screen %d refused %dx%d at %d Hz\n", clock_screen, kWidth, kHeight, kRate);
            return 3;
        }
        // Lending a mode moves the screens: the one the picture is shown on is read again.
        own_screen->look();
    }
    if (controls.sequential) {
        SequentialPlan& plan = sequential_plan;
        plan.oled = own_screen->device;
        plan.oled_period = 1000.0 / true_rate(own_screen->hz());
        plan.clock = clock_on ? clock_on->device : L"";
        plan.clock_period = plan.leap ? plan.ratio.each() * plan.oled_period
                                      : 1000.0 / (clock_on ? true_rate(clock_on->hz()) : clock_simulated);
        // Another calibration than a projector's, kept apart.
        if (plan.leap) plan.shutter.offset_ms = leap_offset(plan.oled_period);
        plan.file = shutter_file ? std::filesystem::path(shutter_file)
                                 : captures() / (plan.leap ? (beat_target == 48 ? L"sequential-leap-48.ini" : L"sequential-leap.ini") : L"sequential.ini");
        if (std::ifstream in{plan.file, std::ios::binary}) {
            const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
            plan.shutter = from_ini(text, plan.shutter);
        }
        Shutter& s = plan.shutter;
        if (shutter_args[0]) s.offset_ms = std::atof(shutter_args[0]);
        if (shutter_args[1]) s.lit = std::atof(shutter_args[1]);
        if (shutter_args[2]) s.scan = std::atof(shutter_args[2]);
        if (shutter_args[3]) s.swapped = std::atof(shutter_args[3]) != 0;
        if (shutter_args[4]) s.cycles = int(std::atof(shutter_args[4]));
        s = clamped(s);
        if (plan.leap) s.cycles = 1;
        if (leave_a_dark(s, plan.oled_period, plan.clock_period))
            journal("sequential: at %d Hz the lenses need a dark refresh to switch in: %.0f lit per eye",
                    own_screen->hz(), s.lit);
        journal("%s", said::begins(own_screen->device, own_screen->width(), own_screen->height(), own_screen->hz(),
                                   clock_on ? clock_on->device : plan.leap ? L"Leap Motion" : L"simulated",
                                   1000.0 / plan.clock_period,
                                   s).c_str());
    }
    Pacer pacer;
    // Frame packing is a mode of the screen: it is needed, not asked for. The other
    // signals fit an ordinary picture, at the rate the player chose or found.
    bool packed = false;
    const auto settle_screen = [&] {
        if (!own_screen || panel) return;
        const SignalLayout& l = layout_of(controls.signal);
        const bool was_packed = packed;
        packed = l.height > l.width;
        const int packed_hz = hz > 0 ? hz : l.millihz / 1000;
        if (borrowed && packed && args_create) borrowed->create(l.width, l.height, packed_hz);
        if (borrowed && (packed || hz > 0 || was_packed)) {
            const int rate = packed ? packed_hz : hz;
            if ((session || full_sbs) && (!own_screen->look() || !borrowed->has(l.width, l.height, rate)))
                throw GpuError("display mode unavailable");
            if (!borrowed->want(l.width, l.height, rate) && (session || full_sbs))
                throw GpuError("display mode refused");
        }
        pacer.restart(1000.0 / true_rate(own_screen->hz()));
    };
    settle_screen();
    at_end_of_session = [&] { clock_mode.reset(); borrowed.reset(); };
    WNDCLASSW cls = {};
    cls.lpfnWndProc = window_proc;
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.lpszClassName = L"SyLCJeux3D";
    RegisterClassW(&cls);
    HWND window = CreateWindowExW(
        overlay ? WS_EX_NOACTIVATE | WS_EX_LAYERED | WS_EX_TRANSPARENT :
        full_sbs ? WS_EX_NOACTIVATE | WS_EX_APPWINDOW : 0,
        cls.lpszClassName, full_sbs ? L"SyPlay3D - Full-SBS" : controls.katanga ? L"SyPlay3D - Katanga" : L"SyPlay3D",
        own_screen || full_sbs ? WS_POPUP : WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, 60,
        60, 960, 540,
        nullptr, nullptr, cls.hInstance, nullptr);
    if (!window) throw GpuError("the window could not be created");
    if (overlay && !SetLayeredWindowAttributes(window, 0, 255, LWA_ALPHA)) {
        if (controls.leia) throw LeiaError("cannot create a click-through output");
        throw GpuError("cannot create a click-through display output");
    }
    fit_window(window, layout_of(controls.signal), own_screen);
    if (!hidden_test && !overlay) ShowWindow(window, SW_SHOWNOACTIVATE);
    if (own_screen && !panel) ShowCursor(FALSE);
    std::printf("%s\nwith Ctrl+Alt while the game is played: arrows, page up/down, 0, F, H, L, M, C\n",
                controls.sequential ? kSequentialKeys : fixed_output() ? "Ctrl+Alt+End to quit" : kKeys);
    if (!hidden_test) listen_everywhere(window);
    // Black on the screen whose glasses beat: it is only there for its clock.
    HWND dark = nullptr;
    const auto cover_clock = [&] {
        if (!clock_on) return;
        if (!dark) {
            WNDCLASSW black = {};
            black.lpfnWndProc = DefWindowProcW;
            black.hInstance = cls.hInstance;
            black.hbrBackground = HBRUSH(GetStockObject(BLACK_BRUSH));
            black.lpszClassName = L"SyLCJeux3DClock";
            RegisterClassW(&black);
            dark = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
                                   black.lpszClassName, L"SyPlay3D (glasses)", WS_POPUP, 0, 0, 16, 16,
                                   nullptr, nullptr, cls.hInstance, nullptr);
        }
        const RECT& r = clock_on->place;
        SetWindowPos(dark, HWND_TOPMOST, r.left, r.top, r.right - r.left, r.bottom - r.top,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
    };
    cover_clock();

    auto stage = std::make_unique<Stage>(window, warp, nullptr, controls.signal, panel, std::move(device));
    if (inertia_enabled) stage->start_inertia();
    std::string priority = warp || in_turn ? "" : go_first(stage->gpu.device.Get());
    // Among our own work on the card, the pictures shown go before the relief. Not when both
    // go before the game: put behind it again, the relief gave 35 new pairs a second, not 60.
    const auto behind_the_output = [&] {
        ComPtr<IDXGIDevice> dxgi;
        if (stage->sequential && stage->sequential->gpu_priority() < kBeforeTheGame &&
            SUCCEEDED(stage->gpu.device.As(&dxgi)))
            dxgi->SetGPUThreadPriority(0);
    };
    behind_the_output();
    if (stage->sequential)
        journal("sequential: the output goes first on the card at priority %d", stage->sequential->gpu_priority());
    BridgeConsumer bridge;
    GeometryLog scores;
    DepthLifecycleLog lifecycle;
    RouteLog route_log;
    bool reading_routes=false;
    SignalLog signal_log;
    CornerLog corner_log;
    bool reading_corner=false;
    ContinuityLog passive_log;
    bool reading_passive=false;
    bool reading_signals=false;
    DepthHistory history;
    ReliefScanner scanner;
    auto surfaces=remember ? std::make_unique<SurfaceReader>() : nullptr;
    char lab_game[MAX_PATH]{};
    const auto lab_length=GetEnvironmentVariableA("SYPLAY_LAB_SESSION",lab_game,MAX_PATH);
    const bool live_lab=remember && !hidden_test && (args.flag("--bubble-lab") ||
        (session && lab_length && lab_length<MAX_PATH && !_stricmp(session,lab_game)));
    auto laboratory=live_lab?std::make_unique<BubblePanel>():nullptr;
    if(laboratory)journal("Bubble lab: Ctrl+Alt+J panel, B reference/experiment, K select, U/I adjust");
    RouteLog scanner_routes;
    bool scanner_attached=false;
    uint64_t scanner_missed=0,scanner_ahead=0;
    const bool scanning=adaptive || controls.relief.audit_power;
    unsigned scanner_generation=0;
    const auto finish_scanner=[&] {
        const auto& t=scanner.totals();
        if(t.stereo || t.flat) {
            journal("Relief scanner: live %llu flat %llu losses %llu returns %llu "
                    "warnings %llu matched %llu late %llu meters %llu empty %llu zero %llu "
                    "unpaired %llu mask_errors %llu squared %.8f reference %.8f trials %llu",
                    t.stereo,t.flat,t.global.losses,t.returns,t.timely,t.warningLosses,t.late,
                    t.meters,t.zeroBefore,t.zeroAfter,t.unpaired,t.maskErrors,
                    t.squared,t.referenceSquared,t.global.trials);
            for(unsigned k=0;k<ReliefScanner::Count;++k)
                journal("Relief scanner: phase %u losses %llu trials %llu",
                        k,t.phases[k].losses,t.phases[k].trials);
            if(adaptive) journal("Relief scanner: damped %llu before_loss %llu missed %llu ahead %llu",
                                 t.damped,t.dampedLosses,scanner_missed,scanner_ahead);
        }
        scanner.reset();
        scanner_missed=scanner_ahead=0;
    };
    GridDiagnostics diagnostics;
    const auto flush_grids=[&] {
        diagnostics.flush([](const std::string& line){journal("%s",line.c_str());});
    };
    bool observing=false;
    const auto start_lifecycle=[&] {
        if(surfaces)surfaces->attach(bridge.producer_id(),bridge.engine_generation());
        if(adaptive && !scanner_attached) scanner_attached=scanner_routes.attach(bridge.producer_id());
        if(!diagnostics.running() && diagnostics.start(bridge.producer_id(),bridge.engine_generation(),
           archive_grids ? captures()/"DepthGrids" : std::filesystem::path{}))
            journal("Depth contrast: D3D12 320x180 observation only, grid saving %s",archive_grids?"requested":"off");
        if (!reading_corner && corner_log.attach(bridge.producer_id())) {
            reading_corner=true;
            journal("Depth corner: D3D12 bottom-left 80x60, observation only");
        }
        if (!reading_passive && passive_log.attach(bridge.producer_id())) {
            reading_passive=true;
            journal("Depth passive: D3D12 spatial persistence and renewal, observation only");
        }
        if (!reading_signals && signal_log.attach(bridge.producer_id())) {
            reading_signals=true;
            journal("Depth signals: D3D12 observer 160x90, original neighbours only");
        }
        if(!reading_routes && route_log.attach(bridge.producer_id())) {
            reading_routes=true;
            journal("Depth route: D3D12 token changes and GPU receipts, observation only");
        }
        if (!observing && lifecycle.attach(bridge.producer_id())) {
            observing=true;
            journal("Depth lifecycle: watching D3D12 originals");
        }
    };
    const auto write_lifecycle=[](const std::string& line) {
        journal("Depth lifecycle: %s",line.c_str());
    };
    const auto drain_lifecycle=[&] {
        const auto lost=lifecycle.drain(bridge.engine_generation(),[&](const DepthFrame& f) {
            history.record(f);
        });
        if (lost) write_lifecycle("channel missed "+std::to_string(lost));
    };
    LearnedMemory lessons;
    bool forgotten = false;              // --retrain clears the past once
    RecipeChannel recipes;
    int64_t next_recipe = 0;
    std::unique_ptr<LiveCalibration> calibration;
    std::optional<LayerReview> review;
    std::future<bool> reviewed;
    std::optional<CalibrationProgress> last_progress;
    ReliefShare relief_share;
    DepthHint hint = DepthHint::None;
    bool intermittent = false, told_intermittent = false;
    const auto profile_saved = [&] {
        return last_progress && (last_progress->phase == CalibrationPhase::Loaded ||
                                 last_progress->phase == CalibrationPhase::Applied);
    };
    const auto report_progress = [&](CalibrationProgress p) {
        if (last_progress == p) return;
        last_progress = p;
        stage->calibration_display.set(p,french,hint);
        const auto text = p.message();
        journal("AutoCalibrate: %s",text.c_str());
        std::printf("SYPLAY CALIBRATION %s\n",text.c_str());
        std::fflush(stdout);
        controls.changed = true;
    };
    std::optional<BridgeFrame> frame;
    Stats total;
    Latency latency;
    uint64_t last_id = 0;
    StableDepth stable_depth;
    GameFrameGen game_fg;
    int64_t last_pickup = 0;
    bool may_present = false, black_shown = false, captured = false;
    bool panel_visible = false;
    std::optional<Pacer::Turn> turn;
    std::filesystem::path account;      // of the last capture, still to come
    std::filesystem::path owned_report; // only replace a --capture sidecar created here
    // Sample the capture's decision on a sustained loss or recovery, even
    // without a manual capture. Log only the depth summary, never pixels.
    bool survey_pending=false, survey_flat=false, survey_reported=false;
    std::string depth_notice;
    const auto notify_depth=[&](std::string code) {
        if (code=="READY" && intermittent) code="INTERMITTENT";
        // Two views the game draws need no depth: that it is missing is no news, and what
        // was said of it before is taken back.
        if (own_views().on) code="READY";
        hint=depth_hint(code,false);
        // A finished banner is gone: it comes back once, to say this.
        const bool warn=hint==DepthHint::Intermittent && !told_intermittent;
        if (last_progress && (!last_progress->done() || warn)) {
            stage->calibration_display.set(*last_progress,french,hint);
            told_intermittent=told_intermittent || warn;
        }
        if (!session || code==depth_notice || (code=="READY" && depth_notice.empty())) return;
        std::printf("SYPLAY DEPTH STATUS %s\n",code.c_str());
        std::fflush(stdout);
        depth_notice=code=="READY" ? "" : code;
    };
    int64_t survey_since=0, survey_next=0;
    std::string layer_note;
    MarkerCounts bubbles, bubbles_told;     // what the game pins on its world, as the card counts it
    int64_t bubbles_at = 0, bubbles_next = 0;
    auto flat_capture = std::make_unique<FlatCapture>();    // holds a whole grid
    std::filesystem::path flat_report;
    bool measures_wanted = false;       // key C: what the sensor measures goes with the capture
    std::string game_name;
    int recorded = 0, told_flat = 0;
    std::future<void> saving;           // a capture being written: 44 MB, not in our way
    int64_t next_record = 0, asked_at = 0;
    int64_t next_try = 0, next_check = 0, next_journal = 0, alone_since = qpc();
    int session_result = 0;
    SequentialStats sequential_told;
    int64_t next_display = 0;
    // The output places each refresh of its screen: a screen refreshed at the game's
    // pace gives it nothing to place.
    std::unique_ptr<VariableRefreshWatch> refresh_watch;
    bool refresh_warned = false;
    StraightWay straight_way;
    if (controls.sequential) {
        refresh_watch = std::make_unique<VariableRefreshWatch>(own_screen->device);
        const VariableRefresh refresh = refresh_watch->look();
        journal("sequential: variable refresh on the output's screen: %s", refresh.text().c_str());
        if (refresh.armed())
            std::printf("variable refresh (G-Sync) is set up on the output's screen: if it takes "
                        "the game, the screen follows the game's pace and there is no relief. "
                        "Give the game a fixed refresh in the NVIDIA control panel.\n");
    }
    bool sequential_relief = false, clock_gone = false;
    bool leap_beating = false;
    // Which eye came first when the player put the glasses on: what a key makes of it is said.
    const bool eyes_at_start = sequential_plan.shutter.swapped;
    const auto report_card = [&] {
        if (!launcher_card) return;
        const auto timing = stage->sequential->shutter();
        std::printf("SYPLAY CARD %.3f %d\n", timing.offset_ms, int(timing.swapped));
        std::fflush(stdout);
    };
    std::string leap_why;
    long long raised = 0;         // times the output was put back over another window
    std::string raised_over;
    const auto hide_panel = [&] {
        if (!panel_visible) return;
        stage->reset_history();
        ShowWindow(window, SW_HIDE);
        panel_visible = false;
        if (stage->leia) stage->leia->suspend();
        if (stage->sequential) {
            stage->sequential->suspend();
            journal("%s", said::kHidden);
        }
    };
    if (session) {
        std::puts("SYPLAY READY");
        std::fflush(stdout);
    }
    const int64_t journal_period = int64_t((show_stats ? 2000 : 15000) * qpc_per_ms());
    Stats told;                          // at the last line of the journal
    const auto hud_sample = [&]() -> std::string {
        if (!stage->embedded) return {};
        const auto n = stage->embedded->sample(stage->gpu.ctx.Get());
        if (!n) return {};
        const auto note = "Embedded HUD: " + std::to_string(*n) + " protected pixels in sampled frame " +
            std::to_string(stage->embedded->sample_id()) + ", stationary " +
            std::to_string(stage->embedded->stationary_sample()) + ", solid " +
            std::to_string(stage->embedded->solid_sample()) + ", HUD OCR " +
            stage->embedded->text_status() + ", text pixels " + std::to_string(stage->embedded->text_sample());
        journal("%s", note.c_str());
        if (show_stats) std::printf("%s\n",note.c_str());
        return note;
    };
    // Independent cursor. The journal only drains about twice a second.
    // No formatting, I/O or wait for GPU completion in this read.
    const auto sample_route = [&](uint64_t id) {
        const auto generation=bridge.engine_generation();
        if(scanner_generation!=generation) {
            finish_scanner();
            scanner_generation=generation;
        }
        const auto missed=scanner_routes.drain(generation,[&](const RouteEvent& e) {
            if(e.picture>id) { ++scanner_ahead; return; }
            if(e.decision>=0)
                scanner.watch(e.token,e.picture,e.tick,e.next.state!=GeometryState::Validated);
            else if(std::strcmp(e.action,"pair-output")==0 && e.proof_picture<=id)
                scanner.publication(e.token,e.proof_picture,e.tick,e.proof_stamp);
            else if(std::strcmp(e.action,"hold-denied")==0)
                scanner.denied(e.proof_picture);
        });
        if(missed) { scanner_missed+=missed; scanner.clear_route(); }
    };
    const auto log_geometry = [&] {
        drain_lifecycle();
        flush_grids();
        const auto route_gaps=route_log.drain(bridge.engine_generation(),[&](const RouteEvent& e) {
            if(!adaptive && scanning && std::strcmp(e.action,"hold-denied")==0)
                scanner.denied(e.proof_picture);
            journal("%s",e.report().c_str());
        });
        if(route_gaps) journal("Depth route: %llu events missed",static_cast<unsigned long long>(route_gaps));
        const auto lost=scores.drain(bridge.engine_generation(),[](const GeometrySample& sample){
            journal("%s",sample.report(GetTickCount64()).c_str());
        });
        if (lost) journal("Depth geometry: %llu measurements missed",static_cast<unsigned long long>(lost));
        const auto gaps=signal_log.drain(bridge.engine_generation(),[](const DepthSignals& s) {
            journal("%s",s.report().c_str());
        });
        if (gaps) journal("Depth signals: %llu records missed",static_cast<unsigned long long>(gaps));
        const auto skipped=corner_log.drain(bridge.engine_generation(),[](const CornerSample& s) {
            journal("%s",s.report().c_str());
        });
        if (skipped) journal("Depth corner: %llu records missed",static_cast<unsigned long long>(skipped));
        const auto missing=passive_log.drain(bridge.engine_generation(),[](const ContinuitySample& s) {
            journal("%s",s.report().c_str());
        });
        if (missing) journal("Depth passive: %llu records missed",static_cast<unsigned long long>(missing));
    };
    const auto tell_session = [&] {
        log_geometry();
        const CaptureStats c = bridge.take_stats();
        const auto timing=stage->timer.report();
#ifdef SJ3D_CUDA_GAPS
        if (stage->gap_pairs) journal("CUDA stereo: %u pairs processed on this adapter",stage->gap_pairs);
#endif
        journal("%s",timing.c_str());
        if (stage->inertia)
            journal("%s",stage->inertia->report(stage->gpu.ctx.Get()).c_str());
        if (show_stats) std::puts(timing.c_str());
        if (stage->autocorrect) {
            const auto summary = stage->autocorrect->report();
            journal("AutoCorrect: %s",summary.c_str());
            if (show_stats) std::printf("AutoCorrect: %s\n",summary.c_str());
            const auto decisions = stage->autocorrect->take_decisions();
            if (!decisions.empty()) {
                journal("AutoCorrect decisions: %s", decisions.c_str());
                if (show_stats) std::printf("AutoCorrect decisions: %s\n", decisions.c_str());
            }
        }
        hud_sample();
        const int shown = total.shown - told.shown;
        if (framegen) {
            journal("FrameGen: %u midpoint passes, %u delayed originals",stage->midpoints,stage->originals);
            std::printf("SYPLAY FRAMEGEN %u %u\n",stage->midpoints,stage->originals);
            std::fflush(stdout);
        }
        journal("shown %d, missed %d, age %.1f ms (worst %.1f), GPU %.2f ms | capture: sent %u, "
                "busy %u, settling %u, failed %u, flat %u, interface apart %u, %.2f ms each, "
                "worst %.1f (depth's copy %.1f), over 4 ms: %u",
                shown, total.missed - told.missed,
                shown ? (total.age_sum - told.age_sum) / shown : 0.0, total.age_worst_lately,
                stage->timer.mean_ms(), c.sent, c.busy, c.settling, c.failed, c.flat, c.apart,
                c.mean_ms, c.worst_us / 1000.0, c.worst_copy_us / 1000.0, c.slow);
        if (c.repeated) journal("    %u pictures were shown without a draw",c.repeated);
        const auto previous=game_fg.state();
        const auto detection=game_fg.sample(c.sent,c.busy,c.flat,c.repeated);
        if (detection!=previous) {
            const char* status=detection==GameFrameGen::State::Quiet ? "CLEAR" :
                detection==GameFrameGen::State::DepthLoss ? "DEPTH_LOSS" : "LIKELY";
            journal("Game FG: %s, estimated cadence x%u, repeated %u, sent %u, flat %u",
                    status,game_fg.factor(),c.repeated,c.sent,c.flat);
            if (session) {
                std::printf("SYPLAY GAME_FG %s\n",status);
                std::fflush(stdout);
            }
        }
        if (own_screen && pacer.ready()) {
            journal("    screen at %.3f Hz, lead %.1f ms, recent GPU %.2f ms, "
                    "extra refreshes %d", 1000.0 / pacer.period(), pacer.lead(),
                    stage->timer.recent_ms(), pacer.extra());
            latency.report();
        }
        if (stage->leia) {
            journal("    LeiaSR: %u weaves for %d game frames", stage->weaves, shown);
            stage->weaves = 0;
        }
        if (stage->sequential) {
            const SequentialStats now_so = stage->sequential->stats();
            journal("%s", said::turn(now_so, sequential_told).c_str());
            const SequentialStats told_before = sequential_told;
            journal("    sequential: capture to scan %.2f ms, recent Windows input to scan %.2f ms, "
                    "%lld superseded pairs, SDR gain x%.2f", now_so.capture_ms, now_so.input_ms,
                    now_so.superseded - told_before.superseded, now_so.gain);
            const auto first = (std::max)(told_before.slips, now_so.slips - now_so.kSlips);
            for (auto n = first; n < now_so.slips; ++n) {
                const Slip& slip = now_so.slip[n % now_so.kSlips];
                journal("    sequential: DXGI slip at QPC %.2f ms (%.1f ms ago), %d refreshes late, "
                        "max wait %.2f ms, GPU backlog %d, max Present %.2f ms", slip.at, clock_ms() - slip.at,
                        slip.refreshes, slip.sleep_ms, slip.gpu_pending, slip.present_ms);
            }
            sequential_told = now_so;
            const VariableRefresh refresh = refresh_watch->look();
            journal("%s", said::refresh(refresh).c_str());
            // Variable refresh come on: the window gives up the straight way.
            if (straight_way.give_up(refresh.on(), now_so.shown_ms - told_before.shown_ms) &&
                !sequential_plan.row_short) {
                sequential_plan.row_short = true;
                fit_window(window, layout_of(controls.signal), own_screen);
                journal("sequential: variable refresh came on: the window is one row short from now on");
            }
            // Whether the two eyes differ, and whether the window is where it can be seen.
            const std::string over = IsWindowVisible(window) ? window_above(window) : "(hidden)";
            if (now_so.eyes_apart >= 0) journal("    sequential: eyes apart %.2f of 255", now_so.eyes_apart);
            journal("%s", said::window(over).c_str());
            journal("%s", said::reached(now_so, told_before).c_str());
            if (stage->leap) journal("%s", said::leap(stage->leap->told()).c_str());
            if (refresh.on() && !refresh_warned) {
                refresh_warned = true;
                std::printf("variable refresh (G-Sync) is active on the output's screen: it is "
                            "refreshed at the game's pace, not at its own, and there is no relief\n");
            }
        }
        told = total;
        total.age_worst_lately = 0;
    };
    timeBeginPeriod(1);

    while (!controls.quit && !asked_to_stop && (frames <= 0 || total.shown < frames)) {
        MSG message;
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if (controls.quit || (launcher_card && !controls.sequential_card)) break;
        const int64_t now = qpc();

        if (now >= next_check) {
            if (owner && WaitForSingleObject(owner, 0) != WAIT_TIMEOUT) break;
            next_check = now + int64_t(500 * qpc_per_ms());
            bool available = true;
            if (fit_desktop && (!all_screens.front().look() ||
                all_screens.front().width() != controls.desktop->width ||
                all_screens.front().height() != controls.desktop->height)) {
                session_result = 3;
                break;
            }
            if (panel) {
                RECT bounds{};
                const int rate = own_screen->hz();
                const int rows = stage->sequential ? rows_of_output(panel->height(), sequential_plan.row_short)
                                                   : panel->height();
                RECT expected = panel->place;
                expected.bottom = expected.top + rows;
                available = own_screen->look() && (!stage->leia || stage->leia->connected()) &&
                            (!stage->sequential || own_screen->hz() == rate) &&
                            GetWindowRect(window, &bounds) && EqualRect(&bounds, &expected) &&
                            bounds.right - bounds.left == panel->width() &&
                            bounds.bottom - bounds.top == rows;
                if (!available) {
                    journal("%s", stage->leia ? "LeiaSR: display lost or geometry changed" : said::kDisplayLost);
                    session_result = 10;
                    break;
                }
            }
            if (stage->sequential && (now >= next_display || stage->sequential->failed())) {
                next_display = now + int64_t(2000 * qpc_per_ms());
                const auto display = shutter_display(sequential_plan.oled.c_str());
                if (display != stage->display) {
                    if (display.hdr != stage->display.hdr) {
                        hide_panel();
                        stage->open_shutter(window, panel, display);
                        sequential_told = {};
                        may_present = false;
                    } else stage->display = display;
                    controls.changed = true;
                }
            }
            if (stage->sequential && stage->sequential->failed()) {
                std::printf("the sequential output stopped: %s\n", stage->sequential->failure().c_str());
                journal("%s", said::stopped(stage->sequential->failure()).c_str());
                session_result = 10;
                break;
            }
            // The screen whose glasses beat was unplugged, switched off, or given
            // another mode: it is put back, and covered again where it now is.
            // A game played full screen takes the top when it comes in front, and may
            // take it again: the output goes back over it.
            if (stage->sequential && panel_visible && !launcher_card) {
                if (const std::string over = window_above(window); !over.empty()) {
                    raise_window(window);
                    if (!raised++ || over != raised_over)
                        journal("sequential: the output was under %s: put back on top", over.c_str());
                    raised_over = over;
                }
            }
            if (stage->leap) {
                const LeapGlasses::Told leap = stage->leap->told();
                const std::string why = said::leap_reason(leap.lack);
                if (leap.beating != leap_beating || why != leap_why) {
                    leap_beating = leap.beating;
                    leap_why = why;
                    const std::string now_so = leap.beating ? said::kLeapBeats
                                                            : said::leap_gone(leap.there ? "being set" : why);
                    journal("%s", now_so.c_str());
                    std::printf("%s\n", now_so.c_str());
                    if (session || launcher_card) {
                        std::printf("SYPLAY LEAP %s\n", leap.beating ? "ready" : why.c_str());
                        std::fflush(stdout);
                    }
                }
            }
            if (clock_mode) {
                bool there = true;
                const bool moved = clock_mode->watch(&there);
                // Windows may bring a window of a screen that is gone onto another.
                if (!there && dark) ShowWindow(dark, SW_HIDE);
                if (there && (moved || clock_gone)) cover_clock();
                if (there != !clock_gone)
                    journal("%s", there ? said::kClockBack : said::kClockGone);
                clock_gone = !there;
            }
            if (borrowed && borrowed->watch(&available)) {
                stage->reset_history();
                fit_window(window, layout_of(controls.signal), own_screen);
                pacer.restart(1000.0 / true_rate(own_screen->hz()));
                turn.reset();
                controls.changed = true;
            }
            if (full_sbs && own_screen && (!available || own_screen->width() != 3840 ||
                own_screen->height() != 1080 || own_screen->hz() != 60)) {
                session_result = 3;
                break;
            }
            if (!available && session) {
                session_result = 3;
                break;
            }
            if (bridge.connected()) {
                scores.attach(bridge.producer_id());
                start_lifecycle();
                log_geometry();
            }
            if ((bridge.connected() || (stage->sequential && stage->sequential->card())) && now >= next_journal) {
                next_journal = now + journal_period;
                tell_session();
            }
            if (stage->reload()) controls.changed = true;
            if (bridge.connected() && !bridge.producer_alive()) {
                std::printf("the game has closed\n");
                diagnostics.close();
                tell_session();
                stage->finish_corrections();
                history.finish(write_lifecycle);
                finish_scanner();
                lifecycle.close();
                route_log.close();
                scanner_routes.close();
                if(laboratory)laboratory->disconnect();
                if(surfaces)surfaces->close();
                scanner_attached=false;
                reading_routes=false;
                signal_log.close();
                corner_log.close();
                reading_corner=false;
                passive_log.close();
                reading_passive=false;
                reading_signals=false;
                observing=false;
                journal("the game has closed");
                calibration.reset();
                review.reset();
                last_progress.reset();
                relief_share.reset();
                hint=DepthHint::None;
                intermittent=told_intermittent=false;
                stage->calibration_display.clear();
                if (stage->katanga) stage->katanga->disconnect();
                stage->reset_history();
                stage->generator.reset();
                stage->embedded.reset();
                stage->embedded_failed = false;
                hide_panel();
                frame.reset();
                scores.close();
                own_views().left();
                bridge.disconnect();
                if (session) break;
                black_shown = false;
                alone_since = now;
            }
            if (bridge.connected() && !bridge.in_charge()) {
                std::printf("another engine has taken over: this one leaves\n");
                break;
            }
            if (show_stats && total.shown)
                std::printf("shown %d, missed %d, age %.1f ms (worst %.1f), GPU %.2f ms\n",
                            total.shown, total.missed, total.age_sum / total.shown,
                            total.age_worst, stage->timer.mean_ms());
        }
        if (!launcher_card && !bridge.connected() && now >= next_try) {
            next_try = now + int64_t(250 * qpc_per_ms());
            LUID card;
            std::string err;
            const auto game = BridgeConsumer::find_game(kDefaultBridge, card);
            if (session && game == BridgeConsumer::Game::OtherVersion) {
                session_result = 5;
                break;
            }
            if (game == BridgeConsumer::Game::OtherVersion)
                say_once("the capture in the game's folder is of another version: install "
                         "it again");
            if (game == BridgeConsumer::Game::There) {
                if (!warp && (card.LowPart != stage->adapter.LowPart ||
                              card.HighPart != stage->adapter.HighPart)) {
                    // The game runs on the other card: so must we.
                    if (stage->sequential) sequential_plan.shutter = stage->sequential->shutter();
                    stage.reset();
                    if (controls.leia) {
                        const char* reason = nullptr;
                        device = open_leia(reason);
                        if (!device) throw LeiaError(reason);
                    }
                    stage = std::make_unique<Stage>(window, warp, &card, controls.signal,
                                                    panel, std::move(device));
                    if (inertia_enabled) stage->start_inertia();
                    if (!in_turn) priority = go_first(stage->gpu.device.Get());
                    behind_the_output();
                    sequential_told = {};
                    may_present = false;
                }
                if (bridge.connect(stage->gpu.device.Get(), kDefaultBridge, err)) {
                    stage->relief->restart();
                    if (stage->inertia) stage->inertia->reset();
                    stage->steady = steady;
                    const std::string name = bridge.game_name();
                    if (session && _stricmp(name.c_str(), session)) {
                        session_result = 6;
                        break;
                    }
                    if(controls.relief.regional)bridge.regional_depth(true);
                    scores.attach(bridge.producer_id());
                    start_lifecycle();
                    game_name = name;
                    const std::string profile_key = local_profile ? local_profile : name;
                    stable_depth = {};
                    game_fg = {};
                    if (correct) {
                        std::filesystem::path memory;
                        if (!hidden_test && !name.empty() && _stricmp(name.c_str(),"sj3d_source.exe") &&
                            name.find_first_of("\\/:*?\"<>|\r\n\t") == std::string::npos)
                            memory = profile_path(profile_key, captures() / "AutoCorrect");
                        stage->start_corrections(memory);
                    }
                    stage->native_reported = false;
                    {
                        const bool keep = !hidden_test && !auto_disabled && !name.empty() &&
                                          _stricmp(name.c_str(),"sj3d_source.exe");
                        if (keep && retrain && !std::exchange(forgotten,true)) {
                            lessons.start({},{});
                            forget_learned(captures(),profile_key);
                            journal("Learned game: forgotten, learning again");
                        }
                        lessons.start(keep ? captures() : std::filesystem::path{},profile_key);
                        stage->lessons = &lessons;
                    }
                    if (stage->embedded) stage->embedded->reset();
                    if (framegen) {
                        stage->reset_history();
                        stage->midpoints = stage->originals = 0;
                        try {
                            NvidiaFlow::check_adapter(stage->gpu.device.Get());
                            stage->generator = std::make_unique<FrameGenerator>(stage->gpu.device.Get(),stage->shaders);
                        } catch (const GpuError& e) {
                            stage->disable_framegen(e);
                        }
                    }
                    next_record = now + int64_t(record_every * 1000.0 * qpc_per_ms());
                    const auto path = profile_path(profile_key);
                    Profile profile;
                    const bool known = std::filesystem::exists(path);
                    if (!load_profile(path, profile, err)) std::printf("%s\n", err.c_str());
                    settle_controls(profile);
                    if (session) {
                        std::puts("SYPLAY CONNECTED");
                        std::fflush(stdout);
                    }
                    if (hidden_test && auto_requested) {
                        // Exercise the session transport under WARP with no profile I/O.
                        calibration = std::make_unique<LiveCalibration>(stage->gpu,std::filesystem::path{});
                    } else if (!auto_disabled && (auto_requested || !known) && !name.empty() &&
                        _stricmp(name.c_str(), "sj3d_source.exe")) {
                        try {
                            const auto learned = calibration_path(profile_key);
                            // Keep the previous local profile until a full replacement
                            // is ready. An interrupted or inconclusive run changes nothing.
                            if (!retrain && std::filesystem::exists(learned)) {
                                Profile p;
                                if (load_profile(learned, p, err) && (p.convergence || p.curve_y || p.sight_y)) {
                                    overlay_calibration(profile,p);
                                    settle_controls(profile);
                                    journal("AutoCalibrate: saved profile loaded");
                                    report_progress({CalibrationPhase::Loaded});
                                    if (!p.depth_flip_y || !p.hud_linear)
                                        review.emplace(learned);
                                } else {
                                    journal("AutoCalibrate: invalid profile ignored");
                                    report_progress({CalibrationPhase::Error});
                                }
                            } else {
                                calibration = std::make_unique<LiveCalibration>(stage->gpu, learned);
                                journal(retrain ? "AutoCalibrate: retraining, previous profile retained until save"
                                                : "AutoCalibrate: sampling in the background");
                            }
                        } catch (const std::exception& e) {
                            journal("AutoCalibrate unavailable: %s", e.what());
                            report_progress({CalibrationPhase::Error});
                        }
                    }
                    stage->layer_reports=0;
                    stage->layer_sample.reset();
                    stage->applied_layers={};
                    if (stage->layers)
                        stage->layers->reset({profile.depth_flip_y.value_or(0)>.5f,
                                              profile.hud_linear.value_or(0)>.5f});
                    std::printf("a game is connected: %s%s\n", name.c_str(),
                                known ? ", with its profile" : "");
                    journal("%s connected%s, signal %s%s", name.c_str(),
                            known ? " with its profile" : "", output_name(),
                            own_screen ? " on a screen of its own" : "");
                    if (!priority.empty()) journal("    %s", priority.c_str());
                    {
                        const wchar_t* const local = _wgetenv(L"LOCALAPPDATA");
                        const bool before = own_views().on;
                        own_views().connected(bridge.producer_pid(),
                                              process_image_path(bridge.producer_pid()),
                                              process_command_line(bridge.producer_pid()),
                                              local ? local : L"");
                        if (own_views().on != before) controls.changed = true;
                    }
                    next_journal = now + journal_period;
                    account.clear();
                    survey_pending=survey_reported=false;
                    survey_since=survey_next=0;
                    last_id = 0;
                    stage->timer.reset();
                    latency = {};
                    turn.reset();
                    if (own_screen && !panel) pacer.restart(1000.0 / true_rate(own_screen->hz()));
                } else {
                    say_once("the game cannot be joined: " + err);
                }
            }
            if (!bridge.connected() && patience > 0 &&
                double(now - alone_since) / qpc_per_ms() > patience * 1000.0) {
                std::printf("no game came\n");
                if (session) session_result = 4;
                break;
            }
        }
        if (session) controls.signal = stage->signal;
        if (controls.signal != stage->signal) {
            stage->reset_history();
            stage->set_signal(controls.signal);
            settle_screen();
            turn.reset();
            fit_window(window, layout_of(controls.signal), own_screen);
            controls.changed = true;
            black_shown = false;
        }

        if (stage->sequential) {
            stage->sequential->probe(probe_eyes);
            if (stage->sequential->card() != controls.sequential_card) {
                stage->sequential->show_card(controls.sequential_card);
                journal("%s", controls.sequential_card ? said::kCardShown : said::kCardAway);
            }
            if (controls.sequential_nudge || controls.sequential_swap) {
                Shutter s = stage->sequential->shutter();
                s.offset_ms += 0.1 * controls.sequential_nudge;
                if (controls.sequential_swap) {
                    s.swapped = !s.swapped;
                    views_told.card = eye_order_card(s.swapped != eyes_at_start, views_told.french);
                }
                controls.sequential_nudge = 0;
                controls.sequential_swap = false;
                stage->sequential->set(s);
                s = stage->sequential->shutter();
                std::printf("sequential: offset %+.1f ms, %s eye first\n", s.offset_ms,
                            s.swapped ? "right" : "left");
                journal("%s", said::moved(s).c_str());
                report_card();
            }
            const bool relief_now = stage->sequential->stats().relief;
            if (relief_now != sequential_relief) {
                sequential_relief = relief_now;
                journal("%s", relief_now ? said::kRelief : said::kFlat);
            }
        }
        // Never cover the desktop or a game launcher with a click-through overlay.
        // The synthetic source has no foreground window of its own.
        // The glasses' card needs no game, in front or not.
        const bool card_alone = stage->sequential && controls.sequential_card;
        if (overlay && !card_alone) {
            DWORD foreground = 0;
            GetWindowThreadProcessId(GetForegroundWindow(), &foreground);
            if (!bridge.connected() || (_stricmp(game_name.c_str(), "sj3d_source.exe") &&
                (!foreground || foreground != bridge.producer_pid()))) {
                hide_panel();
                MsgWaitForMultipleObjects(0, nullptr, FALSE, 40, QS_ALLINPUT);
                continue;
            }
        }
        // Wait for the screen first, then take the newest picture: a picture
        // taken before the wait would grow old during it.
        if (!stage->katanga && !may_present && (!overlay || panel_visible)) {
            const DWORD r = MsgWaitForMultipleObjects(1, &stage->can_present, FALSE, 100,
                                                      QS_ALLINPUT);
            may_present = r == WAIT_OBJECT_0;
            if (!may_present) continue;
        }
        // On a screen of its own the picture is taken late, just in time for the
        // screen's next refresh.
        if (own_screen && !panel) {
            if (stage->learn(pacer, latency)) turn.reset();
            const double at = double(qpc()) / qpc_per_ms();
            if (turn && at > turn->start + pacer.period() * 0.5) turn.reset();
            if (!turn && pacer.ready()) turn = pacer.next(at);
            if (turn && turn->start - at > 0.3) {
                MsgWaitForMultipleObjects(0, nullptr, FALSE,
                                          DWORD((std::max)(turn->start - at - 1.0, 0.0)),
                                          QS_ALLINPUT);
                continue;
            }
        }
        BridgeFrame fresh;
        // Only this engine generation may replace a sensor hold with
        // moving colour. Legacy engines keep the original capture policy.
        if (bridge.connected())
            bridge.inertia(stage->inertia && !stage->generator && !controls.flat &&
                           controls.relief.relief>0 && !controls.relief.fixed_point);
        const bool got = bridge.connected() &&
                         bridge.acquire(stage->gpu.ctx.Get(), fresh, panel ? 0 : 4);
        const int64_t taken = got ? qpc() : 0;
        if (got) {
            // The producer only certifies partial masks in upright sensor
            // order. Reject any incompatible local override before rendering.
            if (fresh.info.excluded_region && (controls.relief.fixed_point ||
                (stage->layers && stage->layers->choice().flip_y))) fresh.info.flat=true;
            frame = std::move(fresh);
            if (!frame->info.relayed && !own_views().on) relief_share.add(!frame->info.flat);
            if (const bool now_so=profile_saved() && relief_share.intermittent(); now_so!=intermittent) {
                intermittent=now_so;
                if (!frame->info.flat) notify_depth("READY");
            }
        } else if (bridge.connected()) {
            say_once(bridge.last_error());
        }
        // The first pictures of a game are often black.
        const bool due = capture && got && !frame->info.relayed && !captured &&
                         (total.shown >= 10 || (frames > 0 && total.shown + 1 >= frames));
        // Never hold a bridge slot past a successful acquire. If a new original
        // already arrived, discard the pending repeat and prefer the fresh one.
        const bool delayed = !got && frame && stage->real_due &&
                             (controls.changed || qpc() >= stage->real_due);
        if (delayed) {
            stage->real_due = 0;
            ++stage->originals;
        }
        const bool refresh_pair = got || delayed || (controls.changed && frame);
        const bool redraw = stage->leia ? frame.has_value() : refresh_pair || (!overlay && !frame && !black_shown);
        if (card_alone && !panel_visible) {
            stage->sequential->show_card(true);
            ShowWindow(window, SW_SHOWNOACTIVATE);
            raise_window(window);
            journal("%s", said::kCardAlone);
            panel_visible = true;
            report_card();
        }
        if (redraw) {
            ReliefSettings settings = effective(frame);
            if(surfaces && got && frame) {
                settings.surfaces=surfaces->find(frame->info.frame_id);
                if(laboratory)laboratory->tick(bridge.producer_id(),bridge.engine_generation(),
                    settings.surfaces,frame->info.flat!=0,journal);
                if(archive_grids) {
                    if(settings.surfaces) {
                        const auto& t=settings.surfaces->tag;
                        journal("Surface memory: original %llu stamp %llu token %llu flat %u "
                                "sync %03x tracks %u hidden %u restored %u usable %u wall %u lower %u upper %u near %u",
                                t.picture,t.stamp,t.token,unsigned(frame->info.flat),t.sync,t.tracked,
                                t.hidden,t.restored,t.usable,t.walls,t.lower,t.upper,t.near_count);
                    } else journal("Surface memory: original %llu unavailable",frame->info.frame_id);
                }
            }
            ReliefScanner::Plan plan;
            if(adaptive && got && frame) sample_route(frame->info.frame_id);
            if(adaptive && frame && settings.relief>0 && frame->depth && !settings.fixed_point) {
                plan=scanner.prepare(frame->info.frame_id,double(frame->info.qpc)/qpc_per_ms(),
                                     frame->info.excluded_region);
                settings.scanner_damping=plan.damping;
            }
            if (overlay && !stage->sequential && !panel_visible && !hidden_test) {
                ShowWindow(window, SW_SHOWNOACTIVATE);
                panel_visible = true;
            }
            // Once paced, use interval zero: interval one cost a picture per
            // second at 23.976 Hz. The window still flips between refreshes.
            double refresh_ms = 0;
            if (got) {
                const int rate = own_screen ? own_screen->hz() :
                    (all_screens.empty() ? 0 : all_screens.front().hz());
                stage->frame_budget = 1000.0 / (rate>1 ? true_rate(rate) : 60.0);
                // One pair per beat of the glasses, not per refresh of the fast screen.
                if (stage->sequential)
                    stage->frame_budget = beat_ms(sequential_plan.clock_period, stage->sequential->shutter());
                if (stage->generator) refresh_ms = stage->frame_budget;
            }
            const HRESULT presented = stage->present(frame ? &*frame : nullptr, settings,
                                                      turn ? 0 : 1, refresh_pair, refresh_ms, got || delayed);
            check(presented, "Present");
            if (stage->sequential && !panel_visible && stage->sequential->showing()) {
                ShowWindow(window, SW_SHOWNOACTIVATE);
                raise_window(window);
                journal("%s", said::kShown);
                panel_visible = true;
            }
            if (panel && presented == DXGI_STATUS_OCCLUDED)
                MsgWaitForMultipleObjects(0, nullptr, FALSE, 40, QS_ALLINPUT);
            may_present = false;
            controls.changed = false;
            black_shown = !frame;
            if (got) {
                last_pickup = taken;
                const double age = double(qpc() - frame->info.qpc) / qpc_per_ms();
                const int skipped =
                    last_id && frame->info.frame_id > last_id
                        ? int(frame->info.frame_id - last_id - 1)
                        : 0;
                last_id = frame->info.frame_id;
                total.add(age, skipped);
            }
            if (scanning && (got || delayed) && !stage->real_due) {
                if(controls.relief.audit_power) journal("Regional presentation: original %llu present %ld flat %u mask %03x",
                        frame->info.frame_id,long(presented),unsigned(frame->info.flat),frame->info.excluded_region);
                if(presented!=S_OK || controls.flat || controls.relief.relief<=0) scanner.gap();
                else {
                    const bool live=!frame->info.flat && frame->depth;
                    const auto e=scanner.shown(frame->info.frame_id,live,frame->info.excluded_region,plan);
                    const auto& p=scanner.current();
                    if(adaptive && controls.relief.audit_power && e.accepted && live)
                        journal("Relief forecast: original %llu capture_ms %.3f phase %u risk %.7f baseline %.7f damping %.5f witness %llu",
                                frame->info.frame_id,plan.ms,unsigned(p.phase),p.risk,p.baseline,plan.damping,plan.witness);
                    if(e.loss || e.returned || e.warning)
                        journal("Relief scanner: original %llu prev %llu loss %u return %u "
                                "warning %u prior_risk %.6f next_risk %.6f history %llu/%llu",
                                frame->info.frame_id,e.previous,unsigned(e.loss),unsigned(e.returned),
                                unsigned(e.warning),e.forecast.risk,p.risk,p.history.losses,p.history.trials);
                }
                ReliefRenderer::PowerSample sample;
                while(stage->relief->read_power(stage->gpu.ctx.Get(),sample)) {
                    scanner.power(sample.original,sample.excluded,sample.cells);
                    std::ostringstream line;
                    for(unsigned k=0;k<36;k+=3)
                        line<<" "<<sample.cells[k]<<"/"<<sample.cells[k+1]<<"/"<<sample.cells[k+2];
                    journal("Regional power: original %llu mask %03x count/before64/after64%s",
                            sample.original,sample.excluded,line.str().c_str());
                }
            }
            if (observing && (got || delayed) && !stage->real_due && presented==S_OK) {
                drain_lifecycle();
                history.shown(frame->info.frame_id,GetTickCount64(),
                              !frame->info.flat && frame->depth,write_lifecycle);
            }
            if (session && (got || delayed) && !stage->real_due && !frame->info.relayed &&
                stable_depth.observe(last_id, double(last_pickup) / qpc_per_ms(),
                    presented == S_OK && !frame->info.flat && frame->depth && settings.relief > 0)) {
                std::printf("SYPLAY DEPTH STABLE %lu\n", bridge.producer_pid());
                std::fflush(stdout);
                journal("Stable 3D: sustained depth on original frames");
            }
            // Associate measured latency with the original's own presentation,
            // even when we spent an intervening refresh on its midpoint.
            if ((got || delayed) && !stage->real_due && turn) {
                UINT count = 0;
                if (SUCCEEDED(stage->chain->GetLastPresentCount(&count)))
                    pacer.submitted(count, *turn, double(frame->info.qpc) / qpc_per_ms(),
                                    double(last_pickup) / qpc_per_ms(),
                                    !frame->info.flat && settings.relief > 0);
            }
            turn.reset();
        }
        if (calibration && own_views().on) {
            // Two views the game draws: no depth to read, so nothing to learn and nothing
            // to warn of. It begins, or goes on, if the player goes back to the other route.
            calibration->rest();
            if (last_progress && !last_progress->done()) {
                last_progress.reset();
                stage->calibration_display.clear();
            }
        } else if (calibration) {
            try {
                auto result = calibration->tick(got && !frame->info.excluded_region ? &*frame : nullptr, double(now) / qpc_per_ms());
                report_progress(calibration->progress());
                if (result) {
                    if (result->usable()) {
                        apply_calibration(result->learned);
                        if (stage->autocorrect) stage->autocorrect->reset();
                    }
                    journal("AutoCalibrate: %d scenes, %d clean, %d HUD curve checks, "
                            "%d depth votes, %d blend votes, %s",result->scenes,result->clean,
                            result->checked,result->flip_y.yes+result->flip_y.no,
                            result->linear.yes+result->linear.no,
                            result->usable() ? "saved and applied" : "no change");
                    calibration.reset();
                }
            } catch (const std::exception& e) {
                journal("AutoCalibrate stopped: %s", e.what());
                auto stopped = calibration->progress();
                stopped.phase = CalibrationPhase::Error;
                report_progress(stopped);
                calibration.reset();
            }
        }
        // A loaded profile needs no further full-frame copies. Only save
        // missing decisions once per session, on a worker after Present.
        try {
            if (reviewed.valid() && reviewed.wait_for(std::chrono::seconds(0))==std::future_status::ready)
                journal("Layer analysis: local profile %s",reviewed.get()?"completed":"unchanged");
            if (review && stage->layer_sample && review->observe(*stage->layer_sample)) {
                reviewed=std::async(std::launch::async,&LayerReview::save_missing,std::move(*review));
                review.reset();
            }
        } catch (const std::exception& e) {
            journal("Layer analysis: local profile unchanged (%s)",e.what());
            review.reset();
        }
        // Never waited for. Said when it has changed, and not more than once a minute.
        if (MarkerCounts counted; stage->hud && stage->hud->read_markers(stage->gpu.ctx.Get(), counted)) {
            bubbles = counted;
            bubbles_at = now;
            if (now >= bubbles_next && (counted.scene != bubbles_told.scene ||
                                        counted.sheet != bubbles_told.sheet ||
                                        counted.returned != bubbles_told.returned)) {
                journal("%s", InterfaceMarkers::said(counted).c_str());
                bubbles_told = counted;
                bubbles_next = now + int64_t(60000 * qpc_per_ms());
            }
        }
        // A read-back can stall the CPU. Submit the eyes FIRST. The bridge
        // keeps this picture ours until the next successful acquire.
        // A first session with a game: what is needed to tune it comes by itself, but not
        // for ever. Of a picture without a scene only the account is kept: it says why,
        // and that is when it is needed most.
        if (record_every > 0 && got && now >= next_record && account.empty()) {
            // Often at first, then less and less: a long play is seen to its end.
            const double often = recorded < 10 ? 1.0 : recorded < 20 ? 3.0 : 6.0;
            next_record = now + int64_t(often * record_every * 1000.0 * qpc_per_ms());
            if (!frame->info.flat && recorded < 40) {
                ++recorded;
                controls.capture = true;
            } else if (frame->info.flat && told_flat < 8) {
                ++told_flat;
                bridge.ask_diary();
                asked_at = now;
                account = capture_name(game_name);
                layer_note.clear();
                account.replace_filename(account.stem().string() + "_flat.txt");
            }
        }
        std::string correction_note;
        if (controls.incident) {
            controls.incident = false;
            measures_wanted = true;
            // The passes of a picture are asked for below: in two views, with what each eye
            // holds before each of them.
            if (ViewsBlock* views = own_views().views()) InterlockedExchange(&views->steps, 1);
            if (stage->autocorrect && frame) {
                correction_note = "\nAutoCorrect: " + stage->autocorrect->mark(double(now)/qpc_per_ms());
                std::istringstream lines(correction_note.substr(1));
                for (std::string line; std::getline(lines,line);) journal("%s",line.c_str());
            }
            if (frame && !frame->info.flat) {
                const auto sample = hud_sample();
                if (!sample.empty()) correction_note += "\n" + sample;
            }
        }
        if (controls.capture && frame && (frame->info.flat || frame->info.excluded_region) && !capture) {
            // A flat bridge slot can still contain depth bytes from an older
            // picture. Never write these next to today's colour as a pair.
            controls.capture=false;
            measures_wanted=false;
            if (!flat_capture->busy()) {
                bridge.ask_diary();
                asked_at=now;
                account=capture_name(game_name);
                layer_note="No depth supplied for the requested frame." + correction_note;
                account.replace_filename(account.stem().string()+"_flat.txt");
                std::ofstream(account,std::ios::binary)<<layer_note<<'\n';
                flat_report=account;
                FlatPicture picture;
                ComPtr<ID3D11Resource> shown;
                ComPtr<ID3D11Texture2D> texture;
                frame->color->GetResource(&shown);
                if (SUCCEEDED(shown.As(&texture))) {
                    D3D11_TEXTURE2D_DESC desc;
                    texture->GetDesc(&desc);
                    picture={desc.Width,desc.Height,desc.Format,frame->info.color_space,
                             read_back(stage->gpu.device.Get(),stage->gpu.ctx.Get(),texture.Get())};
                }
                auto stem=account;
                flat_capture->start(bridge.producer_id(),bridge.engine_generation(),stem.replace_extension(),
                                    double(now)/qpc_per_ms(),std::move(picture));
            }
        }
        if (flat_capture->tick(double(now)/qpc_per_ms())) {
            const auto& text=flat_capture->report();
            journal("%s",text.substr(0,text.find('\n')).c_str());
            // The diary rewrites the file with the note, whenever it arrives.
            if (account==flat_report) layer_note+="\n"+text;
            std::ofstream(flat_report,std::ios::binary|std::ios::app)<<'\n'<<text<<'\n';
        }
        if ((controls.capture || due) && frame && !frame->info.excluded_region) {
            controls.capture = false;
            captured = captured || due;
            if (frame) {
                FrameData data;
                std::string err;
                const std::filesystem::path path = capture ? capture : capture_name(game_name);
                if (capture_frame(stage->gpu.device.Get(), stage->gpu.ctx.Get(),
                                  frame->color.Get(), frame->depth.Get(),
                                  frame->clean.Get(),
                                  // The interface alone, whichever way it came: a
                                  // capture can then be played again as it was sent.
                                  frame->layer ? frame->layer.Get() : frame->over.Get(),
                                  {frame->info.reversed_depth, frame->info.own_from,
                                   frame->info.own_to},
                                  frame->info.color_space, data, err)) {
                    // Report this precise original, even between two live probes.
                    const auto applied=stage->applied_layers;
                    layer_note=analyse_layers(data).report()+
                        ". Applied: depth "+(applied.flip_y?"flip Y":"upright")+
                        ", HUD "+(controls.hud_in_relief?"in scene":applied.linear?"linear":
                                   frame->clean?"encoded":frame->layer?"separate":frame->over?"over each eye":"visual");
                    journal("%s (%s)",layer_note.c_str(),path.filename().string().c_str());
                    // Counted within the last second: this very view.
                    if (bubbles_at && now - bubbles_at < int64_t(1000 * qpc_per_ms())) {
                        const auto counts = InterfaceMarkers::said(bubbles);
                        journal("%s", counts.c_str());
                        layer_note += "\n" + counts;
                    }
                    layer_note += correction_note;
                    const auto save = [path, data = std::move(data)] {
                        std::string why;
                        if (save_frame(path, data, why))
                            std::printf("captured: %s\n", path.string().c_str());
                        else
                            std::printf("capture: %s\n", why.c_str());
                    };
                    saving = std::async(std::launch::async, save);
                    if (capture) saving.wait();         // someone waits for that very file
                    if (capture) captured = true;       // a manual mark can precede the automatic shot
                    account = std::filesystem::path(path).replace_extension(".txt");
                    // Some producers have no pass diary, or close before answering.
                    // Keep the measurements beside the capture in that case too.
                    if (account!=path && (!capture || account==owned_report || !std::filesystem::exists(account))) {
                        std::ofstream report(account, std::ios::binary);
                        report << layer_note << '\n';
                        report.close();
                        if (capture && report) owned_report = account;
                        bridge.ask_diary();
                        asked_at = now;
                        // A hologram, a pane of glass: the depth in use knows nothing of them, and
                        // the game may keep them in another. Two seconds of every depth measured.
                        if (measures_wanted && !capture && !record_every && !flat_capture->busy()) {
                            flat_report = account;
                            flat_capture->start(bridge.producer_id(), bridge.engine_generation(),
                                                std::filesystem::path(path).replace_extension(),
                                                double(now)/qpc_per_ms(), {}, "Relief capture");
                        }
                    } else account.clear();
                } else
                    std::printf("capture: %s\n", err.c_str());
                measures_wanted = false;
            }
        }
        // The sensor is told what was learned, and says what it found. One that
        // is older than this has no such channel: nothing happens.
        if (now >= next_recipe && bridge.connected()) {
            next_recipe = now + int64_t(1000 * qpc_per_ms());
            if (recipes.attach(bridge.producer_id())) {
                const auto generation = bridge.engine_generation();
                if (lessons.remembered().valid()) recipes.offer(lessons.remembered(),generation);
                if (const auto r = recipes.reported(generation); r.valid() && !(r == lessons.recipe())) {
                    lessons.found(r);
                    journal("Depth recipe: %s%s, format %u, %.3f x %.3f of the picture%s%s",
                            site_name(DepthSite(r.site)),r.two_queues?", two queues":"",r.format,
                            r.width_ratio/1000.,r.height_ratio/1000.,r.reversed?", reversed":"",r.flipped?", flipped":"");
                }
            }
        }
        if (got && !frame->info.relayed && !hidden_test && !capture && !record_every) {
            if (!survey_since || survey_flat!=frame->info.flat) {
                survey_since=now;
                survey_flat=frame->info.flat;
                if (!survey_flat) notify_depth("READY");
                survey_reported=false;
            }
            if (!survey_pending && (!survey_reported || survey_flat) && account.empty() && now>=survey_next &&
                now-survey_since>=int64_t((survey_flat?5000:2000)*qpc_per_ms())) {
                bridge.ask_diary();
                asked_at=now;
                survey_pending=survey_reported=true;
                survey_next=now+int64_t((survey_flat?15000:8000)*qpc_per_ms());
            }
        }
        // Two views whose interface stays in: the passes of one picture, kept in a file.
        if (stage->views_log_wanted && account.empty() && !survey_pending && bridge.connected()) {
            stage->views_log_wanted = false;
            bridge.ask_diary();
            asked_at = now;
            account = capture_name(game_name);
            layer_note.clear();
            account.replace_filename(account.stem().string() + "_views.txt");
            journal("Interface: what the game draws goes to %s", account.filename().string().c_str());
        }
        // How the game makes its pictures comes a little after the capture.
        if (std::string text; (!account.empty() || survey_pending) && bridge.read_diary(text)) {
            for (const char* label : {"depth status: ","depth survey: ","depth skipped: ","stereo continuity: ",
                                      "submission wait: ","colour relay: ","stamped scene pass: ",
                                      "interface: ","two views: "}) {
                const auto start=text.find(label);
                if (start==std::string::npos) continue;
                const auto end=text.find_first_of("\r\n",start);
                journal("%s",text.substr(start,end-start).c_str());
                if (survey_flat && std::strcmp(label,"depth status: ")==0) {
                    const auto from=start+std::strlen(label);
                    const auto code=text.substr(from,end-from);
                    // The diary is asynchronous. Let a real stereo frame clear the warning.
                    if (code!="READY") notify_depth(code);
                }
            }
            if (!account.empty()) {
                std::ofstream diary(account, std::ios::binary);
                diary << text;
                if (!layer_note.empty()) diary << '\n' << layer_note << '\n';
            }
            survey_pending=false;
            account.clear();
        } else if (now - asked_at > int64_t(5000 * qpc_per_ms())) {
            survey_pending=false;
            account.clear();                    // this game does not answer
        }
        if (!redraw)
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 1, QS_ALLINPUT);
    }
    timeEndPeriod(1);
    if (saving.valid()) saving.wait();
    calibration.reset();
    diagnostics.close();
    flush_grids();
    if (bridge.connected()) {
        tell_session();
        history.finish(write_lifecycle);
        finish_scanner();
    }
    stage->lessons = nullptr;
    lessons.finish();
    if (const auto why=lessons.trouble(); !why.empty()) journal("Learned game not saved: %s",why.c_str());
    if (total.shown) journal("the engine leaves");
    if (dump && frame) stage->dump(*frame, effective(frame), dump);
    stage->finish_corrections();
    if (total.shown)
        std::printf("engine: shown %d, missed %d, age at present %.1f ms "
                    "(worst %.1f), GPU %.2f ms per picture\n",
                    total.shown, total.missed, total.age_sum / total.shown,
                    total.age_worst, stage->timer.mean_ms());
    frame.reset();
    own_views().left();
    bridge.disconnect();
    hide_panel();
    if (stage->sequential) {
        // What the player found with the glasses on is kept for the next time.
        std::error_code ignored;
        std::filesystem::create_directories(sequential_plan.file.parent_path(), ignored);
        std::ofstream out(sequential_plan.file, std::ios::binary | std::ios::trunc);
        out << to_ini(stage->sequential->shutter());
        if (!out.flush()) {
            journal("sequential: the calibration could not be written");
            if (launcher_card) session_result = 12;
        }
        const SequentialStats all = stage->sequential->stats();
        journal("sequential: %lld hitches in %lld pictures (kept 2 refreshes: %lld, 3: %lld, more: %lld), "
                "%lld pairs shown, %lld let go; put back on top %lld times", all.hitches, all.pictures,
                all.kept[0], all.kept[1], all.kept[2], all.pairs, all.dropped, raised);
        std::printf("sequential: %lld hitches in %lld pictures\n", all.hitches, all.pictures);
    }
    stage.reset(); // the weaver must restore its window procedure before DestroyWindow
    DestroyWindow(window);
    if (dark) DestroyWindow(dark);
    at_end_of_session = nullptr;
    if (borrowed && !borrowed->restore()) session_result = 9;
    borrowed.reset();
    if (clock_mode && !clock_mode->restore()) session_result = 9;
    clock_mode.reset();
    if (owner) CloseHandle(owner);
    SetEvent(gone);
    if (session && !session_result && !game_name.empty() && total.shown == 0) return 8;
    return frames > 0 && total.shown < frames ? 1 : session_result;
} catch (const KatangaError& e) {
    std::fprintf(stderr, "Katanga: %s\n", e.what());
    journal("Katanga: %s", e.what());
    return 11;
} catch (const LeiaError& e) {
    std::fprintf(stderr, "LeiaSR: %s\n", e.what());
    journal("LeiaSR: %s", e.what());
    return 10;
} catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
}
