# From the game frame to the projector

SyPlay 3D reconstructs two views from a single game frame. Geometry that the original camera cannot see must be estimated. The system uses the depth buffer to decide which surfaces should move by different amounts between the left and right eyes.

```mermaid
flowchart LR
    G[Game] --> A[ReShade capture add-on]
    A -->|Colour, depth and HUD| B[Shared GPU textures]
    B --> R[Renderer]
    R --> S[Stereo views]
    S --> H[HUD composition]
    H --> P[Output packing]
    P --> D[Display]
    L[Windows launcher] -->|Start and monitor| R
    L -->|Launch or connect| G
```

## Capture

The add-on observes Direct3D 11 and 12 rendering passes, selects the scene depth and tries to isolate the interface. A menu or movie can cover the whole frame. When usable depth is unavailable, the renderer can show a flat picture. The add-on does not copy frames while no consumer is connected.

The capture code lives in [src/addon](../src/addon) and the shared texture protocol in [src/bridge](../src/bridge). The protocol retains its original internal identifiers so existing compatible installations can connect.

## Stereo reconstruction

1. [Colour conversion](../shaders/colour.hlsl) maps HDR game output for an SDR display.
2. [Interface extraction](../shaders/interface.hlsl) separates HUD pixels from the image used for relief. When only the interface is supplied, the renderer estimates the scene behind it from the surrounding pixels.
3. [Stereo reconstruction](../shaders/relief.hlsl) computes the horizontal disparity and builds both eyes. The convergence plane can follow the scene. The renderer fills areas revealed by the shift using nearby surfaces.
4. The HUD is composited at a controlled depth. [Objective tracking](../shaders/markers.hlsl) detects yellow exclamation marks and their distance labels in the Cyberpunk interface. The location updates immediately while depth changes are smoothed. The system estimates a depth from nearby visible surfaces. It has no access to the destination's world coordinates.
5. [Output packing](../shaders/pack.hlsl) combines the eyes for the chosen display. The [pacer](../src/core/pacer.h) uses recent rendering times to pick up a completed frame close to the next refresh.

## Profiles and sessions

Profiles in [profiles](../profiles) use the game executable's base name. [Cyberpunk2077.ini](../profiles/Cyberpunk2077.ini) contains the HDR, convergence, interface curvature and objective settings. [Prey.ini](../profiles/Prey.ini) sets the game's crosshair position. See the [profile parser](../src/core/profile.cpp) for accepted ranges.

The [launcher](../src/launcher) saves preferences in `%LOCALAPPDATA%\SyPlay 3D\Cyberpunk2077.json`. New profiles start in English. The optional [French translation](../src/launcher/locales/fr.json) is embedded at build time. English strings serve as lookup keys and fallbacks.

A managed session selects a secondary display by its Windows monitor identity. The renderer checks the requested mode, then reports readiness before the launcher starts the game. It expects the specified program, exits after disconnection and attempts to restore the previous display mode. A recovery note persists if restoration fails. Reconnect the original display before retrying.

## Logs and measurements

The packaged renderer writes to `%LOCALAPPDATA%\SyPlay 3D\captures`. Development builds use the checkout's ignored `captures` folder. Timing logs distinguish the age of a frame at pickup from the delay between pickup and the refresh reported by Windows. Neither value includes the display's own processing. Exported diagnostics are local files. Review them before sharing.
