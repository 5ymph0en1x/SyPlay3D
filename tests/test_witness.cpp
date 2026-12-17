// The evidence of the shifted witnesses: one reading, then the votes.
#include "check.h"
#include "bridge/witness_worker.h"
#include "core/witness.h"

#include <memory>

using namespace sj3d;

namespace {
constexpr int W=kProbeWidth,H=kProbeHeight;
using Grid=std::vector<LayerPoint>;

uint32_t grey(int v) { return uint32_t(v)*0x010101u; }

// Six near blocks over a distant wall, in reversed depth. Nothing is symmetric.
Grid scene() {
    Grid g(W*H);
    constexpr int box[6][4]={{20,12,44,30},{90,30,30,52},{150,8,60,26},{236,40,50,34},{40,100,70,28},{190,96,36,40}};
    for(int y=0;y<H;++y) for(int x=0;x<W;++x) {
        auto& p=g[y*W+x];
        p={grey(60+(x*7+y*13)%5),0,.02f,0};
        for(int i=0;i<6;++i) {
            const auto& b=box[i];
            if(x>=b[0] && x<b[0]+b[2] && y>=b[1] && y<b[1]+b[3]) {
                p.whole=grey(130+18*i+(x*5+y*3)%5);
                p.depth=.10f+.05f*i;
            }
        }
    }
    return g;
}
Grid depth_moved(const Grid& in,int dx,int dy) {
    Grid out=in;
    for(int y=0;y<H;++y) for(int x=0;x<W;++x)
        out[y*W+x].depth=in[std::clamp(y-dy,0,H-1)*W+std::clamp(x-dx,0,W-1)].depth;
    return out;
}
Grid depth_flipped(const Grid& in) {
    Grid out=in;
    for(int y=0;y<H;++y) for(int x=0;x<W;++x) out[y*W+x].depth=in[(H-1-y)*W+x].depth;
    return out;
}
WitnessReading read(const Grid& g,bool alpha=false) { return read_witnesses(compare_layers(g,true,alpha)); }
constexpr auto A=WitnessVerdict::Agree,N=WitnessVerdict::Neutral,X=WitnessVerdict::Against;
} // namespace

TEST(witness_agrees_only_with_the_aligned_grid) {
    const auto g=scene();
    const auto good=read(g);
    CHECK_MSG(good.verdict==A && good.edges>=500 && good.centre>.5f,"%u edges, %.3f vs %.3f",good.edges,good.centre,good.rival);
    const struct { int dx,dy; const char* name; } moves[]={{-1,0,"left"},{1,0,"right"},{0,-1,"up"},{0,1,"down"}};
    for(const auto& m:moves) {
        const auto r=read(depth_moved(g,m.dx,m.dy));
        CHECK_MSG(r.verdict==X && std::string(r.winner)==m.name,"%s: %s %.3f vs %.3f",m.name,r.winner,r.centre,r.rival);
    }
    const auto r=read(depth_flipped(g));
    CHECK_MSG(r.verdict==X && std::string(r.winner)=="flipped","%s %.3f vs %.3f",r.winner,r.centre,r.rival);
}

// The six-level noise floor of the absolute score refuses this scene.
TEST(witness_agrees_in_a_dark_soft_scene) {
    auto g=scene();
    for(auto& p:g) p.whole=grey(3+int(p.whole&255)/24);
    const auto old=analyse_layers(g,LayerSource::Composite,true,false);
    const auto r=read(g);
    CHECK_MSG(!old.flip_y && old.upright<.24f && r.verdict==A,"old %.3f, %.3f vs %.3f",old.upright,r.centre,r.rival);
    CHECK(read(depth_moved(g,1,0)).verdict==X);
}

TEST(witness_is_neutral_without_evidence) {
    auto black=scene();
    for(auto& p:black) p.whole=0;
    CHECK(read(black).verdict==N);
    auto few=scene();
    for(int i=0;i<W*H;++i) few[i].depth=i%W>=20 && i%W<30 && i/W>=20 && i/W<30 ? .3f : .02f;
    const auto r=read(few);
    CHECK_MSG(r.verdict==N && r.edges>0 && r.edges<100,"%u edges",r.edges);
    auto menu=scene();
    for(int i=0;i<W*H*6/10;++i) menu[i].extra=0xff000000u;
    CHECK(read(menu,true).verdict==N);
    CHECK(read_witnesses({}).verdict==N);
}

TEST(witness_is_neutral_on_a_periodic_pattern) {
    for(int period:{2,4}) {
        auto g=scene();
        for(int i=0;i<W*H;++i) {
            const bool bar=(i%W)%period<period/2;
            g[i].whole=grey(bar?180:60);
            g[i].depth=bar?.4f:.02f;
        }
        // Columns repeat: moved by a full period the grid is the same, and
        // a thin grille has no reliable contour at all.
        if(period==2) CHECK(read(g).verdict==N);
        CHECK(read(depth_moved(g,1,0)).verdict!=A);
    }
}

TEST(witness_compare_layers_is_compare_grid) {
    auto grid=std::make_unique<ProbeGrid>();
    auto g=scene();
    for(int i=0;i<W*H;++i) {
        g[i].depth=1-g[i].depth;
        if(i%W>260) g[i].extra=0xff000000u;
    }
    std::copy(g.begin(),g.end(),grid->pixels.begin());
    grid->tag.alpha=1;
    const auto a=compare_grid(*grid),b=compare_layers(g,false,true);
    CHECK(a.at[0].edges>=500);
    for(int k=0;k<GridComparison::Count;++k) {
        CHECK(a.at[k].edges==b.at[k].edges);
        for(int s:{0,1}) CHECK(a.at[k].absolute[s]==b.at[k].absolute[s] && a.at[k].relative[s]==b.at[k].relative[s]);
    }
}

TEST(witness_votes_open_on_five_of_eight) {
    WitnessVotes v;
    for(int i=0;i<4;++i) v.add(A,i*250.);
    CHECK(!v.open(760) && v.agreements(760)==4);
    v.add(A,1000);
    CHECK(v.open(1000));
    WitnessVotes slow;
    for(int i=0;i<12;++i) slow.add(A,i*800.);
    CHECK(!slow.open(8800));
    WitnessVotes mixed;
    double t=0;
    for(auto x:{A,N,A,X,A,A,A}) mixed.add(x,t+=100);
    CHECK(mixed.open(t) && mixed.against()==1);
    WitnessVotes sparse;
    t=0;
    for(auto x:{A,N,N,A,N,A,N,A,N,A}) sparse.add(x,t+=100);
    CHECK(!sparse.open(t));
}

TEST(witness_votes_hold_and_close) {
    WitnessVotes v;
    const auto fill=[&](double from) { v.reset(); for(int i=0;i<5;++i) v.add(A,from+i*100.); };
    fill(0);
    CHECK(v.open(400+1799) && !v.open(400+1800));
    v.add(N,1000);
    CHECK(v.open(2199) && !v.open(2200));   // a neutral reading extends nothing
    fill(0);
    v.add(A,1500);                          // one agreement renews an open route
    CHECK(v.open(3299));
    fill(0);
    v.add(X,500); v.add(X,600); v.add(N,700);
    CHECK(v.open(700));
    v.add(X,800);
    CHECK(!v.open(800));
    v.add(A,900);
    CHECK(!v.open(900));
    fill(5000);
    CHECK(v.open(5400));
    v.add(A,100);                           // the clock went back
    CHECK(!v.open(100));
    fill(0);
    v.reset();
    CHECK(!v.open(401) && v.agreements(401)==0);
}

namespace {
std::optional<WitnessResult> wait(WitnessWorker& worker,int ms=2000) {
    for(const auto end=GetTickCount64()+ms;GetTickCount64()<end;Sleep(1))
        if(auto r=worker.poll()) return r;
    return {};
}
} // namespace

TEST(witness_worker_matches_the_direct_result) {
    WitnessWorker worker;
    uint64_t token=0;
    for(const auto& g:{scene(),depth_moved(scene(),1,0),depth_flipped(scene())}) {
        CHECK(worker.submit(++token,g,true,false));
        const auto r=wait(worker);
        const auto direct=read(g);
        CHECK(r && r->token==token && r->reading.verdict==direct.verdict && r->reading.edges==direct.edges &&
              r->reading.centre==direct.centre && r->reading.rival==direct.rival && r->compute_ms>0);
        CHECK(!worker.poll());
    }
    CHECK(!worker.submit(9,std::vector<LayerPoint>(12),true,false));
}

TEST(witness_worker_refuses_a_second_grid_while_busy) {
    WitnessWorker worker;
    const auto g=scene();
    CHECK(worker.submit(1,g,true,false));
    CHECK(!worker.submit(2,g,true,false));      // until the first result is taken
    const auto r=wait(worker);
    CHECK(r && r->token==1);
    CHECK(worker.submit(3,g,true,false) && wait(worker));
}

TEST(witness_worker_discards_a_late_result) {
    WitnessWorker worker;
    const auto g=scene();
    worker.discard();                           // nothing in flight: no effect later
    CHECK(worker.submit(1,g,true,false) && wait(worker));
    CHECK(worker.submit(2,g,true,false));
    worker.discard();
    CHECK(!wait(worker,200));
    CHECK(worker.submit(3,g,true,false));
    const auto r=wait(worker);
    CHECK(r && r->token==3);
}

TEST(witness_worker_stops_cleanly) {
    const auto g=scene();
    const auto start=GetTickCount64();
    for(int i=0;i<100;++i) {
        WitnessWorker worker;
        if(i%3) worker.submit(1,g,true,false);
        if(i%3==2) Sleep(0);
    }
    CHECK(GetTickCount64()-start<5000);
}
