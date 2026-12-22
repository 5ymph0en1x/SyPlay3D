// How a game that draws its own two views puts its picture together, and what of it is
// known before its interface: addon/parts_watch.h, without a game.
#include <string>

#include "addon/parts_watch.h"
#include "check.h"

using namespace sj3d;

namespace {

using What = PartsWatch::What;
using Rect = PartsWatch::Rect;

constexpr int kW = 2560, kH = 1440;
constexpr Rect kLeft = {0, 0, kW / 2, kH}, kRight = {kW / 2, 0, kW, kH}, kAll = {0, 0, kW, kH};
// The game's own picture, the shown one, the two eyes; two twins of ours.
constexpr uint64_t kOwn = 77, kBack = 3, kEyeL = 76, kEyeR = 105, kTwin = 1001, kOther = 1002;

// The events of one picture, said shortly.
struct Told {
    PartsWatch w;
    uint64_t lane = 1;
    void part(uint64_t on, Rect at, uint64_t twin = kTwin, uint64_t from = kEyeL) {
        w.add({What::Part, on, from, twin, at, kW, kH}, lane);
    }
    void views(uint64_t on, uint64_t twin = kTwin) {
        part(on, kLeft, twin, kEyeL);
        part(on, kRight, twin, kEyeR);
    }
    void whole(uint64_t from, uint64_t on, uint64_t twin = 0) {
        w.add({What::Whole, on, from, twin, kAll, kW, kH}, lane);
    }
    void blended(uint64_t on, Rect at = kAll) {
        w.add({What::Drew, on, 0, 0, at, kW, kH, 7, true}, lane);
    }
    void opaque(uint64_t on, Rect at, uint8_t corners) {
        w.add({What::Drew, on, 0, 0, at, kW, kH, corners, false}, lane);
    }
    void covered(uint64_t on) { w.add({What::Covered, on, 0, 0, kAll, kW, kH}, lane); }
    uint64_t clean(uint64_t shown = kBack) const { return w.under(shown, 1).twin; }
    bool why(const char* part, uint64_t shown = kBack) const {
        const auto found = w.under(shown, 1);
        if (!found.twin && std::string(found.why).find(part) != std::string::npos) return true;
        std::printf("    twin %llu, why \"%s\"\n",
                    static_cast<unsigned long long>(found.twin), found.why);
        return false;
    }
};

}  // namespace

// Hellraiser, 21 December 2026, passes 1113 to 1203.
TEST(parts_a_picture_put_together_from_two_views) {
    Told t;
    t.opaque(kEyeL, kLeft, 3);
    t.part(kOwn, kLeft, kTwin, kEyeL);
    t.opaque(kEyeR, kLeft, 3);
    t.part(kOwn, kRight, kTwin, kEyeR);
    CHECK(!t.clean());
    t.blended(kOwn);
    t.opaque(kOwn, {2187, 1249, 2440, 1309}, 3);     // what is behind a panel, blurred
    t.blended(kOwn);
    CHECK(t.why("not the one shown"));
    t.whole(kOwn, kBack);
    CHECK(t.clean() == kTwin);
    CHECK_MSG(t.w.account() == "2 views copied, 2 of them into ours too, 2 draws over them",
              "%s", t.w.account().c_str());
    // Another queue's copies may not be done when ours is read.
    CHECK(!t.w.under(kBack, 2).twin);
    // Nothing is remembered of the last picture.
    t.w.next_frame();
    t.blended(kOwn);
    t.whole(kOwn, kBack);
    CHECK(t.why("not copied"));
}

TEST(parts_onto_the_shown_picture_itself) {
    Told t;
    t.views(kBack);
    CHECK(t.why("no interface"));
    t.blended(kBack);
    CHECK(t.clean() == kTwin);
    // Put together elsewhere, shown, and the interface laid only then.
    t.w.next_frame();
    t.views(kOwn);
    t.whole(kOwn, kBack);
    CHECK(t.why("no interface"));
    t.blended(kBack);
    CHECK(t.clean() == kTwin);
    // By way of a second picture.
    t.w.next_frame();
    t.views(kOwn);
    t.blended(kOwn);
    t.whole(kOwn, 78);
    t.covered(kOwn);                    // of no consequence any more
    t.whole(78, kBack);
    CHECK(t.clean() == kTwin);
}

// Hellraiser, 22 December 2026: the views go straight onto the shown picture, each from a
// list of its own, and so does the interface. In a scene, passes 640, 675 and 708.
TEST(parts_onto_the_shown_picture_in_a_scene_and_in_a_menu) {
    Told t;
    t.part(kBack, kLeft, kTwin, 70);
    t.part(kBack, kRight, kTwin, 98);
    CHECK(t.why("no interface"));
    t.blended(kBack);
    CHECK(t.clean() == kTwin);
    // In a menu, passes 175 to 254. What lies behind a panel is blurred, and put back by
    // one opaque triangle in the viewport of the whole picture: nothing says that it
    // covers the panel only, but the interface was begun.
    t.w.next_frame();
    t.part(kBack, kLeft, kOther, 30);
    t.part(kBack, kRight, kOther, 50);
    t.blended(kBack);
    t.opaque(kBack, kAll, 6);
    t.blended(kBack);
    t.opaque(kBack, kAll, 3);
    t.blended(kBack);
    CHECK(t.clean() == kOther);
}

TEST(parts_that_do_not_make_a_whole_picture) {
    // One eye only; the other half is from an older picture.
    Told t;
    t.part(kOwn, kLeft);
    t.blended(kOwn);
    t.whole(kOwn, kBack);
    CHECK(t.why("do not cover"));
    // Black bars: the views are not as high as the picture.
    t.w.next_frame();
    t.part(kOwn, {0, 180, kW / 2, 1260});
    t.part(kOwn, {kW / 2, 180, kW, 1260});
    t.blended(kOwn);
    t.whole(kOwn, kBack);
    CHECK(t.why("do not cover"));
    // Four pieces, of any order, overlapping: whole.
    t.w.next_frame();
    t.part(kOwn, {1000, 700, kW, kH});
    t.part(kOwn, {0, 0, 1500, 800});
    t.part(kOwn, {0, 700, 1200, kH});
    CHECK(t.why("not copied", kBack));
    t.part(kOwn, {1200, 0, kW + 50, 900});           // past the edge: cut there
    t.blended(kOwn);
    t.whole(kOwn, kBack);
    CHECK(t.clean() == kTwin);
    // One view could not be copied into ours.
    t.w.next_frame();
    t.part(kOwn, kLeft);
    t.part(kOwn, kRight, 0);
    t.blended(kOwn);
    t.whole(kOwn, kBack);
    CHECK(t.why("could not be copied"));
    // Each into another of ours.
    t.w.next_frame();
    t.part(kOwn, kLeft, kTwin);
    t.part(kOwn, kRight, kOther);
    t.blended(kOwn);
    t.whole(kOwn, kBack);
    CHECK(t.why("two of ours"));
}

TEST(parts_with_an_interface_in_between) {
    // One eye copied, the interface drawn, the other eye copied over a half of it: what
    // was drawn on a picture not yet whole is no interface over it.
    Told t;
    t.part(kOwn, kLeft);
    t.blended(kOwn);
    t.part(kOwn, kRight);
    t.whole(kOwn, kBack);
    CHECK(t.why("no interface"));
    // And drawn once more over both: that one is, and ours has neither.
    t.w.next_frame();
    t.part(kOwn, kLeft);
    t.blended(kOwn);
    t.part(kOwn, kRight);
    t.blended(kOwn);
    t.whole(kOwn, kBack);
    CHECK(t.clean() == kTwin);
    // The picture made a second time after its interface: the last one counts.
    t.w.next_frame();
    t.views(kOwn, kTwin);
    t.blended(kOwn);
    t.views(kOwn, kOther);
    t.whole(kOwn, kBack);
    CHECK(t.why("no interface"));
    t.blended(kBack);
    CHECK(t.clean() == kOther);
    // One eye made again, into another of ours.
    t.w.next_frame();
    t.views(kOwn, kTwin);
    t.blended(kOwn);
    t.part(kOwn, kLeft, kOther);
    t.blended(kOwn);
    t.whole(kOwn, kBack);
    CHECK(t.why("two of ours"));
}

TEST(parts_drawn_over_before_the_interface) {
    // One triangle over everything: a new picture, which ours is not.
    Told t;
    t.views(kOwn);
    t.opaque(kOwn, kAll, 3);
    t.blended(kOwn);
    t.whole(kOwn, kBack);
    CHECK(t.why("opaque"));
    // Copied again after that: whole again.
    t.views(kOwn, kOther);
    t.blended(kOwn);
    t.whole(kOwn, kBack);
    CHECK(t.clean() == kOther);
    // Over one view: a last touch the game gives each.
    t.w.next_frame();
    t.views(kOwn);
    t.opaque(kOwn, kRight, 3);
    t.blended(kOwn);
    t.whole(kOwn, kBack);
    CHECK(t.why("opaque"));
    // Two triangles: a picture too, as long as no interface was begun; then a panel.
    t.w.next_frame();
    t.views(kOwn);
    t.opaque(kOwn, kAll, 6);
    t.blended(kOwn);
    t.whole(kOwn, kBack);
    CHECK(t.why("opaque"));
    t.w.next_frame();
    t.views(kOwn);
    t.blended(kOwn);
    t.opaque(kOwn, kAll, 6);
    t.whole(kOwn, kBack);
    CHECK(t.clean() == kTwin);
    // As many as the card counts itself: nothing says what they are.
    t.w.next_frame();
    t.views(kOwn);
    t.opaque(kOwn, kAll, 0);
    t.blended(kOwn);
    t.whole(kOwn, kBack);
    CHECK(t.why("opaque"));
    // Opaque pieces of an interface, before and after its first blended one.
    t.w.next_frame();
    t.views(kOwn);
    t.opaque(kOwn, kAll, 7);
    t.blended(kOwn);
    t.opaque(kOwn, kAll, 7);
    t.whole(kOwn, kBack);
    CHECK(t.clean() == kTwin);
    // A whole triangle, or what only the card counts, once the interface was begun: it is
    // of the interface, and the picture without it is still the one before.
    for (const uint8_t corners : {uint8_t(3), uint8_t(0)}) {
        t.w.next_frame();
        t.views(kOwn);
        t.blended(kOwn);
        t.opaque(kOwn, kAll, corners);
        t.blended(kOwn);
        t.whole(kOwn, kBack);
        CHECK(t.clean() == kTwin);
    }
    // Emptied, or written by a shader that says nothing of what it writes.
    t.w.next_frame();
    t.covered(kOwn);                    // before the views: as every game does
    t.views(kOwn);
    t.blended(kOwn);
    t.whole(kOwn, kBack);
    CHECK(t.clean() == kTwin);
    t.w.next_frame();
    t.views(kOwn);
    t.covered(kOwn);
    t.blended(kOwn);
    t.whole(kOwn, kBack);
    CHECK(t.why("emptied"));
    // Something else copied whole over the picture, or over the shown one after it.
    t.w.next_frame();
    t.views(kOwn);
    t.blended(kOwn);
    t.whole(kOwn, kBack);
    t.whole(60, kBack);
    CHECK(t.why("replaced"));
}

TEST(parts_with_an_interface_for_each_view) {
    // Each eye has its own already: laid whole over each eye, it would be there twice.
    Told t;
    t.part(kOwn, kLeft);
    t.blended(kOwn, kLeft);
    t.part(kOwn, kRight);
    t.blended(kOwn, kRight);
    t.whole(kOwn, kBack);
    CHECK(t.why("of its own"));
    // Even with something across both afterwards: that effect is in the picture of
    // each eye, and is not in ours.
    t.blended(kBack);
    CHECK(t.why("of its own"));
    // Small things alone are no interface; with one they change nothing.
    t.w.next_frame();
    t.views(kOwn);
    t.blended(kOwn, {100, 100, 400, 200});
    t.whole(kOwn, kBack);
    CHECK(t.why("no interface"));
    t.w.next_frame();
    t.views(kOwn);
    t.blended(kOwn, {100, 100, 400, 200});
    t.blended(kOwn);
    t.whole(kOwn, kBack);
    CHECK(t.clean() == kTwin);
}

TEST(parts_whole_copies_count_as_one) {
    // The finished picture copied whole onto another, a copy of ours made at that
    // moment, the interface drawn there.
    Told t;
    t.whole(60, kOwn, kOther);
    t.blended(kOwn);
    t.whole(kOwn, kBack);
    CHECK(t.clean() == kOther);
    // No copy of ours.
    t.w.next_frame();
    t.whole(60, kOwn);
    t.blended(kOwn);
    t.whole(kOwn, kBack);
    CHECK(!t.clean());
    // Its views drawn straight onto the first one: ours, made since, has both.
    t.w.next_frame();
    t.opaque(60, kLeft, 3);
    t.opaque(60, kRight, 3);
    t.whole(60, kOwn, kOther);
    t.blended(kOwn);
    t.whole(kOwn, kBack);
    CHECK(t.clean() == kOther);
    // But not when the interface was already there.
    t.w.next_frame();
    t.opaque(60, kLeft, 3);
    t.opaque(60, kRight, 3);
    t.blended(60);
    t.whole(60, kOwn, kOther);
    t.blended(kOwn);
    t.whole(kOwn, kBack);
    CHECK(t.why("drawn straight"));
    // Ours of a picture with its interface on is not what goes: what is known of the
    // picture is.
    t.w.next_frame();
    t.views(kOwn);
    t.blended(kOwn);
    t.whole(kOwn, 78, kOther);
    t.whole(78, kBack);
    CHECK(t.clean() == kTwin);
    // A view cut out of a picture that has its interface already.
    t.w.next_frame();
    t.views(kOwn);
    t.blended(kOwn);
    t.part(78, kLeft, kOther, kOwn);
    t.part(78, kRight, kOther, kOwn);
    t.blended(78);
    t.whole(78, kBack);
    CHECK(t.why("already"));
}

TEST(parts_a_twin_holds_one_picture_at_a_time) {
    // Ours was used again for another picture before this one was shown.
    Told t;
    t.views(kOwn);
    t.blended(kOwn);
    t.whole(kOwn, kBack);
    t.part(90, kRight, kTwin);
    CHECK(t.why("do not cover"));
    // Drawn straight onto the picture: there is no copy to make again.
    t.w.next_frame();
    t.opaque(kOwn, kLeft, 3);
    t.opaque(kOwn, kRight, 3);
    t.blended(kOwn);
    t.whole(kOwn, kBack);
    CHECK(t.why("drawn straight"));
}

// Which of ours each view goes into, chosen while lists are recorded: in any order, on
// several threads, some long before they are submitted.
TEST(parts_turns_put_the_views_of_a_picture_together) {
    TwinTurns turns;
    const auto left = [&](uint64_t on = kOwn) { return turns.take(on, kLeft); };
    const auto right = [&](uint64_t on = kOwn) { return turns.take(on, kRight); };
    const auto bit = [](int place) { return 1u << place; };
    // One after the other: the same one every time.
    for (int i = 0; i < 5; ++i) {
        const int a = i & 1 ? left() : right(), b = i & 1 ? right() : left();
        CHECK(a == b && a == 0);
        turns.shown(bit(a));
    }
    // The next picture's list recorded before this one is shown: never into ours of
    // this one, whichever eye comes first.
    int ahead = right();
    CHECK(left() == ahead);
    for (int i = 0; i < 5; ++i) {
        const int next = right();
        CHECK(next != ahead);
        turns.shown(bit(ahead));
        ahead = next;
        CHECK(left() == ahead);
    }
    turns.shown(bit(ahead));
    // Two pictures recorded together, eye by eye.
    int l0 = left();
    for (int i = 0; i < 5; ++i) {
        const int l1 = left();
        CHECK(right() == l0 && l1 != l0);
        turns.shown(bit(l0));
        l0 = l1;
    }
    turns.shown(bit(l0));
    // Two pictures of the game, in turn; then both in one frame.
    CHECK(left(50) == right(50));
    turns.shown(bit(0));
    const int a = left(50), b = left(51);
    CHECK(a != b && right(51) == b && right(50) == a);
    turns.shown(bit(a) | bit(b));
    // A view recorded and never submitted: at most one picture is lost for it.
    const int lost = left();
    const int l = left(), r = right();
    CHECK(l != lost && r == lost);
    turns.shown(bit(l) | bit(r));
    CHECK(left() == right());
    turns.shown(bit(0));
    // Views never submitted, for ever: no more than there are places.
    for (int i = 0; i < 50; ++i) {
        const int place = left();
        CHECK(place >= 0 && place < TwinTurns::kPlaces);
    }
}
