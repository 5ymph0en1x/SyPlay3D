#pragma once
#include "core/depth_geometry.h"

namespace sj3d {

// Diagnostic only. Neither leases nor their outcomes belong in a GeometrySample.
enum class ContinuityCheck : uint32_t {
    Ready, Unavailable, Dark, Rival, Orientation, Contrast, Route, Gap, Reference, Depth, Edges
};
enum class ContinuityAction : uint32_t { Off, Start, Renew, Hold, Stop };
struct ContinuitySample {
    uint64_t picture=0,tick=0,token=0,reference=0;
    uint32_t generation=0,common=0;
    bool live=false,spatial=false,direct=false,extra=false,strict=false;
    ContinuityCheck check=ContinuityCheck::Unavailable;
    ContinuityAction action=ContinuityAction::Off;

    // Called by the engine, never on a game thread.
    std::string report() const {
        constexpr const char* checks[]={"ready","unavailable","dark","rival","orientation",
            "contrast","route","gap","reference","depth","edges"};
        constexpr const char* actions[]={"off","start","renew","hold","stop"};
        const auto c=uint32_t(check),a=uint32_t(action);
        char line[320];
        std::snprintf(line,sizeof line,
            "Depth passive: picture %llu tick %llu #%llu live %u persistent %u extra %u strict %u "
            "adjacent %u reference %llu common %03X action %s check %s",
            static_cast<unsigned long long>(picture),static_cast<unsigned long long>(tick),
            static_cast<unsigned long long>(token),unsigned(live),unsigned(spatial),unsigned(extra),
            unsigned(strict),unsigned(direct),static_cast<unsigned long long>(reference),common,
            a<sizeof(actions)/sizeof(*actions)?actions[a]:"unknown",
            c<sizeof(checks)/sizeof(*checks)?checks[c]:"unknown");
        return line;
    }
};

} // namespace sj3d
