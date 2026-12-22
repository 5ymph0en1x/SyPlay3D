// The bridge fed by a Direct3D 12 game, read by the same engine.
#include "bridge12_for_tests.h"
#include "addon/depth_follow.h"
#include "apps/grid_diagnostics.h"
#include "bridge/depth_lifecycle_log.h"
#include "core/probe_colour.h"
#include <limits>

using namespace sj3d;
using namespace sj3d::test;

namespace {
std::vector<SignalPixel> signal_scene(int colour_shift=0,int depth_shift=0,unsigned light=180) {
    std::vector<SignalPixel> grid(kSignalWidth*kSignalHeight);
    for (int j=0;j<kSignalHeight;++j) for (int i=0;i<kSignalWidth;++i) {
        const auto rgb=((i+colour_shift)/10)%2 ? light*0x010101u : 0u;
        grid[j*kSignalWidth+i]={rgb,((i+depth_shift)/10)%2 ? .82f : .07f};
    }
    return grid;
}
SignalFrame original(uint64_t id,bool probe=true) {
    return {{2,17,5,true,false},id,id*10,3,1920,1080,28,0,2560,1440,probe};
}
}

namespace {
std::vector<LayerPoint> corner_scene(int colour,int depth,bool flip,bool reversed,bool horizontal) {
    std::vector<LayerPoint> grid(kProbeWidth*kProbeHeight);
    for (int y=0;y<kProbeHeight;++y) for (int x=0;x<kProbeWidth;++x) {
        const int position=horizontal ? y-120 : x;
        const bool inside=y>=110 && x<90;
        const bool light=inside && position>=colour;
        const bool near_edge=inside && position>=depth;
        grid[y*kProbeWidth+x].whole=light ? 0x0080d0f0 : 0x00101010;
        grid[((flip ? kProbeHeight-1-y : y)*kProbeWidth)+x].depth=near_edge==reversed ? .9f : .1f;
    }
    return grid;
}
}

TEST(bridge12_corner_distinguishes_motion_native_alpha_and_static_in_screen_coordinates) {
    auto history=std::make_unique<CornerObserver>();
    for (bool flip:{false,true}) for (bool reversed:{false,true}) for (bool horizontal:{false,true}) {
        DepthSignals s;
        s.generation=3; s.resource=7; s.token=5; s.flip=flip;
        const auto run=[&](int colour,int depth,bool mask=false) {
            s.picture+=10; s.tick+=80;
            auto grid=corner_scene(colour,depth,flip,reversed,horizontal);
            if (mask) for (int y=120;y<180;++y) for (int x=0;x<80;++x)
                if ((horizontal ? y-120 : x)==colour) grid[y*kProbeWidth+x].extra=40u<<24;
            return history->observe(s,grid,reversed,mask,false);
        };
        history->reset();
        const auto first=run(20,20);
        CHECK(first.edges==(horizontal?78u:58u) && first.matched==first.edges &&
              first.cell()==(flip?1u:0x100u) && first.hint()==CornerSample::Unknown);
        const auto moving=run(23,23);
        CHECK(moving.reference==first.picture && moving.follow==first.edges &&
              !moving.fixed && moving.hint()==CornerSample::Scene);
        const auto still=run(23,23);
        CHECK(!still.changed && still.hint()==CornerSample::Unknown);
        const auto away=run(23,28);
        CHECK(!away.matched && away.hint()==CornerSample::Unknown);
        const auto hud=run(23,23);
        CHECK(hud.fixed==first.edges && !hud.follow && hud.hint()==CornerSample::Screen);
        const auto alpha=run(23,23,true);
        CHECK(alpha.alpha && !alpha.reference && alpha.covered==alpha.matched &&
              alpha.hint()==CornerSample::Masked);
        CHECK(!run(20,20).reference);
        CHECK(run(29,29).hint()==CornerSample::Unknown); // outside search
    }
}

TEST(bridge12_corner_gaps_fades_switches_and_ambiguous_evidence_stay_unknown) {
    auto history=std::make_unique<CornerObserver>();
    const auto a=corner_scene(20,20,false,true,false);
    const auto b=corner_scene(22,22,false,true,false);
    for (int fault=0;fault<11;++fault) {
        DepthSignals s;
        s.generation=1; s.resource=9; s.token=7; s.picture=1; s.tick=100;
        history->reset();
        history->observe(s,a,true,false,false);
        s.picture+=10; s.tick+=80;
        switch (fault) {
        case 0: ++s.generation; break;
        case 1: ++s.resource; break;
        case 2: ++s.token; break;
        case 3: s.flip=true; break;
        case 4: s.tick=201; break;
        case 5: s.tick=100; break;
        case 6: s.picture=1; break;
        case 7: history->reset(); break;
        case 8: CHECK(history->observe(s,a,true,false,true).blocked); ++s.picture; ++s.tick; break;
        case 9: CHECK(history->observe(s,{},true,false,false).blocked); ++s.picture; ++s.tick; break;
        default: break;
        }
        const auto row=history->observe(s,b,fault!=10,false,false);
        CHECK(!row.reference && !row.changed && row.hint()==CornerSample::Unknown);
    }
    // A missing depth stencil under a fixed colour cannot prove motion.
    auto invalid=corner_scene(22,20,false,true,false);
    for (auto& p:invalid) p.depth=std::numeric_limits<float>::quiet_NaN();
    DepthSignals s;
    s.generation=1; s.resource=9; s.token=7; s.picture=1; s.tick=100;
    history->reset();
    history->observe(s,invalid,true,false,false);
    ++s.picture; ++s.tick;
    const auto fresh=history->observe(s,b,true,false,false);
    CHECK(fresh.matched && !fresh.changed && fresh.hint()==CornerSample::Unknown);
    CornerSample mixed;
    mixed.reference=1; mixed.edges=mixed.matched=mixed.changed=30; mixed.fixed=mixed.follow=15;
    CHECK(mixed.hint()==CornerSample::Unknown);
    mixed.fixed=30; mixed.follow=0; mixed.blocked=true;
    CHECK(mixed.hint()==CornerSample::Unknown);
}

TEST(bridge12_follow_policy_never_changes_votes_or_inherits_another_route) {
    DepthSurvey survey;
    DepthFollow monitor;
    FrameWatch::Choice scene{};
    scene.depth=31;
    std::vector<DepthSurvey::Candidate> choices={{scene,DepthSite::AcrossQueuesSaved,true,true,0,8}};
    const auto plan=[&](uint64_t id,double time,bool eligible=true) {
        const auto pick=survey.choose(choices,time,true);
        return monitor.plan(survey.tracked(choices,0),eligible,pick.show==0,pick.probe==0,id,time);
    };
    CHECK(plan(1,10)==FollowMode::Off);
    const auto token=choices[0].token;
    LayerAnalysis good{},weak{};
    good.edges=weak.edges=250;
    good.flip_y=false; good.upright=.55f;
    weak.upright=.045f; weak.flipped=.002f;
    for (int i=0;i<3;++i) survey.observe(token,good,20.+80*i);
    CHECK(plan(2,180)==FollowMode::Admitted);
    survey.delivered(180);
    const auto* t=survey.observe(token,weak,190);
    CHECK(t && t->checking && !t->validated);
    CHECK(plan(3,190)==FollowMode::Maintain);
    CHECK(t->confirmed==180 && !t->validated && !t->votes.good());
    survey.observe(token,weak,200);
    CHECK(plan(4,200)==FollowMode::Maintain);
    CHECK(plan(6,210)!=FollowMode::Maintain);
    for (int i=0;i<3;++i) survey.observe(token,good,250.+80*i);
    CHECK(plan(7,410)==FollowMode::Admitted);
    survey.delivered(410);
    CHECK(plan(8,2210)==FollowMode::Maintain);
    CHECK(plan(9,2710)!=FollowMode::Maintain);
    CHECK(!survey.track(token)->validated);
    choices[0].queue=45;
    CHECK(plan(10,2720)!=FollowMode::Maintain && choices[0].token!=token);
    CHECK(plan(11,2730,false)==FollowMode::Off);
}

TEST(bridge12_recovery_real_rejection_does_not_vote_or_extend_trust) {
    DepthSurvey survey;
    DepthFollow follow;
    auto history=std::make_unique<SignalHistory>();
    FrameWatch::Choice scene{};
    scene.depth=31;
    std::vector<DepthSurvey::Candidate> sources={{scene,DepthSite::AcrossQueuesSaved,true,true,0,8}};
    survey.choose(sources,0,true);
    const auto token=sources[0].token;
    auto observe=[&](double now,float score,bool usable=true) {
        LayerAnalysis a{};
        a.edges=600;
        a.upright=score;
        a.flipped=.002f;
        if (score>.5f) a.flip_y=false;
        const auto* t=survey.observe(token,a,now);
        follow.checked(*t,now,usable);
    };
    using M=FollowMode;
    uint64_t id=0;
    auto step=[&](double now,int offset,M expected) {
        const auto pick=survey.choose(sources,now,true);
        auto f=original(++id,pick.probe==0);
        f.tick=uint64_t(now);
        f.source.token=token;
        f.stamp=id*3;
        f.follow=follow.plan(survey.tracked(sources,0),true,pick.show==0,pick.probe==0,id,now,history->ready());
        CHECK_MSG(f.follow==expected,("at ms "+std::to_string(int(now))).c_str());
        if (pick.probe==0) survey.submitted(token,now);
        if (pick.show==0) survey.delivered(now);
        history->append(f,signal_scene(offset,offset,9));
        return history->motion().maintained;
    };
    for (int i=0;i<3;++i) observe(100*i,.6f);
    step(200,0,M::Admitted);
    observe(210,.04f);
    CHECK(!step(210,0,M::Maintain));
    follow.disarm();
    observe(220,.04f);
    observe(300,.04f);
    CHECK(survey.track(token)->rejected);
    CHECK(!step(300,0,M::Watch));
    observe(310,.11f,false);
    CHECK(!step(310,1,M::Watch));
    // Fresh evidence long after the last vote. No hold can cover this.
    observe(5200,.11f);
    for (int i=0;i<4;++i) CHECK(!step(5200+10*i,i,M::Search));
    CHECK(step(5240,4,M::Reacquire));
    CHECK(step(5250,4,M::Reacquire));
    CHECK(!step(5260,10,M::Reacquire));
    for (int i=0;i<3;++i) CHECK(!step(5270+10*i,11+i,M::Search));
    CHECK(step(5300,14,M::Reacquire));
    const auto* track=survey.track(token);
    CHECK(track->rejected && !track->validated && !track->votes.good() &&
          track->confirmed==200 && !survey.recent(5300));
    observe(5310,.11f,false);
    CHECK(!step(5310,15,M::Watch));
    for (int i=0;i<3;++i) observe(5400+i*100,.6f);
    step(5600,0,M::Admitted);
    CHECK(track->validated && !track->rejected);
}

TEST(bridge12_recovery_long_pan_then_stop_on_the_real_probe_schedule) {
    // Both branches receive the same probe results one original later.
    // Keep counting ordinary votes, even during a recovered interval.
    using M=FollowMode;
    for (bool enabled:{false,true}) {
        DepthSurvey survey;
        DepthFollow follow;
        auto history=std::make_unique<SignalHistory>();
        FrameWatch::Choice scene{};
        scene.depth=31;
        std::vector<DepthSurvey::Candidate> sources={{scene,DepthSite::AcrossQueuesSaved,true,true,0,8}};
        uint64_t token=0;
        unsigned probes=0,flat=0,entered=0,returned=0,depth=0;
        bool pending=false,live=false;
        for (int i=0;i<1200;++i) {
            const double now=10.+10*i;
            if (pending) {
                LayerAnalysis a{};
                a.edges=600;
                a.upright=probes<=3 || i>=1100 ? .60f : probes<=6 ? .04f : .11f;
                a.flipped=.002f;
                if (a.upright>.5f) a.flip_y=false;
                const auto* t=survey.observe(token,a,now);
                follow.checked(*t,now,true);
            }
            const auto pick=survey.choose(sources,now,true,survey.recent(now));
            const auto* t=survey.tracked(sources,0);
            token=t->token;
            pending=pick.probe==0;
            auto f=original(i+1,pending);
            f.stamp=i+1;
            f.source.token=token;
            f.follow=follow.plan(t,true,pick.show==0,pending,f.picture,now,enabled && history->ready());
            if (pending) { survey.submitted(token,now); ++probes; }
            if (pick.show==0) survey.delivered(now);
            else if (!pick.hold) survey.end_recovery();
            const int shift=std::clamp(i-150,0,300);
            history->append(f,signal_scene(shift,shift,9));
            if (f.follow==M::Maintain && !history->motion().maintained) follow.disarm();
            if (t->rejected) {
                CHECK(!t->validated && pick.show<0);
                if (history->motion().maintained) {
                    CHECK(f.follow==M::Reacquire);
                    if (!live) ++entered;
                    live=true;
                    ++depth;
                } else {
                    ++flat;
                    if (live) ++returned;
                    live=false;
                }
            }
        }
        CHECK(survey.track(token)->validated);
        std::printf("    post-rejection %s: %u probes, %u flat, %u recovered, %u entries, %u relapses\n",
            enabled?"enabled":"baseline",probes,flat,depth,entered,returned);
        CHECK(enabled ? depth>600 && entered==1 && !returned : flat>600 && !depth);
    }
}

TEST(bridge12_recovery_conflicting_surfaces_require_a_new_admission) {
    auto h=std::make_unique<SignalHistory>();
    for (bool gap:{false,true}) {
        h->reset();
        for (int i=0;i<20;++i) {
            auto f=original(i+1+(gap && i?2:0),false);
            f.stamp=i+1;
            f.follow=i==0 || i==10 ? FollowMode::Admitted :
                h->ready()?FollowMode::Reacquire:FollowMode::Search;
            const int shift=i<10?std::max(0,i-1):i-10;
            auto grid=signal_scene(shift,shift,9);
            if (i>0 && i<10) grid[30*kSignalWidth+43-shift].z=.82f;
            h->append(f,grid);
            if (i>0 && i<10) CHECK(h->motion().result==FollowResult::Conflict);
            CHECK(h->motion().maintained==(i>=15));
        }
    }
}

TEST(bridge12_recovery_requires_its_own_chain_and_a_fresh_original_even_at_rest) {
    auto h=std::make_unique<SignalHistory>();
    using M=FollowMode;
    for (int fault=0;fault<23;++fault) {
        h->reset();
        for (int i=0;i<=5;++i) {
            auto f=original(i+1,i==3);
            f.stamp=i+1;
            f.follow=i==0 ? M::Admitted : i==5 ? M::Reacquire : M::Search;
            if (!i && fault==0) f.follow=M::Watch;
            if (i==3 && fault==1) f.follow=M::Watch;
            if (i==3 && fault==2) h->reset();
            auto grid=signal_scene(i,i,9);
            if (i==5) switch (fault) {
            case 3: ++f.source.token; break;
            case 4: ++f.source.resource; break;
            case 5: ++f.source.epoch; break;
            case 6: ++f.generation; break;
            case 7: ++f.width; break;
            case 8: ++f.dw; break;
            case 9: ++f.picture; break;
            case 10: f.tick+=100; break;
            case 11: f.source.flip=true; break;
            case 12: f.source.reversed=false; break;
            case 13: f.stamp=0; break;
            case 14: --f.stamp; break;
            case 15: f.stamp=2; break;
            case 16: grid=signal_scene(5,4,9); break;
            case 17: grid=signal_scene(4,5,9); break;
            case 18: grid=signal_scene(4,4,0); break;
            case 19: for (auto& p:grid) p.rgb|=0xff000000; break;
            case 20: ++f.space; break;
            case 21: ++f.format; break;
            case 22: f.follow=M::Search; break;
            }
            h->append(f,grid);
            CHECK(!h->motion().maintained);
        }
    }
    for (int i=0;i<22;++i) {
        auto f=original(i+1,false);
        if (!i) h->reset();
        f.stamp=i+1;
        f.follow=!i?M::Admitted:i<=4?M::Search:M::Reacquire;
        const int offset=std::min(i,5);
        h->append(f,signal_scene(offset,offset,9+std::max(0,i-18)));
        CHECK(h->motion().maintained==(i>=5 && i<=20));
    }
}

TEST(bridge12_follow_coincident_motion_not_stationary_menu_or_stale_depth) {
    auto history=std::make_unique<SignalHistory>();
    const auto first=signal_scene();
    const auto aligned=signal_scene(1,1,6);
    const auto next=signal_scene(2,2,6);
    const auto step=[&](uint64_t id,FollowMode mode,const auto& grid) {
        auto frame=original(id,false);
        frame.follow=mode;
        history->append(frame,grid);
        return history->motion().maintained;
    };
    for (int fault=0;fault<19;++fault) {
        history->reset();
        step(1,FollowMode::Admitted,first);
        auto f=original(2,false);
        f.follow=FollowMode::Maintain;
        auto pixels=aligned;
        switch (fault) {
            case 0: pixels=first; break;
            case 1: pixels=signal_scene(0,1,6); break;
            case 2: pixels=signal_scene(1,0,6); break;
            case 3: pixels=signal_scene(1,1,0); break;
            case 4: ++f.source.token; break;
            case 5: ++f.source.resource; break;
            case 6: ++f.source.epoch; break;
            case 7: ++f.generation; break;
            case 8: f.source.flip=true; break;
            case 9: f.source.reversed=false; break;
            case 10: ++f.dw; break;
            case 11: ++f.space; break;
            case 12: ++f.picture; break;
            case 13: f.tick=111; break;
            case 14: for (auto& p:pixels) p.rgb|=0xff000000u; break;
            case 15: for (auto& p:pixels) p.z=std::numeric_limits<float>::quiet_NaN(); break;
            case 16: for (int i=0;i<kSignalWidth*kSignalHeight;++i)
                         if (i%kSignalWidth>36) pixels[i]=first[i];
                     break;
            case 17: // Only half of the boundaries actually moved.
                for (int y=0;y<kSignalHeight;++y) for (int x=0;x<kSignalWidth;++x)
                    if ((x/10)%2) pixels[y*kSignalWidth+x].z=first[y*kSignalWidth+x].z;
                break;
            case 18: // A changed colour view invalidates the association.
                ++f.format;
                break;
        }
        history->append(f,pixels);
        CHECK(!history->motion().maintained);
        CHECK(!step(3,FollowMode::Maintain,next));
    }
    history->reset();
    step(1,FollowMode::Admitted,first);
    CHECK(step(2,FollowMode::Maintain,aligned));
    CHECK(step(3,FollowMode::Maintain,next));
    CHECK(!step(4,FollowMode::Watch,first));
    CHECK(!step(5,FollowMode::Maintain,aligned));
    // Both row conventions and both Z conventions must give the same result.
    for (bool reverse:{true,false}) for (bool flip:{true,false}) {
        history->reset();
        for (int shift=0;shift<=1;++shift) {
            auto f=original(shift+1,false);
            f.follow=shift?FollowMode::Maintain:FollowMode::Admitted;
            f.source.reversed=reverse;
            f.source.flip=flip;
            auto frame=aligned;
            for (int y=0;y<kSignalHeight;++y) for (int x=0;x<kSignalWidth;++x) {
                const bool foreground=((y+shift)/9)%2!=0;
                frame[y*kSignalWidth+x].z=foreground==reverse?.8f:.07f;
                frame[(flip?kSignalHeight-1-y:y)*kSignalWidth+x].rgb=foreground?0x0a0a0a:0;
            }
            history->append(f,frame);
        }
        CHECK(history->motion().maintained);
    }
}

TEST(bridge12_follow_same_input_comparison_with_current_survey) {
    // The survey sees exactly the same observations in both paths.
    // Count depth-bearing original submissions, never infer display times.
    DepthSurvey survey;
    DepthFollow follow;
    auto h=std::make_unique<SignalHistory>();
    FrameWatch::Choice scene{};
    scene.depth=33;
    std::vector<DepthSurvey::Candidate> options={{scene,DepthSite::AcrossQueuesSaved,true,true,0,1}};
    survey.choose(options,0,true);
    const auto token=options[0].token;
    LayerAnalysis good{},dim{};
    good.edges=dim.edges=600;
    good.flip_y=false; good.upright=.65f;
    dim.upright=.11f; dim.flipped=.008f;
    for (int i=0;i<3;++i) survey.observe(token,good,100.*i);
    unsigned old_flat=0,new_flat=0;
    for (unsigned i=0;i<25;++i) {
        const double now=1900.+i*10;
        if (i==1 || i==10 || i==18) survey.observe(token,dim,now);
        const auto pick=survey.choose(options,now,true);
        const auto mode=follow.plan(survey.tracked(options,0),true,pick.show>=0,pick.probe>=0,i+1,now);
        auto f=original(i+1,false);
        f.source.token=token;
        f.follow=mode;
        h->append(f,signal_scene(i,i,9));
        if (pick.show>=0) survey.delivered(now);
        else {
            ++old_flat;
            if (!h->motion().maintained) ++new_flat;
        }
    }
    CHECK(old_flat==15 && !new_flat && !survey.track(token)->validated);
    std::printf("    paired synthetic sequence: %u flat originals, with tracking %u (25 inputs)\n",old_flat,new_flat);
}

TEST(bridge12_follow_stamped_pair_is_released_only_after_its_own_motion_proof) {
    RouteTrace trace;
    RouteLog log;
    Pair12 b(L"motion_proof");
    CHECK(b.producer.start_signals());
    ComPtr<ID3D12CommandQueue> render;
    const D3D12_COMMAND_QUEUE_DESC desc{};
    check(b.game.device->CreateCommandQueue(&desc,IID_PPV_ARGS(&render)),"second direct queue");
    StampWriter12 stamps;
    ComPtr<ID3D12Resource> marker;
    constexpr auto state=D3D12_RESOURCE_STATE_COPY_DEST;
    std::vector<Picture12> frames;
    for (int shift=0;shift<7;++shift) {
        Picture12 p;
        for (auto v:signal_scene(shift,shift,shift?7:170)) {
            p.z.push_back(v.z);
            for (unsigned bit:{0,8,16}) p.rgba.push_back(uint8_t(v.rgb>>bit));
            p.rgba.push_back(255);
        }
        p.color=b.game.texture(kSignalWidth,kSignalHeight,DXGI_FORMAT_R8G8B8A8_UNORM,
            D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,p.rgba.data(),4,D3D12_RESOURCE_STATE_PRESENT);
        p.depth=b.game.texture(kSignalWidth,kSignalHeight,DXGI_FORMAT_R32_TYPELESS,
            D3D12_RESOURCE_FLAG_NONE,p.z.data(),4,state);
        p.depth_state=state;
        frames.push_back(std::move(p));
    }
    using M=FollowMode;
    const auto send=[&](uint64_t id,int index,M mode,bool probe,bool match,bool flat,bool hidden=false) {
        b.game.begin();
        const auto stamp=stamps.record(b.game.device.Get(),b.game.list.Get(),marker);
        b.game.run();
        b.game.finish();
        const auto& p=frames[index];
        const BridgeProducer12::Picture none{};
        const DepthProbe12 test{5,p.depth.Get(),state,true};
        const auto result=b.producer.publish(b.game.queue.Get(),p.c(),
            mode==M::Admitted || conditional(mode)?p.d():none,
            {id,int64_t(id)*10,true},Extra::None,{},0,probe?test:DepthProbe12{},render.Get(),
            {marker.Get(),stamp+unsigned(!match)},hidden,{2,17,5,true,false},5,mode,
            mode==M::Watch || (mode==M::Search && !probe)?p.d():none);
        CHECK_MSG(result==Publish::Done,b.producer.last_error().c_str());
        b.producer.finish();
        auto measured=b.producer.poll_probe();
        CHECK(measured.has_value()==(probe && match));
        BridgeFrame f;
        if (hidden && flat && !b.producer.inertia_requested()) CHECK(!b.consumer.acquire(b.engine.ctx.Get(),f,0));
        else if (flat) {
            CHECK(b.consumer.acquire(b.engine.ctx.Get(),f,kWait) && f.info.flat && f.info.frame_id==id);
            if (hidden) CHECK(f.info.relayed && !f.depth && !f.info.excluded_region);
            CHECK(bytes_of(b.engine,f.color.Get())==p.rgba);
        } else CHECK(b.shows(p,id,f) && !f.info.flat);
        return measured;
    };
    send(1,0,M::Admitted,true,true,false);
    send(2,1,M::Maintain,true,true,false,true);
    send(3,2,M::Maintain,false,true,false);
    send(4,2,M::Maintain,false,true,true);
    send(5,3,M::Maintain,false,true,true);
    send(6,1,M::Watch,false,true,true);
    const auto observed=send(7,2,M::Off,true,true,true);
    CHECK(observed && observed->signals && observed->signals->reference==6 &&
          observed->signals->stable>0 && observed->signals->stable<1);
    send(8,0,M::Admitted,false,true,false);
    send(9,1,M::Maintain,true,false,true);
    send(10,2,M::Maintain,false,true,true);
    send(11,1,M::Watch,false,false,true);
    const auto rejected=send(12,2,M::Off,true,true,true);
    CHECK(rejected && rejected->signals && !rejected->signals->reference);
    send(13,0,M::Admitted,false,true,false);
    send(14,0,M::Maintain,true,true,true,true);
    CHECK(b.producer.maintained()==2 && b.producer.denied()==5 && b.producer.watched()==1);
    CHECK(b.producer.additional_pairs()==1);
    // Alternate the slow queue. Both receipts can complete in one tidy()
    // call. A rejected first readback must invalidate its successor, too.
    ComPtr<ID3D12Fence> gate;
    check(b.game.device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&gate)),"follow gate");
    for (uint64_t turn=1;turn<=3;++turn) {
        const auto first=turn==3 ? 50 : 20*turn;
        send(first,0,M::Admitted,false,true,false);
        b.game.begin();
        const auto stamp=stamps.record(b.game.device.Get(),b.game.list.Get(),marker);
        ComPtr<ID3D12Resource> next_marker;
        const auto next_stamp=stamps.record(b.game.device.Get(),b.game.list.Get(),next_marker);
        b.game.run();
        b.game.finish();
        auto* slow=turn==1 ? render.Get() : b.game.queue.Get();
        check(slow->Wait(gate.Get(),turn),"delay one stamped copy");
        const auto attempt=[&](uint64_t i) {
            const auto& p=frames[i];
            // In the third batch both markers read back correctly but
            // the second original reuses an already consumed write.
            const Stamp12 receipt=i==2 && turn!=3 ? Stamp12{next_marker.Get(),next_stamp} :
                Stamp12{marker.Get(),stamp+unsigned(turn==2 && i==1)};
            return b.producer.publish(b.game.queue.Get(),p.c(),p.d(),{first+i,1,true},
                Extra::None,{},0,{},render.Get(),receipt,
                false,{2,17,5,true,false},5,M::Maintain);
        };
        const auto a=attempt(1),c=attempt(2),busy=attempt(3);
        BridgeFrame f;
        const bool early=b.consumer.acquire(b.engine.ctx.Get(),f,0);
        check(gate->Signal(turn),"release stamped copy");
        CHECK(!early && a==Publish::Done && c==Publish::Done && busy==Publish::Busy);
        b.producer.finish();
        if (turn==1) CHECK(b.shows(frames[2],first+2,f) && !f.info.flat);
        else CHECK(b.consumer.acquire(b.engine.ctx.Get(),f,kWait) && f.info.flat && f.info.frame_id==first+2);
    }
    CHECK(b.producer.maintained()==5 && b.producer.denied()==8);
    CHECK(b.producer.mismatches()==4 && b.producer.last_bad_picture()==52);
    CHECK(trace.create(b.consumer.producer_id()) && log.attach(b.consumer.producer_id()));
    b.producer.observe_receipts(trace);
    const auto generation=b.consumer.engine_generation();
    trace.frame(generation,60);
    trace.begin(60,17,5,DepthSite::AcrossQueuesSaved,true,2,1);
    send(60,0,M::Admitted,false,true,false);
    for (int i=0;i<4;++i) send(61+i,i,M::Search,i==2,true,true);
    CHECK(b.producer.ready_to_recover());
    send(65,4,M::Reacquire,true,true,false);
    send(66,4,M::Reacquire,false,true,false);
    send(67,5,M::Reacquire,true,false,true);
    CHECK(!b.producer.ready_to_recover());
    send(68,6,M::Reacquire,false,true,true);
    CHECK(b.producer.searched()==4 && b.producer.recovered()==2 && b.producer.refused()==2);
    CHECK(b.producer.mismatches()==5 && !b.game.complaints());
    std::string events;
    CHECK(!log.drain(generation,[&](const RouteEvent& e){events+=e.report();}));
    CHECK(events.find("recovery-pass")!=events.npos && events.find("pair 67 receipt")!=events.npos);
    CHECK(events.find("action surface-proof exclusion 0 (65 ")!=events.npos);
    CHECK(events.find("searched 4 recovered 2 refused 2")!=events.npos);
    CHECK(events.find("still 1 preserved 0 replayed 1")!=events.npos);
    b.producer.finish();
    unsigned repeated=0;
    CHECK(!log.drain(generation,[&](const RouteEvent&){++repeated;}));
    CHECK(!repeated);
    b.consumer.inertia(true);
    send(70,0,M::Admitted,false,true,false);
    send(71,1,M::Maintain,true,false,true,true);
    CHECK(b.producer.relayed_trials()==1 && b.producer.mismatches()==6);
}

TEST(bridge12_signals_contrast_changes_while_depth_is_stable) {
    auto h=std::make_unique<SignalHistory>();
    const auto bright=signal_scene(),dark=signal_scene(0,0,5),flat=signal_scene(0,0,0);
    CHECK(!h->append(original(1),bright));
    const auto a=h->append(original(2),dark);
    const auto b=h->append(original(3),flat);
    const auto c=h->flush();
    CHECK(a && b && c && !h->flush());
    if (!a || !b || !c) return;
    CHECK(a->current>.99f && a->before<0 && a->after==0 && !a->reference);
    CHECK(b->picture==2 && b->reference==1 && b->stable==1 && b->retained==1);
    CHECK(b->brightness<a->brightness && b->contrast<a->contrast && b->at_edges==5);
    CHECK(b->relative>.99f && b->current==0 && c->relative==0 && c->after<0);
    CHECK(b->report().find("Depth geometry:")==std::string::npos);
    CHECK(c->report().find("colour[-1/0/+1] 0.000/0.000/NA")!=std::string::npos);
}

TEST(bridge12_signals_use_real_adjacent_colours_and_distinguish_dephasing) {
    for (const int offset:{-1,0,1}) {
        auto h=std::make_unique<SignalHistory>();
        for (int i=-1;i<=1;++i) {
            const auto g=signal_scene((i+1)*3,(offset+1)*3);
            const auto result=h->append(original(20+i,i==0),g);
            if (i<1) { CHECK(!result); continue; }
            CHECK(result && result->reference==19 && result->elapsed==10);
            if (!result) continue;
            CHECK(result->before==(offset==-1 ? 1.f : 0.f));
            CHECK(result->current==(offset==0 ? 1.f : 0.f));
            CHECK(result->after==(offset==1 ? 1.f : 0.f));
        }
    }
}

TEST(bridge12_signals_intrinsic_breaks_blanks_missing_frames_and_resets) {
    auto h=std::make_unique<SignalHistory>();
    const auto a=signal_scene(),b=signal_scene(0,5);
    h->append(original(4),a);
    const auto first=h->append(original(8),b);
    CHECK(first && first->after<0);
    const auto second=h->flush();
    CHECK(second && second->before<0 && second->reference==4 && second->elapsed==40);
    CHECK(second && second->stable<.6f && second->retained==0);
    for (unsigned change=0;change<8;++change) {
        h->reset();
        h->append(original(1),a);
        auto other=original(2);
        if (!change) ++other.generation;
        if (change==1) ++other.source.epoch;
        if (change==2) ++other.source.resource;
        if (change==3) ++other.source.token;
        if (change==4) ++other.width;
        if (change==5) other.source.reversed=false;
        if (change==6) other.tick+=1800;
        if (change==7) other.source.flip=true;
        h->append(other,a);
        const auto sample=h->flush();
        CHECK(sample && !sample->reference && sample->stable<0 && sample->retained<0);
        if (change<2 || change==4 || change==6) CHECK(sample && sample->before<0);
    }
    auto blank=a;
    for (auto& pixel:blank) pixel.z=0;
    h->reset();
    h->append(original(1),blank);
    h->append(original(2),blank);
    auto none=h->flush();
    CHECK(none && !none->edges && !none->occupied && none->stable<0 && none->current<0);
    for (auto& pixel:blank) pixel.z=std::numeric_limits<float>::quiet_NaN();
    h->append(original(3),blank);
    none=h->flush();
    CHECK(none && !none->edges && none->stable<0 && none->relative<0);
    h->append(original(4),a);
    CHECK(h->append(original(5),{}).has_value());
    CHECK(!h->flush());
}

TEST(bridge12_signals_sparse_depth_reference_and_native_overlay) {
    auto h=std::make_unique<SignalHistory>();
    auto grid=signal_scene();
    h->append(original(1),grid);
    for (uint64_t i=2;i<12;++i) {
        auto colour=original(i,false);
        colour.source.resource=colour.source.token=0;
        h->append(colour,grid);
    }
    h->append(original(12),grid);
    const auto r=h->flush();
    CHECK(r && r->reference==1 && r->elapsed==110 && r->stable==1 && r->before==1 && r->after<0);
    for (auto& p:grid) p.rgb|=0xff000000;
    h->append(original(13),grid);
    const auto s=h->flush();
    CHECK(s && s->current<0 && s->brightness<0 && s->relative<0 && s->retained==1);
}

TEST(bridge12_signals_identical_geometry_and_picture_with_observer) {
    Pair12 b(L"signals_preserve_picture");
    const auto p=picture12(b.game,320,180,51);
    const auto send=[&](uint64_t n,bool probe) {
        const auto q=probe ? DepthProbe12{5,p.depth.Get(),p.depth_state,true} : DepthProbe12{};
        const auto sent=b.producer.publish(b.game.queue.Get(),p.c(),p.d(),{n,1,true},
            Extra::None,{},0,q,nullptr,{},false,{1,12,5,true,false});
        CHECK(sent==Publish::Done);
        BridgeFrame frame;
        CHECK(b.shows(p,n,frame));
        b.game.finish();
        return b.producer.poll_probe();
    };
    const auto old=send(1,true);
    CHECK(b.producer.start_signals());
    SignalLog log;
    CHECK(log.attach(b.consumer.producer_id()));
    CHECK(!send(2,false));
    const auto fresh=send(3,true);
    CHECK(!send(4,false));
    b.producer.finish();
    CHECK(old && fresh && fresh->token==old->token);
    CHECK(old && !old->signals);
    CHECK(fresh && fresh->signals && fresh->signals->picture==3 && fresh->signals->token==5 &&
          fresh->signals->resource==12 && fresh->signals->after<0);
    if (old && fresh) {
        const auto& a=old->geometry;
        const auto& z=fresh->geometry;
        CHECK(a.edges==z.edges && a.upright==z.upright && a.flipped==z.flipped &&
              a.flip_y==z.flip_y && a.signature==z.signature && a.coverage==z.coverage &&
              a.normal_regions.mask==z.normal_regions.mask && a.inverted_regions.mask==z.inverted_regions.mask);
    }
    unsigned count=0;
    const auto gaps=log.drain(b.consumer.engine_generation(),[&](const DepthSignals& s){
        ++count;
        CHECK(s.picture==3 && s.resource==12 && s.token==5 && s.edges>0 && s.current>=0);
        std::printf("    %s\n",s.report().c_str());
    });
    CHECK(count==1 && !gaps && b.game.complaints()==0);
}

TEST(bridge12_signals_bounded_history_cost) {
    auto history=std::make_unique<SignalHistory>();
    const auto scene=signal_scene();
    LARGE_INTEGER hz,begin,end,copy;
    QueryPerformanceFrequency(&hz);
    QueryPerformanceCounter(&begin);
    for (int i=1;i<=500;++i) history->append(original(i,false),scene);
    QueryPerformanceCounter(&copy);
    unsigned count=0;
    for (int i=501;i<=1001;++i) if (history->append(original(i),scene)) ++count;
    QueryPerformanceCounter(&end);
    CHECK(count==500);
    std::printf("    signals CPU usec per original %.2f, with measurement %.2f\n",
        double(copy.QuadPart-begin.QuadPart)*2000/hz.QuadPart,
        double(end.QuadPart-copy.QuadPart)*2000/hz.QuadPart);
}

TEST(bridge12_signals_real_gpu_neighbours_after_flat_output) {
    Pair12 b(L"signals_temporal");
    CHECK(b.producer.start_signals());
    SignalLog log;
    CHECK(log.attach(b.consumer.producer_id()));
    const auto pixels=signal_scene();
    std::vector<float> z;
    for (const auto& p:pixels) z.push_back(p.z);
    const auto state=D3D12_RESOURCE_STATE_DEPTH_WRITE;
    const auto depth=b.game.texture(kSignalWidth,kSignalHeight,DXGI_FORMAT_D32_FLOAT,
                                    D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL,z.data(),4,state);
    const auto colour=[&](int shift) {
        std::vector<uint32_t> rgb;
        for (const auto& p:signal_scene(shift)) rgb.push_back(p.rgb|0xff000000);
        return b.game.texture(kSignalWidth,kSignalHeight,DXGI_FORMAT_R8G8B8A8_UNORM,
                              D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,rgb.data(),4,D3D12_RESOURCE_STATE_PRESENT);
    };
    auto aligned=colour(0),away=colour(4);
    for (uint64_t id=1;id<=5;++id) {
        // Warm up, then supply the colour that matches picture 3 at picture
        // 4 only. Picture 4 really is flat and owns no readable depth.
        const bool probe=id==1 || id==3;
        const auto color=id==4 ? aligned : away;
        const auto sent=b.producer.publish(b.game.queue.Get(),{color.Get(),D3D12_RESOURCE_STATE_PRESENT},
            {id==4?nullptr:depth.Get(),state},{id,1,true},Extra::None,{},0,
            probe?DepthProbe12{5,depth.Get(),state,true}:DepthProbe12{},nullptr,{},false,{1,22,5,true,false});
        CHECK(sent==Publish::Done);
        BridgeFrame frame;
        CHECK(b.consumer.acquire(b.engine.ctx.Get(),frame,kWait) && frame.info.flat==(id==4));
        b.game.finish();
        const auto result=b.producer.poll_probe();
        CHECK(result.has_value()==probe);
    }
    b.producer.finish();
    unsigned count=0;
    log.drain(b.consumer.engine_generation(),[&](const DepthSignals& s) {
        ++count;
        if (s.picture==3) {
            CHECK(s.before==0 && s.current==0 && s.after==1 && s.compared==s.edges);
            CHECK(s.reference==2 && s.retained==1 && s.stable==1);
            std::printf("    %s\n",s.report().c_str());
        } else CHECK(s.picture==1);
    });
    CHECK(count==2 && !b.game.complaints());
}

TEST(bridge12_signals_flip_uses_the_same_visible_contours) {
    auto h=std::make_unique<SignalHistory>();
    auto grid=signal_scene();
    for (int y=0;y<kSignalHeight;++y) for (int x=0;x<kSignalWidth;++x) {
        auto& p=grid[y*kSignalWidth+x];
        p.z=y<30 ? .1f : .45f;
        p.rgb=(kSignalHeight-y-1)<30 ? 0 : 0xffffff;
    }
    auto f=original(1);
    f.source.flip=true;
    h->append(f,grid);
    f.picture++;
    f.tick+=10;
    auto first=h->append(f,grid);
    CHECK(first && first->current==1 && first->after==1);
    const auto causal=h->current();
    CHECK(causal && causal->reference==1 && causal->at_edges==255 && causal->after<0);
    for (auto& p:grid) p.rgb|=0xff000000;
    f.picture++;
    f.tick+=10;
    auto masked=h->append(f,grid);
    CHECK(masked && !masked->compared && masked->current<0 && masked->after<0 && masked->stable==1);
    CHECK(masked && causal && masked->at_edges==causal->at_edges && masked->relative==causal->relative);
}

TEST(bridge12_lifecycle_distinct_mapping_overrun_and_generation) {
    DepthLifecycleLog out,in;
    GeometryLog scores;
    const auto id=(LONG64(GetCurrentProcessId())<<32)|0xfee8;
    CHECK(scores.create(id) && !in.attach(id));
    CHECK(out.create(id) && in.attach(id));
    DepthFrame f;
    f.generation=3;
    for (LONG64 i=0;i<DepthLifecycleLog::capacity+1;++i) out.push(f);
    f.generation=4;
    f.picture=77;
    f.surfaces[0].id=92;
    out.push(f);
    out.close();
    int n=0;
    const auto missed=in.drain(4,[&](const DepthFrame& entry) {
        ++n;
        CHECK(entry.picture==77 && entry.surfaces[0].id==92);
    });
    CHECK(missed==2 && n==1);
}

TEST(bridge12_lifecycle_measures_presented_originals_and_recurring_loss) {
    DepthHistory h;
    DepthFrame f;
    f.count=1;
    auto& b=f.surfaces[0];
    b.id=88;
    b.token=1;
    b.write=123;
    b.copy=123;
    b.alias=124;
    std::string log;
    const auto show=[&](const std::string& line){log+=line+"\n";};
    const auto submit=[&](uint64_t t,DepthDelivery kind) {
        f.tick=t;
        f.picture=t/10;
        f.delivery=kind;
        h.record(f);
    };
    submit(10,DepthDelivery::Flat);
    h.shown(1,10,false,show); // launch menu
    for (uint64_t t=20;t<=6000;t+=10) submit(t,DepthDelivery::Depth);
    h.shown(600,6000,true,show);
    f.probe=1;
    submit(6010,DepthDelivery::Private);
    f.probe=0;
    submit(6020,DepthDelivery::MissingCopy);
    submit(6030,DepthDelivery::Flat);
    submit(6040,DepthDelivery::Depth);
    h.shown(604,6040,true,show); // none of the intervening frames was shown
    CHECK(log.empty());
    f.feedback=601;
    f.state=GeometryState::Rejected;
    submit(6050,DepthDelivery::Flat);
    f.feedback=0;
    submit(6060,DepthDelivery::Destroy);
    b.id=89;
    submit(6070,DepthDelivery::Flat);
    h.shown(605,6050,false,show);
    CHECK(log.find("loss 1 shown 605")!=log.npos && log.find("result-for 601 rejected")!=log.npos);
    CHECK(log.find("picture 1 tick ")==log.npos && log.find("picture 607 ")==log.npos);
    CHECK(log.find("picture 601 tick 6010 private-probe")!=log.npos);
    CHECK(log.find("0/123/123/124/0")!=log.npos);
    h.shown(607,6070,false,show);
    submit(7000,DepthDelivery::Depth);
    h.shown(700,7000,true,show);
    CHECK(log.find("destroy | R88")!=log.npos && log.find("R89")!=log.npos);
    CHECK(log.find("duration_ms 950")!=log.npos);
    submit(7500,DepthDelivery::Depth);
    h.shown(750,7500,true,show);
    submit(20050,DepthDelivery::Flat);
    h.shown(2005,20050,false,show);
    h.finish(show);
    CHECK(log.find("interval_ms 14000")!=log.npos && log.find("still open")!=log.npos);
    log.clear();
    h.shown(2006,20060,false,show);
    h.finish(show);
    CHECK(log.empty());
}

TEST(bridge12_lifecycle_keeps_loss_and_recovery_after_detail_budget) {
    DepthHistory h;
    DepthFrame f;
    std::string log;
    for (unsigned i=1;i<=90;++i) {
        f.picture=i;
        f.tick=i*10;
        f.delivery=DepthDelivery::Reset;
        h.record(f);
        h.shown(i,f.tick,i==1 || i==80 || i==90,[&](auto line){log+=line;});
    }
    CHECK(log.find("recovery 1 shown 80")!=log.npos && log.find("loss 2 shown 81")!=log.npos &&
          log.find("recovery 2 shown 90")!=log.npos);
}

TEST(bridge12_lifecycle_flicker_is_bounded) {
    DepthHistory h;
    int count=0;
    bool limited=false,summary=false;
    const auto log=[&](const std::string& line){
        ++count;
        if (line.find("rate limited")!=line.npos) limited=true;
        if (line.find("summary losses 100 open 1 recovered_ms 0-33 99 34-95 0 96-999 0 1000+ 0 total_ms 990 longest_ms 10")!=line.npos)
            summary=true;
    };
    DepthFrame f;
    for (unsigned i=1;i<=200;++i) {
        f.picture=i;
        f.tick=i*10;
        h.record(f);
        h.shown(i,f.tick,(i%2)==1,log);
    }
    h.finish(log);
    CHECK(limited && summary && count<=50);
}

TEST(bridge12_geometry_log_wrap_reconnect_and_reader_lifetime) {
    GeometryLog writer,reader;
    const auto id=(LONG64(GetCurrentProcessId())<<32)|0xfee1;
    CHECK(!reader.attach(id));
    CHECK(writer.create(id) && reader.attach(id));
    GeometrySample sample;
    sample.token=41;
    sample.generation=3;
    sample.upright=.75f;
    sample.state=GeometryState::Rechecking;
    sample.site=DepthSite::AcrossQueuesSaved;
    sample.tick=20;
    for (LONG64 i=1;i<=GeometryLog::capacity+5;++i) {
        sample.picture=i;
        writer.push(sample);
    }
    uint64_t count=0;
    const auto lost=reader.drain(3,[&](const GeometrySample& s) {
        CHECK(s.picture==6+count);
        ++count;
        const auto line=s.report(30);
        CHECK(line.find("Depth geometry: #41")!=std::string::npos);
        CHECK(line.find("upright 0.750")!=std::string::npos);
        CHECK(line.find("rechecking")!=std::string::npos);
        CHECK(line.find("age 10 ms")!=std::string::npos);
    });
    CHECK(lost==5 && count==GeometryLog::capacity);
    writer.push(sample);
    ++sample.generation;
    sample.token=42;
    writer.push(sample);
    writer.close();
    CHECK(reader.attach(id));
    count=0;
    CHECK(!reader.drain(4,[&](const GeometrySample& s){ CHECK(s.token==42); ++count; }));
    CHECK(count==1);
    CHECK(!reader.drain(4,[&](const GeometrySample&){ ++count; }));
    CHECK(count==1);
    CHECK(!reader.attach(id+1));
}

TEST(bridge12_geometry_log_regions_and_legacy_upgrade) {
    const auto id=(LONG64(GetCurrentProcessId())<<32)|0xfee3;
    GeometryLog reader,writer;
    GeometryChannel<GeometrySampleV1,1> previous;
    CHECK(previous.create(id) && reader.attach(id));
    GeometrySampleV1 old;
    old.token=55;
    previous.push(old);
    int seen=0;
    reader.drain(0,[&](const GeometrySample& s) {
        ++seen;
        CHECK(s.token==55 && !s.normal && s.report(0)==old.report(0));
    });
    CHECK(writer.create(id) && reader.attach(id));
    GeometrySample sample;
    sample.normal=0x184; sample.floor=.15f; sample.anchors=5; sample.early=1;
    sample.evidence=GeometryEvidence::Adaptive;
    writer.push(sample);
    reader.drain(0,[&](const GeometrySample& s) {
        ++seen;
        const auto line=s.report(0);
        CHECK(line.find("regions 184/000, evidence adaptive")!=std::string::npos);
        CHECK(line.find("regional floor 0.150, anchors 5, early 1")!=std::string::npos);
    });
    CHECK(seen==2);
}

TEST(bridge12_two_queues_stamp_rejects_an_unsubmitted_writer_and_its_probe) {
    RouteTrace tracker;
    RouteLog routes;
    Pair12 b(L"writer_stamp");
    CHECK(tracker.create(b.consumer.producer_id()) && routes.attach(b.consumer.producer_id()));
    b.producer.observe_receipts(tracker);
    const auto generation=b.consumer.engine_generation();
    tracker.frame(generation,1);
    tracker.begin(60,7,1,DepthSite::AcrossQueuesSaved,true,2,1);
    CHECK(b.producer.start_signals());
    SignalLog signals;
    CHECK(signals.attach(b.consumer.producer_id()));
    const auto p=picture12(b.game,64,36,23);
    ComPtr<ID3D12CommandQueue> render;
    ComPtr<ID3D12Resource> marker;
    const D3D12_COMMAND_QUEUE_DESC desc{};
    check(b.game.device->CreateCommandQueue(&desc,IID_PPV_ARGS(&render)),"render queue");
    StampWriter12 stamps;
    b.game.begin();
    const auto old=stamps.record(b.game.device.Get(),b.game.list.Get(),marker);
    b.game.run();
    b.game.begin();
    auto fresh=stamps.record(b.game.device.Get(),b.game.list.Get(),marker);
    CHECK(old && fresh && old!=fresh);
    const auto send=[&](uint64_t id) {
        return b.producer.publish(b.game.queue.Get(),p.c(),p.d(),{id,int64_t(id)*10,true},
            Extra::None,{},0,{id,p.depth.Get(),p.depth_state,true},render.Get(),{marker.Get(),fresh},false,{1,7,id,true,false},id);
    };
    // The writer is still being recorded. Previous bytes must not pass.
    BridgeFrame f;
    CHECK(send(1)==Publish::Done);
    CHECK(!b.consumer.acquire(b.engine.ctx.Get(),f,5));
    b.producer.finish();
    CHECK(!b.producer.poll_probe() && !b.producer.probing());
    CHECK(b.consumer.acquire(b.engine.ctx.Get(),f,kWait) && f.info.flat && f.info.frame_id==1);
    CHECK(b.producer.mismatches()==1 && b.producer.forced_flat()==1 && !b.producer.verified());
    CHECK(b.producer.last_bad_picture()==1);
    tracker.queues("stamp-mismatch");
    tracker.frame(generation,2);
    tracker.begin(60,7,2,DepthSite::AcrossQueuesSaved,true,2,1);
    unsigned observations=0;
    signals.drain(b.consumer.engine_generation(),[&](const DepthSignals&){++observations;});
    CHECK(!observations);
    b.game.run();
    b.game.finish();
    CHECK(send(2)==Publish::Done);
    b.producer.finish();
    CHECK(b.shows(p,2,f) && !f.info.flat && f.info.qpc==20);
    const auto result=b.producer.poll_probe();
    CHECK(result && result->token==2 && b.producer.verified()==1);
    tracker.destroy(60);
    std::vector<RouteEvent> receipts;
    CHECK(!routes.drain(generation,[&](const RouteEvent& e){ receipts.push_back(e); }));
    CHECK(receipts.size()==6);
    if(receipts.size()==6) {
        CHECK(!std::strcmp(receipts[1].action,"receipt-mismatch") && receipts[1].proof_picture==1);
        CHECK(receipts[2].token==1 && !receipts[2].proof_stamp);
        CHECK(!std::strcmp(receipts[4].action,"first-verified") && receipts[4].proof_picture==2);
        CHECK(receipts[5].token==2 && receipts[5].proof_stamp==fresh);
    }
    // A private recheck must not expose a flat picture, or the previous
    // metadata for the slot whose colour was just overwritten. Cycle
    // through more probes than there are slots before publishing again.
    for (uint64_t id=3;id<11;++id) {
        b.game.begin();
        fresh=stamps.record(b.game.device.Get(),b.game.list.Get(),marker);
        b.game.run();
        b.game.finish();
        CHECK(b.producer.publish(b.game.queue.Get(),p.c(),{},{id,int64_t(id)*10,true},
            Extra::None,{},0,{id,p.depth.Get(),p.depth_state,true},render.Get(),
            {marker.Get(),fresh},true)==Publish::Done);
        b.producer.finish();
        const auto probe=b.producer.poll_probe();
        CHECK(probe && probe->token==id);
        CHECK(!b.consumer.acquire(b.engine.ctx.Get(),f,0));
    }
    signals.drain(b.consumer.engine_generation(),[&](const DepthSignals& signal) {
        ++observations;
        CHECK(signal.picture==2 && signal.before<0);
    });
    CHECK(observations==1);
    // The writer still contains the bytes from the last private probe.
    // A new token cannot turn that old recording into a fresh frame.
    CHECK(send(11)==Publish::Done);
    b.producer.finish();
    CHECK(!b.producer.poll_probe() && b.producer.mismatches()==2);
    CHECK(b.consumer.acquire(b.engine.ctx.Get(),f,kWait) && f.info.flat && f.info.frame_id==11);
    b.game.begin();
    fresh=stamps.record(b.game.device.Get(),b.game.list.Get(),marker);
    b.game.run();
    b.game.finish();
    CHECK(send(12)==Publish::Done);
    b.producer.finish();
    CHECK(b.shows(p,12,f) && !f.info.flat);
    CHECK(b.game.complaints()==0);
}

TEST(bridge12_competing_private_probes_release_slots_without_exposing_flat_frames) {
    Pair12 b(L"private_probe");
    const auto p=picture12(b.game,64,36,23);
    ComPtr<ID3D12CommandQueue> render;
    const D3D12_COMMAND_QUEUE_DESC desc{};
    check(b.game.device->CreateCommandQueue(&desc,IID_PPV_ARGS(&render)),"render queue");
    BridgeFrame f;
    for (uint64_t id=1;id<=18;++id) {
        // Alternate between a foreign probe and a local one without
        // allocating a stamp. Each can reuse the other's slot after its fence.
        CHECK(b.producer.publish(b.game.queue.Get(),p.c(),{},{id,int64_t(id)*10,true},
            Extra::None,{},0,{id,p.depth.Get(),p.depth_state,true},
            id%2 ? render.Get() : nullptr,{},true)==Publish::Done);
        b.producer.finish();
        const auto probe=b.producer.poll_probe();
        CHECK(probe && probe->token==id);
        CHECK(!b.consumer.acquire(b.engine.ctx.Get(),f,0));
    }
    CHECK(b.producer.publish(b.game.queue.Get(),p.c(),p.d(),{19,190,true},
        Extra::None,{},0,{},render.Get())==Publish::Done);
    b.producer.finish();
    CHECK(b.shows(p,19,f) && !f.info.flat && b.game.complaints()==0);
}

TEST(bridge12_relay_current_colour_in_order_without_reusing_depth) {
    Pair12 b(L"relay_order");
    const auto a=picture12(b.game,64,36,13);
    const auto d=picture12(b.game,64,36,57);
    CHECK(b.producer.wanted() && !b.producer.inertia_requested());
    b.consumer.inertia(true);
    b.consumer.regional_depth(true);
    CHECK(b.producer.inertia_requested());
    FrameInfo next{3,30,true};
    next.relayed=true;
    CHECK(b.producer.publish(b.game.queue.Get(),d.c(),d.d(),next)==Publish::Failed);
    CHECK(b.send(a,1)==Publish::Done);
    BridgeFrame f;
    CHECK(b.shows(a,1,f));
    b.producer.finish();
    ComPtr<ID3D12CommandQueue> render;
    ComPtr<ID3D12Fence> gate;
    const D3D12_COMMAND_QUEUE_DESC desc{};
    check(b.game.device->CreateCommandQueue(&desc,IID_PPV_ARGS(&render)),"render queue");
    check(b.game.device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&gate)),"gate");
    check(render->Wait(gate.Get(),1),"delay depth");
    const auto stereo=b.producer.publish(b.game.queue.Get(),a.c(),a.d(),{2,20,true},
                                        Extra::None,{},0,{},render.Get());
    const auto colour=b.producer.publish(b.game.queue.Get(),d.c(),{},next);
    const bool early=b.consumer.acquire(b.engine.ctx.Get(),f,5);
    check(gate->Signal(1),"release depth");
    CHECK(stereo==Publish::Done && colour==Publish::Done && !early);
    b.producer.finish();
    CHECK(b.consumer.acquire(b.engine.ctx.Get(),f,kWait) && f.info.flat && f.info.relayed &&
          f.info.frame_id==3 && f.info.qpc==30 && !f.info.excluded_region && !f.depth);
    CHECK(bytes_of(b.engine,f.color.Get())==d.rgba);
    CHECK(b.send(a,4)==Publish::Done && b.shows(a,4,f) && !f.info.flat && !f.info.relayed);
    b.consumer.inertia(false);
    CHECK(!b.producer.inertia_requested());
    CHECK(b.producer.publish(b.game.queue.Get(),d.c(),{},next)==Publish::Failed);
    b.consumer.inertia(true);
    b.consumer.disconnect();
    CHECK(b.consumer.connect(b.engine.device.Get(),L"relay_order",b.err));
    CHECK(b.producer.wanted() && !b.producer.inertia_requested());
    CHECK(b.game.complaints()==0);
}

TEST(bridge12_relay_keeps_probe_depth_private) {
    Pair12 b(L"relay_probe");
    b.consumer.inertia(true);
    const auto p=picture12(b.game,64,36,23);
    ComPtr<ID3D12CommandQueue> render;
    const D3D12_COMMAND_QUEUE_DESC desc{};
    check(b.game.device->CreateCommandQueue(&desc,IID_PPV_ARGS(&render)),"render queue");
    BridgeFrame f;
    for (uint64_t id=1;id<=12;++id) {
        FrameInfo info{id,int64_t(id)*10,true};
        info.relayed=true;
        CHECK(b.producer.publish(b.game.queue.Get(),p.c(),{},info,
            Extra::None,{},0,{id,p.depth.Get(),p.depth_state,true},
            id%2 ? render.Get() : nullptr,{},true)==Publish::Done);
        b.producer.finish();
        const auto probe=b.producer.poll_probe();
        CHECK(probe && probe->token==id);
        CHECK(b.consumer.acquire(b.engine.ctx.Get(),f,kWait) && f.info.flat && f.info.relayed &&
              f.info.frame_id==id && !f.info.excluded_region);
        CHECK(bytes_of(b.engine,f.color.Get())==p.rgba);
    }
    CHECK(b.game.complaints()==0);
}

TEST(bridge12_two_queues_wait_for_both_copies_and_never_recycle_a_pending_pair) {
    Pair12 b(L"two_queues");
    const auto a=picture12(b.game,64,36,13);
    const auto d=picture12(b.game,64,36,57);
    ComPtr<ID3D12CommandQueue> render;
    ComPtr<ID3D12Fence> gate;
    const D3D12_COMMAND_QUEUE_DESC desc{};
    check(b.game.device->CreateCommandQueue(&desc,IID_PPV_ARGS(&render)),"render queue");
    check(b.game.device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&gate)),"gate");
    const auto send=[&](const Picture12& p,uint64_t id) {
        return b.producer.publish(b.game.queue.Get(),p.c(),p.d(),{id,int64_t(id)*10,true},
                                  Extra::None,{},0,{},render.Get());
    };
    BridgeFrame f;
    for (uint64_t i=1;i<=2;++i) {
        auto* slow=i==1 ? render.Get() : b.game.queue.Get();
        check(slow->Wait(gate.Get(),i),"delay one copy");
        const auto first=send(a,10*i);
        const auto second=send(d,10*i+1);
        const auto third=send(a,10*i+2);
        const auto switching=b.send(a,10*i+3);
        const bool early=b.consumer.acquire(b.engine.ctx.Get(),f,5);
        check(gate->Signal(i),"release the delayed copy");
        CHECK(first==Publish::Done && second==Publish::Done);
        CHECK(third==Publish::Busy && switching==Publish::Busy && !early);
        b.producer.finish();
        CHECK(b.shows(d,10*i+1,f) && f.info.qpc==int64_t(10*i+1)*10);
        CHECK(b.send(a,10*i+4)==Publish::Done && b.shows(a,10*i+4,f));
        b.producer.finish();
    }
    CHECK(b.game.complaints()==0);
}

TEST(bridge12_survey_candidates_without_showing_trials) {
    Pair12 b(L"survey12");
    auto corner=std::make_unique<CornerObserver>();
    CHECK(b.producer.start_signals());
    constexpr UINT w=320,h=180;
    std::vector<uint32_t> rgb(w*h);
    std::vector<float> z(w*h),other(w*h);
    for (UINT y=0;y<h;++y) for (UINT x=0;x<w;++x) {
        const bool post=y>=110 && x%32<13;
        z[y*w+x]=post?.08f:.002f;
        other[y*w+x]=y>=110 && (x+7)%32<13?.08f:.002f;
        rgb[y*w+x]=post?0xffcd9b5c:0xff14509b;
    }
    constexpr auto state=D3D12_RESOURCE_STATE_DEPTH_WRITE;
    const auto colour=b.game.texture(w,h,DXGI_FORMAT_R8G8B8A8_UNORM,
        D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,rgb.data(),4,D3D12_RESOURCE_STATE_PRESENT);
    const auto tex=[&](const auto& data) {
        return b.game.texture(w,h,DXGI_FORMAT_D32_FLOAT,D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL,
                              data.data(),4,state);
    };
    const auto a=tex(z),d=tex(other);
    for (uint64_t id=1;id<=4;++id) {
        auto* candidate=id==2?d.Get():a.Get();
        const auto sent=b.producer.publish(b.game.queue.Get(),{colour.Get(),D3D12_RESOURCE_STATE_PRESENT},
            {id==1?nullptr:a.Get(),state},{id,1,true},Extra::None,{},0,{id,candidate,state,true},
            nullptr,{},false,{1,21,id,true,false});
        CHECK(sent==Publish::Done && b.producer.probing());
        BridgeFrame frame;
        CHECK(b.consumer.acquire(b.engine.ctx.Get(),frame,kWait) && frame.info.flat==(id==1));
        if (id!=1) {
            const auto bytes=bytes_of(b.engine,frame.depth.Get());
            CHECK(bytes.size()==z.size()*4 && std::memcmp(bytes.data(),z.data(),bytes.size())==0);
        }
        b.game.finish();
        const auto result=b.producer.poll_probe();
        CHECK(result && result->token==id && result->geometry.edges>=100);
        if (result) {
            if (id>=3) {
                CHECK(result->signals);
                if (result->signals) {
                    const auto row=b.producer.inspect_corner(*corner,*result->signals,false);
                    CHECK(!row.blocked && row.picture==id && row.edges>100 && row.matched==row.edges);
                    CHECK(b.producer.inspect_corner(*corner,*result->signals,false).blocked);
                }
            }
            if (id==2) CHECK(!result->geometry.flip_y);
            else CHECK(result->geometry.flip_y==false);
        }
        CHECK(!b.producer.poll_probe());
    }
    CHECK(b.game.complaints()==0);
}

TEST(bridge12_picture_arrives_exact) {
    Pair12 b(L"test12_exact");
    BridgeFrame f;
    for (uint64_t id = 1; id < 20; ++id) {
        const Picture12 p = picture12(b.game, 64, 36, uint8_t(id));
        CHECK_MSG(b.send(p, id) == Publish::Done, "%s", b.producer.last_error().c_str());
        CHECK(b.shows(p, id, f));
        CHECK(f.info.qpc == int64_t(id) * 10 && f.info.reversed_depth && !f.info.flat);
        b.game.finish();
    }
    CHECK(b.game.complaints() == 0);
}

TEST(bridge12_every_depth_format) {
    Pair12 b(L"test12_formats");
    constexpr UINT w = 48, h = 32;
    BridgeFrame f;
    const Picture12 base = picture12(b.game, w, h, 3);
    std::vector<uint32_t> d24(size_t(w) * h);
    std::vector<uint16_t> d16(size_t(w) * h);
    for (size_t i = 0; i < d24.size(); ++i) {
        d24[i] = uint32_t(std::lround(double(base.z[i]) * 0xFFFFFF));
        d16[i] = uint16_t(std::lround(base.z[i] * 65535.0f));
    }
    struct Case {
        DXGI_FORMAT format;
        const void* pixels;
        UINT bytes;
        double within;
    };
    uint64_t id = 0;
    for (const Case& c : {Case{DXGI_FORMAT_R32_TYPELESS, base.z.data(), 4, 0.0},
                          Case{DXGI_FORMAT_D32_FLOAT_S8X24_UINT, base.z.data(), 4, 0.0},
                          Case{DXGI_FORMAT_R32G8X24_TYPELESS, base.z.data(), 4, 0.0},
                          Case{DXGI_FORMAT_D24_UNORM_S8_UINT, d24.data(), 4, 1e-7},
                          Case{DXGI_FORMAT_D16_UNORM, d16.data(), 2, 1e-5}}) {
        const auto state = D3D12_RESOURCE_STATE_DEPTH_READ |
                           D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        const auto depth = b.game.texture(w, h, c.format, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL,
                                          c.pixels, c.bytes, state);
        CHECK_MSG(b.producer.publish(b.game.queue.Get(), base.c(), {depth.Get(), state},
                                     {++id, 0, true}) == Publish::Done,
                  "%s", b.producer.last_error().c_str());
        CHECK(b.consumer.acquire(b.engine.ctx.Get(), f, kWait) && f.info.frame_id == id);
        const auto bytes = bytes_of(b.engine, f.depth.Get());
        double worst = 0;
        for (size_t i = 0; i < base.z.size(); ++i) {
            float v;
            std::memcpy(&v, &bytes[i * 4], 4);
            const double wanted = c.bytes == 2 ? d16[i] / 65535.0
                                  : c.within > 0 ? double(d24[i]) / 0xFFFFFF : base.z[i];
            worst = (std::max)(worst, std::abs(v - wanted));
        }
        CHECK_MSG(worst <= c.within, "format %d: %g", int(c.format), worst);
        b.game.finish();
    }
    CHECK(b.game.complaints() == 0);
}

TEST(bridge12_puts_the_games_textures_back) {
    // The game goes on as if nothing had happened: it uses them in the state it left
    // them in, and Direct3D's own checks find nothing to say.
    Pair12 b(L"test12_states");
    const Picture12 p = picture12(b.game, 64, 36, 5);
    CHECK(b.send(p, 1) == Publish::Done);
    b.game.begin();
    b.game.barrier(p.color.Get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
    b.game.barrier(p.depth.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE,
                   D3D12_RESOURCE_STATE_DEPTH_READ);
    b.game.run();
    b.game.finish();
    CHECK(b.game.complaints() == 0);
}

TEST(bridge12_idle_without_an_engine) {
    Game12 game;
    BridgeProducer12 producer;
    std::string err;
    CHECK_MSG(producer.open(game.device.Get(), L"test12_idle", err), "%s", err.c_str());
    const Picture12 p = picture12(game, 64, 36, 1);
    CHECK(!producer.wanted());
    CHECK(producer.publish(game.queue.Get(), p.c(), p.d(), {1, 0, true}) == Publish::Idle);
    Gpu engine = new_gpu();
    BridgeConsumer consumer;
    BridgeFrame f;
    CHECK(consumer.connect(engine.device.Get(), L"test12_idle", err));
    CHECK(producer.wanted());
    CHECK(producer.publish(game.queue.Get(), p.c(), p.d(), {2, 0, true}) == Publish::Done);
    CHECK(consumer.acquire(engine.ctx.Get(), f, kWait) && f.info.frame_id == 2);
    consumer.disconnect();
    CHECK(!producer.wanted());
    CHECK(producer.publish(game.queue.Get(), p.c(), p.d(), {3, 0, true}) == Publish::Idle);
    game.finish();
    CHECK(game.complaints() == 0);
}

TEST(bridge12_follows_a_resize_and_a_menu) {
    Pair12 b(L"test12_resize");
    BridgeFrame f;
    const Picture12 p = picture12(b.game, 64, 36, 1), q = picture12(b.game, 96, 54, 2);
    CHECK(b.send(p, 1) == Publish::Done && b.shows(p, 1, f));
    // A menu: no depth, no new textures.
    CHECK(b.producer.publish(b.game.queue.Get(), p.c(), {}, {2, 0, true}) == Publish::Done);
    CHECK(b.consumer.acquire(b.engine.ctx.Get(), f, kWait) && f.info.flat);
    CHECK(b.send(p, 3) == Publish::Done && b.shows(p, 3, f) && !f.info.flat);
    // The card is still busy with the old size when the new one comes.
    Publish r = Publish::Busy;
    for (int i = 0; i < 200 && r != Publish::Done; ++i, Sleep(5)) r = b.send(q, 4);
    CHECK(r == Publish::Done && b.shows(q, 4, f));
    b.game.finish();
    CHECK(b.game.complaints() == 0);
}

TEST(bridge12_a_late_card_never_holds_the_game) {
    Pair12 b(L"test12_late");
    const Picture12 p = picture12(b.game, 64, 36, 1);
    BridgeFrame f;
    CHECK(b.send(p, 1) == Publish::Done && b.shows(p, 1, f));
    ComPtr<ID3D12Fence> gate;
    check(b.game.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gate)), "gate");
    b.game.queue->Wait(gate.Get(), 1);          // the card stops here
    const uint64_t before = GetTickCount64();
    int done = 0, busy = 0;
    for (uint64_t id = 2; id < 40; ++id) {
        const Publish r = b.send(p, id);
        done += r == Publish::Done;
        busy += r == Publish::Busy;
    }
    CHECK_MSG(done >= 3 && done + busy == 38, "%d done, %d busy", done, busy);
    CHECK(GetTickCount64() - before < 1000);
    // The engine still has its picture, and the card catches up.
    CHECK(same(b.engine, f, Picture{{}, {}, p.rgba, p.z}));
    gate->Signal(1);
    b.game.finish();
    CHECK(b.consumer.acquire(b.engine.ctx.Get(), f, kWait) && f.info.frame_id > 2);
    CHECK(b.send(p, 100) == Publish::Done && b.shows(p, 100, f));
    b.game.finish();
    CHECK(b.game.complaints() == 0);
}

TEST(bridge12_depth_freed_by_the_game_at_once) {
    // The game waits for its own work only, then frees its depth: our copy of it is
    // still to come.
    Pair12 b(L"test12_freed");
    Picture12 p = picture12(b.game, 64, 36, 4);
    const std::vector<float> z = p.z;
    ComPtr<ID3D12Fence> gate;
    check(b.game.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gate)), "gate");
    b.game.queue->Wait(gate.Get(), 1);
    CHECK(b.send(p, 1) == Publish::Done);
    ID3D12Resource* const raw = p.depth.Detach();
    CHECK(raw->Release() > 0);                  // ours
    gate->Signal(1);
    BridgeFrame f;
    CHECK(b.consumer.acquire(b.engine.ctx.Get(), f, kWait));
    const auto depth = bytes_of(b.engine, f.depth.Get());
    CHECK(std::memcmp(depth.data(), z.data(), depth.size()) == 0);
    b.game.finish();
    raw->AddRef();
    b.producer.wanted();                        // tidies up
    CHECK(raw->Release() == 0);                 // given back
    CHECK(b.game.complaints() == 0);
}

TEST(bridge12_hdr_colour_and_clean_picture) {
    Pair12 b(L"test12_hdr");
    BridgeFrame f;
    const Picture12 p = picture12(b.game, 64, 36, 1, DXGI_FORMAT_R10G10B10A2_UNORM);
    const Picture12 clean = picture12(b.game, 64, 36, 9, DXGI_FORMAT_R10G10B10A2_UNORM);
    CHECK(b.producer.publish(b.game.queue.Get(), p.c(), p.d(), {1, 0, true}, Extra::Clean,
                             clean.c()) ==
          Publish::Done);
    CHECK(b.shows(p, 1, f));
    CHECK(f.color_format == DXGI_FORMAT_R10G10B10A2_UNORM);
    CHECK(f.clean && bytes_of(b.engine, f.clean.Get()) == clean.rgba);
    b.game.finish();
    CHECK(b.game.complaints() == 0);
}

TEST(bridge12_layer_is_only_read) {
    // An interface drawn apart, in a state that is not to be changed, with smaller copies
    // whose state nobody knows. What counts its alpha the other way round is turned.
    Pair12 b(L"test12_layer");
    CHECK(b.producer.start_signals());
    constexpr auto kReads = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
                            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    std::vector<uint8_t> bytes(64 * 36 * 4);
    for (size_t i = 0; i < bytes.size(); ++i) bytes[i] = uint8_t(i * 7);
    BridgeFrame f;
    uint64_t id = 0;
    for (const auto format : {DXGI_FORMAT_R8G8B8A8_TYPELESS, DXGI_FORMAT_R8G8B8A8_UNORM,
                              DXGI_FORMAT_B8G8R8A8_TYPELESS})
        for (const float empty : {0.0f, 1.0f}) {
            const auto layer = b.game.texture(64, 36, format,
                                              D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
                                              bytes.data(), 4, kReads);
            const Picture12 p = picture12(b.game, 64, 36, uint8_t(++id));
            CHECK_MSG(b.producer.publish(b.game.queue.Get(), p.c(), p.d(),
                                         {id, int64_t(id) * 10, true}, Extra::Layer,
                                         {layer.Get(), kReads}, empty,{id,p.depth.Get(),p.depth_state,true},
                                         nullptr,{},false,{1,19,id,true,false}) == Publish::Done,
                      "%s", b.producer.last_error().c_str());
            CHECK(b.shows(p, id, f));
            CHECK(f.layer && !f.clean);
            if (!f.layer) return;
            const auto got = bytes_of(b.engine, f.layer.Get());
            const bool bgr = format == DXGI_FORMAT_B8G8R8A8_TYPELESS;
            int wrong = 0;
            for (size_t i = 0; i < bytes.size(); i += 4) {
                wrong += got[i] != bytes[i + (bgr ? 2 : 0)] || got[i + 1] != bytes[i + 1] ||
                         got[i + 2] != bytes[i + (bgr ? 0 : 2)] ||
                         got[i + 3] != (empty > 0 ? 255 - bytes[i + 3] : bytes[i + 3]);
            }
            CHECK_MSG(wrong == 0, "format %d, empty %g: %d", int(format), empty, wrong);
            b.game.finish();
            const auto checked=b.producer.poll_probe();
            CHECK(checked && checked->token==id && checked->geometry.coverage>0);
        }
    // And a picture without any, right after.
    const Picture12 p = picture12(b.game, 64, 36, uint8_t(++id));
    CHECK(b.send(p, id) == Publish::Done && b.shows(p, id, f) && !f.layer);
    b.game.finish();
    CHECK(b.game.complaints() == 0);
}

TEST(bridge12_msaa_roundtrip_and_resize) {
    Pair12 b(L"test12_msaa");
    CHECK(b.producer.start_signals());
    const Picture12 p = picture12(b.game, 64, 36, 1);
    const D3D12_DESCRIPTOR_HEAP_DESC heap{D3D12_DESCRIPTOR_HEAP_TYPE_DSV,1};
    ComPtr<ID3D12DescriptorHeap> views;
    check(b.game.device->CreateDescriptorHeap(&heap,IID_PPV_ARGS(&views)), "DSV heap");
    auto handle = views->GetCPUDescriptorHandleForHeapStart();
    uint64_t id = 0;
    for (UINT n : {2u, 4u, 8u}) {
        D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS q{DXGI_FORMAT_D32_FLOAT_S8X24_UINT,n};
        check(b.game.device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS,&q,sizeof q),
              "MSAA support");
        if (!q.NumQualityLevels) { std::printf("    D3D12: %ux unavailable\n",n); continue; }
        std::printf("    D3D12: %ux\n",n);
        D3D12_CLEAR_VALUE clear{};
        clear.Format = q.Format;
        clear.DepthStencil.Depth = .375f;
        const auto depth = b.game.texture(64,36,q.Format,D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL,
                                          nullptr,0,D3D12_RESOURCE_STATE_DEPTH_WRITE,n,&clear);
        b.game.device->CreateDepthStencilView(depth.Get(),nullptr,handle);
        b.game.begin();
        b.game.list->ClearDepthStencilView(handle,D3D12_CLEAR_FLAG_DEPTH,.375f,0,0,nullptr);
        b.game.run();
        CHECK_MSG(b.producer.publish(b.game.queue.Get(),p.c(),{depth.Get(),D3D12_RESOURCE_STATE_DEPTH_WRITE},
                                     {++id,0,n==4},Extra::None,{},0,
                                     {n,depth.Get(),D3D12_RESOURCE_STATE_DEPTH_WRITE,n==4},
                                     nullptr,{},false,{1,20,n,n==4,false})==Publish::Done,
                  "%s",b.producer.last_error().c_str());
        BridgeFrame frame;
        CHECK(b.consumer.acquire(b.engine.ctx.Get(), frame, kWait));
        if (!frame.depth) return;
        CHECK(!frame.info.flat && frame.info.frame_id==id);
        const auto bytes = bytes_of(b.engine,frame.depth.Get());
        std::vector<float> wanted(64*36,.375f);
        CHECK(bytes.size()==wanted.size()*4 && !std::memcmp(bytes.data(),wanted.data(),bytes.size()));
        b.game.finish();
        const auto result=b.producer.poll_probe();
        CHECK(result && result->token==n && result->geometry.edges==0);
    }
    CHECK(id>0);
    CHECK(b.send(p,++id) == Publish::Done);
    BridgeFrame f;
    CHECK(b.shows(p,id,f));
    b.game.finish();
    CHECK(b.game.complaints()==0);
}

namespace {
std::unique_ptr<ProbeGrid> grid_fixture() {
    auto g=std::make_unique<ProbeGrid>();
    auto& t=g->tag;
    t={1,100,81,3,7,2,24,24,0,1,1920,1080,1920,1080};
    t.state=uint32_t(GeometryState::Validated);
    t.evidence=uint32_t(GeometryEvidence::Global);
    return g;
}
}

TEST(bridge12_grid_contrast_matches_real_measurement_and_exposes_a_displaced_edge) {
    auto g=grid_fixture();
    auto& t=g->tag;
    for(int flip:{0,1}) for(int reversed:{0,1}) for(int offset:{0,1}) for(int light:{0,5,80}) {
        t.flip=flip;
        t.reversed=reversed;
        t.alpha=1;
        const auto pattern=[](int x,int y){return ((x/15+y/19)%2)!=0;};
        for(int y=0;y<kProbeHeight;++y) for(int x=0;x<kProbeWidth;++x) {
            auto& p=g->pixels[y*kProbeWidth+x];
            p.whole=pattern(x,y)?light*0x010101u:0;
            p.extra=x<12?0x80000000u:0;
            const bool near_edge=pattern(x+offset,flip?kProbeHeight-1-y:y);
            p.depth=near_edge==bool(reversed)?.8f:.1f;
        }
        const auto a=analyse_layers(g->pixels,LayerSource::Alpha,reversed!=0,true);
        t.edges=a.edges;
        t.upright=a.upright;
        t.flipped=a.flipped;
        const auto c=compare_grid(*g);
        CHECK(c.matches(t) && c.supported(true));
        const RelativeVote vote(c,t.flip);
        if(!light) CHECK(!vote.aligned && !vote.spatial.sign);
        if(light && !offset) {
            CHECK(vote.aligned && vote.spatial.sign==(flip?-1:1));
            CHECK(vote.spatial.evidence==GeometryEvidence::Global);
            const auto outside=compare_grid(*g,true);
            CHECK(RelativeVote(outside,t.flip).aligned && outside.relative.edges<c.relative.edges);
        }
        if(offset) CHECK(!vote.aligned);
        CHECK(light>6 || c.at[0].absolute[flip]==0);
        if(!light) CHECK(c.margin(true,flip)==0);
        else if(offset) CHECK(c.margin(true,flip)<0 && c.at[GridComparison::Left].relative[flip]>.99f);
        else CHECK(c.margin(true,flip)>0 && c.at[0].relative[flip]>.99f);
        ++t.edges;
        CHECK(!c.matches(t));
    }
    for(auto& p:g->pixels) p.extra=0xff000000u;
    CHECK(!compare_grid(*g).supported());
}

TEST(bridge12_grid_channel_is_bounded_generation_scoped_and_drains_on_shutdown) {
    const auto id=(LONG64(GetCurrentProcessId())<<32)|GetTickCount();
    ProbeChannel writer,reader;
    CHECK(writer.create(id) && !writer.requested(2));
    CHECK(reader.attach(id,2) && writer.requested(2) && !writer.requested(3));
    auto g=grid_fixture(),scratch=grid_fixture();
    auto& t=g->tag;
    for(;t.picture<=12;++t.picture) writer.push(t,g->pixels);
    unsigned rows=0,gaps=0;
    CHECK(reader.drain(*scratch,[&](const ProbeGrid& row){
        CHECK(row.tag.picture==5+rows);
        ++rows;
    },[&]{++gaps;})==4);
    CHECK(rows==8 && gaps==1);
    reader.close();
    CHECK(!writer.requested(2));
    GridDiagnostics worker;
    CHECK(worker.start(id,3,{}));
    writer.push(t,g->pixels);
    t.generation=3;
    writer.push(t,g->pixels);
    ++t.picture;
    t.edges=1;
    writer.push(t,g->pixels);
    worker.close();
    std::string log;
    worker.flush([&](const std::string& line){log+=line+"\n";});
    CHECK(log.find("picture 13, tick 100")!=log.npos && log.find("margins unavailable")!=log.npos);
    CHECK(log.find("Depth relative: picture 13 tick 100")!=log.npos && log.find(" | both 0")!=log.npos);
    CHECK(log.find("checked 1, invalid 1, missed 0, saved 0")!=log.npos);
    CHECK(!writer.requested(3));
}

TEST(bridge12_grid_archive_is_opt_in_bounded_and_detects_corruption) {
    namespace fs=std::filesystem;
    const auto folder=fs::temp_directory_path()/
        ("SyPlay-grid-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    auto g=grid_fixture(),copy=grid_fixture();
    auto& t=g->tag;
    GridArchive archive;
    std::string log;
    const auto emit=[&](const std::string& line){log+=line+"\n";};
    archive.observe(*g,emit);
    CHECK(!archive.saved() && log.empty());
    const bool created=archive.open(folder);
    CHECK(created);
    if(!created) return;
    GridArchive duplicate;
    CHECK(!duplicate.open(folder));
    const auto observe=[&](uint64_t time,bool live,bool vote,bool dark=false){
        ++t.picture;
        t.tick=time;
        t.state=uint32_t(live?GeometryState::Validated:GeometryState::Sampling);
        t.evidence=uint32_t(vote?GeometryEvidence::Adaptive:GeometryEvidence::None);
        t.dark=dark;
        archive.observe(*g,emit);
    };
    observe(100,true,true);
    observe(220,true,true);
    observe(300,false,false,true);
    observe(400,false,false);
    ++t.token;
    observe(550,false,false);
    observe(1500,false,false);
    observe(3400,false,false);
    observe(3450,false,false);
    observe(3500,false,true);
    observe(3600,true,true);
    CHECK(log.find("last-refusal ")!=log.npos);
    CHECK(archive.saved()==9 && log.find("before ")!=log.npos && log.find("return ")!=log.npos);
    GridComparison c;
    const auto file=fs::directory_iterator(folder)->path();
    CHECK(GridArchive::read(file,*copy,c));
    { std::ofstream out(file,std::ios::binary|std::ios::app); out.put('x'); }
    CHECK(!GridArchive::read(file,*copy,c));
    fs::resize_file(file,16+sizeof(ProbeGrid));
    { std::fstream out(file,std::ios::binary|std::ios::in|std::ios::out);
      out.seekp(16+sizeof(ProbeTag)); out.put('x'); }
    CHECK(!GridArchive::read(file,*copy,c));
    for(unsigned i=0;i<60;++i) observe(3700+100*i,i%2==1,i%2==1);
    CHECK(archive.saved()==GridArchive::limit && log.find("session limit")!=log.npos);
    for(const auto& item:fs::directory_iterator(folder)) if(item.path().extension()==L".sjgrid") fs::remove(item.path());
    fs::remove(folder);
}

TEST(bridge12_grid_relative_outside_is_an_independent_measurement) {
    auto g=grid_fixture();
    for(unsigned flip:{0u,1u}) for(unsigned reversed:{0u,1u}) {
        g->tag.flip=flip;
        g->tag.reversed=reversed;
        for(int y=0;y<kProbeHeight;++y) for(int x=0;x<kProbeWidth;++x) {
            const bool edge=x>=165 && y>=150 && ((x/7+y/9)%2)!=0;
            g->pixels[y*kProbeWidth+x].whole=edge?0x050505u:0;
            g->pixels[(flip?kProbeHeight-1-y:y)*kProbeWidth+x].depth=edge==bool(reversed)?.8f:.1f;
        }
        const auto full=compare_grid(*g),outside=compare_grid(*g,true);
        CHECK(full.relative.edges>100 && full.at[0].absolute[flip]==0);
        CHECK(RelativeVote(full,flip).aligned);
        CHECK(!outside.relative.edges && !outside.supported(true));
        CHECK(relative_report(*g,full).ends_with(" | both 0"));
    }
    GridComparison c{};
    for(auto& response:c.at) { response.edges=300; response.relative[0]=.2f; }
    c.at[0].relative[0]=.45f;
    c.at[GridComparison::DownRight].relative[0]=.6f;
    CHECK(c.margin(true,0)>0 && c.margin(true,0,true)<0);
    c.at[GridComparison::UpLeft].edges=99;
    CHECK(c.supported() && !c.supported(true));
}

TEST(bridge12_route_changes_never_transfer_proof_or_repeat_stale_refusals) {
    const auto id=(LONG64(GetCurrentProcessId())<<32)|GetTickCount();
    RouteTrace tracker;
    RouteLog reader;
    CHECK(tracker.create(id) && reader.attach(id));
    tracker.frame(3,10);
    tracker.begin(0xdeadbeef,2,7,DepthSite::AcrossQueuesSaved,true,3,1);
    tracker.receipt(3,7,10,110,true,true);
    tracker.receipt(3,7,12,112,true,true);
    tracker.receipt(3,7,11,111,true,true);
    tracker.frame(3,13);
    tracker.refused(0xdeadbeef,2,"mixed depth submissions");
    tracker.queues("no-eligible-foreign",true);
    tracker.frame(3,14);
    tracker.begin(0xdeadbeef,2,8,DepthSite::AcrossQueuesSaved,true,3,1);
    tracker.receipt(3,7,13,113,true,true);
    tracker.receipt(2,8,14,114,true,true);
    tracker.refused(0xdeadbeef,2,"old failure");
    tracker.frame(3,15);
    tracker.prune([](uint64_t){return false;});
    std::vector<RouteEvent> seen;
    const auto drain=[&](uint32_t generation){
        seen.clear();
        CHECK(!reader.drain(generation,[&](const RouteEvent& e){seen.push_back(e);}));
    };
    drain(3);
    CHECK(seen.size()==6);
    if(seen.size()==6) {
        CHECK(seen[2].proof_picture==12 && seen[2].proof_stamp==112 && seen[2].mask==2);
        CHECK(!std::strcmp(seen[2].detail,"mixed depth submissions"));
        CHECK(!std::strcmp(seen[4].action,"verified-after-retirement") && seen[4].token==7);
        CHECK(!seen[5].mask && !seen[5].proof_stamp && seen[5].token==8);
        CHECK(seen[5].report().find("old failure")==std::string::npos);
    }
    tracker.begin(21,3,9,DepthSite::AcrossQueuesSaved,true,3,1);
    tracker.alternative(21,DepthSite::AcrossQueuesSaved,true,4);
    tracker.prune([](uint64_t){return false;});
    drain(3);
    CHECK(seen.size()==2 && !std::strcmp(seen[1].detail,"writer changed"));
    tracker.begin(21,3,10,DepthSite::Present,true,0,1);
    tracker.queues("no-draw");
    CHECK(tracker.known(10));
    tracker.frame(4,16);
    tracker.begin(21,3,11,DepthSite::Present,true,0,1);
    drain(4);
    CHECK(seen.size()==1 && seen[0].token==11 && !tracker.known(10));
}

TEST(bridge12_grid_eight_neighbours_agree_with_explicit_depth_translation) {
    auto g=grid_fixture();
    g->tag.alpha=1;
    g->tag.reversed=1;
    for(int y=0;y<kProbeHeight;++y) for(int x=0;x<kProbeWidth;++x) {
        auto& p=g->pixels[y*kProbeWidth+x];
        p.depth=((x/11+y/13)%2)?.9f:.05f;
        p.whole=(x*127u+y*77u)*0x10101u;
        p.extra=(x+y)%11?0u:0xff000000u;
    }
    const auto c=compare_grid(*g);
    constexpr int dx[]={0,-1,1,0,0,-1,1,-1,1},dy[]={0,0,0,-1,1,-1,-1,1,1};
    auto shifted=grid_fixture();
    for(int n=0;n<GridComparison::Count;++n) {
        *shifted=*g;
        for(int y=0;y<kProbeHeight;++y) for(int x=0;x<kProbeWidth;++x) {
            const int xx=std::clamp(x+dx[n],0,kProbeWidth-1),yy=std::clamp(y+dy[n],0,kProbeHeight-1);
            shifted->pixels[y*kProbeWidth+x].depth=g->pixels[yy*kProbeWidth+xx].depth;
        }
        const auto a=analyse_layers(shifted->pixels,LayerSource::Alpha,true,false);
        const auto b=compare_grid(*shifted).relative;
        CHECK(c.at[n].edges==uint32_t(a.edges) && c.at[n].absolute[0]==a.upright &&
              c.at[n].absolute[1]==a.flipped && c.at[n].relative[0]==b.upright &&
              c.at[n].relative[1]==b.flipped);
    }
    GridComparison diagonal=c;
    diagonal.relative.flip_y=false;
    diagonal.at[0].relative[0]=1;
    for(int i=1;i<GridComparison::Count;++i) diagonal.at[i].relative[0]=.6f;
    diagonal.at[GridComparison::DownLeft].relative[0]=1;
    CHECK(diagonal.margin(true,0)>0 && !RelativeVote(diagonal,0).aligned);
}

TEST(bridge12_wide_matches_clamped_translation_at_borders_and_both_orientations) {
    auto g=grid_fixture(),shift=grid_fixture();
    constexpr int W=kProbeWidth,H=kProbeHeight;
    for(int y=0;y<H;++y) for(int x=0;x<W;++x) {
        auto& p=g->pixels[y*W+x];
        p.depth=((x/11+y/13)%2)?.9f:.05f;
        p.whole=(x*127u+y*77u)*0x10101u;
        p.extra=(x+y)%11?0u:0xff000000u;
    }
    for(unsigned flip:{0u,1u}) {
        g->tag.flip=flip; g->tag.reversed=flip; g->tag.alpha=flip;
        WideGrid w;
        w.measure(*g);
        for(int dx:{-8,-1,0,1,7}) for(int dy:{-8,-3,0,1,8}) {
            *shift=*g;
            for(int y=0;y<H;++y) for(int x=0;x<W;++x)
                shift->pixels[y*W+x].depth=g->pixels[std::clamp(y+dy,0,H-1)*W+std::clamp(x+dx,0,W-1)].depth;
            for(int region=0;region<2;++region) {
                const auto c=compare_grid(*shift,region!=0);
                const auto& b=w.at(dx,dy);
                CHECK(b.count[region]>0 && b.count[region]==c.at[0].edges);
                CHECK(std::abs(b.sum[region]/b.count[region]-c.at[0].relative[flip])<1e-6f);
            }
        }
    }
    WidePeak peak;
    peak.consider(-1,7,30.f,100);
    CHECK(peak.wins(.31f) && !peak.wins(.30f));
    peak.consider(1,-2,0.f,99);
    CHECK(!peak.wins(.5f));
}

TEST(bridge12_assist_never_trains_or_bridges_dark_or_changed_tracks) {
    GridAssist a;
    auto g=grid_fixture();
    auto& t=g->tag;
    const auto trusted=t;
    t.state=uint32_t(GeometryState::Sampling);
    for(int i=0;i<4;++i) {
        ++t.picture;
        CHECK(!a.observe(t,true,true).anchor);
    }
    t.state=uint32_t(GeometryState::Uncertain);
    t.evidence=uint32_t(GeometryEvidence::Continuity);
    CHECK(!a.observe(t,true,true).anchor);
    t=trusted;
    ++t.picture;
    CHECK(a.observe(t,true,true).anchor==t.picture);
    t.state=uint32_t(GeometryState::Sampling);
    t.evidence=uint32_t(GeometryEvidence::None);
    const auto step=[&](bool local,bool wide) {
        ++t.picture; ++t.tick;
        return a.observe(t,local,wide);
    };
    CHECK(step(true,false).strict==0);
    CHECK(step(true,true).local==2);
    auto result=step(true,true);
    CHECK(result.first_local && !result.first_strict && result.strict==2);
    result=step(true,true);
    CHECK(!result.first_local && result.first_strict);
    CHECK(!step(true,true).first_strict);
    CHECK(!step(false,false).local);
    t.dark=1;
    CHECK(!step(true,true).anchor);
    t.dark=0;
    CHECK(!step(true,true).anchor);
    for(int i=0;i<8;++i) {
        a.gap();
        a.observe(trusted,true,true);
        t=trusted;
        t.state=uint32_t(GeometryState::Rejected);
        CHECK(step(true,true).strict==1);
        CHECK(step(true,true).strict==2);
        if(i==0) ++t.token;
        if(i==1) ++t.epoch;
        if(i==2) ++t.generation;
        if(i==3) ++t.resource;
        if(i==4) ++t.flip;
        if(i==5) ++t.site;
        if(i==6) t.tick=1;
        if(i==7) a.gap();
        CHECK(!step(true,true).anchor);
    }
    a.observe(trusted,true,true);
    t=trusted;
    t.state=uint32_t(GeometryState::Rejected);
    CHECK(step(true,true).local==1);
    CHECK(step(true,true).local==2);
    t.tick=trusted.tick+1800;
    CHECK(step(true,true).local==2);
}

TEST(bridge12_assist_counts_strict_phases_and_forgets_on_contradiction) {
    GridAssist a;
    auto g=grid_fixture();
    auto& t=g->tag;
    const auto trusted=t;
    const auto restart=[&]{
        a.gap();t=trusted;a.observe(t,true,true);
        t.state=uint32_t(GeometryState::Rejected);
        t.evidence=uint32_t(GeometryEvidence::None);
    };
    const auto step=[&](bool strict,bool quiet) {
        t.picture+=7;t.tick+=78;
        return a.observe(t,strict,strict,quiet);
    };
    // Every other sample is inconclusive, as measured on a still dark wall.
    restart();
    for(int i=0;i<40;++i) {
        const auto r=step(i%2==0,i%2!=0);
        CHECK(r.strict<3 && r.paced==(i%2==0 && i>=4));
    }
    CHECK(!step(false,false).paced);
    for(int i=0;i<3;++i)CHECK(step(true,false).paced==(i==2));
    // Quiet samples alone, or too few strict ones, never add up.
    restart();
    for(int i=0;i<40;++i)CHECK(!step(i%6==0,i%6!=0).paced);
    restart();
    step(true,false);step(true,false);
    t.tick+=1800;
    CHECK(!step(true,false).paced);
    restart();
    step(true,false);step(true,false);
    ++t.token;
    CHECK(!step(true,false).paced);

    const auto id=(LONG64(GetCurrentProcessId())<<32)|GetTickCount();
    BubbleChannel out,in;
    CHECK(out.create(id) && in.attach(id,trusted.generation));
    t=trusted;t.state=uint32_t(GeometryState::Rejected);t.evidence=0;
    const auto anchor=t.picture;t.picture+=9;
    CHECK(out.send(t,anchor,3) && out.send(t,anchor,1,true));
    CHECK(!out.send(t,anchor,2) && !out.send(t,anchor,0,false,true) && !out.send(t,anchor,0));
    CHECK(!out.send(t,0,3,true) && !out.send(trusted,anchor,3,true));
    std::vector<std::pair<uint32_t,uint64_t>> got;
    BubblePulse scratch;
    in.drain(scratch,[&](const BubblePulse& p){got.push_back({p.reply,p.anchor});},[]{});
    const std::vector<std::pair<uint32_t,uint64_t>> wanted{
        {BubblePulse::Strict,anchor},{BubblePulse::Still,anchor},{BubblePulse::Quiet,anchor},
        {BubblePulse::Quiet,anchor},{BubblePulse::Cancel,0},{BubblePulse::Cancel,0},{BubblePulse::Cancel,0}};
    CHECK(got==wanted);
}

TEST(bridge12_missing_grid_is_an_ordered_observation_gap) {
    const auto id=(LONG64(GetCurrentProcessId())<<32)|GetTickCount();
    ProbeChannel writer,reader;
    CHECK(writer.create(id) && reader.attach(id,2));
    auto g=grid_fixture(),scratch=grid_fixture();
    const auto first=writer.writer_cursor();
    writer.push(g->tag,g->pixels);
    writer.gap_if_unchanged(2,first);
    writer.gap_if_unchanged(3,writer.writer_cursor());
    writer.gap_if_unchanged(2,writer.writer_cursor());
    g->tag.picture=3;
    writer.push(g->tag,g->pixels);
    std::string sequence;
    const auto missed=reader.drain(*scratch,[&](const ProbeGrid& row){
        sequence+=std::to_string(row.tag.picture);
    },[&]{sequence+="!";});
    CHECK(sequence=="1!3" && missed==1);
}

TEST(bridge12_trust_log_separates_decision_time_from_submission_and_scene_reasons) {
    const auto id=(LONG64(GetCurrentProcessId())<<32)|GetTickCount();
    RouteTrace tracker;
    RouteLog reader;
    CHECK(tracker.create(id) && reader.attach(id));
    tracker.frame(3,10);
    tracker.begin(1,2,7,DepthSite::AcrossQueuesSaved,true,3,1);
    const TrustWindow prior{1801.,1900.125,GeometryState::Uncertain};
    const TrustWindow after{-1,-1,GeometryState::Sampling};
    tracker.observed(2,7,9,1800.,1840.,prior,after);
    tracker.observed(3,7,9,1800.,1840.,prior,prior);
    tracker.chosen(7,1840.,prior);
    tracker.frame(3,11);
    tracker.chosen(7,1900.250,after);
    tracker.chosen(7,1900.375,after);
    tracker.refused(1,2,RouteTrace::scene_reason(0,true,true));
    tracker.queues("no-eligible-foreign",true);
    std::vector<std::string> log;
    CHECK(!reader.drain(3,[&](const RouteEvent& e){log.push_back(e.report());}));
    CHECK(log.size()==4);
    if(log.size()==4) {
        CHECK(log[1].find("phase observe probe 9 submitted_ms 1800.000 decision_ms 1840.000")!=std::string::npos);
        CHECK(log[2].find("phase choose probe 0")!=std::string::npos);
        CHECK(log[2].find("deadline_ms 1900.125 after sampling")!=std::string::npos);
        CHECK(log[3].find("scene saved before clear")!=std::string::npos);
    }
    CHECK(!std::strcmp(RouteTrace::scene_reason(0,false,false),"no scene selected"));
    CHECK(!std::strcmp(RouteTrace::scene_reason(8,true,true),"resource excluded before scene choice"));
    CHECK(!RouteTrace::scene_reason(0,false,true));
}

// The card and the processor must read the same colour in every transport.
TEST(bridge12_probe_colour_matches_the_processor) {
    Game12 g;
    constexpr UINT w=kProbeWidth,h=kProbeHeight;
    std::vector<float> z(w*h,.25f);
    const auto depth=g.texture(w,h,DXGI_FORMAT_R32_TYPELESS,D3D12_RESOURCE_FLAG_NONE,z.data(),4,
                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    const auto check_space=[&](ColorSpace space,DXGI_FORMAT format,const void* pixels,UINT bytes,
                               const std::vector<uint32_t>& expected,int tolerance) {
        const auto colour=g.texture(w,h,format,D3D12_RESOURCE_FLAG_NONE,pixels,bytes,D3D12_RESOURCE_STATE_COMMON);
        Survey12 survey;
        g.begin();
        CHECK(survey.record(g.device.Get(),g.list.Get(),
            {7,depth.Get(),D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,true},colour.Get(),nullptr,nullptr,true,space));
        g.run();
        survey.submitted(g.value+1);
        g.finish();
        CHECK(survey.poll(g.fence.Get()).has_value());
        ProbeChannel game,engine;
        const LONG64 id=LONG64(GetCurrentProcessId())<<32|0x7001;
        CHECK(game.create(id) && engine.attach(id,3));
        DepthSignals s;
        s.generation=3; s.token=7; s.picture=2; s.resource=9; s.tick=100;
        ProbeTag tag;
        tag.picture=2; tag.tick=100; tag.resource=9; tag.token=7; tag.epoch=1; tag.generation=3;
        tag.format=tag.view=uint32_t(format); tag.width=tag.dw=w; tag.height=tag.dh=h;
        tag.state=uint32_t(GeometryState::Sampling);
        auto observer=std::make_unique<CornerObserver>();
        survey.inspect_corner(*observer,s,false,&game,tag);
        auto got=std::make_unique<ProbeGrid>();
        int received=0,worst=0;
        engine.drain(*got,[&](const ProbeGrid& grid){
            ++received;
            for (size_t i=0;i<w*h;++i) for (int c:{0,8,16})
                worst=std::max(worst,std::abs(int(grid.pixels[i].whole>>c&255)-int(expected[i]>>c&255)));
        },[]{});
        CHECK_MSG(received==1 && worst<=tolerance,"space %u: %d grids, worst %d",unsigned(space),received,worst);
    };
    std::vector<uint32_t> sdr(w*h),pq(w*h),want(w*h);
    std::vector<uint16_t> half(4*w*h);
    std::vector<uint32_t> scrgb(w*h);
    for (uint32_t i=0;i<w*h;++i) {
        sdr[i]=(i%256)|(i/256%256)<<8|(i*7%256)<<16|0xff000000u;
        pq[i]=(i%1024)|(i*3%1024)<<10|(i*5%1024)<<20|3u<<30;
        want[i]=probe_colour_pq10(pq[i]);
        // Finite positive halves from 2^-14 to just below 4.0, then negative.
        float v[3];
        for (int c=0;c<3;++c) {
            const uint32_t bits=0x0400+(i*(37+c))%0x4000;
            half[4*i+c]=uint16_t(bits);
            v[c]=std::ldexp(1.f+(bits&1023)/1024.f,int(bits>>10)-15);
        }
        if (i%9==0) { half[4*i]|=0x8000; v[0]=-v[0]; }
        half[4*i+3]=0x3c00;
        scrgb[i]=probe_colour(v[0],v[1],v[2],ColorSpace::ScRgb);
    }
    auto plain=sdr;
    for (auto& v:plain) v&=0xffffffu;
    check_space(ColorSpace::Sdr,DXGI_FORMAT_R8G8B8A8_UNORM,sdr.data(),4,plain,0);
    check_space(ColorSpace::Pq,DXGI_FORMAT_R10G10B10A2_UNORM,pq.data(),4,want,1);
    check_space(ColorSpace::ScRgb,DXGI_FORMAT_R16G16B16A16_FLOAT,half.data(),8,scrgb,1);
}

TEST(bridge12_probe_returns_geometry_and_witnesses) {
    Pair12 b(L"witnesses");
    const auto p=picture12(b.game,320,180,51);
    const auto send=[&](uint64_t n) {
        CHECK(b.producer.publish(b.game.queue.Get(),p.c(),p.d(),{n,1,true},Extra::None,{},0,
            {40+n,p.depth.Get(),p.depth_state,true})==Publish::Done);
        BridgeFrame frame;
        CHECK(b.shows(p,n,frame));
        b.game.finish();
    };
    const auto witnessed=[&](int ms) {
        std::optional<WitnessResult> r;
        for (const auto end=GetTickCount64()+ms;!r && GetTickCount64()<end;Sleep(1)) r=b.producer.poll_witness();
        return r;
    };
    send(1);
    CHECK(!b.producer.poll_witness());
    const auto geometry=b.producer.poll_probe();
    const auto reading=witnessed(1000);
    CHECK(geometry && geometry->token==41 && reading && reading->token==41);
    CHECK(reading && int(reading->reading.edges)==geometry->geometry.edges);
    send(2);
    CHECK(b.producer.poll_probe().has_value());
    b.producer.forget_witness();
    CHECK(!witnessed(100));
}

namespace {
ProbeTag scout_tag(const DepthResult12& r,DepthSite site) {
    ProbeTag t;
    t.picture=t.tick=t.resource=t.epoch=1; t.token=r.token; t.generation=5;
    t.format=t.view=28; t.width=320; t.height=180; t.dw=320; t.dh=180;
    t.state=uint32_t(GeometryState::Sampling); t.site=uint32_t(site);
    t.edges=uint32_t(r.geometry.edges); t.upright=r.geometry.upright; t.flipped=r.geometry.flipped;
    return t;
}
}
TEST(bridge12_scout_receives_every_site) {
    Pair12 b(L"scout");
    const auto p=picture12(b.game,320,180,51);
    const LONG64 id=(LONG64(GetCurrentProcessId())<<20)+77;
    ScoutChannel sensor,engine;
    CHECK(sensor.create(id) && engine.attach(id,5));
    auto scratch=std::make_unique<ProbeGrid>();
    for (uint32_t site=0;site<=uint32_t(DepthSite::AcrossQueuesSaved);++site) {
        // No depth signals here: only a measurement.
        CHECK(b.producer.publish(b.game.queue.Get(),p.c(),p.d(),{site+1,1,true},Extra::None,{},0,
            {40+site,p.depth.Get(),p.depth_state,true})==Publish::Done);
        BridgeFrame frame;
        CHECK(b.shows(p,site+1,frame));
        b.game.finish();
        const auto r=b.producer.poll_probe();
        CHECK(r && !r->signals);
        if (!r) continue;
        b.producer.scout(sensor,scout_tag(*r,DepthSite(site)));
        unsigned got=0;
        engine.drain(*scratch,[&](const ProbeGrid& g){
            got+=g.tag.site==site && g.tag.token==40+site && g.tag.reversed && compare_grid(g).matches(g.tag);
        },[]{});
        CHECK_MSG(got==1,"site %u: %u",site,got);
    }
}
TEST(bridge12_scout_is_silent_when_not_asked) {
    Pair12 b(L"scout_silent");
    const auto p=picture12(b.game,320,180,51);
    const LONG64 id=(LONG64(GetCurrentProcessId())<<20)+78;
    ScoutChannel sensor,engine;
    CHECK(sensor.create(id));
    CHECK(b.producer.publish(b.game.queue.Get(),p.c(),p.d(),{1,1,true},Extra::None,{},0,
        {40,p.depth.Get(),p.depth_state,true})==Publish::Done);
    BridgeFrame frame;
    CHECK(b.shows(p,1,frame));
    b.game.finish();
    const auto r=b.producer.poll_probe();
    CHECK(r.has_value());
    if (r) b.producer.scout(sensor,scout_tag(*r,DepthSite::Present));
    CHECK(!sensor.writer_cursor());
    CHECK(engine.attach(id,6));                         // another engine's session
    if (r) b.producer.scout(sensor,scout_tag(*r,DepthSite::Present));
    CHECK(!sensor.writer_cursor());
}
