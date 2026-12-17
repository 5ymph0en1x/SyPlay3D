#pragma once
#include "core/depth_cloud.h"
#include "core/surface_hints.h"

namespace sj3d {
// Owned by the completed-grid reader. No allocation, locks or GPU reads
// during update. All positions are in the latest camera's relative units.
class SurfaceMemory {
    struct Landmark {
        cloud::Point position{},normal{};
        uint64_t id=0,seen=0;
        float age=0;
        unsigned confirmations=0;
        bool anchored=false,transferred=false;
    };
    using Map=std::array<Landmark,SurfaceHints::count>;
    BubbleConfig config_{};
    std::array<collective::Sample,SurfaceHints::count> observations_{};
    Map visible_{},hidden_{};
    SignalFrame last_{};
    SignalGrid previous_{};
    struct Edge { float z,rgb,change; };
    std::array<Edge,2*kSignalWidth*kSignalHeight> edges_{};
    unsigned samples_=0;
    uint64_t serial_=0;
    float split_=2;
    // Private, never sent to the renderer. Only a new full Map can
    // promote its own reprojected, remeasured patches.
    friend class SignalHistory;
    uint64_t anchor_tick_=0;
    SignalFrame pending_{};
    bool crossing_=false;
    unsigned support_=0;
    std::array<SurfaceHints::Patch,SurfaceHints::count> proposed_{};
    unsigned candidates(const SignalFrame& f) const;
    void promote(unsigned mask,SurfaceHints& out);
    unsigned synchrony(const SignalGrid& g,bool reversed);
public:
    bool configure(BubbleConfig c) {
        if(!c.valid())c={};
        if(config_==c)return false;
        config_=c;
        return true;
    }
    void reset() {
        last_={}; pending_={}; anchor_tick_=0; crossing_=false; support_=0;
        samples_=0; visible_={}; hidden_={};
    }
    uint64_t identity(unsigned cell) const { return cell<visible_.size()?visible_[cell].id:0; }
    // Call only after checking this exact original's GPU receipt.
    void update(const SignalFrame&,const SignalGrid&,const MotionProof&,SurfaceHints&);
};
} // namespace sj3d
