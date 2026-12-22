// How an Unreal Engine game frames the two views of its stereo emulation: four
// settings of its project, which the player may replace in a Game.ini of their own.
// Read from that file, so the picture is cut by what the game really draws.
#pragma once

#include <filesystem>
#include <iosfwd>
#include <optional>

namespace sj3d {

struct UnrealStereo {
    // FOV..., TopFOVRatio..., DifferenceBetweenEyes... and
    // EyeOffsetForFakeStereoRenderingDevice. Absent: the game's own value stands.
    std::optional<float> fov, top, difference, eye_offset;
    bool any() const { return fov || top || difference || eye_offset; }
};

// The [/Script/EngineSettings.GeneralProjectSettings] section of a Game.ini.
UnrealStereo read_unreal_stereo(std::istream& ini);

// Where the player's Game.ini of a packaged Unreal game is, from the game's program:
// <game>\<Project>\Binaries\Win64\<Project>-Win64-Shipping.exe keeps its settings in
// <local>\<Project>\Saved\Config\Windows. Empty when the program is not laid out so.
std::filesystem::path unreal_game_ini(const std::filesystem::path& program,
                                      const std::filesystem::path& local);

}  // namespace sj3d
