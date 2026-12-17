// The relief while walking, and through a door. The scenes are dark on purpose: that is
// where the colour has nothing to say, and where the relief used to be lost.
#include <cmath>
#include <cstdlib>
#include <memory>

#include "check.h"
#include "core/conviction.h"
#include "core/depth_signals.h"
#include "core/surface_memory.h"

using namespace sj3d;

namespace {

struct Walk {
    float ahead = 0, aside = 0, turn = 0;
    float light = 1;
    int jitter = 0;
    bool shelves = false;
};

float halton(int i, int base) {
    float f = 1, r = 0;
    for (; i > 0; i /= base) f /= base, r += f * (i % base);
    return r - .5f;
}

// A wall three metres away, a doorway one metre wide, and a furnished room behind it.
SignalGrid house(const Walk& eye) {
    SignalGrid g;
    const float c = std::cos(eye.turn), s = std::sin(eye.turn);
    const float jx = eye.jitter ? halton(eye.jitter % 8 + 1, 2) : 0, jy = eye.jitter ? halton(eye.jitter % 8 + 1, 3) : 0;
    for (int y = 0; y < 90; ++y) for (int x = 0; x < 160; ++x) {
        const float u = (x - 79.5f + jx) / 80, v = (y - 44.5f + jy) / 80;
        const float dx = c * u + s, dz = c - s * u, dy = v;
        float best = 1e9f;
        int what = 0;
        float a = 0, b = 0;
        const auto plane = [&](float t, int id, auto inside) {
            if (!(t > .05f) || t >= best) return;
            const float X = eye.aside + dx * t, Y = dy * t, Z = eye.ahead + dz * t;
            if (!inside(X, Y, Z)) return;
            best = t, what = id;
            a = id == 1 || id == 2 || (id >= 6 && id != 9) ? X : Z;
            b = id == 3 || id == 4 ? X : Y;
        };
        const auto all = [](float, float, float) { return true; };
        plane((3 - eye.ahead) / dz, 1, [](float X, float Y, float) { return std::abs(X) > .5f || Y < -1.f; });
        plane((9 - eye.ahead) / dz, 2, all);
        plane(1.2f / dy, 3, all);
        plane(-1.6f / dy, 4, all);
        plane((2.6f - eye.aside) / dx, 5, all);
        plane((-2.6f - eye.aside) / dx, 5, all);
        plane((5.2f - eye.ahead) / dz, 6, [](float X, float Y, float) { return X > .25f && X < 1.1f && Y > -.2f; });
        plane((6.8f - eye.ahead) / dz, 7, [](float X, float Y, float) { return X > -1.3f && X < -.3f && Y > -.6f; });
        // Small things hung before the wall ahead and the one on the right.
        const auto small = [](float p, float q) {
            const float row = std::round((q + .17f) / .6f);       // no two rows alike, nor a mirror of one
            p += .37f * row + .11f * row * row;
            const float column = std::round(p / .8f), wide = .09f + .05f * float(int(std::abs(column + 2 * row)) % 3);
            return std::abs(p - column * .8f) < wide && std::abs(q + .17f - row * .6f) < .22f - wide * .5f;
        };
        if (eye.shelves) {
            plane((2.0f - eye.ahead) / dz, 8, [&](float X, float Y, float) { return std::abs(X) > .55f && small(X, Y); });
            plane((1.5f - eye.aside) / dx, 9, [&](float, float Y, float Z) { return small(Z, Y); });
        }
        const int check = int(std::floor(3 * a + 40)) + int(std::floor(3 * b + 40));
        const float shade = (3 + 2 * (what % 4) + 4 * (check & 1)) * eye.light;
        g[y * 160 + x] = {uint32_t(shade + .5f) * 0x010101u, .01f / best};
    }
    return g;
}

SignalFrame frame(unsigned i, FollowMode mode, uint64_t token = 1) {
    SignalFrame f{{1, 2, token, true, false, 1}, 1000 + i, 5000 + i * 10u, 7, 2560, 1440, 24, 0, 2560, 1440,
                  false, mode, i + 1, true, true};
    return f;
}

struct Player {
    std::unique_ptr<SignalHistory> history = std::make_unique<SignalHistory>();
    std::unique_ptr<SurfaceMemory> memory = std::make_unique<SurfaceMemory>();
    SurfaceHints hints;
    unsigned i = 0;
    uint64_t token = 1;
    Player() { memory->configure({1, 1}); history->carry(true); }
    // The survey votes at first, then has nothing to say. What follows is asked for
    // exactly as the add-on does it.
    FollowMode next(bool voted) const {
        return voted ? FollowMode::Admitted : history->mapped(token) ? FollowMode::Map
             : history->continuous() ? FollowMode::Continue
             : history->believes(2, true) ? FollowMode::Map : FollowMode::Off;
    }
    bool see(const SignalGrid& g, bool voted) {
        const auto mode = next(voted);
        history->append(frame(i++, mode, token), g, nullptr, memory.get(), &hints);
        return mode == FollowMode::Admitted || (conditional(mode) && history->motion().maintained);
    }
};

}  // namespace

TEST(conviction_keeps_the_relief_through_a_door) {
    for (const float light : {1.f, .6f}) for (const float side : {0.f, .25f}) {
        Player p;
        unsigned shown = 0, longest = 0, run = 0;
        constexpr unsigned kVoted = 30, kWalk = 190;
        for (unsigned i = 0; i < kWalk; ++i) {
            const Walk eye{.028f * i, side * std::sin(i * .03f), .06f * std::sin(i * .02f), light, int(i + 1)};
            const bool ok = p.see(house(eye), i < kVoted);
            if (i < kVoted) continue;
            shown += ok;
            longest = (std::max)(longest, run = ok ? 0 : run + 1);
        }
        std::printf("    light %.1f side %.2f: %u of %u in relief, longest gap %u\n", light, side, shown, kWalk - kVoted, longest);
        CHECK(shown >= (kWalk - kVoted) * 97 / 100);
        CHECK(longest <= 4);
    }
}

TEST(conviction_crosses_a_dark_threshold) {
    Player p;
    unsigned lost = 0;
    for (unsigned i = 0; i < 150; ++i) {
        // One second goes by with nothing to see at all, half way through the door.
        const float dark = std::clamp(std::abs(float(i) - 95.f) / 12 - 2.2f, 0.f, 1.f);
        const bool ok = p.see(house({.03f * i, 0, 0, dark, int(i + 1)}), i < 30);
        lost += i >= 30 && !ok;
    }
    std::printf("    lost %u of 120\n", lost);
    CHECK(lost <= 4);
}

TEST(conviction_follows_a_quick_turn) {
    for (const float speed : {.01f, .025f, .04f}) {
        Player p;
        unsigned lost = 0;
        for (unsigned i = 0; i < 90; ++i) {
            const float turn = i < 30 ? 0 : .5f * std::sin((i - 30) * speed * 2);
            lost += !p.see(house({1.5f + .01f * i, .1f, turn, 1, int(i + 1)}), i < 30) && i >= 30;
            if (std::getenv("SJ3D_TRACE_CHAIN") && i >= 29) { const auto& b = p.history->motion().belief; std::printf("%u turn %.3f level %.1f ev %.2f verdict %u imp %.3f worst %.2f like %.2f\n", i, turn, b.level, b.evidence, b.verdict, b.impossible, b.worst, b.likeness); }
        }
        std::printf("    %.0f degrees a second: lost %u of 60\n", speed * 100 * 57.3f, lost);
        CHECK(lost <= 6);
    }
}

// Each fault arrives in the middle of a walk that was believed.
TEST(conviction_ends_with_a_contradiction) {
    enum Fault { Film, Elsewhere, Patch, Late, Corner, Receipt, Resource, Writer, kFaults };
    const char* names[] = {"film", "another world", "patch", "late by 3", "corner left behind", "receipt", "resource", "writer"};
    for (int fault = 0; fault < kFaults; ++fault) {
        Player p;
        unsigned before = 0, shown = 0, end = 0;
        SignalGrid held{};
        for (unsigned i = 0; i < 110; ++i) {
            const auto at = [](unsigned n) { return house({.028f * n, 0, .05f * std::sin(n * .05f), 1, int(n + 1)}); };
            auto g = at(i);
            if (i == 59) held = g;
            const bool wrong = i >= 60;
            if (wrong) {
                const auto other = house({4.5f + .02f * i, .9f, .5f, 1, int(i + 1)});
                const auto late = at(i - 3);
                for (int k = 0; k < 14400; ++k) {
                    const int x = k % 160, y = k / 160;
                    if (fault == Film) g[k].rgb = uint32_t(4 + 9 * (((x + int(i)) / 9 + y / 7) & 1)) * 0x010101u;
                    if (fault == Elsewhere) g[k].z = other[k].z;
                    if (fault == Patch && x >= 40 && x < 100 && y >= 30 && y < 75) g[k].z = .01f / (1.5f + .3f * (x / 12 & 1));
                    if (fault == Late) g[k].z = late[k].z;
                    if (fault == Corner && x < 40 && y >= 60) g[k].z = held[k].z;
                }
            }
            const auto mode = p.next(i < 30);
            auto f = frame(i, mode);
            if (wrong && fault == Receipt) f.stamp = 60;
            if (wrong && fault == Resource) f.source.resource = 3;
            if (wrong && fault == Writer) f.source.writer = 5;
            p.history->append(f, g, nullptr, p.memory.get(), &p.hints);
            const bool ok = conditional(mode) && p.history->motion().maintained;
            if (i >= 50 && !wrong) before += ok;
            if (wrong && ok) ++shown, end = i - 59;
        }
        std::printf("    %-18s shown %u of 50, the last one after %u\n", names[fault], shown, end);
        CHECK(before == 10);
        CHECK_MSG(shown <= (fault == Late ? 8u : 2u), "%s", names[fault]);
    }
}

TEST(conviction_survives_a_new_number_not_a_long_silence) {
    Player p;
    unsigned lost = 0;
    for (unsigned i = 0; i < 100; ++i) {
        if (i == 60) p.token = 2;     // the survey counts its tracks again: same texture
        lost += !p.see(house({.02f * i, 0, 0, 1, int(i + 1)}), i < 30) && i >= 30;
    }
    std::printf("    lost %u around a new track number\n", lost);
    CHECK(lost <= 3);
    // Blackness that lasts: nothing is known any more.
    unsigned until = 0;
    for (unsigned i = 100; i < 500; ++i)
        if (p.see(house({2, 0, 0, (std::max)(0.f, 1 - (i - 99) / 20.f), int(i + 1)}), false)) until = i - 99;
    std::printf("    %u pictures of blackness believed\n", until);
    CHECK(until >= 100 && until < 250);
}

TEST(conviction_only_prolongs_what_was_proven) {
    Player p;
    unsigned shown = 0;
    for (unsigned i = 0; i < 120; ++i) {
        auto f = frame(i, FollowMode::Map);
        p.history->append(f, house({.02f * i, 0, 0, 1, int(i + 1)}), nullptr, p.memory.get(), &p.hints);
        shown += p.history->motion().result == FollowResult::Believed && !i;
        if (i < 3) CHECK(!p.history->motion().maintained);
    }
    CHECK(!shown);
}

// A depth that was not copied again under a new picture is refused at once, be it the
// first time. A game that stops repeats both together: that picture is still itself.
TEST(conviction_refuses_a_copy_that_was_not_made_but_not_a_pause) {
    for (int part = 0; part < 3; ++part) {          // all of the depth, a corner, the whole original
        Player p;
        SignalGrid last{};
        unsigned copied = 0, lost = 0;
        for (unsigned i = 0; i < 100; ++i) {
            auto g = house({.028f * i, 0, .05f * std::sin(i * .05f), 1, int(i + 1)});
            const auto made = g;
            const bool fault = i == 34 || i == 60 || i == 80;
            if (fault) for (int k = 0; k < 14400; ++k) {
                if (part == 2) g[k] = last[k];
                else if (part == 0 || (k % 160 < 40 && k / 160 >= 60)) g[k].z = last[k].z;
            }
            const bool ok = p.see(g, i < 30);
            copied += fault && ok;
            lost += !fault && i >= 30 && !ok;
            last = made;
        }
        std::printf("    %s: %u of 3 shown, %u others lost\n", part == 2 ? "pause" : part ? "corner" : "depth", copied, lost);
        CHECK(part == 2 ? copied == 3 : !copied);
        CHECK(lost <= 3);
    }
}

namespace {
enum Return { True, Late1, Late2, Late3, Other, Cinema, HalfLate, Aside, Upside, Frozen, Piece, kReturns };
const char* const returns[] = {"true", "late by 1", "late by 2", "late by 3", "another world", "film", "half late",
                               "a cell aside", "upside down", "frozen", "patch"};
struct Back { unsigned shown = 0, first = 999, bad = 0; };

// A walk that was proven; then nothing but colours; then a depth that is right, or not.
// turned: the player faces something else when it comes back.
Back comes_back(unsigned hole, float turned, int fault, unsigned seed, bool proven = true, uint64_t resource = 2) {
    Player p;
    Back r;
    const auto at = [&](unsigned n) {
        const bool after = n >= 40 + hole;
        const float s = float(seed);
        return house({.04f * s + .012f * n - 1.2f, .05f * s - .1f, (after ? turned : 0.f) + .12f * std::sin(n * .07f + s), 1, int(n + 1), true});
    };
    static SignalGrid frozen, g, back, other, made;     // too large for the stack
    frozen = at(39);
    for (unsigned i = 0; i < 40 + hole + 60; ++i) {
        g = at(i);
        const bool out = i >= 40 && i < 40 + hole, after = i >= 40 + hole;
        if (after) {
            p.token = 9;
            back = at(i - (fault == Late1 || fault == HalfLate ? 1 : fault == Late2 ? 2 : fault == Late3 ? 3 : 0));
            other = house({4.5f + .02f * i, .9f, .5f + .1f * std::sin(i * .06f), 1, int(i + 1), true});
            made = g;
            for (int k = 0; k < 14400; ++k) {
                const int x = k % 160, y = k / 160;
                if (fault >= Late1 && fault <= Late3) g[k].z = back[k].z;
                if (fault == HalfLate && x < 80) g[k].z = back[k].z;
                if (fault == Other) g[k].z = other[k].z;
                if (fault == Cinema) g[k].rgb = other[k].rgb;
                if (fault == Aside) g[k].z = made[y * 160 + (x + 1) % 160].z;
                if (fault == Upside) g[k].z = made[(89 - y) * 160 + x].z;
                if (fault == Frozen) g[k].z = frozen[k].z;
                if (fault == Piece && x >= 40 && x < 100 && y >= 30 && y < 75) g[k].z = other[k].z;
            }
        }
        auto mode = p.next(proven && i < 30);
        if (out) mode = FollowMode::Off;
        auto f = frame(i, mode, p.token);
        if (out) f.source.resource = f.source.token = 0;
        if (after && resource != 2) {
            f.source.resource = resource;
            f.follow = mode = p.history->believes(resource, true) ? FollowMode::Map : FollowMode::Watch;
        }
        p.history->append(f, g, nullptr, p.memory.get(), &p.hints);
        const bool ok = conditional(mode) && p.history->motion().maintained;
        if (!after || !ok) continue;
        r.first = (std::min)(r.first, i - 40 - hole);
        ++r.shown;
    }
    return r;
}
}  // namespace

TEST(conviction_outlives_what_is_out_of_sight) {
    for (const float turned : {0.f, 1.3f}) for (const unsigned hole : {2u, 15u, 60u}) {
        std::printf("    %u without a depth, %s\n", hole, turned ? "then another view" : "same view");
        for (int fault = 0; fault < kReturns; ++fault) {
            unsigned shown = 0, worst = 0, first = 0;
            for (unsigned seed = 0; seed < 6; ++seed) {
                const auto r = comes_back(hole, turned, fault, seed);
                shown += r.shown;
                worst = (std::max)(worst, r.shown);
                first = (std::max)(first, r.first);
            }
            std::printf("        %-14s shown %3u of 360, at worst %2u of 60, first after %u at the latest\n", returns[fault], shown, worst, first);
            if (fault == True) {
                CHECK(shown > (hole == 2 && !turned ? 350u : 150u));
                if (hole == 2 && !turned) CHECK(!first);      // at once
            }
            // Wholly from elsewhere, from before, or the wrong way up: never.
            if (fault == Other || fault == Cinema || fault == Upside || fault == Frozen) CHECK(!shown);
            if (fault >= Late1 && fault <= Late3) CHECK(shown <= 20);
            // A view that has changed has everything to prove again.
            if (turned && (fault <= Late3 || fault == HalfLate || fault == Aside) && fault != True) CHECK(!shown);
        }
    }
}

TEST(conviction_only_brings_back_what_was_proven) {
    for (const unsigned hole : {2u, 60u}) for (unsigned seed = 0; seed < 4; ++seed) {
        CHECK(!comes_back(hole, 1.3f, True, seed, false).shown);       // it never was
        CHECK(!comes_back(hole, 1.3f, True, seed, true, 3).shown);     // another buffer
        CHECK(!comes_back(hole, 0, True, seed, true, 3).shown);
    }
}
