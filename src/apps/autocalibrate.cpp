// Replay each game's .sj3d folder independently. Only the optional final
// comparison sees a reference profile.
#include <algorithm>
#include <cstdio>

#include "apps/args.h"
#include "core/autocalibrate.h"

using namespace sj3d;
namespace fs = std::filesystem;

namespace {
void compare(const Calibration& r, const fs::path& reference, const std::vector<fs::path>& files) {
    const auto& learned = r.learned;
    Profile actual;
    std::string err;
    if (!fs::exists(reference)) {
        std::puts("No reference profile.");
        return;
    }
    if (!load_profile(reference, actual, err)) throw std::runtime_error(err);
    std::puts("Reference keys               learned    reference");
    const auto row = [](const char* name, std::optional<float> a, std::optional<float> b) {
        if (!b) return;
        if (a) std::printf("%-26s%10.6g   %10.6g\n", name, *a, *b);
        else std::printf("%-26s%10s   %10.6g\n", name, "-", *b);
    };
    row("sight_x", learned.sight_x, actual.sight_x);
    row("sight_y", learned.sight_y, actual.sight_y);
    row("interface_curve_x", learned.curve_x, actual.curve_x);
    row("interface_curve_y", learned.curve_y, actual.curve_y);
    row("objective_markers", learned.objective_markers, actual.objective_markers);
    row("convergence", learned.convergence, actual.convergence);
    row("convergence_follows", learned.follow, actual.follow);
    row("depth_flip_y", learned.depth_flip_y, actual.depth_flip_y);
    row("hud_linear", learned.hud_linear, actual.hud_linear);
    row("hdr_peak", learned.hdr_peak, actual.hdr_peak);
    row("hdr_white", learned.hdr_white, actual.hdr_white);
    row("relief", learned.relief, actual.relief);
    row("interface_depth", learned.interface_depth, actual.interface_depth);
    if (learned.curve_x && learned.curve_y && actual.curve_x && actual.curve_y) {
        int better = 0;
        std::vector<float> scores;
        for (int i : r.validation_frames) {
            FrameData f;
            if (!load_frame(files.at(i-1), f, err)) throw std::runtime_error(err);
            const float ref = AutoCalibrate::alignment(f, *actual.curve_x, *actual.curve_y);
            scores.push_back(ref);
            better += AutoCalibrate::alignment(f, *learned.curve_x, *learned.curve_y) > ref;
        }
        std::sort(scores.begin(), scores.end());
        const float median = (scores[(scores.size()-1)/2] + scores[scores.size()/2])*.5f;
        std::printf("HUD median alignment: learned %.4f, reference %.4f. Better on %d/%zu checks.\n",
                    r.alignment, median, better, scores.size());
    }
}

bool replay(const fs::path& directory, bool check, bool dry) {
    std::vector<fs::path> files;
    for (const auto& entry : fs::directory_iterator(directory))
        if (entry.is_regular_file() && entry.path().extension() == ".sj3d")
            files.push_back(entry.path());
    std::sort(files.begin(), files.end());
    const auto game = fs::canonical(directory).filename().string() + ".exe";
    std::printf("\n%s (%zu files)\n", game.c_str(), files.size());
    AutoCalibrate bench;
    bool complete = true;
    for (const auto& file : files) {
        FrameData frame;
        std::string why;
        if (!load_frame(file, frame, why)) {
            std::fprintf(stderr, "%s: %s\n", file.string().c_str(), why.c_str());
            complete = false;
            continue;
        }
        bench.observe(frame);
    }
    const auto result = bench.result();
    std::printf("%s", calibration_report(result).c_str());
    if (check && complete) compare(result, profile_path(game), files);
    if (!complete || !result.usable()) {
        std::fprintf(stderr, "Incomplete or insufficient evidence, profile not saved.\n");
        return false;
    }
    if (!dry) {
        const auto path = calibration_path(game);
        save_calibration(path, result);
        std::printf("Saved %s\n", path.string().c_str());
    }
    return true;
}
}  // namespace

int main(int argc, char** argv) try {
    Args args(argc, argv);
    const bool check = args.flag("--compare"), dry = args.flag("--dry-run");
    if (args.flag("--help")) {
        std::puts("sj3d_autocalibrate [--compare] [--dry-run] [game-folders...]\n"
                  "Default: every game folder in captures. Output: captures/AutoCalibrate.");
        return 0;
    }
    auto folders = args.rest();
    if (folders.empty()) {
        for (const auto& d : fs::directory_iterator(captures())) {
            if (!d.is_directory() || d.path().filename() == "AutoCalibrate") continue;
            for (const auto& f : fs::directory_iterator(d)) {
                if (f.is_regular_file() && f.path().extension() == ".sj3d") {
                    folders.push_back(d.path().string());
                    break;
                }
            }
        }
        std::sort(folders.begin(), folders.end());
    }
    if (folders.empty()) throw std::runtime_error("No game captures found");
    bool ok = true;
    for (auto& dir : folders) {
        try {
            if (!replay(dir, check, dry)) ok = false;
        } catch (const std::exception& e) {
            std::fprintf(stderr, "%s: %s\n", dir.c_str(), e.what());
            ok = false;
        }
    }
    return ok ? 0 : 1;
} catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
}
