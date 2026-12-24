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

// Guns of Eschaton, 22 December 2026: both views are copied to the left of the picture,
// one over the other, and its right half is never written again.
TEST(parts_both_views_copied_to_the_left) {
    Told t;
    const auto asked = [&](Rect at, uint64_t on = kOwn, uint64_t from = kEyeL) {
        t.w.add({What::Asked, on, from, 0, at, kW, kH}, t.lane);
    };
    // `drawn`: where a right view is drawn too. It always is somewhere, before it is copied.
    const auto pictures = [&](int count, Rect a, Rect b, uint64_t on = kOwn, uint64_t drawn = kEyeR) {
        for (int i = 0; i < count; ++i) {
            t.opaque(drawn, kRight, 3);
            asked(a);
            asked(b, on, kEyeR);
            t.w.next_frame();
        }
    };
    const int enough = PartsWatch::kAlike;
    // Not at once: several pictures in a row say so.
    pictures(1, kLeft, kLeft);
    CHECK(t.w.maybe_both_left() && !t.w.both_left());
    pictures(enough - 2, kLeft, kLeft);
    CHECK(!t.w.both_left());
    pictures(1, kLeft, kLeft);
    CHECK(t.w.both_left());
    // Pictures with no view at all, a menu's, change nothing; nor does the interface.
    for (int i = 0; i < 20; ++i) t.w.next_frame();
    CHECK(t.w.both_left());
    asked(kLeft);
    asked(kLeft, kOwn, kEyeR);
    t.blended(kOwn);
    t.w.next_frame();
    CHECK(t.w.both_left());
    // One picture otherwise, and the game's copies are its own again: put where they
    // belong, one alone, three, onto two pictures, or the right one drawn.
    const auto over = [&] {
        const bool is = !t.w.both_left() && !t.w.maybe_both_left();
        pictures(enough, kLeft, kLeft);
        return is && t.w.both_left();
    };
    pictures(1, kLeft, kRight);
    CHECK(over());
    asked(kLeft);
    t.w.next_frame();
    CHECK(over());
    asked(kLeft);
    pictures(1, kLeft, kLeft);
    CHECK(over());
    pictures(1, kLeft, kLeft, kBack);
    CHECK(over());
    pictures(1, kLeft, kLeft, kOwn, kOwn);
    CHECK(over());
    // What is no left half, however often.
    pictures(3 * enough, kAll, kAll);
    CHECK(!t.w.maybe_both_left());
    pictures(3 * enough, kRight, kRight);
    CHECK(!t.w.maybe_both_left());
    pictures(3 * enough, {0, 100, kW / 2, kH}, {0, 100, kW / 2, kH});
    CHECK(!t.w.maybe_both_left());
    // What the game asks is not what was done: the pieces do not count it.
    t.w.next_frame();
    asked(kLeft);
    asked(kLeft, kOwn, kEyeR);
    t.blended(kOwn);
    t.whole(kOwn, kBack);
    CHECK(t.why("not copied"));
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

// The game's own word on the size of its views: S.T.A.L.K.E.R. 2, 23 December 2026, which
// copies one to 0,0 and the other to 2560,0 in the picture it lays its interface over.
TEST(parts_the_size_of_the_views_as_the_game_copies_them) {
    using Size = PartsWatch::Size;
    Told t;
    const auto of = [&](std::initializer_list<Rect> places, uint64_t on = kOwn, uint64_t last = kOwn) {
        t.w.next_frame();
        size_t i = 0;
        for (const Rect& at : places) t.w.add({What::Asked, ++i == places.size() ? last : on, kEyeL, 0, at, kW, kH}, 1);
        return t.w.copied();
    };
    const auto at = [](int x, int w, int h, int y = 0) { return Rect{x, y, x + w, y + h}; };
    CHECK(of({kLeft, kRight}) == Size({1280, 1440}) && of({kRight, kLeft}) == Size({1280, 1440}));
    CHECK(of({at(0, 1280, 720), at(1280, 1280, 720)}) == Size({1280, 720}));
    CHECK(of({at(0, 960, 540), at(1280, 960, 540)}) == Size({960, 540}));
    CHECK(of({at(0, 1280, 720), at(0, 1280, 720)}) == Size({1280, 720}));       // both to the left
    t.w.next_frame();
    CHECK(t.w.copied() == Size{});                                              // the last picture's only
    // Not both, not alike, not where views go, onto two pictures, and more than two.
    CHECK(of({}) == Size{} && of({kLeft}) == Size{} && of({kLeft, at(1280, 1280, 720)}) == Size{});
    CHECK(of({kLeft, at(640, 1280, 1440)}) == Size{} && of({at(0, 1280, 700, 20), at(1280, 1280, 700)}) == Size{});
    CHECK(of({kAll, kAll}) == Size{} && of({kRight, kRight}) == Size{} && of({kLeft, kRight}, kOwn, kBack) == Size{});
    CHECK(of({kLeft, kRight, kLeft}) == Size{});
}

// Views of the size the engine asked for, smaller than their halves: what is left of each
// half gets copies of its view.
TEST(parts_smaller_views_fill_their_halves) {
    using Rects = std::vector<Rect>;
    const auto beside = [](Rect at, int gw, int gh, int rw = 2560, int rh = 2880) {
        return PartsWatch::beside(at, 5120, 2880, rw, rh, gw, gh);
    };
    CHECK(beside({0, 0, 2560, 1440}, 2560, 1440) == Rects({{0, 1440, 2560, 2880}}));
    CHECK(beside({2560, 0, 5120, 1440}, 2560, 1440) == Rects({{2560, 1440, 5120, 2880}}));
    // Of half a half and more: what is left is cut, and nothing is left bare nor done twice.
    const Rects cut = beside({2560, 0, 4096, 1080}, 1536, 1080);
    int64_t sum = 1536 * 1080;
    for (const Rect& r : cut) {
        CHECK(r.left >= 2560 && r.right <= 5120 && r.bottom <= 2880 && r.width() <= 1536 && r.height() <= 1080);
        sum += r.area();
    }
    CHECK(cut.size() == 5 && sum == 2560 * 2880);
    // All its room; another size than the one given; elsewhere; another picture.
    CHECK(beside({0, 0, 2560, 2880}, 2560, 2880).empty() && beside({0, 0, 2560, 1400}, 2560, 1440).empty());
    CHECK(beside({0, 16, 2560, 1456}, 2560, 1440).empty() && beside({64, 0, 2624, 1440}, 2560, 1440).empty());
    CHECK(beside({0, 0, 2560, 1440}, 2560, 1440, 1280, 1440).empty() && beside({0, 0, 2560, 1440}, 0, 0, 0, 0).empty());
    CHECK(beside({0, 0, 2560, 1}, 2560, 1).empty());         // thousands of them: no view

    Told t;
    const auto small_view = [&](Rect half) {
        PartsWatch::Event e{What::Part, kOwn, kEyeL, kTwin, half, kW, kH};
        e.view = {half.left, 0, half.right, kH / 2};
        t.w.add(e, t.lane);
    };
    const PartsWatch::Size small{kW / 2, kH / 2};
    small_view(kLeft), small_view(kRight), t.blended(kOwn), t.whole(kOwn, kBack);
    CHECK(t.w.under(kBack, 1).twin == kTwin && t.w.filled(kBack) == small);
    // No interface: nothing to take apart, but the halves are full.
    t.w.next_frame();
    small_view(kLeft), small_view(kRight), t.whole(kOwn, kBack);
    CHECK(!t.w.under(kBack, 1).twin && t.w.filled(kBack) == small);
    // One of them only; large views; nothing.
    t.w.next_frame();
    small_view(kLeft), t.part(kOwn, kRight), t.whole(kOwn, kBack);
    CHECK(t.w.filled(kBack) == PartsWatch::Size{});
    t.w.next_frame();
    t.views(kOwn), t.whole(kOwn, kBack);
    CHECK(t.w.filled(kBack) == PartsWatch::Size{} && t.w.filled(777) == PartsWatch::Size{});
    // An effect over one of the views alone, though it is a quarter of the picture; and
    // the same, opaque: the picture is no longer ours.
    for (bool blended : {true, false}) {
        t.w.next_frame();
        small_view(kLeft), small_view(kRight);
        PartsWatch::Event e{What::Drew, kOwn, 0, 0, {0, 0, kW / 2, kH / 2}, kW, kH, 3, blended};
        t.w.add(e, t.lane);
        t.blended(kOwn), t.whole(kOwn, kBack);
        CHECK(t.why(blended ? "of its own" : "something opaque") && t.w.filled(kBack) == PartsWatch::Size{});
    }
    // A game that copies both to the left still shows it by smaller ones, but not one
    // that draws its right view where it goes.
    for (bool drawn : {false, true}) {
        Told left;
        for (int i = 0; i < PartsWatch::kAlike + 1; ++i) {
            for (uint64_t eye : {kEyeL, kEyeR})
                left.w.add({What::Asked, kOwn, eye, 0, {0, 0, kW / 2, kH / 2}, kW, kH}, 1);
            if (drawn) left.w.add({What::Drew, kOwn, 0, 0, {kW / 2, 0, kW, kH / 2}, kW, kH, 3, false}, 1);
            left.w.next_frame();
        }
        CHECK(left.w.both_left() == !drawn);
    }
}

// Guns of Eschaton, 23 December 2026: put together on one queue, copied onto the shown
// picture on the other, where it is read.
TEST(parts_put_together_on_another_queue) {
    Told t;
    const auto numbered = [&](Rect at, uint64_t number) {
        PartsWatch::Event e{What::Part, kOwn, kEyeL, kTwin, at, kW, kH};
        e.number = number;
        t.w.add(e, 2);
    };
    const auto shown = [&](int seen, uint64_t lane = 1) {
        PartsWatch::Event e{What::Whole, kBack, kOwn, 0, kAll, kW, kH};
        e.seen = seen;
        t.w.add(e, lane);
    };
    const auto on_two = [&] { t.lane = 2, t.blended(kOwn), t.lane = 1; };
    numbered(kLeft, 40), numbered(kRight, 41), on_two(), shown(6);
    PartsWatch::Found found = t.w.under(kBack, 1);
    CHECK(found.twin == kTwin && found.across && found.number == 41 && found.seen == 6);
    // All on the queue that shows it: nothing to be proved.
    t.w.next_frame();
    t.views(kOwn), t.blended(kOwn), t.whole(kOwn, kBack);
    found = t.w.under(kBack, 1);
    CHECK(found.twin == kTwin && !found.across);
    // Drawn on once more after the copy, by the queue that made it: still of that queue.
    t.w.next_frame();
    numbered(kLeft, 42), numbered(kRight, 43), on_two(), shown(7);
    t.blended(kBack);
    CHECK(t.w.under(kBack, 1).twin == kTwin && t.w.under(kBack, 1).across);
    // Copied by a queue that does not show it, or not copied at all, or a view by each.
    t.w.next_frame();
    numbered(kLeft, 44), numbered(kRight, 45), on_two(), shown(8, 3);
    CHECK(t.why("another queue"));
    t.w.next_frame();
    t.lane = 2, t.views(kBack), t.blended(kBack), t.lane = 1;
    CHECK(t.why("another queue"));
    t.w.next_frame();
    numbered(kLeft, 46), t.part(kOwn, kRight), t.blended(kOwn), shown(9);
    CHECK(t.why("another queue"));
}

// The card's own word for it.
TEST(parts_the_card_says_which_picture_was_copied) {
    uint64_t card[OrderProof::kSlots] = {};
    const auto read = [&](int slot) { return card[slot]; };
    uint64_t number = 100;
    // One picture; `off`: how many pictures away the one copied is; `late`: read later.
    const auto picture = [&](OrderProof& proof, int off = 0) {
        const int slot = proof.take(read);
        proof.expect(slot, ++number);
        proof.picture(read);
        card[slot] = number + off;
    };
    OrderProof good;
    int before = 0;
    while (!good.sure() && before < 100) picture(good), ++before;
    CHECK(before >= OrderProof::kSure && before <= OrderProof::kSure + 3);
    for (int i = 0; i < 200; ++i) picture(good);
    good.picture(read), good.picture(read);         // nothing waits: the others use its slots
    CHECK(good.sure() && !good.against() && good.agreed() > 200);
    // The next one's, or the last one's: never.
    for (int off : {-1, 1}) {
        OrderProof bad;
        for (int i = 0; i < 400; ++i) {
            picture(bad, off);
            CHECK(!bad.sure());
        }
        CHECK(bad.against() > 300 && !bad.agreed());
    }
    // Once is enough to doubt, for long.
    picture(good, -1);
    for (int i = 0; i < OrderProof::kDoubt; ++i) picture(good);
    CHECK(!good.sure() && good.against() == 1);
    for (int i = 0; i < 2 * OrderProof::kSure; ++i) picture(good);
    CHECK(good.sure());
    // A number half written is not judged; one that never comes is no agreement.
    const int slot = good.take(read);
    good.expect(slot, ++number);
    card[slot] = 7;
    good.picture(read);
    card[slot] = number;
    good.picture(read), good.picture(read);
    CHECK(good.sure() && good.against() == 1);
    good.expect(good.take(read), ++number);
    for (int i = 0; i <= OrderProof::kLate + 1; ++i) good.picture(read);
    CHECK(!good.sure() && good.against() == 2);
    // Another swap chain: from the start.
    good.restart();
    CHECK(!good.sure() && !good.against());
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
    // Each copy with one of ours to itself: eight at most, and never one that is open.
    TwinTurns whole;
    uint32_t open = 0;
    for (int i = 0; i < 4; ++i) {
        const int one = whole.take(kOwn, kAll, TwinTurns::kPlaces), two = whole.take(kOwn, kAll, TwinTurns::kPlaces);
        CHECK(one != two && !(open & (bit(one) | bit(two))));
        open |= bit(one) | bit(two);
    }
    CHECK(open == 0xff);
    whole.shown(open);
    CHECK(whole.take(kOwn, kLeft) == 0);
    // Still read by another queue: not written again before it is done; none, if all are.
    TwinTurns read;
    CHECK(read.take(kOwn, kLeft) == 0 && read.take(kOwn, kRight) == 0);
    read.shown(bit(0), bit(0));
    CHECK(read.take(kOwn, kLeft) == 1 && read.take(kOwn, kRight) == 1);
    read.shown(bit(1), bit(1));
    CHECK(read.take(kOwn, kLeft) == 0 && read.take(kOwn, kRight) == 0);
    read.shown(bit(0), 0xff);
    CHECK(read.take(kOwn, kLeft) == -1);
    read.shown(0);
    CHECK(read.take(kOwn, kLeft) >= 0);
    // Views never submitted, for ever: no more than there are places.
    for (int i = 0; i < 50; ++i) {
        const int place = left();
        CHECK(place >= 0 && place < TwinTurns::kPlaces);
    }
}
