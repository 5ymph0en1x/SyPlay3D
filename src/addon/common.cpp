#include "addon/common.h"
#include "addon/indirect_hook.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>

#include "bridge/own_views.h"
#include "bridge/wide_window.h"
#include "bridge/protocol.h"

extern "C" __declspec(dllexport) const char* NAME = "SyPlay3D";
extern "C" __declspec(dllexport) const char* DESCRIPTION =
    "Hands the game's pictures and the depth of their scene to the SyPlay3D engine.";

namespace sj3d {

void say(reshade::log::level level, const std::string& text) {
    static std::mutex mutex;
    static LogGate gate;
    {
        const std::lock_guard lock(mutex);
        if (!gate.allow(int(level),level==reshade::log::level::error,text,now_ms())) return;
    }
    reshade::log::message(level,text.c_str());
}

int window_rank(reshade::api::swapchain* chain) {
    const auto window=static_cast<HWND>(chain->get_hwnd());
    if (!window) return 1; // Composition surfaces have no HWND.
    if (!IsWindowVisible(window) || IsIconic(window)) return 0;
    const auto style=GetWindowLongPtrW(window,GWL_EXSTYLE);
    if (style & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) return 1;
    return GetAncestor(window,GA_ROOT)==GetForegroundWindow() ? 3 : 2;
}

double now_ms() {
    static const double per_ms = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return double(f.QuadPart) / 1000.0;
    }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return double(t.QuadPart) / per_ms;
}

std::wstring bridge_name() {
    char name[64] = "";
    size_t size = sizeof name;
    if (reshade::get_config_value(nullptr, "SJ3D", "Bridge", name, &size) && name[0])
        return std::wstring(name, name + strnlen(name, sizeof name));
    return kDefaultBridge;
}

std::string program_name() {
    char path[MAX_PATH] = "";
    GetModuleFileNameA(nullptr, path, MAX_PATH);
    const char* file = std::strrchr(path, '\\');
    return file ? file + 1 : path;
}

const CaptureStats& Ledger::add(Publish result, double cost_ms, double copy_ms, bool flat,
                                bool apart) {
    switch (result) {
        case Publish::Done:
            ++stats_.sent;
            stats_.flat += flat;
            stats_.apart += apart;
            break;
        case Publish::Busy: ++stats_.busy; break;
        case Publish::Settling: ++stats_.settling; break;
        case Publish::Failed: ++stats_.failed; break;
        case Publish::Idle: break;
    }
    stats_.slow += cost_ms > 4.0;
    stats_.mean_ms += 0.01f * (float(cost_ms) - stats_.mean_ms);
    stats_.worst_us = uint32_t(cost_ms * 1000.0);
    stats_.worst_copy_us = uint32_t(copy_ms * 1000.0);
    sum_ += cost_ms;
    ++count_;
    if (cost_ms > worst_) {
        worst_ = cost_ms;
        worst_copy_ = copy_ms;
    }
    return stats_;
}

std::string Ledger::text() {
    char line[200];
    std::snprintf(line, sizeof line,
                  "capture: %u sent, %u busy, %u settling, %u failed; %.3f ms each, worst %.3f "
                  "(%.3f of it the depth's copy)\n",
                  stats_.sent, stats_.busy, stats_.settling, stats_.failed,
                  count_ ? sum_ / count_ : 0.0, worst_, worst_copy_);
    sum_ = worst_ = worst_copy_ = 0;
    count_ = 0;
    return line;
}

ColorSpace color_space_of(reshade::api::swapchain* chain,uint32_t* raw) {
    const auto space=chain->get_color_space();
    if(raw) *raw=uint32_t(space);
    switch (space) {
        case reshade::api::color_space::hdr10_pq: return ColorSpace::Pq;
        case reshade::api::color_space::scrgb: return ColorSpace::ScRgb;
        default: return ColorSpace::Sdr;
    }
}

// ReShade may rewrite its INI. The launcher owns a separate, per-game receipt.
// Read only its fixed header, never a path or a command from the file.
static bool capture_only() {
    std::wstring exe(32768, L'\0');
    const DWORD n = GetModuleFileNameW(nullptr, exe.data(), DWORD(exe.size()));
    if (!n || n >= exe.size()) return false;
    exe.resize(n);
    std::ifstream receipt(std::filesystem::path(exe).parent_path() / L"SyPlay3D.install",
                          std::ios::binary);
    // Keep the on-disk v3 signature used by older launchers.
    constexpr char header[] = "SyPlay 3D v3 CaptureOnly\n";
    char bytes[sizeof header - 1];
    return receipt.read(bytes, sizeof bytes) && !std::memcmp(bytes, header, sizeof bytes);
}

// Steam may already be running. Configure ReShade in this game only, before
// the first swap chain and outside DllMain. ReShade 6.9 reads this switch
// again on each effect runtime creation (including a resize or HDR change).
void configure_capture(reshade::api::device*) {
    guarded([] {
        static std::once_flag once;
        std::call_once(once, [] {
            if (!capture_only()) return;
            if (SetEnvironmentVariableW(L"RESHADE_DISABLE_EFFECT_RUNTIME", L"1"))
                say(reshade::log::level::info, "SyPlay3D: capture only requested for this process");
            else
                say(reshade::log::level::error, "SyPlay3D: failed to request capture only");
        });
    });
}

// A game started with -emulatestereo draws two views of its own, framed its own way.
// The functions that place them are replaced once, so each view is an eye's whole
// picture, of the size and as far apart as the engine asks; what was done is told to
// it. Outside DllMain: the game's program is read through.
static ViewsLink g_views;

bool own_views_mode() {
    static const bool on = started_with(GetCommandLineW(), L"-emulatestereo");
    return on;
}

bool own_views_steps() {
    ViewsBlock* const told = g_views.block();
    return told && InterlockedExchange(&told->steps, 0) != 0;
}

float own_views_weapon(int meshes) {
    ViewsBlock* const told = g_views.block();
    if (!told) return 1;
    InterlockedExchange(&told->weapon_meshes, meshes);
    return weapon_share(*told);
}

ViewRoom own_views_room() {
    const ViewsBlock* const told = g_views.block();
    if (!told) return {};
    return {{uint32_t(told->half_width), uint32_t(told->half_height)},
            {uint32_t(told->given_width), uint32_t(told->given_height)}};
}

void own_views_filled(int width, int height) {
    if (ViewsBlock* const told = g_views.block())
        InterlockedExchange(&told->filled, LONG(views_size(width, height)));
}
void own_views_copied(int width, int height) {
    if (ViewsBlock* const told = g_views.block())
        InterlockedExchange(&told->copied, LONG(views_size(width, height)));
}

void reframe_own_views(reshade::api::device* device) {
    guarded([device] {
        static std::once_flag once;
        std::call_once(once, [device] {
            if (!own_views_mode()) return;
            g_views.create(GetCurrentProcessId());
            const StereoTable table = find_stereo_table(GetModuleHandleW(nullptr));
            // Each for itself: one that is not recognised, or cannot be replaced, leaves
            // the others as useful as they are.
            LONG known = table.known();
            if (known & kKnownRectangle && !RectangleHook::install(
                    table.at(StereoTable::kRectangle), g_views.block()))
                known &= ~kKnownRectangle;
            if (known & kKnownRectangle && device->get_api() == reshade::api::device_api::d3d12)
                known |= kKnownFill;
            if (known & kKnownSpacing && !SpacingHook::install(
                    table.at(StereoTable::kSpacing), g_views.block()))
                known &= ~kKnownSpacing;
            const ViewsState state = ProjectionHook::install(table.projection(), g_views.block());
            if (state != ViewsState::applied) known &= ~(kKnownFraming | kKnownShort);
            if (ViewsBlock* told = g_views.block()) {
                InterlockedExchange(&told->known, known);
                InterlockedExchange(&told->state, LONG(state));
            }
            char text[200];
            if (table.unreadable)
                say(reshade::log::level::warning,
                    "SyPlay3D: this game's program cannot be read through: nothing replaced");
            std::snprintf(text, sizeof text, "SyPlay3D: stereo table %s at +%X: size %s, distance %s, "
                          "framing %s", table.table ? "found" : "not found", table.table_rva,
                          known & kKnownRectangle ? "yes" : "no", known & kKnownSpacing ? "yes" : "no",
                          !(known & kKnownFraming) ? "no" : known & kKnownShort ? "short" : "long");
            say(reshade::log::level::info, text);
            switch (state) {
                case ViewsState::applied:
                    say(reshade::log::level::info,
                        "SyPlay3D: the game's two views are framed as whole pictures");
                    break;
                case ViewsState::ambiguous:
                    say(reshade::log::level::warning,
                        "SyPlay3D: several framing functions in this game, none touched");
                    break;
                case ViewsState::refused:
                    say(reshade::log::level::warning,
                        "SyPlay3D: the game's framing function could not be replaced");
                    break;
                default:
                    say(reshade::log::level::info,
                        "SyPlay3D: no framing function of the known kind in this game");
                    break;
            }
            // Drawn larger than its screen, its window is larger too: the pointer is
            // carried across the whole of it.
            if (MouseHook::install(GetModuleHandleW(nullptr), g_views.block()))
                say(reshade::log::level::info,
                    "SyPlay3D: the pointer is carried across a window larger than its screen");
            // Started in a window of a given size, it is to stay there, whatever its own
            // settings say when it reads them.
            if (const SIZE asked = asked_window(GetCommandLineW()); asked.cx) {
                const ResizeSite resize = find_resize_function(GetModuleHandleW(nullptr));
                MouseHook::keep(resize.function, asked);
                std::snprintf(text, sizeof text, "SyPlay3D: the window of %ldx%ld it was started with is %s "
                              "(+%X)", asked.cx, asked.cy, resize.function ? "kept" : "not kept: the game's "
                              "own function was not recognised", resize.rva);
                say(reshade::log::level::info, text);
            }
        });
    });
}

// Views are drawn for the proportions of the game's picture.
void own_views_picture(reshade::api::swapchain* chain, bool) {
    guarded([&] {
        if (!chain->get_back_buffer_count()) return;
        const auto desc = chain->get_device()->get_resource_desc(chain->get_back_buffer(0));
        ProjectionHook::picture(desc.texture.width, desc.texture.height);
        MouseHook::picture(desc.texture.width, desc.texture.height);
        MouseHook::window(static_cast<HWND>(chain->get_hwnd()));
    });
}

}  // namespace sj3d

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID closing) {
    if (reason == DLL_PROCESS_ATTACH) {
        if (!reshade::register_addon(module)) return FALSE;
        reshade::register_event<reshade::addon_event::init_device>(sj3d::configure_capture);
        reshade::register_event<reshade::addon_event::init_device>(sj3d::reframe_own_views);
        reshade::register_event<reshade::addon_event::init_swapchain>(sj3d::own_views_picture);
        sj3d::register_d3d11();
        sj3d::register_d3d12();
    } else if (reason == DLL_PROCESS_DETACH) {
        // Unloaded while the game goes on: its own functions back. At the game's end
        // nothing is called any more, and nothing is touched.
        if (!closing) {
            sj3d::ProjectionHook::remove();
            sj3d::RectangleHook::remove();
            sj3d::SpacingHook::remove();
            sj3d::MouseHook::remove();
            sj3d::IndirectHook::remove();
            if (sj3d::own_views_mode()) sj3d::wait_for_calls(200);
        }
        reshade::unregister_addon(module);
    }
    return TRUE;
}
