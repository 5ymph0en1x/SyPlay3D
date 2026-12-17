#pragma once
#include "addon/depth_survey.h"
#include "core/continuity_sample.h"
#include <bit>

namespace sj3d {

// Shared by the offline study and the passive D3D12 observer. Submission
// time is the only clock here. No survey, rendering or sampling controls.
struct ContinuityEvidence {
    struct Sample {
        uint64_t token=0,picture=0,tick=0,resource=0;
        bool flip=false,clear=false,global=false,base=false;
        unsigned mask=0;
    };
    Sample last{},older{};

    ContinuitySample measure(const DepthSignals& s,const LayerAnalysis& a,GeometryEvidence vote,
                             uint64_t selected,bool baseline,int orientation) {
        using Check=ContinuityCheck;
        ContinuitySample row{s.picture,s.tick,s.token,s.reference,s.generation};
        row.live=baseline;
        row.direct=s.reference && s.picture==s.reference+1 && s.elapsed<=100;
        const bool same=last.token==s.token && last.resource==s.resource && last.flip==s.flip;
        const bool fresh=s.tick>last.tick && s.tick-last.tick<=100 && s.picture>last.picture;
        // A sparse reference must be the exact preceding probe in this stream.
        const bool linked=row.direct || (s.reference && s.reference==last.picture &&
                                         fresh && s.elapsed==s.tick-last.tick);
        const float aligned=s.flip ? a.flipped : a.upright;
        const float opposite=s.flip ? a.upright : a.flipped;
        const auto mask=s.flip ? a.inverted_regions.mask : a.normal_regions.mask;
        const auto against=s.flip ? a.normal_regions.mask : a.inverted_regions.mask;
        const bool dark=DepthConfidence::featureless(a,s);
        const bool rival=selected && selected!=s.token;
        const bool wrong=orientation && (orientation<0)!=s.flip;
        const bool eligible=!rival && !dark && !wrong;
        const bool clear=eligible && !against &&
            a.coverage<.5f && a.edges>=100 && aligned>=.14f && aligned-opposite>=.08f &&
            s.brightness>0 && s.contrast>=0 && s.at_edges>=6 && s.at_edges>=2*s.contrast &&
            s.relative>=.16f && s.compared>=64 && 2*s.compared>=s.edges;
        row.check=dark ? Check::Dark : rival ? Check::Rival : wrong || against ? Check::Orientation :
            !clear ? Check::Contrast : !same ? Check::Route : !fresh ? Check::Gap :
            !linked ? Check::Reference : !(s.overlap>=100 && s.stable>=.95f) ? Check::Depth :
            !(s.retained>=.60f) ? Check::Edges : Check::Ready;
        row.common=mask & last.mask & older.mask;
        row.spatial=row.check==Check::Ready && last.clear && older.clear && older.token==s.token &&
            older.resource==s.resource && older.flip==s.flip && last.tick>older.tick &&
            last.tick-older.tick<=100 && s.tick-older.tick>=120 && std::popcount(row.common)>=2;
        older=last;
        last={s.token,s.picture,s.tick,s.resource,s.flip,clear,vote==GeometryEvidence::Global,
              baseline && eligible && orientation!=0,mask};
        return row;
    }
};

struct ContinuityWindow {
    static constexpr uint64_t duration=uint64_t(DepthSurvey::Track::support_ms);
    uint64_t until=0;
    ContinuityAction step(const ContinuitySample& row,bool previous_base,
                          bool spatial,bool renewal,bool adjacent_only) {
        using A=ContinuityAction;
        const bool inherited=until>row.tick;
        if (row.live || row.check!=ContinuityCheck::Ready || (adjacent_only && !row.direct)) {
            const bool stopped=until!=0;
            until=0;
            return stopped ? A::Stop : A::Off;
        }
        const bool regions=spatial && row.spatial;
        const bool renew=renewal && (row.direct || regions);
        if ((previous_base && regions) || ((previous_base || inherited) && renew)) {
            until=row.tick+duration;
            return inherited ? A::Renew : A::Start;
        }
        if (inherited) return A::Hold;
        const bool stopped=until!=0;
        until=0;
        return stopped ? A::Stop : A::Off;
    }
};

// One-way observer. Consume only a completed probe after its real vote.
// The strict window has independent state so sparse evidence cannot seed it.
class ContinuityObserver {
    ContinuityEvidence history_;
    ContinuityWindow trial_,strict_;
    uint32_t generation_=0;
public:
    void reset() { *this={}; }
    ContinuitySample observe(const GeometrySample& g,const LayerAnalysis& a,const DepthSignals* signal,
                             int orientation) {
        if (generation_!=g.generation) reset();
        const bool live=g.state==GeometryState::Validated || g.state==GeometryState::Uncertain;
        if (!signal || !g.generation || !g.token || !g.picture || !signal->resource ||
            signal->generation!=g.generation || signal->token!=g.token || signal->tick!=g.tick ||
            signal->picture!=g.picture || g.state==GeometryState::Expired) {
            ContinuitySample row{g.picture,g.tick,g.token,0,g.generation};
            row.live=live;
            if (trial_.until) row.action=ContinuityAction::Stop;
            reset();
            return row;
        }
        generation_=g.generation;
        auto row=history_.measure(*signal,a,g.evidence,g.selected,live,orientation);
        row.action=trial_.step(row,history_.older.base,true,true,false);
        strict_.step(row,history_.older.base,true,true,true);
        row.extra=trial_.until>row.tick;
        row.strict=strict_.until>row.tick;
        return row;
    }
};

} // namespace sj3d
