#pragma once
#include <algorithm>
#include <array>
#include <vector>
#include "addon/frame_watch.h"
#include "addon/scene_pass.h"
#include "addon/depth_confidence.h"
#include "addon/depth_lineage.h"
#include "core/layer_analysis.h"
#include "core/depth_geometry.h"
#include "core/depth_recipe.h"
#include "core/depth_votes.h"
#include "core/witness.h"

namespace sj3d {

// Resource identifiers stay inside the capture device. A token is never
// reused, even if a game recycles a pointer while a probe is in flight.
class DepthSurvey {
public:
    struct Candidate {
        FrameWatch::Choice scene;
        DepthSite site;
        bool reversed;
        bool primary;
        uint64_t token=0;
        uintptr_t queue=0; // source queue of a cross-queue copy, zero for local work
        bool heir=false;   // see depth_heir
        uint32_t format=0,samples=1;
        DepthDefinition definition() const {
            return {queue,site,reversed,scene.shape.width,scene.shape.height,format,samples};
        }
    };
    struct Pick { int show=-1, probe=-1; bool hold=false; };
    struct Track {
        uint64_t resource,token;
        DepthSite site;
        bool reversed;
        uintptr_t queue=0;
        uint64_t seen=0;
        double last=-1e9;
        unsigned initial_samples=0;
        bool saved_local_scene() const {
            return site==DepthSite::AcrossLists || site==DepthSite::ScenePass ||
                   site==DepthSite::AfterWrite;
        }
        float score=0;
        DepthVotes votes;
        int bad=0;
        bool validated=false,rejected=false;
        int orientation=0;
        DepthConfidence confidence;
        DepthConfidence::Decision decision;
        int edges=0;
        float coverage=0, upright=0, flipped=0;

        // Only a positive vote moves confirmed. A brief, separate allowance
        // can cover poor visibility on the active route. Times are in ms.
        double confirmed=-1e9;
        double support_until=-1e9;
        static constexpr double support_ms=250.,max_extra_ms=500.;
        bool uncertain=false, checking=false, needs_votes=false, featureless=false;
        static constexpr double trust_ms=DepthVotes::trust_ms;
        // A second, independent permission. It can only add relief: the rule
        // above keeps its own votes, refusals and private confirmations.
        WitnessVotes witness;
        WitnessReading reading;     // the last one, for the journal
        // The first rule tolerates a depth that is one cell away. On a stable
        // texture it stays the judge. Evidence gathered across the textures of
        // a pool is new: there the witnesses may also refuse. They know nothing
        // of an upside-down depth, which the first rule judges alone.
        bool vouched(double now) const {
            return validated && !(pooled(now) && orientation>=0 && witness.contested());
        }
        bool shown(double now) const { return vouched(now) || witness.open(now); }
        // A witness checks the picture against independently displaced and
        // flipped copies. Require the full quorum even on a learned route.
        bool aligned(double now) const {
            return !queue && orientation>=0 && edges>=100 && coverage<.5f &&
                   upright>.075f && upright>flipped && !checking &&
                   witness.open(now) && witness.agreements(now)>=5 && !witness.against() &&
                   reading.verdict==WitnessVerdict::Agree;
        }
        bool local_support(double now) const {
            return !queue && !witness.contested() &&
                ((validated && !rejected && now>=confirmed && now-confirmed<trust_ms) || aligned(now));
        }

        // A lineage outlives its textures. Its number never changes; every
        // texture it takes in gets a new token, so that nothing downstream
        // can join the motion of two different surfaces.
        uint64_t lineage=0;
        unsigned textures=1;
        double renewed=-1e9;        // when it last went from one texture to another
        static constexpr double pool_ms=3000.;
        // A level load may recreate the depth once: that is not a pool.
        bool pooled(double now) const { return now-renewed<pool_ms; }
        bool shared=false;          // formed by heirs, may take in another texture
        DepthDefinition shape;
        double here=-1e9;
        bool foreseen=false;        // the source of the recipe, see expect()
        std::array<uint64_t,16> tokens{};
        std::array<uint64_t,8> members{};
        bool had(uint64_t id) const {
            return id && (id==token || std::find(tokens.begin(),tokens.end(),id)!=tokens.end());
        }
        bool member(uint64_t id) const {
            return id && (id==resource || std::find(members.begin(),members.end(),id)!=members.end());
        }
        void bind(uint64_t next,uint64_t serial,double now) {
            if (!member(next)) ++textures;
            remember(tokens,token);
            remember(members,resource);
            resource=next;
            token=serial;
            renewed=now;
            support_until=-1e9;
        }
        void release(uint64_t id) {
            std::replace(members.begin(),members.end(),id,uint64_t(0));
            if (resource==id) resource=0;
        }
        template<size_t N>
        static void remember(std::array<uint64_t,N>& ring,uint64_t id) {
            if (!id) return;
            auto end=std::find(ring.begin(),ring.end(),id);
            if (end==ring.end()) --end;
            std::move_backward(ring.begin(),end,end+1);
            ring[0]=id;
        }
        GeometryState state() const {
            if (checking) return GeometryState::Rechecking;
            if (validated) return uncertain ? GeometryState::Uncertain : GeometryState::Validated;
            return rejected ? GeometryState::Rejected : GeometryState::Sampling;
        }
        void suspend(bool recovery=false) {
            validated=checking=uncertain=false;
            support_until=-1e9;
            needs_votes=true;
            votes.reset(recovery);
        }
        void expire(double now,bool recent_active) {
            if (!(validated || checking)) return;
            if (now<confirmed || (checking && !recent_active)) suspend();
            else if (now-confirmed>=trust_ms && (!recent_active || now>=support_until)) {
                if (validated && saved_local_scene()) initial_samples=0;
                suspend(validated && uncertain);
            }
        }
        void observe(const LayerAnalysis& a,double now,bool recent_active,const DepthSignals* signal=nullptr) {
            apply(a,confidence.evaluate(a,orientation),now,recent_active,signal);
        }
        // Replay supplies the spatial decision from the log. Tile counts
        // cannot be reconstructed from the aggregate geometry scores.
        void apply(const LayerAnalysis& a,DepthConfidence::Decision spatial,double now,
                   bool recent_active,const DepthSignals* signal) {
            expire(now,recent_active);
            edges=a.edges;
            coverage=a.coverage;
            upright=a.upright;
            flipped=a.flipped;
            const float best=std::max(upright,flipped);
            decision=spatial;
            featureless=signal && signal->token==token && DepthConfidence::featureless(a,*signal);
            const bool support=!decision.sign && validated && recent_active &&
                signal && signal->token==token && DepthConfidence::supported(a,orientation,*signal);
            if (support) {
                decision.evidence=GeometryEvidence::Continuity;
                support_until=std::min(now+support_ms,confirmed+trust_ms+max_extra_ms);
            }
            if (support || (!featureless && (coverage>=.50f || edges<100 || (!decision.sign && best>.075f)))) {
                uncertain=true;
                votes.ambiguous(orientation,edges,coverage,upright,flipped);
                if (!checking) bad=0;
                return;
            }
            uncertain=false;
            if (decision.sign) {
                const int sign=decision.sign;
                // The witnesses only vouch for an upright depth.
                if (sign<0) witness.reset();
                // A reversed view cannot confirm the old one.
                if (orientation!=sign) {
                    if (validated || checking) suspend();
                    if (orientation) {
                        confidence={};
                        decision=confidence.evaluate(a,0);
                    }
                    votes.reset();
                    orientation=sign;
                }
                bad=0;
                score=votes.good() || checking || validated ? score*.65f+best*.35f : best;
                const bool consensus=votes.positive(now);
                confirmed=now;
                support_until=-1e9;
                if (checking || consensus) {
                    validated=true;
                    checking=needs_votes=rejected=false;
                }
                if (validated) confidence.learn(a,decision);
            } else {
                // One contradiction stops publication immediately. Only an
                // active, proven route may ask for a private confirmation.
                const bool verify=validated && recent_active;
                if (validated || checking) suspend();
                else votes.reset();
                checking=verify;
                bad=std::min(bad+1,3);
                if (bad>=3) { rejected=true; score=0; }
            }
        }
    };
    // The sole survivor of a brief route loss is a scheduling hint. Even
    // the same texture must qualify from scratch under a new token.
    struct Retry {
        uint64_t resource=0;
        uintptr_t queue=0;
        DepthSite site{};
        bool reversed=false;
        double confirmed=-1e9;
        bool matches(const Track& t,double now) const {
            return resource && t.resource==resource && t.queue==queue && t.site==site &&
                t.reversed==reversed && now>=confirmed && now-confirmed<3000.;
        }
    };
    // A recipe from an earlier play. It puts its source first in the queue and
    // asks three agreements of the witnesses instead of five.
    // It is dropped at the first contradiction, and after ten seconds
    // without an agreement: everything is then as if it had not been there.
    void output(uint32_t width,uint32_t height) { width_=width; height_=height; }
    void expect(const DepthRecipe& r) { expected_=r; agreed_=-1; }
    bool expecting() const { return expected_.valid(); }
    // What has given relief for five seconds, to be kept for the next play.
    DepthRecipe learned(double now) const {
        return steady_.valid() && now-steady_at_<1000. && now-steady_since_>=5000. ? steady_ : DepthRecipe{};
    }
    static constexpr double lineage_ms=1800.;
    static double interval(const Track& t,bool retry,double now=1e18) {
        if (t.pooled(now)) return 75.;
        const bool local=t.decision.evidence==GeometryEvidence::Regional ||
                         t.decision.evidence==GeometryEvidence::Adaptive;
        if (t.validated && !t.uncertain) return local ? 250. : 850.;
        if (t.rejected && !t.votes.good())
            return t.witness.agreements(now)>=2 ? 75. : retry && !t.featureless ? 125. : 250.;
        return 75.;
    }
    void reset() {
        tracks_.clear(); active_=0; frame_=0; next_=0; retry_={}; end_recovery();
        agreed_=-1; steady_={};
    }
    // A missed private copy never supplies pixels. Only the exact same
    // validated route may keep its votes for two missing source pictures.
    void delivered(double now) {
        last_pair_=now; delivered_=active_; gaps_=0;
        const auto* source=lineage(active_);
        if (source && source->site!=DepthSite::ScenePass && source->site!=DepthSite::AcrossQueuesScene) {
            full_=source->local_support(now) && (source->site==DepthSite::Present ||
                source->site==DepthSite::AcrossLists || source->site==DepthSite::AfterWrite)
                ? source->token : 0;
            full_at_=now;
        }
        if (const auto* t=lineage(active_); t && t->validated)
            retry_={t->resource,t->queue,t->site,t->reversed,t->confirmed};
    }
    void end_recovery() { last_pair_=-1e9; delivered_=full_=0; gaps_=0; }
    bool recent(double now) const { return now>=last_pair_ && now-last_pair_<95.; }
    bool brief_gap(double now) const { return briefly_hold_local_depth(now,last_pair_); }
    bool expired_gap(double now) const { return gaps_ && !recent(now); }
    // The pair on screen belongs to a lineage that still has its evidence.
    bool holding(double now) const {
        const auto* t=lineage(delivered_);
        return t && t->shared && t->shown(now) && recent(now);
    }
    bool wait_for_route(double now) {
        if (!recent(now) || (gaps_>=2 && !holding(now))) return false;
        ++gaps_;
        return true;
    }
    bool skip_missing_copy(uint64_t depth,bool reversed,double now,uintptr_t writer=0) {
        const auto* t=lineage(active_);
        // In a pool, the texture bound last may serve another purpose now.
        if (!t || t->lineage!=delivered_ || t->pooled(now) || t->queue!=writer ||
            t->site!=DepthSite::AcrossQueuesSaved || t->resource!=depth || t->reversed!=reversed ||
            !((t->validated && now-t->confirmed<Track::trust_ms) || t->witness.open(now))) return false;
        return wait_for_route(now);
    }
    void forget_queues(bool transient=false) {
        if (!transient && across_queues(retry_.site)) retry_={};
        std::erase_if(tracks_,[&](const Track& t){
            return across_queues(t.site) && !(transient && t.shared);
        });
    }
    // A lineage survives the textures its game gives back.
    void forget(uint64_t resource) {
        if (retry_.resource==resource) retry_={};
        for (auto& t:tracks_) if (t.shared) t.release(resource);
        std::erase_if(tracks_,[&](const Track& t){return t.resource==resource;});
    }
    // Written by two queues, or after the colour it should belong to.
    void disorder(uint64_t resource) {
        if (const auto* t=track(full_); t && t->resource==resource) full_=0;
        std::erase_if(tracks_,[&](const Track& t){return t.shared && t.member(resource);});
    }
    const Track* observe(uint64_t token,const LayerAnalysis& a) {
        return observe(token,a,clock_);
    }
    const Track* observe(uint64_t token,const LayerAnalysis& a,double now,const DepthSignals* signal=nullptr) {
        for (auto& t:tracks_) if (t.had(token)) {
            const bool trusted=t.validated || t.checking;
            t.observe(a,now,t.lineage==active_ && active_==delivered_ && recent(now),signal);
            if (t.foreseen && t.decision.sign && (t.decision.sign<0)!=(expected_.flipped!=0)) expected_={};
            if (trusted && !t.checking && !t.shown(now) && t.lineage==active_) end_recovery();
            return &t;
        }
        return nullptr;
    }
    // The same measurement, judged against its shifted copies. It may arrive
    // later than observe(), never for a token that has been forgotten.
    const Track* testify(uint64_t token,const WitnessReading& reading,double now) {
        for (auto& t:tracks_) if (t.had(token)) {
            t.witness.add(reading.verdict,now,t.foreseen && expecting() ? 3 : 5);
            if (t.foreseen && reading.verdict==WitnessVerdict::Agree) agreed_=now;
            if (t.foreseen && reading.verdict==WitnessVerdict::Against) expected_={};
            t.reading=reading;
            return &t;
        }
        return nullptr;
    }
    const Track* lineage(uint64_t id) const {
        for (const auto& t:tracks_) if (id && t.lineage==id) return &t;
        return nullptr;
    }
    const Track* track(uint64_t token) const {
        for (const auto& t:tracks_) if (t.token==token) return &t;
        return nullptr;
    }
    // A survey may rank several routes. A GPU submission can carry only
    // one foreign depth texture, one queue and that texture's own receipt.
    static bool valid_source(const Candidate& c,bool stamped) {
        if (c.site==DepthSite::AcrossQueuesScene) return c.queue && stamped;
        return across_queues(c.site)==(c.queue!=0) &&
               (!stamped || c.site==DepthSite::AcrossQueuesSaved);
    }
    static bool separate_probe(const std::vector<Candidate>& options,Pick p) {
        return p.show>=0 && p.probe>=0 && p.show!=p.probe &&
            size_t(p.show)<options.size() && size_t(p.probe)<options.size() &&
            (across_queues(options[p.show].site) || across_queues(options[p.probe].site));
    }
    const Track* tracked(const std::vector<Candidate>& options,int index) const {
        if (index<0 || size_t(index)>=options.size()) return nullptr;
        const auto& c=options[size_t(index)];
        const auto* t=track(c.token);
        return t && t->resource==c.scene.depth && t->reversed==c.reversed && t->site==c.site && t->queue==c.queue ? t : nullptr;
    }
    // A partial copy cannot bootstrap a scene from witnesses alone. Its own
    // measurements may bridge a change of checkpoint only alongside a recent
    // proven full image from the very same main surface. A partial image
    // never resets the full-image clock, even after successful publication.
    bool scene_supported(const Track& t,uint64_t main,double now) const {
        if (t.site==DepthSite::AcrossQueuesScene) {
            // This route has its own token and cannot borrow support from
            // a complete copy. Require fresh spatial or witness consensus.
            if (t.checking || t.featureless || t.witness.contested() ||
                t.reading.verdict==WitnessVerdict::Against) return false;
            return (t.validated && !t.rejected && !t.bad) ||
                   (t.orientation>=0 && t.edges>=100 && t.coverage<.5f && t.upright>t.flipped &&
                    t.witness.open(now) && t.witness.agreements(now)>=5 && !t.witness.against());
        }
        if (t.rejected || t.bad || t.checking || t.witness.contested()) return false;
        if (t.validated) return true;
        if (!main || main!=t.resource || !recent(now) || now<full_at_ || now-full_at_>=95. ||
            t.featureless || !t.aligned(now)) return false;
        const auto* full=track(full_);
        return full && full->resource==main && full->reversed==t.reversed &&
               full->orientation>=0 && full->local_support(now);
    }
    // Preserve the familiar path while a safe primary is unchallenged.
    // A speculative substitute always needs independent positive evidence.
    Pick choose(std::vector<Candidate>& options,double now,bool can_probe,bool recovering=false,
                uint64_t local_main=0) {
        clock_=now;
        ++frame_;
        // Never transfer a geometry vote to another writer, even if a game
        // recycles a resource or switches queue without resizing the output.
        std::erase_if(tracks_,[&](const Track& t){
            if (!across_queues(t.site)) return frame_-t.seen>120;
            if (t.shared) return now-t.here>=lineage_ms ||
                std::any_of(options.begin(),options.end(),[&](const Candidate& c){
                    return across_queues(c.site) && c.queue!=t.queue && t.member(c.scene.depth);
                });
            return std::none_of(options.begin(),options.end(),[&](const Candidate& c){
                return c.scene.depth==t.resource && c.site==t.site && c.reversed==t.reversed && c.queue==t.queue;
            });
        });
        if (expecting() && agreed_>=0 && now-agreed_>=10000.) expected_={};
        Pick pick;
        int verify=-1,local_probe=-1;
        float leader=-1,promising=-1;
        bool established=false;
        double oldest=1e30;
        for (int i=0;i<int(options.size());++i) {
            auto& o=options[i];
            auto& t=follow(o);
            t.seen=frame_;
            t.here=now;
            o.token=t.token;
            t.foreseen=expecting() && foreseen(o);
            if (t.foreseen && agreed_<0) agreed_=now;       // ten seconds from its first picture
            t.expire(now,t.lineage==active_ && active_==delivered_ && recent(now));
            // Other evidence already vouches for this picture: nothing to hide
            // while the first rule makes up its mind.
            if (t.checking && !t.witness.open(now)) verify=i;
            if (t.shown(now) && t.lineage==active_) established=true;
            if (!t.validated && t.votes.good()>0) promising=std::max(promising,t.score);
            const bool pass=o.site==DepthSite::ScenePass || o.site==DepthSite::AcrossQueuesScene;
            if (pass ? scene_supported(t,local_main,now) :
                       (t.shown(now) || (!across_queues(o.site) && options.size()==1 &&
                                o.primary && !t.needs_votes && !t.rejected))) {
                const float rank=(t.vouched(now)?t.score:.12f)+(t.lineage==active_?.09f:0.f)
                                +(o.primary?.025f:0.f);
                if (rank>leader) { pick.show=i; leader=rank; }
            }
            const double period=pass && t.validated ? 125. : interval(t,retry_.matches(t,now),now);
            // A new token still needs three independent measurements. Only
            // shorten the sampling interval while a recent pair is on screen.
            const bool rapid=recovering && recent(now) && options.size()==1 &&
                o.site==DepthSite::AcrossQueuesSaved && !t.validated && !t.rejected && !t.bad;
            // Both the scene pass and the full copy on return after a redraw
            // need three positive samples. Bound the burst on a blank menu.
            const bool main_copy=local_main && t.resource==local_main && !t.queue && t.saved_local_scene();
            const bool initial_pass=(main_copy || o.site==DepthSite::AcrossQueuesScene ||
                (t.saved_local_scene() && t.site!=DepthSite::AfterWrite)) &&
                t.initial_samples<3 && !t.validated && !t.rejected && !t.bad &&
                t.votes.good()<3 && now-t.last>=8 && now>=next_-52;
            if (can_probe && main_copy && initial_pass) local_probe=i;
            if (can_probe && (rapid || initial_pass || (now-t.last>=period && now>=next_))) {
                // Every other turn at most, however many sources match it and
                // whatever texture they use: the others must not wait.
                const double since=t.foreseen && !t.shown(now) && !favoured_ ? t.last-1e12 : t.last;
                if (since<oldest) {
                    oldest=since;
                    pick.probe=i;
                }
            }
        }
        // The busiest surface gets measured first. A weaker view may reach
        // three votes one turn earlier than the real scene. Do not display
        // it during that gap, or interrupt an established stereo view.
        if (!established && options.size()>1 && promising>leader) pick.show=-1;
        // Do not renew last_pair_ during review. A busy probe slot cannot
        // postpone the 95 ms limit. A weaker rival may also have three
        // positive votes. Give the stronger route its confirmation first.
        if (verify>=0) {
            const auto* previous=tracked(options,verify);
            if (previous && (pick.show<0 || previous->score>leader))
                return {-1,can_probe ? verify : -1,true};
            for (auto& t:tracks_) if (t.checking) t.suspend();
        }
        // A probe is never authority to switch to flat. If a local scene
        // changed its checkpoint, measure the new token privately during
        // the SAME short grace period used for an absent copy. A rival
        // texture must not delay the first three measurements. No vote,
        // depth pixels or timestamps are copied from the preceding route.
        if (pick.show<0 && local_main) {
            if (local_probe>=0) pick.probe=local_probe;
            const auto* old=lineage(delivered_);
            if (brief_gap(now) && old && old->resource==local_main && old->local_support(now) &&
                std::all_of(options.begin(),options.end(),[&](const Candidate& c){
                    if (c.queue) return false;
                    if (c.scene.depth!=local_main) return true;
                    const auto* t=track(c.token);
                    // A rejected alternate can never supply pixels. A single
                    // missed writer need not evict the last proven pair.
                    return t && t->saved_local_scene() && t->reversed==old->reversed &&
                           !t->witness.contested() &&
                           ((!t->bad && !t->rejected) ||
                            (t->token!=old->token && t->site==DepthSite::AfterWrite));
                })) {
                pick.hold=true;
                return pick;
            }
        }
        // Nothing of the lineage on screen in this picture: keep its last
        // pair for the same short gap, and measure what there is privately.
        if (pick.show<0 && holding(now)) {
            pick.hold=true;
            return pick;
        }
        active_=pick.show<0?0:track(options[pick.show].token)->lineage;
        if (pick.show>=0) keep(options[pick.show],*track(options[pick.show].token),now);
        return pick;
    }
    void submitted(uint64_t token,double now) {
        next_=now+60;
        for (auto& t:tracks_) if (t.token==token) {
            t.last=now;
            if ((t.saved_local_scene() || t.site==DepthSite::AcrossQueuesScene) &&
                t.initial_samples<3) ++t.initial_samples;
            favoured_=t.foreseen;
        }
    }
private:
    DepthRecipe describe(const Candidate& c,bool flipped) const {
        return {uint32_t(c.site),uint32_t(c.queue!=0),c.format,c.samples,uint32_t(c.reversed),uint32_t(flipped),
                size_ratio(c.scene.shape.width,width_),size_ratio(c.scene.shape.height,height_)};
    }
    bool foreseen(const Candidate& c) const {
        auto r=describe(c,expected_.flipped!=0);
        const auto alike=[](uint32_t a,uint32_t b) { return std::max(a,b)-std::min(a,b)<=3; };
        if (!alike(r.width_ratio,expected_.width_ratio) || !alike(r.height_ratio,expected_.height_ratio)) return false;
        r.width_ratio=expected_.width_ratio;
        r.height_ratio=expected_.height_ratio;
        return r==expected_;
    }
    // Only what is on screen by its own evidence.
    void keep(const Candidate& c,const Track& t,double now) {
        if (!t.shown(now) || c.site==DepthSite::ScenePass || c.site==DepthSite::AcrossQueuesScene) return;
        const auto r=describe(c,t.orientation<0);
        if (!(r==steady_) || now-steady_at_>=1000.) { steady_=r; steady_since_=now; }
        steady_at_=now;
    }
    // The track of this candidate: its own, or the lineage it inherits.
    Track& follow(const Candidate& o) {
        const auto shape=o.definition();
        const bool heir=o.heir && across_queues(o.site);
        Track* own=nullptr;
        Track* line=nullptr;
        for (auto& t:tracks_) {
            if (t.resource==o.scene.depth && t.site==o.site && t.reversed==o.reversed && t.queue==o.queue &&
                (heir || !t.shared || !t.pooled(clock_))) own=&t;
            if (heir && t.shared && t.shape==shape) line=&t;
        }
        if (line) {
            if (line->resource==o.scene.depth) return *line;
            line->bind(o.scene.depth,++serial_,clock_);
            const auto kept=line->lineage;
            std::erase_if(tracks_,[&](const Track& t){
                // A late scene pass and the full writer alternate on the
                // same pool. Keep their evidence strictly independent.
                const bool separate=t.shared && t.queue==o.queue && t.reversed==o.reversed &&
                    ((t.site==DepthSite::AcrossQueuesScene && o.site==DepthSite::AcrossQueuesSaved) ||
                     (o.site==DepthSite::AcrossQueuesScene && t.site==DepthSite::AcrossQueuesSaved));
                return !separate && t.lineage!=kept && t.resource==o.scene.depth && across_queues(t.site);
            });
            return *std::find_if(tracks_.begin(),tracks_.end(),[&](const Track& t){return t.lineage==kept;});
        }
        if (!own) {
            tracks_.push_back({o.scene.depth,++serial_,o.site,o.reversed,o.queue});
            own=&tracks_.back();
            own->lineage=own->token;
        }
        if (heir) { own->shared=true; own->shape=shape; }
        return *own;
    }
    Retry retry_;
    uint64_t frame_=0,serial_=0,active_=0,delivered_=0;
    double next_=0,clock_=0;
    double last_pair_=-1e9;
    uint64_t full_=0;
    double full_at_=-1e9;
    uint32_t width_=0,height_=0;
    DepthRecipe expected_,steady_;
    double agreed_=-1,steady_at_=-1e9,steady_since_=0;
    bool favoured_=false;       // the last measurement was of the recipe's source
    unsigned gaps_=0;
    std::vector<Track> tracks_;
};

} // namespace sj3d
