// The sequential output: relief on a fast screen, through shutter glasses that
// another screen makes beat. Here, what it decides without a graphics card.
#include <array>
#include <filesystem>
#include <fstream>
#include <cmath>
#include <map>
#include <random>
#include <thread>
#include <vector>

#include "apps/eye_light.h"
#include "apps/nvidia_mode.h"
#include "apps/sequential_journal.h"
#include "apps/sequential_output.h"
#include "apps/shutter_display.h"
#include "relief/colour.h"
#include "relief/embedded_hud.h"
#include "relief/interface.h"
#include <DirectXPackedVector.h>
#include "apps/vblank_clock.h"
#include "check.h"
#include "core/sequential.h"
#include "gpu_for_tests.h"

using namespace sj3d;

namespace {
constexpr double kClock = 1000.0 / 60.0014;   // the projector, in milliseconds
constexpr double kOled = kClock / 6;          // a screen locked to it

// A thread that waits for each vertical blank of a screen: woken late, never early.
struct FakeListener {
    double period, start = 1000.0, now = 1000.0;
    double wake(double late) {
        const double next = std::floor((now - start) / period) + 1;
        return now = start + next * period + late;
    }
    long long blanks() const { return (long long)std::floor((now - start) / period); }
    // How far `at` is from a true blank, in milliseconds.
    double off(double at) const {
        const double turns = (at - start) / period;
        return (turns - std::round(turns)) * period;
    }
};

// A clock that is known exactly.
Beat exact(double period, double start, double now) {
    Beat b;
    b.nominal = b.period = period;
    b.index = (long long)std::floor((now - start) / period);
    b.anchor = start + double(b.index) * period;
    b.first = start;
    b.on_time = b.anchor;
    b.known = true;
    return b;
}

struct Counts {
    int eye[3] = {};
    bool left_then_right = true, right_then_left = true;
};

// What one band is given over `refreshes` of the screen, beat by beat.
std::map<long long, Counts> play(const Shutter& s, double band, double oled_start, int refreshes,
                                 double oled_period = kOled) {
    std::map<long long, Counts> beats;
    long long before = -1;
    for (int r = 0; r < refreshes; ++r) {
        const double shown = oled_start + r * oled_period, now = shown - 2.0;
        const BandTime t = band_at(exact(oled_period, oled_start, now), exact(kClock, 100.0, now), s,
                                   shown, band);
        CHECK_MSG(t.beat >= before, "beat %lld after %lld", t.beat, before);
        before = t.beat;
        Counts& c = beats[t.beat];
        if (t.eye == Eye::Left && c.eye[1]) c.left_then_right = false;
        if (t.eye == Eye::Right && c.eye[0]) c.right_then_left = false;
        ++c.eye[int(t.eye)];
    }
    // The first and the last are cut short.
    beats.erase(beats.begin());
    beats.erase(std::prev(beats.end()));
    return beats;
}
}  // namespace

TEST(sequential_beat_follows_a_late_and_noisy_clock) {
    FakeListener screen{1000.0 / 360.008};
    Beat beat;
    beat.nominal = 1000.0 / 360;
    std::mt19937 rng(7);
    std::uniform_real_distribution<double> late(0.0, 0.15);
    long long first = 0;
    bool begun = false;
    const auto listen = [&](double until) {
        for (int i = 0; screen.now < until; ++i) {
            double by = late(rng);
            if (i % 200 == 199) by += 4.0;             // held up
            if (i % 500 == 499) by += screen.period;   // one blank not heard at all
            beat.heard(screen.wake(by));
            if (!begun) first = screen.blanks();
            begun = true;
        }
        for (int i = 0; i < 20; ++i) beat.heard(screen.wake(late(rng)));
    };
    listen(screen.start + 3000);
    CHECK(beat.known);
    CHECK_MSG(std::abs(beat.period / screen.period - 1) < 5e-5, "%.8f for %.8f", beat.period,
              screen.period);
    CHECK_MSG(std::abs(screen.off(beat.anchor)) < 0.1, "%g ms", screen.off(beat.anchor));
    CHECK_MSG(beat.index == screen.blanks() - first, "%lld for %lld", beat.index,
              screen.blanks() - first);
    listen(screen.start + 60000);
    CHECK_MSG(std::abs(beat.period / screen.period - 1) < 2e-6, "%.8f for %.8f", beat.period,
              screen.period);
    CHECK(beat.index == screen.blanks() - first);
}

TEST(sequential_beat_starts_again_when_the_rhythm_is_lost) {
    FakeListener screen{1000.0 / 360.008};
    Beat beat;
    beat.nominal = 1000.0 / 360;
    while (screen.now < screen.start + 1000) beat.heard(screen.wake(0.05));
    const long long before = beat.index;
    // The same screen, half a period away: another mode, or a beat caught wrongly.
    screen.start += screen.period * 0.5;
    const double until = screen.now + 3000;
    while (screen.now < until) beat.heard(screen.wake(0.05));
    CHECK(beat.known);
    CHECK_MSG(std::abs(screen.off(beat.anchor)) < 0.1, "%g ms", screen.off(beat.anchor));
    CHECK_MSG(before > 300 && beat.index < 1080 && beat.index > 1000, "%lld", beat.index);
}

TEST(sequential_beat_is_stale_when_the_screen_falls_silent) {
    Beat beat;
    beat.nominal = kClock;
    CHECK(!beat.fresh(0));
    for (int i = 0; i < 10; ++i) beat.heard(100.0 + i * kClock);
    const double last = 100.0 + 9 * kClock;
    CHECK(beat.fresh(last + 1.0));
    CHECK(beat.fresh(last + 19 * kClock));
    CHECK(!beat.fresh(last + 21 * kClock));
}

TEST(sequential_band_gets_its_lit_refreshes_per_opening) {
    for (int phase = 0; phase < 12; ++phase)
        for (const double band : {0.05, 0.5, 0.95})
            for (const double lit : {2.0, 1.0, 0.0}) {
                Shutter s;
                s.lit = lit;
                const int want = lit == 0 ? 3 : int(lit);
                const auto beats = play(s, band, 500.0 + phase * 0.137, 3600);
                CHECK(beats.size() >= 597);
                for (const auto& [beat, c] : beats)
                    CHECK_MSG(c.eye[0] == want && c.eye[1] == want && c.eye[2] == 6 - 2 * want,
                              "beat %lld, lit %g, band %g, phase %d: %d left, %d right, %d dark",
                              beat, lit, band, phase, c.eye[0], c.eye[1], c.eye[2]);
            }
}

// Two refreshes lit out of three suit 360 Hz. At 240 an opening has only two, and both
// lit would leave the lenses no dark one to switch in.
TEST(sequential_opening_always_keeps_a_dark_refresh) {
    const struct { double hz, kept, want; } cases[] = {
        {360, 2, 2}, {359.33, 2, 2}, {240, 2, 1}, {300, 2, 1.5}, {480, 2, 2}, {480, 3, 3}, {240, 1, 1},
        {360, 3, 2}, {240, 0, 1},     // all of them lit, kept from before
        {120, 2, 1}, {60, 2, 1}};     // too slow for a dark one: the least there is
    for (const auto& c : cases) {
        Shutter s;
        s.lit = c.kept;
        const bool changed = leave_a_dark(s, 1000.0 / c.hz, 1000.0 / 60);
        CHECK_MSG(s.lit == c.want && changed == (c.want != c.kept), "%g Hz, %g lit: %g", c.hz, c.kept, s.lit);
    }
    // Glasses that open twice per picture have half the time.
    Shutter twice;
    twice.cycles = 2;
    CHECK(leave_a_dark(twice, 1000.0 / 360, 1000.0 / 60) && twice.lit == 1);
    Shutter none;
    CHECK(!leave_a_dark(none, 0, 1000.0 / 60) && none.lit == 2);
    // At 240 Hz, what each eye is then given, wherever the two clocks have slid to.
    for (int phase = 0; phase < 12; ++phase)
        for (const double band : {0.05, 0.5, 0.95}) {
            Shutter s;
            leave_a_dark(s, kClock / 4, kClock);
            for (const auto& [beat, c] : play(s, band, 500.0 + phase * 0.31, 2400, kClock / 4))
                CHECK_MSG(c.eye[0] == 1 && c.eye[1] == 1 && c.eye[2] == 2,
                          "beat %lld, band %g, phase %d: %d left, %d right, %d dark", beat, band, phase,
                          c.eye[0], c.eye[1], c.eye[2]);
        }
}

namespace {

// What the open lens lets through: 7.3 ms, with a slope of one millisecond each way.
double through_the_lens(double from_ms, double period) {
    double sum = 0;
    for (int i = 0; i < 24; ++i) {
        const double at = from_ms + ((i + 0.5) / 24 - 0.5) * period;
        sum += std::clamp(7.3 * 0.5 + 0.5 - std::abs(at), 0.0, 1.0) * period / 24;
    }
    return sum;
}

// The light an eye receives from a row during one beat, the glasses being `wrong`
// milliseconds away from where the offset puts them.
double light_of(const Shutter& s, double slot, double row, double wrong, Eye want, double period = kOled) {
    double sum = 0;
    const Beat oled = exact(period, 500.0, 600.0), clock = exact(kClock, 500.0, 600.0);
    for (int k = 0; k < int(std::lround(kClock / period)); ++k) {
        const Fall f = fall_at(oled, clock, s, clock.anchor + slot + k * period, row);
        if (f.eye == want) sum += light_at(f.from, s.lit) * through_the_lens(f.from * period + wrong, period);
    }
    return sum;
}

}  // namespace

// Seen by the player on 18 December 2026: a line across the screen that climbs it in
// some minutes, and flickers. It is where the rounding to whole refreshes changes side.
TEST(sequential_light_has_no_edge_wherever_the_clocks_slide) {
    Shutter s;
    for (const double wrong : {0.0, 0.5, -0.5}) {
        double edge = 0, jump = 0, least = 1e9, most = 0;
        std::array<double, 97> before{};
        for (int p = 0; p <= 400; ++p)
            for (int row = 0; row <= 96; ++row) {
                const double light = light_of(s, kOled * p / 400, row / 96.0, wrong, Eye::Left);
                static double above = 0;
                if (row) edge = std::max(edge, std::abs(light - above));
                if (p) jump = std::max(jump, std::abs(light - before[row]));
                above = before[row] = light;
                least = std::min(least, light), most = std::max(most, light);
            }
        CHECK_MSG(edge < 0.01 * most, "offset wrong by %g ms: an edge of %.1f %% on the screen", wrong, 100 * edge / most);
        CHECK_MSG(jump < 0.01 * most, "offset wrong by %g ms: a jump of %.1f %% as the clocks slide", wrong, 100 * jump / most);
        CHECK_MSG(least > 0.85 * most, "offset wrong by %g ms: from %.0f %% of the light on", wrong, 100 * least / most);
    }
}

// The clocks are heard with a tremble of some hundredths of a millisecond.
TEST(sequential_light_does_not_flicker_when_the_clocks_tremble) {
    std::mt19937 rng(3);
    std::normal_distribution<double> noise(0, 0.03);
    Shutter s;
    double most = 0;
    int seen = 0;
    for (int row = 0; row < 96; ++row) {
        double before = -1;
        for (int beat = 0; beat < 200; ++beat) {
            const double light = light_of(s, 2.0 + noise(rng), (row + 0.5) / 96, 0.5, Eye::Left);
            if (before >= 0 && std::abs(light - before) > 0.03 * before) ++seen;
            most = std::max(most, std::abs(light - before) / light * (before >= 0));
            before = light;
        }
    }
    CHECK_MSG(seen == 0, "%d flickers, up to %.0f %%", seen, 100 * most);
}

// As much light for every row at every slide, and always in the middle of the opening:
// that is the offset following the clocks by itself.
TEST(sequential_light_is_always_as_much_and_centred) {
    for (const double per_beat : {6.0, 4.0})
        for (int p = 0; p < 50; ++p)
            for (const double row : {0.0, 0.31, 0.5, 1.0}) {
                Shutter s;
                const double period = kClock / per_beat;
                leave_a_dark(s, period, kClock);
                double sum[2] = {}, centre[2] = {};
                const Beat oled = exact(period, 500.0, 600.0), clock = exact(kClock, 500.0, 600.0);
                for (int k = 0; k < int(per_beat); ++k) {
                    const Fall f = fall_at(oled, clock, s, clock.anchor + period * p / 50 + k * period, row);
                    const double light = light_at(f.from, s.lit);
                    sum[int(f.eye)] += light;
                    centre[int(f.eye)] += light * f.from;
                }
                for (int eye = 0; eye < 2; ++eye)
                    CHECK_MSG(std::abs(sum[eye] - s.lit) < 1e-6 && std::abs(centre[eye]) < 1e-6,
                              "%g a beat, slide %d, row %g, eye %d: %g refreshes, %g off", per_beat, p, row, eye,
                              sum[eye], centre[eye]);
            }
}

// What is drawn, strip by strip, is what was reckoned for each row.
TEST(sequential_strips_say_the_light_of_each_row) {
    constexpr int kBands = 96, kRows = 1440;
    Shutter s;
    for (int k = 0; k < 60; ++k) {
        const Beat oled = exact(kOled, 500.0, 600.0), clock = exact(kClock, 100.3, 600.0);
        const double shown = 600.0 + k * 0.37;
        Fall falls[kBands];
        int slot[kBands];
        Strip strips[kBands];
        for (int i = 0; i < kBands; ++i) {
            falls[i] = fall_at(oled, clock, s, shown, (i + 0.5) / kBands);
            slot[i] = int(falls[i].beat & 3);
        }
        const int made = strips_of(falls, slot, kBands, kRows, s.scan, strips);
        CHECK(made >= 1 && made <= 3 && strips[0].top == 0 && strips[made - 1].bottom == kRows);
        for (int n = 0; n < made; ++n) {
            if (n) CHECK(strips[n].top == strips[n - 1].bottom);
            for (int y = strips[n].top; y < strips[n].bottom; ++y) {
                const Fall f = fall_at(oled, clock, s, shown, (y + 0.5) / kRows);
                const double light = light_at(strips[n].first + (y + 0.5) * strips[n].per_row, s.lit);
                const double want = f.eye == strips[n].eye ? light_at(f.from, s.lit) : 0;
                CHECK_MSG(std::abs(light - want) < 0.004, "row %d: %g, not %g", y, light, want);
            }
        }
    }
}

TEST(sequential_light_is_drawn_as_reckoned) {
    const Gpu& gpu = test::gpu();
    EyeLight eye(gpu.device.Get(), ShaderLibrary());
    constexpr int kWide = 64, kHigh = 360;
    std::vector<uint32_t> pixels(size_t(kWide) * kHigh);
    for (int y = 0; y < kHigh; ++y)
        for (int x = 0; x < kWide; ++x) pixels[size_t(y) * kWide + x] = 0xff000000u | uint32_t(x * 4) << 8 | 200;
    const Texture picture = make_texture(gpu.device.Get(), kWide, kHigh, DXGI_FORMAT_R8G8B8A8_UNORM,
                                         D3D11_BIND_SHADER_RESOURCE, pixels.data(), kWide * 4);
    const Texture target = make_texture(gpu.device.Get(), kWide, kHigh, DXGI_FORMAT_R8G8B8A8_UNORM,
                                        D3D11_BIND_RENDER_TARGET);
    const float grey[4] = {0.5f, 0.5f, 0.5f, 1};
    gpu.ctx->ClearRenderTargetView(target.rtv.Get(), grey);
    // Rows 30 to 330: from nothing to everything to nothing.
    const Strip strip = {30, 330, Eye::Left, 0, -2.0, 4.0 / kHigh};
    eye.begin(gpu.ctx.Get(), target.rtv.Get());
    eye.draw(gpu.ctx.Get(), picture.srv.Get(), kWide, strip, 2.0);
    gpu.ctx->OMSetRenderTargets(0, nullptr, nullptr);
    const std::vector<uint8_t> got = read_back(gpu.device.Get(), gpu.ctx.Get(), target.tex.Get());
    for (int y = 0; y < kHigh; ++y)
        for (const int x : {0, 17, 63}) {
            const uint8_t* p = &got[(size_t(y) * kWide + x) * 4];
            const bool in = y >= 30 && y < 330;
            const double share = std::pow(light_at(strip.first + (y + 0.5) * strip.per_row, 2.0), 1 / 2.2);
            CHECK_MSG(std::abs(p[0] - (in ? 200 * share : 127.5)) <= 1.0 && std::abs(p[1] - (in ? x * 4 * share : 127.5)) <= 1.0,
                      "row %d, column %d: %d and %d", y, x, p[0], p[1]);
        }
}

TEST(sequential_band_swaps_eyes_and_counts_cycles) {
    Shutter s;
    s.swapped = false;
    for (const auto& [beat, c] : play(s, 0.5, 500.0, 600)) CHECK(c.left_then_right);
    s.swapped = true;
    for (const auto& [beat, c] : play(s, 0.5, 500.0, 600)) CHECK(c.right_then_left);
    const size_t once = play(s, 0.5, 500.0, 3600).size();
    s.cycles = 2;
    s.lit = 1;
    const auto twice = play(s, 0.5, 500.0, 3600);
    CHECK_MSG(twice.size() >= 2 * once && twice.size() <= 2 * once + 2, "%zu for %zu",
              twice.size(), once);
    for (const auto& [beat, c] : twice) CHECK(c.eye[0] == 1 && c.eye[1] == 1 && c.eye[2] == 1);
}

TEST(sequential_band_low_on_the_screen_is_later) {
    Shutter s;
    s.scan = 0.9;
    const Beat oled = exact(kOled, 500.0, 600.0), clock = exact(kClock, 100.0, 600.0);
    // The refresh time at which a band passes into the next beat.
    const auto passes = [&](double band) {
        const long long from = band_at(oled, clock, s, 600.0, band).beat;
        double shown = 600.0;
        while (band_at(oled, clock, s, shown, band).beat == from) shown += 0.001;
        return shown;
    };
    const double apart = passes(0.05) - passes(0.95);
    CHECK_MSG(std::abs(apart - 0.9 * 0.9 * kOled) < 0.01, "%g ms", apart);
}

TEST(sequential_next_refresh_is_never_the_one_about_to_pass) {
    const Beat oled = exact(kOled, 500.0, 700.0);
    for (double now = 700.0; now < 700.0 + 3 * kOled; now += 0.01) {
        const double shown = next_refresh(oled, now);
        CHECK_MSG(shown - now > 0.4 - 1e-9 && shown - now <= kOled + 0.4 + 1e-9, "%g ms ahead",
                  shown - now);
        const double turns = (shown - 500.0) / kOled;
        CHECK(std::abs(turns - std::round(turns)) < 1e-6);
    }
}

TEST(sequential_lock_starts_flat_and_needs_a_steady_second) {
    Lock lock;
    CHECK(!lock.relief());
    for (double now = 0; now < 990; now += 2.78) lock.observe(now, true, true, 0.02);
    CHECK(!lock.relief());
    for (double now = 990; now < 1100; now += 2.78) lock.observe(now, true, true, 0.02);
    CHECK(lock.relief());
}

TEST(sequential_lock_waits_for_a_measured_slide) {
    Lock lock;
    for (double now = 0; now < 3000; now += 2.78) lock.observe(now, true, false, 0.0);
    CHECK(!lock.relief());
}

TEST(sequential_lock_ignores_a_tenth_of_a_millisecond_per_second) {
    Lock lock;
    for (double now = 0; now < 5000; now += 2.78) lock.observe(now, true, true, 0.1);
    CHECK(lock.relief());
    // A burst that does not last.
    for (double now = 5000; now < 6500; now += 2.78) lock.observe(now, true, true, 1.2);
    CHECK(lock.relief());
    for (double now = 6500; now < 9000; now += 2.78) lock.observe(now, true, true, -0.1);
    CHECK(lock.relief());
}

TEST(sequential_lock_goes_flat_after_two_drifting_seconds) {
    Lock lock;
    for (double now = 0; now < 2000; now += 2.78) lock.observe(now, true, true, 0.0);
    CHECK(lock.relief());
    for (double now = 2000; now < 3900; now += 2.78) lock.observe(now, true, true, -1.9);
    CHECK(lock.relief());
    for (double now = 3900; now < 4100; now += 2.78) lock.observe(now, true, true, -1.9);
    CHECK(!lock.relief());
    // And comes back by itself.
    for (double now = 4100; now < 5200; now += 2.78) lock.observe(now, true, true, 0.0);
    CHECK(lock.relief());
}

TEST(sequential_lock_goes_flat_at_once_without_a_clock) {
    Lock lock;
    for (double now = 0; now < 2000; now += 2.78) lock.observe(now, true, true, 0.0);
    CHECK(lock.relief());
    lock.observe(2003, false, true, 0.0);
    CHECK(!lock.relief());
    lock.observe(2006, true, true, 0.0);
    CHECK(!lock.relief());
}

TEST(sequential_lock_is_flat_again_after_a_restart) {
    Lock lock;
    for (double now = 0; now < 2000; now += 2.78) lock.observe(now, true, true, 0.0);
    lock.restart();
    CHECK(!lock.relief());
    for (double now = 2000; now < 2900; now += 2.78) lock.observe(now, true, true, 0.0);
    CHECK(!lock.relief());
}

TEST(sequential_slide_reads_a_drift_and_none) {
    const auto read = [](double oled_period) {
        Slide slide;
        CHECK(!slide.ready());
        for (double now = 200.0; now < 3200.0; now += oled_period) {
            const Beat oled = exact(oled_period, 150.0, now), clock = exact(kClock, 100.0, now);
            slide.sample(now, place_of(oled, clock), oled.period);
            if (now < 1100.0) CHECK(!slide.ready());
        }
        CHECK(slide.ready());
        return slide.per_second();
    };
    const double loose = read(1000.0 / 359.33), locked = read(kOled);
    CHECK_MSG(std::abs(loose) > 1.7 && std::abs(loose) < 2.1, "%g ms/s", loose);
    CHECK_MSG(std::abs(locked) < 0.05, "%g ms/s", locked);
    Slide slide;
    slide.sample(0, 0.1, kOled);
    slide.sample(1500, 0.1, kOled);
    CHECK(slide.ready());
    slide.restart();
    CHECK(!slide.ready());
}

TEST(sequential_slide_is_not_fooled_by_anchors_that_tremble) {
    Slide slide;
    std::mt19937 rng(3);
    std::uniform_real_distribution<double> tremble(-0.06, 0.06);
    for (double now = 0; now < 4000.0; now += kOled) {
        double place = 1.3 + tremble(rng);
        slide.sample(now, place, kOled);
    }
    CHECK_MSG(std::abs(slide.per_second()) < 0.1, "%g ms/s", slide.per_second());
}

TEST(sequential_slots_give_one_pair_to_a_whole_beat) {
    PairSlots slots;
    const auto publish = [&] {
        const int free = slots.take_free();
        CHECK(free >= 0);
        slots.publish(free);
        return free;
    };
    int slot[4];
    const auto all = [&](long long a, long long b, long long c, long long d, int want) {
        const long long beat[4] = {a, b, c, d};
        slots.assign(beat, slot, 4);
        for (int i = 0; i < 4; ++i)
            CHECK_MSG(slot[i] == want, "band %d in beat %lld shows %d, not %d", i, beat[i], slot[i], want);
    };
    const int first = publish();
    all(1, 1, 1, 1, first);
    // The beat passes up the screen over two refreshes, and a pair arrives between
    // them: the picture must not be cut in two for the whole beat.
    all(1, 1, 2, 2, first);
    const int second = publish();
    all(2, 2, 2, 2, first);
    {
        const long long beat[4] = {2, 2, 3, 3};
        slots.assign(beat, slot, 4);
        CHECK(slot[0] == first && slot[1] == first && slot[2] == second && slot[3] == second);
    }
    const int third = publish();
    CHECK(third != first && third != second);
    all(3, 3, 3, 3, second);
    // A thread held up: the count jumps, every band takes the newest pair.
    all(9, 9, 9, 9, third);
}

TEST(sequential_slots_never_hand_out_a_pair_still_shown) {
    constexpr int kBands = 96;
    PairSlots slots;
    std::mt19937 rng(11);
    long long beat[kBands] = {};
    int slot[kBands];
    std::fill(slot, slot + kBands, -1);
    slots.assign(beat, slot, kBands);
    for (int i = 0; i < kBands; ++i) CHECK(slot[i] == -1);   // nothing was ever published
    std::map<long long, int> of_beat;
    long long whole = 0;   // the beat the top of the screen is in
    int passed = 0;        // bands, from the bottom, already in the next one
    int latest = -1, handed = 0;
    for (int turn = 0; turn < 10000; ++turn) {
        if (rng() % 3 == 0) {
            const int free = slots.take_free();
            if (free >= 0) {
                ++handed;
                CHECK(free < PairSlots::kSlots && free != latest);
                for (int i = 0; i < kBands; ++i)
                    CHECK_MSG(slot[i] != free, "slot %d is shown by band %d", free, i);
                if (rng() % 8) slots.publish(latest = free);
            }
        }
        // The beat passes up the screen; a thread held up makes the count jump.
        passed += int(rng() % (kBands + 1));
        if (passed >= kBands) {
            whole += 1 + (rng() % 40 == 0 ? rng() % 12 : 0);
            passed = int(rng() % (kBands / 2));
        }
        for (int i = 0; i < kBands; ++i) beat[i] = whole + (i >= kBands - passed ? 1 : 0);
        slots.assign(beat, slot, kBands);
        for (int i = 0; i < kBands; ++i) {
            const auto [known, fresh] = of_beat.try_emplace(beat[i], slot[i]);
            CHECK_MSG(known->second == slot[i], "beat %lld shows pairs %d and %d", beat[i],
                      known->second, slot[i]);
        }
    }
    CHECK_MSG(handed > 1000, "%d", handed);
}

TEST(sequential_slots_refuse_when_every_pair_is_in_use) {
    PairSlots slots;
    int slot[2];
    // Two beats on the screen, each with its pair, and two more pairs published
    // since: the second cannot be written, there is nowhere left.
    slots.publish(slots.take_free());
    const long long one[2] = {1, 1};
    slots.assign(one, slot, 2);
    slots.publish(slots.take_free());
    const long long two[2] = {1, 2};
    slots.assign(two, slot, 2);
    CHECK(slot[0] != slot[1]);
    const int third = slots.take_free();
    CHECK(third >= 0 && third != slot[0] && third != slot[1]);
    slots.publish(third);
    const int fourth = slots.take_free();
    CHECK(fourth >= 0 && fourth != third && fourth != slot[0] && fourth != slot[1]);
    slots.publish(fourth);
    CHECK(slots.take_free() == third);   // published but never shown: it may be written over
    const long long three[2] = {2, 3};
    slots.assign(three, slot, 2);
    CHECK(slot[1] == fourth);
}

TEST(sequential_beat_is_not_fooled_by_a_screen_that_answers_at_once) {
    Beat beat;
    beat.nominal = kClock;
    double now = 100.0;
    for (int i = 0; i < 60; ++i) beat.heard(now += kClock);
    CHECK(beat.fresh(now + 1.0));
    // A screen asleep, or gone behind a link that stays up: the wait for its blank
    // returns at once, again and again.
    const double asleep = now;
    bool stale_in_time = false;
    while (now < asleep + 2000.0) {
        beat.heard(now += 1.3);
        if (now > asleep + 400.0 && !beat.fresh(now)) stale_in_time = true;
        if (now > asleep + 400.0) CHECK_MSG(!beat.fresh(now), "fresh %g ms after the last true blank", now - asleep);
    }
    CHECK(stale_in_time);
    // The screen comes back.
    for (int i = 0; i < 120; ++i) beat.heard(now += kClock);
    CHECK(beat.fresh(now + 1.0));
}

TEST(sequential_variable_refresh_is_asked_of_the_driver) {
    // No such screen: nothing is known, and nothing is claimed.
    const VariableRefresh none = VariableRefreshWatch(L"\\\\.\\NOSUCHSCREEN").look();
    CHECK(!none.known && !none.on());
    MONITORINFOEXW info = {};
    info.cbSize = sizeof info;
    const POINT origin = {0, 0};
    if (!GetMonitorInfoW(MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY), &info)) return;
    const VariableRefreshWatch watch(info.szDevice);
    const VariableRefresh first = watch.look(), again = watch.look();
    std::printf("    variable refresh on the main screen: %s\n", first.text().c_str());
    CHECK(first.known == again.known && first.possible == again.possible);
    // A screen that cannot do it is never said to be doing it.
    if (first.known && !first.possible) CHECK(!first.on());
}

TEST(sequential_picture_ahead_is_for_the_refresh_it_will_be_seen_at) {
    Beat oled;
    oled.nominal = oled.period = 2.0, oled.anchor = oled.first = 100.0, oled.known = true;
    const auto near_to = [](double a, double b) { return std::abs(a - b) < 1e-9; };
    // One picture at a time: the next refresh, as before.
    CHECK(near_to(refresh_due(oled, 100.1, -1, true, 1), 102.0));
    // Three ahead: two others are already waiting for the refreshes in between.
    CHECK(near_to(refresh_due(oled, 100.1, -1, true, 3), 106.0));
    CHECK(near_to(refresh_due(oled, 102.1, 106.0, true, 3), 108.0));
    // The thread was held up past a refresh and finds two places free: the first
    // picture takes the place after the last one asked for, and so does the second.
    CHECK(near_to(refresh_due(oled, 106.2, 108.0, false, 3), 110.0));
    CHECK(near_to(refresh_due(oled, 106.3, 110.0, false, 3), 112.0));
    // Nothing waits any more: never a refresh that has gone by.
    CHECK(near_to(refresh_due(oled, 121.0, 110.0, false, 3), 122.0));
    // A picture stayed one refresh too long: the queue has slipped by one, and the
    // next picture is again for the refresh it will really be seen at.
    CHECK(near_to(refresh_due(oled, 106.1, 108.0, true, 3), 112.0));
}
TEST(sequential_way_to_the_screen_is_made_up_for) {
    Landing way;
    CHECK(!way.known() && way.correction() == 0);
    // Windows composes: every picture is seen two refreshes after the one meant.
    for (int i = 0; i < Landing::kSeen; ++i) way.observe(2);
    CHECK(way.known() && way.lag() == 2 && way.correction() == 0);
    // A card that is late now and then moves nothing.
    for (int i = 0; i < 400; ++i) way.observe(i % 4 ? 2 : 3);
    CHECK_MSG(way.lag() == 2, "%d after a few late pictures", way.lag());
    // Windows gives the window a plane of its own: the pictures come at once.
    for (int i = 0; i < 2 * Landing::kSeen; ++i) way.observe(0);
    CHECK_MSG(way.lag() == 0 && way.correction() == -2, "%d once straight", way.lag());
    // What cannot be is left out, and a new start knows nothing.
    for (int i = 0; i < 400; ++i) way.observe(i % 2 ? -3 : 40);
    CHECK(way.lag() == 0);
    way.restart();
    CHECK(!way.known());
}
// A card that has too much to do makes one picture in four late: 2442 of 3313 were seen
// straight away, and not made up for, they all fell two refreshes before their moment.
TEST(sequential_way_to_the_screen_is_believed_from_more_than_half) {
    Landing way;
    for (int i = 0; i < Landing::kSeen; ++i) way.observe(i % 10 < 7 ? 0 : 1);
    CHECK_MSG(way.known() && way.lag() == 0 && way.correction() == -2, "lag %d", way.lag());
    // Half and half speaks for neither: what was believed stays.
    for (int i = 0; i < 4 * Landing::kSeen; ++i) way.observe(i % 2 ? 2 : 3);
    CHECK_MSG(way.lag() == 0, "lag %d", way.lag());
}

TEST(sequential_output_gives_up_the_straight_way_only_to_a_refresh_that_varies_under_it) {
    // Seen: the game had the screen in variable refresh before the output came in
    // front of it, and never again once the output was there.
    StraightWay way;
    CHECK(!way.give_up(true, 0));
    CHECK(!way.give_up(true, 300));
    for (int i = 0; i < 5; ++i) CHECK(!way.give_up(false, 2000));
    // One look is not enough, nor two with a steady one in between.
    CHECK(!way.give_up(true, 2000));
    CHECK(!way.give_up(false, 2000));
    CHECK(!way.give_up(true, 2000));
    // Hidden meanwhile: what was seen before does not count.
    CHECK(!way.give_up(true, 100));
    CHECK(!way.give_up(true, 2000));
    CHECK(way.give_up(true, 2000));
}
TEST(sequential_output_window_covers_its_screen_but_under_variable_refresh) {
    CHECK(rows_of_output(1440, false) == 1440);
    CHECK(rows_of_output(1440, true) == 1439);
    CHECK(rows_of_output(1, true) == 1);
}

TEST(sequential_beat_counts_the_times_it_lost_its_screen) {
    Beat beat;
    beat.nominal = kOled;
    double now = 100.0;
    for (int i = 0; i < 400; ++i) beat.heard(now += kOled);
    CHECK(beat.restarts == 0);
    // The screen is shown another way and its blanks move: the beat is caught again.
    for (int moves = 1; moves <= 2; ++moves) {
        now += 0.4 * kOled;
        for (int i = 0; i < 100; ++i) beat.heard(now += kOled);
        CHECK_MSG(beat.restarts == moves, "%lld after %d moves", beat.restarts, moves);
    }
}

TEST(sequential_beat_length_follows_the_cycles) {
    Shutter s;
    CHECK(std::abs(beat_ms(kClock, s) - kClock) < 1e-12);
    s.cycles = 2;
    CHECK(std::abs(beat_ms(kClock, s) - kClock / 2) < 1e-12);
}

TEST(sequential_shutter_file_round_trip_and_bounds) {
    const Shutter first;
    CHECK(first.offset_ms == 1.5 && first.lit == 2.0 && first.scan == 0.5 && first.swapped &&
          first.cycles == 1);
    Shutter s;
    s.offset_ms = -2.3;
    s.lit = 1.5;
    s.scan = 0.85;
    s.swapped = false;
    s.cycles = 2;
    const Shutter back = from_ini(to_ini(s));
    CHECK(std::abs(back.offset_ms + 2.3) < 1e-9 && back.lit == 1.5 && back.scan == 0.85 &&
          !back.swapped && back.cycles == 2);
    const Shutter empty = from_ini("");
    CHECK(empty.offset_ms == 1.5 && empty.lit == 2.0 && empty.swapped);
    const Shutter torn = from_ini("offset_ms=\nlit=abc\n\x01\x02=7\nscan 0.3\ncycles=2\r\n; note\n");
    CHECK(torn.offset_ms == 1.5 && torn.lit == 2.0 && torn.scan == 0.5 && torn.cycles == 2);
    const Shutter wild = from_ini("lit=9\nscan=-3\ncycles=0\noffset_ms=1e9\nswapped=0\n");
    CHECK(wild.lit == 3.0 && wild.scan == 0.0 && wild.cycles == 1 && !wild.swapped);
    CHECK_MSG(std::abs(wild.offset_ms) <= 50.0, "%g", wild.offset_ms);
    const Shutter nan = from_ini("lit=nan\nscan=inf\n");
    CHECK(nan.lit == 2.0 && nan.scan <= 1.0 && nan.scan >= 0.0);
}

TEST(sequential_simulated_clock_is_exact_and_fresh) {
    const auto clock = VBlankClock::simulated(kClock);
    CHECK(clock->listening());
    Sleep(60);
    const double now = clock_ms();
    const Beat beat = clock->now();
    CHECK(beat.known && beat.fresh(now));
    CHECK(beat.period == kClock);
    CHECK_MSG(beat.anchor <= now + 0.01 && now - beat.anchor < kClock + 0.5, "%g ms ago",
              now - beat.anchor);
    CHECK_MSG(beat.index >= 3 && beat.index <= 6, "%lld", beat.index);
    Sleep(40);
    const Beat later = clock->now();
    const double turns = (later.anchor - beat.anchor) / kClock;
    CHECK(std::abs(turns - std::round(turns)) < 1e-6);
    CHECK(later.index - beat.index == std::llround(turns));
}

TEST(sequential_vblank_clock_hears_the_main_screen) {
    if (test::use_warp()) {
        std::printf("    (skipped: needs a screen)\n");
        return;
    }
    MONITORINFOEXW info = {};
    info.cbSize = sizeof info;
    DEVMODEW mode = {};
    mode.dmSize = sizeof mode;
    const POINT origin = {0, 0};
    if (!GetMonitorInfoW(MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY), &info) ||
        !EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode) ||
        mode.dmDisplayFrequency < 20) {
        std::printf("    (skipped: no screen)\n");
        return;
    }
    const double period = 1000.0 / double(mode.dmDisplayFrequency);
    VBlankClock clock(info.szDevice, period, 0.05);
    Sleep(1500);
    const Beat beat = clock.now();
    CHECK(clock.listening());
    CHECK(beat.known && beat.fresh(clock_ms()));
    CHECK_MSG(std::abs(beat.period / period - 1) < 0.01, "%g ms for %g", beat.period, period);
    CHECK_MSG(double(beat.index) > 1200.0 / period && double(beat.index) < 1600.0 / period, "%lld blanks",
              beat.index);
}

TEST(sequential_vblank_clock_without_a_screen_stays_silent) {
    const double began = clock_ms();
    {
        VBlankClock clock(L"\\\\.\\NOSUCHSCREEN", kClock, 0.2);
        Sleep(300);
        CHECK(!clock.listening());
        CHECK(!clock.now().known);
    }
    CHECK_MSG(clock_ms() - began < 1500, "%g ms to leave", clock_ms() - began);
}

namespace {

// A small window that takes neither the keyboard nor the foreground.
struct TestWindow {
    HWND handle = nullptr;
    TestWindow() {
        WNDCLASSW c = {};
        c.lpfnWndProc = DefWindowProcW;
        c.hInstance = GetModuleHandleW(nullptr);
        c.lpszClassName = L"sj3d_sequential_test";
        RegisterClassW(&c);
        handle = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, c.lpszClassName, L"", WS_POPUP,
                                 40, 40, 640, 360, nullptr, nullptr, c.hInstance, nullptr);
        ShowWindow(handle, SW_SHOWNOACTIVATE);
        pump();
    }
    ~TestWindow() { DestroyWindow(handle); }
    static void pump() {
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
    }
};

Texture plain(int width, int height, uint32_t rgba) {
    const std::vector<uint32_t> pixels(size_t(width) * height, rgba);
    return make_texture(test::gpu().device.Get(), uint32_t(width), uint32_t(height),
                        DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_SHADER_RESOURCE, pixels.data(),
                        uint32_t(width) * 4);
}

std::unique_ptr<SequentialOutput> output_on(const TestWindow& window) {
    return std::make_unique<SequentialOutput>(test::gpu().device.Get(), window.handle, 640, 360,
                                              VBlankClock::simulated(1000.0 / 360),
                                              VBlankClock::simulated(1000.0 / 60), Shutter{});
}

// Gives a pair at each beat for a while; how many beats were heard.
int feed(SequentialOutput& out, const Texture& left, const Texture& right, double ms) {
    int beats = 0;
    for (const double until = clock_ms() + ms; clock_ms() < until;) {
        TestWindow::pump();
        if (WaitForSingleObject(out.beat(), 20) != WAIT_OBJECT_0) continue;
        ++beats;
        out.update(test::gpu().ctx.Get(), left.srv.Get(), right.srv.Get());
    }
    return beats;
}

void idle(double ms) {
    for (const double until = clock_ms() + ms; clock_ms() < until; Sleep(5)) TestWindow::pump();
}

// Keeps the card from doing what the engine asks of it, until opened: what a game does
// that has the card to itself.
struct ShutCard {
    Gpu other = make_gpu(false);
    ComPtr<ID3D11Fence> gate, opener;
    ShutCard() {
        Gpu& engine = test::gpu();
        HANDLE shared = nullptr;
        check(engine.device->CreateFence(0, D3D11_FENCE_FLAG_SHARED, IID_PPV_ARGS(&gate)), "gate");
        check(gate->CreateSharedHandle(nullptr, GENERIC_ALL, nullptr, &shared), "gate");
        check(other.device->OpenSharedFence(shared, IID_PPV_ARGS(&opener)), "gate");
        CloseHandle(shared);
        check(engine.ctx->Wait(gate.Get(), 1), "gate");
    }
    ~ShutCard() { open(); }
    void open() {
        other.ctx->Signal(opener.Get(), 1);
        other.ctx->Flush();
    }
};

bool no_screen() {
    if (!test::use_warp() && GetSystemMetrics(SM_CMONITORS) > 0) return false;
    std::printf("    (skipped: needs a graphics card and a screen)\n");
    return true;
}

}  // namespace

TEST(sequential_output_presents_and_takes_pairs) {
    if (no_screen()) return;
    const TestWindow window;
    const auto out = output_on(window);
    const Texture red = plain(640, 360, 0xff0000ffu), blue = plain(640, 360, 0xffff0000u);
    const int beats = feed(*out, red, blue, 1500);
    const SequentialStats s = out->stats();
    CHECK_MSG(!out->failed(), "%s", out->failure().c_str());
    CHECK_MSG(beats >= 30, "%d beats", beats);
    CHECK_MSG(s.pictures > 60, "%lld pictures", s.pictures);
    CHECK_MSG(s.pairs > 30 && s.pairs <= beats, "%lld pairs for %d beats", s.pairs, beats);
    CHECK_MSG(std::abs(s.oled_hz - 360) < 0.01 && std::abs(s.clock_hz - 60) < 0.01, "%g and %g Hz",
              s.oled_hz, s.clock_hz);
    // What the journal needs to say why there is no relief.
    CHECK_MSG(s.stale == 0 && s.oled_restarts == 0, "%lld turns without clocks, %lld restarts", s.stale,
              s.oled_restarts);
    CHECK_MSG(s.shown_ms > 1000 && s.shown_ms < 2500, "%g ms shown", s.shown_ms);
}

// At times Windows serves the program in front before every ordinary priority, 1 to 15: a
// game that fills the card then kept each copy of ours for a whole picture of its own, and the
// glasses opened on the other eye's. From 16 on, ours goes first.
TEST(sequential_output_goes_before_the_program_in_front) {
    if (no_screen()) return;
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC card = {};
    check(test::gpu().device.As(&dxgi), "device");
    check(dxgi->GetAdapter(&adapter), "card");
    check(adapter->GetDesc(&card), "card");
    const TestWindow window;
    const auto out = output_on(window);
    CHECK_MSG(out->gpu_priority() == (card.VendorId == 0x8086 ? 7 : 16), "priority %d",
              out->gpu_priority());
}

// The engine also reads the game, its window and its keys: whatever the card is busy
// with, handing a pair over costs it nothing, and it is asked for the next one only once
// the card is done with this one. Asked earlier, the card would fall further behind.
TEST(sequential_output_never_holds_the_engine) {
    if (no_screen()) return;
    const TestWindow window;
    const auto out = output_on(window);
    const Texture red = plain(640, 360, 0xff0000ffu), blue = plain(640, 360, 0xffff0000u);
    feed(*out, red, blue, 300);
    idle(100);
    const SequentialStats before = out->stats();
    ShutCard card;
    SetEvent(out->beat());   // a beat that came while this pair was being drawn
    const double began = clock_ms();
    out->update(test::gpu().ctx.Get(), red.srv.Get(), blue.srv.Get());
    const double held = clock_ms() - began;
    CHECK_MSG(held < 5, "the engine was held for %g ms", held);
    CHECK_MSG(WaitForSingleObject(out->beat(), 200) == WAIT_TIMEOUT, "another pair was asked for");
    const SequentialStats shut = out->stats();
    CHECK_MSG(shut.pairs == before.pairs, "%lld pairs shown before the card made them", shut.pairs - before.pairs);
    CHECK_MSG(shut.pictures > before.pictures + 10, "%lld pictures meanwhile", shut.pictures - before.pictures);
    // One given all the same is let go.
    out->update(test::gpu().ctx.Get(), red.srv.Get(), blue.srv.Get());
    CHECK_MSG(out->stats().dropped == before.dropped + 1, "%lld let go", out->stats().dropped - before.dropped);
    card.open();
    CHECK_MSG(WaitForSingleObject(out->beat(), 200) == WAIT_OBJECT_0, "the next pair was not asked for");
    idle(50);
    CHECK_MSG(out->stats().pairs == before.pairs + 1, "%lld pairs shown after", out->stats().pairs - before.pairs);
    CHECK_MSG(!out->failed(), "%s", out->failure().c_str());
}

// Put away while the card was still at a pair: that pair does not bring the output back.
TEST(sequential_output_put_away_forgets_the_pair_under_way) {
    if (no_screen()) return;
    const TestWindow window;
    const auto out = output_on(window);
    const Texture red = plain(640, 360, 0xff0000ffu), blue = plain(640, 360, 0xffff0000u);
    feed(*out, red, blue, 200);
    {
        ShutCard card;
        out->update(test::gpu().ctx.Get(), red.srv.Get(), blue.srv.Get());
        out->suspend();
    }
    idle(200);
    CHECK(!out->showing());
    const long long parked = out->stats().pairs;
    out->update(test::gpu().ctx.Get(), red.srv.Get(), blue.srv.Get());
    for (int i = 0; i < 100 && !out->showing(); ++i) idle(5);
    CHECK(out->showing());
    CHECK_MSG(out->stats().pairs == parked + 1, "%lld pairs", out->stats().pairs - parked);
}

// Refreshes lit whole, as they were: kept to compare with the glasses on.
TEST(sequential_output_still_cuts_hard_when_asked) {
    if (no_screen()) return;
    const TestWindow window;
    SequentialOutput out(test::gpu().device.Get(), window.handle, 640, 360, VBlankClock::simulated(1000.0 / 360),
                         VBlankClock::simulated(1000.0 / 60), Shutter{}, SequentialOutput::kAhead, false);
    const Texture red = plain(640, 360, 0xff0000ffu), blue = plain(640, 360, 0xffff0000u);
    feed(out, red, blue, 2500);
    CHECK(out.stats().relief && out.stats().pairs > 60);
    CHECK_MSG(!out.failed(), "%s", out.failure().c_str());
}

TEST(sequential_output_shows_a_card_for_the_glasses) {
    if (no_screen()) return;
    const TestWindow window;
    const auto out = output_on(window);
    const Texture red = plain(640, 360, 0xff0000ffu), blue = plain(640, 360, 0xffff0000u);
    CHECK(!out->card());
    feed(*out, red, blue, 300);
    out->show_card(true);
    const long long before = out->stats().pictures;
    feed(*out, red, blue, 500);
    CHECK(out->card());
    CHECK_MSG(!out->failed(), "%s", out->failure().c_str());
    CHECK_MSG(out->stats().pictures > before + 60, "%lld pictures with the card", out->stats().pictures - before);
    out->show_card(false);
    feed(*out, red, blue, 200);
    CHECK(!out->card() && !out->failed());
}

TEST(sequential_output_tells_how_far_apart_its_eyes_are) {
    if (no_screen()) return;
    const TestWindow window;
    const auto out = output_on(window);
    const Texture red = plain(640, 360, 0xff0000ffu), blue = plain(640, 360, 0xffff0000u);
    feed(*out, red, blue, 300);
    CHECK_MSG(out->stats().eyes_apart < 0, "%g without being asked", out->stats().eyes_apart);
    out->probe(true);
    feed(*out, red, blue, 1300);
    // Red against blue: two channels of three differ by everything.
    CHECK_MSG(std::abs(out->stats().eyes_apart - 170.0) < 1.0, "%g between red and blue", out->stats().eyes_apart);
    feed(*out, red, red, 1300);
    CHECK_MSG(out->stats().eyes_apart >= 0 && out->stats().eyes_apart < 0.01, "%g between red and red",
              out->stats().eyes_apart);
}

// Finding out does not hold the engine either: the card answers when it can.
TEST(sequential_output_tells_it_without_holding_the_engine) {
    if (no_screen()) return;
    const TestWindow window;
    const auto out = output_on(window);
    const Texture red = plain(640, 360, 0xff0000ffu), blue = plain(640, 360, 0xffff0000u);
    out->probe(true);
    ShutCard card;
    std::thread later([&] { Sleep(300); card.open(); });
    const double began = clock_ms();
    out->update(test::gpu().ctx.Get(), red.srv.Get(), blue.srv.Get());
    const double held = clock_ms() - began;
    later.join();
    CHECK_MSG(held < 5, "the engine was held for %g ms", held);
    feed(*out, red, blue, 300);
    CHECK_MSG(std::abs(out->stats().eyes_apart - 170.0) < 1.0, "%g between red and blue", out->stats().eyes_apart);
}

TEST(sequential_picture_kept_too_long_is_counted_by_its_refreshes) {
    const double period = 1000.0 / 360;
    // On time, give or take: one refresh, no hitch.
    CHECK(refreshes_kept(period, period) == 1);
    CHECK(refreshes_kept(period * 1.49, period) == 1);
    CHECK(refreshes_kept(period * 0.2, period) == 1);
    // A hitch from one refresh and a half on, as it always was counted.
    CHECK(refreshes_kept(period * 1.51, period) == 2);
    CHECK(refreshes_kept(period * 2.4, period) == 2);
    CHECK(refreshes_kept(period * 2.6, period) == 3);
    CHECK(refreshes_kept(period * 9.0, period) == 9);
    // No beat known: nothing to count against.
    CHECK(refreshes_kept(5.0, 0.0) == 1);
}

TEST(sequential_window_goes_back_above_a_window_that_covers_it) {
    if (GetSystemMetrics(SM_CMONITORS) <= 0) return;
    // Two windows that stay on top, as the output's and a game's that takes the top
    // when it is played.
    const auto make = [] {
        const HWND h = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"STATIC", L"",
                                       WS_POPUP, 40, 40, 200, 200, nullptr, nullptr, nullptr, nullptr);
        ShowWindow(h, SW_SHOWNOACTIVATE);
        return h;
    };
    const HWND output = make(), game = make();
    SetWindowPos(game, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    CHECK_MSG(window_above(output).find("Static of process") != std::string::npos, "above: '%s'",
              window_above(output).c_str());
    CHECK(window_above(game).empty());
    raise_window(output);
    CHECK_MSG(window_above(output).empty(), "still under '%s'", window_above(output).c_str());
    CHECK(!window_above(game).empty());
    // A window that is hidden covers nothing.
    ShowWindow(output, SW_HIDE);
    CHECK(window_above(game).empty());
    DestroyWindow(output);
    DestroyWindow(game);
}

TEST(sequential_output_card_needs_no_game) {
    if (no_screen()) return;
    const TestWindow window;
    const auto out = output_on(window);
    // No pair was ever given: nothing is shown, until the card is asked for.
    out->suspend();
    idle(200);
    CHECK(!out->showing() && out->stats().pictures == 0);
    out->show_card(true);
    idle(600);
    CHECK(out->showing());
    CHECK_MSG(!out->failed(), "%s", out->failure().c_str());
    CHECK_MSG(out->stats().pictures > 100, "%lld pictures of the card", out->stats().pictures);
}

TEST(sequential_output_takes_eyes_of_another_size) {
    if (no_screen()) return;
    const TestWindow window;
    const auto out = output_on(window);
    const Texture small_l = plain(320, 180, 0xff00ff00u), small_r = plain(320, 180, 0xff0000ffu);
    const Texture large_l = plain(1280, 720, 0xff00ffffu), large_r = plain(1280, 720, 0xffff00ffu);
    feed(*out, small_l, small_r, 300);
    feed(*out, large_l, large_r, 300);
    idle(100);   // the last pair given is finished by the card
    // Two eyes that do not agree are not shown at all.
    const long long before = out->stats().pairs;
    out->update(test::gpu().ctx.Get(), small_l.srv.Get(), large_r.srv.Get());
    CHECK(out->stats().pairs == before);
    CHECK_MSG(!out->failed(), "%s", out->failure().c_str());
    CHECK(out->stats().pairs > 10);
}

TEST(sequential_output_keeps_going_without_new_pairs) {
    if (no_screen()) return;
    const TestWindow window;
    const auto out = output_on(window);
    const Texture red = plain(640, 360, 0xff0000ffu), blue = plain(640, 360, 0xffff0000u);
    feed(*out, red, blue, 200);
    idle(100);   // the last pair given is finished by the card
    const SequentialStats before = out->stats();
    idle(1000);
    const SequentialStats after = out->stats();
    CHECK(after.pairs == before.pairs);
    CHECK_MSG(after.pictures > before.pictures + 40, "%lld then %lld", before.pictures, after.pictures);
    CHECK_MSG(!out->failed(), "%s", out->failure().c_str());
}

TEST(sequential_output_goes_to_relief_then_flat_on_suspend) {
    if (no_screen()) return;
    const TestWindow window;
    const auto out = output_on(window);
    const Texture red = plain(640, 360, 0xff0000ffu), blue = plain(640, 360, 0xffff0000u);
    raise_window(window.handle);
    feed(*out, red, blue, 600);
    CHECK(!out->stats().relief);   // flat at first
    // When a picture is seen only matters once the two eyes differ.
    const auto told = [&] {
        const SequentialStats s = out->stats();
        return s.landed[0] + s.landed[1] + s.landed[2] + s.landed[3];
    };
    CHECK_MSG(told() == 0, "%lld pictures told while flat", told());
    feed(*out, red, blue, 2000);
    CHECK(out->stats().relief);
    // Windows hardly tells when a window's pictures are seen while another covers it: one
    // is left over this one by whoever is at the screen, and there is nothing to count.
    if (window_above(window.handle).empty())
        CHECK_MSG(told() > 30, "%lld pictures told in relief", told());
    else
        std::printf("    (the test's window is covered: %lld pictures told)\n", told());
    CHECK_MSG(std::abs(out->stats().slide) < 0.2, "%g ms/s", out->stats().slide);
    out->suspend();
    CHECK(!out->stats().relief);
    const long long parked = out->stats().pictures;
    // The engine waits for a beat before it prepares a pair: it must still get one.
    ResetEvent(out->beat());
    CHECK(WaitForSingleObject(out->beat(), 300) == WAIT_OBJECT_0);
    CHECK(WaitForSingleObject(out->beat(), 300) == WAIT_OBJECT_0);
    CHECK(!out->showing());
    idle(300);
    CHECK_MSG(out->stats().pictures <= parked + 1, "%lld pictures while suspended",
              out->stats().pictures - parked);
    // A new pair brings it back, flat again at first.
    out->update(test::gpu().ctx.Get(), red.srv.Get(), blue.srv.Get());
    for (int i = 0; i < 100 && !out->showing(); ++i) idle(5);   // once the card has made it
    CHECK(out->showing());
    feed(*out, red, blue, 500);
    CHECK(out->stats().dropped == 0);
    CHECK(out->stats().pictures > parked + 20);
    CHECK(!out->stats().relief);
    CHECK_MSG(!out->failed(), "%s", out->failure().c_str());
}

TEST(sequential_output_takes_a_new_calibration) {
    if (no_screen()) return;
    const TestWindow window;
    const auto out = output_on(window);
    Shutter s = out->shutter();
    CHECK(s.offset_ms == 1.5 && s.swapped);
    s.offset_ms = -0.7;
    s.swapped = false;
    s.lit = 40;
    out->set(s);
    CHECK(out->shutter().offset_ms == -0.7 && !out->shutter().swapped && out->shutter().lit == 3.0);
}

namespace {

struct Ran {
    DWORD code = 0xffffffff;
    std::string said;
};

// The engine itself, with what it prints. It is given ten seconds.
Ran engine(const std::wstring& arguments) {
    Ran ran;
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    const std::filesystem::path exe = std::filesystem::path(self).parent_path() / L"sj3d_engine.exe";
    SECURITY_ATTRIBUTES inherit = {sizeof inherit, nullptr, TRUE};
    HANDLE read = nullptr, write = nullptr;
    if (!CreatePipe(&read, &write, &inherit, 1 << 16)) return ran;
    SetHandleInformation(read, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW start = {sizeof start};
    start.dwFlags = STARTF_USESTDHANDLES;
    start.hStdOutput = start.hStdError = write;
    std::wstring line = L"\"" + exe.wstring() + L"\" " + arguments;
    PROCESS_INFORMATION process = {};
    const bool started = CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                                        nullptr, nullptr, &start, &process);
    CloseHandle(write);
    if (started) {
        char text[4096];
        DWORD got = 0;
        while (ReadFile(read, text, sizeof text, &got, nullptr) && got) ran.said.append(text, got);
        if (WaitForSingleObject(process.hProcess, 10000) != WAIT_OBJECT_0)
            TerminateProcess(process.hProcess, 99);
        GetExitCodeProcess(process.hProcess, &ran.code);
        CloseHandle(process.hProcess);
        CloseHandle(process.hThread);
    }
    CloseHandle(read);
    return ran;
}

bool says(const Ran& ran, const char* words) { return ran.said.find(words) != std::string::npos; }

// The engine on the software renderer, hidden, with the test game that draws `how`.
Ran engine_with_game(const std::wstring& how) {
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::wstring line = L"\"" + (std::filesystem::path(self).parent_path() / L"sj3d_source.exe").wstring() +
                        L"\" --warp --size 480x270 --fps 20 --seconds 9 " + how;
    STARTUPINFOW start = {sizeof start};
    PROCESS_INFORMATION game = {};
    if (!CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr,
                        &start, &game)) return {};
    Ran ran = engine(L"--session sj3d_source.exe --signal anaglyph --warp --test-session --autocalibrate --wait 8");
    TerminateProcess(game.hProcess, 0);
    CloseHandle(game.hProcess);
    CloseHandle(game.hThread);
    return ran;
}

}  // namespace

// A game that draws its own two views sends them without depth: nothing is missing, and
// nothing is said to be. The same game, one view and no depth: said, as before.
TEST(engine_two_views_are_not_told_they_miss_depth) {
    const Ran one = engine_with_game(L"--no-depth");
    CHECK_MSG(says(one, "SYPLAY CONNECTED") && says(one, "SYPLAY CALIBRATION WAIT") &&
              says(one, "SYPLAY CALIBRATION NO_DEPTH"), "%lu: %s", one.code, one.said.c_str());
    const Ran two = engine_with_game(L"--no-depth -emulatestereo");
    CHECK_MSG(says(two, "SYPLAY CONNECTED") && says(two, "SYPLAY VIEWS ARGUMENT yes") &&
              !says(two, "SYPLAY CALIBRATION"), "%lu: %s", two.code, two.said.c_str());
}

TEST(sequential_engine_refuses_without_the_glasses_clock) {
    const Ran ran = engine(L"--signal sequential");
    CHECK_MSG(ran.code == 2 && says(ran, "--clock-screen"), "%lu: %s", ran.code, ran.said.c_str());
    const Ran both = engine(L"--signal sequential --clock-screen 2 --clock-simulated 60");
    CHECK_MSG(both.code == 2 && says(both, "--clock-screen"), "%lu: %s", both.code, both.said.c_str());
    const Ran leap = engine(L"--signal sequential --clock-leap --clock-simulated 60");
    CHECK_MSG(leap.code == 2 && says(leap, "one only"), "%lu: %s", leap.code, leap.said.c_str());
    const Ran elsewhere = engine(L"--signal sbs1080 --clock-leap");
    CHECK_MSG(elsewhere.code == 2 && says(elsewhere, "--signal sequential"), "%lu: %s", elsewhere.code, elsewhere.said.c_str());
}

TEST(sequential_engine_refuses_the_main_screen_as_clock) {
    const Ran ran = engine(L"--signal sequential --clock-screen 1");
    CHECK_MSG(ran.code == 2 && says(ran, "another screen"), "%lu: %s", ran.code, ran.said.c_str());
    const Ran beyond = engine(L"--signal sequential --clock-screen 40");
    CHECK_MSG(beyond.code == 2 && says(beyond, "another screen"), "%lu: %s", beyond.code, beyond.said.c_str());
}

TEST(sequential_engine_refuses_what_does_not_go_with_it) {
    for (const wchar_t* with : {L"--warp", L"--framegen", L"--hz 60"}) {
        const Ran ran = engine(std::wstring(L"--signal sequential --clock-simulated 60 ") + with);
        CHECK_MSG(ran.code == 2 && says(ran, "sequential signal"), "%ls: %lu: %s", with, ran.code,
                  ran.said.c_str());
    }
    const Ran other = engine(L"--signal sbs1080 --clock-simulated 60");
    CHECK_MSG(other.code == 2 && says(other, "--signal sequential"), "%lu: %s", other.code,
              other.said.c_str());
    const Ran slow = engine(L"--signal sequential --clock-simulated 5");
    CHECK_MSG(slow.code == 2, "%lu: %s", slow.code, slow.said.c_str());
}

// Glasses that beat a quarter as fast as the screen refreshes: what a 240 Hz screen gives
// with the projector's 60 beats, on whatever screen is here.
TEST(sequential_engine_lights_one_refresh_of_two) {
    if (no_screen()) return;
    DEVMODEW main = {};
    main.dmSize = sizeof main;
    if (!EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &main) || main.dmDisplayFrequency < 80) return;
    const auto file = std::filesystem::temp_directory_path() / L"sj3d_sequential_240.ini";
    const auto lit_kept = [&](const wchar_t* more) {
        const Ran ran = engine(L"--signal sequential --clock-simulated " +
                               std::to_wstring(main.dmDisplayFrequency / 4.0) + more + L" --wait 1 --seq-file \"" +
                               file.wstring() + L"\"");
        CHECK_MSG(ran.code == 0, "%lu: %s", ran.code, ran.said.c_str());
        std::ifstream in(file, std::ios::binary);
        return from_ini(std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()}).lit;
    };
    std::filesystem::remove(file);
    CHECK_MSG(lit_kept(L"") == 1.0, "nothing kept yet");
    { std::ofstream(file, std::ios::binary | std::ios::trunc) << "offset_ms=1.5\nlit=2.000\n"; }
    CHECK_MSG(lit_kept(L"") == 1.0, "two kept from a faster screen");
    CHECK_MSG(lit_kept(L" --seq-lit 2") == 1.0, "also reserve a dark refresh for an explicit request");
    std::filesystem::remove(file);
}

// The module reads the engine's journal (src/oled/Model.cs). Its checks read this same
// file: a line worded otherwise here fails, and tells that the module has to follow.
TEST(sequential_journal_is_worded_as_the_module_reads_it) {
    SequentialStats before, now;
    before.pictures = 1000, before.hitches = 4, before.pairs = 160, before.shown_ms = 3000;
    before.kept[0] = 4, before.dropped = 2, before.stale = 5, before.oled_restarts = 1, before.unfinished = 10;
    for (long long& n : before.landed) n = 50;
    now = before;
    now.relief = true, now.oled_hz = 360.004, now.clock_hz = 60.002, now.slide = -0.02, now.place = 2.09;
    now.pictures += 723, now.hitches += 1, now.kept[0] += 1, now.pairs += 117, now.shown_ms += 2008;
    now.unfinished += 3, now.lag = 0, now.way = DXGI_FRAME_PRESENTATION_MODE_OVERLAY;
    now.landed[0] += 1, now.landed[1] += 717, now.landed[2] += 3, now.landed[3] += 2;
    VariableRefresh fixed, varies;
    fixed.known = fixed.possible = true;
    varies.known = varies.possible = varies.enabled = varies.in_mode = varies.requested = true;
    Shutter other;
    other.offset_ms = -0.3, other.swapped = false;
    const std::vector<std::string> words = {
        said::begins(L"\\\\.\\DISPLAY1", 2560, 1440, 360, L"\\\\.\\DISPLAY2", 60.0, Shutter{}),
        said::linked("Cyberpunk2077.exe", true, "sequential", true),
        said::kShown,
        std::string(said::kDepthStatus) + "READY",
        said::kRelief,
        said::kFlat,
        said::turn(now, before),
        said::refresh(fixed),
        said::window(""),
        said::reached(now, before),
        said::refresh(varies),
        said::window("W2ViewportClass of process 61708"),
        said::window("(hidden)"),
        said::turn({}, {}),
        said::reached({}, {}),
        said::moved(other),
        said::kCardShown,
        said::kCardAway,
        said::kHidden,
        said::kCardAlone,
        said::kClockGone,
        said::kClockBack,
        said::kGameClosed,
        said::kDisplayLost,
        said::stopped("sequential output: Present"),
        said::leap_gone("no Leap Motion is plugged in"),
        said::kLeapBeats};
    std::ifstream in(std::filesystem::path(SJ3D_OLED_JOURNAL));
    size_t at = 0;
    for (std::string kept; std::getline(in, kept); ++at) {
        if (!kept.empty() && kept.back() == '\r') kept.pop_back();
        CHECK_MSG(at < words.size() && words[at] == kept, "line %zu of tests/oled_journal.txt:\n  %s\nthe engine says:\n  %s",
                  at + 1, kept.c_str(), at < words.size() ? words[at].c_str() : "(nothing)");
    }
    CHECK_MSG(at == words.size(), "%zu lines for %zu", at, words.size());
}

TEST(sequential_fractional_clock_and_gain_limits) {
    const auto of = leap_ratio(360, 48);
    CHECK(of.refreshes == 15 && of.beats == 2);
    CHECK(leap_ratio(359, 60).each() == 6);
    CHECK(leap_ratio(144, 48).refreshes == 0 && leap_ratio(360, 72).refreshes == 0);
    Beat oled;
    oled.period = oled.nominal = 1000.0 / 360;
    for (int i = -10; i < 36000; ++i) {
        oled.index = i;
        oled.anchor = i * oled.period;
        const auto beat = divided(oled, of);
        CHECK(beat.index == (long long)std::floor(i / 7.5));
        CHECK(std::abs(beat.anchor - double(beat.index) * 1000 / 48) < 1e-8);
    }
    Shutter s;
    s.lit = 3;
    CHECK(leave_a_dark(s, oled.period, 1000.0/48) && s.lit == 2);
    ShutterDisplay hdr{true, 280, 1000};
    CHECK(std::abs(hdr.gain(true, 6, 1.6) - 1000.0/280) < 1e-5);
    CHECK(hdr.gain(true, 6, 2) == 3 && hdr.gain(false, 6, 2) == 1);
    hdr.white = 0;
    CHECK(hdr.gain(true, 6, 2) == 1);
    hdr = {false, 280, 1000};
    CHECK(hdr.gain(true, 6, 2) == 1);
    PairSlots slots;
    slots.publish(0);
    slots.publish(1);
    int slot = -1;
    const long long turn = 0;
    slots.assign(&turn, &slot, 1);
    CHECK(slot == 1 && slots.superseded() == 1);
}

TEST(sequential_fp16_scene_hud_and_light_survive_a_format_change) {
    using namespace DirectX::PackedVector;
    auto* device = test::gpu().device.Get();
    auto* ctx = test::gpu().ctx.Get();
    ShaderLibrary shaders;
    ReliefRenderer renderer(device, shaders);
    InterfaceLayer hud(device, shaders);
    ColourConverter converter(device, shaders);
    constexpr int w = 64, h = 32;
    const auto image = [&](float value) {
        const std::vector<HALF> rgba(w*h*4, XMConvertFloatToHalf(value));
        return make_texture(device, w, h, DXGI_FORMAT_R16G16B16A16_FLOAT,
                            D3D11_BIND_SHADER_RESOURCE, rgba.data(), w*8);
    };
    const auto centre = [&](ID3D11Texture2D* tex) {
        auto bytes = read_back(device, ctx, tex);
        return XMConvertHalfToFloat(reinterpret_cast<const HALF*>(bytes.data())[(w*h/2+w/2)*4]);
    };
    const auto clean = image(4), whole = image(9);
    const std::vector<float> z(w*h, 0.6f);
    const auto depth = make_texture(device,w,h,DXGI_FORMAT_R32_FLOAT,D3D11_BIND_SHADER_RESOURCE,z.data(),w*4);
    const auto sdr = plain(w,h,0xffffffff);
    renderer.render(ctx, sdr.srv.Get(), nullptr, {}, {});
    auto* linear = converter.to_scrgb(ctx, renderer.eye_linear(0), ColorSpace::Sdr, 280, 0);
    renderer.render(ctx, linear, depth.srv.Get(), {}, {});
    CHECK(std::abs(centre(renderer.eye(0).tex.Get()) - 3.5) < .02);
    renderer.render(ctx, clean.srv.Get(), depth.srv.Get(), {}, {});
    CHECK(std::abs(centre(renderer.eye(1).tex.Get()) - 4) < .02);
    hud.render(ctx, whole.srv.Get(), clean.srv.Get(), renderer, {}, 16);
    CHECK(std::abs(centre(hud.eye(1).tex.Get()) - 9) < .02);
    auto target = make_texture(device,w,h,DXGI_FORMAT_R16G16B16A16_FLOAT,D3D11_BIND_RENDER_TARGET);
    EyeLight light(device, shaders);
    light.begin(ctx, target.rtv.Get());
    light.draw(ctx, hud.eye_linear(0), w, {0,h,Eye::Left,0,1.0,0}, 2, 1);
    ctx->ClearState();
    CHECK(std::abs(centre(target.tex.Get()) - 4.5) < .02);
    EmbeddedHud embedded(device, shaders);
    embedded.observe(ctx, sdr.srv.Get(), 1);
    auto* scene = embedded.separate(ctx, whole.srv.Get(), depth.srv.Get(), false, 2);
    CHECK(std::abs(centre(embedded.scene().tex.Get()) - 9) < .02);
    renderer.render(ctx, scene, depth.srv.Get(), {}, {});
    embedded.restore(ctx, whole.srv.Get(), renderer);
    CHECK(std::abs(centre(renderer.eye(0).tex.Get()) - 9) < .02);
    CHECK(std::abs(centre(renderer.eye(1).tex.Get()) - 9) < .02);
    const auto pq = image(0.751827f); // 1000 cd/m²
    linear = converter.to_scrgb(ctx, pq.srv.Get(), ColorSpace::Pq, 280, 0);
    renderer.render(ctx, linear, nullptr, {}, {});
    CHECK(std::abs(centre(renderer.eye(0).tex.Get()) - 12.5) < .08);
    renderer.render(ctx, sdr.srv.Get(), nullptr, {}, {});
    D3D11_TEXTURE2D_DESC desc{};
    renderer.eye(0).tex->GetDesc(&desc);
    CHECK(desc.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS);
}

TEST(sequential_engine_keeps_the_calibration_it_was_given) {
    if (no_screen()) return;
    const auto file = std::filesystem::temp_directory_path() / L"sj3d_sequential_test.ini";
    std::filesystem::remove(file);
    // No game comes: the window is never shown, and the engine leaves by the door.
    const Ran ran = engine(L"--signal sequential --clock-simulated 60 --seq-offset 2.5 --seq-lit 1 "
                           L"--wait 1 --seq-file \"" + file.wstring() + L"\"");
    CHECK_MSG(ran.code == 0, "%lu: %s", ran.code, ran.said.c_str());
    std::ifstream in(file, std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    CHECK_MSG(text.find("offset_ms=2.5") != std::string::npos && text.find("lit=1.0") != std::string::npos &&
              text.find("swapped=1") != std::string::npos, "%s", text.c_str());
    in.close();
    // And reads it back, where the command line says nothing.
    const Ran again = engine(L"--signal sequential --clock-simulated 60 --seq-lit 2 --wait 1 --seq-file \"" +
                             file.wstring() + L"\"");
    CHECK(again.code == 0);
    std::ifstream in2(file, std::ios::binary);
    const std::string kept{std::istreambuf_iterator<char>(in2), std::istreambuf_iterator<char>()};
    CHECK_MSG(kept.find("offset_ms=2.5") != std::string::npos && kept.find("lit=2.0") != std::string::npos,
              "%s", kept.c_str());
    in2.close();
    std::filesystem::remove(file);
}
