#include "apps/decision_replay.h"
#include "addon/depth_survey.h"
#include "check.h"
#include <sstream>

using namespace sj3d;

TEST(decisions_three_distinct_matches_in_a_bounded_window) {
    for (unsigned width=3;width<=5;++width) {
        for (unsigned pattern=0;pattern<256;++pattern) {
            DepthVotes votes;
            votes.reset(true);
            for (unsigned i=0;i<8;++i) {
                if (!(pattern&(1u<<i))) {
                    votes.ambiguous(1,500,0,.2f,.04f);
                    CHECK(!votes.good());
                    continue;
                }
                int hits=0;
                for (unsigned j=0;j<=i && j<width;++j) hits+=int((pattern>>(i-j))&1u);
                const bool ready=votes.positive(i*90.,width);
                CHECK(ready==(hits>=3));
                if (ready) break;
            }
        }
    }
    DepthVotes votes;
    votes.reset(true);
    votes.positive(0);
    votes.positive(300);
    CHECK(!votes.positive(1800)); // first vote expired exactly
    CHECK(votes.positive(1810));
    CHECK(!votes.positive(1800)); // clock reversal
    votes.reset(true);
    votes.positive(0); votes.positive(100);
    votes.ambiguous(1,500,0,.11f,.22f);
    CHECK(!votes.positive(200)); // opposite lead
}

TEST(decisions_only_reacquire_a_proven_route_after_uncertainty) {
    DepthSurvey survey;
    FrameWatch::Choice scene{};
    scene.depth=31;
    std::vector<DepthSurvey::Candidate> c={{scene,DepthSite::AcrossQueuesSaved,true,true,0,9}};
    survey.choose(c,0,true);
    auto id=c[0].token;
    LayerAnalysis yes{},neutral{},no{};
    yes.edges=neutral.edges=no.edges=500;
    yes.upright=.51f; yes.flip_y=false;
    neutral.upright=.34f; neutral.flipped=.16f;
    const auto test=[&](double now) {
        survey.observe(id,yes,now);
        survey.observe(id,neutral,now+90);
        survey.observe(id,yes,now+180);
        survey.observe(id,neutral,now+270);
        CHECK(survey.choose(c,now+280,false).show<0);
        return survey.observe(id,yes,now+360)->validated;
    };
    CHECK(!test(0)); // cold route
    survey.observe(id,yes,450);
    CHECK(survey.observe(id,yes,540)->validated);
    CHECK(survey.observe(id,neutral,1000)->uncertain);
    CHECK(survey.choose(c,2339,false).show==0);
    CHECK(survey.choose(c,2340,false).show<0);
    CHECK(test(2400));
    CHECK(survey.choose(c,2770,false).show==0);
    survey.observe(id,no,2800);
    CHECK(survey.choose(c,2810,false).show<0);
    CHECK(!test(2900)); // actual mismatch
    survey.observe(id,yes,3350);
    CHECK(survey.observe(id,yes,3440)->validated);
    survey.observe(id,neutral,3500);
    survey.choose(c,5300,false);
    survey.observe(id,yes,5310);
    survey.observe(id,yes,5400);
    c[0].queue=11;
    CHECK(survey.choose(c,5410,false).show<0 && id!=c[0].token);
    CHECK(!survey.observe(id,yes,5420));
    id=c[0].token;
    CHECK(!test(5500));
}

TEST(decisions_unusable_geometry_does_not_bridge_votes) {
    for (int kind=0;kind<5;++kind) {
        DepthVotes v;
        v.reset(true);
        v.positive(100); v.positive(200);
        v.ambiguous(1,kind==0?99:600,kind==1?.5f:0.f,
                    kind==2?.025f:kind==3?.01f:kind==4?NAN:.4f,.02f);
        CHECK(!v.positive(300));
    }
}

namespace {
std::string row(unsigned n,char kind,unsigned token=1,bool old=false) {
    GeometrySample p;
    p.token=token; p.picture=n; p.tick=100*n; p.width=640; p.height=360;
    p.site=DepthSite::AcrossQueuesSaved;
    p.primary=token==1;
    p.floor=.18f; p.edges=300; p.flipped=.08f;
    const bool match=kind=='v'||kind=='+';
    p.state=kind=='v'?GeometryState::Validated:kind=='u'?GeometryState::Uncertain:GeometryState::Sampling;
    p.good=match?1:0; p.bad=kind=='-'?1:0;
    p.upright=match?.48f:kind=='-'?.01f:.15f;
    p.evidence=match?GeometryEvidence::Global:GeometryEvidence::None;
    const auto line=old?p.GeometrySampleV1::report(p.tick+10):p.report(p.tick+10);
    return "2026-01-01 10:00:00  "+line+"\n";
}
}

TEST(decisions_replay_legacy_and_current_rows_without_crossing_sessions) {
    std::stringstream log;
    for (bool legacy:{false,true}) {
        log<<"2026-01-01 10:00:00  Example.exe connected, signal fp1080\n";
        unsigned n=0;
        for (char kind:std::string("++vu+.+.++v")) log<<row(++n,kind,1,legacy);
    }
    auto sessions=replay::read(log);
    CHECK(sessions.size()==2);
    for (auto& s:sessions) {
        CHECK(s.invalid==0 && s.probes==11 && s.episodes.size()==2);
        if (s.episodes.size()!=2) continue;
        const auto& e=s.episodes.back();
        CHECK(e.recovery && e.confirmed && e.first[0]==7 && e.first[1]==6 && e.first[2]==5);
    }
    if (sessions.size()==2) {
        CHECK(sessions[0].legacy==0 && sessions[0].coarse==0);
        CHECK(sessions[1].legacy==11 && sessions[1].coarse==11);
    }
}

TEST(decisions_expired_short_rows_do_not_mix_wall_time_with_device_ticks) {
    auto expired=row(3,'.',1,true);
    expired.replace(expired.find("sampling"),8,"expired");
    std::stringstream log;
    log<<row(1,'+')<<row(2,'+')<<expired<<row(4,'+')<<row(5,'+')<<row(6,'v');
    const auto sessions=replay::read(log);
    CHECK(sessions.size()==1);
    if(sessions.empty()) return;
    const auto& s=sessions.front();
    CHECK(s.invalid==0 && s.probes==6 && s.coarse==1 && s.episodes.size()==2);
    if(s.episodes.size()==2) {
        CHECK(!s.episodes[0].confirmed && !s.episodes[0].first[0]);
        CHECK(s.episodes[1].confirmed && s.episodes[1].first[0]==3);
    }
    auto backward=row(4,'+');
    backward.replace(backward.find("tick 400"),8,"tick 100");
    std::stringstream bad;
    bad<<row(2,'+')<<expired<<backward;
    const auto broken=replay::read(bad);
    CHECK(broken.size()==1 && broken[0].invalid==1);
}

TEST(decisions_replay_separates_routes_and_rejects_broken_sequences) {
    std::stringstream log;
    log<<row(1,'+')<<row(2,'+',2)<<row(3,'+')<<row(4,'+',2)<<row(5,'v')
       <<"2026-01-01 10:00:00  Depth geometry: 4 measurements missed\n"
       <<row(6,'+',2)<<row(6,'+',2)<<row(7,'+',2)
       <<"2026-01-01 10:00:00  Depth geometry: damaged\n"
       <<row(8,'+',2)<<row(9,'+',2);
    const auto sessions=replay::read(log);
    CHECK(sessions.size()==1);
    if (sessions.empty()) return;
    const auto& s=sessions.front();
    CHECK(s.lost==1 && s.invalid==2 && s.probes==9);
    for (const auto& e:s.episodes) CHECK(e.confirmed ? e.first[2]==3 : !e.first[2]);
    std::stringstream empty("no probes\n");
    CHECK(replay::read(empty).empty());
}

TEST(decisions_replay_flags_early_approval_before_a_contradiction) {
    std::stringstream log;
    unsigned n=0;
    for (char kind:std::string("++vu+.+.+-++v")) log<<row(++n,kind);
    log<<"2026-01-01 10:00:00      DXGI: stereo restored 2 times, longest interruption 14 flat pictures\n";
    const auto sessions=replay::read(log);
    CHECK(sessions.size()==1);
    if (sessions.empty()) return;
    const auto& s=sessions.front();
    CHECK(s.restores==2 && s.longest==14 && s.episodes.size()==2);
    if (s.episodes.size()!=2) return;
    const auto& e=s.episodes.back();
    CHECK(e.confirmed && !e.contradicted[0] && !e.contradicted[1] && e.contradicted[2]);
}

TEST(decisions_legacy_batch_delay_is_removed_before_comparing_votes) {
    std::stringstream log;
    for (unsigned i=1;i<=3;++i) {
        auto line=row(i,i==3?'v':'+',1,true);
        if (i!=1) {
            line.replace(17,2,"02");
            line.replace(line.find("age 10"),6,i==2?"age 1900":"age 1800");
        }
        log<<line;
    }
    const auto sessions=replay::read(log);
    CHECK(sessions.size()==1 && sessions.front().episodes.size()==1 &&
          sessions.front().episodes.front().first[0]==3);
}

namespace {
DepthSignals dim(uint64_t picture=17917,uint64_t token=2) {
    DepthSignals s;
    s.picture=picture; s.reference=picture-1; s.tick=100*picture; s.elapsed=16;
    s.token=token; s.resource=2;
    s.overlap=13416; s.edges=s.compared=427;
    s.stable=.985f; s.retained=.721f;
    s.brightness=7.994f; s.at_edges=9.693f; s.contrast=3.137f; s.relative=.227f;
    return s;
}
LayerAnalysis weak_match() {
    LayerAnalysis a{};
    a.edges=867;
    a.upright=.072f; a.flipped=.023f;
    return a;
}
LayerAnalysis strong_match() {
    auto a=weak_match();
    a.flip_y=false; a.upright=.308f;
    return a;
}
DepthSurvey::Track established() {
    DepthSurvey::Track t{2,2,DepthSite::AcrossQueuesSaved,true,17};
    for (double ms:{0.,100.,200.}) t.observe(strong_match(),ms,false);
    return t;
}
}

TEST(decisions_dim_contours_can_only_support_a_live_route_for_half_a_second) {
    auto t=established();
    auto s=dim();
    const auto a=weak_match();
    for (double ms:{1950.,2100.,2250.,2400.}) {
        t.observe(a,ms,true,&s);
        CHECK(t.validated && t.uncertain && t.decision.evidence==GeometryEvidence::Continuity);
        CHECK(t.confirmed==200 && t.votes.good()==0 && t.support_until<=2500);
        ++s.reference; ++s.picture;
    }
    t.expire(2499,true);
    CHECK(t.validated);
    t.observe(a,2500,true,&s);
    CHECK(!t.validated && !t.votes.good());
    t=established();
    t.observe(a,1950,true,&s);
    t.expire(2001,false);
    CHECK(!t.validated);
    t=established();
    t.observe(a,1950,true,&s);
    t.expire(2200,true);
    CHECK(!t.validated);
    t=established();
    t.observe(a,1950,true,&s);
    t.observe(strong_match(),2100,true,&s);
    CHECK(t.validated && t.confirmed==2100 && t.support_until<0);
    t=DepthSurvey::Track{2,2,DepthSite::AcrossQueuesSaved,true,17};
    for (int i=0;i<6;++i) t.observe(a,100*i,true,&s);
    CHECK(!t.validated && !t.votes.good());
}

TEST(decisions_contrast_cannot_hide_a_contradiction_or_revive_an_expired_route) {
    for (int i=0;i<16;++i) {
        auto t=established();
        auto a=weak_match();
        auto s=dim();
        switch (i) {
        case 0: s.stable=.5f; break;
        case 1: s.retained=.228f; break;
        case 2: --s.reference; break;
        case 3: ++s.token; break;
        case 4: s.flip=true; break;
        case 5: s.relative=0; break;
        case 6: s.contrast=7; break;
        case 7: s.compared=20; break;
        case 8: s.at_edges=NAN; break;
        case 9: s.brightness=0; break;
        case 10: a.flipped=.074f; break;
        case 11: a.inverted_regions.mask=1; break;
        case 12: s.elapsed=200; break;
        case 13: s.overlap=0; break;
        default: break;
        }
        t.observe(a,1950,i!=14,i==15 ? nullptr : &s);
        CHECK(!t.validated && t.support_until<0);
    }
    auto t=established();
    t.orientation=-1;
    auto s=dim();
    s.flip=true;
    auto a=weak_match();
    std::swap(a.flipped,a.upright);
    t.observe(a,1950,true,&s);
    CHECK(t.validated && t.uncertain && t.support_until==2200);
}

TEST(decisions_hellraiser_fade_after_dim_support_must_withhold_even_with_stable_depth) {
    auto t=established();
    auto s=dim();
    t.observe(weak_match(),1950,true,&s);
    CHECK(t.validated);
    // Recorded fade onset, picture 19217. Depth is even more stable.
    s.stable=.995f; s.retained=.936f; s.brightness=4.467f; s.contrast=1.179f;
    s.at_edges=2.337f; s.relative=.096f;
    auto a=weak_match();
    a.upright=.009f; a.flipped=.004f;
    t.observe(a,2020,true,&s);
    CHECK(!t.validated && t.featureless && t.support_until<0 && t.checking);
    s.brightness=s.contrast=s.at_edges=s.relative=0;
    for (int i=0;i<6;++i) t.observe(a,2050+80*i,true,&s);
    CHECK(!t.validated && t.rejected && DepthSurvey::interval(t,true)==250);
    t=established();
    a.edges=0;
    t.observe(a,1200,true,&s);
    CHECK(!t.validated);
}

TEST(decisions_retry_survives_only_a_brief_gap_and_never_transfers_votes) {
    for (int change=0;change<=8;++change) {
        DepthSurvey d;
        FrameWatch::Choice scene{};
        scene.depth=31;
        std::vector<DepthSurvey::Candidate> c={{scene,DepthSite::AcrossQueuesSaved,true,true,0,9}};
        d.choose(c,0,true);
        const auto old=c[0].token;
        for (double now:{0.,100.,200.}) d.observe(old,strong_match(),now);
        CHECK(d.choose(c,210,true).show==0);
        d.delivered(210);
        d.forget_queues(true);
        if (change==1) d.forget(31);
        if (change==2) c[0].queue=11;
        if (change==3) c[0].reversed=false;
        if (change==4) c[0].scene.depth=32;
        if (change==5) c[0].site=DepthSite::AcrossQueues;
        if (change==6) d.reset();
        if (change==7) d.forget_queues();
        const double start=change==8?3300.:400.;
        CHECK(d.choose(c,start,true).show<0 && c[0].token!=old);
        const auto id=c[0].token;
        for (int i=0;i<3;++i) {
            d.submitted(id,start+i*80.);
            d.observe(id,weak_match(),start+i*80.+5);
        }
        CHECK(d.track(id)->rejected && !d.track(id)->votes.good());
        CHECK(d.choose(c,start+284,true).probe<0);
        const auto pick=d.choose(c,start+285,true);
        CHECK(pick.show<0 && pick.probe==(change==0 ? 0 : -1));
        CHECK(d.choose(c,start+1360,true).probe==0);
        d.observe(id,strong_match(),start+1370);
        CHECK(d.choose(c,start+1380,false).show<0);
    }
}

TEST(decisions_signal_replay_joins_delayed_rows_and_never_uses_future_colour) {
    for (int broken=0;broken<5;++broken) {
        std::stringstream log;
        for (unsigned i:{1u,2u,3u,20u,22u,23u}) {
            auto g=row(i,i==3?'v':i<3?'+':'.');
            g.replace(g.find("selected #0"),11,"selected #1");
            if (i>=20) g.replace(g.find("flip 0.080"),10,"flip 0.020");
            if (i==23) g.replace(g.find("upright 0.150"),13,"upright 0.009");
            log<<g;
        }
        for (unsigned i:{1u,2u,3u,20u,22u,23u}) {
            auto s=dim(i,1);
            s.after=1;
            if (i==20) {
                if (broken==1) ++s.tick;
                if (broken==2) s.token=2;
                if (broken==3) continue;
                if (broken==4) s.stable=.1f;
            }
            if (i==23) s.brightness=s.at_edges=s.relative=s.contrast=0;
            log<<"2026-01-01 10:00:00  "<<s.report()<<"\n";
        }
        const auto sessions=replay::read(log);
        CHECK(sessions.size()==1);
        if (sessions.empty()) continue;
        const auto& c=sessions.front().comparison;
        CHECK(c.invalid==0 && c.unmatched==unsigned(broken>=1 && broken<=3));
        CHECK(c.extra==(broken==0 ? 1u : 0u));
        CHECK(c.fade==1 && !c.unsafe);
    }
    auto g=row(1,'.');
    g.replace(g.find("evidence none"),13,"evidence continuity");
    replay::Probe probe;
    g.pop_back();
    CHECK(replay::parse(g,probe) && !probe.sign);
}

namespace {
struct StudyFixture {
    replay::ContinuityStudy study;
    replay::StudyResult result;
    replay::RecoveryOptions options;
    DepthSignals s=dim(100,1);
    LayerAnalysis a=weak_match();
    StudyFixture() {
        a.upright=.20f; a.flipped=.01f;
        a.normal_regions.mask=0x440;
        s.tick=1000;
    }
    replay::StudyResult::Row emit(bool base,bool global=false,uint64_t other=0) {
        a.flip_y=global ? std::optional<bool>(s.flip) : std::nullopt;
        study.add(result,s,a,global ? GeometryEvidence::Global : GeometryEvidence::None,
                  other ? other : base ? s.token : 0,base,base,s.flip ? -1 : 1,true,&options,
                  "#1 320x180 across queues (saved)");
        const auto row=result.rows.back();
        s.reference=s.picture;
        s.elapsed=80;
        s.picture+=9;
        s.tick+=80;
        return row;
    }
    void direct() { s.reference=s.picture-1; s.elapsed=12; }
    void proven() {
        emit(true,true);
        direct();
        emit(true);
        direct();
    }
};
}

TEST(decisions_study_factorial_window_expires_without_a_renewal) {
    StudyFixture f;
    f.proven();
    auto r=f.emit(false);
    CHECK(r.direct && r.spatial && r.common==0x440);
    CHECK(!r.adds(0) && r.adds(1) && r.adds(2) && r.adds(3) && !r.adds(4) && r.adds(7) && r.adds(8));
    for (int i=0;i<55;++i) {
        r=f.emit(false);
        CHECK(!r.direct && r.spatial && r.adds(3) && r.adds(7) && !r.adds(8));
        CHECK(r.adds(1)==(i<3) && r.adds(2)==(i<3));
    }
    f.s.retained=.57f;
    CHECK(!f.emit(false).extra);
    f.s.retained=.99f;
    CHECK(!f.emit(false).extra); // no restart from persistence after a loss
}

TEST(decisions_reacquisition_requires_a_recent_lock_and_a_fresh_global_in_the_same_cell) {
    StudyFixture f;
    f.proven();
    f.a.normal_regions.mask=0x100;
    for (int i=0;i<32;++i) {
        const auto row=f.emit(false,i==2).recovery;
        // 80 ms cadence. Four observations span only 240 ms.
        CHECK(row.candidate==(i>=4 && i<25));
        CHECK(!row.guarded && row.source==replay::CellSource::Unknown);
    }
    for (int fault=0;fault<14;++fault) {
        StudyFixture trial;
        if (fault!=0) trial.proven();
        trial.a.normal_regions.mask=0x100;
        for (int i=0;i<6;++i) {
            if (i==3) switch (fault) {
            case 2: ++trial.s.token; break;
            case 3: ++trial.s.resource; break;
            case 4: trial.a.normal_regions.mask=0x200; break;
            case 5: trial.a.inverted_regions.mask=1; break;
            case 6: trial.s.tick+=21; break;
            case 7: trial.s.reference=0; break;
            case 8: trial.study.gap(); break;
            case 9: trial.s.flip=true; break;
            case 10: trial.s.retained=.59f; break;
            case 11: trial.a.upright=.19f; break;
            case 12: trial.a.normal_regions.mask=0x300; break;
            default: break;
            }
            const auto row=trial.emit(false,i==2 && fault!=1,i==3 && fault==13 ? 9 : 0);
            CHECK(!row.recovery.candidate && !row.recovery.guarded);
        }
    }
}

TEST(decisions_reacquisition_fade_drops_a_running_candidate_despite_static_depth) {
    StudyFixture f;
    f.proven();
    f.a.normal_regions.mask=0x100;
    for (int i=0;i<6;++i) f.emit(false,i==1);
    CHECK(f.result.rows.back().recovery.candidate);
    f.s.stable=f.s.retained=1;
    f.a.upright=.009f; f.a.flipped=.004f;
    f.s.brightness=4.467f; f.s.contrast=1.179f; f.s.at_edges=2.337f; f.s.relative=.096f;
    const auto fade=f.emit(false);
    CHECK(fade.dark && !fade.recovery.candidate && !fade.recovery.clock_extra && !fade.recovery.guarded);
    f.a.upright=.23f; f.s.brightness=7; f.s.at_edges=14; f.s.relative=.30f;
    for (int i=0;i<8;++i) CHECK(!f.emit(false,true).recovery.candidate);
    CHECK(!f.result.unsafe);
}

namespace {
FrameData single_cell_frame(bool flip=false) {
    constexpr int w=kProbeWidth,h=kProbeHeight;
    FrameData frame;
    frame.width=frame.depth_width=w; frame.height=frame.depth_height=h;
    frame.layout.reversed=true;
    frame.depth.resize(w*h); frame.rgba.resize(4*w*h);
    for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
        const bool bar=y>=125 && y<148 && x<80 && x%20>=4 && x%20<12;
        frame.depth[(flip?h-1-y:y)*w+x]=bar?.25f:.001f;
        if (bar) frame.rgba[4*(y*w+x)]=90;
    }
    return frame;
}
}

TEST(decisions_reacquisition_separates_native_hud_from_scene_in_depth_coordinates) {
    for (bool flip:{false,true}) {
        auto frame=single_cell_frame(flip);
        const unsigned mask=flip ? 1u : 0x100u;
        using Source=replay::CellSource;
        CHECK(replay::classify_cell(frame,mask,flip)==Source::Unknown);
        frame.clean=frame.rgba;
        CHECK(replay::classify_cell(frame,mask,flip)==Source::Scene);
        CHECK(replay::classify_cell(frame,0x200,flip)==Source::Unknown);
        std::fill(frame.clean.begin(),frame.clean.end(),uint8_t{0});
        CHECK(replay::classify_cell(frame,mask,flip)==Source::Overlay);
        frame.layer.resize(frame.rgba.size());
        CHECK(replay::classify_cell(frame,mask,flip)==Source::Unknown); // conflicting planes
        frame.clean.clear();
        CHECK(replay::classify_cell(frame,mask,flip)==Source::Scene);
        for (size_t i=0;i<frame.rgba.size();i+=4) if (frame.rgba[i]) frame.layer[i+3]=255;
        CHECK(replay::classify_cell(frame,mask,flip)==Source::Overlay);
    }
}

TEST(decisions_reacquisition_uses_only_synchronized_layers_throughout_the_streak) {
    namespace fs=std::filesystem;
    const auto folder=fs::temp_directory_path()/
        ("SyPlay-replay-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const bool created=fs::create_directory(folder);
    CHECK(created);
    if (!created) return;
    for (int fault=0;fault<4;++fault) {
        StudyFixture f;
        f.options.layers=folder;
        f.proven();
        f.a.normal_regions.mask=0x100;
        for (int i=0;i<6;++i) {
            auto frame=single_cell_frame();
            frame.clean=frame.rgba;
            auto id=f.s;
            if (i==2 && fault==1) ++id.tick;
            if (i==2 && fault==2) frame.clean.assign(frame.clean.size(),uint8_t{0});
            if (i==2 && fault==3) std::swap(frame.depth_width,frame.depth_height);
            const auto path=folder/replay::RecoveryOptions::name(id);
            std::string err;
            CHECK(save_frame(path,frame,err));
            const auto result=f.emit(false,i==2).recovery;
            CHECK(result.candidate==(i>=4));
            CHECK(result.guarded==(fault==0 && i>=4));
            CHECK(result.invalid==(i==2 && fault==3));
            CHECK(fs::remove(path));
        }
        f.a.upright=f.a.flipped=f.s.brightness=f.s.contrast=0;
        const auto fade=f.emit(false);
        CHECK(fade.dark && !fade.recovery.guarded && !fade.recovery.candidate);
    }
    CHECK(fs::remove(folder));
}

TEST(decisions_reacquisition_equal_ticks_preserve_only_an_existing_window_once) {
    for (int fault=0;fault<9;++fault) {
        StudyFixture f;
        f.proven();
        const auto start=f.emit(false);
        CHECK(start.recovery.clock_extra);
        f.s.tick=start.tick; f.s.picture=start.picture+1; f.s.elapsed=0;
        switch (fault) {
        case 1: ++f.s.picture; break;
        case 2: f.s.elapsed=1; break;
        case 3: ++f.s.token; break;
        case 4: f.s.stable=.91f; break;
        case 5: f.s.retained=.36f; break;
        case 6: f.s.reference=0; break;
        case 7: f.a.upright=f.a.flipped=f.s.brightness=f.s.contrast=0; break;
        case 8: --f.s.tick; break;
        default: break;
        }
        const auto row=f.emit(false);
        CHECK(!row.adds(3) && row.recovery.clock_extra==(fault==0) && !row.recovery.candidate);
        f.s.tick=row.tick; f.s.picture=row.picture+1; f.s.elapsed=0;
        CHECK(!f.emit(false).recovery.clock_extra);
    }
}

TEST(decisions_study_spatial_needs_two_persistent_regions_and_an_established_source) {
    for (int fault=0;fault<9;++fault) {
        StudyFixture f;
        f.proven();
        switch (fault) {
        case 0: f.a.normal_regions.mask=0x400; break;
        case 1: f.a.normal_regions.mask=0x840; break;
        case 2: f.a.inverted_regions.mask=1; break;
        case 3: f.a.coverage=.5f; break;
        case 4: ++f.s.token; break;
        case 5: ++f.s.resource; break;
        case 6: f.s.flip=true; break;
        case 7: f.s.tick+=50; break;
        case 8: f.study.gap(); break;
        }
        auto r=f.emit(false);
        CHECK(!r.spatial && !r.adds(1));
    }
    StudyFixture cold;
    for (int i=0;i<18;++i) CHECK(!cold.emit(false).extra);
    StudyFixture flipped;
    flipped.s.flip=true;
    std::swap(flipped.a.upright,flipped.a.flipped);
    std::swap(flipped.a.normal_regions,flipped.a.inverted_regions);
    flipped.proven();
    CHECK(flipped.emit(false).adds(7));
}

TEST(decisions_study_fade_ends_every_variant_even_with_stationary_regions) {
    for (int fault=0;fault<10;++fault) {
        StudyFixture f;
        f.proven();
        CHECK(f.emit(false).adds(7));
        f.s.stable=f.s.retained=1;
        switch (fault) {
        case 0: // Hellraiser 19217 at the start of the fade
            f.s.at_edges=2.337f; f.s.relative=.096f; f.s.brightness=4.467f;
            f.a.upright=.009f; f.a.flipped=.004f;
            break;
        case 1: f.s.brightness=f.s.contrast=f.s.at_edges=f.s.relative=f.a.upright=f.a.flipped=0; break;
        case 2: f.a.flipped=.21f; break;
        case 3: f.a.edges=99; break;
        case 4: ++f.s.reference; break;
        case 5: f.s.elapsed=150; break;
        case 6: f.s.overlap=0; break;
        case 7: f.s.stable=-1; break;
        case 8: f.s.relative=NAN; break;
        default: break;
        }
        const auto r=f.emit(false,false,fault==9?8:0);
        CHECK(!r.extra && !f.result.unsafe);
        if (fault<2) CHECK(r.dark);
    }
}

TEST(decisions_study_an_explicit_gpu_failure_or_loss_ends_an_active_extension) {
    for (const auto* event:{"failed","reset","destroy | R2 born 800","flat GPU ok/bad 108/1",
                             "destroy | R3 born 820"}) {
        StudyFixture f;
        f.proven();
        CHECK(f.emit(false).adds(7));
        f.study.history.record(std::string("picture 120 tick 1190 ")+event);
        const bool unrelated=std::string_view(event).find("R3")!=std::string_view::npos;
        CHECK(f.emit(false).adds(7)==unrelated);
    }
}

TEST(decisions_study_physical_memory_requires_causal_gpu_evidence_and_fresh_geometry) {
    for (int fault=0;fault<20;++fault) {
        StudyFixture f;
        const std::string source=" | R2 born 800 2560x1440 fmt 19 msaa 1 primary #";
        const std::string tail=" across queues (saved) reversed 1 draws 15 writer Q2 last Q2 armed 1 stamp ";
        auto& life=f.study.history;
        life.record("picture 103 tick 1015 depth selected #1 probe #0 options 1 present Q1 expected 77 GPU ok/bad 100/0"+
                    source+"1"+tail+"77");
        auto fresh="picture 109 tick 1080 flat selected #0 probe #2 options 1 present Q1 expected 78 GPU ok/bad 102/0"+
                   source+"2"+tail+"78";
        auto receipt="picture 110 tick 1095 flat selected #0 probe #0 options 1 present Q1 expected 0 GPU ok/bad 103/0 result-for 109 sampling"+
                     source+"2"+tail+"79";
        switch (fault) {
        case 1: fresh.replace(fresh.find("born 800"),8,"born 801"); break;
        case 2: fresh.replace(fresh.find("writer Q2"),9,"writer Q3"); break;
        case 3: fresh.replace(fresh.find("reversed 1"),10,"reversed 0"); break;
        case 4: fresh.replace(fresh.find("stamp 78"),8,"stamp 77"); break;
        case 5: receipt.replace(receipt.find("103/0"),5,"103/1"); break;
        case 6: receipt.replace(receipt.find("110"),3,"120"); break; // future feedback
        case 7: receipt.replace(receipt.find("1095"),4,"1195"); break;
        case 8: life.record("picture 104 tick 1030 destroy | R2 born 800"); break;
        case 9: life.record("picture 105 tick 1040 reset"); break;
        case 10: fresh.replace(fresh.find("fmt 19"),6,"fmt 40"); break;
        case 11: fresh.replace(fresh.find("2560"),4,"1920"); break;
        case 12: fresh.replace(fresh.find("present Q1"),10,"present Q4"); break;
        case 13: fresh.replace(fresh.find("msaa 1"),6,"msaa 4"); break;
        case 14: fresh.replace(fresh.find("saved"),5,"other"); break;
        case 15: receipt.replace(receipt.find("103/0"),5,"102/0"); break;
        case 18: fresh.replace(fresh.find("1080"),4,"1079"); break;
        case 19: fresh.replace(fresh.find("armed 1"),7,"armed 0"); break;
        default: break;
        }
        // Journal batches can arrive out of order.
        life.record(receipt);
        life.record(fresh);
        f.emit(true,true);
        f.s.token=2; f.s.reference=0;
        CHECK(!f.emit(false).extra);
        if (fault==17) f.s.retained=.2f;
        const auto r=f.emit(false,fault!=16);
        CHECK_MSG(r.handover==(fault==0),"handover fault %d",fault);
        CHECK(r.adds(4)==(fault==0) && r.adds(7)==(fault==0) && !r.adds(8) && !r.adds(3));
        f.s.brightness=f.s.contrast=f.s.at_edges=f.s.relative=f.a.upright=f.a.flipped=0;
        CHECK(!f.emit(false).extra);
    }
}

TEST(decisions_study_is_opt_in_and_does_not_change_the_regular_replay) {
    std::stringstream input;
    for (unsigned i=1;i<=5;++i) input<<row(i,i<3?'+':'v');
    for (unsigned i=1;i<=5;++i)
        input<<"2026-01-01 10:00:00  "<<dim(i,1).report()<<"\n";
    const auto normal=replay::read(input);
    input.clear(); input.seekg(0);
    const auto study=replay::read(input,true);
    CHECK(normal.size()==1 && study.size()==1);
    if (normal.empty() || study.empty()) return;
    CHECK(normal[0].comparison.study.rows.empty() && study[0].comparison.study.rows.size()==5);
    CHECK(normal[0].comparison.extra==study[0].comparison.extra &&
          normal[0].comparison.baseline_differences==study[0].comparison.baseline_differences);
}

TEST(decisions_passive_after_real_votes_leaves_validation_and_probe_timing_alone) {
    DepthSurvey::Track control{},observed{};
    control.token=observed.token=1;
    ContinuityObserver observer;
    auto signal=dim(100,1);
    auto a=weak_match();
    a.normal_regions.mask=0x440;
    a.upright=.20f; a.flipped=.01f;
    signal.generation=3;
    unsigned added=0,strict=0,renewed=0;
    for (unsigned i=0;i<78;++i) {
        const bool strong=i<3 || i>=75;
        const bool fade=i==73;
        signal.tick=1000+80*i;
        signal.picture=100+9*i;
        const bool sparse=added>0;
        signal.reference=signal.picture-(sparse ? 9 : 1);
        signal.elapsed=sparse ? 80 : 15;
        signal.at_edges=fade ? 2.337f : 17.f;
        signal.relative=fade ? .096f : .31f;
        a.upright=strong ? .48f : fade ? .009f : .20f;
        a.flipped=fade ? .004f : .01f;
        a.flip_y=strong ? std::optional<bool>(false) : std::nullopt;
        const DepthConfidence::Decision vote{strong ? 1 : 0,
            strong ? GeometryEvidence::Global : GeometryEvidence::None};
        const bool active=control.validated;
        for (auto* t:{&control,&observed})
            t->apply(a,vote,double(signal.tick),active,&signal);
        GeometrySample g;
        g.tick=signal.tick; g.picture=signal.picture; g.token=1; g.selected=active;
        g.generation=3; g.state=observed.state(); g.evidence=observed.decision.evidence;
        const auto row=observer.observe(g,a,&signal,observed.orientation);
        CHECK(control.state()==observed.state() && control.validated==observed.validated &&
              control.orientation==observed.orientation && control.confirmed==observed.confirmed &&
              control.support_until==observed.support_until && control.votes.good()==observed.votes.good() &&
              control.bad==observed.bad && control.score==observed.score &&
              DepthSurvey::interval(control,false)==DepthSurvey::interval(observed,false));
        CHECK(row.live==control.validated && !(row.live && row.extra));
        if (row.extra) {
            CHECK(row.spatial && row.common==0x440 && row.strict==!sparse);
            ++added;
            strict+=row.strict;
            renewed+=row.action==ContinuityAction::Renew;
        }
        if (fade) CHECK(row.check==ContinuityCheck::Dark && row.action==ContinuityAction::Stop);
        if (i>=73) CHECK(!row.extra && !row.strict);
    }
    CHECK(added>30 && renewed==added-1 && strict==1 && control.validated);
}

TEST(decisions_passive_never_transfers_trust_and_logs_causal_evidence) {
    for (int fault=0;fault<10;++fault) {
        StudyFixture f;
        ContinuityObserver observer;
        replay::PassiveSummary stats;
        f.s.generation=2;
        for (int i=0;i<5;++i) {
            GeometrySample g;
            if (i==3) {
                if (fault==1) observer.reset();
                if (fault==2) ++f.s.token;
                if (fault==3) ++f.s.resource;
                if (fault==4) ++f.s.generation;
                if (fault==5) g.selected=42;
            }
            g.token=f.s.token; g.generation=f.s.generation;
            g.tick=f.s.tick; g.picture=f.s.picture;
            g.state=i<2 ? GeometryState::Uncertain : GeometryState::Sampling;
            if (i==3 && fault==6) g.state=GeometryState::Expired;
            if (i==3 && fault==7) ++g.tick;
            if (i==3 && fault==8) ++g.picture;
            const auto r=observer.observe(g,f.a,i==3 && fault==9 ? nullptr : &f.s,1);
            CHECK(r.extra==(i==2 || (i>2 && fault==0)));
            CHECK(r.strict==(i==2));
            stats.read("2026-01-01 10:00:00  "+r.report());
            f.emit(i<2);
            if (i<2) f.direct();
        }
        CHECK(stats.rows==5 && stats.live==2 && stats.invalid==0 && stats.strict==1 &&
              stats.extra==(fault ? 1u : 3u) && stats.sparse==(fault ? 0u : 2u));
        stats.read("2026-01-01 10:00:00  Depth passive: picture damaged");
        stats.read("2026-01-01 10:00:00  Depth passive: 2 records missed");
        CHECK(stats.invalid==1 && stats.lost==2);
    }
}

TEST(decisions_corner_joins_delayed_batches_without_conferring_trust) {
    for (int fault=0;fault<=9;++fault) {
        std::stringstream log;
        for (unsigned n=1;n<=2;++n)
            log << row(n,'+') << "2026-01-01 10:00:00  " << dim(n,1).report() << "\n";
        CornerSample a{1,100,1,2},b{2,200,1,2,1};
        a.edges=a.matched=b.edges=b.matched=b.changed=b.follow=21;
        if (fault==1) ++b.token;
        if (fault==2) ++b.tick;
        if (fault==3) ++b.resource;
        if (fault==4) b.flip=true;
        if (fault==5) ++b.follow;
        if (fault==6) log << "2026-01-01 10:00:00  " << b.report() << "\n";
        if (fault==7) log << "2026-01-01 10:00:00  Depth corner: 4 records missed\n";
        if (fault==8) a.blocked=true;
        std::string text=b.report();
        if (fault==9) text+=" bogus";
        log << "2026-01-01 10:00:00  " << text << "\n2026-01-01 10:00:00  " << a.report() << "\n";
        replay::RecoveryOptions options;
        const auto result=replay::read(log,true,&options);
        CHECK(result.size()==1);
        if (result.empty()) continue;
        const auto& c=result.front().comparison;
        CHECK(c.joined==2 && !c.invalid && c.study.rows.size()==2);
        for (const auto& p:c.study.rows) CHECK(!p.recovery.guarded && !p.recovery.candidate);
        CHECK(c.corner_lost==(fault==7 ? 4u : 0u));
        CHECK(c.corner_invalid==unsigned(fault==5 || fault==6 || fault==8 || fault==9));
        CHECK(c.corners.size()==(fault==8?0u:(fault==0 || fault==7)?2u:1u));
        if (c.corners.size()==2) CHECK(c.corners.back().sample.hint()==CornerSample::Scene);
    }
}
