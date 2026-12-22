#include <windows.h>
#include <windowsx.h>

#include "bridge/own_views.h"
#include "bridge/wide_window.h"
#include "check.h"

using namespace sj3d;

namespace {

bool same(POINT a, long x, long y) { return a.x == x && a.y == y; }

WindowSpan span_of(long left, long top, long width, long height, long x, long y, long w, long h) {
    WindowSpan span;
    span.screen = {left, top, left + width, top + height};
    span.origin = {x, y};
    span.size = {w, h};
    return span;
}

// The pointer as Windows has it, not as the test program's own entries give it.
using Get = BOOL(WINAPI*)(LPPOINT);
Get real_pointer() {
    return reinterpret_cast<Get>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetCursorPos"));
}

}  // namespace

// A window of 5120 x 2880 on a screen of 2560 x 1440: every point of the screen stands
// for the middle of its two-by-two share of the window, wherever the window begins.
TEST(wide_window_stands_the_screen_for_the_whole_window) {
    const WindowSpan corner = span_of(0, 0, 2560, 1440, 0, 0, 5120, 2880);
    CHECK(corner.wider());
    CHECK(same(corner.to_game({0, 0}), 1, 1));
    CHECK(same(corner.to_game({2559, 1439}), 5119, 2879));
    CHECK(same(corner.to_screen({5119, 2879}), 2559, 1439));
    CHECK(same(corner.to_screen({5118, 2878}), 2559, 1439));
    CHECK(same(corner.to_screen({0, 0}), 0, 0));
    for (long x : {0L, 1L, 640L, 1279L, 1280L, 2559L}) {
        const POINT there = corner.to_screen(corner.to_game({x, x / 2}));
        CHECK(same(there, x, x / 2));
    }
    CHECK(same(corner.inside_to_game({100, 50}), 201, 101));

    // Centred on its screen, as a game places a window: a quarter of it is seen.
    const WindowSpan centred = span_of(0, 0, 2560, 1440, -1280, -720, 5120, 2880);
    CHECK(same(centred.to_game({0, 0}), -1279, -719));
    CHECK(same(centred.to_game({1280, 720}), 1281, 721));
    CHECK(same(centred.to_game({2559, 1439}), 3839, 2159));
    CHECK(same(centred.to_screen({-1280, -720}), 0, 0));
    CHECK(same(centred.to_screen({3839, 2159}), 2559, 1439));
    // In the window, the screen's corner is 1280 by 720 in: it becomes the window's.
    CHECK(same(centred.inside_to_game({1280, 720}), 1, 1));
    CHECK(same(centred.inside_to_game({1280 + 2559, 720 + 1439}), 5119, 2879));

    // A second screen, to the right of the first; and a window wider only.
    const WindowSpan second = span_of(2560, 0, 1920, 1080, 2560, 0, 3840, 2160);
    CHECK(same(second.to_game({2560, 0}), 2561, 1));
    CHECK(same(second.to_screen({2560 + 3839, 2159}), 2560 + 1919, 1079));
    const WindowSpan across = span_of(0, 0, 2560, 1440, 0, 0, 5120, 1440);
    CHECK(across.wider());
    CHECK(same(across.to_game({100, 100}), 201, 100));

    // The screen's size, or smaller, or nothing at all: left as it is.
    for (const WindowSpan& plain : {span_of(0, 0, 2560, 1440, 0, 0, 2560, 1440),
                                    span_of(0, 0, 2560, 1440, 300, 200, 1280, 720), WindowSpan{}}) {
        CHECK(!plain.wider());
        CHECK(same(plain.to_game({777, 333}), 777, 333));
        CHECK(same(plain.to_screen({777, 333}), 777, 333));
        CHECK(same(plain.inside_to_game({777, 333}), 777, 333));
    }
    CHECK(!window_span(nullptr).wider());
}

TEST(wide_window_rewrites_pointer_messages) {
    const WindowSpan centred = span_of(0, 0, 2560, 1440, -1280, -720, 5120, 2880);
    MSG click{};
    click.message = WM_LBUTTONDOWN;
    click.wParam = MK_LBUTTON;
    click.lParam = MAKELPARAM(1280 + 100, 720 + 50);
    carry_pointer_message(click, centred);
    CHECK(GET_X_LPARAM(click.lParam) == 201 && GET_Y_LPARAM(click.lParam) == 101);
    CHECK(click.wParam == MK_LBUTTON);

    // The wheel says where on the screen, and the game's window begins before it.
    MSG wheel{};
    wheel.message = WM_MOUSEWHEEL;
    wheel.lParam = MAKELPARAM(100, 50);
    carry_pointer_message(wheel, centred);
    CHECK(GET_X_LPARAM(wheel.lParam) == -1280 + 201 && GET_Y_LPARAM(wheel.lParam) == -720 + 101);

    MSG key{};
    key.message = WM_KEYDOWN;
    key.lParam = MAKELPARAM(100, 50);
    carry_pointer_message(key, centred);
    CHECK(key.lParam == MAKELPARAM(100, 50));

    MSG plain{};
    plain.message = WM_MOUSEMOVE;
    plain.lParam = MAKELPARAM(100, 50);
    carry_pointer_message(plain, span_of(0, 0, 2560, 1440, 0, 0, 2560, 1440));
    CHECK(plain.lParam == MAKELPARAM(100, 50));
}

// This very program plays the game: its own entries for Windows' pointer functions
// are replaced, its window is twice its screen, and it reads its pointer as a game does.
TEST(wide_window_carries_the_pointer_of_a_game) {
    const Get real = real_pointer();
    CHECK(real != nullptr);
    if (!real) return;
    WNDCLASSW cls{};
    cls.lpfnWndProc = DefWindowProcW;
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpszClassName = L"SyPlayWideWindowTest";
    RegisterClassW(&cls);
    MONITORINFO screen{sizeof screen};
    GetMonitorInfoW(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY), &screen);
    const long width = screen.rcMonitor.right - screen.rcMonitor.left;
    const long height = screen.rcMonitor.bottom - screen.rcMonitor.top;
    const long left = screen.rcMonitor.left - width / 2, top = screen.rcMonitor.top - height / 2;
    // Never shown: only its place and size count.
    const HWND window = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, cls.lpszClassName,
                                        L"", WS_POPUP, left, top, 2 * width, 2 * height, nullptr,
                                        nullptr, cls.hInstance, nullptr);
    CHECK(window != nullptr);
    if (!window) return;

    ViewsBlock told{};
    const int replaced = MouseHook::install(GetModuleHandleW(nullptr), &told);
    // At least the two this test calls itself.
    CHECK(replaced >= 2 && told.mouse == replaced);
    CHECK(MouseHook::install(GetModuleHandleW(nullptr), &told) == replaced);
    MouseHook::window(window);
    CHECK(told.window_width == 2 * width && told.window_height == 2 * height);
    CHECK(told.screen_width == width && told.screen_height == height);

    // The pointer, wherever it is now: the game sees it twice as far from the corner.
    // (Someone may be moving it: looked at again until it has stood still.)
    bool carried = false, still = false;
    for (int i = 0; i < 20 && !still; ++i) {
        POINT before{}, seen{}, after{};
        if (!real(&before) || !GetCursorPos(&seen) || !real(&after)) break;
        still = before.x == after.x && before.y == after.y;
        carried = seen.x == left + 2 * (before.x - screen.rcMonitor.left) + 1 &&
                  seen.y == top + 2 * (before.y - screen.rcMonitor.top) + 1;
    }
    CHECK(still && carried);

    // A click a hundred pixels into the screen: two hundred into the window.
    PostMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(width / 2 + 100, height / 2 + 50));
    MSG message{};
    CHECK(PeekMessageW(&message, window, WM_LBUTTONDOWN, WM_LBUTTONDOWN, PM_REMOVE));
    CHECK(GET_X_LPARAM(message.lParam) == 201 && GET_Y_LPARAM(message.lParam) == 101);
    // What is not the pointer's passes as it came.
    PostMessageW(window, WM_APP + 7, 5, MAKELPARAM(width / 2 + 100, height / 2 + 50));
    CHECK(PeekMessageW(&message, window, WM_APP + 7, WM_APP + 7, PM_REMOVE));
    CHECK(message.lParam == MAKELPARAM(width / 2 + 100, height / 2 + 50) && message.wParam == 5);

    // The window back to its screen's size: nothing is carried any more.
    SetWindowPos(window, nullptr, screen.rcMonitor.left, screen.rcMonitor.top, width, height,
                 SWP_NOZORDER | SWP_NOACTIVATE);
    still = carried = false;
    for (int i = 0; i < 20 && !still; ++i) {
        POINT before{}, seen{}, after{};
        if (!real(&before) || !GetCursorPos(&seen) || !real(&after)) break;
        still = before.x == after.x && before.y == after.y;
        carried = seen.x != before.x || seen.y != before.y;
    }
    CHECK(still && !carried);

    // Gone: the program's own entries are Windows' again.
    SetWindowPos(window, nullptr, left, top, 2 * width, 2 * height, SWP_NOZORDER | SWP_NOACTIVATE);
    MouseHook::remove();
    still = carried = false;
    for (int i = 0; i < 20 && !still; ++i) {
        POINT before{}, seen{}, after{};
        if (!real(&before) || !GetCursorPos(&seen) || !real(&after)) break;
        still = before.x == after.x && before.y == after.y;
        carried = seen.x != before.x || seen.y != before.y;
    }
    CHECK(still && !carried);
    PostMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(100, 50));
    CHECK(PeekMessageW(&message, window, WM_LBUTTONDOWN, WM_LBUTTONDOWN, PM_REMOVE));
    CHECK(message.lParam == MAKELPARAM(100, 50));
    DestroyWindow(window);
}
