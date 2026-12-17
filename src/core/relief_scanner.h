// Per-connection prediction. Only a bounded damping command can leave here.
// No depth, admission decision, trust deadline or image is stored or changed.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace sj3d {
class ReliefScanner {
public:
    using Id=std::uint64_t;
    enum Phase : unsigned { Established, FirstReturn, SecondReturn, Partial, Watch, Count };
    struct Counts { Id trials=0, losses=0; };
    struct Prediction {
        Phase phase=Established;
        Counts history{};
        double baseline=0, risk=0;
    };
    struct Plan {
        Id id=0;
        double ms=0;
        Prediction prediction{};
        float damping=0;
        Id witness=0;
    };
    struct Observation {
        bool accepted=false, loss=false, returned=false, scored=false, warning=false;
        Id previous=0;
        Prediction forecast{}; // immutable prediction from the previous presentation
    };
    struct Totals {
        Counts global{};
        std::array<Counts,Count> phases{};
        Id stereo=0, flat=0, returns=0, timely=0, late=0, warningLosses=0;
        Id meters=0, zeroAfter=0, zeroBefore=0, unpaired=0, maskErrors=0;
        Id damped=0, dampedLosses=0;
        double squared=0, referenceSquared=0;
    };
    const Totals& totals() const { return totals_; }
    const Prediction& current() const { return next_; }
    void reset() { *this=ReliefScanner{}; }
    // A warning is contextual only. Join it to an actual receipt for its
    // route. No signal is inferred from silence, a stale token or a hole.
    void clear_route() { route_={}; proof_={}; }
    void watch(Id token,Id picture,Id tick,bool weak) {
        if(!token || !picture) return;
        auto& r=route_[token%route_.size()];
        if(r.token!=token || picture>=r.picture) r={token,picture,tick,weak};
    }
    void publication(Id token,Id id,Id tick,Id stamp) {
        if(!id || id<=proof_.picture) return;
        const auto& r=route_[token%route_.size()];
        proof_={token,id,tick,token && stamp && r.token==token && r.weak &&
                r.picture<=id && r.tick<=tick && tick-r.tick<=250};
    }
    // Called before drawing the current admitted original. Learn only when
    // the next distinct Present succeeds. Neither redraws nor GPU meter
    // readbacks can train the controller or feed its own attenuation back.
    Plan prepare(Id id,double ms,unsigned mask=0) const {
        if(!id || !std::isfinite(ms) || ms<=0 || id<last_) return {};
        if(id==last_) return ms==applied_.ms ? applied_ : Plan{};
        const bool adjacent=live_ && ms>applied_.ms && ms-applied_.ms<=150.;
        const bool weak=adjacent && proof_.weak && proof_.picture>=last_ && proof_.picture<=id;
        const Phase phase=mask ? Partial : recovering_ ? FirstReturn :
            (adjacent && next_.phase==FirstReturn) ? SecondReturn : weak ? Watch : Established;
        const auto all=totals_.global, local=totals_.phases[phase];
        const double base=(double(all.losses)+.5)/(double(all.trials)+1.);
        // Back off to the whole connection for rare phases. No learned
        // excess risk means no attack, even during an uncertain interval.
        const double risk=(double(local.losses)+16.*base)/(double(local.trials)+16.);
        const double excess=phase==Established ? 0. : std::max(0.,risk-base);
        const double target=excess/(.10+excess);
        const double prior=adjacent ? applied_.damping : 0.;
        const double share=adjacent ? -std::expm1(-(ms-applied_.ms)/(target>prior ? 35. : 120.)) : 1.;
        const double value=prior+share*(target-prior);
        return {id,ms,{phase,local,base,risk},float(value<.001 ? 0. : value),weak ? proof_.picture : 0};
    }
    // A user-requested flat view or an occluded output is not a negative label.
    void gap() {
        last_=pending_=0;
        live_=recovering_=false;
        recent_={};
        next_={};
        applied_={};
        clear_route();
    }
    void denied(Id receipt) {
        // This channel is drained asynchronously. Never turn a retrospective
        // signal into a successful prediction by sorting records by GPU time.
        if (!receipt || !live_ || receipt<=last_) { ++totals_.late; return; }
        if (!pending_ || receipt<pending_) pending_=receipt;
    }
    Observation shown(Id id,bool stereo,unsigned mask=0) {
        return shown(id,stereo,mask,Plan{});
    }
    Observation shown(Id id,bool stereo,unsigned mask,const Plan& plan) {
        Observation out;
        if (!id || id<=last_) return out;
        out.accepted=true;
        out.previous=last_;
        if (live_) {
            out.scored=true;
            out.forecast=next_;
            out.loss=!stereo;
            totals_.dampedLosses+=out.loss && applied_.damping>0;
            if (pending_ && pending_<=id) {
                ++totals_.timely;
                totals_.warningLosses+=out.loss;
                out.warning=true;
                pending_=0;
            }
            // Resolve the pending target once, before learning from it.
            auto& local=totals_.phases[next_.phase];
            ++local.trials;
            ++totals_.global.trials;
            local.losses+=out.loss;
            totals_.global.losses+=out.loss;
            const double a=next_.risk-double(out.loss);
            const double b=next_.baseline-double(out.loss);
            totals_.squared+=a*a;
            totals_.referenceSquared+=b*b;
        }
        last_=id;
        applied_={};
        if (!stereo) {
            ++totals_.flat;
            recovering_|=live_;
            live_=false;
            pending_=0;
            next_={};
            return out;
        }
        out.returned=recovering_;
        totals_.returns+=out.returned;
        recovering_=false;
        live_=true;
        recent_[totals_.stereo%recent_.size()]={id,mask};
        ++totals_.stereo;
        if(plan.id==id) {
            applied_=plan;
            next_=plan.prediction;
            totals_.damped+=applied_.damping>0;
            return out;
        }
        // First two originals are separate because regional proof explicitly
        // requests an independent successor. The first acquisition isn't a return.
        const Phase phase=mask ? Partial : out.returned ? FirstReturn :
            (out.scored && out.forecast.phase==FirstReturn) ? SecondReturn : Established;
        const auto all=totals_.global, local=totals_.phases[phase];
        const double base=(double(all.losses)+.5)/(double(all.trials)+1.);
        const double risk=(double(local.losses)+base)/(double(local.trials)+1.);
        next_={phase,local,base,risk};
        return out;
    }

    // The existing asynchronous meter may arrive after the next image.
    // Attribute it by original only. Missing samples cannot mean zero.
    void power(Id id,unsigned mask,const std::array<std::uint32_t,36>& cells) {
        for (auto& slot:recent_) {
            if (!id || slot.id!=id) continue;
            if (slot.mask!=mask) { ++totals_.maskErrors; return; }
            slot.id=0;
            std::uint64_t count=0,before=0,after=0;
            for (unsigned k=0;k<12;++k) {
                if (!cells[3*k]) continue;
                count+=cells[3*k];
                before+=cells[3*k+1];
                after+=cells[3*k+2];
                if ((mask&(1u<<k)) && cells[3*k+2]) ++totals_.maskErrors;
            }
            if (!count) { ++totals_.unpaired; return; }
            ++totals_.meters;
            if (!before) ++totals_.zeroBefore;
            else if (!after) ++totals_.zeroAfter;
            return;
        }
        ++totals_.unpaired;
    }
private:
    struct Route { Id token=0,picture=0,tick=0; bool weak=false; };
    std::array<Route,64> route_{};
    Route proof_{};
    Plan applied_{};
    struct Slot { Id id=0; unsigned mask=0; };
    std::array<Slot,16> recent_{};
    Id last_=0,pending_=0;
    bool live_=false,recovering_=false;
    Prediction next_{};
    Totals totals_{};
};
} // namespace sj3d
