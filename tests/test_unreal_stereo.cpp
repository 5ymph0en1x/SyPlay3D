#include <sstream>

#include "check.h"
#include "core/process.h"
#include "core/unreal_stereo.h"

using namespace sj3d;

TEST(unreal_stereo_reads_the_players_game_ini) {
    std::istringstream ini(
        "\xEF\xBB\xBF; a player's Game.ini\n"
        "[/Script/Engine.GameSession]\n"
        "FOVForFakeStereoRenderingDevice=120\n"
        "[/script/enginesettings.generalprojectsettings]\r\n"
        "DifferenceBetweenEyesForFakeStereoRenderingDevice = 0.0\r\n"
        "  topfovratioforfakestereorenderingdevice=0.5\n"
        "EyeOffsetForFakeStereoRenderingDevice=0.02\n"
        "EyeOffsetForFakeStereoRenderingDevice=0.016\n"
        "FOVForFakeStereoRenderingDevice=not a number\n"
        "[Other]\n"
        "TopFOVRatioForFakeStereoRenderingDevice=0.9\n");
    const UnrealStereo s = read_unreal_stereo(ini);
    // Only its own section counts, in any case; the last line of a name wins; what
    // is no number is as if absent.
    CHECK(s.any() && !s.fov && s.difference && *s.difference == 0.f && s.top && *s.top == .5f &&
          s.eye_offset && *s.eye_offset == .016f);
    std::istringstream nothing("[/Script/EngineSettings.GeneralProjectSettings]\nbStartInVR=False\n");
    CHECK(!read_unreal_stereo(nothing).any());
}

TEST(unreal_stereo_finds_the_game_ini_from_the_program) {
    const std::filesystem::path local = L"C:\\Users\\Player\\AppData\\Local";
    CHECK(unreal_game_ini(L"C:\\Games\\A Game\\Project\\Binaries\\Win64\\Project-Win64-Shipping.exe",
                          local) == local / L"Project" / L"Saved" / L"Config" / L"Windows" / L"Game.ini");
    CHECK(unreal_game_ini(L"D:\\x\\Project\\BINARIES\\Win64\\Game.exe", local).filename() == L"Game.ini");
    // Not an Unreal layout, or nowhere to look: nothing.
    CHECK(unreal_game_ini(L"C:\\Games\\Other\\bin\\x64\\Game.exe", local).empty());
    CHECK(unreal_game_ini(L"Game.exe", local).empty());
    CHECK(unreal_game_ini(L"C:\\G\\Project\\Binaries\\Win64\\Game.exe", {}).empty());
    // This very program is found where it is.
    const std::wstring here = process_image_path(GetCurrentProcessId());
    wchar_t own[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, own, MAX_PATH);
    CHECK(!here.empty() && _wcsicmp(here.c_str(), own) == 0 && process_image_path(0).empty());
}
