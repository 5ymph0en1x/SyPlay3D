// Is this depth in its place? Compare it with the same depth moved by one
// cell and turned upside down: only the right one follows the picture's own
// contours. The answer is relative, so it holds in the dark and in fog.
#pragma once
#include "core/probe_grid.h"
#include <algorithm>
#include <array>

namespace sj3d {
// Along: the contours all run one way, a street of horizontal lines for one.
// The depth leads its copies moved across them and every upside-down one.
// Moved along them it fits as well, and no picture of that scene can say more.
enum class WitnessVerdict { Neutral, Agree, Against, Along };

struct WitnessReading {
    WitnessVerdict verdict=WitnessVerdict::Neutral;
    uint32_t edges=0;
    float centre=0,rival=0;
    const char* winner="none";      // the best witness
};

inline WitnessReading read_witnesses(const GridComparison& c) {
    constexpr float least=.04f,lead=1.25f;
    constexpr const char* names[]={"none","left","right","up","down"};
    WitnessReading r;
    r.edges=c.at[GridComparison::Centre].edges;
    r.centre=c.at[GridComparison::Centre].relative[0];
    const auto consider=[&](float value,const char* name) {
        if(value>r.rival) { r.rival=value; r.winner=name; }
    };
    float flipped=0;
    for(int k=GridComparison::Centre;k<GridComparison::UpLeft;++k) {
        if(k!=GridComparison::Centre) consider(c.at[k].relative[0],names[k]);
        consider(c.at[k].relative[1],"flipped");
        flipped=std::max(flipped,c.at[k].relative[1]);
    }
    if(r.edges<100) return r;
    const auto moved=[&](int a,int b) { return std::max(c.at[a].relative[0],c.at[b].relative[0]); };
    const float across=std::min(moved(GridComparison::Left,GridComparison::Right),
                                moved(GridComparison::Up,GridComparison::Down));
    if(r.centre>=least && r.centre>=lead*r.rival) r.verdict=WitnessVerdict::Agree;
    else if(r.rival>=least && r.rival>=lead*r.centre) r.verdict=WitnessVerdict::Against;
    else if(r.centre>=least && r.centre>=lead*flipped && r.centre>=lead*across) r.verdict=WitnessVerdict::Along;
    return r;
}

// Five agreements among the last eight readings open the way, one renews it,
// three contradictions among the last four close it. Contours that all run
// one way renew it too, and never open it. Times are in ms.
class WitnessVotes {
public:
    static constexpr double hold_ms=1800.,window_ms=3000.;
    void reset() { *this={}; }
    void add(WitnessVerdict verdict,double now,int needed=5) {
        if(used_ && now<votes_[0].at) reset();
        for(size_t i=votes_.size()-1;i>0;--i) votes_[i]=votes_[i-1];
        votes_[0]={verdict,now};
        used_=std::min(used_+1,unsigned(votes_.size()));
        if(against()>=3) until_=now;
        else if(verdict==WitnessVerdict::Agree && (open(now) || agreements(now)>=needed)) until_=now+hold_ms;
        else if(verdict==WitnessVerdict::Along && open(now)) until_=now+hold_ms;
    }
    bool open(double now) const { return used_ && now>=votes_[0].at && now<until_; }
    double until() const { return until_; }
    int agreements(double now) const {
        int n=0;
        for(unsigned i=0;i<used_;++i)
            n+=votes_[i].verdict==WitnessVerdict::Agree && now-votes_[i].at<window_ms;
        return n;
    }
    int against() const {
        int n=0;
        for(unsigned i=0;i<std::min(used_,4u);++i) n+=votes_[i].verdict==WitnessVerdict::Against;
        return n;
    }
    // The same three contradictions, or every reading of a short history.
    bool contested() const { return used_ && against()>=int(std::min(used_,3u)); }
private:
    struct Vote { WitnessVerdict verdict=WitnessVerdict::Neutral; double at=0; };
    std::array<Vote,8> votes_{};
    unsigned used_=0;
    double until_=-1e9;
};
} // namespace sj3d
