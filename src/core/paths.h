#pragma once

#include <filesystem>

namespace sj3d {

// Installed data travels with the executable. User files go to LocalAppData.
// A developer build still uses the source tree, including its live shaders.
const std::filesystem::path& resources();
const std::filesystem::path& captures();
// The folder of the running executable: what came with it is beside it.
const std::filesystem::path& program_folder();

}  // namespace sj3d
