// What the add-on's two halves (Direct3D 11 and 12) share.
#pragma once

#include <windows.h>

#include <atomic>
#include <string>

#include <reshade.hpp>

#include "addon/capture_policy.h"
#include "bridge/own_views.h"
#include "bridge/producer_base.h"
#include "core/color_space.h"

namespace sj3d {

int window_rank(reshade::api::swapchain* chain);

// Suppress bursts without silencing a late error.
void say(reshade::log::level level, const std::string& text);

double now_ms();

// The bridge's name: "main", unless the settings say otherwise.
std::wstring bridge_name();

// The game's program, without its path.
std::string program_name();
// The game was told to draw its own two views (Unreal's -emulatestereo).
bool own_views_mode();
// The engine wants the steps of a picture looked at (StepTrace). Said once.
bool own_views_steps();
// How far apart the eyes are for what the player holds, for 1 as the scene's; and how
// many meshes are drawn so, told to the engine.
float own_views_weapon(int meshes);
// The room the game gave its last view, and the size that view was given in it.
struct ViewRoom { ViewSize room, given; };
ViewRoom own_views_room();
// For the engine: ViewsBlock::filled.
void own_views_filled(int width, int height);
void own_views_copied(int width, int height);       // ViewsBlock::copied

ColorSpace color_space_of(reshade::api::swapchain* chain,uint32_t* raw=nullptr);

// What the capture did with each picture, and what it cost the game.
class Ledger {
public:
    // `copy_ms` is the part of the cost spent on the scene's depth.
    const CaptureStats& add(Publish result, double cost_ms, double copy_ms, bool flat,
                            bool apart);
    // One line; its mean and its worst start again.
    std::string text();

private:
    CaptureStats stats_;
    double sum_ = 0, worst_ = 0, worst_copy_ = 0;
    unsigned count_ = 0;
};

// An exception must never reach the game.
template <class F>
void guarded(F&& f) noexcept {
    try {
        f();
    } catch (...) {
    }
}

void register_d3d11();
void register_d3d12();

}  // namespace sj3d
