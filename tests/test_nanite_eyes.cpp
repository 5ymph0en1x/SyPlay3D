// What Nanite draws of the player's weapon: addon/nanite_eyes.h, as numbers. In a game, with
// a real card: addon12_two_views_bring_a_nanite_weapon_together.
#include <cmath>
#include <cstdint>
#include <vector>

#include "addon/nanite_eyes.h"
#include "check.h"
#include "fake_nanite_shaders.h"

using namespace sj3d;

TEST(nanite_steps_are_known_by_their_shaders) {
    CHECK(nanite_step(fake_nanite::kCull, sizeof fake_nanite::kCull) == NaniteStep::cull);
    CHECK(nanite_step(fake_nanite::kCullBehind, sizeof fake_nanite::kCullBehind) == NaniteStep::cull_behind);
    CHECK(nanite_step(fake_nanite::kCullShadow, sizeof fake_nanite::kCullShadow) == NaniteStep::other_view);
    CHECK(nanite_step(fake_nanite::kShade, sizeof fake_nanite::kShade) == NaniteStep::shade);
    CHECK(nanite_step(nullptr, 0) == NaniteStep::none && nanite_step("DXBC", 4) == NaniteStep::none);
}
// A shader comes from the game: whatever it holds, nothing is read past its end.
TEST(nanite_steps_read_a_broken_shader_without_harm) {
    const std::vector<unsigned char> whole(std::begin(fake_nanite::kCull), std::end(fake_nanite::kCull));
    for (size_t size = 0; size < whole.size(); ++size) {
        const std::vector<unsigned char> cut(whole.begin(), whole.begin() + ptrdiff_t(size));
        CHECK(nanite_step(cut.data(), cut.size()) == NaniteStep::none ||
              nanite_step(cut.data(), cut.size()) == NaniteStep::cull);
    }
    uint32_t dice = 1;
    int still = 0;
    for (int turn = 0; turn < 20000; ++turn) {
        auto broken = whole;
        for (int k = 0; k < 4; ++k) {
            dice = dice * 1664525u + 1013904223u;
            broken[(dice >> 8) % broken.size()] = (unsigned char)(dice >> 24);
        }
        still += nanite_step(broken.data(), broken.size()) != NaniteStep::none;
    }
    CHECK(still > 0);
}

namespace {

// Someone who walks and turns, and what is around.
struct Player {
    HeldPieces pieces;
    double at[3] = {12345, -9876, 300};
    double turned = 0, lifted = 0;              // degrees
    uint32_t picture = 1;

    HeldPieces::Eyes eyes() const {
        const double a = turned * 0.01745329, b = lifted * 0.01745329;
        HeldPieces::Eyes e = {{at[0], at[1], at[2]},
                              {float(-std::sin(a)), float(std::cos(a)), 0},
                              {float(-std::sin(b) * std::cos(a)), float(-std::sin(b) * std::sin(a)), float(std::cos(b))},
                              {float(std::cos(b) * std::cos(a)), float(std::cos(b) * std::sin(a)), float(std::sin(b))}, 100};
        return e;
    }
    // `pose`: how it is turned itself, as the table packs it.
    void see(uint32_t id, const double* where, uint64_t pose = 0) {
        float from[3];
        for (int i = 0; i < 3; ++i) from[i] = float(where[i] - at[i]);
        if (std::sqrt(from[0] * from[0] + from[1] * from[1] + from[2] * from[2]) < 200)
            pieces.saw(eyes(), id, id / 2, from, picture, true, pose);
    }
    // Held `forward`, `right`, `up` from the eye.
    void see_held(uint32_t id, double forward, double right, double up, uint64_t pose = 0) {
        const auto e = eyes();
        double where[3];
        for (int i = 0; i < 3; ++i)
            where[i] = at[i] + forward * double(e.forward[i]) + right * double(e.right[i]) + up * double(e.up[i]);
        see(id, where, pose);
    }
    void next() { pieces.turn(++picture, 24); }
    bool holds(uint32_t id) const {
        for (int i = 0; i < HeldPieces::kMost; ++i)
            if (pieces.slots()[i].serial && pieces.slots()[i].held && pieces.slots()[i].id == id) return true;
        return false;
    }
};

}  // namespace

TEST(held_pieces_turn_with_the_player_and_the_world_does_not) {
    Player p;
    const double crate[3] = {p.at[0] + 120, p.at[1] + 40, p.at[2] - 60};
    // Still: nothing can be told, however long.
    for (int i = 0; i < 300; ++i, p.next()) p.see_held(10, 45, 14, -12), p.see_held(11, 70, 10, -8), p.see(12, crate);
    CHECK(!p.pieces.held() && !p.pieces.busy());
    int first = 0;
    for (int i = 0; i < 400; ++i, p.next()) {
        p.turned += 1.5, p.lifted = 30 * std::sin(i * 0.05);
        // It sways as it is carried.
        p.see_held(10, 45 + 4 * std::sin(i * 0.3), 14 + 3 * std::sin(i * 0.2), -12), p.see_held(11, 70, 10, -8);
        p.see(12, crate);
        if (!first && p.pieces.held() == 2) first = i;
        CHECK(!p.holds(12));
    }
    CHECK_MSG(p.holds(10) && p.holds(11) && first > 0 && first < 260, "%d", first);
}

TEST(held_pieces_are_told_by_walking_too) {
    Player p;
    std::vector<double> lamp = {p.at[0] + 900, p.at[1] + 60, p.at[2]};
    for (int i = 0; i < 300; ++i, p.next()) {
        p.at[0] += 5;
        p.see_held(10, 45, 14, -12), p.see(12, lamp.data());
        CHECK(!p.holds(12));
        if (i * 5 < 500) CHECK(!p.pieces.held());
    }
    CHECK(p.holds(10));
}

// The walls of a lift go where the player goes, as long as nobody turns.
TEST(held_pieces_are_not_the_lift) {
    Player p;
    for (int i = 0; i < 250; ++i, p.next()) {
        p.at[2] += 2;
        const double wall[3] = {p.at[0] + 130, p.at[1], p.at[2] + 20};
        if (i > 125) p.turned += 1;
        p.see(20, wall);
        CHECK(!p.pieces.held());
    }
}

// The parts of a weapon may all have their place at the eye itself, where nothing turns: a few
// steps are enough when they are seen to turn by themselves. A lift does not, however near.
TEST(held_pieces_at_the_eye_itself) {
    Player p, lifted;
    int first = 0;
    for (int i = 0; i < 80; ++i, p.next(), lifted.next()) {
        p.at[0] += 5, p.turned = 10 * std::sin(i * 0.1), lifted.at[2] += 5;
        p.see_held(10, 3, 1, -4, 1000 + uint64_t(i));
        const double panel[3] = {lifted.at[0] + 5, lifted.at[1], lifted.at[2]};
        lifted.see(20, panel, 77);
        if (!first && p.pieces.held()) first = i;
        CHECK(!lifted.pieces.held());
    }
    CHECK_MSG(first > 0 && first * 5 <= 300, "after %d cm", first * 5);
}

TEST(held_pieces_are_put_back_then_known_again_at_once) {
    Player p;
    const auto turn = [&](int pictures, bool gun, bool other) {
        int until = -1;
        for (int i = 0; i < pictures; ++i, p.next()) {
            p.turned += 1.5;
            if (gun) p.see_held(10, 45, 14, -12);
            if (other) p.see_held(30, 50, 10, -12);
            if (until < 0 && p.pieces.held()) until = i;
        }
        return until;
    };
    const int slowly = turn(400, true, false);
    CHECK(slowly >= 0 && p.holds(10));
    // Put away: no longer held, but still said to the card, which puts it where it was.
    for (int i = 0; i < 90; ++i) p.next();
    CHECK(!p.pieces.held() && p.pieces.busy());
    // Another in the hand: a weapon is known to be there, it takes less to believe it.
    const int quickly = turn(200, false, true);
    CHECK_MSG(quickly >= 0 && quickly * 2 < slowly && p.holds(30), "%d, then %d", slowly, quickly);
    CHECK(!p.holds(10));
    // Dropped: it stays where it fell, seen in every picture.
    const double fallen[3] = {p.at[0] + 60, p.at[1], p.at[2] - 100};
    int let_go = -1;
    for (int i = 0; i < 400; ++i, p.next()) {
        p.turned += 1.5;
        p.see(30, fallen);
        if (let_go < 0 && !p.pieces.held()) let_go = i;
    }
    CHECK_MSG(let_go >= 0 && let_go < 300, "%d", let_go);
    for (int i = 0; i < 200; ++i) p.next();
    CHECK(!p.pieces.busy() && !p.pieces.near_by());
}

// More than there is room for: the first are held, the rest is left as it is.
TEST(held_pieces_have_their_limit) {
    Player p;
    for (int i = 0; i < 400; ++i, p.next()) {
        p.turned += 1.5;
        for (uint32_t id = 0; id < 100; ++id) p.see_held(2 * id, 40 + id * 0.2, 10, -10);
    }
    CHECK(p.pieces.held() == HeldPieces::kMost);
    p.pieces.clear();
    CHECK(!p.pieces.busy());
}
