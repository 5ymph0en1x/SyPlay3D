#pragma once
#include <algorithm>
#include <vector>
#include "addon/frame_watch.h"
#include "core/layer_analysis.h"

namespace sj3d {

// Resource identifiers stay inside the capture device. A token is never
// reused, even if a game recycles a pointer while a probe is in flight.
enum class DepthSite { Present, BeforeClear, BeforeChange, AfterWrite, AcrossLists, AcrossQueues,
                       AcrossQueuesSaved };
inline bool across_queues(DepthSite site) {
    return site==DepthSite::AcrossQueues || site==DepthSite::AcrossQueuesSaved;
}
inline const char* site_name(DepthSite site) {
    return site==DepthSite::Present ? "present" :
           site==DepthSite::AcrossQueues ? "across queues" :
           site==DepthSite::AcrossQueuesSaved ? "across queues (saved)" :
           site==DepthSite::AcrossLists ? "across lists" :
           site==DepthSite::BeforeClear ? "before clear" :
           site==DepthSite::AfterWrite ? "after write" : "before change";
}

class DepthSurvey {
public:
    struct Candidate {
        FrameWatch::Choice scene;
        DepthSite site;
        bool reversed;
        bool primary;
        uint64_t token=0;
    };
    struct Pick { int show=-1, probe=-1; };
    struct Track {
        uint64_t resource,token;
        DepthSite site;
        bool reversed;
        uint64_t seen=0;
        double last=-1e9;
        float score=0;
        int good=0,bad=0;
        bool validated=false,rejected=false;
        int orientation=0;
        int edges=0;
        float coverage=0, upright=0, flipped=0;

        void observe(const LayerAnalysis& a) {
            edges=a.edges;
            coverage=a.coverage;
            upright=a.upright;
            flipped=a.flipped;
            // Menus, low-detail scenes and symmetric views must not overturn
            // an established choice. Only clear contradictions count against it.
            const float best=std::max(a.upright,a.flipped);
            if (across_queues(site) && validated &&
                ((a.flip_y && (*a.flip_y ? -1 : 1)!=orientation) ||
                 (!a.flip_y && a.coverage<.50f && a.edges>=100 && best<=.075f))) {
                validated=false;
                good=0;
            }
            if (a.coverage>=.50f || a.edges<100 || (!a.flip_y && best>.075f)) {
                good=bad=0;
                return;
            }
            if (a.flip_y) {
                const int sign=*a.flip_y ? -1 : 1;
                if (orientation!=sign) { good=0; orientation=sign; }
                bad=0;
                score=good ? score*.65f+best*.35f : best;
                good=std::min(good+1,3);
                if (good>=3) { validated=true; rejected=false; }
            } else {
                good=0;
                bad=std::min(bad+1,3);
                if (bad>=3) { validated=false; rejected=true; score=0; }
            }
        }
    };
    void reset() { tracks_.clear(); active_=0; frame_=0; next_=0; end_recovery(); }
    // A missed private copy never supplies pixels. Only the exact same
    // validated route may keep its votes for two missing source pictures.
    void delivered(double now) { last_pair_=now; gaps_=0; }
    void end_recovery() { last_pair_=-1e9; gaps_=0; }
    bool recent(double now) const { return now>=last_pair_ && now-last_pair_<95.; }
    bool expired_gap(double now) const { return gaps_ && !recent(now); }
    bool wait_for_route(double now) {
        if (!recent(now) || gaps_>=2) return false;
        ++gaps_;
        return true;
    }
    bool skip_missing_copy(uint64_t depth,bool reversed,double now) {
        const auto* t=track(active_);
        if (!t || !t->validated ||
            t->site!=DepthSite::AcrossQueuesSaved || t->resource!=depth ||
            t->reversed!=reversed) return false;
        return wait_for_route(now);
    }
    void forget_queues() {
        std::erase_if(tracks_,[](const Track& t){return across_queues(t.site);});
    }
    void forget(uint64_t resource) {
        std::erase_if(tracks_,[&](const Track& t){return t.resource==resource;});
    }
    const Track* observe(uint64_t token,const LayerAnalysis& a) {
        for (auto& t:tracks_) if (t.token==token) { t.observe(a); return &t; }
        return nullptr;
    }
    const Track* track(uint64_t token) const {
        for (const auto& t:tracks_) if (t.token==token) return &t;
        return nullptr;
    }
    // Preserve the familiar path while a safe primary is unchallenged.
    // A speculative substitute always needs independent positive evidence.
    Pick choose(std::vector<Candidate>& options,double now,bool can_probe,bool recovering=false) {
        ++frame_;
        std::erase_if(tracks_,[&](const Track& t){return frame_-t.seen>120;});
        Pick pick;
        float leader=-1,promising=-1;
        bool established=false;
        double oldest=1e30;
        for (int i=0;i<int(options.size());++i) {
            auto& o=options[i];
            auto it=std::find_if(tracks_.begin(),tracks_.end(),[&](const Track& t){
                return t.resource==o.scene.depth && t.site==o.site && t.reversed==o.reversed;
            });
            if (it==tracks_.end()) {
                tracks_.push_back({o.scene.depth,++serial_,o.site,o.reversed});
                it=tracks_.end()-1;
            }
            auto& t=*it;
            t.seen=frame_;
            o.token=t.token;
            if (t.validated && t.token==active_) established=true;
            if (!t.validated && t.good>0) promising=std::max(promising,t.score);
            if (t.validated || (!across_queues(o.site) && options.size()==1 &&
                                o.primary && !t.rejected)) {
                const float rank=(t.validated?t.score:.12f)+(t.token==active_?.09f:0.f)
                                +(o.primary?.025f:0.f);
                if (rank>leader) { pick.show=i; leader=rank; }
            }
            const double interval=t.validated ? 850. : t.rejected ? 1200. : 75.;
            // A new token still needs three independent measurements. Only
            // shorten the sampling interval while a recent pair is on screen.
            const bool rapid=recovering && recent(now) && options.size()==1 &&
                o.site==DepthSite::AcrossQueuesSaved && !t.validated && !t.rejected && !t.bad;
            if (can_probe && t.last<oldest && (rapid || (now-t.last>=interval && now>=next_))) {
                oldest=t.last;
                pick.probe=i;
            }
        }
        // The busiest surface gets measured first. A weaker view may reach
        // three votes one turn earlier than the real scene. Do not display
        // it during that gap, or interrupt an established stereo view.
        if (!established && options.size()>1 && promising>leader) pick.show=-1;
        active_=pick.show<0?0:options[pick.show].token;
        return pick;
    }
    void submitted(uint64_t token,double now) {
        next_=now+60;
        for (auto& t:tracks_) if (t.token==token) t.last=now;
    }
private:
    uint64_t frame_=0,serial_=0,active_=0;
    double next_=0;
    double last_pair_=-1e9;
    unsigned gaps_=0;
    std::vector<Track> tracks_;
};

} // namespace sj3d
