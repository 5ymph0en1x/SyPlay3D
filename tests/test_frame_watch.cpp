#include <algorithm>

#include "addon/frame_watch.h"
#include "addon/depth_survey.h"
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

TEST(depth_survey_explores_secondary_views_without_shadow_maps) {
    auto f=game();
    draw(f,kShadow,800000);
    draw(f,kScene,100000);
    draw(f,kHalf,18000);
    draw(f,kOverlay,1200);
    const auto choices=f.candidates();
    CHECK(choices.size()==2 && choices[0].depth==kScene && choices[1].depth==kHalf);
    f.next_frame();
    CHECK(f.candidates().empty());
}

TEST(depth_survey_two_queues_never_publish_a_provisional_or_stale_pair) {
    DepthSurvey survey;
    FrameWatch::Choice scene{};
    scene.depth=kScene;
    std::vector<DepthSurvey::Candidate> choices={{scene,DepthSite::AcrossQueues,true,true}};
    LayerAnalysis good{};
    good.edges=300;
    good.flip_y=false;
    good.upright=.92f;
    for (int i=0;i<3;++i) {
        const auto pick=survey.choose(choices,i*100.,true);
        CHECK(pick.show<0 && pick.probe==0);
        survey.observe(choices.front().token,good);
    }
    CHECK(survey.choose(choices,300,false).show==0);
    const auto token=choices.front().token;
    choices.front().site=DepthSite::AcrossQueuesSaved;
    CHECK(survey.choose(choices,320,false).show<0);
    const auto saved=choices.front().token;
    CHECK(saved!=token);
    choices.front().site=DepthSite::AcrossQueues;
    LayerAnalysis conflict{};
    conflict.edges=300;
    survey.observe(token,conflict);
    CHECK(survey.choose(choices,400,false).show<0);
    survey.forget_queues();
    CHECK(survey.observe(token,good)==nullptr);
    CHECK(survey.observe(saved,good)==nullptr);
    CHECK(survey.choose(choices,500,true).show<0 && choices.front().token!=token);
}

TEST(depth_survey_short_gaps_preserve_only_the_same_validated_route) {
    DepthSurvey survey;
    FrameWatch::Choice scene{};
    scene.depth=kScene;
    std::vector<DepthSurvey::Candidate> choices={{scene,DepthSite::AcrossQueuesSaved,true,true}};
    LayerAnalysis good{};
    good.edges=300; good.flip_y=false; good.upright=.92f;
    for (int i=0;i<3;++i) {
        CHECK(survey.choose(choices,i*100.,true).show<0);
        survey.observe(choices.front().token,good);
    }
    CHECK(survey.choose(choices,300,false).show==0);
    survey.delivered(300);
    CHECK(!survey.skip_missing_copy(kHalf,true,310));
    CHECK(!survey.skip_missing_copy(kScene,false,310));
    CHECK(survey.skip_missing_copy(kScene,true,310));
    CHECK(survey.skip_missing_copy(kScene,true,320));
    CHECK(!survey.skip_missing_copy(kScene,true,330));
    CHECK(survey.expired_gap(395) && !survey.wait_for_route(395));
    const auto old=choices.front().token;
    survey.forget_queues();
    CHECK(!survey.observe(old,good));
    CHECK(!survey.skip_missing_copy(kScene,true,400));
    survey.delivered(450);
    for (int i=0;i<3;++i) {
        const auto pick=survey.choose(choices,460+i*10.,true,true);
        CHECK(pick.show<0 && pick.probe==0 && choices.front().token!=old);
        survey.submitted(choices.front().token,460+i*10.);
        survey.observe(choices.front().token,good);
    }
    CHECK(survey.choose(choices,490,false).show==0);
    survey.reset();
    CHECK(!survey.recent(500));
}

TEST(depth_survey_first_winner_is_not_a_race) {
    DepthSurvey survey;
    FrameWatch::Choice a{},b{};
    a.depth=kHalf;
    b.depth=kScene;
    std::vector<DepthSurvey::Candidate> choices={
        {a,DepthSite::Present,true,true},{b,DepthSite::Present,true,false}};
    LayerAnalysis weak{},strong{};
    weak.flip_y=strong.flip_y=false;
    weak.edges=strong.edges=300;
    weak.upright=.291f;
    strong.upright=.940f;
    CHECK(survey.choose(choices,0,true).show<0);
    for (int i=0;i<2;++i) {
        survey.observe(choices[0].token,weak);
        survey.observe(choices[1].token,strong);
    }
    survey.observe(choices[0].token,weak);
    CHECK(survey.choose(choices,300,true).show<0);
    survey.observe(choices[1].token,strong);
    CHECK(survey.choose(choices,360,true).show==1);
    survey.forget(b.depth);
    CHECK(survey.choose(choices,420,true).show==0);
    survey.observe(choices[1].token,strong);
    CHECK(survey.choose(choices,480,true).show==0);
}

TEST(depth_survey_consensus_lifetime_and_recovery) {
    DepthSurvey survey;
    FrameWatch::Choice a{},b{};
    a.depth=kScene;
    b.depth=kHalf;
    std::vector<DepthSurvey::Candidate> choices={
        {a,DepthSite::Present,true,true},{b,DepthSite::BeforeClear,true,false}};
    LayerAnalysis good{},bad{},uncertain{};
    good.edges=bad.edges=300;
    good.flip_y=false;
    good.upright=.73f;
    good.flipped=.11f;
    bad.upright=bad.flipped=.03f;
    const auto first=survey.choose(choices,0,true);
    CHECK(first.show<0 && first.probe==0);
    const auto primary=choices[0].token,alternate=choices[1].token;
    survey.submitted(primary,0);
    CHECK(survey.choose(choices,15,true).probe<0);
    CHECK(survey.choose(choices,80,true).probe==1);
    for (int i=0;i<3;++i) survey.observe(primary,bad);
    CHECK(survey.choose(choices,160,false).show<0);
    survey.observe(alternate,good);
    survey.observe(alternate,good);
    survey.observe(alternate,uncertain);
    survey.observe(alternate,good);
    CHECK(survey.choose(choices,200,false).show<0);
    survey.observe(alternate,good);
    survey.observe(alternate,good);
    CHECK(survey.choose(choices,280,false).show==1);
    survey.observe(alternate,uncertain);
    CHECK(survey.choose(choices,340,false).show==1);
    survey.forget(b.depth);
    CHECK(!survey.observe(alternate,good));
    CHECK(survey.choose(choices,420,false).show<0 && choices[1].token!=alternate);
    for (int i=0;i<3;++i) survey.observe(primary,good);
    CHECK(survey.choose(choices,580,false).show==0);
    survey.reset();
    CHECK(!survey.observe(primary,good));
    choices.resize(1);
    CHECK(survey.choose(choices,890,true).show==0);
    choices[0].primary=false;
    CHECK(survey.choose(choices,900,true).show<0);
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
