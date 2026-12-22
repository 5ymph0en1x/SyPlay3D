// A game drawing more pixels than its screen has does so in a window larger than that
// screen. Windows keeps the pointer on the screen: it reaches only the part of the
// window that lies there, and the game's menus cannot be clicked.
//
// From inside the game, the capture add-on replaces the few functions through which
// the game learns where the pointer is: the screen then stands for the whole window,
// as it does when the window has the screen's size.
#pragma once

#include <windows.h>

namespace sj3d {

struct ViewsBlock;

// A window's picture and the screen it sits on, in Windows' own coordinates.
struct WindowSpan {
    RECT screen{};    // the screen
    POINT origin{};   // where the window's picture begins
    SIZE size{};      // that picture

    // Larger than its screen, one way or the other: the pointer has to be carried.
    bool wider() const;
    // A point of the screen, as the game is to see it: the middle of the part of its
    // picture that this point stands for.
    POINT to_game(POINT on_screen) const;
    // And back: where on the screen is what the game calls so.
    POINT to_screen(POINT of_game) const;
    // The same for a point counted from the corner of the window's picture, as the
    // pointer's messages carry it.
    POINT inside_to_game(POINT inside) const;
};
// None of it (not wider) for no window, or one that is gone.
WindowSpan window_span(HWND window);

// A pointer message as the game is to read it; anything else is left as it is.
void carry_pointer_message(MSG& message, const WindowSpan& span);

class MouseHook {
public:
    // `image`: the game's program, in memory. Replaces its entries for the functions
    // of Windows that tell or move the pointer; returns how many. `told`: where to
    // report, kept as long as the hook; none: nowhere.
    static int install(void* image, ViewsBlock* told);
    static void remove();
    // The game's window: only its pointer is carried, and only while it is wider.
    static void window(HWND window);
};

}  // namespace sj3d
