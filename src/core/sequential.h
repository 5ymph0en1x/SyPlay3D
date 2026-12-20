// Relief on a fast screen, through shutter glasses that another screen makes beat.
//
// The glasses open the left eye, then the right, once per picture of the screen
// they belong to (the "clock" screen, shown black). The fast screen refreshes
// several times while one eye is open: each of its refreshes is given to the left
// eye, to the right eye or to black, by where it falls in the glasses' beat. The
// screen draws its rows from top to bottom, so each band of rows has its own time.
//
// Everything here is arithmetic on times in milliseconds: no window, no graphics
// card, no thread but the lock inside PairSlots.
#pragma once

#include <algorithm>
#include <charconv>
#include <cmath>
#include <numeric>
#include <cstdio>
#include <deque>
#include <limits>
#include <mutex>
#include <string>
#include <string_view>

namespace sj3d {

// A screen's vertical blanks, as heard by a thread that waits for each. The thread
// is woken a little late and never early, sometimes much too late: the beat is
// followed gently, and a wake-up that was plainly held up only counts the blanks.
struct Beat {
    double nominal = 0, gain = 0.05;
    double period = 0, anchor = 0, first = 0;   // `anchor`: when the last blank began
    long long index = 0;                        // of that blank, from the first one heard
    double on_time = -1e300;                    // the last wake-up that came when expected
    int astray = 0;
    long long restarts = 0;                     // times the beat was lost and caught again
    bool known = false;

    void heard(double at) {
        if (nominal <= 0) return;
        if (!known) {
            period = nominal;
            anchor = first = at;
            index = astray = 0;
            known = true;
            return;
        }
        const double blanks = std::round((at - anchor) / period);
        if (blanks < 1) return;
        const double expected = anchor + blanks * period, late = at - expected;
        const bool held = std::abs(late) > 0.25 * period;
        // Another mode, the screen asleep, or a beat that was never caught.
        if (blanks > 2000 || (astray = held ? astray + 1 : 0) > 30) {
            known = false;
            ++restarts;
            heard(at);
            return;
        }
        anchor = expected + (held ? 0.0 : gain * late);
        if (!held) on_time = at;
        index += (long long)blanks;
        // The longer it has been heard, the finer the period.
        const double measured = (anchor - first) / double(index);
        if (index >= 100 && std::abs(measured / nominal - 1.0) < 0.01) period = measured;
    }

    // A screen that has fallen silent no longer tells the time. Nor does one whose
    // wait returns at once, asleep or gone behind a link that stays up: its wake-ups
    // never come when a blank is expected.
    bool fresh(double now) const {
        return known && now - on_time < (std::max)(20.0 * period, 150.0);
    }
};

// How many refreshes of a fast screen make one beat of glasses it drives itself: as near
// sixty beats a second as whole refreshes allow. 0: the screen is too slow for a dark
// refresh in each opening, or its beat would be out of what the glasses follow.
inline int refreshes_per_beat(double hz) {
    if (!(hz > 0)) return 0;
    const int count = int(std::lround(hz / 60.0));
    return count >= 4 && hz / count >= 45.0 && hz / count <= 75.0 ? count : 0;
}

// A beat of the glasses, in refreshes of the screen that gives it: 6 for 1 is sixty beats a
// second at 360 Hz, 15 for 2 is forty-eight. Both are then one clock, and nothing slides.
struct BeatOf {
    int refreshes = 6, beats = 1;
    double each() const { return double(refreshes) / beats; }
    bool whole() const { return refreshes % beats == 0; }
};

// The glasses follow it (the player's: 48 and 60 beats a second, not 72), and each opening
// has room for a dark refresh.
inline bool usable(const BeatOf& of, double screen_hz) {
    if (of.refreshes < 1 || of.beats < 1 || !(screen_hz > 0)) return false;
    const double hz = screen_hz / of.each();
    return hz >= 45.0 && hz <= 65.0 && of.each() >= 4.0;
}

// A beat drawn from the screen itself. It may begin between two blanks: what it shows is
// placed by time, not by counting refreshes.
inline Beat divided(const Beat& screen, const BeatOf& of) {
    Beat b = screen;
    const long long turns = screen.index * of.beats;
    long long past = turns / of.refreshes;
    if (turns % of.refreshes < 0) --past;
    b.nominal = screen.nominal * of.each();
    b.period = screen.period * of.each();
    b.index = past;
    b.anchor = screen.anchor + (double(past * of.refreshes) / of.beats - double(screen.index)) * screen.period;
    return b;
}
inline Beat divided(const Beat& screen, int count) { return divided(screen, BeatOf{count, 1}); }

// Keep the phase repeatable at fractional rates, including monitors reporting 359 Hz.
inline BeatOf leap_ratio(int hz, int target) {
    if (hz < 1 || (target != 48 && target != 60)) return {0, 1};
    const int nominal = (hz + 1) % 12 == 0 ? hz + 1 : hz;
    const int factor = std::gcd(nominal, target);
    BeatOf ratio{nominal / factor, target / factor};
    return usable(ratio, hz) ? ratio : BeatOf{0, 1};
}

// Sony's glasses, as their projector drives them: both lenses are shut for
// `kDark` between one eye and the other, and a lens moves about `kLensLag` after its order.
inline constexpr double kDark = 1.05, kLensLag = 1.0;

// When the left lens has to be told to shut, for each opening to be centred on the light
// its eye would be given at an offset of zero, the right eye's being the first half of the
// beat, if the picture took no time to arrive: see leap_offset.
inline double shut_left_at(const Beat& glasses) { return glasses.anchor - kDark * 0.5 - kLensLag; }

// The offset the Leap's glasses start from. The picture is seen two refreshes after the one
// it is placed at (Landing::kUsual: the way nothing is made up for), and the lenses take
// some 2.3 ms, not the one of kLensLag. Found by the player at 360 Hz on 19 December 2026:
// -4.1 ms with the left eye first, which is +4.2 with the right one.
inline double leap_offset(double screen_period) { return 2 * screen_period - 1.3; }

// How the fast screen's refreshes are given to the eyes. Found by hand, with the
// glasses on: nothing can measure the delay between a signal and its glasses.
struct Shutter {
    double offset_ms = 1.5;   // moves the glasses' beat against the clock screen's blank
    double lit = 2.0;         // refreshes shown per opening of an eye; 0: all of them
    double scan = 0.50;       // share of a period the screen takes to draw its rows
    bool swapped = true;      // the eye that opens first is the right one
    int cycles = 1;           // openings of each eye per picture of the clock screen
};

inline Shutter clamped(Shutter s) {
    const Shutter first;
    if (!std::isfinite(s.offset_ms)) s.offset_ms = first.offset_ms;
    if (std::isnan(s.lit)) s.lit = first.lit;
    if (std::isnan(s.scan)) s.scan = first.scan;
    s.offset_ms = std::clamp(s.offset_ms, -50.0, 50.0);
    s.lit = std::clamp(s.lit, 0.0, 3.0);
    s.scan = std::clamp(s.scan, 0.0, 1.0);
    s.cycles = std::clamp(s.cycles, 1, 3);
    return s;
}

inline std::string to_ini(const Shutter& s) {
    char text[200];
    std::snprintf(text, sizeof text, "offset_ms=%.3f\nlit=%.3f\nscan=%.3f\nswapped=%d\ncycles=%d\n",
                  s.offset_ms, s.lit, s.scan, int(s.swapped), s.cycles);
    return text;
}

// A line that cannot be read is left out: what it named keeps its value.
inline Shutter from_ini(std::string_view text, Shutter s = {}) {
    while (!text.empty()) {
        const size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.remove_suffix(1);
        const size_t equals = line.find('=');
        if (equals == std::string_view::npos) continue;
        const std::string_view name = line.substr(0, equals), value = line.substr(equals + 1);
        double number = 0;
        const auto [stop, error] = std::from_chars(value.data(), value.data() + value.size(), number);
        if (error != std::errc() || stop != value.data() + value.size() || std::isnan(number)) continue;
        if (name == "offset_ms") s.offset_ms = number;
        else if (name == "lit") s.lit = number;
        else if (name == "scan") s.scan = number;
        else if (name == "swapped") s.swapped = number != 0;
        else if (name == "cycles") s.cycles = int(std::clamp(number, 0.0, 100.0));
    }
    return clamped(s);
}

// The output's window covers its screen whole: Windows then hands its pictures
// straight to the screen, each at the refresh meant, where composing them left one in
// ten a refresh late under a heavy game. With variable refresh (G-Sync) on, such a
// window makes the screen leave the cadence its glasses' clock divides (seen: 359.33
// Hz instead of 360.008, a slide of two milliseconds a second): it is then one row
// short, and Windows composes it.
inline int rows_of_output(int screen_rows, bool variable_refresh) {
    return variable_refresh && screen_rows > 1 ? screen_rows - 1 : screen_rows;
}

// Whether the output's window has to leave the straight way, asked every two seconds
// or so. What the driver says while the output is not shown is about the game alone,
// which may well be in variable refresh by itself: only what it says twice running
// with the output on the screen counts.
class StraightWay {
public:
    bool give_up(bool variable_refresh, double shown_ms) {
        seen_ = variable_refresh && shown_ms >= 1500.0 ? seen_ + 1 : 0;
        return seen_ >= 2;
    }

private:
    int seen_ = 0;
};

// Both eyes, once each: what the relief has to be ready for.
inline double beat_ms(double clock_period, const Shutter& s) { return clock_period / s.cycles; }

// The lenses need a dark refresh to switch in, at each opening: at most one less than the
// opening holds is lit, and one at least. When a beat is not a whole number of refreshes,
// openings take turns falling earlier and later against the light: it must then stay
// within the part where the lens is fully open, or one beat is brighter than the next and
// the picture flickers far below the beat (computed: 4 to 6 % at 24 Hz with 2.75 lit at 48
// beats a second, at most 1 % with 2). Says whether something was changed.
inline bool leave_a_dark(Shutter& s, double oled_period, double clock_period) {
    if (!(oled_period > 0) || !(clock_period > 0)) return false;
    const double beat = beat_ms(clock_period, s) / oled_period, whole = std::round(beat);
    // A little over or under: a screen at 359.33 Hz still has its six.
    const bool even = std::abs(beat - whole) < 0.05;
    double most = std::clamp((even ? whole : beat) * 0.5 - 1.0, 1.0, 3.0);
    if (!even) most = (std::min)(most, 2.0);
    if (s.lit > 0 && s.lit <= most) return false;
    s.lit = most;
    return true;
}

// How many refreshes a picture stayed on the screen, from the time between it and
// the next. One is what it should be; from one and a half on, it was kept too long
// and the glasses went on without it.
inline int refreshes_kept(double interval, double period) {
    if (period <= 0 || interval <= 1.5 * period) return 1;
    return int(std::floor(interval / period + 0.5));
}

enum class Eye : unsigned char { Left, Right, Dark };

// When the picture being prepared at `now` will be shown: at the next refresh. A
// picture asked for in the last moments before a refresh would miss it.
inline double next_refresh(const Beat& oled, double now, double margin = 0.4) {
    return oled.anchor + (std::floor((now + margin - oled.anchor) / oled.period) + 1) * oled.period;
}

// The same when `ahead` pictures may wait in line: the one being prepared is seen
// after those already waiting. `waited`: the presenter had to wait for a place, so
// the line is full but for this one; otherwise places were free, and this picture
// comes right after the `last` one asked for. Never a refresh that has gone by.
inline double refresh_due(const Beat& oled, double now, double last, bool waited, int ahead) {
    const double next = next_refresh(oled, now);
    if (ahead <= 1) return next;
    if (waited || last < 0) return next + (ahead - 1) * oled.period;
    return (std::max)(next, last + oled.period);
}

// How many refreshes after the one it was meant for a picture is really seen. It
// depends on the way Windows takes to the screen: none when the window has a plane of
// its own, two or so when Windows composes it. It may change from one session to the
// next, or during one, and the glasses' offset would be wrong with it: it is measured
// and made up for. More than half the pictures have to agree before it is believed: a
// card with too much to do makes one in four late, and the others still say the way. The
// offset was first found with Windows composing: that way is the one nothing is made
// up for, and it is the one taken for granted until it has been measured.
class Landing {
public:
    static constexpr int kSeen = 64, kMost = 7, kUsual = 2;

    void observe(int refreshes) {
        if (refreshes < 0 || refreshes > kMost) return;
        ++count_[refreshes];
        if (++seen_ < kSeen) return;
        for (int i = 0; i <= kMost; ++i)
            if (count_[i] * 2 > seen_) lag_ = i, known_ = true;
        std::fill(count_, count_ + kMost + 1, 0);
        seen_ = 0;
    }
    void restart() { *this = {}; }
    int lag() const { return lag_; }
    // Refreshes to add to the moment a picture is prepared for.
    int correction() const { return lag_ - kUsual; }
    bool known() const { return known_; }

private:
    int count_[kMost + 1] = {}, seen_ = 0, lag_ = kUsual;
    bool known_ = false;
};

// The opening of a lens that a row's light falls in, at the refresh that begins at
// `shown`. `row`: from 0 at the top of the screen to 1 at the bottom.
struct Fall {
    Eye eye;          // the lens that is open: left or right
    long long beat;   // of the glasses, counted from the clock's first blank
    double from;      // the middle of that light from the middle of the opening, in refreshes
};

inline Fall fall_at(const Beat& oled, const Beat& clock, const Shutter& s, double shown, double row) {
    // The blank comes first, then the rows; a row then stays as it is until it is
    // drawn again, one period later: the middle of that time is what counts.
    const double middle = shown + oled.period * (1.0 - s.scan) + row * s.scan * oled.period +
                          oled.period * 0.5;
    const double beat = beat_ms(clock.period, s);
    const double turns = (middle - clock.anchor + s.offset_ms) / beat;
    const double whole = std::floor(turns), phase = turns - whole;
    const bool second = phase >= 0.5;
    return {second != s.swapped ? Eye::Right : Eye::Left, clock.index * s.cycles + (long long)whole,
            ((second ? phase - 0.5 : phase) * 2.0 - 0.5) * beat * 0.5 / oled.period};
}

// The share of light a row is given at a refresh.
//
// A whole number of refreshes lit for each opening means rounding: at some height the
// rounding changes side, and since the glasses do not see both sides alike, a line is
// seen there. The two screens' clocks slide by a millisecond in ten minutes: the line
// climbs the screen, and flickers where the clocks tremble. So nothing is rounded: the
// light is shared between the refreshes at both ends of the opening, always as much in
// all, and always centred on the opening, whatever the row and the slide.
inline double reach_of(double lit) { return lit > 0 ? lit * 0.5 + 0.5 : 1e6; }
inline double light_at(double from, double lit) {
    return std::clamp(reach_of(lit) - std::abs(from), 0.0, 1.0);
}

struct BandTime {
    Eye eye;
    long long beat;   // of the glasses, counted from the clock's first blank
};

// What a band of rows shows at the refresh that begins at `shown`, when its refreshes
// are lit whole or not at all. `band`: its middle, from 0 at the top of the screen to 1
// at the bottom. A band's refreshes are one period apart: `lit` of them fall within
// lit/2 periods of the middle of the opening.
inline BandTime band_at(const Beat& oled, const Beat& clock, const Shutter& s, double shown,
                        double band) {
    const Fall f = fall_at(oled, clock, s, shown, band);
    return {s.lit > 0 && std::abs(f.from) >= s.lit * 0.5 ? Eye::Dark : f.eye, f.beat};
}

// Rows next to each other that show the same eye of the same pair, at one refresh: how
// far their light falls from the middle of the opening goes from row to row by steps.
struct Strip {
    int top, bottom;         // rows
    Eye eye;
    int slot;
    double first, per_row;   // at the top of the screen, and what each row adds
};

// `out` has room for as many strips as there are bands. How many there are.
inline int strips_of(const Fall* falls, const int* slot, int bands, int rows, double scan, Strip* out) {
    int made = 0;
    for (int i = 0; i < bands;) {
        int end = i + 1;
        while (end < bands && falls[end].eye == falls[i].eye && slot[end] == slot[i]) ++end;
        out[made++] = {rows * i / bands, rows * end / bands, falls[i].eye, slot[i],
                       falls[i].from - (i + 0.5) / bands * scan, scan / rows};
        i = end;
    }
    return made;
}

// Where the fast screen's blank sits against the clock's, within one of its own
// periods. It stays put when the two clocks are locked.
inline double place_of(const Beat& oled, const Beat& clock) {
    const double at = std::fmod(oled.anchor - clock.anchor, oled.period);
    return at < 0 ? at + oled.period : at;
}

// How fast that place moves, in milliseconds per second, over the last two
// seconds only: an average since the start would answer a real drift too late,
// and would remember a bad start too long.
class Slide {
public:
    void sample(double now, double place, double period) {
        if (!samples_.empty()) {
            double moved = place - last_;
            moved -= std::round(moved / period) * period;
            unwrapped_ += moved;
        }
        last_ = place;
        // Every refresh is listened to, one in a while is kept.
        if (samples_.empty() || now - samples_.back().at >= kEvery) samples_.push_back({now, unwrapped_});
        while (now - samples_.front().at > kSpan) samples_.pop_front();
    }
    bool ready() const { return samples_.size() >= 2 && samples_.back().at - samples_.front().at >= 1000.0; }
    double per_second() const {
        if (samples_.size() < 2) return 0;
        double t = 0, p = 0;
        for (const Sample& s : samples_) t += s.at, p += s.place;
        t /= double(samples_.size()), p /= double(samples_.size());
        double up = 0, down = 0;
        for (const Sample& s : samples_) up += (s.at - t) * (s.place - p), down += (s.at - t) * (s.at - t);
        return down > 0 ? up / down * 1000.0 : 0;
    }
    void restart() { samples_.clear(), unwrapped_ = 0; }

private:
    static constexpr double kSpan = 2000.0, kEvery = 40.0;
    struct Sample { double at, place; };
    std::deque<Sample> samples_;
    double last_ = 0, unwrapped_ = 0;
};

// Relief, or the same picture in both eyes. Flat until the two clocks have been
// seen to hold together, and flat again when they no longer do.
class Lock {
public:
    static constexpr double kSlide = 0.5;                  // ms per second
    static constexpr double kEnter = 1000.0, kLeave = 2000.0;

    void restart() { relief_ = false, since_ = -1; }
    void observe(double now, bool clocks_fresh, bool slide_ready, double slide) {
        if (!clocks_fresh) return restart();
        const bool steady = slide_ready && std::abs(slide) < kSlide;
        // Time is counted while what is seen speaks for the other state.
        if (steady == relief_) {
            since_ = -1;
        } else if (since_ < 0) {
            since_ = now;
        } else if (now - since_ >= (relief_ ? kLeave : kEnter)) {
            relief_ = !relief_;
            since_ = -1;
        }
    }
    bool relief() const { return relief_; }

private:
    bool relief_ = false;
    double since_ = -1;
};

// The pairs of eyes that pass from the engine to the presenter. The engine writes
// a pair in a free slot, then publishes it. A beat of the glasses takes the latest
// published pair when the first band enters it, and every band shows that pair for
// the whole beat: both eyes come from the same picture of the game, and so do the
// top and the bottom of the screen, which do not enter the beat at the same refresh.
class PairSlots {
public:
    static constexpr int kSlots = 4, kMostBands = 128;

    PairSlots() {
        std::fill(shown_, shown_ + kMostBands, -1);
        std::fill(beat_, beat_ + kMostBands, kNoBeat);
    }
    // A slot nobody shows nor is about to: the engine may write there. -1: none.
    int take_free() {
        std::lock_guard lock(m_);
        bool used[kSlots] = {};
        if (latest_ >= 0) used[latest_] = true;
        for (const Taken& t : taken_)
            if (t.slot >= 0) used[t.slot] = true;
        for (int i = 0; i < bands_; ++i)
            if (shown_[i] >= 0) used[shown_[i]] = true;
        for (int i = 0; i < kSlots; ++i)
            if (!used[i]) return i;
        return -1;
    }
    void publish(int slot) {
        std::lock_guard lock(m_);
        if (pending_) ++superseded_;
        pending_ = true;
        latest_ = slot;
        ++published_;
    }
    // The slot each band shows at this refresh, given the beat it falls in.
    void assign(const long long* beat, int* slot, int bands) {
        std::lock_guard lock(m_);
        bands_ = (std::min)(bands, int(kMostBands));
        for (int i = 0; i < bands_; ++i) {
            if (beat[i] != beat_[i]) {
                beat_[i] = beat[i];
                shown_[i] = pair_of(beat[i]);
            }
            slot[i] = shown_[i];
        }
    }
    long long published() {
        std::lock_guard lock(m_);
        return published_;
    }
    long long superseded() {
        std::lock_guard lock(m_);
        return superseded_;
    }

private:
    static constexpr long long kNoBeat = (std::numeric_limits<long long>::min)();
    // The pair a beat began with. Two beats are on the screen at most.
    struct Taken {
        long long beat = kNoBeat;
        int slot = -1;
    };
    int pair_of(long long beat) {
        for (const Taken& t : taken_)
            if (t.beat == beat) return t.slot;
        pending_ = false;
        taken_[oldest_] = {beat, latest_};
        oldest_ = 1 - oldest_;
        return latest_;
    }

    std::mutex m_;
    Taken taken_[2];
    int oldest_ = 0;
    int latest_ = -1, bands_ = 0;
    int shown_[kMostBands];
    long long beat_[kMostBands];
    long long published_ = 0;
    long long superseded_ = 0;
    bool pending_ = false;
};

}  // namespace sj3d
