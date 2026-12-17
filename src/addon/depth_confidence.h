#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include "core/depth_geometry.h"
#include "core/depth_signals.h"
#include "core/layer_analysis.h"

namespace sj3d {

// Session memory belongs to exactly one DepthSurvey track. It cannot
// promote another resource, graphics queue, capture site or orientation.
class DepthConfidence {
    struct Reference {
        struct Point { uint64_t signature; float match; };
        std::array<Point,16> samples{};
        unsigned used=0, next=0;
        void add(uint64_t signature,float match) {
            if (!signature) return;
            for (unsigned i=0;i<used;++i) if (samples[i].signature==signature) return;
            samples[next]={signature,match};
            next=(next+1)%unsigned(samples.size());
            used=std::min(used+1,unsigned(samples.size()));
        }
        float floor() const {
            if (used<3) return .18f;
            // A lower quartile limits the influence of a rare high contrast
            // frame. The floor only applies after all spatial checks pass.
            std::array<float,16> sorted{};
            for (unsigned i=0;i<used;++i) sorted[i]=samples[i].match;
            std::sort(sorted.begin(),sorted.begin()+used);
            return std::clamp(.5f*sorted[(used-1)/4],.14f,.22f);
        }
    };
    Reference sparse_,dense_;
public:
    static bool featureless(const LayerAnalysis& a,const DepthSignals& s) {
        // Below the local noise floor even a perfectly stationary depth
        // map is uninformative. Avoid faster retries during a fade.
        return std::max(a.upright,a.flipped)<=.075f &&
            ((s.at_edges>=0 && s.at_edges<3 && s.relative>=0 && s.relative<.15f) ||
             (s.brightness==0 && s.contrast==0));
    }

    // At low contrast the fixed 6-level noise subtraction in layer_analysis
    // depresses both scores. Require a directional lead and independently
    // sharp depth boundaries on the smaller grid. This can only turn a weak
    // match into uncertainty on a proven route. It never casts a vote.
    static bool supported(const LayerAnalysis& a,int orientation,const DepthSignals& s) {
        if (!orientation || s.flip!=(orientation<0) || a.edges<100 || !(a.coverage<.5f) ||
            (s.flip ? a.normal_regions.mask : a.inverted_regions.mask)) return false;
        const float aligned=s.flip ? a.flipped : a.upright;
        const float other=s.flip ? a.upright : a.flipped;
        const bool contours=aligned>=.06f && aligned-other>=.04f && other>=0 &&
            s.at_edges>=6 && s.at_edges<24 && s.contrast>=0 && s.at_edges>=2*s.contrast &&
            s.relative>=.16f && s.brightness>0 && s.compared>=64 && 2*s.compared>=s.edges;
        // A depth map can outlive a fade to black. Stability alone must
        // never bridge it, nor may a distant earlier probe stand in for n-1.
        return contours && s.reference && s.picture-s.reference==1 && s.elapsed<=100 &&
               s.overlap>=100 && s.stable>=.95f && s.retained>=.60f;
    }

    struct Decision {
        int sign=0;
        GeometryEvidence evidence=GeometryEvidence::None;
        float floor=.18f;
        unsigned anchors=0;
    };
    Decision evaluate(const LayerAnalysis& a,int orientation) const {
        const auto& ref=a.edges<1200 ? sparse_ : dense_;
        Decision vote{0,GeometryEvidence::None,ref.floor(),ref.used};
        if (a.edges<100 || a.coverage>=.50f || !std::isfinite(a.upright) ||
            !std::isfinite(a.flipped)) return vote;
        if (a.flip_y) {
            vote.sign=*a.flip_y ? -1 : 1;
            vote.evidence=GeometryEvidence::Global;
            return vote;
        }
        const bool flip=a.flipped>a.upright;
        const int sign=flip ? -1 : 1;
        if (orientation && sign!=orientation) return vote;
        const auto& support=flip ? a.inverted_regions : a.normal_regions;
        const auto& against=flip ? a.normal_regions : a.inverted_regions;
        const int win=flip ? a.flipped_tiles : a.upright_tiles;
        const int lose=flip ? a.upright_tiles : a.flipped_tiles;
        const unsigned mask=support.mask;
        // A single HUD band, a corner or a handful of very sharp edges
        // cannot rescue a bad depth map. Veto strong opposing regions.
        const unsigned cols=(mask | (mask>>4) | (mask>>8)) & 15u;
        const int rows=int(bool(mask&15u))+int(bool(mask&240u))+int(bool(mask&3840u));
        if (against.mask || std::popcount(mask)<3 || rows<2 || std::popcount(cols)<2 ||
            support.edges*4<a.edges || win<8 || win<3*lose ||
            std::abs(a.upright-a.flipped)<.08f ||
            std::max(a.upright,a.flipped)<vote.floor) return vote;
        vote.sign=sign;
        vote.evidence=ref.used>=3 ? GeometryEvidence::Adaptive : GeometryEvidence::Regional;
        return vote;
    }

    // Only independently confirmed, distinct global matches can teach
    // the distribution. A regional rescue never trains its own threshold.
    void learn(const LayerAnalysis& a,const Decision& d) {
        if (d.evidence!=GeometryEvidence::Global) return;
        auto& ref=a.edges<1200 ? sparse_ : dense_;
        ref.add(a.signature,std::max(a.upright,a.flipped));
    }
};

} // namespace sj3d
