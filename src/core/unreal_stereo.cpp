#include "core/unreal_stereo.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cwchar>
#include <istream>
#include <string>

namespace sj3d {
namespace {

std::string trimmed(const std::string& text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}

bool same(const std::string& a, const char* b) { return _stricmp(a.c_str(), b) == 0; }

}  // namespace

UnrealStereo read_unreal_stereo(std::istream& ini) {
    UnrealStereo found;
    bool inside = false;
    std::string line;
    while (std::getline(ini, line)) {
        line = trimmed(line);
        // A file saved with a byte-order mark begins with it.
        if (line.rfind("\xEF\xBB\xBF", 0) == 0) line = trimmed(line.substr(3));
        if (line.empty() || line[0] == ';') continue;
        if (line[0] == '[') {
            inside = same(line, "[/Script/EngineSettings.GeneralProjectSettings]");
            continue;
        }
        const auto equal = line.find('=');
        if (!inside || equal == std::string::npos) continue;
        const std::string name = trimmed(line.substr(0, equal));
        const std::string text = trimmed(line.substr(equal + 1));
        char* end = nullptr;
        const float value = std::strtof(text.c_str(), &end);
        if (end == text.c_str() || !std::isfinite(value)) continue;
        // The last line of a name is the one the engine keeps.
        if (same(name, "FOVForFakeStereoRenderingDevice")) found.fov = value;
        else if (same(name, "TopFOVRatioForFakeStereoRenderingDevice")) found.top = value;
        else if (same(name, "DifferenceBetweenEyesForFakeStereoRenderingDevice"))
            found.difference = value;
        else if (same(name, "EyeOffsetForFakeStereoRenderingDevice")) found.eye_offset = value;
    }
    return found;
}

std::filesystem::path unreal_game_ini(const std::filesystem::path& program,
                                      const std::filesystem::path& local) {
    // ...\<Project>\Binaries\Win64\<program>
    const std::filesystem::path binaries = program.parent_path().parent_path();
    if (local.empty() || _wcsicmp(binaries.filename().c_str(), L"Binaries") != 0) return {};
    const std::filesystem::path project = binaries.parent_path().filename();
    if (project.empty()) return {};
    return local / project / L"Saved" / L"Config" / L"Windows" / L"Game.ini";
}

}  // namespace sj3d
