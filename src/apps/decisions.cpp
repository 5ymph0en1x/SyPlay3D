// sj3d_decisions [--details] [--study | --reacquire [--layers DIR]] engine.log ...
#include "apps/decision_replay.h"
#include "apps/grid_archive.h"
#include "apps/grid_assist.h"
#include <filesystem>
#include <fstream>
#include <iostream>

using namespace sj3d::replay;

static void corner_report(const SignalComparison& c,bool details,bool recovery) {
    if (c.corners.empty() && !c.corner_lost && !c.corner_invalid && !c.corner_unjoined) return;
    unsigned alpha=0,blocked=0;
    std::array<unsigned,4> all{},candidates{};
    for (const auto& entry:c.corners) {
        const auto& p=entry.sample;
        alpha+=p.alpha;
        blocked+=p.blocked;
        ++all[p.hint()];
        if (entry.candidate) ++candidates[p.hint()];
        if (details) std::cout << "  " << p.report() << (entry.candidate ? " candidate" : "") << '\n';
    }
    std::cout << "  Bottom-left | joined " << c.corners.size() << " | native alpha " << alpha
              << " | blocked " << blocked << " | unjoined " << c.corner_unjoined
              << " | lost " << c.corner_lost << " | invalid " << c.corner_invalid << '\n';
    const auto counts=[](const char* title,const auto& a) {
        std::cout << "  " << title << " | alpha-overlap " << a[sj3d::CornerSample::Masked]
                  << " | screen-fixed " << a[sj3d::CornerSample::Screen]
                  << " | tracks-depth " << a[sj3d::CornerSample::Scene]
                  << " | unknown " << a[sj3d::CornerSample::Unknown] << '\n';
    };
    counts("Corner hints",all);
    if (recovery) counts("Candidate hints",candidates);
}

static void recovery_report(const StudyResult& result,bool details) {
    if (result.rows.empty()) return;
    unsigned tied=0,changed=0,sr=0,clock=0,raw=0,guarded=0,combined=0,dark=0,unsafe=0,sparse=0;
    unsigned unknown=0,scene=0,overlay=0;
    constexpr unsigned original=StudyResult::Spatial|StudyResult::Renewal;
    for (const auto& p:result.rows) {
        const auto& r=p.recovery;
        tied+=r.tied;
        changed+=r.clock_extra!=p.adds(original);
        sr+=p.adds(original);
        clock+=r.clock_extra;
        raw+=r.candidate;
        guarded+=r.guarded;
        sparse+=r.candidate && !p.direct;
        combined+=r.clock_extra || r.guarded;
        dark+=p.dark;
        unsafe+=p.dark && (p.baseline || r.clock_extra || r.candidate || r.guarded);
        if (r.candidate) {
            scene+=r.source==CellSource::Scene;
            overlay+=r.source==CellSource::Overlay;
            unknown+=r.source==CellSource::Unknown;
        }
    }
    std::cout << "  Recovery | SR extra " << sr << " | tied probes " << tied
              << " | ordered SR extra " << clock << " | decisions changed " << changed << '\n'
              << "  Single cell | geometry candidates " << raw << " | sparse " << sparse
              << " | scene " << scene << " | HUD-dependent " << overlay << " | unknown " << unknown
              << " | invalid layers " << result.invalid_layers << '\n'
              << "  Confirmed by layers throughout " << guarded << " | ordered SR or confirmed " << combined
              << " | dark/flat " << dark << " | unsafe " << unsafe << '\n';
    const StudyResult::Row* start=nullptr;
    const StudyResult::Row* last=nullptr;
    const auto finish=[&] {
        if (!start) return;
        std::cout << "  Candidate run " << start->picture << ".." << last->picture
                  << " #" << start->token << " cell 0x" << std::hex << start->recovery.cell
                  << std::dec << " | sampled span " << last->tick-start->tick << " ms\n";
        start=nullptr;
    };
    for (const auto& p:result.rows) {
        const auto& r=p.recovery;
        if (!r.candidate || (start && (p.token!=last->token || r.cell!=last->recovery.cell ||
                                      r.count!=last->recovery.count+1))) finish();
        if (r.candidate && !start) start=&p;
        last=&p;
        if (!details) continue;
        const char* source=r.source==CellSource::Scene ? "scene" :
                           r.source==CellSource::Overlay ? "HUD" : "unknown";
        std::cout << "  Recovery picture " << p.picture << " #" << p.token << " tick " << p.tick
                  << " tied " << r.tied << " SR " << p.adds(original) << " ordered " << r.clock_extra
                  << " cell 0x" << std::hex << r.cell << std::dec << " streak " << r.count
                  << " span " << r.span << " candidate " << r.candidate << " source " << source
                  << " confirmed " << r.guarded << " dark " << p.dark << '\n';
    }
    finish();
}

static void study_report(const StudyResult& result,bool details) {
    if (result.rows.empty()) {
        std::cout << "  Study unavailable without joined signals and monotonic ticks.\n";
        return;
    }
    constexpr const char* names[]={"preview.10","S","R","SR","M","SM","RM","SRM","SRM-adjacent"};
    std::cout << "  Study | S spatial persistence | R renewable trust | M resource memory\n"
              << "  Fixed probes vs preview.10. SRM-adjacent excludes probe-to-probe depth.\n";
    unsigned recorded=0,base=0,different=0,spatial=0,memory=0,dark=0;
    std::array<unsigned,9> extra{},sparse{},unsafe{};
    for (const auto& p:result.rows) {
        recorded+=p.recorded; base+=p.baseline; different+=p.recorded!=p.baseline;
        spatial+=p.spatial; memory+=p.handover; dark+=p.dark;
        for (unsigned j=0;j<extra.size();++j) {
            extra[j]+=p.adds(j);
            sparse[j]+=p.adds(j) && !p.direct;
            unsafe[j]+=p.dark && (p.baseline || p.adds(j));
        }
    }
    std::cout << "  Recorded trusted " << recorded << " | preview.10 trusted " << base
              << " | differences " << different << " | persistent " << spatial
              << " | verified handovers " << memory << " | dark/flat " << dark << '\n';
    for (unsigned j=0;j<extra.size();++j)
        std::cout << "  Model " << names[j] << " | trusted " << base+extra[j]
                  << " | extra " << extra[j] << " | from sparse depth " << sparse[j]
                  << " | trusted dark/flat " << unsafe[j] << '\n';
    if (!details) return;
    for (const auto& p:result.rows) {
        std::cout << "  Study picture " << p.picture << " #" << p.token << " tick " << p.tick
                  << " recorded " << p.recorded << " preview.10 " << p.baseline
                  << " adjacent " << p.direct << " persistent " << p.spatial
                  << " handover " << p.handover << " dark " << p.dark
                  << " reference " << p.reference << " common 0x" << std::hex << p.common
                  << std::dec << " extra";
        for (unsigned j=1;j<extra.size();++j) if (p.adds(j)) std::cout << ' ' << names[j];
        std::cout << '\n';
    }
}

static void report(const Session& s,bool details) {
    std::cout << "\n" << (s.name.empty() ? "Standalone trace" : s.name)
        << "\n  Probes " << s.probes << " | V1 " << s.legacy << " | early " << s.early
        << " | second precision " << s.coarse << " | gaps " << s.lost
        << " | invalid / out of order " << s.invalid << '\n';
    if (s.restores) std::cout << "  Observed DXGI recoveries " << s.restores
        << " | longest completed interruption " << s.longest << " flat pictures\n";
    const auto& c=s.comparison;
    if (c.joined || c.unmatched || c.invalid) {
        std::cout << "  Signal replay | joined " << c.joined << " | unmatched " << c.unmatched
                  << " | invalid " << c.invalid << " | baseline trust differences " << c.baseline_differences
                  << " | supported " << c.supported
                  << " | extra trusted probes " << c.extra << " | dark/flat probes " << c.fade
                  << " | trusted during dark/flat " << c.unsafe << '\n';
        std::cout << "  Recorded spatial votes, submission times and assumed continuous delivery on the same route.\n"
                  << "  Earlier retry opportunities " << c.retries.size()
                  << ". No scores or displayed frames inferred inside gaps.\n";
        if (details) {
            for (const auto& p:c.points) if (p.support || p.extra || p.fade || p.ended)
                std::cout << "  picture " << p.picture << " #" << p.token
                    << " tick " << static_cast<uint64_t>(p.ms) << (p.ended ? " extension ended" : "")
                    << (p.support ? " continuity" : "") << (p.extra ? " extended" : "")
                    << (p.fade ? " dark/flat" : "") << (p.validated ? " trusted" : " withheld") << '\n';
            for (const auto& r:c.retries)
                std::cout << "  retry after " << r.picture << " | eligible " << r.old_ms
                    << " -> " << r.new_ms << " ms | recorded next " << r.next
                    << " after " << r.observed_ms << " ms\n";
        }
    }
    unsigned confirmed=0,soft=0;
    for (const auto& e:s.episodes) {
        confirmed+=e.confirmed; soft+=e.recovery;
        if (details) {
            std::cout << "  " << e.start << " " << e.route << (e.recovery?" recovery":" strict")
                      << " | probes " << e.probes << " | first 3/3 3/4 3/5";
            for (auto v:e.first) std::cout << ' ' << (v ? std::to_string(v) : "-");
            std::cout << (e.confirmed ? " confirmed\n" : " unconfirmed\n");
        }
    }
    std::cout << "  Sequences " << s.episodes.size() << " | confirmed " << confirmed
              << " | after uncertainty " << soft << '\n';
    for (unsigned i=0;i<3;++i) {
        unsigned earlier=0,lead=0,unconfirmed=0,missed=0,contradicted=0;
        for (const auto& e:s.episodes) {
            const auto position=e.first[i];
            contradicted+=e.contradicted[i];
            if (position && !e.confirmed) ++unconfirmed;
            if (!position && e.confirmed) ++missed;
            if (e.confirmed && position && position<e.first[0]) {
                ++earlier; lead+=e.first[0]-position;
            }
        }
        std::cout << "  3/" << i+3 << " | earlier than 3/3 " << earlier << " | probes earlier " << lead
                  << " | without confirmation " << unconfirmed << " | contradicted " << contradicted
                  << " | no quorum by recorded confirmation " << missed << '\n';
    }
}

// Offline only. Embed numeric data, never paths, game names or journal text.
static int review_grids(const std::filesystem::path& folder,const wchar_t* html) {
    using namespace sj3d;
    namespace fs=std::filesystem;
    std::vector<fs::path> files;
    for(const auto& item:fs::directory_iterator(folder)) {
        if(item.path().extension()!=L".sjgrid") continue;
        if(!item.is_regular_file() || item.is_symlink() || files.size()>=GridArchive::limit) return 2;
        files.push_back(item.path());
    }
    if(files.empty()) return 2;
    std::sort(files.begin(),files.end());
    std::string page;
    if(html) {
        if(fs::path(html).extension()!=L".html" || fs::exists(html)) return 2;
        page=R"(<!doctype html><meta charset="utf-8"><title>SyPlay3D | Depth surveys</title>
<style>body{background:#101820;color:#e3edf6;font:16px system-ui;max-width:1320px;margin:auto;padding:2vw}
header{position:sticky;top:0;background:#101820;padding:12px 0;color:#83dfcf}
article{border-top:1px solid #405461;padding:24px 0}canvas{width:49%;image-rendering:pixelated}
p{font:14px/1.6 monospace;overflow-wrap:anywhere;white-space:pre-line}select{font:inherit}</style>
<header>SyPlay3D &nbsp; | &nbsp; RGB gain <select><option>1</option><option selected>4</option>
<option>8</option><option>16</option></select> &nbsp; | &nbsp; Depth at right, log scale, near = white.
Gain affects display only. Margins use the recorded flip.<br>Outside excludes the lower-right 10%. Neighbours in depth coordinates: L R U D UL UR DL DR. Wide reports dx/dy/score for the best challenger. Archived grids cannot establish a streak. Observation only.</header>)";
    }
    auto grid=std::make_unique<ProbeGrid>();
    uint32_t generation=0;
    uint64_t previous=0;
    for(const auto& file:files) {
        GridComparison c;
        const auto& t=grid->tag;
        if(!GridArchive::read(file,*grid,c) || t.picture<=previous || (generation && t.generation!=generation)) {
            std::wcerr<<L"Invalid, duplicate or inconsistent grid: "<<file.filename().wstring()<<L"\n";
            return 1;
        }
        generation=t.generation;
        previous=t.picture;
        const SpatialChecks checks(*grid,c);
        if(checks.both && !checks.consistent) return 1;
        const auto line=grid_report(t,c)+"\n"+relative_report(*grid,c,checks.outside)+"\n"+checks.report(t);
        std::cout<<line<<'\n';
        if(!html) continue;
        page+="<article><canvas width=320 height=180></canvas> <canvas width=320 height=180></canvas><p>";
        page+=line+"</p><template>";
        constexpr char hex[]="0123456789abcdef";
        const auto byte=[&](unsigned b){page+=hex[(b>>4)&15]; page+=hex[b&15];};
        for(int y=0;y<kProbeHeight;++y) for(int x=0;x<kProbeWidth;++x) {
            const auto rgb=grid->pixels[y*kProbeWidth+x].whole;
            byte(rgb); byte(rgb>>8); byte(rgb>>16);
            const auto d=grid->pixels[(t.flip?kProbeHeight-1-y:y)*kProbeWidth+x].depth;
            const float near_z=t.reversed?d:1-d;
            byte(near_z>0 && near_z<=1 ? unsigned(255*std::clamp(1+std::log10(near_z)/6,0.f,1.f)) : 0u);
        }
        page+="</template></article>";
    }
    if(html) {
        page+=R"(<script>
const gain=document.querySelector('select');
function draw(){
  for(const a of document.querySelectorAll('article')){
    const data=a.querySelector('template').content.textContent;
    a.querySelectorAll('canvas').forEach((canvas,z)=>{
      const ctx=canvas.getContext('2d'),im=ctx.createImageData(320,180);
      for(let i=0;i<im.data.length;i+=4){
        for(let c=0;c<3;c++){
          const j=2*(i+(z?3:c));
          im.data[i+c]=parseInt(data.slice(j,j+2),16)*(z?1:Number(gain.value));
        }
        im.data[i+3]=255;
      }
      ctx.putImageData(im,0,0);
    });
  }
}
gain.onchange=draw;draw();
</script>)";
        auto* out=_wfopen(html,L"wbx");
        if(!out) return 2;
        const auto bytes=std::fwrite(page.data(),1,page.size(),out);
        if(std::fclose(out) || bytes!=page.size()) return 1;
    }
    return 0;
}

int wmain(int argc,wchar_t** argv) {
    if(argc>1 && std::wstring_view(argv[1])==L"--grids") {
        try {
            if(argc==3 || (argc==5 && std::wstring_view(argv[3])==L"--html"))
                return review_grids(argv[2],argc==5?argv[4]:nullptr);
        } catch(const std::exception&) {}
        std::cerr<<"Expected --grids SESSION_FOLDER [--html NEW_FILE.html]\n";
        return 2;
    }
    bool details=false,study=false,reacquire=false;
    RecoveryOptions options;
    int first=1;
    for (;first<argc;++first) {
        const std::wstring_view arg=argv[first];
        if (arg==L"--details") details=true;
        else if (arg==L"--study") study=true;
        else if (arg==L"--reacquire") reacquire=study=true;
        else if (arg==L"--layers") {
            std::error_code ec;
            if (++first>=argc || !std::filesystem::is_directory(argv[first],ec)) {
                std::cerr << "Expected an existing folder of synchronized .sj3d layers.\n";
                return 2;
            }
            options.layers=argv[first];
            reacquire=study=true;
        }
        else break;
    }
    if (argc<=first || (!options.layers.empty() && argc-first!=1)) {
        std::cerr << "Usage: sj3d_decisions [--details] [--study | --reacquire [--layers DIR]] engine.log [more logs ...]\n"
                  << "Use one session per layers folder.\n"
                  << "       sj3d_decisions --grids SESSION_FOLDER [--html NEW_FILE.html]\n";
        return 2;
    }
    bool any=false,errors=false,studied=false;
    std::cout << "Fixed recorded probes. Leads are probe counts, not display frames or verified stereo.\n";
    for (int i=first;i<argc;++i) {
        std::ifstream input{std::filesystem::path(argv[i])};
        std::cout << "\nInput " << i-first+1 << '\n';
        if (!input) { std::cerr << "Cannot open input " << i-first+1 << '\n'; errors=true; continue; }
        const auto sessions=read(input,study,reacquire ? &options : nullptr);
        if (!options.layers.empty() && sessions.size()>1) {
            std::cerr << "Layer replay requires a single session.\n";
            return 2;
        }
        if (input.bad()) { std::cerr << "Read error\n"; errors=true; continue; }
        if (sessions.empty()) std::cout << "  No geometry records. No comparison possible.\n";
        for (const auto& s:sessions) {
            report(s,details);
            if (study) {
                const auto& p=s.passive;
                if (p.rows || p.invalid || p.lost) {
                    std::cout << "  Passive D3D12 | observed " << p.rows << " | live trusted " << p.live
                              << " | persistent " << p.persistent << " | SR extra " << p.extra
                              << " | from sparse depth " << p.sparse << " | SR adjacent-only " << p.strict
                              << " | dark/flat " << p.dark << " | unavailable " << p.unavailable
                              << " | lost " << p.lost << " | invalid " << p.invalid << '\n';
                    errors|=p.invalid!=0 || p.lost!=0;
                }
                study_report(s.comparison.study,details);
                corner_report(s.comparison,details,reacquire);
                errors|=s.comparison.corner_invalid!=0 || s.comparison.corner_lost!=0;
                if (reacquire) recovery_report(s.comparison.study,details);
                studied|=!s.comparison.study.rows.empty();
                errors|=s.comparison.study.unsafe!=0 || s.comparison.study.invalid_layers!=0;
            }
            any|=s.probes!=0;
            errors|=s.invalid!=0 || s.lost!=0 || s.comparison.invalid!=0 || s.comparison.unsafe!=0;
        }
    }
    return errors ? 2 : (study ? studied : any) ? 0 : 1;
}
