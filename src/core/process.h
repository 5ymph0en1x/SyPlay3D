// What another program was started with: a game told to draw its own two views says
// so on its command line, and nowhere else that can be read from outside it.
#pragma once

#include <string>

#include <windows.h>

namespace sj3d {

// Empty when the program cannot be asked: closed, or another user's.
std::wstring process_command_line(DWORD pid);

// The program's own file, whole path. Empty when it cannot be asked.
std::wstring process_image_path(DWORD pid);

// One whole word of a command line, in any case: -EmulateStereo is -emulatestereo,
// -emulatestereo2 is not.
bool has_argument(const std::wstring& command_line, const wchar_t* argument);

}  // namespace sj3d
