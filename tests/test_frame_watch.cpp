#include <algorithm>

#include "addon/frame_watch.h"
#include "addon/capture_policy.h"
#include "core/auto_budget.h"
#include "addon/depth_survey.h"
#include "addon/scene_pass.h"
#include "bridge/recipe_channel.h"
#include "addon/depth_follow.h"
#include "check.h"

using namespace sj3d;

namespace {

constexpr FrameWatch::Id kScene = 10, kShadow = 11, kOverlay = 12, kHalf = 13;

TEST(depth_scene_pass_isolated_gap_never_competes_with_the_full_pool) {
    RecurringTail pool[2];
    for (unsigned i=1;i<=180;++i) CHECK(!pool[i%2].observe(i,5,i%3==0));
    RecurringTail r;
    CHECK(!r.observe(1,2,true));
    CHECK(!r.observe(1,2,true));
    CHECK(r.observe(4,2,true));
    CHECK(!r.observe(5,3,true));
    CHECK(!r.observe(16,3,true));
    CHECK(r.observe(17,3,true));
    CHECK(!r.observe(18,3,false));
    CHECK(!r.observe(19,3,true));
}

TEST(depth_scene_pass_private_receipt_requires_writer_and_order) {
    ObservedRoute r{};
    r.clears=1;
    r.start({2,38,8});
    r.reuse(49,false);
    r.draw({2,49,8});
    const auto allowed=[](ObservedRoute a,bool stamp) {
        a.checkpoint({2,49,8},{},stamp);
        a.draw({2,107,8});
        a.reuse(132,false);
        CHECK(!a.copy && a.refused({1,137,9},1,9,true));
        return can_probe_foreign_pass(a,{1,137,9},1,2,{1083432,40,0},{1083435,41,0});
    };
    CHECK(!allowed(r,false) && allowed(r,true));
    auto other=r; other.reuse(49,true); CHECK(!allowed(other,true));
    other=r; other.touch({3,49,8},false); CHECK(!allowed(other,true));
    other=r; other.write.serial=48; CHECK(!allowed(other,true));
    other=r; other.clear.thread=6; CHECK(!allowed(other,true));
}

TEST(depth_scene_pass_stamped_tail_does_not_weaken_full_writer_rules) {
    ObservedRoute r{};
    r.clears=1;
    r.start({2,34,8});
    r.draw({2,98,8});
    r.checkpoint({2,98,8},{34,98});
    r.draw({2,102,8});
    r.touch({2,106,8},false);
    r.reuse(129,false);
    const QueuePairOrder::Submission colour{1,134,9};
    const auto accepts=[&](ObservedRoute route,Work work=Work{1083447,41,0}){
        return can_probe_foreign_pass(route,colour,1,2,{1083444,40,0},work);
    };
    CHECK(r.refused(colour,1,9,true)!=nullptr);
    CHECK(accepts(r) && accepts(r,{1083450,42,0}));
    CHECK(!accepts(r,{1083453,43,0}) && !accepts(r,{2300000,41,0}));
    CHECK(!accepts(r,{1083447,41,1}) && !accepts(r,{1083444,40,0}));
    auto other=r; other.draw({2,131,8}); CHECK(!accepts(other));
    other=r; other.draw({3,110,8}); CHECK(!accepts(other));
    other=r; other.clears=2; CHECK(!accepts(other));
    other=r; other.partials=1; CHECK(!accepts(other));
    other=r; other.discards=1; CHECK(!accepts(other));
    other=r; other.checkpoint({2,110,8},{}); CHECK(!accepts(other));
    other=r; other.touch({2,135,8},false); CHECK(!accepts(other));
    DepthSurvey::Candidate c{};
    c.site=DepthSite::AcrossQueuesScene;
    c.queue=2;
    CHECK(DepthSurvey::valid_source(c,true) && !DepthSurvey::valid_source(c,false));
    c.queue=0; CHECK(!DepthSurvey::valid_source(c,true));
}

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

TEST(depth_scene_pass_requires_current_local_copy_with_most_geometry) {
    DepthOrder order;
    ObservedRoute route;
    route.start({1,2,7});
    ++route.clears;
    order.clear(1,2);
    route.touch({1,10,7},true);
    order.draw(1,10);
    order.snapshot(1,10);
    const Work final{1592703,249,0};
    const auto eligible=[&](Work cut) { return can_probe_scene_pass(order,route,1,cut,final); };
    const Work pass{1550000,248,0};
    CHECK(!eligible(pass)); // a complete copy has its own existing path
    order.transition(1,11,false);
    order.draw(1,29);
    route.touch({1,29,7},true);
    CHECK(!order.saved(1) && eligible(pass));
    CHECK(!eligible({15000,248,0}) && !eligible({1550000,67,0}));
    CHECK(!eligible({1550000,248,1}) && !eligible({1550000,249,0}));
    CHECK(!can_probe_scene_pass(order,route,2,pass,final));
    route.partials=1; CHECK(!eligible(pass)); route.partials=0;
    route.discards=1; CHECK(!eligible(pass)); route.discards=0;
    route.alias=30; CHECK(!eligible(pass)); route.alias=0;
    route.clears=2; CHECK(!eligible(pass)); route.clears=1;
    route.foreign=true; CHECK(!eligible(pass)); route.foreign=false;
    order.snapshot(1,30);
    CHECK(!eligible(pass)); // a later unproven copy overwrote this allocation
    order.clear(1,31);
    CHECK(!order.scene_pass(1));
    CHECK(!can_probe_scene_pass(DepthOrder{},route,1,pass,final));
}

TEST(depth_scene_pass_interleaved_with_complete_pool) {
    DepthSurvey survey;
    FrameWatch::Choice scene{};
    scene.shape={1708,964,1};
    std::vector<DepthSurvey::Candidate> choices={{scene,DepthSite::AcrossQueuesScene,true,true,0,2,true}};
    LayerAnalysis good{};
    good.edges=300; good.flip_y=false; good.upright=.92f;
    int observations[2]={},shown[2]={};
    for (int i=0;i<48;i++) {
        choices[0].scene.depth=kScene+((i/2)%2);
        choices[0].site=i%2 ? DepthSite::AcrossQueuesSaved : DepthSite::AcrossQueuesScene;
        const auto now=300.+i*17.;
        const auto pick=survey.choose(choices,now,true);
        if (pick.show==0) {
            CHECK(observations[i%2]>=3);
            ++shown[i%2];
        }
        if (pick.probe==0) {
            survey.submitted(choices[0].token,now);
            survey.observe(choices[0].token,good);
            ++observations[i%2];
        }
    }
    CHECK(shown[0]>=6 && shown[1]>=6);
}

TEST(depth_scene_pass_foreign_pool_requires_its_own_consensus) {
    DepthSurvey survey;
    FrameWatch::Choice scene{};
    scene.depth=kScene;
    scene.shape={1708,964,1};
    std::vector<DepthSurvey::Candidate> choices={{scene,DepthSite::AcrossQueuesScene,true,true,0,2,true}};
    LayerAnalysis good{};
    good.edges=300;
    good.flip_y=false;
    good.upright=.92f;
    for (int i=0;i<3;++i) {
        choices[0].scene.depth=kScene+(i%2);
        const auto now=300.+i*17.;
        const auto pick=survey.choose(choices,now,true);
        CHECK(pick.show<0 && pick.probe==0);
        survey.submitted(choices[0].token,now);
        survey.observe(choices[0].token,good);
    }
    CHECK(survey.choose(choices,355,false).show==0);
    const auto pass=choices[0].token;
    choices[0].site=DepthSite::AcrossQueuesSaved;
    CHECK(survey.choose(choices,372,false).show<0 && choices[0].token!=pass);
    choices[0].site=DepthSite::AcrossQueuesScene;
    choices[0].queue=3;
    CHECK(survey.choose(choices,389,false).show<0 && choices[0].token!=pass);
    CHECK(!survey.observe(pass,good));
    for (int i=0;i<3;++i) {
        survey.choose(choices,500.+i*80.,true);
        survey.observe(choices[0].token,good);
    }
    CHECK(survey.choose(choices,680,false).show==0);
    LayerAnalysis wrong{};
    wrong.edges=300;
    survey.observe(choices[0].token,wrong);
    CHECK(survey.choose(choices,695,false).show<0);
}

TEST(depth_scene_pass_needs_its_own_geometry_and_releases_on_contradiction) {
    DepthSurvey survey;
    FrameWatch::Choice scene{};
    scene.depth=kScene;
    std::vector<DepthSurvey::Candidate> choices={{scene,DepthSite::AcrossLists,true,false}};
    LayerAnalysis good{};
    good.edges=300;
    good.flip_y=false;
    good.upright=.92f;
    for (int i=0;i<3;++i) {
        const auto now=280.+i*9.;
        const auto pick=survey.choose(choices,now,true);
        CHECK(pick.show<0 && pick.probe==0);
        survey.submitted(choices[0].token,now);
        survey.observe(choices[0].token,good);
    }
    CHECK(survey.choose(choices,300,false).show==0);
    const auto token=choices[0].token;
    choices[0].site=DepthSite::ScenePass;
    for (int i=0;i<3;++i) {
        const auto now=310.+i*9.;
        const auto pick=survey.choose(choices,now,true);
        CHECK(pick.show<0 && pick.probe==0 && choices[0].token!=token);
        survey.submitted(choices[0].token,now);
        survey.observe(choices[0].token,good);
    }
    CHECK(survey.choose(choices,340,false).show==0);
    LayerAnalysis wrong{};
    wrong.edges=300;
    survey.observe(choices[0].token,wrong);
    CHECK(survey.choose(choices,350,false).show<0);
    CHECK(briefly_hold_local_depth(1032.,1000.));
    CHECK(!briefly_hold_local_depth(1034.,1000.));
    CHECK(!briefly_hold_local_depth(1700.,1000.));
    CHECK(!briefly_hold_local_depth(950.,1000.));
}

TEST(depth_scene_pass_limits_initial_probes_on_a_blank_screen) {
    DepthSurvey survey;
    FrameWatch::Choice scene{};
    scene.depth=kScene;
    std::vector<DepthSurvey::Candidate> choices={{scene,DepthSite::ScenePass,true,false}};
    for (double now:{0.,9.,18.}) {
        const auto pick=survey.choose(choices,now,true);
        CHECK(pick.show<0 && pick.probe==0);
        survey.submitted(choices[0].token,now);
        survey.observe(choices[0].token,LayerAnalysis{});
    }
    CHECK(survey.choose(choices,27.,true).probe<0);
    CHECK(survey.choose(choices,95.,true).probe==0);
}

TEST(depth_scene_pass_alternating_checkpoint_keeps_split_capture_warm) {
    SplitCapture copies;
    CHECK(!copies.enable(1,false,true,false));
    CHECK(copies.enable(2,false,false,false));
    CHECK(copies.enable(3,false,false,true));
    CHECK(copies.enable(4,false,true,false));
    CHECK(!copies.enable(5,true,true,false));
    CHECK(copies.enable(123,false,true,false));
    CHECK(!copies.enable(124,false,true,false));
}

TEST(depth_scene_pass_local_handoff_probes_privately_without_extending_the_gap) {
    FrameWatch::Choice scene{},other{};
    scene.depth=kScene;
    other.depth=kShadow;
    LayerAnalysis good{};
    good.edges=300; good.flip_y=false; good.upright=.92f;
    for (auto target:{DepthSite::AfterWrite,DepthSite::AcrossLists,DepthSite::ScenePass}) {
        const auto initial=target==DepthSite::AcrossLists ? DepthSite::AfterWrite : DepthSite::AcrossLists;
        DepthSurvey survey;
        std::vector<DepthSurvey::Candidate> choices={{scene,initial,true,false}};
        for (double now:{0.,80.,160.}) {
            const auto pick=survey.choose(choices,now,true,false,kScene);
            CHECK(pick.probe==0 && !pick.hold && pick.show<0);
            survey.submitted(choices[0].token,now);
            survey.observe(choices[0].token,good);
        }
        CHECK(survey.choose(choices,200.,false).show==0);
        survey.delivered(200.);
        const auto old=choices[0].token;
        choices={{other,DepthSite::Present,true,false},{scene,target,true,false}};
        auto delayed=survey;
        CHECK(delayed.choose(choices,216.,false,false,kScene).hold);
        CHECK(!delayed.choose(choices,234.,false,false,kScene).hold);
        auto refused=survey;
        CHECK(!refused.choose(choices,209.,true,false,kShadow).hold);
        choices[1].reversed=false;
        CHECK(!refused.choose(choices,210.,true,false,kScene).hold);
        choices[1].reversed=true;
        for (double now:{209.,218.,227.}) {
            const auto pick=survey.choose(choices,now,true,false,kScene);
            CHECK(pick.probe==1 && pick.show<0 && pick.hold);
            CHECK(choices[1].token!=old);
            survey.submitted(choices[1].token,now);
            survey.observe(choices[1].token,good);
        }
        CHECK(survey.choose(choices,236.,false,false,kScene).show==1);
        survey.delivered(236.);
        survey.forget(kScene);
        CHECK(!survey.choose(choices,245.,true,false,kScene).hold);
    }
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

TEST(capture_guard_empty_options_and_forgotten_tokens) {
    DepthSurvey survey;
    std::vector<DepthSurvey::Candidate> choices;
    CHECK(survey.choose(choices,10,true,true).show<0);
    CHECK(!survey.tracked(choices,0) && !survey.tracked(choices,-1));
    FrameWatch::Choice scene{};
    scene.depth=kScene;
    choices.push_back({scene,DepthSite::AcrossQueuesSaved,true,true});
    survey.choose(choices,20,true,true);
    CHECK(survey.tracked(choices,0) && !survey.tracked(choices,1));
    choices[0].reversed=false;
    CHECK(!survey.tracked(choices,0));
    choices[0].reversed=true;
    survey.forget(kScene);
    CHECK(!survey.tracked(choices,0));
    CHECK(!DepthSurvey::valid_source(choices[0],true));
    choices[0].queue=51;
    CHECK(DepthSurvey::valid_source(choices[0],true));
    choices[0].site=DepthSite::AcrossQueues;
    CHECK(!DepthSurvey::valid_source(choices[0],true));
    CHECK(DepthSurvey::valid_source(choices[0],false));
    choices[0].site=DepthSite::Present;
    CHECK(!DepthSurvey::valid_source(choices[0],false));
}

TEST(depth_survey_temporal_confirmation_is_private_bounded_and_per_writer) {
    DepthSurvey survey;
    FrameWatch::Choice scene{},other{};
    scene.depth=kScene;
    other.depth=kHalf;
    std::vector<DepthSurvey::Candidate> options={
        {scene,DepthSite::AcrossQueuesSaved,true,true,0,31},
        {other,DepthSite::AcrossQueuesSaved,true,false,0,32}};
    LayerAnalysis good{},bad{},blank{},reverse{};
    good.edges=bad.edges=reverse.edges=300;
    good.flip_y=false; good.upright=.72f;
    reverse.flip_y=true; reverse.flipped=.8f;
    survey.choose(options,0,true);
    const auto token=options[0].token;
    for (int i=0;i<3;++i) survey.observe(token,good,100.*i);
    CHECK(survey.choose(options,300,false).show==0);
    survey.delivered(300);
    survey.submitted(token,300);
    const auto* t=survey.observe(token,bad,310);
    CHECK(t && t->checking && !t->validated);
    CHECK(survey.choose(options,311,false).hold);
    auto pick=survey.choose(options,312,true);
    CHECK(pick.hold && pick.show<0 && pick.probe==0);
    survey.observe(token,blank,320);
    CHECK(survey.choose(options,321,true).hold);
    survey.observe(token,good,330);
    CHECK(survey.choose(options,330,false).show==0);
    CHECK(survey.track(token)->votes.good()==1);
    survey.delivered(330);
    survey.observe(token,bad,340);
    CHECK(survey.choose(options,340,true).hold);
    survey.observe(token,bad,350);
    pick=survey.choose(options,350,true);
    CHECK(!pick.hold && pick.show<0 && !survey.recent(350));
    for (int i=0;i<3;++i) {
        CHECK(survey.choose(options,360.+i*10,false).show<0);
        survey.observe(token,good,360.+i*10);
    }
    CHECK(survey.choose(options,390,false).show==0);
    survey.delivered(390);
    survey.observe(token,bad,400);
    CHECK(survey.choose(options,484,false).hold);
    // A delayed completion cannot restore the route after the deadline.
    survey.observe(token,good,485);
    pick=survey.choose(options,485,true);
    CHECK(pick.show<0 && !pick.hold);
    survey.observe(token,good,500);
    survey.observe(token,good,520);
    CHECK(survey.choose(options,530,false).show==0);
    survey.delivered(530);
    survey.observe(token,bad,540);
    survey.observe(token,reverse,550);
    CHECK(survey.choose(options,550,false).show<0 && !survey.track(token)->checking);
    survey.observe(token,reverse,560);
    survey.observe(token,reverse,570);
    CHECK(survey.choose(options,580,false).show==0);
    survey.delivered(580);
    survey.observe(token,bad,590);
    options[0].queue=51;
    pick=survey.choose(options,600,true);
    CHECK(!pick.hold && pick.show<0 && !survey.observe(token,reverse,610));
}

TEST(depth_survey_temporal_uncertainty_expires_even_when_pairs_keep_arriving) {
    for (auto site:{DepthSite::Present,DepthSite::AcrossQueues}) {
        DepthSurvey survey;
        FrameWatch::Choice scene{};
        scene.depth=kScene;
        std::vector<DepthSurvey::Candidate> options={{scene,site,true,true,0,across_queues(site)?31u:0u}};
        LayerAnalysis good{},hud{},blank{};
        good.edges=300; good.flip_y=false; good.upright=.72f;
        hud=good; hud.coverage=.65f;
        survey.choose(options,0,true);
        const auto token=options[0].token;
        for (int i=0;i<3;++i) survey.observe(token,good,100.*i);
        survey.delivered(1000);
        survey.submitted(token,1000);
        const auto* t=survey.observe(token,hud,1010);
        CHECK(t && t->validated && t->uncertain);
        CHECK(survey.choose(options,1080,true).probe==0);
        survey.observe(token,blank,1500);
        CHECK(survey.choose(options,1999,false).show==0);
        survey.delivered(1999);
        CHECK(survey.choose(options,2000,true).show<0);
        for (int i=0;i<3;++i) {
            CHECK(survey.choose(options,2010.+i*100,false).show<0);
            survey.observe(token,good,2010.+i*100);
        }
        CHECK(survey.choose(options,2220,false).show==0);
    }
}

TEST(depth_survey_temporal_rival_with_positive_votes_cannot_steal_a_short_gap) {
    DepthSurvey survey;
    FrameWatch::Choice scene{},other{};
    scene.depth=kScene;
    other.depth=kHalf;
    std::vector<DepthSurvey::Candidate> options={
        {other,DepthSite::AcrossQueuesSaved,false,true,0,31},
        {scene,DepthSite::AcrossQueuesSaved,true,false,0,41}};
    LayerAnalysis strong{},weak{},bad{};
    strong.edges=weak.edges=bad.edges=300;
    strong.flip_y=weak.flip_y=false;
    strong.upright=.94f;
    weak.upright=.29f;
    survey.choose(options,0,true);
    for (int i=0;i<3;++i) {
        survey.observe(options[0].token,weak,100.*i);
        survey.observe(options[1].token,strong,100.*i);
    }
    CHECK(survey.choose(options,300,false).show==1);
    survey.delivered(300);
    CHECK(!survey.skip_missing_copy(kHalf,false,310,31));
    CHECK(!survey.skip_missing_copy(kScene,true,310,99));
    CHECK(survey.skip_missing_copy(kScene,true,310,41));
    CHECK(survey.choose(options,320,false).show==1);
    survey.delivered(320);
    survey.observe(options[1].token,bad,330);
    const auto pick=survey.choose(options,330,true);
    CHECK(pick.hold && pick.show<0 && pick.probe==1);
    survey.observe(options[1].token,strong,340);
    CHECK(survey.choose(options,340,false).show==1);
}

TEST(depth_survey_regional_votes_are_spatial_and_need_consensus) {
    DepthSurvey survey;
    FrameWatch::Choice scene{};
    scene.depth=kScene;
    std::vector<DepthSurvey::Candidate> c={{scene,DepthSite::AcrossQueuesSaved,true,true,0,9}};
    LayerAnalysis a{};
    a.edges=640; a.upright=.19f; a.flipped=.06f; a.upright_tiles=12; a.flipped_tiles=2;
    a.normal_regions={0x184,200};
    for (int i=0;i<3;++i) {
        CHECK(survey.choose(c,100.*i,true).show<0);
        auto* t=survey.observe(c[0].token,a,100.*i);
        CHECK(t && t->decision.evidence==GeometryEvidence::Regional);
    }
    CHECK(survey.choose(c,300,true).show==0);
    survey.submitted(c[0].token,300);
    CHECK(survey.choose(c,550,true).probe==0);
    LayerAnalysis bad=a;
    bad.inverted_regions.mask=2;
    CHECK(!DepthConfidence{}.evaluate(bad,0).sign);
    bad=a; bad.normal_regions.edges=159;
    CHECK(!DepthConfidence{}.evaluate(bad,0).sign);
    bad=a; bad.flipped=.13f;
    CHECK(!DepthConfidence{}.evaluate(bad,0).sign);
    bad=a; bad.coverage=.5f;
    CHECK(!DepthConfidence{}.evaluate(bad,0).sign);
    bad=a; bad.upright_tiles=7;
    CHECK(!DepthConfidence{}.evaluate(bad,0).sign);
    bad=a; bad.upright=.075f;
    CHECK(!DepthConfidence{}.evaluate(bad,0).sign);
    CHECK(!DepthConfidence{}.evaluate(a,-1).sign);
}

TEST(depth_survey_adaptive_floor_is_bounded_and_never_self_trains) {
    DepthSurvey survey;
    FrameWatch::Choice scene{};
    scene.depth=kScene;
    std::vector<DepthSurvey::Candidate> c={{scene,DepthSite::AcrossQueuesSaved,true,true,0,51}};
    survey.choose(c,0,true);
    auto token=c[0].token;
    LayerAnalysis a{};
    a.edges=650; a.upright=.30f; a.flipped=.02f; a.upright_tiles=12;
    a.normal_regions={0x184,300}; a.signature=12; a.flip_y=false;
    for (int i=0;i<8;++i) survey.observe(token,a,100.*i);
    auto weak=a;
    weak.flip_y.reset(); weak.upright=.16f;
    const auto* t=survey.observe(token,weak,800);
    CHECK(t && t->decision.anchors==1 && t->uncertain);
    a.signature=13;
    survey.observe(token,a,850);
    a.signature=14;
    survey.observe(token,a,900);
    for (int i=0;i<12;++i) {
        weak.signature=100+i;
        t=survey.observe(token,weak,1000.+i*100.);
        CHECK(t && t->validated && !t->uncertain && t->decision.anchors==3 &&
              t->decision.evidence==GeometryEvidence::Adaptive && t->decision.floor==.15f);
    }
    weak.edges=1500; weak.normal_regions.edges=500;
    t=survey.observe(token,weak,2300);
    CHECK(t && t->decision.anchors==0 && !t->decision.sign);
    weak.edges=650; weak.upright=.139f;
    CHECK(!survey.observe(token,weak,2400)->decision.sign);
    a.flip_y=true; a.flipped=.74f; a.upright=.05f;
    t=survey.observe(token,a,2500);
    CHECK(t && !t->validated && !t->decision.anchors);
    c[0].queue=61;
    CHECK(survey.choose(c,2600,true).show<0 && c[0].token!=token);
    CHECK(!survey.observe(token,a,2650));
    CHECK(survey.track(c[0].token)->decision.anchors==0);
    for (float match:{.245f,.94f}) {
        DepthConfidence ref;
        a.flipped=match;
        for (int i=0;i<22;++i) {
            a.signature=i+1;
            ref.learn(a,ref.evaluate(a,-1));
        }
        auto vote=ref.evaluate(weak,0);
        CHECK(vote.anchors==16 && vote.floor==(match<.25f?.14f:.22f));
    }
}

TEST(depth_survey_foreign_buffers_vote_separately_and_follow_the_writer) {
    DepthSurvey survey;
    FrameWatch::Choice scene{},decoy{};
    scene.depth=kScene; decoy.depth=kHalf;
    std::vector<DepthSurvey::Candidate> choices={
        {decoy,DepthSite::AcrossQueuesSaved,true,true,0,31},
        {scene,DepthSite::AcrossQueuesSaved,true,false,0,41}};
    LayerAnalysis good{},bad{};
    good.edges=bad.edges=250; good.flip_y=false; good.upright=.72f;
    for (int i=0;i<6;++i) {
        const auto pick=survey.choose(choices,i*100.,true);
        CHECK(pick.show<0 && pick.probe==i%2);
        if (pick.probe<0) return;
        const auto token=choices[pick.probe].token;
        survey.submitted(token,i*100.);
        survey.observe(token,pick.probe ? good : bad);
    }
    const auto pick=survey.choose(choices,1800,true);
    CHECK(pick.show==1 && pick.probe==0 && DepthSurvey::separate_probe(choices,pick));
    CHECK(!DepthSurvey::separate_probe(choices,{1,1}));
    const auto scene_token=choices[1].token;
    std::swap(choices[0],choices[1]);
    CHECK(survey.choose(choices,1820,false).show==0 && choices[0].token==scene_token);
    choices[0].queue=99;
    CHECK(survey.choose(choices,1830,false).show<0 && choices[0].token!=scene_token);
    CHECK(!survey.observe(scene_token,good));
    const auto pending=choices[1].token;
    choices.pop_back();
    survey.choose(choices,1840,false);
    CHECK(!survey.observe(pending,good));
}

TEST(capture_guard_bundle_keeps_only_writers_and_can_be_replayed) {
    BundleWork b;
    b.record(80000,0,false,true,1);
    b.record(3000,0,true,false,-1);
    b.record(0,0,true,true,1);
    b.record(0,2,true,false,1);
    b.record(70000,0,false,true,1);
    CHECK(b.written.vertices==3000 && b.written.draws==3);
    CHECK(b.written.indirect==2 && b.direction==0 && b.colour);
    FrameWatch f=game();
    for (auto target : {kScene,kHalf}) {
        f.bind(target);
        f.draw_bundle(b.written);
        CHECK(f.content(target)->work.score()==13000);
        CHECK(f.content(target)->work.draws==3);
    }
    BundleWork small;
    small.record(80000,0,false,false,-1);
    small.record(3,0,true,false,1);
    CHECK(small.written.score()<kSceneScore && !small.colour && small.direction==1);
}

TEST(capture_guard_log_recovers_after_a_long_session) {
    LogGate gate;
    for (int i=0;i<640;++i)
        CHECK(gate.allow(0,false,std::to_string(i),100*i));
    CHECK(gate.allow(1,true,"late failure",64000));
    CHECK(!gate.allow(1,true,"late failure",64001));
    CHECK(gate.allow(1,true,"late failure",69000));
    CHECK(gate.allow(0,false,"late failure",69001));
    for (int i=0;i<15;++i) CHECK(gate.allow(0,false,std::to_string(700+i),69002));
    CHECK(!gate.allow(0,false,"noisy",69003));
    CHECK(gate.allow(1,true,"urgent",69004));
    CHECK(gate.allow(0,false,"noisy",70100));
}

TEST(capture_guard_swapchain_election_handles_larger_overlays_and_stale_chains) {
    MainChain chain;
    CHECK(chain.accept(1,400,2,0));
    CHECK(!chain.accept(2,200,3,1));
    CHECK(!chain.accept(2,200,3,17));
    CHECK(chain.accept(2,200,3,33));
    for (int i=0;i<20;++i) {
        CHECK(!chain.accept(3,1000,1,40+i));
        CHECK(chain.accept(2,200,3,41+i));
    }
    CHECK(!chain.accept(4,200,3,100));
    chain.remove(3);
    CHECK(chain.current()==2);
    CHECK(chain.accept(4,100,2,1100));
    chain.remove(4);
    CHECK(chain.accept(5,90,1,1101));
}

TEST(capture_guard_depth_explanations) {
    CHECK(depth_status(true,true,false,true,false,false)==DepthStatus::Ready);
    CHECK(depth_status(false,true,false,false,false,false)==DepthStatus::Checking);
    CHECK(depth_status(false,true,true,false,false,false)==DepthStatus::Rejected);
    CHECK(depth_status(false,false,false,true,true,false)==DepthStatus::Uncertain);
    CHECK(depth_status(false,false,false,false,true,false)==DepthStatus::Inaccessible);
    CHECK(depth_status(false,false,false,false,false,true)==DepthStatus::Interrupted);
    CHECK(depth_status(false,false,false,false,false,false)==DepthStatus::Absent);
}

TEST(auto_budget_sustained_pressure_only_and_slow_recovery) {
    AutoBudget b;
    for (int i=0;i<60;++i) b.observe(16,2,16.67);
    CHECK(!b.light());
    for (int i=0;i<11;++i) b.observe(16,10,16.67);
    CHECK(!b.light());
    b.observe(16,10,16.67);
    CHECK(b.light());
    for (int i=0;i<89;++i) b.observe(8,4,16.67);
    CHECK(b.light());
    b.observe(8,4,16.67);
    CHECK(!b.light());
    for (int i=0;i<12;++i) b.observe(16,10,16.67);
    b.observe(16,10,41.67);
    CHECK(!b.light());
    for (int i=0;i<12;++i) b.observe(12,13,16.67);
    CHECK(!b.light());
}

// The second permission: the same depth, compared with its shifted copies.
namespace {
struct WitnessedSurvey {
    DepthSurvey survey;
    std::vector<DepthSurvey::Candidate> options;
    double now=0;
    explicit WitnessedSurvey(DepthSite site=DepthSite::Present) {
        FrameWatch::Choice scene{};
        scene.depth=kScene;
        options={{scene,site,true,false,0,across_queues(site)?31u:0u}};
        survey.choose(options,now,true);
    }
    static LayerAnalysis weak() {
        LayerAnalysis a{};
        a.edges=900; a.upright=.06f; a.flipped=.02f;
        return a;
    }
    static LayerAnalysis good(bool flip=false) {
        LayerAnalysis a{};
        a.edges=900; a.flip_y=flip;
        (flip?a.flipped:a.upright)=.6f;
        return a;
    }
    static WitnessReading say(WitnessVerdict v) { return {v,900,.3f,.1f,"left"}; }
    uint64_t token(int i=0) const { return options[i].token; }
    // One measurement, as both rules see it.
    bool measure(const LayerAnalysis& a,WitnessVerdict v,double ms=250,int i=0) {
        now+=ms;
        survey.observe(token(i),a,now);
        survey.testify(token(i),say(v),now);
        return shown();
    }
    bool shown() { return survey.choose(options,now,true).show>=0; }
};
constexpr auto Yes=WitnessVerdict::Agree,No=WitnessVerdict::Against,Mute=WitnessVerdict::Neutral;
} // namespace

TEST(depth_scene_pass_hogwarts_last_eight_switches) {
    // Recorded order, elapsed milliseconds, upright alignments and durations
    // at 09:22:25-27. The log has no pixels. Supply synthetic witness votes
    // for the two openings recorded at 44003 and 44157.
    DepthSurvey survey;
    FrameWatch::Choice scene{};
    scene.depth=kScene;
    using C=DepthSurvey::Candidate;
    std::vector<C> full={{scene,DepthSite::AcrossLists,true,false}};
    std::vector<C> pass={{scene,DepthSite::ScenePass,true,false}};
    std::vector<C> late={{scene,DepthSite::AfterWrite,true,false}};
    auto measure=[&](std::vector<C>& route,double now,float score,WitnessVerdict vote) {
        survey.choose(route,now,true,false,kScene);
        const auto token=route[0].token;
        auto a=WitnessedSurvey::weak();
        a.edges=1550; a.upright=score; a.flipped=.013f; a.coverage=.044f;
        survey.observe(token,a,now);
        survey.testify(token,WitnessedSurvey::say(vote),now);
    };
    for (int i=0;i<5;++i) {
        measure(late,100.*i,.06f,Mute);
        measure(full,100.*i+20,i<3?.06f:.139f,Yes);
        measure(pass,100.*i+40,.127f,Yes);
    }
    CHECK(survey.track(full[0].token)->rejected);
    CHECK(!survey.track(pass[0].token)->validated);
    CHECK(survey.choose(pass,450,false,false,kScene).show<0); // no full picture yet
    const int tick[]={0,219,422,563,625,1094,1235,1360};
    const int duration[]={32,31,31,15,16,16,15,15};
    const float score[]={.127f,.127f,.134f,.135f,.138f,.144f,.131f,.150f};
    unsigned live=0,held=0;
    for (int i=0;i<8;++i) {
        const auto now=500.+tick[i];
        measure(full,now-16,.139f,Yes);
        CHECK(survey.choose(full,now-15,false,false,kScene).show==0);
        survey.delivered(now-15);
        auto& next=i==5 ? late:pass;
        const auto p=survey.choose(next,now,true,false,kScene);
        if (p.show==0) { ++live; survey.delivered(now); }
        else if (p.hold) ++held;
        CHECK(i==5 ? p.hold && p.show<0 : p.show==0);
        measure(next,now+1,score[i],i==5?Mute:Yes);
        CHECK(survey.choose(full,now+duration[i],false,false,kScene).show==0);
        survey.delivered(now+duration[i]);
    }
    std::printf("    final eight: %u fresh scene copies, %u private handoffs\n",live,held);
    CHECK(live==7 && held==1);
}

TEST(depth_scene_pass_witness_support_cannot_renew_its_own_reference) {
    DepthSurvey survey;
    FrameWatch::Choice scene{};
    scene.depth=kScene;
    std::vector<DepthSurvey::Candidate> full={{scene,DepthSite::AcrossLists,true,false}},
        pass={{scene,DepthSite::ScenePass,true,false}};
    auto a=WitnessedSurvey::weak();
    a.upright=.132f;
    for (int i=0;i<5;++i) {
        const double now=i*100.;
        survey.choose(full,now,true,false,kScene);
        survey.observe(full[0].token,WitnessedSurvey::good(),now);
        survey.choose(pass,now+1,true,false,kScene);
        survey.observe(pass[0].token,a,now+1);
        if (i<4) survey.testify(pass[0].token,WitnessedSurvey::say(Yes),now+1);
    }
    CHECK(survey.choose(full,410,false,false,kScene).show==0);
    survey.delivered(410);
    const auto waiting=survey.choose(pass,420,false,false,kScene);
    CHECK(waiting.show<0 && waiting.hold); // four is not five
    CHECK(!survey.choose(pass,445,false,false,kScene).hold);
    const auto id=pass[0].token;
    survey.testify(id,WitnessedSurvey::say(Yes),446);
    CHECK(survey.choose(pass,447,false,false,kShadow).show<0);
    CHECK(survey.choose(pass,448,false,false,kScene).show==0);
    survey.delivered(448);
    auto denied=survey;
    denied.testify(id,WitnessedSurvey::say(No),449);
    CHECK(denied.choose(pass,450,false,false,kScene).show<0);
    denied=survey;
    denied.observe(id,LayerAnalysis{},449);
    CHECK(denied.choose(pass,450,false,false,kScene).show<0);
    denied=survey;
    denied.end_recovery();
    CHECK(denied.choose(pass,450,false,false,kScene).show<0);
    CHECK(survey.choose(pass,504,false,false,kScene).show==0);
    survey.delivered(504);
    CHECK(survey.choose(pass,505,false,false,kScene).show<0);
    CHECK(!survey.choose(pass,539,false,false,kScene).hold);
}

TEST(depth_survey_witnesses_open_a_dark_route) {
    for (const auto site:{DepthSite::Present,DepthSite::AcrossQueuesSaved}) {
        WitnessedSurvey s(site);
        for (int i=0;i<4;++i) CHECK(!s.measure(s.weak(),Yes));
        CHECK(s.measure(s.weak(),Yes));
        const auto* t=s.survey.track(s.token());
        CHECK(t && !t->validated && t->rejected && t->shown(s.now));
    }
}

TEST(depth_survey_witnesses_keep_a_weak_route) {
    for (const bool witnessed:{true,false}) {
        WitnessedSurvey s(DepthSite::AcrossQueuesSaved);
        for (int i=0;i<5;++i) s.measure(s.good(),witnessed?Yes:Mute);
        CHECK(s.shown());
        s.survey.delivered(s.now);
        s.now+=50;
        auto bad=s.weak();
        bad.upright=.03f;
        s.survey.observe(s.token(),bad,s.now);
        const auto pick=s.survey.choose(s.options,s.now,true);
        CHECK_MSG(witnessed ? pick.show==0 && !pick.hold : pick.show<0 && pick.hold,
                  "witnessed %d: show %d hold %d",witnessed,pick.show,pick.hold);
    }
}

TEST(depth_survey_opposite_orientation_closes_both) {
    WitnessedSurvey s;
    for (int i=0;i<6;++i) s.measure(s.good(),Yes);
    CHECK(s.shown());
    s.now+=250;
    s.survey.observe(s.token(),s.good(true),s.now);
    CHECK(!s.shown());
    CHECK(!s.measure(s.weak(),Yes));
}

TEST(depth_survey_never_opens_a_flipped_depth_by_witness) {
    WitnessedSurvey s;
    for (int i=0;i<10;++i) CHECK(!s.measure(s.weak(),No));
}

TEST(depth_survey_film_over_a_hidden_world_closes) {
    for (const auto v:{No,Mute}) {
        WitnessedSurvey s;
        for (int i=0;i<5;++i) s.measure(s.weak(),Yes);
        CHECK(s.shown());
        const double opened=s.now;
        while (s.measure(s.weak(),v)) CHECK(s.now-opened<1800);
        CHECK_MSG(s.now-opened<=(v==No?750:2000),"closed after %.0f ms",s.now-opened);
    }
}

// Cyberpunk 2077, 24 December 2026: in a street whose contours all run one way
// the relief went away every eight seconds, with nothing against the depth.
TEST(depth_survey_one_way_contours_keep_the_relief) {
    constexpr auto Along=WitnessVerdict::Along;
    WitnessedSurvey s;
    for (int i=0;i<5;++i) s.measure(s.weak(),Yes);
    CHECK(s.shown());
    for (int i=0;i<100;++i) CHECK_MSG(s.measure(s.weak(),Along,90),"lost at reading %d",i);
    // Three contradictions still close it, and such contours never open a way.
    for (int i=0;i<3;++i) s.measure(s.weak(),No,90);
    CHECK(!s.shown());
    WitnessedSurvey closed;
    for (int i=0;i<40;++i) CHECK(!closed.measure(closed.weak(),Along,90));
}

TEST(depth_survey_fade_returns_after_five_agreements) {
    WitnessedSurvey s;
    for (int i=0;i<5;++i) s.measure(s.weak(),Yes);
    auto black=s.weak();
    black.upright=black.flipped=0;
    for (int i=0;i<20;++i) s.measure(black,Mute);
    CHECK(!s.shown());
    for (int i=0;i<4;++i) CHECK(!s.measure(s.weak(),Yes));
    CHECK(s.measure(s.weak(),Yes));
}

TEST(depth_survey_validated_route_outranks_a_witnessed_one) {
    WitnessedSurvey s;
    auto other=s.options[0];
    other.scene.depth=kHalf;
    s.options.push_back(other);
    s.shown();
    for (int i=0;i<5;++i) {
        s.measure(s.weak(),Yes,125,0);
        s.measure(s.good(),Mute,125,1);
    }
    CHECK(s.survey.choose(s.options,s.now,true).show==1);
}

TEST(depth_survey_probe_rhythm) {
    DepthSurvey::Track t{2,2,DepthSite::Present,true};
    const auto every=[&](double now){ return DepthSurvey::interval(t,false,now); };
    CHECK(every(0)==75);
    for (int i=0;i<3;++i) t.observe(WitnessedSurvey::weak(),i*100.,false);
    CHECK(t.rejected && every(600)==250 && DepthSurvey::interval(t,true,600)==125);
    t.witness.add(Yes,700);
    CHECK(every(700)==250);
    t.witness.add(Yes,800);
    CHECK(every(800)==75 && DepthSurvey::interval(t,true,800)==75);
    CHECK(every(4000)==250);
    for (int i=0;i<3;++i) t.observe(WitnessedSurvey::good(),5000+i*100.,false);
    CHECK(t.validated && every(5300)==850);
    t.decision.evidence=GeometryEvidence::Regional;
    CHECK(every(5300)==250);
}

// A game that rents its depth textures from a pool: one lineage, many faces.
TEST(depth_lineage_stamped_scene_and_retained_secondary) {
    std::vector<DepthRival> p={{1708,964,19,1,51,1093068,true,2,true,false},
                               {1708,964,19,1,53,215682,false,2,false,true}};
    CHECK(depth_heir(p,0) && !depth_heir(p,1));
    auto other=p; other[0].stamped=false; CHECK(!depth_heir(other,0));
    other=p; other[1].writer=3; CHECK(!depth_heir(other,0));
    other=p; other[1].accepted=true; CHECK(!depth_heir(other,0));
    other=p; other[1].uncleared=false; CHECK(!depth_heir(other,0));
    other=p; other[1].vertices=600000; CHECK(!depth_heir(other,0));
}

TEST(depth_lineage_heir_is_alone_and_heaviest) {
    const DepthRival main{2560,1440,19,1,100,900000,true};
    auto light=main;
    light.draws=4; light.vertices=280000; light.accepted=false;
    std::vector<DepthRival> p={main,light};
    CHECK(depth_heir(p,0) && !depth_heir(p,1));
    p[1].accepted=true;
    CHECK(!depth_heir(p,0) && !depth_heir(p,1));
    p[1]=light; p[1].draws=101;
    CHECK(!depth_heir(p,0));
    p[1]=light; p[1].vertices=900001;
    CHECK(!depth_heir(p,0));
    for (int i=0;i<4;++i) {
        p[1]=light; p[1].draws=500; p[1].accepted=true;
        (i==0?p[1].width:i==1?p[1].height:i==2?p[1].format:p[1].samples)+=2;
        CHECK(depth_heir(p,0));
    }
    CHECK(!depth_heir(p,2));
}

namespace {
struct PoolSurvey {
    DepthSurvey survey;
    std::vector<DepthSurvey::Candidate> options;
    double now=0;
    // One picture: this texture, offered as the lineage's heir or not.
    DepthSurvey::Pick picture(uint64_t texture,double ms=20,bool heir=true,uintptr_t queue=31,uint32_t width=2560) {
        now+=ms;
        options.clear();
        if (texture) {
            FrameWatch::Choice scene{};
            scene.depth=texture;
            scene.shape={width,1440};
            options.push_back({scene,DepthSite::AcrossQueuesSaved,true,false,0,queue,heir,19,1});
        }
        return survey.choose(options,now,true);
    }
    uint64_t token() const { return options[0].token; }
    void vote(uint64_t t) {
        survey.observe(t,WitnessedSurvey::good(),now);
        survey.testify(t,WitnessedSurvey::say(Yes),now);
    }
    void establish() {
        for (int i=0;i<6;++i) { picture(i%2?22:11,75); vote(token()); }
        CHECK(picture(11).show==0);
        survey.delivered(now);
    }
};
} // namespace

TEST(depth_survey_alternating_textures_validate) {
    PoolSurvey s;
    uint64_t last=0;
    for (int i=0;i<3;++i) {
        CHECK(s.picture(i%2?22:11,75).show<0);
        CHECK(s.token()!=last);
        last=s.token();
        s.vote(last);
    }
    CHECK(s.picture(22,75).show==0 && s.token()!=last);
    const auto* t=s.survey.track(s.token());
    CHECK(t && t->textures==2 && t->resource==22 && DepthSurvey::interval(*t,false,s.now)==75);
}

TEST(depth_survey_late_result_reaches_its_lineage) {
    PoolSurvey s;
    std::vector<uint64_t> tokens;
    for (int i=0;i<20;++i) { s.picture(i%2?22:11); tokens.push_back(s.token()); }
    CHECK(!s.survey.observe(tokens[0],WitnessedSurvey::good(),s.now));
    CHECK(!s.survey.testify(tokens[0],WitnessedSurvey::say(Yes),s.now));
    for (int i=15;i<18;++i) s.vote(tokens[i]);
    CHECK(!s.survey.track(tokens[17]));         // never mistaken for the texture of now
    CHECK(s.picture(11).show==0);
}

TEST(depth_survey_rivals_transmit_nothing) {
    PoolSurvey s;
    s.establish();
    const auto pick=s.picture(33,20,false);
    CHECK(pick.show<0);
    CHECK(s.picture(22).show==0);
    // Once shared, even a known texture must be the heir of its own picture.
    CHECK(s.picture(22,20,false).show<0);
    CHECK(s.picture(11).show==0);
}

TEST(depth_survey_lineage_survives_refusals_but_not_disorder) {
    for (const double absence:{1700.,1801.}) {
        PoolSurvey s;
        s.establish();
        s.survey.forget_queues(true);
        s.picture(0,absence/2);
        const bool back=s.picture(22,absence/2).show==0;
        CHECK_MSG(back==(absence<1800),"%.0f ms away: %d",absence,back);
    }
    for (int fault=0;fault<5;++fault) {
        PoolSurvey s;
        s.establish();
        DepthSurvey::Pick pick;
        switch (fault) {
        case 0: s.survey.disorder(22); pick=s.picture(11); break;
        case 1: s.survey.forget_queues(); pick=s.picture(11); break;
        case 2: pick=s.picture(44,20,true,32); break;           // another queue
        case 3: pick=s.picture(44,20,true,31,1920); break;      // another size
        case 4: s.picture(22,20,true,32); pick=s.picture(11); break; // same texture, two writers
        }
        CHECK_MSG(pick.show<0,"fault %d",fault);
    }
    PoolSurvey s;
    s.establish();
    s.survey.disorder(99);
    s.survey.forget(11); s.survey.forget(22);   // a pool may free its textures
    CHECK(s.picture(44).show==0);
}

TEST(depth_survey_dynamic_resolution_starts_again) {
    PoolSurvey s;
    s.establish();
    for (uint32_t i=1;i<=5;++i) CHECK(s.picture(100+i,20,true,31,2560-64*i).show<0);
}

TEST(depth_survey_gap_is_held_for_95_ms) {
    PoolSurvey s;
    s.establish();
    for (int i=1;i<=5;++i) CHECK(s.survey.wait_for_route(s.now+i*18));
    CHECK(!s.survey.wait_for_route(s.now+95));
    // Another candidate in that gap is measured, the last pair stays.
    PoolSurvey t;
    t.establish();
    auto pick=t.picture(33,60,false);
    CHECK(pick.show<0 && pick.hold && pick.probe==0);
    pick=t.picture(33,40,false);
    CHECK(pick.show<0 && !pick.hold);
    // Without a lineage, two pictures at most, as before.
    WitnessedSurvey plain(DepthSite::AcrossQueuesSaved);
    for (int i=0;i<3;++i) plain.measure(plain.good(),Mute);
    CHECK(plain.shown());
    plain.survey.delivered(plain.now);
    CHECK(plain.survey.wait_for_route(plain.now+10) && plain.survey.wait_for_route(plain.now+20));
    CHECK(!plain.survey.wait_for_route(plain.now+30));
}

TEST(depth_survey_witnesses_can_refuse_a_pool) {
    PoolSurvey s;
    const auto measure=[&](uint64_t texture,WitnessVerdict v) {
        s.picture(texture,75);
        s.survey.observe(s.token(),WitnessedSurvey::good(),s.now);
        s.survey.testify(s.token(),WitnessedSurvey::say(v),s.now);
        return s.picture(texture,1).show==0;
    };
    for (int i=0;i<12;++i) CHECK(!measure(i%2?22:11,No));
    // Two contradictions left among the last four.
    CHECK(!measure(11,Yes) && measure(22,Yes));
    CHECK(measure(11,No) && measure(22,No) && !measure(11,No));
    // One texture only: the first rule alone decides, as it always did.
    PoolSurvey one;
    for (int i=0;i<4;++i) {
        one.picture(11,75);
        one.survey.observe(one.token(),WitnessedSurvey::good(),one.now);
        one.survey.testify(one.token(),WitnessedSurvey::say(No),one.now);
    }
    CHECK(one.picture(11,1).show==0);
}

// The current rule alone judges an upside-down depth: its witnesses always
// point at the upright copy. In a pool the relief must not blink for it.
TEST(depth_survey_flipped_pool_stays_steady) {
    PoolSurvey s;
    for (int i=0;i<40;++i) {
        s.picture(i%2?22:11,75);
        s.survey.observe(s.token(),WitnessedSurvey::good(true),s.now);
        s.picture(i%2?11:22,16);
        s.survey.testify(s.token(),WitnessedSurvey::say(No),s.now);
        if (i>=3) CHECK_MSG(s.picture(11,16).show==0,"measure %d",i);
    }
}

// A level load may recreate the depth once. That is not a pool.
TEST(depth_survey_one_new_texture_is_not_a_pool) {
    PoolSurvey s;
    for (int i=0;i<6;++i) { s.picture(11,75); s.vote(s.token()); }
    s.picture(22,20);
    CHECK(DepthSurvey::interval(*s.survey.track(s.token()),false,s.now)==75);
    for (int i=0;i<5;++i) { s.picture(22,850); s.vote(s.token()); }
    const auto* t=s.survey.track(s.token());
    CHECK(t && t->textures==2 && DepthSurvey::interval(*t,false,s.now)==850);
    // A quick turn, read as shifted by the witnesses: the first rule stays the judge.
    for (int i=0;i<4;++i) {
        s.picture(22,75);
        s.survey.observe(s.token(),WitnessedSurvey::good(),s.now);
        s.survey.testify(s.token(),WitnessedSurvey::say(No),s.now);
        CHECK(s.picture(22,1).show==0);
    }
    // The game starts to alternate: measured quickly again.
    s.picture(11,16);
    CHECK(DepthSurvey::interval(*s.survey.track(s.token()),false,s.now)==75);
}

// On a stable texture the proven motion goes on as it did before there were
// witnesses. They only fill in where it has nothing to offer.
TEST(depth_follow_witnesses_do_not_break_proven_motion) {
    struct Result { int conditional=0,direct=0,flat=0,total=0; };
    const auto play=[](bool witnessed,bool proven,bool refuses) {
        PoolSurvey s;
        DepthFollow follow;
        Result r;
        uint64_t pending=0;
        double next=0;
        for (int i=0;i<900;++i) {
            const double t=s.now+16;
            const bool dim=t>5000;
            if (pending && witnessed) s.survey.testify(pending,WitnessedSurvey::say(dim?Mute:Yes),t);
            pending=0;
            if (i && t>=next) {
                const auto* track=s.survey.observe(s.token(),dim?WitnessedSurvey::weak():WitnessedSurvey::good(),t);
                pending=s.token();
                if (track) follow.checked(*track,t,true);
                next=t+250;
            }
            const auto pick=s.picture(11,16);
            const bool denied=refuses && r.conditional>0 && r.conditional<4;
            const auto way=follow.choose(s.survey.tracked(s.options,pick.show<0?0:pick.show),true,
                pick.show>=0,pick.probe>=0,uint64_t(i+1),s.now,false,proven,pick.hold,nullptr,false,false,denied);
            CHECK(!way.direct || pick.show>=0);
            CHECK(!(way.direct && conditional(way.mode)));
            if (way.direct) s.survey.delivered(s.now);
            if (!dim) continue;
            ++r.total;
            r.direct+=way.direct;
            r.conditional+=conditional(way.mode);
            r.flat+=!way.direct && !conditional(way.mode);
        }
        return r;
    };
    const auto before=play(false,true,false),now=play(true,true,false);
    CHECK_MSG(before.conditional>400 && now.conditional>=before.conditional && now.flat<=before.flat,
        "before %d of %d (%d flat), now %d (%d flat)",before.conditional,before.total,before.flat,now.conditional,now.flat);
    const auto still=play(true,false,false);
    CHECK_MSG(still.direct>50,"nothing proven: %d shown by the witnesses",still.direct);
    const auto refused=play(true,true,true);
    CHECK_MSG(refused.direct>50,"motion refused: %d shown by the witnesses",refused.direct);
}

// A recipe from an earlier play.
namespace {
struct RecipeSurvey : WitnessedSurvey {
    // The scene, 1280x720 of a 1920x1080 picture, behind two other buffers.
    RecipeSurvey() : WitnessedSurvey(DepthSite::AcrossQueuesSaved) {
        survey.reset();
        survey.output(1920,1080);
        options.clear();
        for (int i=0;i<3;++i) {
            FrameWatch::Choice scene{};
            scene.depth=100+i;
            scene.shape.width=i==2?1280:1920;
            scene.shape.height=i==2?720:1080;
            DepthSurvey::Candidate c{scene,DepthSite::AcrossQueuesSaved,true,false,0,31u};
            c.format=40;
            options.push_back(c);
        }
        survey.choose(options,now,false);
    }
    static DepthRecipe recipe() { return {uint32_t(DepthSite::AcrossQueuesSaved),1,40,1,1,0,667,667}; }
    void tell(const DepthRecipe& r) { survey.expect(r); survey.choose(options,now,false); }
    // Measurements of any source before this one is shown. 0: never.
    int opens(int wanted,WitnessVerdict v=Yes,int limit=60) {
        for (int n=1;n<=limit;++n) {
            now+=80;
            const auto pick=survey.choose(options,now,true);
            if (pick.show==wanted) return n;
            if (pick.probe<0) continue;
            const auto t=options[pick.probe].token;
            survey.submitted(t,now);
            survey.observe(t,weak(),now);
            survey.testify(t,say(pick.probe==wanted?v:Mute),now);
        }
        return 0;
    }
};
} // namespace

TEST(depth_recipe_is_measured_first_and_needs_three) {
    RecipeSurvey plain,told;
    told.tell(RecipeSurvey::recipe());
    CHECK(told.survey.expecting());
    told.now+=80;
    CHECK(told.survey.choose(told.options,told.now,true).probe==2);
    const int a=plain.opens(2),b=told.opens(2);
    std::printf("    shown at measurement %d without the recipe, %d with it\n",a,b);
    CHECK(a>=12 && b && b<=7);
    // The others keep five.
    RecipeSurvey other;
    other.tell(RecipeSurvey::recipe());
    for (int i=0;i<4;++i) other.measure(other.weak(),Yes,80,0);
    CHECK(other.survey.track(other.token(0)) && !other.survey.track(other.token(0))->shown(other.now));
    other.measure(other.weak(),Yes,80,0);
    CHECK(other.survey.track(other.token(0))->shown(other.now));
}

TEST(depth_recipe_leaves_turns_to_the_others) {
    RecipeSurvey s;
    s.tell(RecipeSurvey::recipe());
    std::array<int,3> turns{};
    for (int i=0;i<60;++i) {
        s.now+=80;
        const auto pick=s.survey.choose(s.options,s.now,true);
        if (pick.probe<0) continue;
        ++turns[size_t(pick.probe)];
        s.survey.submitted(s.options[pick.probe].token,s.now);
    }
    CHECK_MSG(turns[2]>=20 && turns[0]>=8 && turns[1]>=8,"%d %d %d",turns[0],turns[1],turns[2]);
}

TEST(depth_recipe_with_two_matches_leaves_turns_to_the_others) {
    RecipeSurvey s;
    auto twin=s.options[2];             // a shadow or reflection of the same size
    twin.scene.depth=103;
    twin.token=0;
    s.options.push_back(twin);
    s.tell(RecipeSurvey::recipe());
    std::array<int,4> turns{};
    for (int i=0;i<120;++i) {
        s.now+=61;                      // quicker than the 75 ms between two looks at one source
        const auto pick=s.survey.choose(s.options,s.now,true);
        if (pick.probe<0) continue;
        ++turns[size_t(pick.probe)];
        s.survey.submitted(s.options[pick.probe].token,s.now);
    }
    CHECK_MSG(turns[0]>=20 && turns[1]>=20 && turns[2]>=20 && turns[3]>=20,"%d %d %d %d",turns[0],turns[1],turns[2],turns[3]);
}

TEST(depth_recipe_in_a_pool_leaves_turns_to_the_others) {
    // Another texture at every picture: a new token each time, the same line.
    RecipeSurvey s;
    s.options[2].heir=true;
    s.tell(RecipeSurvey::recipe());
    std::array<int,3> turns{};
    for (int i=0;i<120;++i) {
        s.now+=80;
        s.options[2].scene.depth=200+i%3;
        const auto pick=s.survey.choose(s.options,s.now,true);
        if (pick.probe<0) continue;
        ++turns[size_t(pick.probe)];
        s.survey.submitted(s.options[pick.probe].token,s.now);
    }
    CHECK_MSG(turns[0]>=20 && turns[1]>=20 && turns[2]>=40,"%d %d %d",turns[0],turns[1],turns[2]);
}

TEST(depth_recipe_is_dropped_when_the_picture_disagrees) {
    // No agreement in ten seconds.
    RecipeSurvey late;
    late.tell(RecipeSurvey::recipe());
    late.opens(2,Mute,120);
    CHECK(late.now<10000 && late.survey.expecting());
    late.opens(2,Mute,10);
    CHECK(!late.survey.expecting());
    for (int i=0;i<4;++i) CHECK(!late.measure(late.weak(),Yes,80,2));
    CHECK(late.measure(late.weak(),Yes,80,2));
    // One contradiction.
    RecipeSurvey wrong;
    wrong.tell(RecipeSurvey::recipe());
    wrong.measure(wrong.weak(),No,80,2);
    CHECK(!wrong.survey.expecting());
    // Upside down, when it was upright.
    RecipeSurvey turned;
    turned.tell(RecipeSurvey::recipe());
    turned.measure(turned.good(true),Mute,80,2);
    CHECK(!turned.survey.expecting());
    // Another source's troubles are not the recipe's.
    RecipeSurvey fine;
    fine.tell(RecipeSurvey::recipe());
    fine.measure(fine.good(true),No,80,0);
    CHECK(fine.survey.expecting());
}

TEST(depth_recipe_must_match_the_source) {
    const auto base=RecipeSurvey::recipe();
    for (int k=0;k<6;++k) {
        auto r=base;
        if (k==0) r.site=uint32_t(DepthSite::Present);
        if (k==1) r.format=55;
        if (k==2) r.reversed=0;
        if (k==3) r.width_ratio=500;
        if (k==4) r.samples=4;
        if (k==5) r={};
        RecipeSurvey s;
        s.tell(r);
        for (int i=0;i<4;++i) s.measure(s.weak(),Yes,80,2);
        CHECK_MSG(!s.survey.track(s.token(2))->shown(s.now),"%d",k);
    }
}

TEST(depth_recipe_is_learned_after_five_steady_seconds) {
    RecipeSurvey s;
    CHECK(!s.survey.learned(s.now).valid());
    for (int i=0;i<5;++i) s.measure(s.weak(),Yes,80,2);
    CHECK(s.shown() && !s.survey.learned(s.now).valid());
    for (int i=0;i<70;++i) s.measure(s.weak(),Yes,80,2);
    CHECK(s.survey.learned(s.now)==RecipeSurvey::recipe());
    // A lasting loss is not a steady source.
    s.survey.reset();
    CHECK(!s.survey.learned(s.now).valid());
}

TEST(recipe_channel_passes_both_ways_for_one_engine) {
    const LONG64 id=LONG64(GetTickCount64())<<16|GetCurrentProcessId();
    const auto a=RecipeSurvey::recipe();
    auto b=a;
    b.format=55;
    RecipeChannel engine;
    CHECK(!engine.attach(id));              // a sensor that does not know of it
    engine.offer(a,7);
    CHECK(!engine.reported(7).valid());
    RecipeChannel sensor;
    CHECK(sensor.create(id) && engine.attach(id) && engine.attach(id));
    CHECK(!sensor.offered(7).valid());
    engine.offer(a,7);
    CHECK(sensor.offered(7)==a && !sensor.offered(8).valid() && !sensor.offered(0).valid());
    sensor.report(b,7);
    CHECK(engine.reported(7)==b && !engine.reported(6).valid());
    engine.offer(b,8);
    CHECK(sensor.offered(8)==b && !sensor.offered(7).valid());
    auto odd=a;
    odd.samples=99;
    engine.offer(odd,9);
    CHECK(!sensor.offered(9).valid());
    sensor.close();
    engine.offer(a,10);                     // the mapping outlives the sensor
    engine.close();
    CHECK(!engine.attach(id));
}
