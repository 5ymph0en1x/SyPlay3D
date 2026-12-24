// A game drawing more pixels than its screen has does so in a window larger than that
// screen. Windows keeps the pointer on the screen: it reaches only the part of the
// window that lies there, and the game's menus cannot be clicked.
//
// From inside the game, the capture add-on replaces the few functions through which
// the game learns where the pointer is: the screen then stands for the whole window,
// as it does when the window has the screen's size.
//
// A game may also read its own settings a few seconds after its start, and go back to
// the full screen they ask for (S.T.A.L.K.E.R. 2): it is then asked again, by its own
// function, for the window it was started with. It may do so with a picture as large as
// asked: only its window tells, see shown_size.
#pragma once

#include <cstdint>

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

// The window a command line asks for, in Unreal's words: -windowed -ResX= -ResY= -ForceRes,
// all four, as the launcher writes them. None: nothing to keep.
SIZE asked_window(const wchar_t* command_line);

// The size the game is shown at, for a picture of that size: its own, but in a full screen,
// where its window is the screen's size and Windows stretches the picture. Its menus are then
// laid out for the picture and its pointer is told for the window: neither can be carried.
SIZE shown_size(SIZE picture, const WindowSpan& window);

// Whether the game is to be asked again for its window. It is given the time to do as told,
// and is not fought with: a few times in a row, and not for ever.
class WindowKeeper {
public:
    static constexpr uint64_t kOtherMs = 1000;    // of another size for so long
    static constexpr uint64_t kAgainMs = 4000;    // between two demands
    static constexpr uint64_t kWellMs = 10000;    // of the right size: done as told
    static constexpr int kInARow = 4, kInAll = 24;
    void restart(SIZE asked) { *this = {}, asked_ = asked; }
    // The game as it is shown now, see shown_size. True: ask now.
    bool look(SIZE shown, uint64_t now_ms);

private:
    SIZE asked_{};
    uint64_t other_since_ = 0, well_since_ = 0, asked_at_ = 0;
    int in_a_row_ = 0, in_all_ = 0;
};

class MouseHook {
public:
    // `image`: the game's program, in memory. Replaces its entries for the functions
    // of Windows that tell or move the pointer; returns how many. `told`: where to
    // report, kept as long as the hook; none: nowhere.
    static int install(void* image, ViewsBlock* told);
    static void remove();
    // The game's window: only its pointer is carried, and only while it is wider.
    static void window(HWND window);
    // Keeps the window the game was started with: `resize` is its own function (own_views.h,
    // ResizeSite), `asked` the size. Only the thread that owns the window ever calls it, as
    // it reads its messages. Nothing without both.
    static void keep(void* resize, SIZE asked);
    // The size of the game's picture, each time it is made anew.
    static void picture(uint32_t width, uint32_t height);
};

}  // namespace sj3d
