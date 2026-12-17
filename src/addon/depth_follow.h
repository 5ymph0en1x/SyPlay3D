#pragma once
#include "addon/depth_survey.h"

namespace sj3d {

// Publication policy downstream of the unmodified survey. It never gives
// a vote, changes a timer or initiates a probe. A physical scene can outlive
// a survey token. The new token always starts its own normal validation.
// No conditional mode can publish without a proof for this exact pair.
class DepthFollow {
    uint64_t anchor_=0,last_=0;
    uint64_t resource_=0;
    bool reversed_=false,transferred_=false;
    unsigned missed_=0;
    double until_=0,last_ms_=0;
    int orientation_=0;
    bool refused_=false;
    uintptr_t queue_=0;
    double checked_=-1,weak_=-1;
    uint64_t measured_token_=0;
    double measured_at_=-1;
    static constexpr double observation_ms=1500.;
public:
    void reset() { *this={}; }
    void held(uint64_t picture) {
        if (!anchor_ || picture!=last_+missed_+1 || missed_==2) reset();
        else ++missed_;
    }
    void disarm() { until_=0; }
    // A weak probe can revoke the short hold without erasing the identity.
    // A new, vetted observation after rejection is mandatory for search.
    void checked(const DepthSurvey::Track& t,double now,bool usable) {
        // Keep the independent orientation/visibility check even when a
        // survey withdrawal has already cleared the short hold.
        measured_token_=usable && !t.featureless && (!t.orientation || !t.decision.sign ||
                        t.decision.sign==t.orientation) ? t.token : 0;
        measured_at_=now;
        if (anchor_!=t.token) return;
        if (!usable || t.featureless) disarm();
        // A failed absolute vote alone says nothing about the motion of
        // already tracked surfaces. Only an independently checked probe
        // on this token, with the original orientation and no opposite
        // region, can leave the conditional copy path available. A weak
        // observation cannot initiate tracking on a cold route.
        const bool aligned=orientation_>0 ? t.upright>t.flipped : t.flipped>t.upright;
        weak_=usable && t.bad && !t.decision.sign && !t.featureless &&
              t.edges>=100 && t.coverage<.5f && aligned ? now : -1;
        checked_=usable && !t.validated && !t.checking && !t.featureless && !t.bad ? now : -1;
    }

    bool observable(const DepthSurvey::Track& t,double now) const {
        return t.token && t.token==measured_token_ && !t.featureless &&
               now>=measured_at_ && now-measured_at_<=observation_ms;
    }

    // Only the confirmed primary on the stamped, single saved-source path
    // has a receipt before hand-over. Other paths retain the original rules.
    FollowMode plan(const DepthSurvey::Track* t,bool eligible,bool selected,
                    bool probing,uint64_t picture,double now,bool ready=false,
                    bool continuous=false,bool private_review=false,
                    const char** surface_gate=nullptr,bool mapped=false,bool believed=false) {
        const auto mode=decide(t,eligible,selected,probing,picture,now,ready,continuous,
                               private_review,surface_gate,mapped);
        // A dark or bare view gives the survey nothing to measure. What was
        // established before may ask for the next copy. The bridge examines it
        // anew. A measured contradiction of the orientation is not silence.
        if (believed && eligible && !selected && t && t->token && !opposed(*t) &&
            mode!=FollowMode::Admitted && !conditional(mode)) return FollowMode::Map;
        return mode;
    }
    // What this picture does: publish the survey's own pair, or follow `mode`.
    struct Way { FollowMode mode=FollowMode::Off; bool direct=false; };
    // On a stable texture the witnesses fill in, they do not take over. While
    // the motion of proven surfaces still carries the relief, it goes on just
    // as if they had said nothing, and it keeps its anchor. Once the bridge
    // has refused a pair, they have it until the first rule agrees again.
    Way choose(const DepthSurvey::Track* t,bool eligible,bool selected,
               bool probing,uint64_t picture,double now,bool ready=false,
               bool continuous=false,bool private_review=false,
               const char** surface_gate=nullptr,bool mapped=false,bool believed=false,
               bool denied=false) {
        const bool witnessed=selected && eligible && t && !t->validated && !t->pooled(now);
        const bool refused=witnessed && (refused_ || denied);
        const auto mode=plan(t,eligible,selected && !witnessed,probing,picture,now,ready,continuous,
                             private_review,surface_gate,mapped,believed);
        refused_=refused;
        if (witnessed && (refused || !conditional(mode))) return {FollowMode::Off,true};
        return {mode,selected && !witnessed};
    }
private:
    static bool opposed(const DepthSurvey::Track& t) {
        return t.orientation && t.decision.sign && t.decision.sign!=t.orientation;
    }
    FollowMode decide(const DepthSurvey::Track* t,bool eligible,bool selected,
                    bool probing,uint64_t picture,double now,bool ready,
                    bool continuous,bool private_review,
                    const char** surface_gate,bool mapped) {
        if (surface_gate) *surface_gate="ineligible";
        const unsigned missed=missed_;
        missed_=0;
        if (!eligible || !t || !t->token || t->site!=DepthSite::AcrossQueuesSaved ||
            !t->resource || !t->queue || !picture || !std::isfinite(now)) {
            reset();
            return FollowMode::Off;
        }
        if (selected) {
            if (t->validated && t->orientation && now>=t->confirmed &&
                now<t->confirmed+t->trust_ms+t->max_extra_ms) {
                anchor_=t->token;
                transferred_=false;
                resource_=t->resource;
                reversed_=t->reversed;
                last_=picture;
                last_ms_=now;
                until_=t->confirmed+t->trust_ms+t->max_extra_ms;
                orientation_=t->orientation;
                queue_=t->queue;
                checked_=weak_=-1;
                return FollowMode::Admitted;
            }
            reset();
            return FollowMode::Off;
        }
        // A private reconstruction may have succeeded while the survey was
        // still cold. The completed run only requests this original. The
        // bridge checks the new pair once again before it can reach an eye.
        if (mapped && observable(*t,now) && (!continuous || !anchor_)) {
            if (surface_gate) *surface_gate=nullptr;
            // Do not turn a map match into a validated vote or a short hold.
            anchor_=0;
            disarm();
            return FollowMode::Map;
        }
        // A prepared surface history only permits requesting a full copy.
        // The bridge independently checks the monotonic receipt, lifetime,
        // local correspondences and exact RGB/Z registration before use.
        const bool same=anchor_ && t->resource==resource_ && t->queue==queue_ &&
            t->reversed==reversed_ && (t->orientation==orientation_ ||
            (!t->orientation && orientation_==1 && (t->token!=anchor_ || transferred_)));
        const bool observed=t->token==anchor_ && !missed && weak_>=0 &&
            now>=weak_ && now-weak_<=observation_ms;
        const char* barrier=!anchor_ ? "no-anchor" : !same ? "source" :
            picture!=last_+missed+1 ? "gap" :
            now<last_ms_ || (missed ? now-last_ms_>=95 : now-last_ms_>100) ? "time" :
            t->featureless ? "featureless" : t->bad && !observed ? "negative" :
            !continuous ? "unprepared" : nullptr;
        if (surface_gate) *surface_gate=barrier;
        if (!barrier) {
            if (anchor_!=t->token) {
                // Retain only the physical route. Both the hold and the
                // right to search must start empty on the replacement.
                anchor_=t->token;
                transferred_=true;
                disarm();
                checked_=weak_=-1;
            }
            last_=picture;
            last_ms_=now;
            return missed ? FollowMode::Reconnect : FollowMode::Continue;
        }
        if (anchor_ && (!same || anchor_!=t->token || picture<=last_ || now<last_ms_)) {
            const bool observed_now=observable(*t,now);
            const auto time=measured_at_;
            reset();
            if (observed_now) { measured_token_=t->token; measured_at_=time; }
        }
        if (anchor_) {
            const bool adjacent=picture==last_+1;
            last_=picture;
            last_ms_=now;
            if (adjacent && now<until_ && !t->rejected && !t->featureless &&
                (t->checking || t->needs_votes)) return FollowMode::Maintain;
            disarm();
            const bool vetted=!t->bad && checked_>=0 && now>=checked_ && now-checked_<=observation_ms;
            // A transfer already attempted on a proven physical route
            // can re-enter private search. The bridge still has to relink
            // to the last good surfaces and build an entirely new streak.
            if (!private_review && (t->rejected || t->needs_votes || transferred_) &&
                !t->featureless && (vetted || (observed && transferred_)))
                return ready && adjacent ? FollowMode::Reacquire : FollowMode::Search;
        }
        // Keep the normal probe schedule. When it is idle, take only the
        // small grid of an already sampled source, with one slot reserved.
        return !probing && t->last>0 && now>=t->last && now-t->last<=1500. ?
            FollowMode::Watch : FollowMode::Off;
    }
};

} // namespace sj3d
