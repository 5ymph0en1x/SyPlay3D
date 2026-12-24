// What the player holds, drawn with its eyes closer together: addon/weapon_eyes.h, as
// numbers. In a game, with a real card: addon12_two_views_bring_the_weapon_together.
#include <atomic>
#include <cmath>
#include <cstring>
#include <thread>
#include <vector>

#include "addon/weapon_eyes.h"
#include "check.h"

using namespace sj3d;

namespace {

constexpr double kMiddle[3] = {12345.678, -98765.432, 321.75};

EyeStand stand(double x, double y, double z, double aside_x, double aside_y) {
    EyeStand s;
    s.at[0] = x + aside_x, s.at[1] = y + aside_y, s.at[2] = z;
    s.aside[0] = aside_x, s.aside[1] = aside_y;
    return s;
}
void put(std::vector<float>& v, size_t row, const double* at, double sign) {
    for (int i = 0; i < 3; ++i) {
        v[row * 4 + i] = float(sign * at[i]);
        v[row * 4 + 4 + i] = float(sign * at[i] - double(v[row * 4 + i]));
    }
}
double whole(const std::vector<float>& v, size_t row, int i) {
    return double(v[row * 4 + i]) + double(v[row * 4 + 4 + i]);
}
// A view that looks along x, 90 degrees across, its horizon a little to the left.
std::vector<float> view(const EyeStand& now, const EyeStand& before) {
    std::vector<float> v(2048, 0.0f);
    const float m[16] = {-0.02f, 0, 0, 1, 1, 0, 0, 0, 0, 1.78f, 0, 0, 0, 0, 10, 0};
    std::copy(m, m + 16, v.begin());
    std::copy(m, m + 16, v.begin() + 80 * 4);
    put(v, 70, now.at, 1);
    put(v, 74, now.at, -1);
    put(v, 90, before.at, -1);
    for (int i = 0; i < 3; ++i) v[96 * 4 + i] = float(-now.at[i]);     // kept once more, in one float
    v[100 * 4] = 0.25f, v[101 * 4 + 1] = 7;
    return v;
}
struct Two {
    EyeStand left = stand(kMiddle[0], kMiddle[1], kMiddle[2], 0.4, -3.2),
             right = stand(kMiddle[0], kMiddle[1], kMiddle[2], -0.4, 3.2),
             before = stand(kMiddle[0] - 5, kMiddle[1] + 1, kMiddle[2], 0.4, -3.2);
    std::vector<EyeStand> all = {before, right, left};
};

}  // namespace

TEST(weapon_eyes_know_the_constants_of_a_view) {
    const Two eyes;
    const auto v = view(eyes.left, eyes.before);
    const ViewSeen seen = see_view(v.data(), v.size(), eyes.all.data(), eyes.all.size());
    CHECK(seen.known && seen.matrix == 0 && seen.near_plane == 10 && seen.stand == eyes.left);
    CHECK(seen.forward[0] == 1 && std::fabs(seen.right[1] - 1) < 1e-6f && std::fabs(seen.up[2] - 1) < 1e-6f);
    // Of an eye that was never placed: a mirror, a shadow, a thumbnail.
    EyeStand other = stand(1, 2, 3, 0, 3.2);
    CHECK(!see_view(v.data(), v.size(), &other, 1).known);
    // Not a view: all zeroes, a flat projection, too short.
    const std::vector<float> none(2048, 0.0f);
    CHECK(!see_view(none.data(), none.size(), eyes.all.data(), eyes.all.size()).known);
    auto flat = v;
    flat[3] = 0, flat[15] = 1;
    flat[80 * 4 + 3] = 0;
    CHECK(!see_view(flat.data(), 320, eyes.all.data(), eyes.all.size()).known);
    CHECK(!see_view(v.data(), 12, eyes.all.data(), eyes.all.size()).known);
    // An eye at the world's origin would be found in every empty row.
    const EyeStand origin = stand(0, 0, 0, 0, 3.2);
    CHECK(!see_view(v.data(), v.size(), &origin, 1).known);
}

TEST(weapon_eyes_move_every_place_of_the_eye_and_nothing_else) {
    const Two eyes;
    const auto was = view(eyes.left, eyes.before);
    auto now = was;
    CHECK(stand_closer(now.data(), now.size(), eyes.all.data(), eyes.all.size(), 0.25f) == 4);
    for (int i = 0; i < 3; ++i) {
        const double there = kMiddle[i] + 0.25 * eyes.left.aside[i],
                     earlier = eyes.before.at[i] - 0.75 * eyes.before.aside[i];
        CHECK_MSG(std::fabs(whole(now, 70, i) - there) < 1e-6 && std::fabs(whole(now, 74, i) + there) < 1e-6 &&
                  std::fabs(whole(now, 90, i) + earlier) < 1e-6, "%d: %.9f for %.9f", i, whole(now, 74, i), -there);
        CHECK(now[96 * 4 + i] == float(-there));
    }
    int changed = 0;
    for (size_t i = 0; i < now.size(); ++i) {
        const size_t row = i / 4;
        const bool eye = i % 4 < 3 && ((row >= 70 && row < 72) || (row >= 74 && row < 76) ||
                                       (row >= 90 && row < 92) || row == 96);
        changed += !eye && now[i] != was[i];
    }
    CHECK(!changed);
    // As far apart as before: the same to the bit.
    auto same = was;
    stand_closer(same.data(), same.size(), eyes.all.data(), eyes.all.size(), 1.0f);
    CHECK(!std::memcmp(same.data(), was.data(), was.size() * 4));
}

// Where a point lands: inside when -w <= x, y <= w and 0 <= z <= w.
static bool inside(const float* m, float x, float y, float z) {
    float c[4];
    for (int k = 0; k < 4; ++k) c[k] = x * m[k] + y * m[4 + k] + z * m[8 + k] + m[12 + k];
    return c[3] > 0 && std::fabs(c[0]) <= c[3] && std::fabs(c[1]) <= c[3] && c[2] >= 0 && c[2] <= c[3];
}
TEST(weapon_eyes_look_beyond_a_distance_on_each_side) {
    const Two eyes;
    auto v = view(eyes.left, eyes.before);
    // The weapon's own lens looks the same way, twice as near; a mirror looks another way.
    const float own[16] = {-0.02f, 0, 0, 1, 2, 0, 0, 0, 0, 3.56f, 0, 0, 0, 0, 10, 0},
                mirror[16] = {0, 0, 0, 0, 0, 0, 0, 1, 0, 1.78f, 0, 0, 0, 0, 10, 0};
    std::copy(own, own + 16, v.begin() + 40 * 4), std::copy(mirror, mirror + 16, v.begin() + 50 * 4);
    const ViewSeen seen = see_view(v.data(), v.size(), eyes.all.data(), eyes.all.size());
    const float ways[kSides][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    for (int side = 0; side < kSides; ++side) {
        auto m = v;
        look_beyond(m.data(), m.size(), seen, side, 200);
        for (int way = 0; way < kSides; ++way) {
            const float* d = ways[way];
            CHECK(!inside(m.data(), 190 * d[0], 190 * d[1], 190 * d[2]));
            CHECK_MSG(inside(m.data(), 210 * d[0], 210 * d[1], 210 * d[2]) == (way == side), "%d, %d", side, way);
            // And through the weapon's own lens, wherever it is kept.
            CHECK(inside(m.data() + 40 * 4, 210 * d[0], 210 * d[1], 210 * d[2]) == (way == side));
        }
        CHECK(!std::memcmp(m.data() + 50 * 4, mirror, sizeof mirror));
        // However far to the side of it.
        CHECK(inside(m.data(), 210 * ways[side][0] + 3000 * ways[(side + 2) % 6][0],
                     210 * ways[side][1] + 3000 * ways[(side + 2) % 6][1],
                     210 * ways[side][2] + 3000 * ways[(side + 2) % 6][2]));
    }
}

TEST(weapon_eyes_what_goes_with_the_camera) {
    const auto look = [](double x, float turned, uint64_t outside = 0, uint64_t in_sight = 100) {
        Attached::Look l;
        l.in_sight = in_sight, l.beyond[2] = outside;
        l.at[0] = x;
        const float a = turned * 3.14159265f / 180;
        l.forward[0] = std::cos(a), l.forward[1] = std::sin(a);
        return l;
    };
    Attached walked, turned, passed, seen, dropped;
    walked.told(look(0, 0));
    CHECK(walked.state == Attached::close);
    walked.told(look(590, 90));
    CHECK(walked.state == Attached::close);
    walked.told(look(601, 90));
    CHECK(walked.state == Attached::weapon);
    turned.told(look(0, 0)), turned.told(look(0, 125));
    CHECK(turned.state == Attached::close);
    turned.told(look(0, 135));
    CHECK(turned.state == Attached::weapon);
    // What was in front is behind once the player went past it: two metres ahead, twice, or
    // there and back. Once, when something is known to be in the hand. Sideways says less.
    Attached ahead, back, aside, sooner;
    ahead.told(look(0, 0)), ahead.told(look(195, 0));
    CHECK(ahead.state == Attached::close);
    back = ahead, sooner = ahead;
    ahead.told(look(205, 0)), ahead.told(look(400, 0));
    CHECK(ahead.state == Attached::close);
    ahead.told(look(415, 0));
    CHECK(ahead.state == Attached::weapon);
    back.told(look(205, 0)), back.told(look(-5, 0));
    CHECK(back.state == Attached::weapon);
    sooner.told(look(205, 0), true);
    CHECK(sooner.state == Attached::weapon);
    aside.told(look(0, 90)), aside.told(look(300, 90), true), aside.told(look(590, 90), true);
    CHECK(aside.state == Attached::close);
    // Turned as well, the corner of what was close reaches further.
    aside = {}, aside.told(look(0, 0)), aside.told(look(230, 40), true);
    CHECK(aside.state == Attached::close);
    // A thing of the world is left behind, and is as new when it is close again.
    passed.told(look(0, 0)), passed.told(look(400, 0, 3)), passed.told(look(700, 0)), passed.told(look(900, 0));
    CHECK(passed.state == Attached::close);
    // On all sides at once is nowhere: its place comes from other constants than those
    // changed, and says nothing either way.
    Attached::Look deaf = look(700, 0);
    for (uint64_t& n : deaf.beyond) n = deaf.in_sight;
    CHECK(deaf.deaf() && !look(700, 0, 100).deaf() && !look(700, 0, 0, 0).deaf());
    Attached held = walked, fresh;
    for (int i = 0; i < 20; ++i) held.told(deaf), fresh.told(deaf);
    CHECK(held.state == Attached::weapon && fresh.state == Attached::unknown);
    // Out of the picture nothing is learnt.
    seen.told(look(0, 0, 0, 0)), seen.told(look(700, 0, 0, 0));
    CHECK(seen.state == Attached::unknown);
    // A weapon is believed until it is twice elsewhere, when it has only just been known.
    dropped = walked;
    dropped.told(look(700, 0, 5));
    CHECK(dropped.state == Attached::weapon);
    dropped.told(look(700, 0, 5));
    CHECK(dropped.state == Attached::far_off && dropped.was_close);
    // Somebody close by has one of the same make: three looks of four are at theirs. The
    // player's stays the player's, until it is found nowhere.
    Attached same = walked;
    for (int i = 0; i < 12; ++i) same.told(look(700, 0));
    for (int i = 0; i < 40; ++i) same.told(look(700, 0, i % 4 ? 5 : 0));
    CHECK(same.state == Attached::weapon);
    same.told(look(700, 0));
    for (int i = 0; i < Attached::kMostDoubts - 1; ++i) same.told(look(700, 0, 5));
    CHECK(same.state == Attached::weapon);
    same.told(look(700, 0, 5));
    CHECK(same.state == Attached::far_off);
}

// A draw only the card knows the numbers of comes through with its command signature, to
// whoever was told of it, on whichever thread; every other goes straight on.
namespace {
struct FakeList {               // all that is looked at of a command list: its functions
    void** table;
    std::atomic<int> drawn{0};
    ID3D12GraphicsCommandList* as() { return reinterpret_cast<ID3D12GraphicsCommandList*>(this); }
};
void STDMETHODCALLTYPE fake_execute(ID3D12GraphicsCommandList* list, ID3D12CommandSignature*, UINT most, ID3D12Resource*,
                                    UINT64, ID3D12Resource*, UINT64) {
    reinterpret_cast<FakeList*>(list)->drawn += int(most);
}
void play_indirect(FakeList& list, UINT64 commands, UINT most, UINT64 arguments, UINT64 offset) {
    using Execute = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, ID3D12CommandSignature*, UINT, ID3D12Resource*,
                                             UINT64, ID3D12Resource*, UINT64);
    // Read anew each time, as a game's own call does.
    const auto entry = static_cast<void* volatile*>(list.table)[59];
    reinterpret_cast<Execute>(entry)(list.as(), reinterpret_cast<ID3D12CommandSignature*>(commands), most,
                                     reinterpret_cast<ID3D12Resource*>(arguments), offset, nullptr, 7);
}
struct Hears final : IndirectHook::Listener {
    int came = 0, wrong = 0;
    bool take = false;
    bool come_through(ID3D12GraphicsCommandList* list, void* with, const IndirectHook::Call& c) override {
        ++came;
        wrong += with != this || c.commands != reinterpret_cast<ID3D12CommandSignature*>(16) || c.count || c.count_offset != 7;
        if (take) IndirectHook::make(list, c), IndirectHook::make(list, c);     // twice, in the game's place
        return take;
    }
};
}  // namespace
TEST(weapon_eyes_indirect_draws_come_through) {
    static void* tables[2][64];
    for (auto& table : tables) table[59] = reinterpret_cast<void*>(&fake_execute);
    std::atomic<int> bad{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; ++t)
        threads.emplace_back([&, t] {
            FakeList list{tables[t % 2]}, other{tables[t % 2]};
            Hears who;
            const auto* const here = reinterpret_cast<const ID3D12Resource*>(uintptr_t(32));
            int want = 0;
            for (int i = 0; i < 20000; ++i) {
                who.take = i % 3 == 0;
                if (!IndirectHook::expect(list.as(), here, UINT64(i), &who, &who)) ++bad;
                play_indirect(list, 16, 1, 32, UINT64(i));
                want += who.take ? 2 : 1;
                play_indirect(list, 48, 1, 32, UINT64(i));       // told of by nobody
                ++want;
            }
            if (list.drawn != want || who.wrong || who.came != 20000) ++bad;
            // Another draw than the one told of, or on another list: not that one.
            who.came = 0;
            IndirectHook::expect(list.as(), here, 5, &who, &who), play_indirect(list, 16, 1, 32, 6);
            IndirectHook::expect(list.as(), here, 5, &who, &who), play_indirect(other, 16, 1, 32, 5);
            play_indirect(list, 16, 1, 32, 5);                   // too late
            if (who.came || other.drawn != 1) ++bad;
        });
    for (auto& t : threads) t.join();
    CHECK_MSG(!bad, "%d", bad.load());
    // Given back whole, and the game goes on.
    IndirectHook::remove();
    for (auto& table : tables) CHECK(table[59] == reinterpret_cast<void*>(&fake_execute));
    FakeList list{tables[0]};
    play_indirect(list, 16, 3, 32, 0);
    CHECK(list.drawn == 3);
}

TEST(weapon_eyes_places_kept_and_how_far_apart) {
    EyeStands stands;
    CHECK(stands.kept().empty());
    for (int i = 0; i < 200; ++i)
        for (int twice = 0; twice < 2; ++twice)
            for (double side : {-3.2, 3.2}) stands.add(stand(i, 5, 7, 0, side));
    const auto kept = stands.kept();
    CHECK(kept.size() == EyeStands::kKept && kept.back() == stand(199, 5, 7, 0, 3.2) &&
          kept.front() == stand(200 - double(EyeStands::kKept) / 2, 5, 7, 0, -3.2));

    ViewsBlock told = {};
    views_float(told.spacing, 1.0f);
    CHECK(weapon_share(told) == kWeaponShare);              // an engine that asks for nothing
    views_float(told.weapon_wanted, 0.5f);
    CHECK(weapon_share(told) == 0.5f);
    views_float(told.spacing, 2.0f);
    CHECK(weapon_share(told) == 0.25f);
    views_float(told.spacing, 0.25f);                       // the scene's are closer already
    CHECK(weapon_share(told) == 1.0f);
    views_float(told.spacing, 0.0f);
    CHECK(weapon_share(told) == 1.0f);
}
