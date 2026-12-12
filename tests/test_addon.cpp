// The capture add-on inside a game, with a real ReShade. The game is
// sj3d_fakegame, which keeps its own truth; we play the engine.
//
// Needs third_party/reshade/ReShade64.dll (never in the repository, see
// README.md) and a graphics card, ReShade ignoring the software one: without them
// these tests say so and check nothing.
#include <windows.h>

#include <cmath>
#include <cstring>
#include <fstream>
#include <sstream>

#include "bridge_for_tests.h"
#include "core/frame_file.h"

using namespace sj3d;
using namespace sj3d::test;
namespace fs = std::filesystem;

namespace {

constexpr wchar_t kBridge[] = L"test_addon";

fs::path here() {
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    return fs::path(self).parent_path();
}

std::string contents(const fs::path& path) {
    std::ifstream file(path);
    std::stringstream text;
    text << file.rdbuf();
    return text.str();
}

// The game's folder as install_game.ps1 leaves it.
class GameRun {
public:
    // A trick of the Direct3D 12 game begins with "12:".
    GameRun(const std::string& trick, const std::string& more) : dir_(here() / "addon_test") {
        const bool twelve = trick.rfind("12:", 0) == 0;
        const std::string exe = twelve ? "sj3d_fakegame12.exe" : "sj3d_fakegame.exe";
        fs::create_directories(dir_);
        for (const char* old : {"truth.sj3d", "ReShade.log", "game.txt"}) fs::remove(dir_ / old);
        const auto put = [&](const fs::path& from, const char* to) {
            fs::copy_file(from, dir_ / to, fs::copy_options::overwrite_existing);
        };
        put(here() / exe, exe.c_str());
        put(here() / "sylc_jeux3d.addon64", "sylc_jeux3d.addon64");
        put(SJ3D_RESHADE, "dxgi.dll");
        std::ofstream(dir_ / "ReShade.ini")
            << "[ADDON]\nDisabledAddons=Generic Depth,Effect Runtime Sync\n"
               "[OVERLAY]\nTutorialProgress=4\n[SJ3D]\nBridge=test_addon\n";

        SECURITY_ATTRIBUTES inherit = {sizeof inherit, nullptr, TRUE};
        HANDLE out = CreateFileW((dir_ / "game.txt").c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                                 &inherit, CREATE_ALWAYS, 0, nullptr);
        std::string line = "\"" + (dir_ / exe).string() + "\" " + trick.substr(twelve ? 3 : 0) +
                           " truth.sj3d " + more;
        STARTUPINFOA start = {};
        start.cb = sizeof start;
        start.dwFlags = STARTF_USESTDHANDLES;
        start.hStdOutput = start.hStdError = out;
        const BOOL ok = CreateProcessA(nullptr, line.data(), nullptr, nullptr, TRUE,
                                       CREATE_NO_WINDOW, nullptr, dir_.string().c_str(), &start,
                                       &info_);
        CloseHandle(out);
        if (!ok) throw GpuError("the game could not be started");
    }
    ~GameRun() {
        TerminateProcess(info_.hProcess, 9);
        WaitForSingleObject(info_.hProcess, 5000);
        CloseHandle(info_.hThread);
        CloseHandle(info_.hProcess);
    }
    bool running() const { return WaitForSingleObject(info_.hProcess, 0) == WAIT_TIMEOUT; }
    // Its exit code, or 99 when it does not end.
    DWORD wait() const {
        DWORD code = 99;
        if (WaitForSingleObject(info_.hProcess, 60000) == WAIT_OBJECT_0)
            GetExitCodeProcess(info_.hProcess, &code);
        return code;
    }
    fs::path truth() const { return dir_ / "truth.sj3d"; }
    void tell() const {
        std::printf("--- the game said:\n%s--- ReShade said:\n%s",
                    contents(dir_ / "game.txt").c_str(),
                    contents(dir_ / "ReShade.log").c_str());
    }

private:
    fs::path dir_;
    PROCESS_INFORMATION info_ = {};
};

struct Seen {
    bool truth = false, picture = false, flat = false, same_color = false, reversed = false;
    double depth_error = 1e9;      // the worst
    ColorSpace color_space = ColorSpace::Sdr;
    uint32_t depth_width = 0;
    bool clean = false, same_clean = false;   // the picture without its interface
    bool layer = false, same_layer = false;   // the interface alone
    float own_from = 0, own_to = 0;
    int pairs = 0, torn = 0;       // pictures whose colour and depth were compared
    std::string diary;
    CaptureStats stats;
    DWORD exit_code = 99;
};

// The same everywhere but in the first corner, where the picture's number is.
bool same_but_corner(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b, uint32_t w,
                     uint32_t h) {
    if (a.size() != b.size() || a.size() != size_t(w) * h * 4) return false;
    for (uint32_t y = 0; y < h; ++y) {
        const size_t skip = y < 32 ? 32 : 0, at = (size_t(y) * w + skip) * 4;
        if (std::memcmp(&a[at], &b[at], (w - skip) * 4)) return false;
    }
    return true;
}

Seen play(const std::string& trick, const std::string& more = "--frames 150") {
    Seen seen;
    const int before = failures();
    GameRun game(trick, more);
    Gpu engine = new_gpu();
    BridgeConsumer bridge;
    BridgeFrame frame;
    FrameData truth;
    std::string err;
    uint64_t truth_at = 0;
    bool asked = false;
    for (int i = 0; i < 6000 && game.running(); ++i, Sleep(5)) {
        if (bridge.connected() && !bridge.producer_alive()) bridge.disconnect();
        if (!bridge.connected()) {
            asked = false;
            bridge.connect(engine.device.Get(), kBridge, err);
            continue;
        }
        if (!asked) bridge.ask_diary();
        asked = true;
        if (seen.diary.empty()) bridge.read_diary(seen.diary);
        if (!bridge.acquire(engine.ctx.Get(), frame, 100)) continue;
        if (!seen.truth) {
            if (!fs::exists(game.truth())) continue;
            seen.truth = load_frame(game.truth(), truth, err);
            truth_at = frame.info.frame_id;
        }
        // A later picture for sure: made after the truth, by a game that stands still.
        if (!seen.truth || frame.info.frame_id < truth_at + 3) continue;
        seen.picture = true;
        seen.flat = frame.info.flat;
        seen.reversed = frame.info.reversed_depth;
        seen.color_space = frame.info.color_space;
        seen.depth_width = frame.depth_width;
        seen.same_color = frame.width == truth.width && frame.height == truth.height &&
                          same_but_corner(bytes_of(engine, frame.color.Get()), truth.rgba,
                                          truth.width, truth.height);
        seen.own_from = frame.info.own_from;
        seen.own_to = frame.info.own_to;
        seen.clean = frame.clean != nullptr;
        seen.same_clean = seen.clean && !truth.clean.empty() &&
                          same_but_corner(bytes_of(engine, frame.clean.Get()), truth.clean,
                                          truth.width, truth.height);
        seen.layer = frame.layer != nullptr;
        seen.same_layer = seen.layer && bytes_of(engine, frame.layer.Get()) == truth.layer;
        if (!seen.flat && frame.depth_width == truth.depth_width &&
            frame.depth_height == truth.depth_height) {
            const auto bytes = bytes_of(engine, frame.depth.Get());
            double worst = 0;
            for (size_t k = 0; k < truth.depth.size(); ++k) {
                if (k / truth.depth_width < 32 && k % truth.depth_width < 32) continue;
                float v;
                std::memcpy(&v, &bytes[k * 4], 4);
                worst = (std::max)(worst, std::abs(double(v) - truth.depth[k]));
            }
            seen.depth_error = worst;
            // The number in the colour, against the number in the depth.
            const auto colour = bytes_of(engine, frame.color.Get());
            uint32_t pixel;
            std::memcpy(&pixel, &colour[(4 * frame.width + 4) * 4], 4);
            const int n = (frame.color_format == DXGI_FORMAT_R10G10B10A2_UNORM
                               ? int(std::lround((pixel & 1023) * 255.0 / 1023.0))
                               : int(pixel & 255)) - 20;
            float z;
            std::memcpy(&z, &bytes[(4 * frame.depth_width + 4) * 4], 4);
            ++seen.pairs;
            if (std::abs(z - (0.1f + 0.003f * n)) > 0.001f) ++seen.torn;
        }
        if (!seen.diary.empty() && (seen.flat || seen.pairs >= 12)) break;
    }
    seen.stats = bridge.take_stats();
    bridge.disconnect();
    seen.exit_code = game.wait();
    CHECK(seen.truth && seen.picture);
    CHECK(seen.exit_code == 0);
    CHECK_MSG(seen.torn == 0, "%d of %d", seen.torn, seen.pairs);
    CHECK(seen.flat || seen.pairs > 0);
    // What ReShade found still held at the end. In Direct3D 12 it says so of the queue
    // and the swap chain by itself, without any add-on: only the device is looked at.
    const std::string log = contents(here() / "addon_test" / "ReShade.log");
    CHECK(log.find(trick.rfind("12:", 0) == 0 ? "Reference count for ID3D12Device"
                                              : "is inconsistent") == std::string::npos);
    if (failures() != before) game.tell();
    return seen;
}

bool ready() {
    const bool there = fs::exists(SJ3D_RESHADE) && fs::exists(here() / "sylc_jeux3d.addon64");
    if (!there && !use_warp()) std::printf("    NOT DONE: ReShade64.dll or add-on is missing\n");
    if (use_warp()) std::printf("    NOT DONE: ReShade ignores the software card\n");
    return there && !use_warp();
}

bool said(const Seen& seen, const char* text) {
    return seen.diary.find(text) != std::string::npos;
}

// The colour and the depth of the game's scene, to the bit.
void exact(const std::string& trick) {
    if (!ready()) return;
    const Seen seen = play(trick);
    CHECK(seen.same_color);
    CHECK(!seen.flat);
    CHECK(seen.reversed);
    CHECK_MSG(seen.depth_error == 0.0, "worst %g", seen.depth_error);
}

}  // namespace

TEST(addon_plain_game) {
    if (!ready()) return;
    const Seen seen = play("plain");
    CHECK(seen.same_color && !seen.flat && seen.reversed);
    CHECK_MSG(seen.depth_error == 0.0, "worst %g", seen.depth_error);
    // Ten draws of 12000 vertices and the square, counted once.
    CHECK_MSG(said(seen, "scene: depth 640x360, 11 draws, 120003 vertices, reversed"), "%s",
              seen.diary.c_str());
    CHECK(said(seen, "BLEND"));
    CHECK(seen.own_from == seen.own_to);   // no weapon
    CHECK(!seen.clean);                    // nothing says where the interface begins
    if (const char* dir = std::getenv("SJ3D_TEST_OUT"))
        std::ofstream(fs::path(dir) / "diary.txt") << seen.diary;
}
TEST(addon_scene_cleared_before_the_weapon) { exact("cleared"); }
TEST(addon_mirror_before_the_scene) { exact("mirror"); }
TEST(addon_overlay_has_its_own_depth) { exact("overlay"); }
TEST(addon_scene_cleared_by_a_recorded_list) { exact("deferred_clear"); }
TEST(addon_depth_thrown_away_before_the_picture) { exact("dropped"); }
TEST(addon_game_that_changes_size) { exact("resize"); }
TEST(addon_game_that_makes_a_new_device) { exact("reborn"); }
TEST(addon_new_device_before_the_old_one_goes) { exact("overlap"); }

TEST(addon_weapon_in_its_own_depths) {
    if (!ready()) return;
    const Seen seen = play("weapon");
    CHECK(seen.same_color && !seen.flat);
    CHECK_MSG(seen.own_from == 0.88f && seen.own_to == 1.0f, "%g..%g", seen.own_from,
              seen.own_to);
    CHECK(said(seen, "weapon: in depths 0.88 to 1"));
}

TEST(addon_scene_recorded_on_other_threads) {
    if (!ready()) return;
    const Seen seen = play("deferred");
    CHECK(seen.same_color && !seen.flat && seen.reversed);
    CHECK_MSG(seen.depth_error == 0.0, "worst %g", seen.depth_error);
    CHECK_MSG(said(seen, "scene: depth 640x360, 11 draws, 120003 vertices, reversed"), "%s",
              seen.diary.c_str());
}

TEST(addon_depth_smaller_than_the_picture) {
    if (!ready()) return;
    const Seen seen = play("smaller");
    CHECK(seen.same_color && !seen.flat);
    CHECK(seen.depth_width == 426);
    CHECK(seen.clean && seen.same_clean);  // drawn over a finished picture: apart
    CHECK(said(seen, "interface: apart"));
    CHECK_MSG(seen.stats.sent > 20 && seen.stats.apart + 2 >= seen.stats.sent &&
                  !seen.stats.flat,
              "%u sent, %u apart, %u flat", seen.stats.sent, seen.stats.apart, seen.stats.flat);
    CHECK(seen.stats.mean_ms > 0 && seen.stats.worst_us > 0);
    CHECK_MSG(seen.depth_error == 0.0, "worst %g", seen.depth_error);
}

TEST(addon_24_bit_depth_not_reversed) {
    if (!ready()) return;
    const Seen seen = play("d24");
    CHECK(seen.same_color && !seen.flat && !seen.reversed);
    CHECK_MSG(seen.depth_error < 1e-7, "worst %g", seen.depth_error);
}

TEST(addon_recorder) {
    if (!ready()) return;
    const int before = failures();
    GameRun game("cleared", "--frames 2000");
    const fs::path dir = here() / "addon_test" / "recorded";
    fs::remove_all(dir);
    const std::string line = "\"\"" + (here() / "sj3d_record.exe").string() +
                             "\" --bridge test_addon --every 0.3 --max 3 --wait 20 --dir \"" +
                             dir.string() + "\" > \"" + dir.string() + ".txt\" 2>&1\"";
    const int code = std::system(line.c_str());
    CHECK(code == 0);
    for (int i = 0; i < 2000 && !fs::exists(game.truth()) && game.running(); ++i) Sleep(5);
    FrameData truth, seen;
    std::string err;
    CHECK(load_frame(game.truth(), truth, err));
    for (const char* name : {"001", "002", "003"}) {
        CHECK_MSG(load_frame(dir / (std::string(name) + ".sj3d"), seen, err), "%s", err.c_str());
        CHECK(same_but_corner(seen.rgba, truth.rgba, truth.width, truth.height));
        CHECK(seen.depth.size() == truth.depth.size() && seen.layout.reversed &&
              std::memcmp(&seen.depth[truth.depth.size() / 2], &truth.depth[truth.depth.size() / 2],
                          truth.depth.size() * 2) == 0);
        const std::string diary = contents(dir / (std::string(name) + ".txt"));
        CHECK(diary.find("120003 vertices, reversed") != std::string::npos);
        CHECK(diary.find("SCENE SAVED, then clear depth") != std::string::npos);
    }
    CHECK(!fs::exists(dir / "004.sj3d"));
    if (failures() != before) {
        std::printf("--- the recorder said:\n%s", contents(dir.string() + ".txt").c_str());
        game.tell();
    }
}

TEST(addon_menu_is_flat) {
    if (!ready()) return;
    const Seen seen = play("menu");
    CHECK(seen.same_color && seen.flat);
    CHECK(said(seen, "scene: none"));
}

TEST(addon_depth_it_cannot_read_is_flat) {
    if (!ready()) return;
    const Seen seen = play("msaa");
    CHECK(seen.same_color && seen.flat);
}

TEST(addon_direct3d_finds_nothing_wrong) {
    if (!ready()) return;
    for (const char* trick : {"cleared", "deferred_clear"}) {
        const Seen seen = play(trick, "--frames 150 --debug");
        CHECK(seen.same_color && seen.depth_error == 0.0);
    }
}

// --- the same in Direct3D 12 ---------------------------------------------------

namespace {

void exact12(const std::string& trick, const char* also = "") {
    if (!ready()) return;
    const Seen seen = play("12:" + trick);
    CHECK(seen.same_color && !seen.flat);
    CHECK(seen.reversed);
    CHECK_MSG(seen.depth_error == 0.0, "worst %g", seen.depth_error);
    CHECK_MSG(said(seen, also), "%s", seen.diary.c_str());
}

}  // namespace

TEST(addon12_plain_game) {
    // Ten draws of 12000 vertices and the square, recorded by two threads.
    exact12("plain", "scene: depth 640x360, 11 draws, 120003 vertices, reversed, state 0xE0");
    if (const char* dir = std::getenv("SJ3D_TEST_OUT"))
        if (ready()) std::ofstream(fs::path(dir) / "diary12.txt") << play("12:plain").diary;
}
TEST(addon12_scene_in_render_passes) {
    exact12("passes", "scene: depth 640x360, 11 draws, 120003 vertices, reversed");
}
TEST(addon12_made_like_cyberpunk) {
    // It draws with a depth only open to reading, and lays an interface drawn apart over
    // the picture at the very end: both at once, 12 December 2026.
    if (!ready()) return;
    const Seen seen = play("12:cyber", "--frames 400 --debug");
    CHECK(seen.same_color && !seen.flat);
    CHECK_MSG(seen.depth_error == 0.0, "worst %g", seen.depth_error);
    CHECK_MSG(!said(seen, "move apart"), "%s", seen.diary.c_str());
    CHECK_MSG(seen.layer && said(seen, "interface: apart, 640x360"), "%s", seen.diary.c_str());
    CHECK(seen.same_layer);
    CHECK_MSG(seen.stats.apart > seen.stats.sent / 2, "%u of %u", seen.stats.apart,
              seen.stats.sent);
}
TEST(addon12_film_over_a_hidden_world) {
    // Its opening film: in the interface, solid. The engine must know, to show it flat.
    if (!ready()) return;
    const Seen seen = play("12:film");
    CHECK(seen.same_color && seen.layer && seen.same_layer);
    CHECK_MSG(said(seen, "interface: apart, 640x360"), "%s", seen.diary.c_str());
}
TEST(addon12_depth_never_changes_state) { exact12("stays", "state 0x10"); }
TEST(addon12_stencil_goes_its_own_way) {
    exact12("stencil", "depth and stencil move apart");
}
TEST(addon12_state_that_cannot_be_told_is_flat) {
    // Both planes leave one after the other: nobody can say which is where. Better flat
    // than a copy that damages the game's picture.
    if (!ready()) return;
    const Seen seen = play("12:planes", "--frames 400 --debug");
    CHECK(seen.same_color && seen.flat);
    CHECK_MSG(said(seen, "depth and stencil move apart"), "%s", seen.diary.c_str());
}
TEST(addon12_counted_by_the_card_is_not_a_scene) { exact12("indirect"); }
TEST(addon12_cleared_by_a_rectangle) { exact12("rect"); }
TEST(addon12_clears_that_say_nothing) { exact12("halves", "cleared to -1"); }
TEST(addon12_submitted_by_another_thread) { exact12("worker"); }

TEST(addon12_depth_dropped_at_the_end_is_flat) {
    if (!ready()) return;
    const Seen seen = play("12:dropped");
    CHECK(seen.same_color && seen.flat);
}

TEST(addon12_game_that_changes_size) { exact12("resize"); }
TEST(addon12_game_that_makes_a_new_device) { exact12("reborn"); }

TEST(addon12_pictures_made_up_between_two_others) {
    if (!ready()) return;
    const Seen seen = play("12:generated");
    CHECK(seen.same_color && !seen.flat && seen.depth_error == 0.0);
    CHECK_MSG(seen.stats.flat == 0, "%u of %u", seen.stats.flat, seen.stats.sent);
    CHECK(said(seen, "without a draw)") && !said(seen, "(and 0 without a draw)"));
    CHECK(seen.stats.repeated > seen.stats.sent / 2);
}

TEST(addon12_weapon_in_its_own_depths) {
    if (!ready()) return;
    const Seen seen = play("12:weapon");
    CHECK(seen.same_color && !seen.flat);
    CHECK_MSG(seen.own_from == 0.88f && seen.own_to == 1.0f, "%g..%g", seen.own_from,
              seen.own_to);
}

TEST(addon12_24_bit_depth_not_reversed) {
    if (!ready()) return;
    const Seen seen = play("12:d24");
    CHECK(seen.same_color && !seen.flat && !seen.reversed);
    CHECK_MSG(seen.depth_error < 1e-7, "worst %g", seen.depth_error);
}

TEST(addon12_menu_is_flat) {
    if (!ready()) return;
    const Seen seen = play("12:menu");
    CHECK(seen.same_color && seen.flat);
    CHECK(said(seen, "scene: none"));
}

TEST(addon12_depth_cleared_too_soon_is_flat) {
    if (!ready()) return;
    const Seen seen = play("12:cleared");
    CHECK(seen.same_color && seen.flat);
    CHECK_MSG(said(seen, "LOST"), "%s", seen.diary.c_str());
}

TEST(addon12_hdr_is_told) {
    if (!ready()) return;
    const Seen seen = play("12:hdr");
    CHECK(seen.same_color && seen.depth_error == 0.0);
    CHECK(seen.color_space == ColorSpace::Pq);
}

TEST(addon12_direct3d_finds_nothing_wrong) {
    if (!ready()) return;
    for (const char* trick : {"12:plain", "12:passes", "12:resize", "12:stencil", "12:indirect"}) {
        const Seen seen = play(trick, "--frames 150 --debug");
        CHECK(seen.same_color && seen.depth_error == 0.0);
    }
}
