// Does this depth belong to this picture?
//
// Two things are asked of every pair of neighbouring originals.
//
// Continuity. The world does not change when the player moves: one single movement
// of the eye has to explain where every surface went. Which movement does not matter,
// only that there is one, so a bare wall, which leaves three of its six numbers
// unknown, is no obstacle. What was not seen before must have been hidden: behind
// something nearer, or out of the frame. That is all that happens at a door.
//
// Coincidence. When a contour sweeps over a point, its depth and its colour change in
// the same picture. A depth that is late changes after the colour; one from elsewhere
// changes whenever it likes. Every swept point is one ballot, weighed against what
// the rest of the picture does at the same time (a lamp that flickers is no proof).
//
// The ballots add up from picture to picture, as log likelihoods do, and fade slowly:
// not to see a proof is not to see its contrary. A dark moment is crossed on what was
// known before it. A contradiction is not shown, and costs as much as the best proof
// brings: one odd picture is passed over like a blink, a fault that lasts ends it.
//
// What goes out of sight has not ceased to exist. A picture that comes without any
// depth says nothing of the world: the belief only ages. What comes back is compared
// with the last view that was believed. If too much has changed meanwhile, nothing is
// held against it, but it has to agree with its colours all over again.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <span>

#include "core/depth_cloud.h"

namespace sj3d::conviction {

constexpr int W = kSignalWidth, H = kSignalHeight;

struct Ballots {
    unsigned with = 0, before = 0;             // swept points: colour changed now, or one picture ago
    unsigned rest_with = 0, rest_before = 0;   // the same, where the depth did not change
    float evidence = 0;                        // log likelihood, for (+) or against (-)
    std::array<float, 12> local{};             // the same, region by region
    std::array<float, 12> late{};              // for a depth that comes after its colour
    std::array<float, 12> swept{};             // how many points had their say there
};

struct Passage {
    bool explained = false;      // one movement accounts for what is seen
    float seen = 0, revealed = 0, impossible = 0;   // shares of the points
    float worst = 0;             // share of what is new, where there is most of it
    float likeness = 1;          // of the drawing, each colour followed to where it was
    unsigned strange = 0;        // regions that are mostly something else
    float sweep = 0;             // how far the picture slid, in points
    cloud::Pose pose{};
};

using Changes = std::array<uint8_t, size_t(W) * H>;   // of the colour; 255 = interface
constexpr uint8_t kInterface = 255;

inline void colour_changes(const SignalGrid& old, const SignalGrid& now, Changes& out) {
    for (size_t i = 0; i < out.size(); ++i)
        out[i] = (old[i].rgb | now[i].rgb) >> 24
                     ? kInterface
                     : uint8_t((std::min)(254, cloud::difference(old[i].rgb, now[i].rgb)));
}

inline Ballots coincidence(const SignalGrid& old, const SignalGrid& now, bool reversed, bool flip,
                           const Changes& current, const Changes& previous) {
    constexpr int kNoise = 2;
    constexpr float kOdds = 1.0f;        // a true sweep multiplies the odds by e at least
    constexpr float kTogether = 4.0f;    // neighbours swept by one contour are not independent
    Ballots b;
    unsigned tile[12][2]{};
    for (int y = 2; y < H - 2; ++y) for (int x = 2; x < W - 2; ++x) {
        const int i = y * W + x, j = flip ? (H - 1 - y) * W + x : i;
        if (current[j] == kInterface || previous[j] == kInterface) continue;
        const bool with = current[j] > previous[j] + kNoise, before = previous[j] > current[j] + kNoise;
        if (!with && !before) continue;
        const float p = reversed ? old[i].z : 1 - old[i].z, q = reversed ? now[i].z : 1 - now[i].z;
        const bool swept = std::abs(p - q) > .15f * (std::max)(p, q);
        (swept ? with ? b.with : b.before : with ? b.rest_with : b.rest_before)++;
        if (swept) ++tile[y / (H / 3) * 4 + x / (W / 4)][with];
    }
    const float odds = (b.rest_with + 2.f) / (b.rest_before + 2.f);
    const float p0 = odds / (1 + odds), o = odds * std::exp(kOdds), p1 = o / (1 + o);
    const float yes = std::log(p1 / p0) / kTogether, no = std::log((1 - p1) / (1 - p0)) / kTogether;
    b.evidence = b.with * yes + b.before * no;
    // Chance is no accusation. Late is another hypothesis than true, as far from chance.
    const float l = odds * std::exp(-kOdds), p2 = l / (1 + l);
    const float after = std::log(p2 / p0) / kTogether, first = std::log((1 - p2) / (1 - p0)) / kTogether;
    for (int k = 0; k < 12; ++k) {
        b.local[k] = tile[k][1] * yes + tile[k][0] * no;
        b.late[k] = tile[k][1] * after + tile[k][0] * first;
        b.swept[k] = float(tile[k][0] + tile[k][1]);
    }
    return b;
}

// Six unknowns, damped: a direction the surfaces say nothing of stays at rest.
struct Movement {
    double a[6][7]{};
    unsigned pairs = 0;
    void add(cloud::Point p, cloud::Point n, float residual) {
        const auto w = p.cross(n);
        const double row[] = {w.x, w.y, w.z, n.x, n.y, n.z, -residual};
        const double weight = .005 / (std::max)(.005, std::abs(double(residual)));
        for (int i = 0; i < 6; ++i) for (int j = i; j < 7; ++j) a[i][j] += weight * row[i] * row[j];
        ++pairs;
    }
    bool step(cloud::Pose& pose) {        // true once it hardly moves any more
        double trace = 0;
        for (int i = 0; i < 6; ++i) trace += a[i][i];
        for (int i = 0; i < 6; ++i) {
            a[i][i] += 1e-5 * trace + 1e-12;
            for (int j = 0; j < i; ++j) a[i][j] = a[j][i];
        }
        for (int i = 0; i < 6; ++i) {       // symmetric, positive: no pivoting
            for (int j = 6; j >= i; --j) a[i][j] /= a[i][i];
            for (int k = 0; k < 6; ++k) if (k != i)
                for (int j = 6; j >= i; --j) a[k][j] -= a[k][i] * a[i][j];
        }
        pose.rotation = pose.rotation + cloud::Point{float(a[0][6]), float(a[1][6]), float(a[2][6])};
        pose.translation = pose.translation + cloud::Point{float(a[3][6]), float(a[4][6]), float(a[5][6])};
        double most = 0;
        for (const auto& row : a) most = (std::max)(most, std::abs(row[6]));
        return most < 2e-4;
    }
};

// The picture itself has become another one (a film, a menu, a cut) while the depth went
// on as if nothing had happened. A light that comes or goes keeps the drawing.
struct Drawing {
    double a = 0, b = 0, aa = 0, bb = 0, ab = 0;
    unsigned n = 0;
    static bool around(const SignalGrid& g, int i, double& sum) {
        uint32_t ui = 0;
        unsigned s = 0;
        for (int k : {i - W - 1, i - W, i - W + 1, i - 1, i, i + 1, i + W - 1, i + W, i + W + 1}) {
            const auto c = g[k].rgb;
            ui |= c >> 24;
            s += (c & 255) + (c >> 8 & 255) + (c >> 16 & 255);
        }
        sum = s;
        return !ui;
    }
    void add(const SignalGrid& old, int i, const SignalGrid& now, int j) {
        double p, q;
        if (!around(old, i, p) || !around(now, j, q)) return;
        a += p, b += q, aa += p * p, bb += q * q, ab += p * q, ++n;
    }
    float likeness() const {
        if (n < 200) return 0;
        const double va = aa / n - a / n * a / n, vb = bb / n - b / n * b / n;
        constexpr double kFlat = 27. * 27. * .25;     // half a code of contrast
        if (va < kFlat && vb < kFlat) return 1;       // nothing drawn, before or after
        if (va < kFlat || vb < kFlat) return (std::max)(va, vb) < 8 * kFlat ? 1.f : 0.f;   // fading
        return float((ab / n - a / n * b / n) / std::sqrt(va * vb));
    }
};

// One try, from a movement that is supposed. False when nothing comes of it.
inline bool settle(const SignalGrid& old, const SignalGrid& now, const cloud::View& view, cloud::Pose& pose) {
    for (int iteration = 0; iteration < 6; ++iteration) {
        Movement m;
        for (int y = 3; y < H - 2; y += 3) for (int x = 3; x < W - 2; x += 3) {
            const float q = view.q(now[y * W + x]);
            if (q <= .001f || now[view.colour(y * W + x)].rgb >> 24) continue;
            const auto p = pose.apply(view.ray(x, y) * (1 / q));
            float u, v;
            cloud::Point n;
            if (!view.project(p, u, v)) continue;
            const int X = int(u + .5f), Y = int(v + .5f);
            if (old[view.colour(Y * W + X)].rgb >> 24 || !view.plane(old, X, Y, n)) continue;
            const float residual = n.dot(p) - 1;
            if (std::abs(residual) < .065f) m.add(p, n, residual);
        }
        if (m.pairs < 150) return false;
        const bool settled = m.step(pose);
        if (!(pose.rotation.dot(pose.rotation) < .04f && pose.translation.dot(pose.translation) < .09f)) return false;
        if (settled) break;
    }
    return true;
}

// How many of a few points land on the surface they left.
inline unsigned landing(const SignalGrid& old, const SignalGrid& now, const cloud::View& view, const cloud::Pose& pose) {
    unsigned n = 0;
    for (int y = 6; y < H - 4; y += 6) for (int x = 6; x < W - 4; x += 4) {
        const float q = view.q(now[y * W + x]);
        if (q <= .001f) continue;
        const auto p = pose.apply(view.ray(x, y) * (1 / q));
        float u, v;
        if (!view.project(p, u, v)) continue;
        n += std::abs(view.q(old[int(v + .5f) * W + int(u + .5f)]) * p.z - 1) < .02f;
    }
    return n;
}

inline void examine(const SignalGrid& old, const SignalGrid& now, const cloud::View& view, Passage& r) {
    unsigned points = 0, seen = 0, revealed = 0, impossible = 0, tile[12][2]{};
    float slid = 0;
    Drawing drawing;
    for (int y = 2; y < H - 2; y += 2) for (int x = 2; x < W - 2; x += 2) {
        const int i = y * W + x;
        const float q = view.q(now[i]);
        if (q <= .001f || now[view.colour(i)].rgb >> 24) continue;
        const auto p = r.pose.apply(view.ray(x, y) * (1 / q));
        float u, v;
        if (!view.project(p, u, v)) continue;     // it has just entered the frame
        const int k = int(v) * W + int(u), at = int(v + .5f) * W + int(u + .5f);
        float nearest = -1e9f, farthest = 1e9f;
        for (int c : {k, k + 1, k + W, k + W + 1}) {
            const float before = view.q(old[c]) * p.z;   // > 1: in front of the point
            nearest = (std::max)(nearest, before);
            farthest = (std::min)(farthest, before);
        }
        ++points;
        slid += std::hypot(u - x, v - y);
        auto& t = tile[y / (H / 3) * 4 + x / (W / 4)];
        ++t[0];
        if (at % W >= 1 && at % W < W - 1 && at >= W && at < (H - 1) * W) drawing.add(old, view.colour(at), now, view.colour(i));
        if (farthest <= 1.03f && nearest >= .97f) { ++seen; ++t[1]; }
        else if (farthest > 1.03f) ++revealed;           // hidden until now
        else ++impossible;                               // we were looking through it
    }
    r.explained = false;
    r.worst = 0;
    r.strange = 0;
    if (points < 400) return;
    r.sweep = slid / points;
    r.seen = float(seen) / points;
    r.revealed = float(revealed) / points;
    r.impossible = float(impossible) / points;
    r.likeness = drawing.likeness();
    for (int k = 0; k < 12; ++k) if (tile[k][0] >= 60) {
        const float other = 1 - float(tile[k][1]) / tile[k][0];
        r.worst = (std::max)(r.worst, other);
        r.strange |= unsigned(other > .30f) << k;
    }
    r.explained = r.seen >= .90f && r.impossible <= .06f && r.worst <= .60f;
}

// The eye has inertia: the movement is looked for where the last one leads. Only when
// that fails are a few quick turns tried.
inline Passage passage(const SignalGrid& old, const SignalGrid& now, const SignalFrame& info,
                       const cloud::Pose& expected) {
    Passage r;
    r.strange = 0xfff;
    if (!info.width || !info.height) return r;
    const bool rev = info.source.reversed, flip = info.source.flip;
    float sum = 0;
    unsigned count = 0;
    for (int y = 2; y < H - 2; y += 4) for (int x = 2; x < W - 2; x += 4) {
        const float q = rev ? old[y * W + x].z : 1 - old[y * W + x].z;
        if (q > 1e-7f) { sum += q; ++count; }
    }
    if (count < 200 || !(sum > 0)) return r;
    const cloud::View view{W * .5f, H * .5f * float(info.width) / float(info.height), count / sum, rev, flip};
    r.pose = expected;
    if (settle(old, now, view, r.pose)) {
        examine(old, now, view, r);
        if (r.explained) return r;
    }
    unsigned best = 0;
    cloud::Pose start{};
    for (int pitch = -1; pitch <= 1; ++pitch) for (int yaw = -8; yaw <= 8; ++yaw) {
        const cloud::Pose turn{{.02f * pitch, .0125f * yaw, 0}, {}};
        const unsigned n = landing(old, now, view, turn);
        if (n > best) best = n, start = turn;
    }
    Passage second;
    second.strange = 0xfff;
    second.pose = start;
    if (settle(old, now, view, second.pose)) examine(old, now, view, second);
    return second.explained || second.seen > r.seen ? second : r;
}

// The eye, or its sub-pixel tremor, moves every surface. A region whose depth changed in
// every picture, and now keeps it to the last bit while the rest goes on changing, was
// not written again. Neither was any of them, if the colours go on living everywhere.
// To have stood still from the start is no fault: a wall one walks along does.
struct Pulse {
    static constexpr uint8_t kRegular = 1;
    std::array<uint8_t, 12> beats{};      // pictures in a row, so far, that changed the region
    std::array<bool, 12> moved{};
    unsigned stopped = 0;                 // the regions in question

    // old is the very original before, believed or not: a copy is a copy of that one.
    bool stops(const SignalGrid& old, const SignalGrid& now, bool flip) {
        unsigned others = 0, still = 0, alive = 0;
        stopped = 0;
        for (int k = 0; k < 12; ++k) {
            const int x0 = k % 4 * (W / 4), y0 = k / 4 * (H / 3);
            const float first = now[y0 * W + x0].z;
            unsigned changed = 0, shaped = 0, colour = 0;
            for (int y = y0; y < y0 + H / 3; ++y) for (int x = x0; x < x0 + W / 4; ++x) {
                const int i = y * W + x, j = (flip ? H - 1 - y : y) * W + x;
                changed += old[i].z != now[i].z;
                shaped += now[i].z != first;
                colour += !((old[j].rgb | now[j].rgb) >> 24) && cloud::difference(old[j].rgb, now[j].rgb) > 1;
            }
            moved[k] = changed >= 20;
            others += moved[k];
            if (moved[k] || shaped < 100 || beats[k] < kRegular) continue;
            ++still;
            stopped |= 1u << k;
            alive += colour >= 12;
        }
        return still && (others >= 6 || alive);
    }
    void keep() {
        for (int k = 0; k < 12; ++k) beats[k] = moved[k] ? uint8_t((std::min)(int(kRegular), beats[k] + 1)) : uint8_t(0);
    }
};

class Belief {
public:
    static constexpr float kMost = 12, kTake = 8, kLet = 2;
    static constexpr float kFadeMs = 1000;     // without a word for or against
    static constexpr float kOne = 4;           // the most a single picture may say, for or against
    static constexpr float kLate = 4;          // where one region alone says no
    static constexpr float kProven = 2;        // where one region alone says yes
    static constexpr float kSaccade = 2;       // points from one picture to the next
    static constexpr unsigned kPlaced = 3;     // of them with every contour of the depth on one of the drawing
    static constexpr float kStray = .5f, kSpoken = 24;
    static constexpr unsigned kRegions = 5;
    static constexpr float kProbation = 6;     // the most that outlives a gap
    static constexpr unsigned kAgreed = 6;     // pictures in a row, to come back without a proof
    static constexpr float kBlinkMs = 60;      // an odd picture is passed over, not believed

    enum class Verdict : uint8_t { None, Fine, Movement, Drawing, Stuck, Region };

    void reset() {
        level_ = 0;
        agreed_ = placed_ = 0;
        held_ = known_ = heard_ = seeded_ = carried_ = false;
        local_.fill(0);
        late_.fill(0);
        swept_.fill(0);
        pulse_ = {};
        pose_ = {};
        pace_ = 1;
        doubt_ = 0;
        verdict_ = Verdict::None;
    }
    // A stricter examination has just accepted this very picture.
    void trust() {
        level_ = kMost;
        seeded_ = held_ = carried_ = true;
        doubt_ = 0;
    }
    float level() const { return level_; }
    bool held() const { return held_; }                         // this picture may be shown
    // The next one deserves a look. A source that was proven before may come back on the
    // strength of its colours alone, once they have said enough.
    bool waiting(bool proven = false) const {
        return !doubt_ && (seeded_ ? level_ > kLet : proven && level_ > kTake && agreed_ >= kAgreed && placed_ >= kPlaced && everywhere());
    }
    Verdict verdict() const { return verdict_; }
    const Passage& passage() const { return passage_; }
    const Ballots& ballots() const { return ballots_; }

    // One more picture, dt after the one before. It is compared with the last one that
    // was believed. False when it contradicts that one.
    // After a gap there was no depth in the original before. proven: this source has
    // already been accepted by a stricter examination.
    bool learn(const SignalGrid& before, const SignalGrid& now, const SignalFrame& info, float dt,
               bool gap = false, bool proven = false) {
        held_ = false;
        ballots_ = {};
        passage_ = {};
        if (!known_) {
            accept(now, info);
            verdict_ = Verdict::None;
            return true;
        }
        since_ += dt;
        const float fade = std::exp(-dt / kFadeMs);
        level_ *= fade;
        for (int k = 0; k < 12; ++k) local_[k] *= fade, late_[k] *= fade, swept_[k] *= fade;
        auto expected = pose_;
        // In pictures: the clock of the system only advances every 15 ms.
        const float steps = info.picture > at_ ? float((std::min)(info.picture - at_, uint64_t(8))) : 1.f;
        const float stride = steps / pace_;
        expected.rotation = expected.rotation * stride;
        expected.translation = expected.translation * (stride * scale_ / (std::max)(scale(seen_, info), 1e-12f));
        passage_ = conviction::passage(seen_, now, info, expected);
        verdict_ = !passage_.explained ? Verdict::Movement : passage_.likeness < .5f ? Verdict::Drawing
                 : pulse_.stops(gap ? seen_ : before, now, info.source.flip) ? Verdict::Stuck : Verdict::Fine;
        if (gap) heard_ = false, level_ = (std::min)(level_, kProbation);   // which colours changed just before is not known
        if (verdict_ != Verdict::Fine && gap) {
            // Too much happened out of sight. Neither for nor against.
            const auto verdict = verdict_;
            reset();
            accept(now, info);
            verdict_ = verdict;
            return false;
        }
        if (verdict_ != Verdict::Fine) {
            // One picture may be odd. If the world does not come back, it has changed,
            // and what is seen now is the start of something else.
            heard_ = false;
            agreed_ = placed_ = 0;
            level_ = (std::max)(0.f, level_ - kOne);
            if (since_ <= kBlinkMs) return false;
            level_ = 0;
            carried_ = false;
            // What was contradicted has to be proven where it was.
            doubt_ |= verdict_ == Verdict::Movement ? passage_.strange : verdict_ == Verdict::Stuck ? pulse_.stopped : 0xfffu;
            pose_ = {};
            pace_ = 1;
            local_.fill(0);
            late_.fill(0);
            swept_.fill(0);
            pulse_ = {};
            accept(now, info);
            return false;
        }
        pulse_.keep();
        pose_ = passage_.pose;
        pace_ = steps;
        scale_ = scale(seen_, info);
        std::swap(current_, previous_);
        colour_changes(seen_, now, changes_[current_]);
        // During a saccade the colours say nothing, as the eye knows: they change everywhere.
        if (heard_ && passage_.sweep < kSaccade) ballots_ = coincidence(seen_, now, info.source.reversed, info.source.flip,
                                           changes_[current_], changes_[previous_]);
        accept(now, info);
        heard_ = true;
        for (int k = 0; k < 12; ++k) {
            local_[k] = std::clamp(local_[k] + ballots_.local[k], -kOne, kOne);
            swept_[k] += ballots_.swept[k];
            late_[k] = std::clamp(late_[k] + ballots_.late[k], 0.f, 2 * kLate);
            if (late_[k] > kLate) verdict_ = Verdict::Region;
            if (local_[k] >= kProven) doubt_ &= ~(1u << k);
        }
        level_ = std::clamp(level_ + std::clamp(ballots_.evidence, -kOne, kOne), 0.f, kMost);
        agreed_ = verdict_ == Verdict::Region ? 0 : agreed_ + 1;
        if (verdict_ == Verdict::Region) {
            level_ = (std::max)(0.f, level_ - kOne);
            return false;
        }
        carried_ = carried_ && level_ > kLet;
        if (!seeded_ && proven) placed_ += cloud::registration(now, info.source.reversed, info.source.flip).local;
        seeded_ = seeded_ || waiting(proven);
        held_ = seeded_ && !doubt_ && (carried_ || level_ > kTake);
        carried_ = held_;
        return true;
    }

private:
    // Nothing was proven of this view as a whole: several of its regions must say yes,
    // and none may have spoken at length without saying it. A foreign piece does not
    // change with its colours.
    bool everywhere() const {
        unsigned yes = 0;
        for (int k = 0; k < 12; ++k) {
            if (local_[k] < -kStray || (swept_[k] >= kSpoken && local_[k] < kProven)) return false;
            yes += local_[k] >= kProven;
        }
        return yes >= kRegions;
    }
    // Distances are counted in the mean depth of the picture that was left.
    static float scale(const SignalGrid& g, const SignalFrame& info) {
        float sum = 0;
        for (int y = 2; y < H - 2; y += 4) for (int x = 2; x < W - 2; x += 4)
            sum += info.source.reversed ? g[y * W + x].z : 1 - g[y * W + x].z;
        return sum > 0 ? 1 / sum : 0;
    }
    void accept(const SignalGrid& g, const SignalFrame& info) {
        seen_ = g;
        at_ = info.picture;
        since_ = 0;
        known_ = true;
    }
    SignalGrid seen_{};
    Changes changes_[2]{};
    unsigned current_ = 0, previous_ = 1;
    bool known_ = false, heard_ = false, seeded_ = false, held_ = false, carried_ = false;
    float level_ = 0, since_ = 0, pace_ = 1, scale_ = 0;
    uint64_t at_ = 0;                           // the picture last believed
    cloud::Pose pose_{};
    unsigned doubt_ = 0, agreed_ = 0, placed_ = 0;
    std::array<float, 12> local_{}, late_{}, swept_{};
    Verdict verdict_ = Verdict::None;
    Pulse pulse_{};
    Passage passage_{};
    Ballots ballots_{};
};

}  // namespace sj3d::conviction
