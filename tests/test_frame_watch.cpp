#include <algorithm>

#include "addon/frame_watch.h"
#include "check.h"

using namespace sj3d;

namespace {

constexpr FrameWatch::Id kScene = 10, kShadow = 11, kOverlay = 12, kHalf = 13;

FrameWatch game(uint32_t w = 2560, uint32_t h = 1440) {
    FrameWatch f;
    f.set_output(w, h);
    f.add(kScene, {w, h, 1});
    f.add(kShadow, {2048, 2048, 1});
    f.add(kOverlay, {w, h, 1});
    f.add(kHalf, {w / 2, h / 2, 1});
    return f;
}

void draw(FrameWatch& f, FrameWatch::Id depth, uint64_t vertices, int calls = 10) {
    f.bind(depth);
    for (int i = 0; i < calls; ++i) f.draw(vertices / calls);
}

}  // namespace

TEST(watch_shapes) {
    CHECK(scene_shaped({2560, 1440}, 2560, 1440));
    CHECK(scene_shaped({1280, 720}, 2560, 1440));
    CHECK(scene_shaped({1707, 960}, 2560, 1440));     // "quality"
    CHECK(scene_shaped({1488, 836}, 2560, 1440));     // rounded to multiples of 8
    CHECK(scene_shaped({5120, 2880}, 2560, 1440));
    CHECK(!scene_shaped({2048, 2048}, 2560, 1440));
    CHECK(!scene_shaped({1024, 768}, 2560, 1440));
    CHECK(!scene_shaped({320, 180}, 2560, 1440));
    CHECK(!scene_shaped({2560, 1440}, 0, 0));
    CHECK(!scene_shaped({0, 0}, 2560, 1440));
}

TEST(watch_shadows_are_not_the_scene) {
    FrameWatch f = game();
    draw(f, kShadow, 5000000);
    CHECK(!f.clear(kShadow, 1.0f));
    draw(f, kShadow, 5000000);
    CHECK(!f.clear(kScene, 0.0f));      // the start of the picture: nothing yet
    draw(f, kScene, 900000);
    const auto c = f.choose();
    CHECK(c.depth == kScene && !c.saved);
    CHECK(c.cleared_to == 0.0f);
    CHECK(c.work.vertices == 900000 && c.work.draws == 10);
}

TEST(watch_scene_saved_before_the_weapon) {
    FrameWatch f = game();
    f.clear(kScene, 1.0f);
    draw(f, kScene, 900000);
    CHECK(f.clear(kScene, 1.0f));
    draw(f, kScene, 60000);             // the weapon, in the same buffer
    auto c = f.choose();
    CHECK(c.depth == kScene && c.saved && c.work.vertices == 900000);
    CHECK(!f.clear(kScene, 1.0f));      // the weapon does not take its place
    draw(f, kScene, 3000);
    c = f.choose();
    CHECK(c.saved && c.work.vertices == 900000);
}

TEST(watch_mirror_before_the_scene) {
    FrameWatch f = game();
    draw(f, kScene, 1500000);           // the mirror sees more than we do
    CHECK(f.clear(kScene, 0.0f));
    draw(f, kScene, 600000);
    auto c = f.choose();
    CHECK(c.depth == kScene && !c.saved && c.work.vertices == 600000);
    CHECK(f.clear(kScene, 0.0f));       // ... and is replaced in the copy
    draw(f, kScene, 2000);
    c = f.choose();
    CHECK(c.saved && c.work.vertices == 600000);
}

TEST(watch_overlay_in_its_own_buffer) {
    FrameWatch f = game();
    draw(f, kScene, 900000);
    draw(f, kOverlay, 90000);
    CHECK(f.choose().depth == kScene);
    // An upscaler's smaller depth is the scene all the same.
    f = game();
    draw(f, kHalf, 900000);
    draw(f, kOverlay, 90000);
    CHECK(f.choose().depth == kHalf);
}

TEST(watch_a_menu_is_not_a_scene) {
    FrameWatch f = game();
    CHECK(f.choose().depth == 0);
    draw(f, kScene, 600);
    CHECK(f.choose().depth == 0);
    CHECK(!f.clear(kScene, 0.0f));
    f.next_frame();
    draw(f, kScene, 900000);
    f.next_frame();                     // last picture's work is not this one's
    draw(f, kScene, 600);
    CHECK(f.choose().depth == 0);
}

TEST(watch_indirect_draws_count) {
    FrameWatch f = game();
    draw(f, kOverlay, 8000);
    f.bind(kScene);
    f.draw_indirect(40);
    const auto c = f.choose();
    CHECK(c.depth == kScene && c.work.draws == 40);
}

TEST(watch_lists_recorded_apart) {
    FrameWatch f = game();
    FrameWatch a, b;                    // two threads share the scene
    for (FrameWatch* l : {&a, &b}) {
        l->add(kScene, {2560, 1440, 1});
        draw(*l, kScene, 400000);
    }
    int saves = 0;
    const auto save = [&](FrameWatch::Id) { ++saves; };
    f.clear(kScene, 0.0f);
    f.merge(a, save);
    f.merge(b, save);
    draw(f, kOverlay, 30000);
    const auto c = f.choose();
    CHECK(saves == 0);
    CHECK(c.depth == kScene && c.work.vertices == 800000 && c.work.draws == 20);
    CHECK(c.cleared_to == 0.0f);        // the lists did not see the clear: we did
}

TEST(watch_list_that_begins_by_clearing_the_scene) {
    FrameWatch f = game();
    draw(f, kScene, 900000);
    FrameWatch weapon;
    weapon.add(kScene, {2560, 1440, 1});
    weapon.clear(kScene, 0.0f);
    draw(weapon, kScene, 50000);
    std::vector<FrameWatch::Id> saved;
    f.merge(weapon, [&](FrameWatch::Id d) { saved.push_back(d); });
    CHECK(saved.size() == 1 && saved[0] == kScene);
    const auto c = f.choose();
    CHECK(c.saved && c.work.vertices == 900000);
    CHECK(f.contents()[0].work.vertices == 50000);
}

TEST(watch_a_list_may_name_a_depth_we_never_saw) {
    FrameWatch f;
    f.set_output(1280, 720);
    FrameWatch list;
    list.add(77, {1280, 720, 1});
    list.clear(77, 0.0f);
    draw(list, 77, 100000);
    f.merge(list, [](FrameWatch::Id) {});
    const auto c = f.choose();
    CHECK(c.depth == 77 && c.cleared_to == 0.0f);
}

TEST(watch_says_what_a_list_lost) {
    const auto keep = [](FrameWatch::Id) {};
    FrameWatch f = game();
    FrameWatch context;
    context.add(kScene, {2560, 1440, 1});
    context.add(kShadow, {2048, 2048, 1});
    draw(context, kShadow, 2000000);
    CHECK(!context.clear(kShadow, 1.0f));
    // A list is put away before it is executed: two merges, as Direct3D does it.
    FrameWatch list;
    list.merge(context, keep);
    f.merge(list, keep);
    CHECK(f.lost().depth == 0);         // shadows are no loss

    draw(context, kScene, 700000);
    CHECK(!context.clear(kScene, 0.0f));   // a list cannot save
    draw(context, kScene, 50000);          // the weapon
    list.reset();
    list.merge(context, keep);
    f.merge(list, keep);
    CHECK(f.lost().depth == kScene && f.lost().work.vertices == 700000);
    CHECK(f.choose().depth == 0);       // the weapon is not the scene: rather flat
    draw(f, kScene, 900000);            // ... but a scene drawn since is
    CHECK(f.choose().depth == kScene);
    f.next_frame();
    CHECK(f.lost().depth == 0);
}

TEST(watch_the_weapon_has_its_own_range) {
    DepthRange own;
    for (const bool apart : {false, true}) {
        FrameWatch f = game(), list;
        list.add(kScene, {2560, 1440, 1});
        FrameWatch& into = apart ? list : f;
        into.bind(kScene);
        into.set_range({0.88f, 1.0f});
        into.draw(100000);
        into.set_range({0.0f, 1.0f});
        into.draw(900000);
        into.set_range({0.0f, 0.0f});       // the sky
        into.draw(2000);
        if (apart) f.merge(list, [](FrameWatch::Id) {});
        CHECK(own_range(f.choose(), true, own) && own == (DepthRange{0.88f, 1.0f}));
        CHECK(!own_range(f.choose(), false, own));
        // Saved before a clear, it keeps its ranges; the next picture has its own.
        CHECK(f.clear(kScene, 0.0f));
        CHECK(f.choose().saved && own_range(f.choose(), true, own));
        f.next_frame();
        draw(f, kScene, 900000);
        CHECK(!own_range(f.choose(), true, own));
    }
    FrameWatch f = game();
    f.bind(kScene);
    f.draw(900000);
    f.set_range({0.0f, 0.1f});
    f.draw(100000);
    CHECK(own_range(f.choose(), false, own) && own == (DepthRange{0.0f, 0.1f}));
}

TEST(watch_forgets_what_is_no_longer_used) {
    FrameWatch f = game();
    draw(f, kScene, 900000);
    f.clear(kShadow, 1.0f);
    f.next_frame();
    CHECK(f.knows(kScene) && f.knows(kShadow));
    CHECK(!f.knows(kOverlay) && !f.knows(kHalf));
    f.bind(kScene);
    f.next_frame();
    f.next_frame();
    f.draw(5000);                       // still bound: still followed
    CHECK(f.choose().depth == kScene);
    f.bind(kOverlay);                   // forgotten: not a crash
    f.draw(100);
    CHECK(!f.clear(kOverlay, 0.0f));
    f.reset();
    CHECK(f.contents().empty());
}

TEST(watch_remembers_how_the_scene_was_cleared) {
    FrameWatch f = game();
    draw(f, kScene, 900000);
    CHECK(f.choose().cleared_to < 0.0f);    // never seen
    CHECK(f.clear(kScene, 0.0f));           // the clear that follows tells
    CHECK(f.choose().cleared_to == 0.0f);
    f.next_frame();
    draw(f, kScene, 900000);                // not cleared in this picture
    CHECK(f.choose().cleared_to == 0.0f);
}
