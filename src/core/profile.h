// What is particular to one game: profiles/<name of its .exe>.ini, lines of
// `key = value`, # for comments. Only what the file names is changed.
#pragma once

#include <filesystem>
#include <optional>
#include <string>

#include "core/paths.h"

namespace sj3d {

struct Profile {
    std::optional<float> relief, convergence, interface_depth;
    std::optional<float> follow;             // 1: the screen goes where the player looks
    std::optional<float> sight_x, sight_y;   // of the picture's width and height
    std::optional<float> curve_x, curve_y;   // see InterfaceSettings
    std::optional<float> objective_markers;  // 0: what the game pins on its world stays on the sheet
    std::optional<float> depth_flip_y, hud_linear;
    std::optional<float> hdr_white, hdr_peak;   // cd/m2, as set in the game
};

std::filesystem::path profile_path(const std::string& game,
                                   const std::filesystem::path& folder = resources() / L"profiles");

// Whether what the game pins on its world goes on what it covers.
inline bool markers_wanted(const Profile& p) { return p.objective_markers.value_or(1.0f) > 0.5f; }

// False with a reason when a line makes no sense; what was read before it stands.
// A game without a file is not an error: `out` stays empty.
bool load_profile(const std::filesystem::path& path, Profile& out, std::string& err);

}  // namespace sj3d
