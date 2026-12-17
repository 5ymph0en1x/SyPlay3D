#pragma once
#include <algorithm>
#include <array>
#include <cmath>

namespace sj3d {

// One route, one orientation. A neutral reading can occupy a slot, never
// supply a vote. Five short-lived deadlines replace a second scoring system.
class DepthVotes {
public:
    static constexpr double trust_ms=1800.;
    static constexpr unsigned window=5;

    int good() const { return good_; }
    void reset(bool recovery=false) {
        *this={};
        recovery_=recovery;
    }
    void ambiguous(int orientation,int edges,float hud,float upright,float flipped) {
        const float lead=(upright-flipped)*orientation;
        if (recovery_ && edges>=100 && hud<.50f && lead>0 && std::isfinite(lead) &&
            std::max(upright,flipped)>.075f) push(0);
        else reset();
    }
    // Only a previously validated route lost to uncertainty may bridge
    // neutral probes. The offline bench varies width, never the quorum.
    bool positive(double now,unsigned width=window) {
        if (now<last_) reset();
        last_=now;
        push(now+trust_ms);
        const unsigned n=recovery_ ? std::clamp(width,3u,window) : 3;
        for (unsigned i=0;i<n;++i) {
            if (until_[i]>now && ++good_==3) {
                recovery_=false;
                return true;
            }
        }
        return false;
    }
private:
    void push(double deadline) {
        for (unsigned i=window-1;i>0;--i) until_[i]=until_[i-1];
        until_[0]=deadline;
        good_=0;
    }
    std::array<double,window> until_{};
    double last_=0;
    int good_=0;
    bool recovery_=false;
};

} // namespace sj3d
