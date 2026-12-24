#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#include "apps/edid.h"
#include "apps/nvidia_mode.h"
#include "apps/stable_depth.h"
#include "apps/game_framegen.h"
#include "check.h"
#include "core/frame_file.h"
#include "core/journal_file.h"
#include "core/layout.h"
#include "core/profile.h"

using namespace sj3d;
namespace fs = std::filesystem;

TEST(edid_requires_complete_checked_blocks) {
    std::array<unsigned char,256> e = {0,255,255,255,255,255,255,0,1,2};
    e[18] = 1;
    e[126] = 1;
    e[127] = 1;
    e[128] = 2;
    e[255] = 254;
    CHECK(valid_edid(e));
    CHECK(!valid_edid(std::span(e).first(128)));
    CHECK(!valid_edid(std::span(e).first(127)));
    e[254] = 1;
    CHECK(!valid_edid(e));
    e[254] = e[128] = e[255] = 0;
    CHECK(!valid_edid(e));
    e[126] = 0;
    e[127] = 2;
    CHECK(!valid_edid(e));
    CHECK(valid_edid(std::span(e).first(128)));
    e[0] = e[127] = 1;
    CHECK(!valid_edid(std::span(e).first(128)));
}

TEST(game_framegen_detects_recent_cadence_and_recovers) {
    using State=GameFrameGen::State;
    for (unsigned extra : {1u,2u,3u}) {
        GameFrameGen m;
        CHECK(m.sample(0,0,0,0)==State::Quiet);
        for (unsigned i=1;i<=5;++i)
            CHECK(m.sample(100*i,0,100*i,100*i*extra)==State::Quiet); // menu
        for (unsigned i=6;i<=8;++i)
            CHECK(m.sample(100*i,0,500,100*i*extra)==(i==8 ? State::Likely : State::Quiet));
        CHECK(m.factor()==extra+1);
        CHECK(m.sample(900,0,550,900*extra)==State::Likely);
        CHECK(m.sample(1000,0,600,1000*extra)==State::DepthLoss);
        CHECK(m.sample(1000,0,600,1000*extra)==State::DepthLoss);
        CHECK(m.sample(1100,0,600,1100*extra)==State::Likely);
        CHECK(m.sample(1200,0,600,1100*extra)==State::Likely);
        CHECK(m.sample(1300,0,600,1100*extra)==State::Quiet);
        CHECK(m.sample(0,0,0,0)==State::Quiet && m.factor()==0);
    }
}

TEST(game_framegen_ignores_isolated_repeats_and_counter_resets) {
    GameFrameGen m;
    using State=GameFrameGen::State;
    for (unsigned i=0;i<8;++i) CHECK(m.sample(100*i,0,i,25*i)==State::Quiet);
    CHECK(m.sample(800,0,15,275)==State::Quiet);
    CHECK(m.sample(900,0,16,375)==State::Quiet);
    CHECK(m.sample(100,0,0,100)==State::Quiet);
    CHECK(m.sample(200,0,0,200)==State::Quiet);
    CHECK(m.sample(300,0,0,300)==State::Quiet);
    CHECK(m.sample(400,0,0,400)==State::Likely);
    CHECK(m.sample(0,0,0,0)==State::Quiet);
}

TEST(stable_depth_needs_continuous_real_frames) {
    StableDepth track;
    for (unsigned i=1;i<=344;++i) CHECK(!track.observe(i,i*20,false));
    for (unsigned i=1;i<=300;++i) CHECK(!track.observe(345,7000+i*20,true));
    for (unsigned i=1;i<=59;++i) CHECK(!track.observe(345+i,13000+i*100,true));
    CHECK(!track.observe(405,19000,false));
    for (unsigned i=1;i<=100;++i) CHECK(!track.observe(405+i,19000+i*40,true));
    for (unsigned i=1;i<=60;++i) CHECK(!track.observe(505+i,25000+i*40,true));
    CHECK(!track.observe(566,30040,true)); // long gap starts over
    for (unsigned i=1;i<59;++i) CHECK(!track.observe(566+i,30040+i*100,true));
    CHECK(track.observe(625,35940,true));
    CHECK(!track.observe(626,36040,true));
}

TEST(layout_frame_packing_720p) {
    const SignalLayout& l = layout_of(Signal::Fp720);
    CHECK(l.width == 1280 && l.height == 1470 && l.millihz == 50000);
    CHECK((l.eye[0] == Rect{0, 0, 1280, 720}));
    CHECK((l.eye[1] == Rect{0, 750, 1280, 720}));
}

TEST(layout_frame_packing_1080p) {
    const SignalLayout& l = layout_of(Signal::Fp1080);
    CHECK(l.width == 1920 && l.height == 2205 && l.millihz == 24000);
    CHECK((l.eye[0] == Rect{0, 0, 1920, 1080}));
    CHECK((l.eye[1] == Rect{0, 1125, 1920, 1080}));
}

TEST(layout_half_formats) {
    CHECK((layout_of(Signal::Tab1080).eye[1] == Rect{0, 540, 1920, 540}));
    CHECK((layout_of(Signal::Sbs1080).eye[1] == Rect{960, 0, 960, 1080}));
    CHECK(layout_of(Signal::Tab1080).height == 1080);
    CHECK(layout_of(Signal::Sbs1080).width == 1920);
}

TEST(layout_full_sbs) {
    Signal s{};
    CHECK(parse_signal("fsbs", s) && s == Signal::FullSbs);
    const auto& l = layout_of(s);
    CHECK(l.width == 3840 && l.height == 1080 && l.millihz == 60000);
    CHECK((l.eye[0] == Rect{0, 0, 1920, 1080}));
    CHECK((l.eye[1] == Rect{1920, 0, 1920, 1080}));
    CHECK((fit_content(l.eye[1], 4.0 / 3.0) == Rect{2160, 0, 1440, 1080}));
}

TEST(layout_full_sbs_desktop) {
    const auto oled = desktop_sbs(2560, 1440);
    CHECK((oled.eye[0] == Rect{0, 360, 1280, 720}));
    CHECK((oled.eye[1] == Rect{1280, 360, 1280, 720}));
    CHECK((desktop_sbs(3840, 1080).eye[1] == Rect{1920, 0, 1920, 1080}));
    CHECK((desktop_sbs(5120, 1080).eye[1] == Rect{2880, 0, 1920, 1080}));
}

// What a game that draws its own two views may draw exactly: the launcher sizes the
// game's window on the same numbers (EyeSharpness.Eye in OwnViews.cs).
TEST(layout_an_eye_is_told_at_its_full_size) {
    const auto same = [](Rect r, int w, int h) { return r == Rect{0, 0, w, h}; };
    CHECK(same(whole_eye(Signal::Fp720), 1280, 720) && same(whole_eye(Signal::Fp1080), 1920, 1080));
    // Squeezed on the way, whole on the screen.
    CHECK(same(whole_eye(Signal::Sbs1080), 1920, 1080) && same(whole_eye(Signal::Tab1080), 1920, 1080));
    CHECK(same(whole_eye(Signal::Anaglyph), 1920, 1080) && same(whole_eye(Signal::FullSbs), 1920, 1080));
    const auto desk = desktop_sbs(5120, 1440), oled = desktop_sbs(2560, 1440);
    CHECK(same(whole_eye(Signal::FullSbs, &desk), 2560, 1440));
    CHECK(same(whole_eye(Signal::FullSbs, &oled), 1280, 720));
}

TEST(layout_names) {
    Signal s = Signal::Anaglyph;
    CHECK(parse_signal("tab1080", s) && s == Signal::Tab1080);
    CHECK(parse_signal("fp720", s) && s == Signal::Fp720);
    CHECK(!parse_signal("fp", s) && s == Signal::Fp720);
}

TEST(layout_content_keeps_its_shape) {
    const Rect eye{0, 540, 1920, 540};   // squeezed: still a 16:9 picture
    CHECK(fit_content(eye, 16.0 / 9.0) == eye);
    CHECK((fit_content(eye, 32.0 / 9.0) == Rect{0, 675, 1920, 270}));
    CHECK((fit_content(eye, 4.0 / 3.0) == Rect{240, 540, 1440, 540}));
    CHECK(fit_content(eye, 0.0) == eye);
    CHECK(fit_content(eye, std::nan("")) == eye);
}

static FrameData small_frame() {
    FrameData f;
    f.width = 7;
    f.height = 5;
    f.depth_width = 4;
    f.depth_height = 3;
    f.layout = {true, 0.88f, 1.0f};
    for (int i = 0; i < 7 * 5 * 4; ++i) f.rgba.push_back(uint8_t(i * 37));
    for (int i = 0; i < 12; ++i) f.depth.push_back(1.0f / float(i + 1));
    return f;
}

static fs::path temp_file(const char* name) {
    return fs::temp_directory_path() / name;
}

static std::string all_of(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
}

static std::string numbered(int i) {
    char text[32];
    std::snprintf(text, sizeof text, "line %06d of the day", i);
    return text;
}

TEST(journal_never_outgrows_its_room) {
    const fs::path folder = temp_file("sj3d_test_journal");
    fs::remove_all(folder);
    fs::create_directories(folder);
    const fs::path log = folder / "engine.log", before = folder / "engine.previous.log";
    const auto taken = [&] {
        uintmax_t all = 0;
        for (const auto& f : fs::directory_iterator(folder)) all += f.file_size();
        return all;
    };
    constexpr uintmax_t kMost = 4000;

    // One long session: the limit holds at every line, and what is left is the end, whole.
    uintmax_t worst = 0;
    {
        JournalFile journal(log, kMost);
        for (int i = 0; i < 2000; ++i) {
            journal.line(numbered(i));
            worst = (std::max)(worst, taken());
        }
    }
    CHECK_MSG(worst <= kMost, "%llu bytes", static_cast<unsigned long long>(worst));
    const auto last_of = [&](int end) {
        const std::string text = all_of(before) + all_of(log);
        const int lines = int(std::count(text.begin(), text.end(), '\n'));
        std::string expected;
        for (int i = end - lines; i < end; ++i) expected += numbered(i) + "\n";
        return text == expected ? lines : -1;
    };
    CHECK(last_of(2000) >= 80);

    // The next session goes on after it.
    { JournalFile(log, kMost).line(numbered(2000)); }
    CHECK(last_of(2001) >= 80);

    // Left by a version that never erased anything: both are cut down, before a line is written.
    std::string huge;
    for (int i = 0; i < 9000; ++i) huge += numbered(i) + "\n";
    std::ofstream(before, std::ios::binary) << huge;
    std::ofstream(log, std::ios::binary) << huge;
    {
        JournalFile journal(log, kMost);
        CHECK(taken() <= kMost);
        journal.line(numbered(9000));
    }
    CHECK(taken() <= kMost && last_of(9001) >= 70);

    // The one before is too long, and the other is not: it is cut down all the same.
    std::ofstream(before, std::ios::binary) << huge;
    std::ofstream(log, std::ios::binary) << numbered(9000) << "\n";
    { JournalFile journal(log, kMost); }
    CHECK(taken() <= kMost && last_of(9001) >= 70);

    // Another engine writes in it: nothing is lost, and the room is found again after it.
    std::ofstream(log, std::ios::binary) << huge;
    if (std::FILE* other = _wfopen(log.c_str(), L"ab")) {
        JournalFile journal(log, kMost);
        journal.line("still here");
        CHECK(all_of(log) == huge + "still here\n");
        std::fclose(other);
        for (int i = 0; i < 200; ++i) journal.line(numbered(i));
    } else {
        CHECK(false);
    }
    CHECK(taken() <= kMost && last_of(200) >= 80);

    // Several threads: every line is whole.
    fs::remove(log);
    fs::remove(before);
    {
        JournalFile journal(log, kMost);
        std::vector<std::thread> writers;
        for (int w = 0; w < 4; ++w)
            writers.emplace_back([&] { for (int i = 0; i < 500; ++i) journal.line(numbered(i)); });
        for (auto& w : writers) w.join();
    }
    const std::string text = all_of(before) + all_of(log);
    CHECK(taken() <= kMost && text.size() % (numbered(0).size() + 1) == 0);
    for (size_t at = 0; at < text.size(); at += numbered(0).size() + 1)
        if (text.compare(at, 5, "line ") || text[at + numbered(0).size()] != '\n') { CHECK(false); break; }
    fs::remove_all(folder);
}

TEST(frame_file_round_trip) {
    const fs::path path = temp_file("sj3d_test_round.sj3d");
    const FrameData f = small_frame();
    std::string err;
    CHECK_MSG(save_frame(path, f, err), "%s", err.c_str());
    FrameData g;
    CHECK_MSG(load_frame(path, g, err), "%s", err.c_str());
    CHECK(g.width == 7 && g.height == 5 && g.depth_width == 4 && g.depth_height == 3);
    CHECK(g.layout == f.layout && g.clean.empty() && g.rgba == f.rgba && g.depth == f.depth);
    fs::remove(path);
}

TEST(frame_file_with_a_clean_picture) {
    const fs::path path = temp_file("sj3d_test_clean.sj3d");
    FrameData f = small_frame(), g;
    f.clean = f.rgba;
    f.clean[5] = 99;
    std::string err;
    CHECK(save_frame(path, f, err) && load_frame(path, g, err));
    CHECK(g.clean == f.clean && g.rgba == f.rgba && g.depth == f.depth);
    fs::resize_file(path, fs::file_size(path) - 1);
    CHECK(!load_frame(path, g, err));
    f.clean.pop_back();
    CHECK(!save_frame(path, f, err));
    fs::remove(path);
}

TEST(frame_file_of_the_first_version) {
    // The pictures of Prey recorded on 12 December 2026 have no second part.
    const fs::path path = temp_file("sj3d_test_v1.sj3d");
    const uint32_t numbers[6] = {1, 1, 2, 1, 1, 1};     // version, 1x2, depth 1x1, reversed
    const uint8_t px[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    const float z = 0.5f;
    {
        std::ofstream file(path, std::ios::binary);
        file.write("SJ3DFRM\n", 8);
        file.write(reinterpret_cast<const char*>(numbers), sizeof numbers);
        file.write(reinterpret_cast<const char*>(px), sizeof px);
        file.write(reinterpret_cast<const char*>(&z), 4);
    }
    FrameData g;
    std::string err;
    CHECK_MSG(load_frame(path, g, err), "%s", err.c_str());
    CHECK(g.width == 1 && g.height == 2 && g.layout == DepthLayout(true) && g.clean.empty() &&
          g.depth.size() == 1 && g.depth[0] == 0.5f && g.rgba[7] == 8);
    fs::remove(path);
}

TEST(profile_of_a_game) {
    Profile p;
    std::string err;
    CHECK(load_profile(profile_path("no such game.exe"), p, err) && !p.sight_y);
    CHECK_MSG(load_profile(profile_path("C:\\Games\\Prey.exe"), p, err), "%s", err.c_str());
    CHECK(p.sight_y && *p.sight_y == 0.575f && !p.sight_x && !p.relief);
    CHECK(!p.objective_markers);

    const fs::path path = temp_file("sj3d_test_profile.ini");
    const auto with = [&](const char* text) {
        std::ofstream(path, std::ios::binary) << text;
        err.clear();
        return load_profile(path, p, err);
    };
    CHECK(with("# mine\r\n\r\nrelief = 0.02   # strong\r\nconvergence=0.03\r\n"));
    CHECK(p.relief && *p.relief == 0.02f && p.convergence && *p.convergence == 0.03f);
    CHECK(with("objective_markers = 1") && p.objective_markers == 1.0f);
    // What a game pins on its world goes on what it covers, unless its profile says no.
    CHECK(markers_wanted(p) && markers_wanted(Profile()));
    CHECK(with("objective_markers = 0") && !markers_wanted(p));
    for (const char* wrong : {"objective_markers = 2", "relief", "relief = ", "relief = a lot", "relief = 0.5",
                              "relef = 0.01", "sight_x = nan"}) {
        CHECK_MSG(!with(wrong), "%s", wrong);
        CHECK(err.find("line 1") != std::string::npos);
    }
    fs::remove(path);
}

TEST(frame_file_refuses_damage) {
    const fs::path path = temp_file("sj3d_test_damage.sj3d");
    std::string err;
    CHECK(save_frame(path, small_frame(), err));
    FrameData g;

    fs::resize_file(path, fs::file_size(path) - 3);
    err.clear();
    CHECK(!load_frame(path, g, err) && !err.empty() && g.width == 0);

    {   // a size that would ask for a terabyte
        CHECK(save_frame(path, small_frame(), err));
        std::fstream file(path, std::ios::binary | std::ios::in | std::ios::out);
        const uint32_t huge = 0xFFFFFFF0u;
        file.seekp(12);
        file.write(reinterpret_cast<const char*>(&huge), 4);
    }
    err.clear();
    CHECK(!load_frame(path, g, err) && !err.empty() && g.width == 0);

    {
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file << "hello";
    }
    err.clear();
    CHECK(!load_frame(path, g, err) && !err.empty());
    fs::remove(path);
    err.clear();
    CHECK(!load_frame(path, g, err) && !err.empty());

    FrameData wrong = small_frame();
    wrong.depth.pop_back();
    CHECK(!save_frame(path, wrong, err) && !fs::exists(path));
}

TEST(packed_timings_follow_the_standard) {
    // HDMI 1.4a: all three run at 148.5 MHz.
    for (const auto& [w, h, hz] : {std::array{1280, 1470, 50}, {1280, 1470, 60},
                                   {1920, 2205, 24}}) {
        const PackedTiming* t = packed_timing(w, h, hz);
        CHECK(t != nullptr);
        if (!t) continue;
        CHECK_MSG(t->clock_10khz() == 14850, "%u", t->clock_10khz());
        CHECK(t->h_front + t->h_sync + t->width < t->h_total);
        CHECK(t->v_front + t->v_sync + t->height < t->v_total);
        // Two pictures and twice their blanking in all.
        const int eye = h == 1470 ? 720 : 1080, gap = h - 2 * eye;
        CHECK(t->v_total == 2 * (eye + gap));
    }
    CHECK(!packed_timing(1920, 2205, 60) && !packed_timing(1280, 720, 50));
}
