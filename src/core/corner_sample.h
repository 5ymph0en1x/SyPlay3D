// Diagnostic counts for one screen-space corner. No pixels or game pointers
// cross the channel. The hint is never a geometry vote or a clean plate.
#pragma once
#include <cstdint>
#include <string>

namespace sj3d {

struct CornerSample {
    uint64_t picture=0,tick=0,token=0,resource=0,reference=0;
    uint32_t generation=0;
    unsigned edges=0,matched=0,covered=0,changed=0,fixed=0,follow=0;
    bool flip=false,alpha=false,blocked=false;

    unsigned cell() const { return flip ? 0x001 : 0x100; }
    enum Hint { Unknown, Masked, Screen, Scene };
    Hint hint() const {
        if (blocked || matched<8) return Unknown;
        // A mask measures overlap. Unmasked pixels can still contain baked UI.
        if (alpha && 3*covered>=2*matched) return Masked;
        if (!reference || changed<8 || 3*changed<matched || 3*covered>=matched) return Unknown;
        if (3*fixed>=2*changed && 6*follow<=changed) return Screen;
        if (3*follow>=2*changed && 6*fixed<=changed) return Scene;
        return Unknown;
    }
    const char* label() const {
        switch (hint()) {
        case Masked: return "alpha-overlap";
        case Screen: return "screen-fixed";
        case Scene: return "tracks-depth";
        default: return "unknown";
        }
    }
    std::string report() const {
        using std::to_string;
        return "Depth corner: picture "+to_string(picture)+" tick "+to_string(tick)+
            " R"+to_string(resource)+" #"+to_string(token)+(flip?" flipped":" upright")+
            " bottom-left reference "+to_string(reference)+" alpha "+to_string(alpha)+
            " blocked "+to_string(blocked)+" edges "+to_string(edges)+" matched "+to_string(matched)+
            " covered "+to_string(covered)+" displaced "+to_string(changed)+
            " fixed "+to_string(fixed)+" follow "+to_string(follow)+" hint "+label();
    }
};

} // namespace sj3d
