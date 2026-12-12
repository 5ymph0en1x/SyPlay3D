// sj3d_engine: takes a game's pictures from the bridge, makes the two eyes, and
// shows them in one of the projector's signals.
//
// It lives in a window of the main screen, or covers another one whole (--screen).
// No display mode is created: with --hz, that screen goes to one it already has,
// for as long as the engine runs.
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <vector>

#include "apps/args.h"
#include "apps/screen.h"
#include "bridge/consumer.h"
#include "core/capture.h"
#include "core/layout.h"
#include "core/pacer.h"
#include "core/profile.h"
#include "relief/colour.h"
#include "relief/interface.h"
#include "relief/packer.h"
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
        }
    }
    void begin(ID3D11DeviceContext* ctx, bool scene) {
        Set& s = sets_[next_];
        if (s.pending) collect(ctx, s);
        s.scene = scene;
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
        for (auto& s : sets_) s.scene = false;
    }

private:
    static constexpr int kSets = 8;
    struct Set {
        ComPtr<ID3D11Query> clock, begin, end;
        bool pending = false, scene = false;
    };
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
    std::vector<double> ages;

    void add(Pacer::Sample s) {
        if (!s.scene) {
            ++flat;
            return;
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
// seen. "High" is as far as it is safe to go: above it, NVIDIA cards that plan their own
// work have been seen to hang.
std::string go_first(ID3D11Device* device) {
    using SetClass = LONG(APIENTRY*)(HANDLE, int);
    constexpr int kHigh = 4;                // D3DKMT_SCHEDULINGPRIORITYCLASS_HIGH
    LONG status = -1;
    if (const HMODULE gdi = GetModuleHandleW(L"gdi32.dll"))
        if (const auto set = reinterpret_cast<SetClass>(reinterpret_cast<void*>(
                GetProcAddress(gdi, "D3DKMTSetProcessSchedulingPriorityClass"))))
            status = set(GetCurrentProcess(), kHigh);
    ComPtr<IDXGIDevice> dxgi;
    HRESULT hr = device->QueryInterface(IID_PPV_ARGS(&dxgi));
    if (SUCCEEDED(hr)) hr = dxgi->SetGPUThreadPriority(7);
    char text[96];
    std::snprintf(text, sizeof text, "before the game on the card: %s, %s",
                  status == 0 ? "yes" : "refused", SUCCEEDED(hr) ? "yes" : "refused");
    return text;
}

// What the keys change.
struct Controls {
    ReliefSettings relief;
    InterfaceSettings hud;
    HdrSettings hdr;
    bool hud_in_relief = false;   // H: left in the picture, as the game drew it
    Signal signal = Signal::Sbs1080;
    bool flat = false;         // 0: the plain picture in both eyes
    bool changed = true;       // redraw even without a new picture
    bool capture = false;
    bool quit = false;
} controls;

constexpr char kKeys[] =
    "1 fp720  2 fp1080  3 tab1080  4 sbs1080  A anaglyph | up/down relief  "
    "left/right convergence  F it follows | page up/down interface depth  H interface in the "
    "relief | M objective markers  0 flat  L two layers  C capture  Esc quit";

// Fixed, or following: then it is a preference on top of what it finds.
void move_plane(float by) {
    ReliefSettings& r = controls.relief;
    if (r.follow) r.closer = std::clamp(r.closer * by, 0.2f, 5.0f);
    else r.convergence_q = std::clamp(r.convergence_q * by, 1e-5f, 1.0f);
}

void on_key(WPARAM key) {
    ReliefSettings& r = controls.relief;
    InterfaceSettings& hud = controls.hud;
    switch (key) {
        case '1': controls.signal = Signal::Fp720; break;
        case '2': controls.signal = Signal::Fp1080; break;
        case '3': controls.signal = Signal::Tab1080; break;
        case '4': controls.signal = Signal::Sbs1080; break;
        case 'A': controls.signal = Signal::Anaglyph; break;
        case 'L': r.two_layers = !r.two_layers; break;
        case 'F': r.follow = !r.follow; break;
        case '0': controls.flat = !controls.flat; break;
        case 'C': controls.capture = true; break;
        case 'H': controls.hud_in_relief = !controls.hud_in_relief; break;
        case 'M':
            hud.markers = !hud.markers;
            std::printf("objectives: %s\n", hud.markers ? "in the scene" : "with the HUD");
            break;
        case VK_PRIOR: hud.depth = (std::min)(hud.depth + 0.001f, hud.limit); break;
        case VK_NEXT: hud.depth = (std::max)(hud.depth - 0.001f, -hud.limit); break;
        case VK_UP: r.relief = (std::min)(r.relief + 0.001f, 0.04f); break;
        case VK_DOWN: r.relief = (std::max)(r.relief - 0.001f, 0.0f); break;
        // Right: the screen plane moves away, the scene comes out.
        case VK_RIGHT: move_plane(1.0f / 1.05f); break;
        case VK_LEFT: move_plane(1.05f); break;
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
                layout_of(controls.signal).name);
}

// The same keys, with Ctrl and Alt, work while the game has the keyboard.
constexpr UINT kEverywhere[] = {VK_UP, VK_DOWN, VK_LEFT, VK_RIGHT, VK_PRIOR, VK_NEXT,
                                '0',   'H',     'L',     'C',      'F', 'M'};

void listen_everywhere(HWND window) {
    for (const UINT key : kEverywhere)
        if (!RegisterHotKey(window, int(key), MOD_CONTROL | MOD_ALT |
                            (key == 'M' ? MOD_NOREPEAT : 0), key))
            std::printf("Ctrl+Alt+%c (key %u) is taken by another program\n",
                        key >= '0' && key <= 'Z' ? char(key) : '?', key);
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

// The window's picture keeps the signal's shape, at most 70 % of the desk; on a
// screen of its own it covers it.
void fit_window(HWND window, const SignalLayout& l, const Screen* own) {
    if (own) {
        const RECT& r = own->place;
        SetWindowPos(window, HWND_TOPMOST, r.left, r.top, r.right - r.left, r.bottom - r.top,
                     SWP_NOACTIVATE);
        if (own->width() != l.width || own->height() != l.height)
            std::printf("this screen is in %dx%d, the signal %s is %dx%d: it is stretched, "
                        "and the projector will not read it right\n",
                        own->width(), own->height(), l.name, l.width, l.height);
        return;
    }
    RECT desk = {};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &desk, 0);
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
    std::unique_ptr<InterfaceLayer> hud;
    std::unique_ptr<ColourConverter> colour;
    int64_t last_draw = 0, last_interface = 0;
    std::unique_ptr<Packer> packer;
    GpuTimer timer;
    ComPtr<IDXGISwapChain2> chain;
    HANDLE can_present = nullptr;
    Signal signal = Signal::Anaglyph;

    static LUID luid_of(ID3D11Device* device) {
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> adapter;
        DXGI_ADAPTER_DESC desc = {};
        check(device->QueryInterface(IID_PPV_ARGS(&dxgi)), "IDXGIDevice");
        check(dxgi->GetAdapter(&adapter), "GetAdapter");
        check(adapter->GetDesc(&desc), "GetDesc");
        return desc.AdapterLuid;
    }

    Stage(HWND window, bool warp, const LUID* on, Signal first)
        : gpu(make_gpu(warp, on)),
          adapter(luid_of(gpu.device.Get())),
          stamp(shaders.stamp()),
          relief(std::make_unique<ReliefRenderer>(gpu.device.Get(), shaders)),
          hud(std::make_unique<InterfaceLayer>(gpu.device.Get(), shaders)),
          colour(std::make_unique<ColourConverter>(gpu.device.Get(), shaders)),
          packer(std::make_unique<Packer>(gpu.device.Get(), shaders)),
          timer(gpu.device.Get()),
          signal(first) {
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> card;
        ComPtr<IDXGIFactory2> factory;
        check(gpu.device.As(&dxgi), "IDXGIDevice");
        check(dxgi->GetAdapter(&card), "GetAdapter");
        check(card->GetParent(IID_PPV_ARGS(&factory)), "IDXGIFactory2");
        const SignalLayout& l = layout_of(signal);
        DXGI_SWAP_CHAIN_DESC1 desc = {};
        desc.Width = l.width;
        desc.Height = l.height;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.Scaling = DXGI_SCALING_STRETCH;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        desc.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
        ComPtr<IDXGISwapChain1> made;
        check(factory->CreateSwapChainForHwnd(gpu.device.Get(), window, &desc, nullptr,
                                              nullptr, &made),
              "the window's swap chain");
        factory->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER);
        check(made.As(&chain), "IDXGISwapChain2");
        check(chain->SetMaximumFrameLatency(1), "frame latency");
        can_present = chain->GetFrameLatencyWaitableObject();
    }
    ~Stage() {
        if (can_present) CloseHandle(can_present);
    }
    Stage(const Stage&) = delete;
    Stage& operator=(const Stage&) = delete;

    void set_signal(Signal next) {
        if (next == signal) return;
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
            auto p = std::make_unique<Packer>(gpu.device.Get(), shaders);
            auto h = std::make_unique<InterfaceLayer>(gpu.device.Get(), shaders);
            auto c = std::make_unique<ColourConverter>(gpu.device.Get(), shaders);
            relief = std::move(r);
            packer = std::move(p);
            hud = std::move(h);
            colour = std::move(c);
            std::printf("shaders reloaded\n");
            return true;
        } catch (const GpuError& e) {
            std::printf("shaders kept as they were: %s\n", e.what());
            return false;
        }
    }

    void draw(const BridgeFrame& frame, const ReliefSettings& settings,
              ID3D11RenderTargetView* target) {
        const DepthLayout layout(frame.info.reversed_depth, frame.info.own_from,
                                 frame.info.own_to);
        const bool apart = (frame.clean || frame.layer) && !frame.info.flat &&
                           !controls.flat && !controls.hud_in_relief;
        // A floating-point picture that says nothing of itself is scRGB.
        ColorSpace space = frame.info.color_space;
        if (frame.color_format == DXGI_FORMAT_R16G16B16A16_FLOAT && space == ColorSpace::Sdr)
            space = ColorSpace::ScRgb;
        ID3D11ShaderResourceView* const whole =
            colour->to_sdr(gpu.ctx.Get(), frame.color.Get(), space, controls.hdr, 0);
        ID3D11ShaderResourceView* const clean =
            !apart ? nullptr
            : frame.clean
                ? colour->to_sdr(gpu.ctx.Get(), frame.clean.Get(), space, controls.hdr, 1)
                : hud->under(gpu.ctx.Get(), whole, frame.layer.Get(), controls.hud);
        const int64_t now = qpc();
        const double since = double(now - last_draw) / qpc_per_ms();
        last_draw = now;
        // A flat picture has no distances to follow.
        ReliefSettings s = settings;
        s.follow = s.follow && !frame.info.flat;
        if (since > 500.0) relief->restart();
        relief->render(gpu.ctx.Get(), apart ? clean : whole, frame.depth.Get(), layout, s,
                       float(since));
        if (apart) {
            const double without = double(now - last_interface) / qpc_per_ms();
            if (without > 500.0) hud->restart();
            hud->render(gpu.ctx.Get(), whole, clean, *relief, controls.hud, float(without));
            last_interface = now;
        }
        packer->render(gpu.ctx.Get(), target, signal,
                       apart ? hud->eye_linear(0) : relief->eye_linear(0),
                       apart ? hud->eye_linear(1) : relief->eye_linear(1));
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

    HRESULT present(const BridgeFrame* frame, const ReliefSettings& settings, UINT interval) {
        ComPtr<ID3D11Texture2D> back;
        check(chain->GetBuffer(0, IID_PPV_ARGS(&back)), "GetBuffer");
        D3D11_RENDER_TARGET_VIEW_DESC view = {};
        view.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        view.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        ComPtr<ID3D11RenderTargetView> target;
        check(gpu.device->CreateRenderTargetView(back.Get(), &view, &target), "target");
        if (frame) {
            timer.begin(gpu.ctx.Get(), !frame->info.flat && settings.relief > 0);
            draw(*frame, settings, target.Get());
            timer.end(gpu.ctx.Get());
        } else {
            const float black[4] = {0, 0, 0, 1};
            gpu.ctx->ClearRenderTargetView(target.Get(), black);
        }
        return chain->Present(interval, 0);
    }

    void dump(const BridgeFrame& frame, const ReliefSettings& settings,
              const std::filesystem::path& path) {
        const SignalLayout& l = layout_of(signal);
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
    // Read-only inventory for the launcher, including the driver's hidden modes.
    // Listing screens must never restore or change a mode.
    if (args.flag("--outputs")) {
        int index = 0;
        for (auto& s : screens()) {
            BorrowedMode mode(s);
            std::printf("%d %llu %d %d %d %d %d %d %d %d\n", ++index, s.identity,
                        int(s.main), s.width(), s.height(), s.hz(),
                        int(mode.has(1920,2205,24)), int(mode.has(1280,1470,50)),
                        int(mode.has(1920,1080,24)), int(mode.has(1920,1080,50)));
        }
        return 0;
    }
    const char* session = args.value("--session");
    const char* monitor = args.value("--monitor");
    const bool no_markers = args.flag("--no-markers");
    if (session && std::strcmp(session,"sj3d_source.exe") && std::strcmp(session,"Cyberpunk2077.exe"))
        return 2;
    const auto owner_id = DWORD(args.number("--owner", 0));
    const HANDLE owner = owner_id ? OpenProcess(SYNCHRONIZE, FALSE, owner_id) : nullptr;
    if (owner_id && !owner) return 2;
    const bool hidden_test = args.flag("--test-session");
    if (hidden_test) disable_test_journal();
    else return_forgotten_mode();
    const int frames = int(args.number("--frames", 0));
    const double patience = args.number("--wait", 0);   // seconds without a game
    const bool show_stats = args.flag("--stats");
    const bool warp = args.flag("--warp");
    if (hidden_test && (!warp || monitor || !session || std::strcmp(session,"sj3d_source.exe"))) return 2;
    const bool in_turn = args.flag("--in-turn");          // not before the game: to compare
    // Given here, they win over the game's profile.
    const double wanted_relief = args.number("--relief", -1);
    const double wanted_convergence = args.number("--convergence", -1);
    const auto settle_controls = [&](const Profile& p) {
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
        controls.hud.markers = !no_markers && p.objective_markers.value_or(0.0f) > 0.5f;
        controls.relief.follow = wanted_convergence < 0 && p.follow.value_or(0.0f) > 0.5f;
        controls.relief.closer = 1.0f;
        controls.hdr.white = p.hdr_white.value_or(HdrSettings().white);
        controls.hdr.peak = p.hdr_peak.value_or(HdrSettings().peak);
    };
    settle_controls({});
    const char* dump = args.value("--dump");
    const char* capture = args.value("--capture");
    const double record_every = args.number("--record", 0);     // seconds
    int wanted_screen = int(args.number("--screen", 0));
    const int hz = int(args.number("--hz", 0));
    const bool args_create = args.flag("--create-mode");
    auto all_screens = screens();
    if (monitor) {
        if (wanted_screen || args_create) return 2;
        for (size_t i = 0; i < all_screens.size(); ++i) {
            const auto& s = all_screens[i];
            if (!s.identity || std::to_string(s.identity) != monitor) continue;
            if (s.main || wanted_screen) return 3;
            wanted_screen = int(i + 1);
        }
        if (!wanted_screen || (hz != 24 && hz != 50)) return 3;
    }
    if (args.flag("--screens") || wanted_screen < 0 ||
        wanted_screen > int(all_screens.size())) {
        for (size_t i = 0; i < all_screens.size(); ++i)
            std::printf("screen %zu: %dx%d at %d Hz%s\n", i + 1, all_screens[i].width(),
                        all_screens[i].height(), all_screens[i].hz(),
                        all_screens[i].main ? ", the main one" : "");
        return wanted_screen ? 2 : 0;
    }
    Screen* const own_screen = wanted_screen ? &all_screens[wanted_screen - 1] : nullptr;
    if (const char* name = args.value("--signal");
        name && !parse_signal(name, controls.signal)) {
        std::fprintf(stderr, "unknown signal: %s\n", name);
        return 2;
    }
    if (session && (args_create || (wanted_screen && !monitor) ||
                    (!monitor && controls.signal != Signal::Anaglyph))) return 3;
    if (!args.rest().empty()) {
        std::fprintf(stderr,
                     "sj3d_engine [--signal fp720|fp1080|tab1080|sbs1080|anaglyph] "
                     "[--relief 0.015] [--convergence 0.025]\n            [--screen N [--hz 50] [--create-mode]] [--screens] [--record seconds] [--frames N] "
                     "[--wait seconds] [--dump file.png] [--capture file.sj3d] "
                     "[--stats] [--warp]\n%s\n",
                     kKeys);
        return 2;
    }

    gone = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    SetConsoleCtrlHandler(on_console, TRUE);
    std::optional<BorrowedMode> borrowed;
    // The main screen is the player's desk: its mode is never touched.
    if (own_screen && !own_screen->main) borrowed.emplace(*own_screen);
    Pacer pacer;
    // Frame packing is a mode of the screen: it is needed, not asked for. The other
    // signals fit an ordinary picture, at the rate the player chose or found.
    bool packed = false;
    const auto settle_screen = [&] {
        if (!own_screen) return;
        const SignalLayout& l = layout_of(controls.signal);
        const bool was_packed = packed;
        packed = l.height > l.width;
        const int packed_hz = hz > 0 ? hz : l.millihz / 1000;
        if (borrowed && packed && args_create) borrowed->create(l.width, l.height, packed_hz);
        if (borrowed && (packed || hz > 0 || was_packed)) {
            const int rate = packed ? packed_hz : hz;
            if (session && (!own_screen->look() || !borrowed->has(l.width, l.height, rate)))
                throw GpuError("display mode unavailable");
            if (!borrowed->want(l.width, l.height, rate) && session)
                throw GpuError("display mode refused");
        }
        pacer.restart(1000.0 / true_rate(own_screen->hz()));
    };
    settle_screen();
    at_end_of_session = [&] { borrowed.reset(); };
    WNDCLASSW cls = {};
    cls.lpfnWndProc = window_proc;
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.lpszClassName = L"SyLCJeux3D";
    RegisterClassW(&cls);
    HWND window = CreateWindowExW(
        0, cls.lpszClassName, L"SyPlay 3D",
        own_screen ? WS_POPUP : WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, 60,
        60, 960, 540,
        nullptr, nullptr, cls.hInstance, nullptr);
    if (!window) throw GpuError("the window could not be created");
    fit_window(window, layout_of(controls.signal), own_screen);
    if (!hidden_test) ShowWindow(window, SW_SHOWNOACTIVATE);
    if (own_screen) ShowCursor(FALSE);
    std::printf("%s\nwith Ctrl+Alt while the game is played: arrows, page up/down, 0, F, H, L, M, C\n",
                kKeys);
    if (!hidden_test) listen_everywhere(window);

    auto stage = std::make_unique<Stage>(window, warp, nullptr, controls.signal);
    std::string priority = warp || in_turn ? "" : go_first(stage->gpu.device.Get());
    BridgeConsumer bridge;
    std::optional<BridgeFrame> frame;
    Stats total;
    Latency latency;
    uint64_t last_id = 0;
    bool may_present = false, black_shown = false, captured = false;
    std::optional<Pacer::Turn> turn;
    std::filesystem::path account;      // of the last capture, still to come
    std::string game_name;
    int recorded = 0, told_flat = 0;
    std::future<void> saving;           // a capture being written: 44 MB, not in our way
    int64_t next_record = 0, asked_at = 0;
    int64_t next_try = 0, next_check = 0, next_journal = 0, alone_since = qpc();
    int session_result = 0;
    if (session) {
        std::puts("SYPLAY READY");
        std::fflush(stdout);
    }
    const int64_t journal_period = int64_t((show_stats ? 2000 : 15000) * qpc_per_ms());
    Stats told;                          // at the last line of the journal
    const auto tell_session = [&] {
        const CaptureStats c = bridge.take_stats();
        const int shown = total.shown - told.shown;
        journal("shown %d, missed %d, age %.1f ms (worst %.1f), GPU %.2f ms | capture: sent %u, "
                "busy %u, settling %u, failed %u, flat %u, interface apart %u, %.2f ms each, "
                "worst %.1f (depth's copy %.1f), over 4 ms: %u",
                shown, total.missed - told.missed,
                shown ? (total.age_sum - told.age_sum) / shown : 0.0, total.age_worst_lately,
                stage->timer.mean_ms(), c.sent, c.busy, c.settling, c.failed, c.flat, c.apart,
                c.mean_ms, c.worst_us / 1000.0, c.worst_copy_us / 1000.0, c.slow);
        if (c.repeated > c.sent / 5) {
            journal("    %u pictures were shown without a draw", c.repeated);
            say_once("this game shows made-up pictures between its own: turn its frame "
                     "generation off, the engine only wants the real ones");
        }
        if (own_screen && pacer.ready()) {
            journal("    screen at %.3f Hz, lead %.1f ms, recent GPU %.2f ms, "
                    "extra refreshes %d", 1000.0 / pacer.period(), pacer.lead(),
                    stage->timer.recent_ms(), pacer.extra());
            latency.report();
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
        const int64_t now = qpc();

        if (now >= next_check) {
            if (owner && WaitForSingleObject(owner, 0) != WAIT_TIMEOUT) break;
            next_check = now + int64_t(500 * qpc_per_ms());
            bool available = true;
            if (borrowed && borrowed->watch(&available)) {
                fit_window(window, layout_of(controls.signal), own_screen);
                pacer.restart(1000.0 / true_rate(own_screen->hz()));
                turn.reset();
                controls.changed = true;
            }
            if (!available && session) {
                session_result = 3;
                break;
            }
            if (bridge.connected() && now >= next_journal) {
                next_journal = now + journal_period;
                tell_session();
            }
            if (stage->reload()) controls.changed = true;
            if (bridge.connected() && !bridge.producer_alive()) {
                std::printf("the game has closed\n");
                tell_session();
                journal("the game has closed");
                frame.reset();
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
        if (!bridge.connected() && now >= next_try) {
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
                    stage.reset();
                    stage = std::make_unique<Stage>(window, warp, &card, controls.signal);
                    if (!in_turn) priority = go_first(stage->gpu.device.Get());
                    may_present = false;
                }
                if (bridge.connect(stage->gpu.device.Get(), kDefaultBridge, err)) {
                    const std::string name = bridge.game_name();
                    if (session && _stricmp(name.c_str(), session)) {
                        session_result = 6;
                        break;
                    }
                    game_name = name;
                    next_record = now + int64_t(record_every * 1000.0 * qpc_per_ms());
                    const auto path = profile_path(name);
                    Profile profile;
                    const bool known = std::filesystem::exists(path);
                    if (!load_profile(path, profile, err)) std::printf("%s\n", err.c_str());
                    settle_controls(profile);
                    if (session) {
                        std::puts("SYPLAY CONNECTED");
                        std::fflush(stdout);
                    }
                    std::printf("a game is connected: %s%s\n", name.c_str(),
                                known ? ", with its profile" : "");
                    journal("%s connected%s, signal %s%s", name.c_str(),
                            known ? " with its profile" : "", layout_of(controls.signal).name,
                            own_screen ? " on a screen of its own" : "");
                    if (!priority.empty()) journal("    %s", priority.c_str());
                    next_journal = now + journal_period;
                    last_id = 0;
                    stage->timer.reset();
                    latency = {};
                    turn.reset();
                    if (own_screen) pacer.restart(1000.0 / true_rate(own_screen->hz()));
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
            stage->set_signal(controls.signal);
            settle_screen();
            turn.reset();
            fit_window(window, layout_of(controls.signal), own_screen);
            controls.changed = true;
            black_shown = false;
        }

        // Wait for the screen first, then take the newest picture: a picture
        // taken before the wait would grow old during it.
        if (!may_present) {
            const DWORD r = MsgWaitForMultipleObjects(1, &stage->can_present, FALSE, 100,
                                                      QS_ALLINPUT);
            may_present = r == WAIT_OBJECT_0;
            if (!may_present) continue;
        }
        // On a screen of its own the picture is taken late, just in time for the
        // screen's next refresh.
        if (own_screen) {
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
        const bool got = bridge.connected() &&
                         bridge.acquire(stage->gpu.ctx.Get(), fresh, 4);
        const int64_t taken = got ? qpc() : 0;
        if (got) {
            frame = std::move(fresh);
        } else if (bridge.connected()) {
            say_once(bridge.last_error());
        }
        // The first pictures of a game are often black.
        const bool due = capture && got && !captured &&
                         (total.shown >= 10 || (frames > 0 && total.shown + 1 >= frames));
        const bool redraw = got || (controls.changed && frame) || (!frame && !black_shown);
        if (redraw) {
            const ReliefSettings settings = effective(frame);
            // Once paced, use interval zero: interval one cost a picture per
            // second at 23.976 Hz. The window still flips between refreshes.
            check(stage->present(frame ? &*frame : nullptr, settings, turn ? 0 : 1), "Present");
            may_present = false;
            controls.changed = false;
            black_shown = !frame;
            if (got) {
                const double age = double(qpc() - frame->info.qpc) / qpc_per_ms();
                const int skipped =
                    last_id && frame->info.frame_id > last_id
                        ? int(frame->info.frame_id - last_id - 1)
                        : 0;
                last_id = frame->info.frame_id;
                total.add(age, skipped);
                UINT count = 0;
                if (turn && SUCCEEDED(stage->chain->GetLastPresentCount(&count)))
                    pacer.submitted(count, *turn, double(frame->info.qpc) / qpc_per_ms(),
                                    double(taken) / qpc_per_ms(),
                                    !frame->info.flat && settings.relief > 0);
            }
            turn.reset();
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
                account.replace_filename(account.stem().string() + "_flat.txt");
            }
        }
        if (controls.capture || due) {
            controls.capture = false;
            captured = captured || due;
            if (frame) {
                FrameData data;
                std::string err;
                const std::filesystem::path path = capture ? capture : capture_name(game_name);
                if (capture_frame(stage->gpu.device.Get(), stage->gpu.ctx.Get(),
                                  frame->color.Get(), frame->depth.Get(),
                                  frame->clean.Get(), frame->layer.Get(),
                                  {frame->info.reversed_depth, frame->info.own_from,
                                   frame->info.own_to},
                                  frame->info.color_space, data, err)) {
                    const auto save = [path, data = std::move(data)] {
                        std::string why;
                        if (save_frame(path, data, why))
                            std::printf("captured: %s\n", path.string().c_str());
                        else
                            std::printf("capture: %s\n", why.c_str());
                    };
                    saving = std::async(std::launch::async, save);
                    if (capture) saving.wait();         // someone waits for that very file
                    bridge.ask_diary();
                    asked_at = now;
                    account = std::filesystem::path(path).replace_extension(".txt");
                } else
                    std::printf("capture: %s\n", err.c_str());
            }
        }
        // How the game makes its pictures comes a little after the capture.
        if (std::string text; !account.empty() && bridge.read_diary(text)) {
            std::ofstream(account, std::ios::binary) << text;
            account.clear();
        } else if (now - asked_at > int64_t(5000 * qpc_per_ms())) {
            account.clear();                    // this game does not answer
        }
        if (!redraw)
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 1, QS_ALLINPUT);
    }
    timeEndPeriod(1);
    if (saving.valid()) saving.wait();
    if (bridge.connected()) tell_session();
    if (total.shown) journal("the engine leaves");
    if (dump && frame) stage->dump(*frame, effective(frame), dump);
    if (total.shown)
        std::printf("engine: shown %d, missed %d, age at present %.1f ms "
                    "(worst %.1f), GPU %.2f ms per picture\n",
                    total.shown, total.missed, total.age_sum / total.shown,
                    total.age_worst, stage->timer.mean_ms());
    frame.reset();
    bridge.disconnect();
    DestroyWindow(window);
    at_end_of_session = nullptr;
    if (borrowed && !borrowed->restore()) session_result = 9;
    borrowed.reset();
    if (owner) CloseHandle(owner);
    SetEvent(gone);
    if (session && !session_result && !game_name.empty() && total.shown == 0) return 8;
    return frames > 0 && total.shown < frames ? 1 : session_result;
} catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
}
