#include <algorithm>
#include <cstdlib>
#include <fstream>

#include "check.h"
#include "core/capture.h"
#include "relief/autocorrect.h"
#include "relief/embedded_hud.h"
#include "relief_for_tests.h"

using namespace sj3d;
using namespace sj3d::test;

namespace {

struct Rig {
    static constexpr unsigned w = 65, h = 43;
    Gpu& g = gpu();
    std::vector<uint32_t> pixels = std::vector<uint32_t>(w*h, 0x00404040u);
    std::vector<uint32_t> raw = std::vector<uint32_t>(w*h, 0xff404040u);
    Texture left, right, scene, depth, disparity, mask;
    AutoCorrect repair;
    uint64_t id = 0;
    double ms = 0;

    Rig() : repair(g.device.Get(), shaders()) {
        constexpr UINT bind = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        const auto color = [&](const uint32_t* data) {
            return make_texture(g.device.Get(), w, h, DXGI_FORMAT_R8G8B8A8_UNORM, bind, data, w*4);
        };
        left = color(pixels.data());
        right = color(raw.data());
        scene = color(raw.data());
        auto m = pixels;
        m[14*w+10] |= 0xff000000u;
        mask = color(m.data());
        std::vector<float> z(w*h, 0.02f);
        depth = make_texture(g.device.Get(), w/2, h/2, DXGI_FORMAT_R32_FLOAT, bind, z.data(), w/2*4);
        std::fill(z.begin(), z.end(), 12.f);
        disparity = make_texture(g.device.Get(), w, h, DXGI_FORMAT_R32_FLOAT, bind, z.data(), w*4);
    }

    void spots(bool thick = false) {
        for (int p : {10*w+10, 14*w+14}) {
            pixels[p] = 0x00e0e0e0u;
            if (thick)
                for (int offset : {-int(w), -1, 1, int(w)}) pixels[p + offset] = pixels[p];
        }
    }

    Image tick(bool fresh = true, bool original = true, bool room = true) {
        if (fresh) { ++id; ms += 130; }
        g.ctx->UpdateSubresource(left.tex.Get(), 0, nullptr, pixels.data(), w*4, 0);
        g.ctx->UpdateSubresource(scene.tex.Get(), 0, nullptr, raw.data(), w*4, 0);
        repair.process(g.ctx.Get(), {scene.srv.Get(), depth.srv.Get(), mask.srv.Get(),
            disparity.srv.Get(), left, right, id, ms, 0, .015f, original}, room);
        // Only the test waits. The next fresh frame can pick up counters.
        return grab(left.tex.Get());
    }
};

void replay() {
    auto& g = gpu();
    EmbeddedHud hud(g.device.Get(), shaders());
    ReliefRenderer renderer(g.device.Get(), shaders());
    AutoCorrect repair(g.device.Get(), shaders());
    ReliefSettings s;
    s.follow = true;
    s.convergence_q = .02226788f;
    uint64_t id = 0;
    for (const char* file : {"capture_20261214_011500_617.sj3d", "capture_20261214_011525_035.sj3d",
                             "capture_20261214_014408_593.sj3d", "capture_20261214_014441_556.sj3d"}) {
        repair.reset(); // independent stills, not consecutive originals
        FrameData f;
        std::string err;
        if (!load_frame(captures()/"StarRuptureGameSteam-Win64-Shipping"/file, f, err) ||
            f.width != 2560 || f.height != 1440) {
            CHECK_MSG(false, "%s: %s", file, err.c_str());
            return;
        }
        const auto in = upload_frame(g.device.Get(), f);
        auto* clean = hud.separate(g.ctx.Get(), in.color.srv.Get(), in.depth.srv.Get(), true, id+1);
        renderer.restart();
        renderer.render(g.ctx.Get(), clean, in.depth.srv.Get(), f.layout, s);
        const auto mask = grab(hud.scene().tex.Get());
        const Image before[]{grab(renderer.eye(0).tex.Get()), grab(renderer.eye(1).tex.Get())};
        // Freeze each original to test the detector without inventing motion.
        // Reinstall the original pair each time so corrections cannot feed back.
        for (int n = 0; n < 7; ++n) {
            for (int i = 0; i < 2; ++i)
                g.ctx->UpdateSubresource(renderer.eye(i).tex.Get(), 0, nullptr,
                                         before[i].px.data(), f.width*4, 0);
            ++id;
            repair.process(g.ctx.Get(), {in.color.srv.Get(), in.depth.srv.Get(), clean,
                renderer.disparity().srv.Get(), renderer.eye(0), renderer.eye(1),
                id, double(id)*130, 0, s.relief});
            if (n == 3) std::printf("    %s\n", repair.mark(double(id)*130).c_str());
            if (n != 6) grab(renderer.eye(0).tex.Get());
        }
        size_t changed = 0, protected_changes = 0;
        for (int i = 0; i < 2; ++i) {
            const auto after = grab(renderer.eye(i).tex.Get());
            if (const char* out = std::getenv("SJ3D_TEST_OUT")) {
                const auto base = std::filesystem::path(out) / (std::string(file) + std::to_string(i));
                save_png(base.string() + "-before.png", f.width, f.height, before[i].px.data());
                save_png(base.string() + "-after.png", f.width, f.height, after.px.data());
            }
            for (size_t j = 0; j < after.px.size(); j += 4) {
                if (std::memcmp(&before[i].px[j], &after.px[j], 4) == 0) continue;
                ++changed;
                protected_changes += before[i].px[j+3] || mask.px[j+3] || after.px[j+3];
            }
        }
        std::printf("    %s: %zu changes, %zu on covered pixels, %s\n",
                    file, changed, protected_changes, repair.report().c_str());
        CHECK(protected_changes == 0);
        CHECK(changed < size_t(f.width)*f.height/1000);
    }
    CHECK(repair.stats().samples >= 20);
}

// Controlled pan using real colour and depth. Move both together by one
// tile, including the baked interface. This is not a recorded game video.
void pan() {
    FrameData source;
    std::string err;
    if (!load_frame(captures()/"StarRuptureGameSteam-Win64-Shipping"/"capture_20261214_011525_035.sj3d",
                    source, err) || source.width != 2560 || source.height != 1440 ||
        source.depth_width != source.width || source.depth_height != source.height) {
        CHECK_MSG(false, "StarRupture pan: %s", err.c_str());
        return;
    }
    auto& g = gpu();
    EmbeddedHud hud(g.device.Get(), shaders());
    ReliefRenderer renderer(g.device.Get(), shaders());
    AutoCorrect repair(g.device.Get(), shaders());
    ReliefSettings s;
    s.follow = true;
    s.convergence_q = .02226788f;
    FrameData f = source;
    uint64_t id = 0;
    size_t changed = 0, protected_changes = 0;
    double ms = 0;
    for (unsigned offset : {0, 56, 112, 168, 112, 56}) {
        for (unsigned y = 0; y < f.height; ++y) {
            const size_t p = size_t(y)*f.width;
            const unsigned run = f.width - offset;
            std::memcpy(&f.rgba[p*4], &source.rgba[(p+offset)*4], run*4);
            std::copy_n(source.depth.data()+p+offset, run, f.depth.data()+p);
            for (size_t j = p + run; j < p + f.width; ++j) {
                std::memcpy(&f.rgba[j*4], &source.rgba[(p+f.width-1)*4], 4);
                f.depth[j] = source.depth[p+f.width-1];
            }
        }
        const auto in = upload_frame(g.device.Get(), f);
        auto* clean = hud.separate(g.ctx.Get(), in.color.srv.Get(), in.depth.srv.Get(), true, id+1);
        renderer.render(g.ctx.Get(), clean, in.depth.srv.Get(), f.layout, s);
        const auto mask = grab(hud.scene().tex.Get());
        const Image before[]{grab(renderer.eye(0).tex.Get()), grab(renderer.eye(1).tex.Get())};
        for (int delay : {0, 25}) {
            for (int i = 0; i < 2; ++i)
                g.ctx->UpdateSubresource(renderer.eye(i).tex.Get(), 0, nullptr,
                                         before[i].px.data(), f.width*4, 0);
            ++id;
            repair.process(g.ctx.Get(), {in.color.srv.Get(), in.depth.srv.Get(), clean,
                renderer.disparity().srv.Get(), renderer.eye(0), renderer.eye(1),
                id, ms + delay, 0, s.relief});
            for (int i = 0; i < 2; ++i) {
                const auto after = grab(renderer.eye(i).tex.Get());
                for (size_t j = 0; j < after.px.size(); j += 4) {
                    if (std::memcmp(&before[i].px[j], &after.px[j], 4) == 0) continue;
                    ++changed;
                    protected_changes += before[i].px[j+3] || mask.px[j+3] || after.px[j+3];
                }
            }
        }
        ms += 130;
    }
    std::printf("    pan: %zu changes, %zu on covered pixels, %s\n", changed, protected_changes,
                repair.report().c_str());
    CHECK(protected_changes == 0 && repair.stats().confirmations == 0);
    if (repair.stats().flow) {
        CHECK(repair.stats().moved > 0);
        CHECK(repair.stats().transfers > 0 && changed > 0);
    } else CHECK(repair.stats().moved == 0 && repair.stats().transfers == 0);
}

const auto optional_replay = [] {
    if (std::getenv("SJ3D_STAR_REPLAY")) {
        Register("autocorrect_star_replay", replay);
        Register("autocorrect_star_pan", pan);
    }
    return true;
}();

}  // namespace

TEST(autocorrect_starts_without_a_profile) {
    AutoCorrect repair(gpu().device.Get(), shaders());
    CHECK(repair.stats().samples == 0);
    CHECK(repair.mark(0).find("no supported correction") != std::string::npos);
    CHECK(repair.save());
}

TEST(autocorrect_replays_local_evidence_only_and_rolls_back) {
    RepairPolicy policy;
    RepairStats stats;
    const RepairScore narrow{4, 480, 12, 340, 480}, wide{4, 440, 590, 16, 20};
    for (unsigned i = 0; i < 2; ++i) policy.observe({narrow}, false, stats);
    CHECK(policy.choices().empty());
    CHECK(policy.review().find("support 2/2") != std::string::npos);
    policy.observe({narrow}, false, stats);
    CHECK(stats.active == 1 && policy.choices()[0].radius == 1 && policy.choices()[0].strength == 1);
    policy.observe({wide}, false, stats);
    CHECK(stats.rollbacks == 1 && stats.active == 0);
    for (unsigned i = 0; i < 7; ++i) policy.observe({wide}, false, stats);
    CHECK(stats.active == 0);
    for (unsigned i = 0; i < 20; ++i) policy.observe({wide}, false, stats);
    CHECK(stats.active == 1 && policy.choices()[0].radius == 3 && policy.choices()[0].strength == 4);
    CHECK(stats.confirmations == 1 && policy.memory().preference[0] == -1);
    CHECK(stats.history == 16);
    policy.reset();
    policy.observe({wide}, false, stats);
    CHECK(stats.active == 0);
    policy.observe({wide}, false, stats);
    CHECK(stats.active == 1 && stats.remembered == 1);
    policy.observe({narrow}, false, stats);
    CHECK(stats.rollbacks == 2 && policy.memory().preference[0] == 0);
}

TEST(autocorrect_manual_review_requires_evidence_and_respects_budget) {
    RepairPolicy policy;
    RepairStats stats;
    std::vector<RepairScore> scores(64, {5, 550, 500, 60});
    scores.back() = {5, 700, 500, 60};
    policy.observe(scores, true, stats);
    CHECK(stats.active == 0);
    policy.observe(scores, true, stats);
    CHECK(stats.active == RepairPolicy::limit && stats.trials == RepairPolicy::limit);
    CHECK(stats.refusals[size_t(Refusal::capacity)].count == 48);
    CHECK(policy.choices().front().region == 15 && policy.choices().front().kind == 3);
    policy.observe(std::vector<RepairScore>(64), true, stats);
    CHECK(stats.active == 0 && stats.confirmations == 0);
}

TEST(autocorrect_rejects_bad_deployed_result_even_with_favourable_prediction) {
    RepairPolicy policy;
    RepairStats stats;
    for (int i = 0; i < 3; ++i)
        policy.observe({{5, 350, 50, 340, 0}}, false, stats);
    CHECK(stats.active == 1);
    policy.observe({{5, 350, 50, 340, 420}}, false, stats);
    CHECK(stats.active == 0 && stats.rollbacks == 1 && stats.confirmations == 0);
    CHECK(stats.refusals[size_t(Refusal::measured)].count == 1);
    CHECK(stats.decisions(true).find("rendered 420") != std::string::npos);
    CHECK(policy.memory().preference[0] == 0);
}

TEST(autocorrect_saves_only_validated_preferences) {
    const auto path = std::filesystem::temp_directory_path() /
        ("sj3d-repair-" + std::to_string(GetCurrentProcessId()) + ".ini");
    RepairMemory m, read;
    m.preference = {1, -3, 0, 4};
    CHECK(m.save(path) && read.load(path) && m.preference == read.preference);
    for (const char* bad : {"AutoCorrect-1 0 0", "AutoCorrect-1 0 1 0 5",
                            "AutoCorrect-2 0 0 0 0", "AutoCorrect-1 0 0 0 0 junk"}) {
        std::ofstream(path) << bad;
        CHECK(!read.load(path) && read.preference == m.preference);
    }
    std::filesystem::remove(path);
}

TEST(autocorrect_gpu_corrects_only_invented_pixels) {
    Rig rig;
    rig.spots();
    rig.pixels[10*Rig::w+14] = 0xffe0e0e0u;  // real scene
    rig.pixels[14*Rig::w+10] = 0x00e0e0e0u;  // HUD
    rig.pixels[10*Rig::w+30] = 0x00e0e0e0u;  // isolated, another tile
    const auto original = rig.tick();
    for (int i = 0; i < 9; ++i) rig.tick(false);
    CHECK(rig.repair.stats().samples == 0 && rig.repair.stats().active == 0);
    rig.tick(true, false);
    CHECK(rig.repair.stats().samples == 0);
    rig.tick();
    rig.tick();
    CHECK(rig.repair.stats().active == 0);
    const auto first = rig.tick();
    CHECK(first.at(10,10)[0] < 224 && first.at(10,10)[0] > 64);
    Image corrected;
    for (int i = 0; i < 15; ++i) corrected = rig.tick();
    std::printf("    %s\n", rig.repair.report().c_str());
    CHECK(rig.repair.stats().confirmations == 1);
    CHECK(corrected.at(10,10)[0] == 64 && corrected.at(14,14)[0] == 64);
    CHECK(corrected.at(10,10)[3] == 0);
    CHECK(corrected.at(14,10)[0] == 224 && corrected.at(10,14)[0] == 224);
    CHECK(corrected.at(30,10)[0] == 224);
    CHECK(grab(rig.right.tex.Get()).at(10,10)[0] == 64);
    CHECK(worst(rig.tick(true,true,false), original) == 0);
    CHECK(rig.repair.stats().history == 0 && rig.repair.stats().skips == 1);
}

TEST(autocorrect_gpu_wide_strokes_cuts_and_mark) {
    Rig rig;
    rig.spots(true);
    rig.tick();
    rig.tick();
    const auto note = rig.repair.mark(rig.ms);
    CHECK(note.find("radius 3") != std::string::npos);
    for (int i = 0; i < 6; ++i) rig.tick();
    CHECK(rig.tick().at(10,10)[0] == 64 && rig.repair.stats().active == 1);
    std::fill(rig.raw.begin(),rig.raw.end(),0xffffffffu);
    rig.tick();
    rig.tick();
    CHECK(rig.repair.stats().cuts == 1 && rig.repair.stats().active == 0);
    rig.ms += 1000;
    rig.tick();
    CHECK(rig.repair.stats().history == 0);
    rig.repair.reset();
    CHECK(rig.repair.mark(rig.ms).find("no supported correction") != std::string::npos);
}

TEST(autocorrect_temporal_comparison_rejects_motion_and_resets_on_depth_jump) {
    Rig rig;
    rig.tick();
    rig.tick();
    rig.spots();
    rig.tick();
    rig.tick();
    CHECK(rig.repair.stats().flicker == 2);
    rig.repair.reset();
    std::fill(rig.pixels.begin(), rig.pixels.end(), 0x00404040u);
    rig.tick();
    rig.tick();
    rig.spots();
    for (int p : {10*Rig::w+10, 14*Rig::w+14}) rig.raw[p] = 0xffe0e0e0u;
    rig.tick();
    rig.tick();
    CHECK(rig.repair.stats().flicker == 2);
    std::vector<float> z(Rig::w*Rig::h, -9.0f);
    rig.g.ctx->UpdateSubresource(rig.disparity.tex.Get(),0,nullptr,z.data(),Rig::w*4,0);
    rig.tick();
    rig.tick();
    CHECK(rig.repair.stats().jumps == 1 && rig.repair.stats().cuts == 1);
    CHECK(rig.repair.stats().active == 0);
}

TEST(autocorrect_gpu_preserves_continuous_stripes_and_never_uses_flat_depth) {
    Rig rig;
    for (int i = 5; i < 30; ++i)
        rig.pixels[10*Rig::w+i] = rig.pixels[14*Rig::w+i] = 0x00e0e0e0u;
    const auto original = rig.tick();
    for (int i = 0; i < 7; ++i) CHECK(worst(original,rig.tick()) == 0);
    CHECK(rig.repair.stats().active == 0);
    rig.repair.process(rig.g.ctx.Get(), {rig.scene.srv.Get(), nullptr, rig.mask.srv.Get(),
        rig.disparity.srv.Get(), rig.left, rig.right, rig.id+1, rig.ms+20, 0, 0.f});
    CHECK(rig.repair.stats().history == 0);
}

TEST(autocorrect_adapts_to_severity_and_recurrence_without_counting_a_contradiction) {
    RepairStats stats;
    RepairPolicy policy;
    const RepairScore strong{4, 600, 80, 600}, weak{2, 145, 50, 132}, bad{2, 145, 122, 143};
    policy.observe({strong}, false, stats);
    CHECK(stats.active == 0);
    policy.observe({strong}, false, stats);
    CHECK(stats.active == 1 && stats.severe == 1);
    policy.reset();
    for (const auto& score : {weak, RepairScore{}, weak, RepairScore{}}) {
        policy.observe({score}, false, stats);
        CHECK(stats.active == 0);
    }
    policy.observe({weak}, false, stats);
    CHECK(stats.active == 1 && stats.recurrent == 1);
    policy.reset();
    for (const auto& score : {weak, weak, bad, weak, strong})
        policy.observe({score}, false, stats);
    CHECK(stats.active == 0 && stats.refusals[size_t(Refusal::gain)].count == 1);
    policy.observe({weak}, false, stats);
    CHECK(stats.active == 1 && stats.trials == 3);
    policy.reset();
    for (int n = 0; n < 8; ++n) policy.observe({{1, 200, 1, 2}}, true, stats);
    CHECK(stats.active == 0 && stats.refusals[size_t(Refusal::sparse)].count == 8);
}

TEST(autocorrect_transfers_evidence_but_only_credits_verified_results) {
    RepairPolicy policy;
    RepairStats stats;
    unsigned previous = 0;
    const auto visit = [&](unsigned region) {
        std::vector<RepairScore> scores(12);
        scores[4*region] = {2, 240, 32, 235, 0, 4*previous};
        policy.observe(std::move(scores), false, stats);
        previous = region;
    };
    visit(0);
    visit(1);
    visit(2);
    CHECK(policy.review().find("region 2, radius 1, support 3/3") != std::string::npos);
    CHECK(stats.active == 1 && stats.moved == 2);
    for (unsigned i = 0; i < 15; ++i) visit(i % 3);
    CHECK(stats.trials == 1 && stats.transfers == 15 && stats.confirmations == 0);
    CHECK(policy.choices().size() == 1 && policy.choices().front().strength == 1);
    for (int i = 0; i < 9; ++i) visit(2);
    CHECK(stats.confirmations == 0);
    visit(2);
    CHECK(stats.confirmations == 1 && policy.memory().preference[0] == 1);
}

TEST(autocorrect_breaks_ambiguous_occluded_or_out_of_range_tracks) {
    RepairPolicy policy;
    RepairStats stats;
    std::vector<RepairScore> frame(12);
    frame[0] = {4, 600, 40, 590};
    policy.observe(frame, false, stats);
    frame[0].previous = 0;
    frame[4] = frame[0];
    frame[8] = frame[0];
    frame[8].previous = 5000;
    policy.observe(frame, false, stats);
    CHECK(stats.active == 0 && stats.refusals[size_t(Refusal::conflict)].count == 2);
    CHECK(stats.refusals[size_t(Refusal::motion)].count == 1);
    frame[4] = frame[8] = {};
    frame[0].from_x = 6;
    policy.observe(frame, false, stats);
    CHECK(stats.active == 0);
    frame[0].previous = RepairScore::broken;
    policy.observe(frame, false, stats);
    CHECK(stats.active == 0 && stats.refusals[size_t(Refusal::motion)].count == 3);
    CHECK(stats.decisions(true).find("tile 0 class 0 probes 4 errors 600/40/590") != std::string::npos);
}

TEST(autocorrect_reports_reasons_once_per_interval_and_on_marks) {
    Rig rig;
    rig.spots();
    rig.tick();
    rig.tick();
    CHECK(rig.repair.report().find("waiting=1") != std::string::npos);
    const auto details = rig.repair.take_decisions();
    CHECK(details.find("waiting=1 last #1 tile 10 class 3 probes 2") != std::string::npos);
    CHECK(details.find("support 1/3") != std::string::npos);
    CHECK(rig.repair.take_decisions().empty());
    CHECK(rig.repair.mark(rig.ms).find(details) != std::string::npos);
    rig.tick();
    CHECK(rig.repair.take_decisions().find("support 2/3") != std::string::npos);
}

TEST(autocorrect_bidirectional_motion_without_framegen) {
    auto& g = gpu();
    auto* ctx = g.ctx.Get();
    AutoCorrect repair(g.device.Get(), shaders());
    // Odd dimensions exercise padding. Two uncovered outliers move by a
    // whole tile each inspection, reversing several times. A fresh pair
    // 10 ms later collects the result without issuing another inspection.
    constexpr unsigned w = 317, h = 179;
    constexpr UINT bind = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    std::vector<uint32_t> raw(w*h, 0xff404040u), pixels(w*h);
    auto color = [&] { return make_texture(g.device.Get(), w, h, DXGI_FORMAT_R8G8B8A8_UNORM,
                                           bind, raw.data(), w*4); };
    auto left = color(), right = color(), whole = color();
    std::vector<float> z(w*h, .02f), disp(w*h, 9.f);
    auto depth = make_texture(g.device.Get(), w, h, DXGI_FORMAT_R32_FLOAT, bind, z.data(), w*4);
    auto disparity = make_texture(g.device.Get(), w, h, DXGI_FORMAT_R32_FLOAT, bind, disp.data(), w*4);
    uint64_t id = 0;
    const auto step = [&](unsigned n, unsigned delta) {
        for (unsigned y = 0; y < h; ++y) for (unsigned x = 0; x < w; ++x) {
            uint32_t v = y*w + (x+w-delta)%w;
            v = (v^(v>>16))*0x7feb352du;
            v = (v^(v>>15))*0x846ca68bu;
            raw[y*w+x] = 0xff000000u + ((v>>24)%90)*0x10101u;
        }
        ctx->UpdateSubresource(whole.tex.Get(), 0, nullptr, raw.data(), w*4, 0);
        std::fill(pixels.begin(), pixels.end(), 0x00404040u);
        for (unsigned p : {82*w+98, 86*w+102}) pixels[p+delta] = 0x00e0e0e0u;
        Image result;
        for (int ms : {0, 10}) {
            ++id;
            ctx->UpdateSubresource(left.tex.Get(), 0, nullptr, pixels.data(), w*4, 0);
            repair.process(ctx, {whole.srv.Get(), depth.srv.Get(), nullptr, disparity.srv.Get(),
                                 left, right, id, n*130.0 + ms, 0, .015f});
            result = grab(left.tex.Get());
        }
        return result.at(98+delta,82)[0];
    };
    CHECK(step(0,0) == 224);
    CHECK(step(1,8) == 224);
    const auto first = step(2,16);
    const auto& s = repair.stats();
    if (!s.flow) {
        std::printf("    %s\n",repair.report().c_str());
        CHECK(first == 224 && s.active == 0);
        CHECK(repair.report().find("flow fixed") != std::string::npos);
        if (!use_warp()) std::printf("NOT DONE: NVOF unavailable\n");
        return;
    }
    CHECK(!use_warp() && first < 224 && s.moved == 2 && s.trials == 1);
    for (unsigned n = 3; n < 16; ++n) {
        const auto channel = step(n, n%2 ? 8 : 16);
        CHECK(channel > 64 && channel < 224);
    }
    std::printf("    %s\n",repair.report().c_str());
    CHECK(s.flow == 15 && s.transfers == 13 && s.trials == 1 && s.confirmations == 0);
    // Keep motion and colour, but replace geometry under both probes.
    for (unsigned p : {82*w+98, 86*w+102}) z[p+16] = .8f;
    ctx->UpdateSubresource(depth.tex.Get(), 0, nullptr, z.data(), w*4, 0);
    CHECK(step(16,16) == 224);
    CHECK(s.active == 0 && s.refusals[size_t(Refusal::motion)].count > 0);
}
