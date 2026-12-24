// Key C without relief: what the sensor measured during two seconds.
#include "check.h"
#include "apps/flat_capture.h"
#include "apps/grid_archive.h"
#include "core/probe_colour.h"

using namespace sj3d;
namespace fs=std::filesystem;

namespace {
std::unique_ptr<ProbeGrid> probe_grid(uint64_t picture,DepthSite site,int shift=0) {
    auto g=std::make_unique<ProbeGrid>();
    auto& t=g->tag;
    t.picture=picture; t.tick=1000+picture; t.resource=7; t.token=40+picture; t.epoch=1;
    t.generation=5; t.format=t.view=28; t.width=2560; t.height=1440; t.dw=2560; t.dh=1440;
    t.reversed=1; t.site=uint32_t(site); t.state=uint32_t(GeometryState::Rejected);
    constexpr int box[4][4]={{20,12,44,30},{90,30,30,52},{150,8,60,26},{236,40,50,34}};
    const auto inside=[&](int x,int y) {
        for(int i=0;i<4;++i) if(x>=box[i][0] && x<box[i][0]+box[i][2] && y>=box[i][1] && y<box[i][1]+box[i][3]) return i+1;
        return 0;
    };
    for(int y=0;y<kProbeHeight;++y) for(int x=0;x<kProbeWidth;++x) {
        const int c=inside(x,y);
        g->pixels[y*kProbeWidth+x]={uint32_t(60+40*c+(x*7+y*13)%5)*0x010101u,0,.02f+.1f*inside(x-shift,y),0};
    }
    const auto c=compare_grid(*g);
    t.edges=c.at[0].edges; t.upright=c.at[0].absolute[0]; t.flipped=c.at[0].absolute[1];
    return g;
}
struct Desk {
    fs::path folder=fs::temp_directory_path()/"syplay_flat_capture",stem=folder/"capture_1_flat";
    LONG64 id=(LONG64(GetCurrentProcessId())<<20)+GetTickCount64()%1000000;
    ScoutChannel sensor;
    FlatCapture capture;
    Desk() { fs::remove_all(folder); fs::create_directories(folder); CHECK(sensor.create(id)); }
    void send(const ProbeGrid& g) { sensor.push(g.tag,g.pixels); }
    std::optional<unsigned> finish(double now) {
        std::optional<unsigned> n;
        for(const auto end=GetTickCount64()+10000;!n && GetTickCount64()<end;Sleep(1)) n=capture.tick(now);
        return n;
    }
};
}

TEST(flat_capture_writes_readable_grids) {
    Desk d;
    FlatPicture picture{4,2,DXGI_FORMAT_R10G10B10A2_UNORM,ColorSpace::Pq,std::vector<uint8_t>(32,0x55)};
    CHECK(d.capture.start(d.id,5,d.stem,100,picture));
    CHECK(d.sensor.requested(5));
    for(int i=1;i<=6;++i) {
        d.send(*probe_grid(i,i<=4?DepthSite::Present:DepthSite::AcrossQueues,i<=4?0:1));
        CHECK(!d.capture.tick(100+i*100));
    }
    CHECK(!d.capture.tick(2099));
    const auto n=d.finish(2100);
    CHECK(n && *n==6 && !d.sensor.requested(5));    // the sensor goes quiet again
    auto g=std::make_unique<ProbeGrid>();
    GridComparison c;
    unsigned read=0;
    for(const auto& f:fs::directory_iterator(d.stem)) read+=GridArchive::read(f.path(),*g,c);
    CHECK_MSG(read==6,"%u",read);
    CHECK(fs::file_size(d.stem.string()+".png")>50);
    const auto& text=d.capture.report();
    CHECK_MSG(text.find("6 depth grids")!=text.npos && text.find("present, 4 grids: 4 agree")!=text.npos &&
              text.find("across queues, 2 grids: 0 agree, 0 neutral, 2 against (")!=text.npos,"%s",text.c_str());
}

// Key C in relief: the depth that was chosen and the others, each on a line of its own.
TEST(flat_capture_tells_depths_of_one_size_apart) {
    Desk d;
    CHECK(d.capture.start(d.id,5,d.stem,0,{},"Relief capture"));
    for(int i=1;i<=6;++i) {
        auto g=probe_grid(i,DepthSite::Present,i%2?0:1);
        g->tag.resource=i%2?35:37;
        d.send(*g);
        CHECK(!d.capture.tick(i*100));
    }
    const auto n=d.finish(2100);
    const auto& text=d.capture.report();
    CHECK_MSG(n && *n==6 && text.starts_with("Relief capture: 6 depth grids") &&
              text.find("\n  R35 2560x1440 present, 3 grids: 3 agree")!=text.npos &&
              text.find("\n  R37 2560x1440 present, 3 grids: 0 agree, 0 neutral, 3 against (")!=text.npos,"%s",text.c_str());
    CHECK(!fs::exists(d.stem.string()+".png"));     // the capture beside it holds the picture
}

TEST(flat_capture_ignores_a_second_press) {
    Desk d;
    CHECK(d.capture.start(d.id,5,d.stem,0));
    CHECK(!d.capture.start(d.id,5,d.folder/"other_flat",500));
    d.send(*probe_grid(1,DepthSite::Present));
    const auto n=d.finish(2000);
    CHECK(n && *n==1 && !fs::exists(d.folder/"other_flat"));
    CHECK(!d.capture.tick(2001));                   // told once
    CHECK(d.capture.start(d.id,5,d.folder/"other_flat",3000));
    CHECK(d.finish(5000)==0u);
}

TEST(flat_capture_reports_no_candidate) {
    Desk d;
    CHECK(d.capture.start(d.id,5,d.stem,0));
    CHECK(d.finish(2000)==0u);
    CHECK(d.capture.report().find("0 depth grids: no depth was measured")!=std::string::npos);
    // The sensor in the game can be older than this engine.
    CHECK(d.capture.start(d.id+1,5,d.stem,3000));
    CHECK(d.finish(3001)==0u);
    CHECK(d.capture.report().find("does not send its grids")!=std::string::npos);
}

TEST(flat_capture_stops_at_its_limit) {
    Desk d;
    CHECK(d.capture.start(d.id,5,d.stem,0));
    auto g=probe_grid(1,DepthSite::Present);
    for(unsigned i=1;i<=FlatCapture::limit+4;++i) { g->tag.picture=i; d.send(*g); d.capture.tick(i); }
    CHECK(d.finish(100)==FlatCapture::limit);
}

TEST(flat_capture_shows_every_colour_format) {
    const uint32_t ten=512|300u<<10|900u<<20;
    std::vector<uint8_t> b(4);
    std::memcpy(b.data(),&ten,4);
    const auto word=[](const FlatPicture& p) {
        const auto px=flat_rgba(p);
        uint32_t v=0;
        if(px.size()==4) std::memcpy(&v,px.data(),4);
        return v;
    };
    CHECK(word({1,1,DXGI_FORMAT_R10G10B10A2_UNORM,ColorSpace::Pq,b})==(probe_colour_pq10(ten)|0xFF000000u));
    CHECK(word({1,1,DXGI_FORMAT_R10G10B10A2_UNORM,ColorSpace::Sdr,b})==(128u|75u<<8|224u<<16|0xFF000000u));
    CHECK(word({1,1,DXGI_FORMAT_R8G8B8A8_UNORM,ColorSpace::Sdr,{1,2,3,0}})==0xFF030201u);
    CHECK(word({1,1,DXGI_FORMAT_B8G8R8A8_UNORM,ColorSpace::Sdr,{3,2,1,0}})==0xFF030201u);
    const uint16_t half[4]={0x3C00,0x3800,0,0x3C00};    // 1, 0.5, 0
    std::vector<uint8_t> h(8);
    std::memcpy(h.data(),half,8);
    CHECK(word({1,1,DXGI_FORMAT_R16G16B16A16_FLOAT,ColorSpace::ScRgb,h})==
          (probe_colour(1,.5f,0,ColorSpace::ScRgb)|0xFF000000u));
    CHECK(flat_rgba({1,1,DXGI_FORMAT_R32_FLOAT,ColorSpace::Sdr,b}).empty());
}
