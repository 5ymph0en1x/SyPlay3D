// Compare identical spatial decisions at their recorded submission times.
// Neither missing probes nor future colours can supply evidence.
#pragma once
#include "apps/continuity_study.h"
#include "core/corner_sample.h"
#include <sstream>
#include <charconv>
#include <map>
#include <regex>
#include <string_view>

namespace sj3d::replay {

struct Probe {
    std::string stamp,route,state;
    uint64_t picture=0,token=0,selected=0;
    double ms=0;
    int edges=0,sign=0;
    unsigned normal=0,inverted=0;
    GeometryEvidence evidence{};
    float hud=0,upright=0,flipped=0;
    bool negative=false,legacy=false,coarse=false,early=false,interrupted=false;
};

struct SignalComparison {
    unsigned joined=0,unmatched=0,invalid=0,baseline_differences=0;
    unsigned supported=0,extra=0,fade=0,unsafe=0;
    struct Point {
        uint64_t picture,token;
        double ms;
        bool support,extra,fade,validated,ended;
    };
    struct Retry {
        uint64_t picture,next;
        double old_ms,new_ms,observed_ms;
    };
    std::vector<Point> points;
    std::vector<Retry> retries;
    struct Corner {
        CornerSample sample;
        bool candidate;
    };
    std::vector<Corner> corners;
    unsigned corner_lost=0,corner_invalid=0,corner_unjoined=0;
    StudyResult study;
};

class SignalReplay {
    struct Writer {
        uint64_t id,birth;
        uintptr_t queue;
        bool reversed;
        bool operator==(const Writer&) const = default;
    };
    std::map<uint64_t,Writer> writers_;
    std::map<uint64_t,DepthSignals> observations_;
    std::map<uint64_t,CornerSample> corners_;
    unsigned corner_lost_=0,corner_invalid_=0;
    std::vector<Probe> probes_;
    ContinuityStudy study_;
    unsigned invalid_=0;

    static bool parse_signal(std::string_view v,DepthSignals& s) {
        const auto take=[&](std::string_view word) {
            if (!v.starts_with(word)) return false;
            v.remove_prefix(word.size());
            return true;
        };
        const auto number=[&](auto& value) {
            if (v.empty()) return false;
            auto [end,error]=std::from_chars(v.data(),v.data()+v.size(),value);
            if (error!=std::errc{}) return false;
            v.remove_prefix(size_t(end-v.data()));
            return true;
        };
        const auto metric=[&](float& x,float limit) {
            if (take("NA")) { x=-1; return true; }
            return number(x) && x>=0 && x<=limit;
        };
        if (!number(s.picture) || !take(" tick ") || !number(s.tick) || !take(" R") ||
            !number(s.resource) || !take(" #") || !number(s.token) || !s.picture || !s.resource || !s.token)
            return false;
        s.flip=take(" flipped");
        if (!s.flip && !take(" upright")) return false;
        if (!take(" reference ")) return false;
        if (!take("NA") && (!number(s.reference) || !s.reference || s.reference>=s.picture ||
            !take(" dt_ms ") || !number(s.elapsed))) return false;
        return take(" occupied ") && metric(s.occupied,1) && take(" overlap ") && number(s.overlap) &&
            take(" stable ") && metric(s.stable,1) && take(" edges ") && number(s.edges) &&
            take(" retained ") && metric(s.retained,1) && take(" luma ") && metric(s.brightness,255) &&
            take(" contrast ") && metric(s.contrast,255) && take(" at-edges ") && metric(s.at_edges,255) &&
            take(" relative ") && metric(s.relative,1) && take(" compared ") && number(s.compared) &&
            s.compared<=s.edges && s.edges<=2*kSignalWidth*kSignalHeight &&
            s.overlap<=kSignalWidth*kSignalHeight && take(" colour[-1/0/+1] ");
    }
    void corner(std::string_view body) {
        if (body=="D3D12 bottom-left 80x60, observation only") return;
        if (body.ends_with(" records missed")) {
            unsigned n=0;
            const auto [end,error]=std::from_chars(body.data(),body.data()+body.size(),n);
            if (error==std::errc{} && n && body.substr(end-body.data())==" records missed")
                corner_lost_+=n;
            else ++corner_invalid_;
            return;
        }
        if (body.size()>512) { ++corner_invalid_; return; }
        CornerSample c;
        std::istringstream input{std::string(body)};
        std::string word,orientation;
        char r,token;
        // Recreate the entire canonical line to check its units, flags,
        // field names and derived hint, including any trailing garbage.
        if (!(input>>word>>c.picture>>word>>c.tick>>r>>c.resource>>token>>c.token>>orientation
              >>word>>word>>c.reference>>word>>c.alpha>>word>>c.blocked>>word>>c.edges
              >>word>>c.matched>>word>>c.covered>>word>>c.changed>>word>>c.fixed>>word>>c.follow)) {
            ++corner_invalid_; return;
        }
        c.flip=orientation=="flipped";
        if (!c.picture || !c.tick || !c.resource || !c.token || c.reference>=c.picture ||
            c.edges>2*(kProbeWidth/4-2)*(kProbeHeight/3-2) || c.matched>c.edges ||
            c.covered>c.matched || c.changed>c.matched-c.covered || c.fixed>c.changed ||
            c.follow>c.changed-c.fixed || (!c.alpha && c.covered) || (!c.reference && c.changed) ||
            (c.blocked && (c.edges || c.reference)) ||
            std::string_view(c.report()).substr(std::string_view("Depth corner: ").size())!=body) {
            ++corner_invalid_; return;
        }
        auto [it,ok]=corners_.emplace(c.picture,c);
        if (!ok) { it->second={}; ++corner_invalid_; }
    }
    void lifecycle(const std::string& line) {
        // Only a recorded writer, lifetime and Z convention allow a
        // cross-token retry estimate. Q numbers are local to the session.
        static const std::regex route(
            R"(\| R(\d+) born (\d+) [^|#]+#(\d+) across queues \(saved\) reversed ([01]) [^|]+ writer Q(\d+) )");
        for (std::sregex_iterator it(line.begin(),line.end(),route),end;it!=end;++it) {
            const auto& m=*it;
            try {
                const Writer w{std::stoull(m[1]),std::stoull(m[2]),uintptr_t(std::stoull(m[5])),m[4]=="1"};
                auto [entry,inserted]=writers_.emplace(std::stoull(m[3]),w);
                if (!inserted && entry->second!=w) entry->second={};
            } catch (const std::logic_error&) { ++invalid_; }
        }
    }

public:
    void add(const Probe& p) { probes_.push_back(p); }
    void read(const std::string& line,bool study=false) {
        constexpr std::string_view prefix="  Depth signals: picture ";
        if (line.size()<19) return;
        auto v=std::string_view(line).substr(19);
        constexpr std::string_view corner_prefix="  Depth corner: ";
        if (study && v.starts_with(corner_prefix)) {
            corner(v.substr(corner_prefix.size()));
        } else if (v.starts_with(prefix)) {
            DepthSignals s;
            if (line.size()>768 || !parse_signal(v.substr(prefix.size()),s)) { ++invalid_; return; }
            auto [entry,inserted]=observations_.emplace(s.picture,s);
            if (!inserted) { entry->second={}; ++invalid_; }
        } else if (v.starts_with("  Depth lifecycle: picture ") && line.size()<8192) {
            lifecycle(line);
            if (study) study_.history.record(v.substr(std::string_view("  Depth lifecycle: ").size()));
        }
    }

    void finish(SignalComparison& out,bool study=false,const RecoveryOptions* recovery=nullptr) {
        out.invalid+=invalid_;
        out.corner_lost+=corner_lost_;
        out.corner_invalid+=corner_invalid_;
        out.corner_unjoined+=unsigned(corners_.size());
        if (observations_.empty()) { *this={}; return; }
        // Signals are logged one original later, potentially in another
        // batch. Join within the session before stepping forward in time.
        struct Pair {
            DepthSurvey::Track old{},trial{};
            bool extended=false;
        };
        std::map<std::string,Pair> tracks;
        DepthSurvey::Retry retry;
        uint64_t birth=0;
        for (size_t i=0;i<probes_.size();++i) {
            const auto& p=probes_[i];
            auto& pair=tracks[p.route];
            const auto it=observations_.find(p.picture);
            if (it==observations_.end() || it->second.token!=p.token || double(it->second.tick)!=p.ms) {
                ++out.unmatched;
                study_.gap();
                pair={};
                retry={};
                continue;
            }
            const auto& s=it->second;
            auto& t=pair.trial;
            if (t.resource && t.resource!=s.resource) { pair={}; retry={}; study_.gap(); ++out.invalid; }
            ++out.joined;
            t.resource=s.resource;
            t.token=p.token;
            LayerAnalysis a{};
            a.edges=p.edges; a.coverage=p.hud;
            a.upright=p.upright; a.flipped=p.flipped;
            a.normal_regions.mask=p.normal;
            a.inverted_regions.mask=p.inverted;
            if (p.sign) a.flip_y=p.sign<0;
            // Undo the one ambiguous rounding at the hard contradiction boundary.
            if (!p.sign && !p.negative && std::max(a.upright,a.flipped)==.075f) {
                auto& best=a.upright>a.flipped ? a.upright : a.flipped;
                best=std::nextafter(best,1.f);
            }
            const DepthConfidence::Decision spatial{p.sign,p.evidence};
            const bool active=p.selected==p.token;
            // During a simulated extension the original sensor may already
            // have deselected this token. Never bridge a competing selection.
            const bool continuing=!p.selected && t.validated && !t.checking &&
                t.support_until>p.ms && p.ms>=t.confirmed+DepthVotes::trust_ms;
            const auto checking=[&](const auto& track) {
                return track.checking && !p.selected && p.ms>=track.last && p.ms-track.last<95.;
            };
            pair.old.apply(a,spatial,p.ms,active || checking(pair.old),nullptr);
            out.baseline_differences+=pair.old.validated!=(p.state=="validated" || p.state=="uncertain");
            t.apply(a,spatial,p.ms,active || continuing || checking(t),&s);
            if (recovery && (p.interrupted || (i && p.route!=probes_[i-1].route)))
                study_.interrupt_recovery();
            if (study) study_.add(out.study,s,a,p.evidence,p.selected,
                                  p.state=="validated" || p.state=="uncertain",t.validated,
                                  t.orientation,p.route.ends_with(" across queues (saved)"),recovery,p.route);
            // Join after every decision. A motion hint cannot substitute
            // for a synchronised clean image in the layer experiment.
            if (const auto found=corners_.find(s.picture); study && found!=corners_.end()) {
                const auto& c=found->second;
                const auto& r=out.study.rows.back().recovery;
                const auto previous=corners_.find(c.reference);
                const bool linked=!c.reference || (i && previous!=corners_.end() &&
                    !p.interrupted && probes_[i-1].picture==c.reference && probes_[i-1].route==p.route &&
                    previous->second.token==c.token &&
                    previous->second.resource==c.resource && !previous->second.blocked &&
                    previous->second.flip==c.flip && previous->second.alpha==c.alpha &&
                    previous->second.tick<c.tick && c.tick-previous->second.tick<=100);
                if (linked && c.token==s.token && c.resource==s.resource && c.tick==s.tick && c.flip==s.flip) {
                    out.corners.push_back({c,r.candidate && r.cell==c.cell()});
                    --out.corner_unjoined;
                }
            }
            pair.old.last=t.last=p.ms;
            const bool support=t.decision.evidence==GeometryEvidence::Continuity;
            const bool extra=t.validated && !pair.old.validated;
            const bool fade=DepthConfidence::featureless(a,s);
            out.supported+=support;
            out.extra+=extra;
            out.fade+=fade;
            out.unsafe+=fade && (t.validated || support);
            out.points.push_back({p.picture,p.token,p.ms,support,extra,fade,t.validated,
                                  pair.extended && !extra});
            pair.extended=extra;

            const auto w=writers_.find(p.token);
            if (w==writers_.end() || w->second.id!=s.resource || !w->second.queue ||
                !p.route.ends_with(" across queues (saved)")) continue;
            t.queue=w->second.queue;
            t.reversed=w->second.reversed;
            t.site=DepthSite::AcrossQueuesSaved;
            if (active && t.validated) {
                retry={t.resource,t.queue,t.site,t.reversed,t.confirmed};
                birth=w->second.birth;
            }
            if (i+1>=probes_.size() || probes_[i+1].route!=p.route || birth!=w->second.birth) continue;
            const double slow=DepthSurvey::interval(t,false),fast=DepthSurvey::interval(t,true);
            if (fast<slow && retry.matches(t,p.ms+fast)) {
                const auto& next=probes_[i+1];
                out.retries.push_back({p.picture,next.picture,slow,fast,next.ms-p.ms});
            }
        }
        *this={};
    }
};

} // namespace sj3d::replay
