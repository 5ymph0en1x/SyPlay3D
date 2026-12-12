// When to take the game's picture so that it is ready just before the screen's next
// refresh, and not long before: at 24 Hz a picture taken at once would wait up to
// 40 ms. Pure arithmetic; times in milliseconds, refreshes numbered by the screen.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>

namespace sj3d {

class Pacer {
public:
    // 0 = not known: never ready.
    explicit Pacer(double nominal_period_ms = 0.0) { restart(nominal_period_ms); }

    void restart(double nominal_period_ms) {
        *this = Pacer(std::isfinite(nominal_period_ms) ? nominal_period_ms : 0.0, 0);
    }

    // The screen began refresh number `refresh` at `at`.
    // True on a change of clock: any turn already planned is void.
    bool saw_refresh(uint64_t refresh, double at) {
        if (nominal_ <= 0.0 || (known_ && refresh == last_)) return false;
        const bool had_clock = known_;
        // It counts from the beginning again: another mode, or a cable plugged back.
        if (known_ && refresh < last_) known_ = false;
        if (known_) {
            const double expected = last_at_ + double(refresh - last_) * period_;
            if (std::abs(at - expected) > 0.25 * period_) known_ = false;   // another clock
        }
        const bool changed = had_clock && !known_;
        if (changed) restart(nominal_);
        if (!known_) {
            first_ = refresh;
            first_at_ = at;
            period_ = nominal_;
            known_ = true;
            target_ = 0;
        } else if (refresh - first_ >= 24) {
            const double measured = (at - first_at_) / double(refresh - first_);
            if (std::abs(measured / nominal_ - 1.0) < 0.01) period_ = measured;
        }
        last_ = refresh;
        last_at_ = at;
        return changed;
    }
    bool ready() const { return known_; }

    struct Turn {
        uint64_t refresh;          // the one the picture is made for
        double start;              // when to take it: may be past, then at once
    };
    // The next turn: one picture per refresh, never two for the same.
    Turn next(double now) {
        const double ahead = (now + lead_ - last_at_) / period_;
        // A turn missed by a hair is still taken.
        uint64_t refresh = last_ + uint64_t((std::max)(std::ceil(ahead - 0.1), 1.0));
        refresh = (std::max)(refresh, target_ + 1);
        target_ = refresh;
        return {refresh, last_at_ + double(refresh - last_) * period_ - lead_};
    }

    // DXGI may report the same Present several times, or skip one. Match the
    // actual refresh to the source picture, even if the lead has since changed.
    void submitted(uint32_t present, Turn turn, double game, double taken, bool scene) {
        pending_[present % pending_.size()] = {present, turn, game, taken, scene};
    }

    struct Sample {
        double before, after;   // game to acquisition, acquisition to displayed refresh
        bool scene, late;
    };
    std::optional<Sample> displayed(uint32_t present, uint64_t shown, double gpu_ms) {
        Pending& p = pending_[present % pending_.size()];
        if (!known_ || !shown || !p.turn.refresh || present != p.present) return {};
        const uint64_t wanted = p.turn.refresh;
        p.turn.refresh = 0;
        // The clock sample need not be the refresh of this particular Present.
        const double at = last_at_ + (double(shown) - double(last_)) * period_;
        if (at < p.taken || p.taken < p.game) return {};
        const bool late = shown > wanted + extra_;
        // No new picture at the appointed time, or a loading screen: neither
        // tells us how long it takes to render a pair of eyes.
        if (p.scene && p.taken <= p.turn.start + 1.0)
            shown_at(wanted, shown, gpu_ms);
        else
            late_in_a_row_ = 0;
        return Sample{p.taken - p.game, at - p.taken, p.scene, late};
    }

    // The picture made for refresh `wanted` was shown at refresh `shown`.
    void shown_at(uint64_t wanted, uint64_t shown, double gpu_ms = 0.0) {
        // The first pictures of all come while everything is still being made.
        if (seen_ < kFirstOnes) {
            ++seen_;
            return;
        }
        const double limit = kMostOfPeriod * period_;
        // Recent GPU work plus time to submit the picture. The screen's
        // feedback accounts for contention and the compositor, which the
        // GPU timestamps alone cannot measure.
        const double cost = gpu_ms > 0.0 ? (std::max)(3.0, gpu_ms + 1.5) : 7.0;
        const double least = (std::min)(cost, limit);
        if (shown <= wanted) extra_ = 0;
        if (shown <= wanted + extra_) {
            late_in_a_row_ = 0;
            good_ms_ += period_;
            if (good_ms_ + 1e-6 < next_step_) return;
            next_step_ += kStepMs;
            // Come back quickly from a burst. Approach the last miss in
            // half-millisecond steps before going any closer.
            const double step = (std::max)(0.5, (lead_ - least) * 0.35);
            double target = lead_ - step;
            if (good_ms_ <= retry_ms_ + 1e-6)
                target = (std::max)(target, failed_at_ + 1.0);
            else if (good_ms_ <= retry_ms_ + 1500.0 && retry_ms_ > 0)
                target = (std::max)(target, lead_ - 0.5);
            lead_ = std::clamp(target, least, limit);
            return;
        }
        ++late_;
        // Hitting the same limit on successive probes means it is real.
        // Back off the probes, not the whole session after one slow frame.
        const bool same = good_ms_ >= kStepMs && std::abs(lead_ - failed_at_) <= 1.0;
        retry_ms_ = same ? (std::min)(2 * retry_ms_, 16000.0) : 1000.0;
        failed_at_ = lead_;
        good_ms_ = 0;
        next_step_ = kStepMs;
        lead_ = std::clamp(lead_ + 2.0, least, limit);
        // However early, always one refresh late: something stands between the engine
        // and the screen (Windows composes the picture). It is then counted on.
        if (++late_in_a_row_ >= 12 && !extra_) {
            extra_ = 1;
            late_in_a_row_ = 0;
            lead_ = std::clamp(kFirstLead, least, limit);
            retry_ms_ = 0;
        }
    }

    double lead() const { return lead_; }
    double period() const { return period_; }
    int late() const { return late_; }
    int extra() const { return extra_; }

private:
    static constexpr int kFirstOnes = 24;
    static constexpr double kFirstLead = 12.0, kMostOfPeriod = 0.8, kStepMs = 500.0;
    Pacer(double nominal, int) : nominal_(nominal), period_(nominal) {
        lead_ = (std::min)(kFirstLead, kMostOfPeriod * nominal);
    }

    struct Pending {
        uint32_t present;
        Turn turn;
        double game, taken;
        bool scene;
    };
    std::array<Pending, 16> pending_{};

    double nominal_ = 0, period_ = 0;
    bool known_ = false;
    uint64_t first_ = 0, last_ = 0, target_ = 0;
    double first_at_ = 0, last_at_ = 0;
    double lead_ = 0, failed_at_ = 0, good_ms_ = 0, next_step_ = kStepMs, retry_ms_ = 0;
    int seen_ = 0, late_ = 0, late_in_a_row_ = 0, extra_ = 0;
};

}  // namespace sj3d
