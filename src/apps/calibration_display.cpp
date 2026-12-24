#include "apps/calibration_display.h"

#include <algorithm>

namespace sj3d {

DepthHint depth_hint(const std::string& code, bool intermittent) {
    return code == "CHECKING" || code == "MISALIGNED" ? DepthHint::Searching :
           code == "INTERMITTENT" || intermittent ? DepthHint::Intermittent : DepthHint::None;
}

std::wstring calibration_caption(const CalibrationProgress& p, bool fr, DepthHint hint) {
    const auto count = [](int n) {
        return std::to_wstring(n) + L" / " + std::to_wstring(CalibrationProgress::goal);
    };
    switch (p.phase) {
        case CalibrationPhase::Scenes: return count(p.scenes) + (fr ? L" scènes" : L" scenes");
        case CalibrationPhase::Hud: return L"HUD  " + count(p.hud);
        case CalibrationPhase::NoDepth:
            if (hint == DepthHint::Searching) return fr ? L"Recherche de la profondeur" : L"Searching for depth";
            return fr ? L"Sans profondeur" : L"No depth";
        case CalibrationPhase::Applied:
        case CalibrationPhase::Loaded:
            if (hint == DepthHint::Intermittent)
                return fr ? L"Profil enregistré, relief intermittent" : L"Profile saved, intermittent relief";
            if (p.phase == CalibrationPhase::Applied) return fr ? L"Profil appliqué" : L"Profile applied";
            return fr ? L"Profil chargé" : L"Profile loaded";
        case CalibrationPhase::Inconclusive: return fr ? L"Profil inchangé" : L"No change";
        case CalibrationPhase::Error: return fr ? L"Analyse arrêtée" : L"Analysis stopped";
        default: return fr ? L"En attente" : L"Waiting";
    }
}

namespace {

ScreenCard::Text card_of(const CalibrationProgress& p, bool fr, DepthHint hint) {
    ScreenCard::Text t{L"AutoCalibrate", calibration_caption(p, fr, hint)};
    t.warning = hint == DepthHint::Intermittent || p.phase == CalibrationPhase::NoDepth || p.phase == CalibrationPhase::Error ||
                p.phase == CalibrationPhase::Inconclusive;
    int n = p.phase == CalibrationPhase::Hud ? p.hud : p.scenes;
    if (p.done() && !t.warning) n = CalibrationProgress::goal;
    t.bar = float(std::min(n, CalibrationProgress::goal)) / float(CalibrationProgress::goal);
    return t;
}

}  // namespace

void CalibrationDisplay::set(const CalibrationProgress& state,bool french,DepthHint hint) {
    if (state_ == state && french_ == french && hint_ == hint) return;
    state_ = state;
    hint_ = hint;
    french_ = french;
    card_.set(card_of(state,french,hint), state.done() ? 4000 : ScreenCard::kStays);
}

void CalibrationDisplay::clear() {
    state_.reset();
    card_.clear();
}

void CalibrationDisplay::draw(const Gpu& gpu,const Texture& left,const Texture& right,double now_ms) {
    card_.draw(gpu,left,right,now_ms);
}

}  // namespace sj3d
