#include <limits>

#include "check.h"
#include "core/pacer.h"

using namespace sj3d;

namespace {
constexpr double kPeriod = 1000.0 / 24.0;

// A screen whose clock is a little off what its mode says.
struct FakeScreen {
    double period = kPeriod * 1.0004, start = 500.0;
    double at(uint64_t refresh) const { return start + double(refresh - 100) * period; }
};
}  // namespace

TEST(pacer_takes_the_picture_just_before_the_refresh) {
    const FakeScreen screen;
    Pacer pacer(kPeriod);
    CHECK(!pacer.ready());
    double now = screen.at(100) + 1.0;
    pacer.saw_refresh(100, screen.at(100));
    uint64_t last = 100;
    for (int i = 0; i < 2000; ++i) {
        const Pacer::Turn turn = pacer.next(now);
        CHECK_MSG(turn.refresh == last + 1, "%llu after %llu",
                  static_cast<unsigned long long>(turn.refresh),
                  static_cast<unsigned long long>(last));
        const double early = screen.at(turn.refresh) - turn.start;
        CHECK_MSG(early > 5.0 && early < 13.0, "%g ms early at %d", early, i);
        pacer.shown_at(turn.refresh, turn.refresh);
        last = turn.refresh;
        now = screen.at(last) + 0.5;
        pacer.saw_refresh(last, screen.at(last));
    }
    CHECK(std::abs(pacer.period() - screen.period) < 1e-6);
    CHECK_MSG(pacer.lead() < 12.0 && pacer.lead() >= 7.0, "%g", pacer.lead());
    CHECK(pacer.late() == 0);
}

TEST(pacer_starts_earlier_after_a_late_picture) {
    const FakeScreen screen;
    Pacer pacer(kPeriod);
    pacer.saw_refresh(100, screen.at(100));
    const double before = pacer.lead();
    // While everything is being made, nothing is learned from a late picture.
    for (int i = 0; i < 24; ++i) pacer.shown_at(101 + i, 103 + i);
    CHECK(pacer.lead() == before && pacer.late() == 0);
    pacer.shown_at(141, 142);
    CHECK(pacer.lead() > before && pacer.late() == 1);
    const double after = pacer.lead();
    // Do not immediately repeat the miss. A single stall must not cost minutes.
    for (int i = 0; i < 24; ++i) pacer.shown_at(200 + i, 200 + i);
    CHECK(pacer.lead() < after && pacer.lead() > before);
    for (int i = 0; i < 120; ++i) pacer.shown_at(300 + i, 300 + i);
    CHECK_MSG(pacer.lead() <= before && pacer.lead() >= 7.0, "%g", pacer.lead());
}

TEST(pacer_recovers_from_a_burst_in_seconds) {
    for (double period : {kPeriod, 1001.0 / 24, 20.0}) {
        Pacer p(period);
        for (int i = 0; i < 24; ++i) p.shown_at(i, i);
        // A scene too heavy even at the maximum lead, then quiet.
        for (int i = 0; i < 11; ++i) p.shown_at(30 + i, 31 + i);
        CHECK(p.lead() >= 0.79 * period && p.extra() == 0);
        for (int i = 0; i < int(8000 / period); ++i) p.shown_at(50 + i, 50 + i);
        CHECK_MSG(p.lead() <= 8.0, "period %.3f, still %.2f ms early", period, p.lead());
    }
}

TEST(pacer_counts_on_a_screen_always_one_refresh_late) {
    Pacer pacer(kPeriod);
    for (int i = 0; i < 36; ++i) pacer.shown_at(100 + i, 101 + i);
    CHECK(pacer.extra() == 1);
    const double lead = pacer.lead();
    for (int i = 0; i < 100; ++i) pacer.shown_at(200 + i, 201 + i);
    CHECK(pacer.lead() <= lead && pacer.extra() == 1);
    // The compositor left. A real miss is a miss again.
    pacer.shown_at(300, 300);
    CHECK(pacer.extra() == 0);
    const int late = pacer.late();
    pacer.shown_at(301, 302);
    CHECK(pacer.late() == late + 1);
}

TEST(pacer_uses_the_refresh_reported_for_this_picture) {
    Pacer p(kPeriod);
    p.saw_refresh(100, 1000.0);
    const auto turn = p.next(1000.0);
    const double taken = turn.start + 0.25;
    p.submitted(71, turn, taken - 45, taken, true);
    // A previous Present in the same slot must not consume this one.
    CHECK(!p.displayed(55, 100, 4.5));
    p.saw_refresh(104, 1000.0 + 4 * kPeriod);
    const auto s = p.displayed(71, 102, 4.5);
    CHECK(s && s->scene && s->late);
    CHECK(s && std::abs(s->before - 45) < 1e-6);
    CHECK(s && std::abs(s->after - (kPeriod + 12 - 0.25)) < 1e-6);
    CHECK(!p.displayed(71, 102, 4.5));   // same statistics read twice
    p.submitted(72, p.next(1000.0 + 4 * kPeriod), 1100, 1150, true);
    CHECK(p.saw_refresh(5, 1200.0));
    CHECK(!p.displayed(72, 105, 4.5));   // the old clock no longer applies
}

TEST(pacer_loading_screen_and_missing_source_do_not_set_the_lead) {
    Pacer p(kPeriod);
    for (int i = 0; i < 120; ++i) p.shown_at(i, i, 4.5);
    const double before = p.lead();
    CHECK(before >= 4.5 && before < 7.0);
    // 21 misses during the flat sequence in the Cyberpunk log, then the
    // source was unavailable at pickup. Count the delays, do not train on them.
    for (uint32_t i = 0; i < 42; ++i) {
        const double now = 1000.0 + 2 * i * kPeriod;
        p.saw_refresh(500 + 2 * i, now);
        const auto turn = p.next(now);
        const bool scene = i >= 21;
        p.submitted(i, turn, now, turn.start + (scene ? 4 : 0), scene);
        const auto s = p.displayed(i, turn.refresh + 1, 4.5);
        CHECK(s && s->late && s->scene == scene);
    }
    CHECK(p.extra() == 0 && p.lead() == before && p.late() == 0);
    const auto turn = p.next(1000.0 + 84 * kPeriod);
    p.submitted(99, turn, turn.start - 20, turn.start, true);
    CHECK(p.displayed(99, turn.refresh + 1, 4.5));
    CHECK(p.lead() > before);
}

TEST(pacer_probes_a_busy_card_without_continual_stutter) {
    for (double period : {kPeriod, 1001.0 / 24, 20.0}) {
        Pacer p(period);
        // The engine renders in 4.5 ms, yet needs 11 to 12 ms on this
        // busy card. Count misses over two minutes after warm-up.
        const int seconds = 120;
        const int n = int(seconds * 1000.0 / period);
        double sum = 0;
        int late = 0;
        for (int i = 0; i < n; ++i) {
            const double required = 11 + (i % 11) * 0.1;
            const bool missed = p.lead() < required;
            late += int(missed);
            sum += p.lead();
            p.shown_at(100 + i, 100 + i + int(missed), 4.5);
        }
        std::printf("    %.3f Hz: mean lead %.2f ms, %d late in %d\n",
                    1000.0 / period, sum / n, late, n);
        CHECK(sum / n < 14.0);
        CHECK(late < n / 150 && p.extra() == 0);
        // Once the load goes away the backoff must expire too.
        for (int i = 0; i < int(24000 / period); ++i) p.shown_at(n + 100 + i, n + 100 + i, 4.5);
        CHECK(p.lead() < 7.0);
    }
}

TEST(pacer_accounts_for_changes_in_the_cost_of_rendering) {
    Pacer p(kPeriod);
    for (int i = 0; i < 120; ++i) p.shown_at(i, i, 4.5);
    CHECK(p.lead() < 7);
    for (int i = 120; i < 145; ++i) p.shown_at(i, i, 10.0);
    CHECK(p.lead() > 10 && p.lead() < 13);
    for (int i = 145; i < 300; ++i) p.shown_at(i, i, 2.0);
    CHECK(p.lead() >= 3 && p.lead() < 5);
}

TEST(pacer_skips_what_it_cannot_make) {
    const FakeScreen screen;
    Pacer pacer(kPeriod);
    pacer.saw_refresh(100, screen.at(100));
    CHECK(pacer.next(screen.at(100) + 1).refresh == 101);
    // The game froze for a third of a second.
    const double now = screen.at(108) + 10;
    const Pacer::Turn turn = pacer.next(now);
    CHECK(turn.refresh == 109 && turn.start > now);
    // Too late for that one: the next.
    CHECK(pacer.next(screen.at(109) - 2).refresh == 110);
}

TEST(pacer_survives_a_counter_that_starts_again) {
    const FakeScreen screen;
    Pacer pacer(kPeriod);
    for (uint64_t r = 100000; r < 100100; ++r) pacer.saw_refresh(r, screen.at(r));
    pacer.next(screen.at(100099) + 1);
    // The cable was unplugged and plugged back: refresh 5, a little later.
    const double then = screen.at(100130) + 11.0;
    pacer.saw_refresh(5, then);
    const Pacer::Turn turn = pacer.next(then + 1);
    CHECK_MSG(turn.refresh == 6, "%llu", static_cast<unsigned long long>(turn.refresh));
    CHECK(std::abs(turn.start + pacer.lead() - (then + kPeriod)) < 0.01);
}

TEST(pacer_of_a_screen_without_a_rate_is_never_ready) {
    Pacer pacer(std::numeric_limits<double>::infinity());
    pacer.saw_refresh(1, 10.0);
    CHECK(!pacer.ready());
}

TEST(pacer_starts_over_when_the_screen_changes_mode) {
    const FakeScreen screen;
    Pacer pacer(kPeriod);
    for (uint64_t r = 100; r < 160; ++r) pacer.saw_refresh(r, screen.at(r));
    pacer.saw_refresh(161, screen.at(161) + 17.0);          // another clock
    pacer.saw_refresh(162, screen.at(162) + 17.0);
    const Pacer::Turn turn = pacer.next(screen.at(162) + 18.0);
    CHECK(turn.refresh == 163);
    CHECK(std::abs(turn.start + pacer.lead() - (screen.at(163) + 17.0)) < 0.1);
}
