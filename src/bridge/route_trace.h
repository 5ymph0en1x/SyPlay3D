// Diagnostic channel for D3D12 route changes. No texture, pointer or native
// queue identity crosses the mapping. Only real GPU receipts can set proof.
#pragma once
#include "bridge/geometry_log.h"
#include <array>
#include <cstring>

namespace sj3d {
// Timestamps here are in the same QPC milliseconds as the live survey.
// A missing deadline stays absent, even if an old track had a confirmation.
struct TrustWindow {
    double base=-1,support=-1;
    GeometryState state=GeometryState::Expired;
    template<class Track>
    static TrustWindow read(const Track* t) {
        if(!t) return {};
        return {std::max(t->validated?t->confirmed+Track::trust_ms:-1.,std::max(-1.,t->witness.until())),
                t->validated && t->support_until>=0?t->support_until:-1.,t->state()};
    }
    bool live() const { return state==GeometryState::Validated || state==GeometryState::Uncertain; }
    double until() const { return std::max(base,support); }
};
struct RouteEvent {
    uint64_t picture=0,tick=0,token=0,resource=0,proof_picture=0,proof_stamp=0;
    uint32_t generation=0,writer=0,present=0,reversed=0,mask=0;
    DepthSite site{};
    char action[40]{},detail[56]{};
    TrustWindow prior{},next{};
    uint64_t probe=0;
    double submitted=-1,decision=-1;
    std::string report() const {
        char line[560];
        if(decision>=0) {
            std::snprintf(line,sizeof line,
                "Depth trust: picture %llu tick %llu generation %u R%llu #%llu phase %.40s "
                "probe %llu submitted_ms %.3f decision_ms %.3f before %s base_ms %.3f "
                "support_ms %.3f deadline_ms %.3f after %s next_ms %.3f",
                picture,tick,generation,resource,token,action,probe,submitted,decision,
                geometry_state(prior.state),prior.base,prior.support,prior.until(),
                geometry_state(next.state),next.until());
            return line;
        }
        std::snprintf(line,sizeof line,
            "Depth route: picture %llu tick %llu generation %u R%llu #%llu %s reversed %u "
            "writer Q%u present Q%u action %.40s exclusion %u (%.56s) receipt %llu stamp %llu",
            picture,tick,generation,resource,token,site_name(site),reversed,writer,present,action,mask,
            detail[0]?detail:"-",proof_picture,proof_stamp);
        return line;
    }
};
using RouteLog=GeometryChannel<RouteEvent,2,5>;

class RouteTrace {
    // The local key exists only until this route is retired. A slot never
    // transfers evidence to a new token, even on the same live texture.
    struct Slot {
        uint64_t key=0,refusal_picture=0;
        RouteEvent event{};
        TrustWindow previous{};
    };
    RouteLog log_;
    std::array<Slot,64> slots_{};
    uint32_t generation_=0;
    uint64_t picture_=0;
    bool enabled_=false,overflow_=false;

    void emit(RouteEvent event,const char* action) {
        event.picture=picture_;
        event.tick=GetTickCount64();
        strncpy_s(event.action,action,_TRUNCATE);
        log_.push(event);
    }
    void end(Slot& slot,const char* why,bool with_refusal) {
        if(!with_refusal || slot.refusal_picture!=picture_) {
            slot.event.mask=0;
            slot.event.detail[0]=0;
            if(with_refusal && across_queues(slot.event.site))
                strncpy_s(slot.event.detail,"no matching candidate",_TRUNCATE);
        }
        emit(slot.event,why);
        slot={};
    }
    Slot* find(uint64_t token) {
        for(auto& slot:slots_) if(slot.event.token==token) return &slot;
        return nullptr;
    }
public:
    bool create(LONG64 id) {
        enabled_=log_.create(id);
        return enabled_;
    }
    bool known(uint64_t token) { return token && find(token); }
    bool enabled() const { return enabled_ && generation_; }
    // Keep diagnostics on the existing channel without recording a
    // synthetic GPU receipt or changing the route's confirmation state.
    // The global last receipt may already describe a later completion.
    void publication(uint64_t token,uint64_t picture,uint64_t stamp,const char* detail,
                     const char* action="pair-output") {
        if(!enabled())return;
        RouteEvent event{};
        if(auto* slot=find(token))event=slot->event;
        event.generation=generation_;event.token=token;
        event.proof_picture=picture;event.proof_stamp=stamp;event.mask=0;
        strncpy_s(event.detail,detail,_TRUNCATE);
        emit(event,action);
    }
    void tracking(uint64_t token,const char* action,const char* detail) {
        if (!enabled()) return;
        RouteEvent event{};
        if (auto* slot=find(token)) event=slot->event;
        event.generation=generation_;
        event.token=token;
        event.mask=0;
        strncpy_s(event.detail,detail,_TRUNCATE);
        emit(event,action);
    }
    void frame(uint32_t generation,uint64_t picture) {
        if(!enabled_) return;
        picture_=picture;
        if(generation_!=generation) {
            reset("generation-change");
            generation_=generation;
            overflow_=false;
        }
    }
    void reset(const char* why) {
        if(enabled()) for(auto& slot:slots_) if(slot.event.token) end(slot,why,false);
    }
    void destroy(uint64_t key) {
        if(enabled()) for(auto& slot:slots_) if(slot.event.token && slot.key==key)
            end(slot,"resource-destroyed",false);
    }
    void queues(const char* why,bool with_refusal=false) {
        if(enabled()) for(auto& slot:slots_) if(slot.event.token && across_queues(slot.event.site))
            end(slot,why,with_refusal);
    }
    // When another eligible route exists on the same texture, describe
    // why the old identity could not match it. Numeric queue IDs are local.
    void alternative(uint64_t key,DepthSite site,bool reversed,uint32_t writer) {
        if(!enabled()) return;
        for(auto& slot:slots_) if(slot.event.token && slot.key==key && across_queues(slot.event.site)) {
            const auto& e=slot.event;
            const char* cause=e.site!=site?"capture site changed":
                e.reversed!=unsigned(reversed)?"Z direction changed":
                e.writer && writer && e.writer!=writer?"writer changed":nullptr;
            if(cause) {
                slot.refusal_picture=picture_;
                slot.event.mask=0;
                strncpy_s(slot.event.detail,cause,_TRUNCATE);
            }
        }
    }
    void refused(uint64_t key,uint32_t mask,const char* reason) {
        if(!enabled()) return;
        for(auto& slot:slots_) if(slot.event.token && slot.key==key) {
            slot.refusal_picture=picture_;
            slot.event.mask=mask;
            strncpy_s(slot.event.detail,reason?reason:"resource-excluded",_TRUNCATE);
        }
    }
    // Ask the already updated survey which tokens survived choose(). No
    // attempt to reproduce its timers, shortlist or queue validity rules.
    template<class Alive>
    void prune(Alive alive) {
        if(!enabled()) return;
        for(auto& slot:slots_) if(slot.event.token && !alive(slot.event.token))
            end(slot,across_queues(slot.event.site)?"route-no-longer-eligible":"local-track-aged-out",true);
    }
    void begin(uint64_t key,uint64_t id,uint64_t token,DepthSite site,bool reversed,
               uint32_t writer,uint32_t present) {
        if(!enabled() || !token || find(token)) return;
        RouteEvent e{};
        e.generation=generation_; e.resource=id; e.token=token; e.site=site;
        e.reversed=reversed; e.writer=writer; e.present=present;
        for(auto& slot:slots_) if(!slot.event.token) {
            slot={key,0,e};
            emit(e,"begin");
            return;
        }
        if(!overflow_) emit(e,"observer-capacity");
        overflow_=true;
    }
    // Called after the real decision. Reading these windows cannot extend
    // trust. An expiry in choose() can happen without any completed probe.
    void observed(uint32_t generation,uint64_t token,uint64_t probe,double submitted,
                  double decision,TrustWindow prior,TrustWindow next) {
        if(!enabled() || generation!=generation_) return;
        auto* slot=find(token);
        if(!slot) return;
        auto e=slot->event;
        e.probe=probe; e.submitted=submitted; e.decision=decision;
        e.prior=prior; e.next=next;
        slot->previous=next;
        emit(e,"observe");
    }
    void chosen(uint64_t token,double now,TrustWindow next) {
        if(!enabled()) return;
        auto* slot=find(token);
        if(!slot) return;
        const auto prior=slot->previous;
        slot->previous=next;
        if(!prior.live() || next.live()) return;
        auto e=slot->event;
        e.decision=now; e.prior=prior; e.next=next;
        emit(e,"choose");
    }
    static const char* scene_reason(unsigned prior_mask,bool saved,bool present) {
        return prior_mask?"resource excluded before scene choice":
               !present?"no scene selected":saved?"scene saved before clear":nullptr;
    }
    // Receipts can finish out of submission order or after retirement. The
    // last proof is always the highest confirmed picture for this token.
    void receipt(uint32_t generation,uint64_t token,uint64_t picture,uint64_t stamp,bool ok,bool current) {
        if(!enabled() || !token || generation!=generation_ || !stamp) return;
        auto* slot=find(token);
        auto e=slot?slot->event:RouteEvent{};
        e.generation=generation; e.token=token;
        e.proof_picture=picture; e.proof_stamp=stamp; e.mask=0; e.detail[0]=0;
        if(!slot) e.site=DepthSite::AcrossQueuesSaved;
        if(!current) emit(e,"receipt-cancelled");
        else if(!ok) emit(e,"receipt-mismatch");
        else if(!slot) emit(e,"verified-after-retirement");
        else {
            auto& last=slot->event;
            if(!last.proof_stamp) emit(e,"first-verified");
            if(picture>last.proof_picture) {
                last.proof_picture=picture;
                last.proof_stamp=stamp;
            }
        }
    }
};
} // namespace sj3d
