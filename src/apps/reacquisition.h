// Offline experiments. Nothing in this header is part of the capture add-on.
#pragma once
#include "addon/continuity_observer.h"
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>

namespace sj3d::replay {

enum class CellSource { Unknown, Scene, Overlay };

// Test the *same* depth cell twice. The native alpha plane excludes HUD
// pixels, or a separately recorded clean image replaces composite colour.
// Neither a global HUD percentage nor a corner location identifies a cell.
inline CellSource classify_cell(FrameData frame,unsigned mask,bool flip) {
    if (!std::has_single_bit(mask) || (frame.clean.empty() && frame.layer.empty()))
        return CellSource::Unknown;
    // When both planes exist the layer analyser prefers the clean plate.
    // Require the independent alpha test to agree before accepting it.
    const auto masked=analyse_layers(frame);
    if (!(masked.coverage<.5f)) return CellSource::Unknown;
    const bool both=!frame.clean.empty() && !frame.layer.empty();
    frame.clean.clear();
    const auto alpha=both ? analyse_layers(frame) : LayerAnalysis{};
    frame.layer.clear();
    const auto full=analyse_layers(frame);
    const auto matches=[&](const LayerAnalysis& a) {
        return (flip ? a.inverted_regions : a.normal_regions).mask & mask;
    };
    if (!matches(full)) return CellSource::Unknown;
    if (both && (!(alpha.coverage<.5f) || matches(masked)!=matches(alpha))) return CellSource::Unknown;
    if (matches(masked)) return CellSource::Scene;
    return masked.coverage>0 ? CellSource::Overlay : CellSource::Unknown;
}

struct RecoveryOptions {
    std::filesystem::path layers;
    static std::string name(const DepthSignals& s) {
        using std::to_string;
        return to_string(s.picture)+"-"+to_string(s.tick)+"-R"+to_string(s.resource)+
               "-T"+to_string(s.token)+".sj3d";
    }
    CellSource source(const DepthSignals& s,unsigned mask,std::string_view route,bool& invalid) const {
        if (layers.empty()) return CellSource::Unknown;
        const auto path=layers/name(s);
        std::error_code ec;
        if (!std::filesystem::exists(path,ec)) {
            invalid=bool(ec);
            return CellSource::Unknown;
        }
        std::string error;
        FrameData frame;
        if (!load_frame(path,frame,error) || !route.starts_with("#"+std::to_string(s.token)+" "+
            std::to_string(frame.depth_width)+"x"+std::to_string(frame.depth_height)+" ")) {
            invalid=true;
            return CellSource::Unknown;
        }
        return classify_cell(std::move(frame),mask,s.flip);
    }
};

struct RecoveryRow {
    unsigned cell=0,count=0;
    uint64_t span=0;
    CellSource source=CellSource::Unknown;
    bool tied=false,clock_extra=false,candidate=false,guarded=false,invalid=false;
};

class Reacquisition {
    // Both streaks need a new global vote *inside* the streak. A previous
    // live lock only authorizes the attempt. It never counts as that vote.
    struct Streak {
        uint64_t first=0,global=0;
        unsigned cell=0,count=0;
        bool append(uint64_t tick,unsigned mask,bool vote,uint64_t lock) {
            constexpr auto horizon=uint64_t(DepthVotes::trust_ms);
            if (mask!=cell || (global && tick-global>=horizon)) *this={};
            if (!count) {
                if (!lock || tick<lock || tick-lock>=horizon) return false;
                first=tick;
                cell=mask;
            }
            ++count;
            if (vote && (global || tick-lock<horizon)) global=tick;
            return count>=4 && tick-first>=ContinuityWindow::duration &&
                   global && tick-global<horizon;
        }
    };
    Streak raw_,clean_;
    ContinuityWindow clock_;
    uint64_t lock_=0;
    bool tied_=false,previous_base_=false;
public:
    RecoveryRow observe(const ContinuityEvidence& h,const ContinuitySample& e,
                        const DepthSignals& s,const LayerAnalysis& a,
                        const RecoveryOptions& options,std::string_view route) {
        using C=ContinuityCheck;
        const auto& prev=h.older;
        const auto& now=h.last;
        const bool same=prev.token==s.token && prev.resource==s.resource && prev.flip==s.flip;
        if (!same || s.tick<prev.tick || s.picture<=prev.picture || e.check==C::Dark ||
            e.check==C::Orientation || e.check==C::Rival) *this={};

        // Two adjacent originals can share one clock tick. Preserve an
        // existing window once, without changing its deadline or voting.
        // Gap precedes depth/edge checks in the shared observer, so redo both.
        RecoveryRow r;
        r.tied=same && prev.tick==s.tick && s.picture>prev.picture;
        const bool ordered=r.tied && !tied_ && e.check==C::Gap && !e.live && e.direct &&
            s.reference==prev.picture && !s.elapsed && prev.clear && now.clear &&
            s.overlap>=100 && s.stable>=.95f && s.retained>=.60f;
        if (!ordered) clock_.step(e,previous_base_,true,true,false);
        r.clock_extra=clock_.until>s.tick;
        tied_=r.tied;
        previous_base_=now.base;

        if (now.base) lock_=s.tick;
        const float aligned=s.flip ? a.flipped : a.upright;
        const float other=s.flip ? a.upright : a.flipped;
        // A single cell is weaker than a distributed match. Require a
        // stronger directional lead and the existing global vote margin.
        if (e.live || !lock_ || e.check!=C::Ready || !std::has_single_bit(now.mask) ||
            !(aligned>=.20f && aligned-other>=.12f)) {
            raw_=clean_={};
            return r;
        }
        r.candidate=raw_.append(s.tick,now.mask,now.global,lock_);
        if (!raw_.count) { clean_={}; return r; }
        r.cell=now.mask;
        r.count=raw_.count;
        r.span=s.tick-raw_.first;
        r.source=options.source(s,now.mask,route,r.invalid);
        if (r.source==CellSource::Scene)
            r.guarded=clean_.append(s.tick,now.mask,now.global,lock_);
        else clean_={};
        return r;
    }
};
} // namespace sj3d::replay
