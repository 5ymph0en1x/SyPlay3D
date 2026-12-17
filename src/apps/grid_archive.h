// Optional, bounded snapshots of the post-vote grid for offline inspection.
#pragma once
#include "core/probe_grid.h"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

namespace sj3d {
inline std::string grid_report(const ProbeTag& t,const GridComparison& c) {
    char line[640];
    std::snprintf(line,sizeof line,
        "Depth contrast: picture %llu, tick %llu, R%llu #%llu, generation %u epoch %llu, "
        "DXGI %u view %u, space %s raw %u, %ux%u Z %ux%u, %s, reversed %u flip %u alpha %u, "
        "%s evidence %s dark %u, absolute/relative upright+flipped",
        t.picture,t.tick,t.resource,t.token,t.generation,t.epoch,t.format,t.view,
        t.space==2?"PQ":t.space==1?"scRGB":"SDR",t.raw_space,t.width,t.height,t.dw,t.dh,
        site_name(DepthSite(t.site)),t.reversed,t.flip,t.alpha,geometry_state(GeometryState(t.state)),
        evidence_name(GeometryEvidence(t.evidence)),t.dark);
    std::string result=line;
    constexpr const char* names[]={"C","L","R","U","D"};
    for(int k=0;k<GridComparison::UpLeft;++k) {
        const auto& m=c.at[k];
        std::snprintf(line,sizeof line,", %s %u %.6f+%.6f/%.6f+%.6f",names[k],
            m.edges,m.absolute[0],m.absolute[1],m.relative[0],m.relative[1]);
        result+=line;
    }
    if(!c.supported()) return result+", margins unavailable";
    std::snprintf(line,sizeof line,", margins %.6f/%.6f",c.margin(false,t.flip),c.margin(true,t.flip));
    return result+line;
}

class GridArchive {
    struct Header {
        uint32_t magic=0x474A5353u,version=1,bytes=sizeof(ProbeGrid),checksum=0;
    };
    static_assert(sizeof(Header)==16);
    static uint32_t checksum(const ProbeGrid& g) {
        uint32_t hash=2166136261u;
        const auto* p=reinterpret_cast<const unsigned char*>(&g);
        for(size_t i=0;i<sizeof g;++i) hash=(hash^p[i])*16777619u;
        return hash;
    }
    static std::string name(const ProbeTag& t) {
        char file[128];
        std::snprintf(file,sizeof file,"%020llu-%llu-R%llu-T%llu.sjgrid",t.picture,t.tick,t.resource,t.token);
        return file;
    }
    std::filesystem::path folder_;
    std::unique_ptr<ProbeGrid> previous_;
    bool losing_=false,positive_=false,dark_=false,failed_=false;
    uint64_t first_=0,last_=0;
    unsigned stage_=0,count_=0;
    template<class Emit>
    void save(const ProbeGrid& g,const char* why,Emit& emit) {
        if(failed_ || count_>=limit || g.tag.picture<=last_) return;
        const auto file=name(g.tag);
        if(!write(folder_,g)) {
            failed_=true;
            emit("Depth grid: write failed, archiving stopped");
            return;
        }
        last_=g.tag.picture;
        ++count_;
        emit(std::string("Depth grid: ")+why+" "+file);
        if(count_==limit) emit("Depth grid: session limit reached");
    }
public:
    static constexpr unsigned limit=48;
    static bool write(const std::filesystem::path& folder,const ProbeGrid& g) {
        Header header;
        header.checksum=checksum(g);
        std::ofstream out(folder/name(g.tag),std::ios::binary);
        out.write(reinterpret_cast<const char*>(&header),sizeof header);
        out.write(reinterpret_cast<const char*>(&g),sizeof g);
        out.close();
        return bool(out);
    }
    bool open(const std::filesystem::path& folder) {
        std::error_code ec;
        if(!folder_.empty() || folder.empty() || !std::filesystem::create_directories(folder,ec)) return false;
        folder_=folder;
        return true;
    }
    unsigned saved() const { return count_; }
    void gap() {
        previous_.reset();
        losing_=positive_=dark_=false;
    }
    // A survey state is a marker, not necessarily a change of displayed mode.
    // Candidate rotation during one long refusal must not exhaust the budget.
    template<class Emit>
    void observe(const ProbeGrid& g,Emit emit) {
        if(folder_.empty() || failed_ || count_>=limit) return;
        const auto& t=g.tag;
        if(!t.live() && !losing_ && previous_) save(*previous_,"before",emit);
        // Keep the last measured refusal for a long interruption. It brackets
        // the first vote even when probing has slowed down to one per second.
        if(losing_ && !positive_ && (t.vote() || t.live()) && previous_ &&
           t.tick>=first_ && t.tick-first_>=3000) save(*previous_,"last-refusal",emit);
        if(t.dark && !dark_) save(g,"first-dark",emit);
        dark_=dark_ || t.dark;
        if(t.live()) {
            if(losing_ || !count_) save(g,losing_?"return":"baseline",emit);
            losing_=false;
        } else if(!losing_) {
            save(g,"start",emit);
            losing_=true;
            first_=t.tick;
            stage_=0;
            positive_=t.vote();
        } else {
            const uint64_t elapsed=t.tick>=first_ ? t.tick-first_ : 0;
            const unsigned stage=elapsed>=3000?3:elapsed>=1200?2:elapsed>=250?1:0;
            if(t.vote() && !positive_) save(g,"first-vote",emit);
            else if(stage>stage_) save(g,"during",emit);
            stage_=stage;
            positive_=positive_ || t.vote();
        }
        if(!previous_) previous_=std::make_unique<ProbeGrid>();
        *previous_=g;
    }
    static bool read(const std::filesystem::path& file,ProbeGrid& g,GridComparison& c) {
        std::ifstream in(file,std::ios::binary);
        const Header expected;
        Header h;
        if(!in.read(reinterpret_cast<char*>(&h),sizeof h) || h.magic!=expected.magic ||
           h.version!=expected.version || h.bytes!=sizeof g ||
           !in.read(reinterpret_cast<char*>(&g),sizeof g) || in.peek()!=EOF ||
           h.checksum!=checksum(g) || !g.tag.valid() || file.filename()!=name(g.tag)) return false;
        c=compare_grid(g);
        return c.matches(g.tag);
    }
};
} // namespace sj3d
