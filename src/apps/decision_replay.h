// No renderer, Windows calls or picture data. Compare the first probe that
// could confirm a route while keeping the observed probe schedule fixed.
#pragma once
#include "core/depth_votes.h"
#include "apps/signal_replay.h"
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdint>
#include <istream>
#include <map>
#include <regex>
#include <string>
#include <vector>

namespace sj3d::replay {

// V1 records the positive streak. V2 identifies the current evidence
// independently of the accumulated vote count. Neither records all tile votes.
inline bool parse(const std::string& line,Probe& p) {
    static const std::regex pattern(
        R"(^(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d)  Depth geometry: (#\d+ \d+x\d+ [a-z ()]+)(?:, primary)?, )"
        R"(picture (\d+), age \d+ ms, selected #\d+, alignment [0-9.]+, upright ([0-9]+\.\d+), flip ([0-9]+\.\d+), )"
        R"((\d+) edges, HUD ([0-9]+\.\d+)%, (sampling|validated|uncertain|rechecking|rejected|expired) )"
        R"(\(([0-3]) positive, ([0-3]) negative\)(?:, regions [0-9A-F]{3}/[0-9A-F]{3}, evidence (none|global|regional|adaptive|continuity), )"
        R"(regional floor [0-9.]+, anchors \d+, early ([01])(?:, tick (\d+))?)?$)");
    std::smatch m;
    if (line.size()>768 || !std::regex_match(line,m,pattern)) return false;
    try {
        p.stamp=m[1]; p.route=m[2]; p.picture=std::stoull(m[3]);
        p.token=std::stoull(p.route.substr(1));
        p.selected=std::stoull(line.substr(line.find("selected #")+10));
        p.upright=std::stof(m[4]); p.flipped=std::stof(m[5]); p.edges=std::stoi(m[6]);
        p.hud=std::stof(m[7])/100.f; p.state=m[8];
        p.legacy=!m[11].matched;
        p.early=m[12]=="1";
        p.coarse=!m[13].matched;
        if (p.coarse) {
            using namespace std::chrono;
            const auto part=[&](size_t i){return std::stoi(p.stamp.substr(i,2));};
            const auto date=year(std::stoi(p.stamp.substr(0,4)))/part(5)/part(8);
            if (!date.ok() || part(11)>23 || part(14)>59 || part(17)>59) return false;
            // The timestamp is the batched log write. Subtract the recorded
            // probe age, especially when adjacent probes cross a batch.
            const auto age=std::stoull(line.substr(line.find(", age ")+6));
            p.ms=double(duration_cast<milliseconds>(sys_days(date).time_since_epoch()).count())
                +1000.*(part(11)*3600+part(14)*60+part(17))-double(age);
        } else p.ms=double(std::stoull(m[13]));
        if (!p.legacy) {
            const size_t pos=line.find("regions ")+8;
            p.normal=unsigned(std::stoul(line.substr(pos,3),nullptr,16));
            p.inverted=unsigned(std::stoul(line.substr(pos+4,3),nullptr,16));
        }
        p.evidence=m[11]=="global" ? GeometryEvidence::Global :
            m[11]=="regional" ? GeometryEvidence::Regional :
            m[11]=="adaptive" ? GeometryEvidence::Adaptive : GeometryEvidence::None;
        const bool positive=p.legacy ? m[9]!="0" : p.evidence!=GeometryEvidence::None;
        p.negative=m[10]!="0";
        p.sign=positive ? (p.upright>p.flipped ? 1 : -1) : 0;
        return p.picture && p.hud<=1 && p.upright<=1 && p.flipped<=1 &&
            !(positive && (p.negative || p.upright==p.flipped || p.hud>=.5f || p.edges<100));
    } catch (const std::logic_error&) { return false; }
}

struct Episode {
    std::string start,route;
    unsigned probes=0;
    std::array<unsigned,3> first{};  // 3/3, 3/4, 3/5. Zero means no decision.
    bool recovery=false,confirmed=false;
    // A subsequently contradicted early decision deserves inspection even
    // if the original route eventually recovered.
    std::array<bool,3> contradicted{};
};
// The passive observer sees full precision at completion. The replay has
// rounded values, sometimes with a later HUD mask. Keep the two separate.
struct PassiveSummary {
    unsigned rows=0,live=0,persistent=0,extra=0,strict=0,sparse=0;
    unsigned dark=0,unavailable=0,invalid=0,lost=0;
    void read(const std::string& line) {
        constexpr std::string_view prefix="  Depth passive: ";
        if (line.size()<19 || !std::string_view(line).substr(19).starts_with(prefix)) return;
        const auto* body=line.c_str()+19+prefix.size();
        unsigned missed=0;
        if (std::sscanf(body,"%u records missed",&missed)==1) { lost+=missed; return; }
        if (!std::string_view(body).starts_with("picture ")) return;
        unsigned long long picture=0,tick=0,token=0,ref=0;
        unsigned active=0,spatial=0,add=0,adj=0,direct=0,mask=0;
        char action[16]{},check[16]{};
        if (std::sscanf(body,"picture %llu tick %llu #%llu live %u persistent %u extra %u strict %u "
                        "adjacent %u reference %llu common %X action %15s check %15s",
                        &picture,&tick,&token,&active,&spatial,&add,&adj,&direct,&ref,&mask,action,check)!=12 ||
            !picture || !token || !tick || (active|spatial|add|adj|direct)>1 || (active && add) ||
            (adj && (!add || !direct)) || (direct && (!ref || ref!=picture-1)) ||
            ((add || spatial) && std::string_view(check)!="ready")) {
            ++invalid;
            return;
        }
        ++rows;
        live+=active; persistent+=spatial; extra+=add; strict+=adj;
        sparse+=add && !direct;
        dark+=std::string_view(check)=="dark";
        unavailable+=std::string_view(check)=="unavailable";
    }
};
struct Session {
    std::string name;
    unsigned probes=0,legacy=0,coarse=0,early=0,invalid=0,lost=0;
    unsigned restores=0,longest=0;
    std::vector<Episode> episodes;
    SignalComparison comparison;
    PassiveSummary passive;
};

struct Route {
    int orientation=0;
    bool uncertain=false;
    Episode episode;
    std::array<DepthVotes,3> rules{};

    void finish(Session& out,bool confirmed=false) {
        if (!episode.probes) return;
        episode.confirmed=confirmed;
        out.episodes.push_back(episode);
        episode={};
    }
    void add(Session& out,const Probe& p) {
        // Fast private rechecks use a different contract (one vote in 95 ms).
        // Recover the boundaries from the recorded state, never from selected
        // alone: selection describes submission, the vote describes completion.
        if (p.state=="expired" || p.state=="rechecking" || p.state=="uncertain") {
            finish(out);
            uncertain=p.state=="uncertain";
            if (p.state=="expired") orientation=0;
            return;
        }
        const bool validated=p.state=="validated";
        if (!episode.probes && !validated) {
            episode.start=p.stamp;
            episode.route=p.route;
            episode.recovery=uncertain && orientation!=0;
            for (auto& rule:rules) rule.reset(episode.recovery);
        }
        uncertain=false;
        if (episode.probes || !validated) {
            ++episode.probes;
            for (unsigned i=0;i<rules.size();++i) {
                auto& rule=rules[i];
                if (p.negative || (p.sign && p.sign!=orientation)) {
                    if (episode.first[i]) episode.contradicted[i]=true;
                    rule.reset();
                }
                if (p.sign) {
                    if (rule.positive(p.ms,3+i) && !episode.first[i]) episode.first[i]=episode.probes;
                } else rule.ambiguous(orientation,p.edges,p.hud,p.upright,p.flipped);
            }
            if (validated) finish(out,true);
        }
        if (p.sign) orientation=p.sign;
    }
};

inline std::vector<Session> read(std::istream& input,bool study=false,const RecoveryOptions* recovery=nullptr) {
    study=study || recovery;
    std::vector<Session> sessions;
    Session session;
    SignalReplay signals;
    std::map<std::string,Route> routes;
    uint64_t picture=0;
    double ms=0;
    bool interrupted=false;
    auto clear=[&] {
        signals.finish(session.comparison,study,recovery);
        for (auto& entry:routes) entry.second.finish(session);
        routes.clear(); picture=0; ms=0; interrupted=false;
    };
    auto end=[&] {
        clear();
        if (session.probes || session.invalid || session.lost) sessions.push_back(std::move(session));
        session={};
    };
    std::string line;
    while (std::getline(input,line)) {
        if (!line.empty() && line.back()=='\r') line.pop_back();
        const auto connected=line.find(" connected");
        if (connected!=std::string::npos && line.find(", signal ",connected)!=std::string::npos) {
            end(); session.name=line.substr(0,connected); continue;
        }
        if (line.ends_with("  the engine leaves")) { end(); continue; }
        if (const auto pos=line.find("DXGI: stereo restored "); pos!=std::string::npos) {
            unsigned count=0,longest=0;
            if (std::sscanf(line.c_str()+pos,"DXGI: stereo restored %u times, longest interruption %u",
                            &count,&longest)==2) {
                session.restores+=count;
                session.longest=std::max(session.longest,longest);
            }
            continue;
        }
        if (line.find("Depth geometry:")==std::string::npos) {
            if (study) session.passive.read(line);
            signals.read(line,study);
            continue;
        }
        Probe p;
        if (!parse(line,p)) {
            if (line.ends_with(" measurements missed")) ++session.lost;
            else ++session.invalid;
            clear(); continue;
        }
        // An expired GPU query may be logged in short form with no tick.
        // It never contributes a vote. Do not mix wall time with monotonic ticks.
        if (p.coarse && p.state=="expired") p.ms=ms;
        else if (p.coarse) p.ms=std::max(ms,p.ms);
        if (p.picture<=picture || p.ms<ms) {
            ++session.invalid;
            clear(); continue;
        }
        picture=p.picture; ms=p.ms;
        ++session.probes;
        session.coarse+=p.coarse; session.legacy+=p.legacy; session.early+=p.early;
        routes[p.route].add(session,p);
        if (!p.coarse && p.state!="expired") {
            p.interrupted=interrupted;
            signals.add(p);
            interrupted=false;
        } else interrupted=true;
    }
    end();
    return sessions;
}

} // namespace sj3d::replay
