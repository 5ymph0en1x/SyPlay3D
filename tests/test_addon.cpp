// The capture add-on inside a game, with a real ReShade. The game is
// sj3d_fakegame, which keeps its own truth; we play the engine.
//
// Needs third_party/reshade/ReShade64.dll (never in the repository, see
// README.md) and a graphics card, ReShade ignoring the software one: without them
// these tests say so and check nothing.
#include "bridge/depth_lifecycle_log.h"
#include "apps/flat_capture.h"
#include "apps/grid_diagnostics.h"
#include "bridge/route_trace.h"
#include "bridge/recipe_channel.h"
#include "bridge/surface_channel.h"
#include "bridge/own_views.h"
#include <memory>
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>

#include "bridge_for_tests.h"
#include "core/frame_file.h"
#include "relief/inertia.h"
#include "relief/interface_lift.h"
#include "relief/packer.h"
#include "relief/relief.h"
#include "relief/side_by_side.h"

using namespace sj3d;
using namespace sj3d::test;
namespace fs = std::filesystem;

namespace {

// A folder and a link of its own for each run at the same time ("SYPLAY_TEST_LANE").
const std::string& place() {
    static const std::string name = [] {
        const char* lane = std::getenv("SYPLAY_TEST_LANE");
        return std::string("addon_test") + (lane ? lane : "");
    }();
    return name;
}
std::wstring bridge_here() { return std::wstring(place().begin(), place().end()); }

enum class Runtime { Standard, Compatibility, CaptureOnly };
Runtime test_runtime() {
    const auto* name = std::getenv("SYPLAY_TEST_RESHADE");
    if (name && !std::strcmp(name, "capture-only")) return Runtime::CaptureOnly;
    if (name && !std::strcmp(name, "6.9")) return Runtime::Compatibility;
    return Runtime::Standard;
}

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
    GameRun(const std::string& trick, const std::string& more, Runtime mode = test_runtime())
        : dir_(here() / place()) {
        const bool twelve = trick.rfind("12:", 0) == 0;
        const std::string exe = twelve ? "sj3d_fakegame12.exe" : "sj3d_fakegame.exe";
        fs::create_directories(dir_);
        for (const char* old : {"truth.sj3d", "ReShade.log", "game.txt"}) fs::remove(dir_ / old);
        const auto put = [&](const fs::path& from, const char* to) {
            fs::copy_file(from, dir_ / to, fs::copy_options::overwrite_existing);
        };
        put(here() / exe, exe.c_str());
        put(here() / "sylc_jeux3d.addon64", "sylc_jeux3d.addon64");
        put(mode == Runtime::Standard ? SJ3D_RESHADE : SJ3D_RESHADE69, "dxgi.dll");
        std::ofstream(dir_ / "ReShade.ini")
            << "[ADDON]\nDisabledAddons=Generic Depth,Effect Runtime Sync\n\n"
               "[GENERAL]\nNoReloadOnInit=1\n\n[OVERLAY]\nTutorialProgress=4\n\n[SJ3D]\nBridge=" << place() << "\n";
        std::ofstream(dir_ / "SyPlay3D.install", std::ios::binary)
            << (mode == Runtime::CaptureOnly ? "SyPlay 3D v3 CaptureOnly\n" : "SyPlay 3D v2\n");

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
    // The interface alone, beside a picture that came without it.
    bool over = false, same_over = false, color_is_clean = false;
    // Two views and an interface straight over them ("unreal_sdr"): over many pictures.
    uint32_t filled = 0;            // what the capture told the engine of smaller views
    uint32_t copied = 0;            // and of the size the game copies them in
    int pictures = 0, with_clean = 0, wrong_colour = 0, wrong_clean = 0, wrong_numbers = 0;
    int laid_error = 0;            // the interface found, laid back: steps of 255, the worst
    int inked = 0;                 // how many places it was found in
    float own_from = 0, own_to = 0;
    int pairs = 0, torn = 0;       // pictures whose colour and depth were compared
    int late_flat = 0;
    uint64_t validated_score=0, first_score=0, second_score=0;
    bool scored_before_diary=false, early_score=false;
    bool measured=false,neighbours=false;
    bool two_lifetimes=false,dated_copy=false,refusal=false,trace_early=false;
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

int colour_marker(Gpu& engine,const BridgeFrame& frame) {
    const auto colour=bytes_of(engine,frame.color.Get());
    uint32_t pixel;
    std::memcpy(&pixel,&colour[(4*frame.width+4)*4],4);
    return (frame.color_format==DXGI_FORMAT_R10G10B10A2_UNORM
        ? int(std::lround((pixel&1023)*255.0/1023.0)) : int(pixel&255))-20;
}

bool marker_matches(Gpu& engine,const BridgeFrame& frame,const std::vector<uint8_t>& depths) {
    if (frame.depth_width<=4 || frame.depth_height<=4) return false;
    const int n=colour_marker(engine,frame);
    float z;
    std::memcpy(&z,&depths[(4*frame.depth_width+4)*4],4);
    if (std::abs(z-(.1f+.003f*n))>.001f)
        std::printf("    picture %llu: colour marker %d, depth %f (expected %f)\n",
            static_cast<unsigned long long>(frame.info.frame_id),n,z,.1f+.003f*n);
    return std::abs(z-(.1f+.003f*n))<=.001f;
}

// The picture's number as each of two views has it, in `view`; -1 when they differ.
int number_of_views(Gpu& engine, const BridgeFrame& frame, ID3D11ShaderResourceView* view) {
    const auto bytes = bytes_of(engine, view);
    uint32_t n[2];
    for (uint32_t eye = 0; eye < 2; ++eye)
        std::memcpy(&n[eye], &bytes[(4 * size_t(frame.width) + 4 + eye * frame.width / 2) * 4], 4);
    return n[0] == n[1] ? int(n[0] & 1023) : -1;
}
// The same everywhere but on those two numbers, there again every `each` rows.
bool same_but_numbers(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b, uint32_t w,
                      uint32_t h, uint32_t each) {
    if (a.size() != b.size() || a.size() != size_t(w) * h * 4) return false;
    for (uint32_t y = 0; y < h; ++y) for (uint32_t eye = 0; eye < 2; ++eye) {
        const uint32_t skip = y % each < 32 ? 32 : 0;
        const size_t at = (size_t(y) * w + eye * w / 2 + skip) * 4;
        if (std::memcmp(&a[at], &b[at], (w / 2 - skip) * 4)) return false;
    }
    return true;
}
// Three channels in steps of 255, of ten bits or eight.
int channel(const std::vector<uint8_t>& bytes, size_t pixel, int c, bool ten) {
    if (!ten) return bytes[pixel * 4 + size_t(c)];
    uint32_t v;
    std::memcpy(&v, &bytes[pixel * 4], 4);
    return int(std::lround((v >> (10 * c) & 1023) * 255.0 / 1023.0));
}

// One picture of "unreal_sdr", against the truth and against itself.
void look_at_views(Gpu& engine, const BridgeFrame& frame, const FrameData& truth, Seen& seen, bool exact) {
    const uint32_t each = exact ? 180 : truth.height;
    ++seen.pictures;
    const auto colour = bytes_of(engine, frame.color.Get());
    const int number = number_of_views(engine, frame, frame.color.Get());
    if (!same_but_numbers(colour, truth.rgba, truth.width, truth.height, each)) ++seen.wrong_colour;
    if (!frame.clean) return;
    ++seen.with_clean;
    const auto clean = bytes_of(engine, frame.clean.Get());
    // Under a smaller view is that very view, its number too.
    const size_t row = size_t(truth.width) * 4 * each;
    if (!same_but_numbers(clean, truth.clean, truth.width, truth.height, each) ||
        (exact && std::memcmp(&clean[0], &clean[row], clean.size() - row)))
        ++seen.wrong_clean;
    // Both views of this very picture, and not of another.
    if (number < 0 || number != number_of_views(engine, frame, frame.clean.Get()))
        ++seen.wrong_numbers;
    if (seen.with_clean > 1) return;
    // As the engine does: the interface from the two, then over the one without it.
    const ShaderLibrary shaders;
    InterfaceLift lift(engine.device.Get(), shaders);
    SideBySide halves(engine.device.Get(), shaders);
    InterfaceOver over;
    over.layer = lift.layer(engine.ctx.Get(), frame.color.Get(), frame.clean.Get());
    CHECK(over.layer);
    const auto layer = bytes_of(engine, over.layer);
    const auto laid = bytes_of(engine, halves.laid(engine.ctx.Get(), frame.clean.Get(), over));
    const bool ten = frame.color_format == DXGI_FORMAT_R10G10B10A2_UNORM;
    for (size_t i = 0; i < size_t(frame.width) * frame.height; ++i) {
        uint16_t alpha;
        std::memcpy(&alpha, &layer[i * 8 + 6], 2);
        seen.inked += alpha != 0;
        for (int c = 0; c < 3; ++c)
            seen.laid_error = (std::max)(seen.laid_error,
                std::abs(int(laid[i * 4 + size_t(c)]) - channel(colour, i, c, ten)));
    }
}

Seen play(const std::string& trick, const std::string& more = "--frames 150",
          Runtime mode = test_runtime(), bool steps = false, uint64_t ask_at = 0) {
    const bool late_command=trick=="12:indirect_queue" || trick=="12:zero_count_queue" ||
                            trick=="12:empty_queue";
    const bool competing=trick=="12:early_queue" || trick=="12:early_partial_queue" ||
                         trick=="12:multi_queue" || trick=="12:multi_stamp_queue" ||
                         trick=="12:missing_stamp_queue";
    const bool surveying=late_command || competing || trick=="12:cleared" || trick=="12:decoy" || trick=="12:checkpoint" ||
                         trick=="12:latewrite" || trick=="12:readonly" || trick=="12:indoor" ||
                         trick=="12:indoor_tail" || trick=="12:indoor_redraw" ||
                         trick=="12:planes" || trick=="12:orphan" ||
                         trick=="12:other_queue" || trick=="12:worker_queue" ||
                         trick=="12:alias_queue" || trick=="12:stamp_queue" || trick=="12:gap_queue" ||
                         trick=="12:tail_queue";
    const bool sdr = trick.rfind("12:unreal_sdr", 0) == 0;
    Seen seen;
    const int before = failures();
    GameRun game(trick, more, mode);
    Gpu engine = new_gpu();
    BridgeConsumer bridge;
    GeometryLog scores;
    SignalLog signals;
    DepthLifecycleLog life;
    BridgeFrame frame;
    FrameData truth;
    std::string err;
    uint64_t truth_at = 0;
    bool asked = false;
    const bool exact = trick.size() > 6 && !trick.compare(trick.size() - 6, 6, "_exact");
    ViewsLink views;
    for (int i = 0; i < 6000 && game.running(); ++i, Sleep(5)) {
        // The engine's part: views of 320x180, in halves of 320x360.
        if (sdr && bridge.connected() && (views.block() || views.open(bridge.producer_pid()))) {
            InterlockedExchange(&views.block()->eye_width, exact ? 320 : 0);
            InterlockedExchange(&views.block()->eye_height, exact ? 180 : 0);
            seen.filled = uint32_t(views.block()->filled);
            seen.copied = uint32_t(views.block()->copied);
        }
        if (bridge.connected() && !bridge.producer_alive()) bridge.disconnect();
        if (!bridge.connected()) {
            asked = false;
            bridge.connect(engine.device.Get(), bridge_here().c_str(), err);
            continue;
        }
        if (competing && signals.attach(bridge.producer_id())) {
            const auto missed=signals.drain(bridge.engine_generation(),[&](const DepthSignals& m) {
                CHECK(m.picture && m.resource && m.token && m.occupied>=0 && m.occupied<=1);
                if (!seen.measured) std::printf("    %s\n",m.report().c_str());
                seen.measured=true;
                if (m.before>=0 && m.current>=0 && m.after>=0) seen.neighbours=true;
            });
            CHECK(!missed);
        }
        if (competing && life.attach(bridge.producer_id())) {
            const auto lost=life.drain(bridge.engine_generation(),[&](const DepthFrame& f) {
                if (f.count>=2 && f.surfaces[0].id && f.surfaces[1].id &&
                    f.surfaces[0].id!=f.surfaces[1].id) seen.two_lifetimes=true;
                for (uint32_t j=0;j<f.count;++j) {
                    const auto& b=f.surfaces[j];
                    CHECK(b.id && b.born<=f.tick && b.width && b.height);
                    if (b.copy && b.write==b.copy && b.writer && b.writer!=f.present &&
                        b.cut && b.stamp && f.stamp==b.stamp) seen.dated_copy=true;
                    if (b.mask && std::strstr(b.reason,"unconfirmed submission")) seen.refusal=true;
                    if (b.early && b.stamp) seen.trace_early=true;
                }
            });
            CHECK(!lost);
        }
        if (competing && scores.attach(bridge.producer_id())) {
            const auto lost=scores.drain(bridge.engine_generation(),[&](const GeometrySample& g) {
                CHECK(g.token && g.width && g.height && g.picture && across_queues(g.site));
                if (!asked) seen.scored_before_diary=true;
                if (g.early) seen.early_score=true;
                if (g.state==GeometryState::Validated) CHECK(g.floor>=.14f && g.floor<=.22f);
                if (g.state==GeometryState::Validated && g.score>.6f) seen.validated_score=g.token;
                if (g.selected && seen.validated_score) CHECK(g.selected==seen.validated_score);
                // The decoy also gets positive votes, but with much poorer alignment.
                if (g.token!=seen.first_score && !seen.second_score) {
                    if (!seen.first_score) seen.first_score=g.token;
                    else seen.second_score=g.token;
                    std::printf("    %s\n",g.report(GetTickCount64()).c_str());
                }
            });
            CHECK(!lost);
        }
        if (!asked && !surveying && !sdr && frame.info.frame_id >= ask_at) {
            // As the engine does when the player asks where a colour is born.
            if (steps) {
                ViewsLink link;
                if (!link.open(bridge.producer_pid())) continue;
                InterlockedExchange(&link.block()->steps, 1);
            }
            bridge.ask_diary();
            asked=true;
        }
        if (seen.diary.empty()) bridge.read_diary(seen.diary);
        if (!bridge.acquire(engine.ctx.Get(), frame, 100)) continue;
        if ((late_command || competing) && frame.info.flat && frame.info.frame_id>=90) ++seen.late_flat;
        // While the two similar buffers compete, even the very first stereo
        // frame has to carry the scene marker, never the decoy.
        const bool gaps=trick=="12:gap_queue" || trick=="12:multi_stamp_queue";
        if (gaps && seen.truth && frame.info.frame_id>=truth_at+60) {
            CHECK(!frame.info.flat);
            if (!asked) { bridge.ask_diary(); asked=true; }
        }
        if (surveying && !frame.info.flat && (!seen.truth || frame.info.frame_id<truth_at+75)) {
            if (!asked && !gaps) { bridge.ask_diary(); asked=true; }
            CHECK(marker_matches(engine,frame,bytes_of(engine,frame.depth.Get())));
        }
        if (!seen.truth) {
            if (!fs::exists(game.truth())) continue;
            seen.truth = load_frame(game.truth(), truth, err);
            truth_at = frame.info.frame_id;
        }
        // A later picture for sure: made after the truth, by a game that stands still.
        if (!seen.truth || frame.info.frame_id < truth_at + 3) continue;
        if (surveying && frame.info.frame_id<truth_at+75) continue;
        if (sdr) look_at_views(engine, frame, truth, seen, exact);
        if (!asked && (!sdr || seen.pictures >= 10) && frame.info.frame_id >= ask_at) { bridge.ask_diary(); asked=true; }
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
        seen.over = frame.over != nullptr;
        seen.same_over = seen.over && bytes_of(engine, frame.over.Get()) == truth.layer;
        seen.color_is_clean = !truth.clean.empty() && frame.width == truth.width &&
                              same_but_corner(bytes_of(engine, frame.color.Get()), truth.clean,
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
            ++seen.pairs;
            if (!marker_matches(engine,frame,bytes)) ++seen.torn;
        }
        if (sdr ? !seen.diary.empty() && seen.pictures >= 40
                : !seen.diary.empty() && (seen.flat || seen.pairs >= 12)) break;
    }
    seen.stats = bridge.take_stats();
    bridge.disconnect();
    seen.exit_code = game.wait();
    CHECK(seen.truth && seen.picture);
    CHECK(seen.exit_code == 0);
    // This one shows a picture late what it draws: its depth is the next picture's. With two
    // views no depth is of any use.
    if (trick != "12:unreal_sdr_ahead_queue") CHECK_MSG(seen.torn == 0, "%d of %d", seen.torn, seen.pairs);
    CHECK(seen.flat || seen.pairs > 0);
    // What ReShade found still held at the end. In Direct3D 12 it says so of the queue
    // and the swap chain by itself, without any add-on: only the device is looked at.
    const std::string log = contents(here() / place() / "ReShade.log");
    if (mode != Runtime::Standard) {
        CHECK(log.find("version '6.9.1.") != std::string::npos);
        CHECK((log.find("capture only requested for this process") != std::string::npos) ==
              (mode == Runtime::CaptureOnly));
        CHECK((log.find("Recreated runtime environment") == std::string::npos) ==
              (mode == Runtime::CaptureOnly));
    }
    CHECK(log.find(trick.rfind("12:", 0) == 0 ? "Reference count for ID3D12Device"
                                              : "is inconsistent") == std::string::npos);
    if (failures() != before) {
        std::printf("%.1200s\n",seen.diary.c_str());
        game.tell();
    }
    return seen;
}

bool ready() {
    const bool there = fs::exists(SJ3D_RESHADE) && fs::exists(here() / "sylc_jeux3d.addon64");
    if (!there) std::printf("    NOT DONE: third_party/reshade/ReShade64.dll is not there\n");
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
// A game told to draw its own two views: the add-on, loaded by a real ReShade, finds
// its framing function, takes its place and says so. The game itself checks it.
TEST(addon_reframes_a_games_own_views) {
    if (!ready()) return;
    const Seen seen = play("plain", "--frames 150 -emulatestereo");
    CHECK(seen.exit_code == 0 && seen.same_color);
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

TEST(addon_intermediate_hud) {
    if (!ready()) return;
    const Seen seen = play("intermediate");
    CHECK(seen.same_color && !seen.flat && seen.depth_error == 0.0);
    CHECK_MSG(seen.clean && seen.same_clean && said(seen, "interface: apart, intermediate"),
              "%s", seen.diary.c_str());
    CHECK(seen.stats.apart + 2 >= seen.stats.sent && seen.stats.sent > 20);
}

TEST(addon_intermediate_unrelated_target) {
    if (!ready()) return;
    const Seen seen = play("unrelated");
    CHECK(seen.same_color && !seen.flat && !seen.clean && !seen.stats.apart);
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
    const fs::path dir = here() / place() / "recorded";
    fs::remove_all(dir);
    const std::string line = "\"\"" + (here() / "sj3d_record.exe").string() +
                             "\" --bridge " + place() + " --every 0.3 --max 3 --wait 20 --dir \"" +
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
    CHECK_MSG(said(seen,"depth status: NO_SCENE"),"%.600s",seen.diary.c_str());
}

TEST(addon_msaa_depth_reaches_the_engine) {
    if (!ready()) return;
    const Seen seen = play("msaa");
    // The test game leaves its CPU reference at zero for MSAA. The depth
    // must contain geometry and play() checks the per-frame depth marker.
    CHECK(seen.same_color && !seen.flat && seen.pairs > 0 && seen.depth_error > 0.0);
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

TEST(addon12_bundle_mixed_state_preserves_writer_counts) {
    exact12("bundle", "scene: depth 640x360, 11 draws, 120003 vertices, reversed");
}

TEST(addon12_plain_game) {
    // Ten draws of 12000 vertices and the square, recorded by two threads.
    exact12("plain", "scene: depth 640x360, 11 draws, 120003 vertices, reversed, state 0xE0");
    if (const char* dir = std::getenv("SJ3D_TEST_OUT"))
        if (ready()) std::ofstream(fs::path(dir) / "diary12.txt") << play("12:plain").diary;
}
TEST(addon12_depth_queue_stamp_from_a_separate_render_thread) {
    if (!ready()) return;
    const auto s=play("12:stamp_queue","--frames 320 --debug");
    CHECK_MSG(!s.flat && s.same_color && s.depth_error==0 && s.pairs>=12 &&
              s.stats.failed==0 && said(s,"selected across queues (saved)") &&
              said(s,"validated") && said(s,"GPU stamp") && said(s,"mismatches 0") &&
              said(s,"saved writer list 3") && said(s," -> BACK"),"%.1200s",s.diary.c_str());
    std::printf("    stamp_queue: %d pairs checked, %d mismatches, max depth error %g\n",
                s.pairs,s.torn,s.depth_error);
}

TEST(addon12_depth_queue_last_graphics_command_without_cpu_vertices) {
    if (!ready()) return;
    for (const std::string name:{"indirect_queue","empty_queue","zero_count_queue"}) {
        const auto s=play("12:"+name,"--frames 220 --debug");
        std::printf("    %s: %d pairs checked, %d late flats, %d mismatches, max depth error %g\n",
                    name.c_str(),s.pairs,s.late_flat,s.torn,s.depth_error);
        CHECK_MSG(!s.flat && !s.late_flat && s.same_color && s.depth_error==0 && s.pairs>=12 &&
                  s.stats.failed==0 && said(s,"selected across queues (saved)") &&
                  said(s,"validated") && said(s,"mismatches 0"),"%.1000s",s.diary.c_str());
        CHECK(said(s,name=="empty_queue"?"empty direct draw ignored":"GPU vertex count"));
    }
}

namespace {
struct PoolSeen {
    unsigned pictures=0,stereo=0,torn=0,sent=0;
    double first=-1,share=0;    // ms to the first relief, then its share
    unsigned measures=0;        // pictures before it
    DepthRecipe learned;        // what the sensor would keep for the next play
    std::string diary;
};
PoolSeen play_pool(const std::string& trick,int frames,const char* debug=" --debug",
                   const DepthRecipe& known={}) {
    PoolSeen seen;
    GameRun game("12:"+trick,"--frames "+std::to_string(frames)+debug);
    Gpu engine=new_gpu();
    BridgeConsumer bridge;
    RouteLog routes;
    RecipeChannel recipes;
    std::string err;
    uint64_t from=0;
    unsigned after=0,opened=0;
    while (game.running()) {
        if (bridge.connected() && !bridge.producer_alive()) break;
        if (!bridge.connected() && !bridge.connect(engine.device.Get(),bridge_here().c_str(),err)) { Sleep(5); continue; }
        if (routes.attach(bridge.producer_id()))
            routes.drain(bridge.engine_generation(),[&](const RouteEvent& e) {
                if (!std::strncmp(e.action,"lineage-",8) && ++opened<=4) std::printf("    %s\n",e.report().c_str());
            });
        if (recipes.attach(bridge.producer_id())) {
            if (known.valid() && !from) recipes.offer(known,bridge.engine_generation());
            if (const auto r=recipes.reported(bridge.engine_generation()); r.valid()) seen.learned=r;
        }
        if (seen.diary.empty()) bridge.read_diary(seen.diary);
        BridgeFrame frame;
        if (!bridge.acquire(engine.ctx.Get(),frame,100)) { Sleep(1); continue; }
        const auto now=GetTickCount64();
        if (!from) from=now;
        if (++seen.pictures==300) bridge.ask_diary();
        if (!frame.info.flat) {
            ++seen.stereo;
            if (seen.first<0) { seen.first=double(now-from); seen.measures=seen.pictures; }
            seen.torn+=!marker_matches(engine,frame,bytes_of(engine,frame.depth.Get()));
        }
        after+=seen.first>=0;
    }
    bridge.disconnect();
    CHECK(game.wait()==0);
    if (after) seen.share=double(seen.stereo)/after;
    std::printf("    %s: %u pictures, %u with relief, first after %.0f ms, then %.1f%%, %u mismatches\n",
                trick.c_str(),seen.pictures,seen.stereo,seen.first,seen.share*100,seen.torn);
    return seen;
}
} // namespace

TEST(addon12_pool_of_depths_keeps_relief) {
    if (!ready()) return;
    const auto s=play_pool("pool",900);
    CHECK_MSG(s.first>=0 && s.first<3000 && s.share>=.7 && s.stereo>=100 && !s.torn,"%.2500s",s.diary.c_str());
}

// What one play learned helps the next, and a false memory changes nothing.
TEST(addon12_recipe_shortens_the_next_play) {
    if (!ready()) return;
    const auto a=play_pool("pool",1200);
    CHECK(a.first>=0);
    const auto& r=a.learned;
    std::printf("    learned: site %u, queues %u, format %u, %u samples, reversed %u, flipped %u, %u x %u\n",
                r.site,r.two_queues+1,r.format,r.samples,r.reversed,r.flipped,r.width_ratio,r.height_ratio);
    CHECK(r.valid() && r.two_queues==1 && !r.flipped);
    const auto b=play_pool("pool",900," --debug",r);
    CHECK_MSG(b.first>=0 && b.first<=a.first+150 && b.share>=.7 && !b.torn,"%.0f ms, then %.0f ms",a.first,b.first);
    auto wrong=r;
    wrong.format=20;
    wrong.reversed^=1;
    const auto c=play_pool("pool",900," --debug",wrong);
    CHECK_MSG(c.first>=0 && c.first<3000 && c.share>=.7 && !c.torn,"%.2500s",c.diary.c_str());
    // A depth that is not in its place stays refused, remembered or not.
    const auto d=play_pool("pool_wrong",900," --debug",r);
    CHECK(d.pictures>=300 && !d.stereo);
}

TEST(addon12_pool_with_shifted_depth_stays_flat) {
    if (!ready()) return;
    const auto s=play_pool("pool_wrong",900);
    CHECK_MSG(s.pictures>=300 && !s.stereo,"%.2500s",s.diary.c_str());
}

// Key C in a game that stays flat, with the real sensor.
TEST(addon12_flat_capture_receives_grids) {
    if (!ready()) return;
    GameRun game("12:pool_wrong","--frames 900");
    Gpu engine=new_gpu();
    BridgeConsumer bridge;
    FlatCapture capture;
    std::string err;
    const auto stem=here()/place()/"capture_flat";
    fs::remove_all(stem);
    unsigned pictures=0;
    std::optional<unsigned> grids;
    while (game.running() && !grids) {
        if (!bridge.connected() && !bridge.connect(engine.device.Get(),bridge_here().c_str(),err)) { Sleep(5); continue; }
        BridgeFrame frame;
        if (bridge.acquire(engine.ctx.Get(),frame,100) && ++pictures==60)
            CHECK(capture.start(bridge.producer_id(),bridge.engine_generation(),stem,double(GetTickCount64())));
        grids=capture.tick(double(GetTickCount64()));
    }
    std::printf("    %s\n",capture.report().c_str());
    CHECK(grids && *grids>=10 && capture.report().find("against (left")!=std::string::npos);
    bridge.disconnect();
}

// Key C in relief, with the real sensor: the depth it chose and the one it refused.
TEST(addon12_relief_capture_receives_every_depth) {
    if (!ready()) return;
    GameRun game("12:decoy","--frames 900");
    Gpu engine=new_gpu();
    BridgeConsumer bridge;
    FlatCapture capture;
    std::string err;
    const auto stem=here()/place()/"capture_relief";
    fs::remove_all(stem);
    unsigned relief=0;
    std::optional<unsigned> grids;
    while (game.running() && !grids) {
        if (!bridge.connected() && !bridge.connect(engine.device.Get(),bridge_here().c_str(),err)) { Sleep(5); continue; }
        BridgeFrame frame;
        if (bridge.acquire(engine.ctx.Get(),frame,100) && !frame.info.flat && ++relief==30)
            CHECK(capture.start(bridge.producer_id(),bridge.engine_generation(),stem,double(GetTickCount64()),{},
                                "Relief capture"));
        grids=capture.tick(double(GetTickCount64()));
    }
    const auto& text=capture.report();
    std::map<std::string,int> depths;
    for (size_t at=text.find("\n  R");at!=text.npos;at=text.find("\n  R",at+1)) {
        const auto line=text.substr(at+3,text.find('\n',at+1)-at-3);
        std::printf("    %s\n",line.c_str());
        ++depths[line.substr(0,line.find(' '))];
    }
    CHECK_MSG(relief>=30 && grids && *grids>=4 && depths.size()>=2 && text.starts_with("Relief capture: "),
              "%u pictures in relief, %zu depths: %.300s",relief,depths.size(),text.c_str());
    bridge.disconnect();
}

TEST(addon12_pool_hdr_keeps_relief) {
    if (!ready()) return;
    const auto s=play_pool("pool_hdr",900,"");
    CHECK_MSG(s.first>=0 && s.first<3000 && s.share>=.7 && s.stereo>=100 && !s.torn,"%.2500s",s.diary.c_str());
}

TEST(addon12_depth_queue_lifecycle_same_texture_loses_its_route) {
    if (!ready()) return;
    GameRun game("12:lifecycle_queue","--frames 265 --debug");
    RouteLog route_log;
    std::vector<RouteEvent> transitions;
    ProbeChannel probes;
    bool attached=false;
    unsigned compared=0;
    auto scratch=std::make_unique<ProbeGrid>();
    Gpu engine=new_gpu();
    BridgeConsumer bridge;
    DepthLifecycleLog life;
    ContinuityLog passive;
    CornerLog corners;
    unsigned inspected=0;
    GeometryLog scores;
    unsigned matched=0,usable=0;
    std::map<uint64_t,GeometrySample> votes;
    DepthHistory history;
    std::string err,log;
    const auto write=[&](const std::string& line){
        log+=line+"\n";
        if (line.starts_with("loss ") || line.starts_with("recovery ") ||
            (line.find("mixed depth submissions")!=line.npos && log.find("mixed depth submissions")==log.rfind("mixed depth submissions")))
            std::printf("    Depth lifecycle: %s\n",line.c_str());
    };
    uint64_t before=0,during=0,after=0;
    for (int i=0;i<2000 && game.running();++i,Sleep(5)) {
        if (!bridge.connected()) { bridge.connect(engine.device.Get(),bridge_here().c_str(),err); continue; }
        if (!life.attach(bridge.producer_id())) continue;
        if(route_log.attach(bridge.producer_id())) {
            CHECK(!route_log.drain(bridge.engine_generation(),[&](const RouteEvent& e) {
                transitions.push_back(e);
            }));
        }
        if(!attached) attached=probes.attach(bridge.producer_id(),bridge.engine_generation());
        if (passive.attach(bridge.producer_id()) && scores.attach(bridge.producer_id()) &&
            corners.attach(bridge.producer_id())) {
            std::vector<ProbeTag> tags;
            CHECK(!probes.drain(*scratch,[&](const ProbeGrid& g){
                CHECK(g.tag.valid() && g.tag.generation==bridge.engine_generation());
                const auto c=compare_grid(g);
                CHECK(c.matches(g.tag));
                if(!compared) std::printf("    %s\n",grid_report(g.tag,c).c_str());
                tags.push_back(g.tag);
                ++compared;
            },[]{}));
            std::vector<CornerSample> cells;
            CHECK(!corners.drain(bridge.engine_generation(),[&](const CornerSample& c) {
                cells.push_back(c);
            }));
            // The producer publishes the real vote before the passive row.
            std::vector<ContinuitySample> rows;
            const auto misses=passive.drain(bridge.engine_generation(),[&](const ContinuitySample& s) {
                rows.push_back(s);
            });
            const auto gaps=scores.drain(bridge.engine_generation(),[&](const GeometrySample& s) {
                votes[s.picture]=s;
            });
            CHECK(!misses && !gaps);
            for(const auto& t:tags) {
                const auto& g=votes[t.picture];
                CHECK(t.token==g.token && t.tick==g.tick && t.generation==g.generation);
                CHECK(t.edges==uint32_t(g.edges) && t.upright==g.upright && t.flipped==g.flipped);
                CHECK(t.state==uint32_t(g.state) && t.evidence==uint32_t(g.evidence));
                CHECK(t.dw==g.width && t.dh==g.height && t.site==uint32_t(g.site));
            }
            for (const auto& c:cells) {
                const auto& g=votes[c.picture];
                CHECK(c.tick==g.tick && c.token==g.token && c.resource && c.generation==g.generation);
                CHECK(!c.alpha && c.fixed+c.follow<=c.changed && c.matched<=c.edges);
                if (!inspected) std::printf("    %s\n",c.report().c_str());
                ++inspected;
            }
            for (const auto& s:rows) {
                const auto& g=votes[s.picture];
                CHECK(s.token==g.token && s.tick==g.tick && s.picture==g.picture);
                CHECK(s.live==(g.state==GeometryState::Validated || g.state==GeometryState::Uncertain));
                CHECK(!(s.live && s.extra) && (!s.strict || (s.extra && s.direct)));
                if (!matched) std::printf("    %s\n",s.report().c_str());
                ++matched;
                usable+=s.check!=ContinuityCheck::Unavailable;
            }
        }
        BridgeFrame frame;
        if (!bridge.acquire(engine.ctx.Get(),frame,100)) continue;
        const auto lost=life.drain(bridge.engine_generation(),[&](const DepthFrame& f) {
            history.record(f);
            if (!f.count) return;
            const auto& b=f.surfaces[0];
            if (f.delivery==DepthDelivery::Depth && !during) before=b.id;
            if (before && f.delivery==DepthDelivery::Flat && b.mixed) during=b.id;
            if (during && f.delivery==DepthDelivery::Depth) after=b.id;
        });
        CHECK(!lost);
        history.shown(frame.info.frame_id,GetTickCount64(),!frame.info.flat,write);
        if (after && log.find("recovery")!=log.npos) break;
    }
    history.finish(write);
    std::printf("    passive rows %u, with current signals %u\n",matched,usable);
    CHECK(matched && usable && inspected && compared);
    uint64_t old_token=0,new_token=0;
    unsigned observations=0;
    for(const auto& e:transitions) {
        if(e.decision>=0 && e.probe) {
            CHECK(e.submitted>=0 && e.decision>=e.submitted && e.picture>=e.probe);
            CHECK(e.token && e.generation);
            ++observations;
        }
        std::printf("    %s\n",e.report().c_str());
        if(e.resource!=before) continue;
        if(!std::strcmp(e.detail,"mixed depth submissions") && e.proof_picture && e.proof_stamp)
            old_token=e.token;
        if(old_token && !std::strcmp(e.action,"first-verified") && e.proof_picture && e.proof_stamp)
            new_token=e.token;
    }
    CHECK(observations>0);
    CHECK(old_token && new_token && old_token!=new_token);
    bridge.disconnect();
    CHECK(game.wait()==0);
    std::printf("    depth lifetime before/during/after %llu/%llu/%llu\n",before,during,after);
    CHECK_MSG(before && before==during && after==before && log.find("mixed depth submissions")!=log.npos &&
              log.find("loss 1 shown")!=log.npos && log.find("recovery 1 shown")!=log.npos,
              "%.3500s",log.c_str());
}


// Dedicated offscreen DXGI chain. Real Present, no mode switch or window.
static void receipt_to_packed_present(bool bubbles,bool surfaces=false) {
    if (!ready()) return;
    auto gpu=new_gpu();
    ShaderLibrary shaders;
    ReliefRenderer renderer(gpu.device.Get(),shaders);
    if(bubbles) renderer.prepare_bubbles();
    Packer packer(gpu.device.Get(),shaders);
    ComPtr<IDXGIFactory2> factory;
    check(CreateDXGIFactory2(0,IID_PPV_ARGS(&factory)),"factory");
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width=1920;desc.Height=2205;desc.BufferCount=2;
    desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count=1;
    desc.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.SwapEffect=DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    desc.Scaling=DXGI_SCALING_STRETCH;
    desc.AlphaMode=DXGI_ALPHA_MODE_IGNORE;
    ComPtr<IDXGISwapChain1> chain;
    check(factory->CreateSwapChainForComposition(gpu.device.Get(),&desc,nullptr,&chain),"composition");
    D3D11_RENDER_TARGET_VIEW_DESC view{};
    view.Format=DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    view.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2D;
    GameRun game("12:gap_queue","--frames 480 --debug");
    auto memory=surfaces?std::make_unique<SurfaceReader>():nullptr;
    unsigned packets=0;
    BridgeConsumer bridge;
    std::string err;
    unsigned presented=0,stereo=0,checked=0,relapses=0,post_gap=0;
    uint64_t previous=0,skipped=0;
    LARGE_INTEGER hz{},last_draw{};
    QueryPerformanceFrequency(&hz);
    std::vector<double> ages;
    const auto deadline=GetTickCount64()+30000;
    // gap_queue starts varying writer submissions and removing saved
    // copies after picture 90. Cross several such events before stopping.
    while(game.running() && (stereo<24 || previous<140) && GetTickCount64()<deadline) {
        if(!bridge.connected() && !bridge.connect(gpu.device.Get(),bridge_here().c_str(),err)){Sleep(5);continue;}
        if(memory) {
            bridge.regional_depth(true);
            memory->attach(bridge.producer_id(),bridge.engine_generation());
        }
        BridgeFrame frame;
        // Before the first bridge texture exists, acquire returns immediately.
        if(!bridge.acquire(gpu.ctx.Get(),frame,100)){Sleep(3);continue;}
        CHECK(frame.info.frame_id>previous);
        if(previous && frame.info.frame_id>previous)
            skipped+=frame.info.frame_id-previous-1;
        previous=frame.info.frame_id;
        const bool flat=frame.info.flat;
        if(stereo && flat)++relapses;
        if(!flat) {
            CHECK(marker_matches(gpu,frame,bytes_of(gpu,frame.depth.Get())));
            ++stereo;
            if(previous>100)++post_gap;
        }
        ReliefSettings rs;rs.follow=true;rs.bubbles=bubbles;
        if(memory) {
            rs.regional=true;
            rs.excluded_region=frame.info.excluded_region;
            rs.surfaces=memory->find(frame.info.frame_id);
            if(rs.surfaces) {
                CHECK(rs.surfaces->tag.generation==bridge.engine_generation() &&
                      rs.surfaces->tag.picture==frame.info.frame_id);
                ++packets;
            }
        }
        const DepthLayout layout(frame.info.reversed_depth,frame.info.own_from,frame.info.own_to);
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        const float ms=last_draw.QuadPart?float(1000.*(now.QuadPart-last_draw.QuadPart)/hz.QuadPart):0.f;
        last_draw=now;
        renderer.render(gpu.ctx.Get(),frame.color.Get(),flat?nullptr:frame.depth.Get(),layout,rs,ms,nullptr,
                        {frame.info.frame_id,1000.*frame.info.qpc/hz.QuadPart,1,true});
        if(bubbles) CHECK((renderer.bubble_tracks()!=nullptr)==!flat);
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11RenderTargetView> target;
        check(chain->GetBuffer(0,IID_PPV_ARGS(&texture)),"packed back buffer");
        check(gpu.device->CreateRenderTargetView(texture.Get(),&view,&target),"packed RTV");
        packer.render(gpu.ctx.Get(),target.Get(),Signal::Fp1080,renderer.eye_linear(0),renderer.eye_linear(1));
        if(!presented || (!flat && (stereo==1 || stereo%6==0))){
            const auto pixels=read_back(gpu.device.Get(),gpu.ctx.Get(),texture.Get());
            constexpr size_t row=1920*4;
            CHECK(pixels.size()==row*2205);
            CHECK((std::memcmp(pixels.data(),pixels.data()+1125*row,1080*row)==0)==flat);
            bool gap=true;
            for(size_t p=1080*row;p<1125*row;p+=4)gap&=(pixels[p]|pixels[p+1]|pixels[p+2])==0;
            CHECK(gap);
            ++checked;
        }
        const HRESULT hr=chain->Present(0,0);
        CHECK(hr==S_OK);
        if(hr==S_OK)++presented;
        QueryPerformanceCounter(&now);
        ages.push_back(1000.*(now.QuadPart-frame.info.qpc)/hz.QuadPart);
    }
    const auto stats=bridge.take_stats();
    std::printf("    ReShade to DXGI: %u presents, %u stereo markers, %u packed readbacks, %u capture failures\n",
                presented,stereo,checked,stats.failed);
    CHECK(previous>=140 && stereo>=24 && presented>=24 && post_gap && checked>=5 && !stats.failed);
    if(memory) {
        std::printf("    current surface packets %u of %u presents\n",packets,presented);
        CHECK(packets>0);
    }
    std::sort(ages.begin(),ages.end());
    if(!ages.empty())std::printf("    DXGI sample: last %llu, skipped %llu, flat after stereo %u, "
        "stereo after 100 %u, CPU age including readbacks p50 %.2f ms p95 %.2f ms\n",
        previous,skipped,relapses,post_gap,ages[ages.size()/2],ages[ages.size()*95/100]);
}

TEST(addon12_continuity_receipt_to_packed_present) { receipt_to_packed_present(false); }
TEST(addon12_bubble_receipt_to_packed_present) { receipt_to_packed_present(true); }
TEST(addon12_landmarks_to_packed_present) { receipt_to_packed_present(true,true); }

// The picture goes dark while the player walks on: the survey has nothing left to vote
// with. What was proven before carries each new original, always with its own depth.
TEST(addon12_depth_queue_walk_into_the_dark) {
    if (!ready()) return;
    GameRun game("12:dark_queue","--frames 520 --debug");
    Gpu engine=new_gpu();
    BridgeConsumer bridge;
    RouteLog routes;
    std::string err,last;
    unsigned carried=0,lit=0,dark=0,flat=0,run=0,longest=0;
    for (int i=0;i<4000 && game.running();++i) {
        if (!bridge.connected()) { bridge.connect(engine.device.Get(),bridge_here().c_str(),err); Sleep(5); continue; }
        bridge.regional_depth(true);
        if (routes.attach(bridge.producer_id()))
            routes.drain(bridge.engine_generation(),[&](const RouteEvent& e) {
                if (std::strcmp(e.action,"belief")) return;
                carried+=std::strstr(e.detail,"carried")!=nullptr;
                last=e.detail;
            });
        BridgeFrame frame;
        if (!bridge.acquire(engine.ctx.Get(),frame,50)) { Sleep(2); continue; }
        if (!frame.info.flat) CHECK(marker_matches(engine,frame,bytes_of(engine,frame.depth.Get())));
        if (frame.info.frame_id<150) { lit+=!frame.info.flat; continue; }
        if (frame.info.frame_id<190) continue;
        (frame.info.flat ? flat : dark)++;
        run=frame.info.flat ? run+1 : 0;
        longest=(std::max)(longest,run);
    }
    std::printf("    lit %u, in the dark %u in relief and %u flat (longest %u), %u carried, last %s\n",
                lit,dark,flat,longest,carried,last.c_str());
    CHECK(lit && carried && dark>8*flat);
}

// The same walk, and every now and then two originals come without any depth. In the dark
// the survey has no means to start again. The relief has to come back with the depth.
TEST(addon12_depth_queue_comes_back_after_a_gap_in_the_dark) {
    if (!ready()) return;
    GameRun game("12:lost_queue","--frames 520 --debug");
    Gpu engine=new_gpu();
    BridgeConsumer bridge;
    RouteLog routes;
    std::string err,story;
    unsigned lit=0,before=0,after[5]{},flat[5]{};
    for (int i=0;i<4000 && game.running();++i) {
        if (!bridge.connected()) { bridge.connect(engine.device.Get(),bridge_here().c_str(),err); Sleep(5); continue; }
        bridge.regional_depth(true);
        if (routes.attach(bridge.producer_id()))
            routes.drain(bridge.engine_generation(),[&](const RouteEvent& e) {
                if (std::strcmp(e.action,"pair-output")) story+=std::string("      ")+e.action+" "+e.detail+"\n";
            });
        BridgeFrame frame;
        if (!bridge.acquire(engine.ctx.Get(),frame,50)) { Sleep(2); continue; }
        if (!frame.info.flat) CHECK(marker_matches(engine,frame,bytes_of(engine,frame.depth.Get())));
        const auto id=frame.info.frame_id;
        if (id<150) { lit+=!frame.info.flat; continue; }
        if (id<190) continue;
        if (id<240) { before+=!frame.info.flat; continue; }
        const auto k=(std::min)(uint64_t(4),uint64_t(id-240)/60);
        (frame.info.flat ? flat : after)[k]++;
    }
    std::printf("    lit %u, dark before the first gap %u\n",lit,before);
    unsigned relief=0,lost=0;
    for (int k=0;k<5;++k) {
        std::printf("    after gap %d: %u in relief, %u flat\n",k+1,after[k],flat[k]);
        relief+=after[k], lost+=flat[k];
    }
    if (std::getenv("SJ3D_STORY")) std::printf("%s",story.c_str());
    CHECK(lit && before && relief>6*lost);
}

TEST(addon12_relay_current_colour_while_queue_unconfirmed) {
    if (!ready()) return;
    Gpu engine=new_gpu();
    ShaderLibrary shaders;
    ReliefRenderer renderer(engine.device.Get(),shaders);
    AdaptiveRelief inertia(engine.device.Get(),shaders);
    LARGE_INTEGER hz{};
    QueryPerformanceFrequency(&hz);
    GameRun game("12:gap_queue","--frames 320 --debug",Runtime::Compatibility);
    BridgeConsumer bridge;
    std::string err;
    int pairs=0,relayed=0,stereo=0,offset=-1;
    uint64_t previous=0;
    const auto deadline=GetTickCount64()+30000;
    while (game.running() && GetTickCount64()<deadline) {
        if (!bridge.connected() && !bridge.connect(engine.device.Get(),bridge_here().c_str(),err)) {
            Sleep(5); continue;
        }
        bridge.inertia(true);
        BridgeFrame frame;
        if (!bridge.acquire(engine.ctx.Get(),frame,100)) { Sleep(2); continue; }
        const auto id=frame.info.frame_id;
        CHECK(id>previous);
        previous=id;
        const auto ms=1000.*frame.info.qpc/hz.QuadPart;
        const bool real=!frame.info.flat;
        inertia.begin(id,ms,real,unsigned(frame.info.color_space),3,16,frame.width,frame.height,
                      frame.color.Get(),AdaptiveRelief::Hud::None,frame.info.relayed);
        ReliefSettings settings;
        if (!real) settings.relief=0;
        renderer.render(engine.ctx.Get(),frame.color.Get(),real?frame.depth.Get():nullptr,
                        DepthLayout(frame.info.reversed_depth),settings,16,nullptr,
                        {id,ms,0,true},nullptr,&inertia);
        if (frame.info.flat && !frame.info.relayed) continue;
        const int n=colour_marker(engine,frame);
        // The game embeds its frame counter modulo 200 in the corner.
        // Calibrate its offset on a verified pair, then check every relay.
        if (!frame.info.flat) {
            CHECK(!frame.info.relayed && marker_matches(engine,frame,bytes_of(engine,frame.depth.Get())));
            if (offset<0) offset=(n+200-int(id%200))%200;
            ++pairs;
        } else {
            CHECK(!frame.depth && !frame.info.excluded_region && !frame.info.double_exclusion);
            if (offset>=0 && id>=90) {
                ++relayed;
                if (bytes_of(engine,renderer.eye(0).srv.Get())!=bytes_of(engine,renderer.eye(1).srv.Get()))
                    ++stereo;
            }
        }
        if (offset>=0) CHECK(n==(int(id%200)+offset)%200);
        if (id>210 && relayed>=3 && pairs>=30 && stereo>=2) break;
    }
    const auto stats=bridge.take_stats();
    bridge.disconnect();
    CHECK(game.wait()==0 && pairs>=12 && relayed>=2 && stereo>=2 && stats.failed==0);
    std::printf("    gap_queue 6.9: %d pairs, %d current colour relays after warmup, %d stereo, %llu failures\n",
                pairs,relayed,stereo,static_cast<unsigned long long>(stats.failed));
    std::puts(inertia.report(engine.ctx.Get()).c_str());
}

TEST(addon12_depth_queue_gaps_never_mix_old_depth_with_new_colour) {
    if (!ready()) return;
    const auto s=play("12:gap_queue","--frames 320 --debug");
    CHECK_MSG(!s.flat && s.same_color && s.depth_error==0 && s.pairs>=12 &&
              s.stats.failed==0 && said(s,"stereo continuity:") && !said(s,"stereo continuity: 0 missed") &&
              !said(s,", 0 private rechecks") && said(s,"0 GPU mismatches"),"%.1200s",s.diary.c_str());
    std::printf("    gap_queue: %d pairs checked, %d mismatches, max depth error %g\n",
                s.pairs,s.torn,s.depth_error);
}

TEST(addon12_depth_queue_stamped_scene_before_small_tail) {
    if (!ready()) return;
    for (Runtime mode:{Runtime::Standard,Runtime::Compatibility}) {
        const auto s=play("12:tail_queue","--frames 320 --debug",mode);
        std::printf("    stamped scene %s: %d pairs checked, %d mismatches, max depth error %g\n",
                    mode==Runtime::Standard?"6.8":"6.9",s.pairs,s.torn,s.depth_error);
        CHECK_MSG(!s.flat && s.same_color && s.depth_error==0 && s.pairs>=12 && s.torn==0 &&
                  !s.stats.failed && said(s,"selected across queues (scene pass)") &&
                  said(s,"stamped scene pass: ") && !said(s,"stamped scene pass: 0 candidates") &&
                  said(s,"0 GPU mismatches"),"%.1600s",s.diary.c_str());
    }
}

TEST(addon12_depth_queue_alias_after_last_write) {
    if (!ready()) return;
    const auto saved=play("12:alias_queue","--frames 300 --debug");
    CHECK_MSG(!saved.flat && saved.same_color && saved.depth_error==0 && saved.pairs>=12 &&
              saved.stats.failed==0 && said(saved,"selected across queues (saved)") &&
              said(saved,"validated") && said(saved,"private GPU join") && said(saved," -> BACK"),
              "%.1000s",saved.diary.c_str());
    std::printf("    alias_queue: %d pairs checked, %d mismatches, max depth error %g\n",
                saved.pairs,saved.torn,saved.depth_error);
    const auto partial=play("12:partial_queue","--frames 150 --debug");
    CHECK(partial.same_color && partial.flat && !partial.pairs && partial.stats.failed==0);
    CHECK_MSG(said(partial,"partial clear") && !said(partial,"private GPU join"),
              "%.800s",partial.diary.c_str());
}

TEST(addon12_depth_queue_early_copies_require_both_depth_and_stencil) {
    if (!ready()) return;
    for (const bool complete:{false,true}) {
        const auto s=play(complete?"12:early_queue":"12:early_partial_queue","--frames 360 --debug");
        std::printf("    %s: %d pairs, torn %d, depth error %g, late flat %d\n",
            complete?"both planes":"stencil only",s.pairs,s.torn,s.depth_error,s.late_flat);
        CHECK(s.two_lifetimes && s.trace_early==complete);
        CHECK_MSG(s.early_score==complete && s.scored_before_diary && s.validated_score && s.same_color && s.depth_error==0 &&
            !s.flat && s.pairs>=12 && !s.torn && !s.late_flat && !s.stats.failed &&
            said(s,"0 GPU mismatches") && (complete ?
                (s.second_score && said(s,"early capture:") && said(s,"cross-queue candidates 2")) :
                (!s.second_score && !said(s,"early capture:") && said(s,"unconfirmed submission"))),
            "%.1800s",s.diary.c_str());
    }
}

TEST(addon12_depth_queue_competing_buffers_choose_geometry) {
    if (!ready()) return;
    for (const std::string name:{"multi_queue","multi_stamp_queue","missing_stamp_queue"}) {
        const auto s=play("12:"+name,"--frames 360 --debug");
        std::printf("    %s: %d pairs, torn %d, depth error %g, late flat %d\n",
            name.c_str(),s.pairs,s.torn,s.depth_error,s.late_flat);
        const auto rival=s.first_score==s.validated_score ? s.second_score : s.first_score;
        std::printf("    automatic geometry: validated #%llu, rival #%llu, before diary %d\n",
            static_cast<unsigned long long>(s.validated_score),static_cast<unsigned long long>(rival),
            int(s.scored_before_diary));
        CHECK(s.two_lifetimes && s.measured && s.neighbours);
        if (name=="missing_stamp_queue") CHECK(s.refusal);
        if (name=="multi_stamp_queue") CHECK(s.dated_copy);
        CHECK(s.scored_before_diary && s.validated_score);
        if (name!="missing_stamp_queue") {
            CHECK(s.first_score && s.second_score && rival && rival!=s.validated_score);
            CHECK(s.first_score==s.validated_score || s.second_score==s.validated_score);
        }
        CHECK_MSG(!s.flat && s.same_color && s.depth_error==0 && s.pairs>=12 && s.torn==0 && s.late_flat==0 &&
            s.stats.failed==0 && said(s,"validated") &&
            (name=="missing_stamp_queue" ? said(s,"unconfirmed submission") : said(s,"cross-queue candidates 2")) &&
            said(s,"0 GPU mismatches") && (name!="multi_stamp_queue" ||
                (said(s,"GPU stamp ") && said(s,"stereo continuity:") && !said(s,"stereo continuity: 0 missed"))),
            "%.1600s",s.diary.c_str());
    }
}

TEST(addon12_depth_queue_and_texture_exclusions) {
    if (!ready()) return;
    for (const std::string name:{"one_queue","other_queue","worker_queue","mixed_queue","two_mips"}) {
        const bool paired=name=="other_queue" || name=="worker_queue";
        const auto seen=play("12:"+name,paired?"--frames 300 --debug":"--frames 110 --debug");
        CHECK(seen.same_color && seen.stats.failed==0 && said(seen,"state 0xC0"));
        const auto log=contents(here()/place()/"ReShade.log");
        if (name=="one_queue" || paired) {
            CHECK(!seen.flat && seen.depth_error==0 && seen.pairs>=12);
            if (paired) {
                CHECK_MSG(said(seen,"selected across queues") && said(seen,"validated") &&
                          said(seen,"private GPU join"),"%.1200s",seen.diary.c_str());
                CHECK(!said(seen,"provisional"));
                if (name=="other_queue") CHECK(said(seen," -> BACK"));
                CHECK(log.find("depth geometry validated at across queues")!=std::string::npos);
                std::printf("    %s: %d pairs checked, %d mismatches, max depth error %g\n",
                            name.c_str(),seen.pairs,seen.torn,seen.depth_error);
            }
            CHECK(log.find("depth skipped:")==std::string::npos);
            continue;
        }
        const bool other=name=="mixed_queue";
        if (other) CHECK(said(seen,"mixed depth submissions"));
        const char* cause=other?"depth skipped: other-queue":"depth skipped: mips";
        CHECK(seen.flat && said(seen,"0 candidates, 0 uncertain, 1 skipped, selected flat"));
        CHECK(said(seen,"depth status: INACCESSIBLE"));
        CHECK_MSG(said(seen,cause),"%s",seen.diary.c_str());
        CHECK(said(seen,other?"writer vs present different":"writer vs present same"));
        CHECK(said(seen,other?"mips 1":"mips 2"));
        const auto first=log.find(cause);
        CHECK(first!=std::string::npos && log.find(cause,first+1)==std::string::npos);
    }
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
// Unreal, in HDR, told to draw its own two views (Valor Mortis, 21 December 2026): its
// interface lies across both. The picture goes as it was before the interface, the
// interface beside it, whole.
TEST(addon12_two_views_with_their_interface_apart) {
    if (!ready()) return;
    const Seen seen = play("12:unreal", "--frames 400 --debug -emulatestereo");
    CHECK_MSG(seen.over && seen.same_over, "%s", seen.diary.c_str());
    CHECK(seen.color_is_clean && !seen.same_color && seen.flat && !seen.layer && !seen.clean);
    CHECK_MSG(said(seen, "laid over the picture kept before it"), "%s", seen.diary.c_str());
    CHECK_MSG(seen.stats.apart > seen.stats.sent / 2, "%u of %u", seen.stats.apart,
              seen.stats.sent);
}
// S.T.A.L.K.E.R. 2, 23 December 2026: it reads its own settings after its start and leaves
// the window it was given for a smaller one. It is asked again, by its own function, once.
TEST(addon12_two_views_keep_the_window_they_were_started_in) {
    if (!ready()) return;
    const std::string line = "--frames 500 --debug -emulatestereo -windowed -ResX=640 -ResY=360 -ForceRes";
    CHECK_MSG(play("12:own_window", line).exit_code == 0, "it is not back in its window");
}
// The other ways a game may end such a frame: its whole copies asked as copies of a
// region, with no box or with one that is all of the picture; the layer laid on the
// shown picture itself; the picture kept once more after the layer was laid.
TEST(addon12_two_views_with_their_interface_apart_in_other_ways) {
    if (!ready()) return;
    for (const char* trick : {"12:unreal_region", "12:unreal_boxed", "12:unreal_direct",
                              "12:unreal_twice"}) {
        const Seen seen = play(trick, "--frames 400 --debug -emulatestereo");
        CHECK_MSG(seen.over && seen.same_over, "%s: %s", trick, seen.diary.c_str());
        CHECK_MSG(seen.color_is_clean && !seen.same_color && seen.flat && !seen.layer &&
                  !seen.clean, "%s", trick);
        CHECK_MSG(said(seen, "two views: interface apart, over the picture kept before it"),
                  "%s: %s", trick, seen.diary.c_str());
        CHECK_MSG(seen.stats.apart > seen.stats.sent / 2, "%s: %u of %u", trick,
                  seen.stats.apart, seen.stats.sent);
    }
}
// A menu that blurs what is behind it (S.T.A.L.K.E.R. 2, 23 December 2026): one draw onto
// both the picture and the layer, in the middle of the menu. It was taken for a picture put
// there, and the menu went half in each eye. What is blurred goes with the picture.
TEST(addon12_two_views_with_a_menu_that_blurs_what_is_behind_it) {
    if (!ready()) return;
    for (Runtime mode : {Runtime::Standard, Runtime::Compatibility}) {
        const Seen seen = play("12:unreal_veil", "--frames 400 --debug -emulatestereo", mode);
        CHECK_MSG(seen.over && seen.same_over && seen.color_is_clean && !seen.same_color, "%s", seen.diary.c_str());
        CHECK_MSG(seen.stats.apart > seen.stats.sent / 2, "%u of %u", seen.stats.apart, seen.stats.sent);
    }
}
// The weapon in the player's hand (Guns of Eschaton, 22 December 2026: with the eyes as far
// apart as the scene's it does not fuse). It alone is drawn with its eyes closer together,
// exactly as the game would have drawn it; the rest does not move. The game compares.
TEST(addon12_two_views_bring_the_weapon_together) {
    if (!ready()) return;
    for (Runtime mode : {Runtime::Standard, Runtime::Compatibility}) {
        const Seen seen = play("12:unreal_weapon", "--frames 400 --debug -emulatestereo", mode, false, 150);
        CHECK(seen.exit_code == 0 && seen.same_color && !seen.flat);
        CHECK_MSG(said(seen, "held by the player: 2 meshes, drawn with the eyes 25 %") &&
                  said(seen, "goes with the player: 600 indices"), "%s", seen.diary.c_str());
    }
}
// S.T.A.L.K.E.R. 2, 23 December 2026: 4201 of its 4206 draws are written where only the card
// reads them, the weapon's too. Nothing of them is known here but which indices they take,
// and whether they take any. The weapon comes together all the same, and only the weapon.
TEST(addon12_two_views_bring_an_indirect_weapon_together) {
    if (!ready()) return;
    for (Runtime mode : {Runtime::Standard, Runtime::Compatibility}) {
        const Seen seen = play("12:unreal_weapon_indirect", "--frames 400 --debug -emulatestereo", mode, false, 150);
        CHECK_MSG(seen.exit_code == 0 && seen.same_color && !seen.flat, "%d: %s", int(seen.exit_code), seen.diary.c_str());
        CHECK_MSG(said(seen, "held by the player: 1 meshes, drawn with the eyes 25 %") &&
                  said(seen, "goes with the player: counted by the card"), "%s", seen.diary.c_str());
    }
}
// The gun itself, that same day: Nanite draws it, from a table both eyes share. Its pieces
// are moved aside for the one eye, then for the other, wherever that table is read, and back
// for the shadows; the box the player walks past stays. Nothing else the game has bound is
// lost. The arms, drawn as ever, come together beside it. Two pieces of the world in five,
// and one of the gun's two, go by another number than their place: in that game it was one in
// four, and hardly any look at the table was believed.
TEST(addon12_two_views_bring_a_nanite_weapon_together) {
    if (!ready()) return;
    for (Runtime mode : {Runtime::Standard, Runtime::Compatibility}) {
        const Seen seen = play("12:unreal_weapon_nanite", "--frames 400 --debug -emulatestereo", mode, false, 150);
        CHECK_MSG(seen.exit_code == 0 && seen.same_color && !seen.flat, "%d: %s", int(seen.exit_code), seen.diary.c_str());
        CHECK_MSG(said(seen, "held by the player: 2 meshes") && said(seen, "drawn by Nanite: 2 held by the player") &&
                  said(seen, "the table: found"), "%s", seen.diary.c_str());
        CHECK_MSG(said(seen, "HELD") && said(seen, ", by another number: "), "%s", seen.diary.c_str());
    }
}
// Where no piece is named back by what it belongs to, the table is not laid out as it is
// known: nothing in it is touched, whatever goes with the player.
TEST(addon12_two_views_leave_pieces_of_another_table) {
    if (!ready()) return;
    const Seen seen = play("12:unreal_weapon_nanite_foreign", "--frames 400 --debug -emulatestereo", Runtime::Standard, false, 150);
    CHECK_MSG(seen.exit_code == 0 && seen.same_color, "%d: %s", int(seen.exit_code), seen.diary.c_str());
    CHECK_MSG(said(seen, "drawn by Nanite: 0 held by the player, moved aside for each eye 0 times") &&
              said(seen, "held by the player: 2 meshes"), "%s", seen.diary.c_str());
}
// With "Async compute" the card finds them while it draws the other eye: nothing can be
// moved in between. They stay as they were, and the report says why.
TEST(addon12_two_views_leave_pieces_found_beside_the_drawing) {
    if (!ready()) return;
    const Seen seen = play("12:unreal_weapon_nanite_beside", "--frames 400 --debug -emulatestereo", Runtime::Standard, false, 150);
    CHECK_MSG(seen.exit_code == 0 && seen.same_color, "%d: %s", int(seen.exit_code), seen.diary.c_str());
    CHECK_MSG(said(seen, "BESIDE the drawing") && said(seen, "held by the player: 2 meshes"), "%s", seen.diary.c_str());
}
// Where the view cannot be read, nothing changes and the report says what was found.
TEST(addon12_two_views_leave_a_weapon_they_cannot_place) {
    if (!ready()) return;
    const Seen eyes = play("12:unreal_weapon_eyes", "--frames 400 --debug -emulatestereo", Runtime::Standard, false, 150);
    CHECK(eyes.exit_code == 0 && eyes.same_color);
    CHECK_MSG(said(eyes, "held by the player: 0 meshes") && said(eyes, "a view whose eye is not one of those placed") &&
              said(eyes, "to a metre"), "%s", eyes.diary.c_str());
    const Seen lens = play("12:unreal_weapon_lens", "--frames 400 --debug -emulatestereo", Runtime::Standard, false, 150);
    CHECK(lens.exit_code == 0 && lens.same_color);
    CHECK_MSG(said(lens, "held by the player: 0 meshes") && said(lens, "no constants of a view at a draw") &&
              said(lens, "bytes at"), "%s", lens.diary.c_str());
}
// Where a colour is born (Valor Mortis, 22 December 2026: neon in the right view alone):
// asked for, each step says what either eye held before it, and the picture is the same.
TEST(addon12_two_views_tell_where_an_eye_goes_wrong) {
    if (!ready()) return;
    const auto steps = [](const std::string& diary, const char* mark) {
        int count = 0;
        std::istringstream lines(diary);
        for (std::string line; std::getline(lines, line);)
            count += line.rfind("  step ", 0) == 0 && line.find(mark) != std::string::npos;
        return count;
    };
    for (Runtime mode : {Runtime::Standard, Runtime::Compatibility}) {
        const Seen wrong = play("12:unreal_neon", "--frames 400 --debug -emulatestereo", mode, true);
        CHECK_MSG(steps(wrong.diary, "<- right") > 0 && !steps(wrong.diary, "<- left"), "%s", wrong.diary.c_str());
        CHECK_MSG(said(wrong, "before what follows: #") && said(wrong, "once written: #"), "%s", wrong.diary.c_str());
        const Seen right = play("12:unreal", "--frames 400 --debug -emulatestereo", mode, true);
        CHECK_MSG(steps(right.diary, "step") > 3 && !steps(right.diary, "<-"), "%s", right.diary.c_str());
        CHECK(right.over && right.same_over && right.color_is_clean);
    }
    // A game that changes states in two halves: nothing is copied between them.
    const Seen split = play("12:unreal_split", "--frames 400 --debug -emulatestereo", Runtime::Compatibility, true);
    CHECK_MSG(said(split, "before what follows: #") && !said(split, "once written: #") && said(split, "in two halves"),
              "%s", split.diary.c_str());
    // Not asked for, nothing is copied.
    CHECK(!said(play("12:unreal_neon", "--frames 400 --debug -emulatestereo"), "step "));
}
// The same game drawing one view: nothing changes for it, its interface stays in.
TEST(addon12_one_view_keeps_its_interface_in) {
    if (!ready()) return;
    const Seen seen = play("12:unreal", "--frames 400 --debug");
    CHECK(seen.same_color && !seen.over && !seen.layer && !seen.clean && !seen.color_is_clean);
    CHECK_MSG(said(seen, "interface: left in the picture"), "%s", seen.diary.c_str());
    CHECK(!seen.stats.apart);
}
// Unreal without HDR, told to draw its own two views (Hellraiser, 21 and 22 December
// 2026): the interface is blended straight over both. The picture goes as the game shows
// it, and once more as its views made it, before the interface.
Seen sdr_goes_without_its_interface_too(const std::string& trick, Runtime mode) {
    const Seen seen = play(trick, "--frames 500 --debug -emulatestereo", mode);
    const char* const name = trick.c_str();
    std::printf("    %s: %d pictures, %d with the clean one; laid back, %d of 255 off at worst, "
                "%d places inked\n", name, seen.pictures, seen.with_clean, seen.laid_error,
                seen.inked);
    CHECK_MSG(seen.pictures >= 20 && seen.with_clean == seen.pictures, "%s: %s", name,
              seen.diary.c_str());
    CHECK_MSG(!seen.wrong_colour && !seen.wrong_clean && !seen.wrong_numbers,
              "%s: %d colours, %d clean ones, %d numbers wrong", name, seen.wrong_colour,
              seen.wrong_clean, seen.wrong_numbers);
    CHECK_MSG(seen.laid_error <= 1 && seen.inked > 5000, "%s", name);
    CHECK_MSG(seen.flat && !seen.over && !seen.layer, "%s", name);
    CHECK_MSG(said(seen, "two views: interface blended over its two views, which go without it too") &&
              said(seen, "interface: in the picture, which goes without it too"), "%s: %s", name,
              seen.diary.c_str());
    CHECK_MSG(seen.stats.apart > seen.stats.sent / 2 && !seen.stats.failed, "%s: %u of %u", name,
              seen.stats.apart, seen.stats.sent);
    return seen;
}
// Guns of Eschaton, 22 December 2026: both views are copied into the left half, the right
// one over the left one. Each goes where it belongs, whatever the order its lists were
// recorded in; and there is no more interface to be found than in the game that does well.
TEST(addon12_two_views_copied_to_the_left_are_put_right) {
    if (!ready()) return;
    const int inked = sdr_goes_without_its_interface_too("12:unreal_sdr", test_runtime()).inked;
    for (Runtime mode : {Runtime::Standard, Runtime::Compatibility}) {
        if (mode == Runtime::Compatibility && !fs::exists(SJ3D_RESHADE69)) {
            std::printf("    NOT DONE: ReShade 6.9.1 missing\n");
            continue;
        }
        for (const char* trick : {"12:unreal_sdr_left", "12:unreal_sdr_left_early", "12:unreal_sdr_left_back"}) {
            const Seen seen = sdr_goes_without_its_interface_too(trick, mode);
            CHECK_MSG(std::abs(seen.inked - inked) * 50 <= inked, "%s: %d inked, %d in the good one", trick,
                      seen.inked, inked);
            CHECK_MSG(said(seen, "each is put back in its half"), "%s: %s", trick, seen.diary.c_str());
        }
    }
    CHECK(!said(play("12:unreal_sdr", "--frames 500 --debug -emulatestereo"), "put back in its half"));
}
TEST(addon12_two_views_sdr_interface_over_them) {
    if (!ready()) return;
    for (Runtime mode : {Runtime::Standard, Runtime::Compatibility}) {
        if (mode == Runtime::Compatibility && !fs::exists(SJ3D_RESHADE69)) {
            std::printf("    NOT DONE: ReShade 6.9.1 missing\n");
            continue;
        }
        for (const char* trick : {"12:unreal_sdr", "12:unreal_sdr_back", "12:unreal_sdr_menu"})
            sdr_goes_without_its_interface_too(trick, mode);
    }
}
TEST(addon12_two_views_sdr_in_other_ways) {
    if (!ready()) return;
    for (const char* trick : {"12:unreal_sdr_early", "12:unreal_sdr_one", "12:unreal_sdr_typeless",
                              "12:unreal_sdr_resize", "12:unreal_sdr_again", "12:unreal_sdr_kept"})
        sdr_goes_without_its_interface_too(trick, test_runtime());
}
// Guns of Eschaton, 23 December 2026: the heads-up display was split between the eyes. The
// game puts its picture together on one queue and copies it onto the shown one on another.
// Once the card itself has shown which picture that copy is of, all goes as with one queue.
TEST(addon12_two_views_sdr_across_two_queues) {
    if (!ready()) return;
    for (Runtime mode : {Runtime::Standard, Runtime::Compatibility}) {
        if (mode == Runtime::Compatibility && !fs::exists(SJ3D_RESHADE69)) {
            std::printf("    NOT DONE: ReShade 6.9.1 missing\n");
            continue;
        }
        for (const char* trick : {"12:unreal_sdr_queue", "12:unreal_sdr_left_queue"}) {
            const Seen seen = sdr_goes_without_its_interface_too(trick, mode);
            CHECK_MSG(said(seen, "two queues: ") && said(seen, ", 0 against"), "%s: %s", trick, seen.diary.c_str());
        }
    }
}
// Views of an eye's exact size, in a window twice as large: the capture copies each again
// into what is left of its half, in the game's picture and in ours, before the interface.
// It then comes apart all over the window.
TEST(addon12_two_views_sdr_of_an_eyes_exact_size) {
    if (!ready()) return;
    for (Runtime mode : {Runtime::Standard, Runtime::Compatibility}) {
        if (mode == Runtime::Compatibility && !fs::exists(SJ3D_RESHADE69)) {
            std::printf("    NOT DONE: ReShade 6.9.1 missing\n");
            continue;
        }
        for (const char* trick : {"12:unreal_sdr_exact", "12:unreal_sdr_bars_exact", "12:unreal_sdr_back_exact",
                                  "12:unreal_sdr_left_exact", "12:unreal_sdr_left_queue_exact"}) {
            const Seen seen = sdr_goes_without_its_interface_too(trick, mode);
            CHECK_MSG(seen.inked > 25000, "%s: %d inked", trick, seen.inked);
            CHECK_MSG(seen.filled == views_size(320, 180), "%s: told %dx%d", trick, int(seen.filled >> 16),
                      int(seen.filled & 0xffff));
            CHECK_MSG(seen.copied == views_size(320, 180), "%s: copied %dx%d", trick, int(seen.copied >> 16),
                      int(seen.copied & 0xffff));
            CHECK_MSG(said(seen, "each view, 320x180, copied again"), "%s: %s", trick, seen.diary.c_str());
        }
    }
    const Seen whole = play("12:unreal_sdr", "--frames 500 --debug -emulatestereo");
    CHECK(!whole.filled && whole.copied == views_size(320, 360));
}
// Whenever ours cannot be the picture without its interface, none is sent, and the diary
// says why. The picture itself goes as before, with its depth when there is one.
TEST(addon12_two_views_sdr_in_doubt_keep_their_interface) {
    if (!ready()) return;
    const std::pair<const char*, const char*> doubts[] = {
        {"12:unreal_sdr_bare", "no interface was drawn over it"},
        {"12:unreal_sdr_covered", "something opaque was drawn over its views before any interface"},
        {"12:unreal_sdr_between", "no interface was drawn over it"},
        {"12:unreal_sdr_stale", "the views copied do not cover all of it"},
        {"12:unreal_sdr_each", "each view has an interface or an effect of its own"},
        {"12:unreal_sdr_smaller", "its views were not copied into it"},
        {"12:unreal_sdr_covered_exact", "something opaque was drawn over its views before any interface"},
        {"12:unreal_sdr_each_exact", "each view has an interface or an effect of its own"},
        {"12:unreal_sdr_ahead_queue", "the card has not shown that they are of this picture"}};
    for (const auto& [trick, why] : doubts) {
        const Seen seen = play(trick, "--frames 500 --debug -emulatestereo");
        CHECK_MSG(seen.pictures >= 20 && !seen.with_clean && !seen.over && !seen.layer,
                  "%s: %d of %d", trick, seen.with_clean, seen.pictures);
        CHECK_MSG(said(seen, why) && said(seen, "interface: left in the picture"), "%s: %s", trick,
                  seen.diary.c_str());
        // The first twenty of this one had both views. Its right one then keeps the
        // interface of older pictures, one over another.
        const bool stale = std::strstr(trick, "stale") != nullptr;
        CHECK_MSG(seen.stats.apart <= (stale ? 20u : 0u) && !seen.stats.failed, "%s: %u apart",
                  trick, seen.stats.apart);
        CHECK_MSG(stale || !seen.wrong_colour, "%s", trick);
        CHECK_MSG(!seen.filled, "%s: told the engine that all is well", trick);
    }
}
// The same games drawing one view: no copy is made, and nothing changes for them.
TEST(addon12_one_view_sdr_is_left_alone) {
    if (!ready()) return;
    for (const char* trick : {"12:unreal_sdr", "12:unreal_sdr_back"}) {
        const Seen seen = play(trick, "--frames 500 --debug");
        CHECK_MSG(seen.pictures >= 20 && !seen.with_clean && !seen.over && !seen.wrong_colour,
                  "%s: %d of %d, %d wrong", trick, seen.with_clean, seen.pictures,
                  seen.wrong_colour);
        CHECK_MSG(said(seen, "interface: left in the picture") && !said(seen, "two views:"),
                  "%s: %s", trick, seen.diary.c_str());
        CHECK(!seen.stats.apart);
    }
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
    // Unknown final state and an intervening partial clear: no usable chain.
    if (!ready()) return;
    const Seen seen = play("12:orphan", "--frames 220 --debug");
    CHECK(seen.same_color && seen.flat && !seen.pairs);
    CHECK(said(seen,"depth status: UNSAFE_STATE"));
    CHECK_MSG(said(seen,"0 candidates, 1 uncertain") && said(seen,"invalidated"),
              "%s",seen.diary.c_str());
}

TEST(addon12_order_indoor_across_three_lists) {
    if (!ready()) return;
    const Seen seen=play("12:indoor","--frames 220 --debug");
    CHECK(seen.same_color && !seen.flat && seen.pairs>=10 && seen.depth_error==0);
    CHECK_MSG(said(seen,"selected across lists") && said(seen,"validated") &&
              said(seen,"origin 2, writer 3") && said(seen,"depth and stencil move apart"),
              "%s",seen.diary.c_str());
}

TEST(addon12_order_indoor_tail_requires_validated_current_pass) {
    if (!ready()) return;
    const Seen seen=play("12:indoor_tail","--frames 220 --debug");
    CHECK_MSG(said(seen,"selected scene pass") && said(seen,"validated"),"%s",seen.diary.c_str());
    CHECK(seen.same_color && !seen.flat && seen.pairs>=10 && seen.depth_error==0);
}

TEST(addon12_order_indoor_large_redraw_stays_flat) {
    if (!ready()) return;
    const Seen seen=play("12:indoor_redraw","--frames 130 --debug");
    CHECK_MSG(seen.flat && !seen.pairs && !said(seen,"selected scene pass"),"%s",seen.diary.c_str());
}

TEST(addon12_order_indoor_frequent_local_handoffs) {
    if (!ready()) return;
    const auto run=play_pool("indoor_handoff",330);
    // Measure against all generated frames too. Suppressing every third
    // picture can look good when only the delivered ones are counted.
    CHECK_MSG(run.stereo>=264 && run.share>.96 && !run.torn,"%.1000s",run.diary.c_str());
}

TEST(addon12_order_indoor_cycles_keep_sending_live_pictures) {
    if (!ready()) return;
    GameRun game("12:indoor_cycle","--frames 480 --debug");
    Gpu engine=new_gpu();
    BridgeConsumer bridge;
    std::string err;
    unsigned live[6]{},stereo[6]{},first[6]{},torn=0;
    while (game.running()) {
        if (bridge.connected() && !bridge.producer_alive()) break;
        if (!bridge.connected() && !bridge.connect(engine.device.Get(),bridge_here().c_str(),err)) { Sleep(5); continue; }
        BridgeFrame frame;
        if (!bridge.acquire(engine.ctx.Get(),frame,100)) { Sleep(1); continue; }
        const auto id=frame.info.frame_id;
        if (!id || id>480) continue;
        const auto phase=(id-1)/80;
        const unsigned at=unsigned((id-1)%80)+1;
        // Skip the boundary and the truth readback. A one-second wait
        // would starve the consumer for most or all of each redraw.
        if (at<3 || at>78 || (phase==0 && at<50)) continue;
        if (!live[phase]++) first[phase]=at;
        if (!frame.info.flat) {
            ++stereo[phase];
            torn+=!marker_matches(engine,frame,bytes_of(engine,frame.depth.Get()));
        }
    }
    bridge.disconnect();
    CHECK(game.wait()==0 && !torn);
    for (unsigned i=0;i<6;++i) {
        std::printf("    phase %u: first %u, %u live, %u stereo\n",i,first[i],live[i],stereo[i]);
        CHECK(live[i]>=10);
        if (i%3==2) CHECK(!stereo[i] && first[i]<30);
        else CHECK(stereo[i]*4>=live[i]*3);
    }
}

TEST(addon12_order_last_writer_in_submission_order) {
    // Formerly flat: the second half of the same scene now has the first
    // list's clear and the first half's geometry when submitted.
    if (!ready()) return;
    const Seen seen=play("12:planes","--frames 220 --debug");
    CHECK(seen.same_color && !seen.flat && seen.pairs>=10 && seen.depth_error==0);
    CHECK_MSG(said(seen,"selected across lists") && said(seen,"validated") &&
              said(seen,"origin 1, writer 3") && said(seen,"depth and stencil move apart"),
              "%s",seen.diary.c_str());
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
    CHECK_MSG(said(seen,"depth status: NO_SCENE"),"%.600s",seen.diary.c_str());
}

TEST(addon12_survey_before_clear) {
    if (!ready()) return;
    const Seen seen = play("12:cleared","--frames 220 --debug");
    CHECK(seen.same_color && !seen.flat && seen.pairs>=10 && seen.depth_error==0);
    CHECK_MSG(said(seen,"selected before clear") && said(seen,"validated"),"%s",seen.diary.c_str());
}

TEST(addon12_survey_prefers_actual_geometry) {
    if (!ready()) return;
    const Seen seen=play("12:decoy","--frames 220 --debug");
    CHECK(seen.same_color && !seen.flat && seen.pairs>=10 && seen.depth_error==0);
    CHECK_MSG(said(seen,"2 candidates") && said(seen,"validated"),"%s",seen.diary.c_str());
}

TEST(addon12_survey_before_ambiguous_planes) {
    if (!ready()) return;
    const Seen seen=play("12:checkpoint","--frames 220 --debug");
    CHECK(seen.same_color && !seen.flat && seen.pairs>=10 && seen.depth_error==0);
    CHECK_MSG(said(seen,"selected before change") && said(seen,"validated") &&
              said(seen,"depth and stencil move apart"),"%s",seen.diary.c_str());
}

TEST(addon12_late_pass_after_write) {
    if (!ready()) return;
    const Seen seen=play("12:latewrite","--frames 220 --debug");
    CHECK(seen.same_color && !seen.flat && seen.pairs>=10 && seen.depth_error==0);
    CHECK_MSG(said(seen,"selected after write") && said(seen,"validated") &&
              said(seen,"(DSV writable)") && said(seen,"edges, upright") &&
              said(seen,"depth and stencil move apart"),"%s",seen.diary.c_str());
}

TEST(addon12_late_pass_read_only_depth_is_not_a_write) {
    if (!ready()) return;
    const Seen seen=play("12:readonly","--frames 220 --debug");
    CHECK(seen.same_color && seen.flat && !seen.pairs);
    CHECK_MSG(said(seen,"0 candidates, 1 uncertain") && said(seen,"(DSV unconfirmed)") &&
              !said(seen,"after write"),
              "%s",seen.diary.c_str());
}

TEST(addon12_hdr_is_told) {
    if (!ready()) return;
    const Seen seen = play("12:hdr");
    CHECK(seen.same_color && seen.depth_error == 0.0);
    CHECK(seen.color_space == ColorSpace::Pq);
}
TEST(addon12_hdr_startup_after_flat_menu) {
    if (!ready()) return;
    const Seen seen = play("12:hdr_startup", "--frames 150 --debug");
    CHECK(seen.same_color && !seen.flat && seen.depth_error == 0.0);
    CHECK(seen.color_space == ColorSpace::Pq);
    CHECK(seen.stats.flat > 0 && seen.stats.failed == 0);
}
TEST(addon12_compatibility_modes) {
    if (!ready()) return;
    if (!fs::exists(SJ3D_RESHADE69)) {
        std::printf("    NOT DONE: ReShade 6.9.1 missing\n");
        return;
    }
    // Neither Steam nor a parent environment should be required for capture only.
    CHECK(!GetEnvironmentVariableW(L"RESHADE_DISABLE_EFFECT_RUNTIME", nullptr, 0));
    for (Runtime mode : {Runtime::Compatibility, Runtime::CaptureOnly, Runtime::Standard}) {
        const auto seen = play("12:hdr_startup", "--frames 150 --debug", mode);
        CHECK(seen.same_color && seen.pairs > 0 && !seen.flat && seen.depth_error == 0.0);
        CHECK(seen.color_space == ColorSpace::Pq && seen.stats.failed == 0);
        CHECK(!GetEnvironmentVariableW(L"RESHADE_DISABLE_EFFECT_RUNTIME", nullptr, 0));
    }
}

TEST(addon12_direct3d_finds_nothing_wrong) {
    if (!ready()) return;
    for (const char* trick : {"12:plain", "12:passes", "12:resize", "12:stencil", "12:indirect"}) {
        const Seen seen = play(trick, "--frames 150 --debug");
        CHECK(seen.same_color && seen.depth_error == 0.0);
    }
}
