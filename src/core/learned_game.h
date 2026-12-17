// What SyPlay keeps of a game from one play to the next: where its interface
// is, and where its depth was found. Hints only: each is confirmed again.
#pragma once
#include <cstdint>
#include <filesystem>
#include <string>

#include "core/depth_recipe.h"
#include "core/hud_map.h"

namespace sj3d {

struct LearnedGame {
    HudMap hud;
    DepthRecipe recipe;
    bool operator==(const LearnedGame&) const=default;
};

// <captures>/Learned/<key>-<w>x<h>.sjlearn. Empty when the key is not a plain name.
std::filesystem::path learned_path(const std::filesystem::path& folder, const std::string& key,
                                   uint32_t width, uint32_t height);
// False, and `game` untouched, if the file is missing, cut, damaged or of another version.
bool load_learned(const std::filesystem::path& path, LearnedGame& game);
// Atomic replacement. Throws when it cannot be written.
void save_learned(const std::filesystem::path& path, const LearnedGame& game);
// Every picture size of this game, and of no other.
void forget_learned(const std::filesystem::path& folder, const std::string& key);

} // namespace sj3d
