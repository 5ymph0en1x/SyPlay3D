#include "bridge/wide_window.h"

#include <atomic>
#include <cstdint>
#include <cstring>
#include <iterator>

#include <windowsx.h>

#include "bridge/own_views.h"

namespace sj3d {

namespace {

// Whole part of n / d, towards the left for what lies before the corner.
long long floored(long long n, long long d) {
    return n >= 0 ? n / d : -((-n + d - 1) / d);
}
// Where pixel `at` of `from` pixels falls among `to` pixels: the middle of its share.
long spread(long at, long from, long to) {
    return long(floored((2 * (long long)at + 1) * to, 2 * (long long)from));
}
// And back: the pixel of `from` whose share holds pixel `at` of `to`.
long gather(long at, long from, long to) {
    return long(floored((long long)at * from, to));
}

}  // namespace

bool WindowSpan::wider() const {
    const long width = screen.right - screen.left, height = screen.bottom - screen.top;
    return width > 0 && height > 0 && size.cx > 0 && size.cy > 0 &&
           (size.cx > width || size.cy > height);
}

POINT WindowSpan::to_game(POINT p) const {
    if (!wider()) return p;
    return {origin.x + spread(p.x - screen.left, screen.right - screen.left, size.cx),
            origin.y + spread(p.y - screen.top, screen.bottom - screen.top, size.cy)};
}

POINT WindowSpan::to_screen(POINT p) const {
    if (!wider()) return p;
    return {screen.left + gather(p.x - origin.x, screen.right - screen.left, size.cx),
            screen.top + gather(p.y - origin.y, screen.bottom - screen.top, size.cy)};
}

POINT WindowSpan::inside_to_game(POINT inside) const {
    if (!wider()) return inside;
    const POINT game = to_game({origin.x + inside.x, origin.y + inside.y});
    return {game.x - origin.x, game.y - origin.y};
}

WindowSpan window_span(HWND window) {
    WindowSpan span;
    RECT inside{};
    if (!window || !IsWindow(window) || !GetClientRect(window, &inside)) return span;
    POINT corner{0, 0};
    if (!ClientToScreen(window, &corner)) return span;
    MONITORINFO screen{sizeof screen};
    if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &screen)) return span;
    span.screen = screen.rcMonitor;
    span.origin = corner;
    span.size = {inside.right - inside.left, inside.bottom - inside.top};
    return span;
}

void carry_pointer_message(MSG& message, const WindowSpan& span) {
    if (!span.wider() || message.message < WM_MOUSEFIRST || message.message > WM_MOUSELAST) return;
    POINT p{GET_X_LPARAM(message.lParam), GET_Y_LPARAM(message.lParam)};
    // The wheels say where on the screen; every other one, where in the window.
    const bool wheel = message.message == WM_MOUSEWHEEL || message.message == WM_MOUSEHWHEEL;
    p = wheel ? span.to_game(p) : span.inside_to_game(p);
    message.lParam = MAKELPARAM(WORD(short(p.x)), WORD(short(p.y)));
}

// ---- in the game ---------------------------------------------------------------

namespace {

std::atomic<HWND> g_window{nullptr};
ViewsBlock g_nowhere{};
std::atomic<ViewsBlock*> g_told{&g_nowhere};

// The game's window as it is now, told to whoever listens.
WindowSpan span_now() {
    const WindowSpan span = window_span(g_window.load(std::memory_order_relaxed));
    ViewsBlock* const told = g_told.load(std::memory_order_relaxed);
    if (told->window_width != span.size.cx || told->window_height != span.size.cy) {
        InterlockedExchange(&told->screen_width, span.screen.right - span.screen.left);
        InterlockedExchange(&told->screen_height, span.screen.bottom - span.screen.top);
        InterlockedExchange(&told->window_height, span.size.cy);
        InterlockedExchange(&told->window_width, span.size.cx);
    }
    return span;
}

// What Windows itself offers, until the game's own entries are known.
std::atomic<BOOL(WINAPI*)(LPPOINT)> g_get{&::GetCursorPos};
std::atomic<BOOL(WINAPI*)(int, int)> g_set{&::SetCursorPos};
std::atomic<BOOL(WINAPI*)(const RECT*)> g_clip{&::ClipCursor};
std::atomic<BOOL(WINAPI*)(LPRECT)> g_clipped{&::GetClipCursor};
std::atomic<HWND(WINAPI*)(POINT)> g_under{&::WindowFromPoint};
std::atomic<BOOL(WINAPI*)(LPMSG, HWND, UINT, UINT, UINT)> g_peek{&::PeekMessageW};

BOOL WINAPI get_cursor(LPPOINT where) {
    const BOOL done = g_get.load(std::memory_order_relaxed)(where);
    if (done && where) *where = span_now().to_game(*where);
    return done;
}

BOOL WINAPI set_cursor(int x, int y) {
    const POINT p = span_now().to_screen({x, y});
    return g_set.load(std::memory_order_relaxed)(p.x, p.y);
}

BOOL WINAPI clip_cursor(const RECT* within) {
    const auto clip = g_clip.load(std::memory_order_relaxed);
    if (!within) return clip(nullptr);
    const WindowSpan span = span_now();
    if (!span.wider()) return clip(within);
    const POINT from = span.to_screen({within->left, within->top});
    const POINT last = span.to_screen({within->right - 1, within->bottom - 1});
    const RECT there{from.x, from.y, last.x + 1, last.y + 1};
    return clip(&there);
}

BOOL WINAPI clipped_cursor(LPRECT within) {
    const BOOL done = g_clipped.load(std::memory_order_relaxed)(within);
    if (!done || !within) return done;
    const WindowSpan span = span_now();
    if (!span.wider()) return done;
    const POINT from = span.to_game({within->left, within->top});
    const POINT last = span.to_game({within->right - 1, within->bottom - 1});
    *within = {from.x, from.y, last.x + 1, last.y + 1};
    return done;
}

HWND WINAPI window_under(POINT where) {
    return g_under.load(std::memory_order_relaxed)(span_now().to_screen(where));
}

// The game reads its messages one by one, without waiting: each pointer message for
// its window is rewritten on the way. (The function that waits is left alone: a
// thread may sit in it for as long as the game runs.)
BOOL WINAPI peek_message(LPMSG message, HWND of, UINT first, UINT last, UINT how) {
    const BOOL there = g_peek.load(std::memory_order_relaxed)(message, of, first, last, how);
    if (there && message && message->hwnd &&
        message->hwnd == g_window.load(std::memory_order_relaxed) &&
        message->message >= WM_MOUSEFIRST && message->message <= WM_MOUSELAST)
        carry_pointer_message(*message, span_now());
    return there;
}

struct Entry {
    const char* name;
    void* ours;
    void* (*theirs)(void* now);   // keeps what the game had, gives back what we had
};
template <typename T>
void* swap_in(std::atomic<T>& kept, void* now) {
    return reinterpret_cast<void*>(kept.exchange(reinterpret_cast<T>(now)));
}
const Entry kEntries[] = {
    {"GetCursorPos", reinterpret_cast<void*>(&get_cursor), [](void* v) { return swap_in(g_get, v); }},
    {"SetCursorPos", reinterpret_cast<void*>(&set_cursor), [](void* v) { return swap_in(g_set, v); }},
    {"ClipCursor", reinterpret_cast<void*>(&clip_cursor), [](void* v) { return swap_in(g_clip, v); }},
    {"GetClipCursor", reinterpret_cast<void*>(&clipped_cursor), [](void* v) { return swap_in(g_clipped, v); }},
    {"WindowFromPoint", reinterpret_cast<void*>(&window_under), [](void* v) { return swap_in(g_under, v); }},
    {"PeekMessageW", reinterpret_cast<void*>(&peek_message), [](void* v) { return swap_in(g_peek, v); }},
};

struct Replaced {
    void** slot;
    void* before;
    void* ours;
};
Replaced g_replaced[16];
int g_count = 0;

bool write_entry(void** slot, void* value) {
    DWORD before = 0;
    if (!VirtualProtect(slot, sizeof *slot, PAGE_READWRITE, &before)) return false;
    InterlockedExchangePointer(slot, value);
    VirtualProtect(slot, sizeof *slot, before, &before);
    return true;
}

}  // namespace

int MouseHook::install(void* image, ViewsBlock* told) {
    if (g_count) return g_count;
    g_told.store(told ? told : &g_nowhere);
    auto* const base = static_cast<uint8_t*>(image);
    if (!base) return 0;
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE ||
        nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC ||
        nt->OptionalHeader.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_IMPORT)
        return 0;
    const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress || !dir.Size) return 0;
    // What the game takes from Windows' USER32, name by name, entry by entry.
    for (auto* from = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress);
         from->Name; ++from) {
        if (_stricmp(reinterpret_cast<const char*>(base + from->Name), "user32.dll") != 0) continue;
        if (!from->OriginalFirstThunk || !from->FirstThunk) continue;
        auto* names = reinterpret_cast<const IMAGE_THUNK_DATA64*>(base + from->OriginalFirstThunk);
        auto* slots = reinterpret_cast<void**>(base + from->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++slots) {
            if (IMAGE_SNAP_BY_ORDINAL64(names->u1.Ordinal)) continue;
            const char* name = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(
                                   base + names->u1.AddressOfData)->Name;
            for (const Entry& entry : kEntries) {
                if (strcmp(name, entry.name) != 0 || g_count >= int(std::size(g_replaced))) continue;
                void* const before = *slots;
                if (before == entry.ours) continue;
                entry.theirs(before);
                if (!write_entry(slots, entry.ours)) continue;
                g_replaced[g_count++] = {slots, before, entry.ours};
            }
        }
    }
    InterlockedExchange(&g_told.load()->mouse, g_count);
    return g_count;
}

void MouseHook::remove() {
    for (int i = 0; i < g_count; ++i)
        if (*g_replaced[i].slot == g_replaced[i].ours)
            write_entry(g_replaced[i].slot, g_replaced[i].before);
    g_count = 0;
    g_window.store(nullptr);
    g_told.store(&g_nowhere);
}

void MouseHook::window(HWND window) {
    g_window.store(window);
    span_now();
}

}  // namespace sj3d
