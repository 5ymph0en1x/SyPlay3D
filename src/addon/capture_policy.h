#pragma once

#include <array>
#include <functional>
#include <cstdint>
#include <string>

namespace sj3d {

// Per add-on instance. Reserve separate space and bandwidth for errors.
// The caller serialises admission, never the callback into the host.
class LogGate {
    struct Entry { size_t hash=0; int level=0; double until=-1; };
    struct Ring {
        std::array<Entry,128> entries{};
        unsigned next=0, burst=0;
        double window=-1000;
    } rings_[2];
public:
    bool allow(int level, bool error, const std::string& text, double now) {
        Ring& ring=rings_[error?1:0];
        const size_t hash=std::hash<std::string>{}(text);
        for (const auto& e:ring.entries)
            if (e.hash==hash && e.level==level && now<e.until) return false;
        if (now-ring.window>=1000 || now<ring.window) {
            ring.window=now;
            ring.burst=0;
        }
        if (ring.burst>=16) return false;
        ++ring.burst;
        ring.entries[ring.next++%ring.entries.size()]={hash,level,now+(error?5000.:30000.)};
        return true;
    }
};

// One election per device. Prefer the foreground game over a larger utility
// window. Three recent presents filter splash screens. Equal rank and area
// favour the incumbent, even if the two chains alternate every frame.
class MainChain {
    uint64_t current_=0, area_=0, challenger_=0;
    int rank_=0;
    unsigned votes_=0;
    double seen_=-1e9, challenge_=-1e9;
public:
    uint64_t current() const { return current_; }
    void remove(uint64_t chain) {
        if (chain==current_) *this={};
        else if (chain==challenger_) challenger_=0;
    }
    bool accept(uint64_t chain,uint64_t area,int rank,double now) {
        if (!chain || !area) return false;
        if (chain!=current_ && current_ && now-seen_<1000.) {
            if (rank<rank_ || (rank==rank_ && area<=area_)) {
                if (chain==challenger_) challenger_=0;
                return false;
            }
            if (chain!=challenger_ || now-challenge_>250.) votes_=0;
            challenger_=chain;
            challenge_=now;
            if (++votes_<3) return false;
        }
        if (chain!=current_) challenger_=0;
        current_=chain;
        area_=area;
        rank_=rank;
        seen_=now;
        return true;
    }
};

// Diagnostic vocabulary shared by the two capture paths. No inference about
// the game's internal use of UAVs is possible when no scene was observed.
enum class DepthStatus { Ready, Absent, Inaccessible, Uncertain, Checking, Rejected, Interrupted };
inline const char* depth_code(DepthStatus s) {
    switch (s) {
    case DepthStatus::Ready: return "READY";
    case DepthStatus::Absent: return "NO_SCENE";
    case DepthStatus::Inaccessible: return "INACCESSIBLE";
    case DepthStatus::Uncertain: return "UNSAFE_STATE";
    case DepthStatus::Checking: return "CHECKING";
    case DepthStatus::Rejected: return "MISALIGNED";
    case DepthStatus::Interrupted: return "INTERRUPTED";
    }
    return "UNKNOWN";
}
inline DepthStatus depth_status(bool selected, bool has_candidates, bool rejected,
                                bool unsafe, bool excluded, bool lost) {
    if (selected) return DepthStatus::Ready;
    if (has_candidates) return rejected ? DepthStatus::Rejected : DepthStatus::Checking;
    if (unsafe) return DepthStatus::Uncertain;
    if (excluded) return DepthStatus::Inaccessible;
    return lost ? DepthStatus::Interrupted : DepthStatus::Absent;
}

} // namespace sj3d
