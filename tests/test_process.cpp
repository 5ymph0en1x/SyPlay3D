#include "check.h"
#include "core/process.h"

using namespace sj3d;

TEST(process_command_line_is_read_from_outside) {
    // This very program, asked the way a game is.
    const std::wstring line = process_command_line(GetCurrentProcessId());
    CHECK(!line.empty() && line == GetCommandLineW());
    // A program that does not exist says nothing.
    CHECK(process_command_line(0).empty());
}

TEST(process_argument_is_a_whole_word_in_any_case) {
    const std::wstring game = L"\"C:\\Games\\A Game\\Game-Win64-Shipping.exe\" Game -EmulateStereo -windowed";
    CHECK(has_argument(game, L"-emulatestereo"));
    CHECK(has_argument(game, L"-windowed"));
    CHECK(!has_argument(game, L"-emulate"));
    CHECK(!has_argument(L"Game.exe -emulatestereo2", L"-emulatestereo"));
    // The program's own name is no argument, and nothing is.
    CHECK(!has_argument(L"-emulatestereo", L"-emulatestereo"));
    CHECK(!has_argument(L"", L"-emulatestereo"));
}
