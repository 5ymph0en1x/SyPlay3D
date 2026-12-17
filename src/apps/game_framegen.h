#pragma once
#include <cstdint>

namespace sj3d {

// Repeated Presents are not proof of any vendor's frame generation. Look
// for a sustained ratio on recent intervals, never a lifetime percentage.
// The bridge counters are read about every two seconds and can reset.
class GameFrameGen {
public:
    enum class State { Quiet, Likely, DepthLoss };
    State state() const { return state_; }
    unsigned factor() const { return factor_; }

    State sample(uint32_t sent,uint32_t busy,uint32_t flat,uint32_t repeated) {
        const Counts now{sent,busy,flat,repeated};
        const auto old=last_;
        last_=now;
        if (!started_ || sent<old.sent || busy<old.busy || flat<old.flat || repeated<old.repeated) {
            started_=true;
            streak_=clear_=loss_=factor_=0;
            scene_=false;
            return state_=State::Quiet;
        }
        const uint64_t n=sent-old.sent, blank=flat-old.flat;
        const uint64_t originals=n+(busy-old.busy), extra=repeated-old.repeated;
        // A final report can repeat counters. Ignore torn or tiny windows.
        if (n<24 || blank>n) return state_;
        if (n-blank>=4) scene_=true;
        const auto inserted=(extra+originals/2)/originals;
        const bool regular=inserted>=1 && inserted<=3 &&
            100*extra>=originals*(100*inserted-22) &&
            100*extra<=originals*(100*inserted+22);
        if (!regular || !scene_) {
            streak_=loss_=0;
            if (++clear_>=2) {
                factor_=0;
                state_=State::Quiet;
            }
            return state_;
        }
        clear_=0;
        if (inserted+1!=factor_) {
            factor_=unsigned(inserted+1);
            streak_=loss_=0;
        }
        ++streak_;
        if (blank*5>=n) ++loss_;
        else loss_=0;
        if (streak_>=3) state_=loss_>=2 ? State::DepthLoss : State::Likely;
        return state_;
    }

private:
    struct Counts { uint32_t sent,busy,flat,repeated; };
    Counts last_{};
    State state_=State::Quiet;
    bool started_=false,scene_=false;
    unsigned streak_=0,clear_=0,loss_=0,factor_=0;
};

} // namespace sj3d
