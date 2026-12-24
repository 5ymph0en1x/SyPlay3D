// What an Unreal game does when the size of its picture is to change, small: its own
// function writes the size and the window's kind in words, and the game reads them at its
// next picture. For the test games, and for the tests that read a program.
#pragma once

#include <cstdint>
#include <cwchar>

namespace fake_resize {

struct Wanted {
    int width = 0, height = 0, how = -1;   // 0 full screen, 1 borderless, 2 a window
    int times = 0;
};
inline Wanted wanted;

__declspec(noinline) inline void request(int32_t width, int32_t height, int32_t how) {
    const wchar_t* kind = L"";
    switch (how) {
        case 0: kind = L"f"; break;
        case 1: kind = L"wf"; break;
        case 2: kind = L"w"; break;
    }
    wchar_t words[64];
    std::swprintf(words, 64, L"%dx%d%s", width, height, kind);
    // As its console does: read back from the words.
    wchar_t* end = nullptr;
    wanted.width = int(std::wcstol(words, &end, 10));
    wanted.height = int(std::wcstol(end + 1, &end, 10));
    wanted.how = *end == L'f' ? 0 : *end != L'w' ? -1 : end[1] == L'f' ? 1 : 2;
    ++wanted.times;
}

}  // namespace fake_resize
