#pragma once
#include <cstdint>
#include <cstdio>
#include <string>

namespace sj3d {

enum class DepthSite : uint32_t { Present, BeforeClear, BeforeChange, AfterWrite, AcrossLists, AcrossQueues,
                       AcrossQueuesSaved, ScenePass, AcrossQueuesScene };
inline bool across_queues(DepthSite site) {
    return site==DepthSite::AcrossQueues || site==DepthSite::AcrossQueuesSaved ||
           site==DepthSite::AcrossQueuesScene;
}
inline const char* site_name(DepthSite site) {
    return site==DepthSite::Present ? "present" :
           site==DepthSite::ScenePass ? "scene pass" :
           site==DepthSite::AcrossQueuesScene ? "across queues (scene pass)" :
           site==DepthSite::AcrossQueues ? "across queues" :
           site==DepthSite::AcrossQueuesSaved ? "across queues (saved)" :
           site==DepthSite::AcrossLists ? "across lists" :
           site==DepthSite::BeforeClear ? "before clear" :
           site==DepthSite::AfterWrite ? "after write" : "before change";
}

enum class GeometryEvidence : uint32_t { None, Global, Regional, Adaptive, Continuity };
inline const char* evidence_name(GeometryEvidence v) {
    switch (v) {
    case GeometryEvidence::Global: return "global";
    case GeometryEvidence::Regional: return "regional";
    case GeometryEvidence::Adaptive: return "adaptive";
    case GeometryEvidence::Continuity: return "continuity";
    default: return "none";
    }
}

enum class GeometryState : uint32_t { Expired, Sampling, Validated, Uncertain, Rechecking, Rejected };
inline const char* geometry_state(GeometryState state) {
    switch (state) {
    case GeometryState::Sampling: return "sampling";
    case GeometryState::Validated: return "validated";
    case GeometryState::Uncertain: return "uncertain";
    case GeometryState::Rechecking: return "rechecking";
    case GeometryState::Rejected: return "rejected";
    default: return "expired";
    }
}

// One completed probe. Identity, selected route and dimensions belong to
// the submission. Measurements and voting state belong to its completion.
// Only numeric identifiers, never resource addresses or GPU handles.
struct GeometrySampleV1 {
    uint64_t token=0, picture=0, selected=0, tick=0;
    uint32_t generation=0, width=0, height=0, primary=0;
    DepthSite site{};
    GeometryState state{};
    int32_t edges=0, good=0, bad=0;
    float upright=0, flipped=0, coverage=0, score=0;

    std::string report(uint64_t now) const {
        char line[480];
        std::snprintf(line,sizeof line,
            "Depth geometry: #%llu %ux%u %s%s, picture %llu, age %llu ms, selected #%llu, "
            "alignment %.3f, upright %.3f, flip %.3f, %d edges, HUD %.1f%%, %s (%d positive, %d negative)",
            static_cast<unsigned long long>(token),width,height,site_name(site),primary?", primary":"",
            static_cast<unsigned long long>(picture),static_cast<unsigned long long>(now>=tick?now-tick:0),
            static_cast<unsigned long long>(selected),score,upright,flipped,edges,coverage*100,
            geometry_state(state),good,bad);
        return line;
    }
};

// V1 stays readable during an add-on upgrade. Each bit in the masks
// corresponds to a cell of the 4 x 3 grid, starting at top left.
struct GeometrySample : GeometrySampleV1 {
    uint32_t normal=0, inverted=0, anchors=0, early=0;
    float floor=0;
    GeometryEvidence evidence{};

    std::string report(uint64_t now) const {
        auto line=GeometrySampleV1::report(now);
        if (!floor && !early && !normal && !inverted) return line;
        char detail[180];
        std::snprintf(detail,sizeof detail,
            ", regions %03X/%03X, evidence %s, regional floor %.3f, anchors %u, early %u",
            normal,inverted,evidence_name(evidence),floor,anchors,early);
        // A monotonic submission time avoids inventing millisecond precision
        // from the engine's wall-clock prefix. No change to the shared ABI.
        return line+detail+", tick "+std::to_string(tick);
    }
};

} // namespace sj3d
