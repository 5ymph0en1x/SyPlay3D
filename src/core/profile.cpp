#include "core/profile.h"

#include <cmath>
#include <cstdlib>
#include <fstream>

namespace sj3d {
namespace {

std::string trimmed(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

}  // namespace

std::filesystem::path profile_path(const std::string& game,
                                   const std::filesystem::path& folder) {
    return folder / (std::filesystem::path(game).stem().string() + ".ini");
}

bool load_profile(const std::filesystem::path& path, Profile& out, std::string& err) {
    out = {};
    std::ifstream file(path);
    if (!file) return true;
    struct Key {
        const char* name;
        std::optional<float>* value;
        float low, high;
    };
    const Key keys[] = {{"relief", &out.relief, 0.0f, 0.04f},
                        {"convergence", &out.convergence, 1e-5f, 1.0f},
                        {"convergence_follows", &out.follow, 0.0f, 1.0f},
                        {"interface_curve_x", &out.curve_x, -0.3f, 0.3f},
                        {"interface_curve_y", &out.curve_y, -0.3f, 0.3f},
                        {"interface_depth", &out.interface_depth, -0.02f, 0.02f},
                        {"objective_markers", &out.objective_markers, 0.0f, 1.0f},
                        {"depth_flip_y", &out.depth_flip_y, 0.0f, 1.0f},
                        {"hud_linear", &out.hud_linear, 0.0f, 1.0f},
                        {"sight_x", &out.sight_x, 0.0f, 1.0f},
                        {"sight_y", &out.sight_y, 0.0f, 1.0f},
                        {"hdr_white", &out.hdr_white, 50.0f, 4000.0f},
                        {"hdr_peak", &out.hdr_peak, 50.0f, 10000.0f}};
    std::string line;
    for (int number = 1; std::getline(file, line); ++number) {
        line = trimmed(line.substr(0, line.find('#')));
        if (line.empty()) continue;
        const size_t equal = line.find('=');
        const std::string name = trimmed(line.substr(0, equal));
        const std::string text = equal == std::string::npos ? "" : trimmed(line.substr(equal + 1));
        char* end = nullptr;
        const float value = std::strtof(text.c_str(), &end);
        const Key* key = nullptr;
        for (const Key& k : keys)
            if (name == k.name) key = &k;
        if (!key || text.empty() || *end || !std::isfinite(value) || value < key->low ||
            value > key->high || ((name=="depth_flip_y" || name=="hud_linear") && value!=0 && value!=1)) {
            err = path.string() + ", line " + std::to_string(number) + ": \"" + line + "\"";
            return false;
        }
        *key->value = value;
    }
    return true;
}

}  // namespace sj3d
