#include <thread>

#include <windows.h>
#include <windowsx.h>

#include "bridge/own_views.h"
#include "bridge/wide_window.h"
#include "check.h"
#include "fake_resize.h"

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

// What the launcher asks of the game, in Unreal's words; nothing less makes a window to keep.
TEST(wide_window_reads_the_window_asked) {
    const auto is = [](const wchar_t* line, long w, long h) {
        const SIZE s = asked_window(line);
        return s.cx == w && s.cy == h;
    };
    CHECK(is(L"\"C:\\A game\\G.exe\" -emulatestereo -windowed -ResX=5120 -ResY=2880 -ForceRes", 5120, 2880));
    CHECK(is(L"G.exe -forceres -RESX=3840 \"-resy=2160\" -Windowed", 3840, 2160));
    CHECK(is(L"G.exe -emulatestereo -ResX=5120 -ResY=2880 -ForceRes", 0, 0));
    CHECK(is(L"G.exe -windowed -ResX=5120 -ResY=2880", 0, 0));
    CHECK(is(L"G.exe -windowed -ResX=5120 -ForceRes", 0, 0));
    CHECK(is(L"G.exe -windowed -ResX=x -ResY=2880 -ForceRes", 0, 0));
    CHECK(is(L"G.exe -windowed -NoResX=5120 -ResY=2880 -ForceRes", 0, 0));
    CHECK(is(L"G.exe -windowed -ResX=512000 -ResY=2880 -ForceRes", 0, 0) && is(nullptr, 0, 0));
}

// S.T.A.L.K.E.R. 2, 23 December 2026: started in 5120 x 2880, back to its full screen of
// 2560 x 1440 five seconds later. Asked again, not fought with.
TEST(wide_window_asks_again_for_the_window_it_was_started_with) {
    WindowKeeper keeper;
    const SIZE asked{5120, 2880}, own{2560, 1440}, none{};
    CHECK(!keeper.look(own, 1));                 // nothing asked: nothing kept
    keeper.restart(asked);
    uint64_t t = 1000;
    const auto run = [&](SIZE seen, uint64_t ms) {
        int times = 0;
        for (const uint64_t end = t + ms; t < end; t += 10) times += keeper.look(seen, t);
        return times;
    };
    CHECK(run(asked, 5000) == 0 && run(none, 3000) == 0);
    CHECK(run(own, 900) == 0 && run(own, 200) == 1);         // a second, then at once
    CHECK(run(asked, 60000) == 0);                           // done as told
    CHECK(run(own, 500) == 0 && run(asked, 100) == 0 && run(own, 900) == 0);   // on its way
    CHECK(run(asked, 20000) == 0);
    // It does not listen: a few times, some seconds apart, then left alone.
    CHECK(run(own, 4500) == 1 && run(own, 60000) == WindowKeeper::kInARow - 1);
    // Right for a moment only is not enough to begin again; for long, it is.
    CHECK(run(asked, 5000) == 0 && run(own, 60000) == 0);
    CHECK(run(asked, 11000) == 0 && run(own, 2000) == 1);
    // And never for ever.
    int times = 0;
    for (int i = 0; i < 100; ++i) times += run(own, 2000), times += run(asked, 12000);
    CHECK_MSG(times == WindowKeeper::kInAll - 6, "%d", times);
}

// The same game, a few seconds later: its settings say full screen, and it goes there by
// itself. Windows then gives it a window of the screen's size and stretches its picture, which
// stays as large as asked: the menus are laid out for 5120, and the pointer goes to 2560.
TEST(wide_window_sees_a_full_screen_behind_a_picture_of_the_right_size) {
    const SIZE picture{5120, 2880};
    const auto seen = [&](const WindowSpan& window) {
        const SIZE s = shown_size(picture, window);
        return s.cx * 10000 + s.cy;
    };
    CHECK(seen(span_of(0, 0, 2560, 1440, 0, 0, 2560, 1440)) == 25601440);
    CHECK(seen(span_of(2560, 0, 2560, 1440, 2560, 0, 2560, 1440)) == 25601440);
    // In its window, wherever that is; on its way, out of sight, or gone: as the picture is.
    for (const WindowSpan& window : {span_of(0, 0, 2560, 1440, 0, 0, 5120, 2880), WindowSpan{},
                                     span_of(0, 0, 2560, 1440, -1280, -720, 5120, 2880),
                                     span_of(0, 0, 2560, 1440, 100, 100, 1600, 900),
                                     span_of(0, 0, 2560, 1440, 0, 0, 0, 0)})
        CHECK(seen(window) == 51202880);
    // On a screen as large as the picture there is nothing to put right.
    CHECK(seen(span_of(0, 0, 5120, 2880, 0, 0, 5120, 2880)) == 51202880);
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

    // Back to a size of its own, the game is asked for the one it was started with, by its
    // own function, on the thread that reads the window's messages and on no other.
    fake_resize::wanted = {};
    MouseHook::keep(reinterpret_cast<void*>(&fake_resize::request), {long(2 * width), long(2 * height)});
    MouseHook::picture(uint32_t(width), uint32_t(height));
    const auto read_messages = [&](DWORD ms) {
        for (const ULONGLONG end = GetTickCount64() + ms; GetTickCount64() < end; Sleep(5))
            PeekMessageW(&message, nullptr, WM_APP + 9, WM_APP + 9, PM_REMOVE);
    };
    std::thread([&] { read_messages(1200); }).join();
    CHECK(!fake_resize::wanted.times);
    read_messages(1200);
    CHECK(fake_resize::wanted.times == 1 && fake_resize::wanted.width == 2 * width &&
          fake_resize::wanted.height == 2 * height && fake_resize::wanted.how == 2 && told.window_again == 1);
    MouseHook::picture(uint32_t(2 * width), uint32_t(2 * height));
    // Its picture is right again, but its window is still its screen's size: a full screen.
    MouseHook::keep(reinterpret_cast<void*>(&fake_resize::request), {long(2 * width), long(2 * height)});
    read_messages(1200);
    CHECK(fake_resize::wanted.times == 2 && fake_resize::wanted.width == 2 * width &&
          fake_resize::wanted.how == 2 && told.window_again == 2);
    // In the window it was started with, it is left alone, and a click goes where it is made.
    SetWindowPos(window, nullptr, left, top, 2 * width, 2 * height, SWP_NOZORDER | SWP_NOACTIVATE);
    MouseHook::keep(reinterpret_cast<void*>(&fake_resize::request), {long(2 * width), long(2 * height)});
    read_messages(1200);
    CHECK(fake_resize::wanted.times == 2 && told.window_again == 2);
    PostMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(width / 2 + 100, height / 2 + 50));
    CHECK(PeekMessageW(&message, window, WM_LBUTTONDOWN, WM_LBUTTONDOWN, PM_REMOVE));
    CHECK(GET_X_LPARAM(message.lParam) == 201 && GET_Y_LPARAM(message.lParam) == 101);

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
