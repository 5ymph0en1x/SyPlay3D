// What the detector of drawn-in interfaces does with a picture.
#pragma once
namespace sj3d {
struct HudRoute {
    bool separate=false;    // take the interface out of the scene
    bool observe=false;     // only look, the picture stays as it is
};
// `native_now`: this picture came with its interface apart. `native_seen`: an
// earlier one did. `wanted`: neither the player nor a failure forbids it.
// `scene`: there is depth, and relief to give.
inline HudRoute hud_route(bool native_now, bool native_seen, bool wanted, bool scene) {
    if (native_now || !wanted) return {};
    // Some pictures of such a game come without their layer: those still need
    // the detector. A flat one teaches it nothing.
    return {scene,!scene && !native_seen};
}
} // namespace sj3d
