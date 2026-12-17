// Engine and offline reader only. There is deliberately no DepthSurvey here.
#pragma once
#include "addon/depth_confidence.h"
#include "core/probe_grid.h"

namespace sj3d {
struct RelativeVote {
    DepthConfidence::Decision spatial{};
    bool supported=false;
    float margin=0;
    bool aligned=false;

    RelativeVote(const GridComparison& c,unsigned flip) {
        // Fresh, immutable reference. Neither pass can train or borrow a route.
        spatial=DepthConfidence{}.evaluate(c.relative,0);
        supported=c.supported(true);
        margin=c.margin(true,flip,true);
        aligned=supported && margin>0 && spatial.sign==(flip?-1:1);
    }
    std::string report(const GridComparison& c,unsigned flip) const {
        const auto& a=c.relative;
        std::string line;
        char buf[256];
        std::snprintf(buf,sizeof buf,
            "edges %d upright %.6f flipped %.6f regions %03X/%03X tiles %d/%d vote %d %s, neighbours",
            a.edges,a.upright,a.flipped,a.normal_regions.mask,a.inverted_regions.mask,
            a.upright_tiles,a.flipped_tiles,spatial.sign,evidence_name(spatial.evidence));
        line=buf;
        for(int i=GridComparison::Left;i<GridComparison::Count;++i) {
            std::snprintf(buf,sizeof buf," %u/%.6f",c.at[i].edges,c.at[i].relative[flip]);
            line+=buf;
        }
        line+=" margin8 ";
        line+=supported?std::to_string(margin):"NA";
        return line+(aligned?" aligned 1":" aligned 0");
    }
};

inline std::string relative_report(const ProbeGrid& g,const GridComparison& full,
                                   const GridComparison& outside) {
    const auto& t=g.tag;
    const RelativeVote a(full,t.flip),b(outside,t.flip);
    char id[256];
    std::snprintf(id,sizeof id,
        "Depth relative: picture %llu tick %llu R%llu #%llu generation %u epoch %llu flip %u "
        "live-vote %u dark %u | full ",t.picture,t.tick,t.resource,t.token,t.generation,t.epoch,
        t.flip,unsigned(t.vote()),t.dark);
    // Keep diagnostic positives on dark controls visible, including conflicts.
    return std::string(id)+a.report(full,t.flip)+" | outside "+b.report(outside,t.flip)+
        " | both "+(a.aligned && b.aligned?"1":"0");
}
inline std::string relative_report(const ProbeGrid& g,const GridComparison& full) {
    return relative_report(g,full,compare_grid(g,true));
}
} // namespace sj3d
