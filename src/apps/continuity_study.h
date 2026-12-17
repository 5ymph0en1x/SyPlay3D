// Offline only. Compare additional retention at the recorded probe instants.
// Never feed a hypothetical decision back into the real vote history.
#pragma once
#include "apps/reacquisition.h"
#include <array>
#include <charconv>
#include <map>
#include <string_view>
#include <string>
#include <vector>

namespace sj3d::replay {

struct StudyResult {
    enum Rule : unsigned { Spatial=1, Renewal=2, Memory=4, All=7 };
    struct Row {
        uint64_t picture,token,tick,reference;
        unsigned common;
        bool direct,spatial,handover,dark,recorded,baseline;
        // Bits 0..7 represent the power set. Bit 8 repeats All with
        // comparisons against the immediately preceding original only.
        unsigned extra=0;
        RecoveryRow recovery{};
        bool adds(unsigned model) const { return (extra & (1u<<model))!=0; }
    };
    std::vector<Row> rows;
    unsigned unsafe=0,invalid_layers=0;
};

// A geometry probe proves completion on its own token. Cross-token memory
// needs more: an observed depth delivery, a matching stamped submission
// and its feedback in the lifecycle stream. A session-wide token lookup
// could otherwise use a writer that was first observed in the future.
class ResourceHistory {
    struct Key {
        uint64_t id=0,birth=0,format=0,samples=0,writer=0,present=0;
        std::string size;
        int reversed=-1;
        bool operator==(const Key&) const = default;
    };
    struct Event {
        uint64_t picture=0,tick=0,token=0,ok=0,feedback=0;
        Key key;
        bool delivered=false,sampled=false;
    };
    std::multimap<uint64_t,std::string> lines_;
    Event delivery_,pending_;
    bool verified_=false;
    static constexpr std::string_view counters=" GPU ok/bad ";

    static uint64_t field(std::string_view line,std::string_view name,uint64_t fallback=0) {
        const auto i=line.find(name);
        if (i==line.npos) return fallback;
        const auto s=line.substr(i+name.size());
        uint64_t n=0;
        const auto [end,error]=std::from_chars(s.data(),s.data()+s.size(),n);
        return error==std::errc{} && (end==s.data()+s.size() || *end==' ' || *end=='/') ? n : fallback;
    }
    void apply(std::string_view line,uint64_t picture) {
        const auto bar=line.find(" | R");
        const auto frame=line.substr(0,bar);
        if (frame.find(" destroy")!=frame.npos) {
            if (field(line," | R")==delivery_.key.id) clear();
            return;
        }
        if (bar==line.npos || frame.find(counters)==frame.npos) {
            clear();
            return;
        }
        // Only a primary, unambiguous single option may supply a handover.
        const auto body=line.substr(bar+3);
        const auto surface=body.substr(0,body.find(" | "));
        const auto shape=surface.find(" fmt ");
        if (shape==surface.npos || surface.find(" primary #")==surface.npos ||
            surface.find(" across queues (saved) reversed ")==surface.npos ||
            surface.find(" mixed")!=surface.npos || surface.find(" excluded ")!=surface.npos ||
            surface.find(" unknown-state")!=surface.npos || field(surface," armed ")!=1 ||
            field(frame," options ")!=1) {
            clear();
            return;
        }
        const auto start=surface.rfind(' ',shape-1);
        if (start==surface.npos) { clear(); return; }
        Event e;
        e.picture=picture; e.tick=field(frame," tick "); e.token=field(surface," primary #");
        e.ok=field(frame," GPU ok/bad "); e.feedback=field(frame," result-for ");
        e.key={field(surface,"R"),field(surface," born "),field(surface," fmt "),field(surface," msaa "),
               field(surface," writer Q"),field(frame," present Q"),std::string(surface.substr(start+1,shape-start-1)),
               int(field(surface," reversed ",2))};
        const auto& k=e.key;
        if (!k.id || !k.birth || !k.format || !k.samples || !k.writer || !k.present ||
            !e.token || !e.tick || k.writer!=field(surface," last Q") || k.reversed<0 || k.reversed>1) {
            clear();
            return;
        }
        if (delivery_.token && (!(delivery_.key==k) || e.ok<delivery_.ok)) clear();
        const auto stamp=field(frame," expected ");
        const bool stamped=stamp && stamp==field(surface," stamp ");
        e.delivered=stamped && frame.find(" depth selected #")!=frame.npos && field(frame," selected #")==e.token;
        e.sampled=stamped && field(frame," probe #")==e.token &&
            (frame.find(" flat selected #0 ")!=frame.npos ||
             frame.find(" private-probe selected #0 ")!=frame.npos);
        if (e.delivered) { clear(); delivery_=e; }
        if (!delivery_.token || delivery_.token==e.token) return;
        if (e.sampled && !pending_.token && e.ok>delivery_.ok) pending_=e;
        if (pending_.token && (e.token!=pending_.token || e.ok<pending_.ok ||
            frame.find(" rejected")!=frame.npos || frame.find(" expired")!=frame.npos)) {
            clear(); return;
        }
        if (pending_.token && e.feedback==pending_.picture && e.ok>pending_.ok &&
            e.picture>pending_.picture && e.tick>=pending_.tick) verified_=true;
    }
public:
    void clear() { delivery_={}; pending_={}; verified_=false; }
    void record(std::string_view line) {
        const auto p=field(line,"picture ");
        if (p) lines_.emplace(p,line);
    }
    bool advance(const DepthSignals& s,bool& route_lost) {
        bool uninterrupted=true;
        while (!lines_.empty() && lines_.begin()->first<=s.picture) {
            const auto next=lines_.begin();
            const std::string_view line=next->second;
            const auto frame=line.substr(0,line.find(" | R"));
            const auto tick=field(frame," tick ");
            const auto gpu=frame.find(counters);
            if (frame.find(" hold-route ")!=frame.npos || frame.find(" hold-copy ")!=frame.npos ||
                frame.find(" hold-state ")!=frame.npos || frame.find(" options 0 ")!=frame.npos)
                route_lost=true;
            // Invalidate even a running lease on explicit contrary evidence.
            // Missing lifecycle samples are normal outside incident windows.
            if (!tick || tick>s.tick || frame.find(" reset")!=frame.npos ||
                frame.find(" failed")!=frame.npos ||
                (frame.find(" destroy")!=frame.npos && field(line," | R")==s.resource) ||
                (gpu!=frame.npos && field(frame.substr(gpu+counters.size()),"/",1)!=0)) {
                clear();
                uninterrupted=false;
            } else apply(line,next->first);
            lines_.erase(next);
        }
        return uninterrupted;
    }
    bool confirms(const DepthSignals& s,uint64_t first,uint64_t tick,uint64_t previous,uint64_t proof) const {
        return verified_ && proof && delivery_.token==previous && delivery_.tick>=proof &&
            pending_.token==s.token && pending_.key.id==s.resource && pending_.picture==first &&
            pending_.tick==tick && tick>=delivery_.tick && s.tick>=tick &&
            s.tick-proof<=uint64_t(DepthSurvey::Track::support_ms);
    }
};

class ContinuityStudy {
    using R=StudyResult;
    ContinuityEvidence history_of_probes_;
    uint64_t proven_=0,proof_tick_=0;
    bool proof_flip_=false;
    std::array<ContinuityWindow,9> windows_{};
    Reacquisition recovery_;
    bool first_after_change_=false;

public:
    ResourceHistory history;
    void interrupt_recovery() { recovery_={}; }
    void gap() {
        history_of_probes_={}; proven_=proof_tick_=0;
        first_after_change_=false; windows_={}; history.clear(); recovery_={};
    }
    void add(StudyResult& out,const DepthSignals& s,const LayerAnalysis& a,
             GeometryEvidence vote,uint64_t selected,bool recorded,bool baseline,
             int orientation,bool saved,const RecoveryOptions* recovery=nullptr,std::string_view route={}) {
        bool route_lost=false;
        if (!history.advance(s,route_lost)) gap();
        const auto evidence=history_of_probes_.measure(s,a,vote,selected,baseline,orientation);
        const auto& current=history_of_probes_.last;
        const auto& prior=history_of_probes_.older;
        const bool dark=evidence.check==ContinuityCheck::Dark;
        // Only the offline variants can seed a fresh window across two tokens.
        const bool handover=saved && first_after_change_ && evidence.check==ContinuityCheck::Ready &&
            prior.clear && (current.global || prior.global) && (current.mask & prior.mask) &&
            proof_flip_==s.flip && history.confirms(s,prior.picture,prior.tick,proven_,proof_tick_);
        auto& row=out.rows.emplace_back(R::Row{s.picture,s.token,s.tick,s.reference,evidence.common,
            evidence.direct,evidence.spatial,handover,dark,recorded,baseline});
        for (unsigned model=1;model<windows_.size();++model) {
            const unsigned flags=model==8 ? R::All : model;
            auto& window=windows_[model];
            if ((flags&R::Memory) && handover) window.until=s.tick+ContinuityWindow::duration;
            window.step(evidence,prior.base,flags&R::Spatial,flags&R::Renewal,model==8);
            if (window.until>s.tick) row.extra|=1u<<model;
        }
        if (recovery) {
            if (route_lost) recovery_={};
            row.recovery=recovery_.observe(history_of_probes_,evidence,s,a,*recovery,route);
            out.invalid_layers+=row.recovery.invalid;
        }
        if (dark && (baseline || row.extra || row.recovery.clock_extra ||
                     row.recovery.candidate || row.recovery.guarded)) ++out.unsafe;
        first_after_change_=saved && prior.base && prior.token==proven_ &&
            prior.resource==s.resource && prior.flip==s.flip && s.token!=prior.token;
        if (saved && current.base && a.flip_y && (*a.flip_y==s.flip)) {
            proven_=s.token;
            proof_tick_=s.tick;
            proof_flip_=s.flip;
        }
    }
};
} // namespace sj3d::replay
