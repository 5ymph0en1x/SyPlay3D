# How SyPlay3D turns one camera into two views

[Player guide](../README.md) · [Build and test](BUILDING.md) · [Release history](../CHANGELOG.md)

```mermaid
flowchart TD
    G[Steam game · D3D11 or D3D12] --> C[ReShade capture add-on]
    C -->|Shared GPU textures| R[D3D11 renderer]
    R --> D{Usable depth?}
    D -->|No| Flat[Flat image]
    D -->|Yes| S[Separate HUD and orient depth]
    S --> F[Optional interpolation]
    F --> E[Reconstruct both eyes]
    E --> A[AutoCorrect]
    A --> H[Restore current HUD]
    H --> P[Pack stereo or weave with LeiaSR]
    Flat --> P
    P --> O[Display]
    S -->|Distinct originals| L[Local AutoCalibrate profile]
```

## Getting the right two textures

The [capture add-on](../src/addon) observes rendering passes inside the game. The [bridge](../src/bridge) publishes colour, available depth and, when possible, either the scene before the interface or the interface layer. It keeps the original protocol identifiers for existing installations. No consumer means no frame copies. The recording tool and the renderer compete for that same stream.

A large depth texture is a candidate. It might belong to a shadow map, to an earlier view or to a later clear. In D3D12 the [survey](../src/addon/depth_survey.h) ranks alternatives and the [submission tracker](../src/addon/depth_order.h) follows actual execution order across command lists. The add-on can save a scene before a destructive clear. Across supported graphics queues it checks a GPU marker before accepting a saved copy. An empty direct draw and an indirect draw with an unknown argument count require different handling.

The [geometry check](../src/bridge/survey12.cpp) compares depth structure with visible image edges. A title screen or a fade may supply too little evidence. Brief interruptions can retain the complete previous pair. Colour from one moment must never be combined with stale depth from another. When confidence runs out, expect a flat picture. Retraining a profile cannot create a missing depth buffer.

## Two views, one interface

1. [Colour conversion](../shaders/colour.hlsl) maps HDR input to the working SDR image. [Layer analysis](../src/core/layer_analysis.cpp) checks depth orientation and HUD blending.
2. Where native layers are available, the renderer uses them. Otherwise the [embedded HUD detector](../shaders/embedded_hud.hlsl) checks strokes, shapes and local depth. Its temporal pass compares screen coordinates while neighbouring colours move. Four out of sixteen local probes must agree on one displacement. A coloured stroke needs three such movements and support from both stroke orientations. The per-pixel history costs four bytes per pixel, about 14.1 MiB at 2560 × 1440. Only current-frame pixels go back into the eyes.
3. [NVIDIA interpolation](../src/relief/framegen.cpp) is an opt-in per-game experiment. When timing permits, it interpolates the colour and depth together before stereo projection. It can add latency. Keep the game's own frame generation disabled.
4. [Relief](../shaders/relief.hlsl) computes disparity about the convergence plane and projects foreground and background. A single view cannot reveal the texture hidden behind an object. Reconstruction estimates those missing pixels. Coverage in each eye distinguishes invented pixels from visible surfaces.
5. [AutoCorrect](../src/relief/autocorrect.cpp) checks these estimates before HUD composition. [Interface composition](../shaders/interface.hlsl) can put the reticle and [supported objective markers](../shaders/markers.hlsl) at estimated scene depths. It has no access to the game's world coordinates.
6. [Packing](../shaders/pack.hlsl) produces frame packing, side-by-side, top-and-bottom or anaglyph. The optional [LeiaSR adapter](../src/apps/leia_sdk.cpp) uses the vendor weaver on compatible displays. Its integration has software coverage. Tracking and 2D recovery still need a real panel test.

## Two different kinds of learning

**[AutoCalibrate](../src/core/autocalibrate.cpp)** measures game-specific parameters from original scenes. It seeks 16 distinct usable views, with a ceiling of 60 samples. A repeat can advance the sample counter without adding a scene. The launcher stores preferences by Steam AppID. Profile files use the executable base name. A completed local profile lives in `captures/AutoCalibrate`. Retraining keeps the existing file until its replacement is ready. The [official list](../profiles/official.txt) binds each author-reviewed profile to an AppID, executable and SHA-256 digest. A successful local training run cannot grant an Official badge.

**[AutoCorrect](../shaders/autocorrect.hlsl)** examines small reconstruction errors at most once per 125 ms on fresh originals. Its 16-entry GPU ring uses at most 384 × 216 samples per entry, 20.25 MiB in total. Its optical-flow session is independent of interpolation. A mobile track must agree in both directions and pass colour, depth, disparity, mask and consistency checks. With no compatible driver the policy uses fixed regions.

Two axial estimates at radii 1 and 3 compete against an independent reference. The policy requires at least two probes, an average starting error of 24/255 and more than 30% estimated improvement. Three favourable observations in five may include isolated gaps. Contrary evidence breaks the chain. Two consecutive observations can suffice after a manual mark, for a known preference, or when both observations have four or more probes, average error at least 128/255 and gain at least 60%.

Up to 16 trials can run at once. The full-resolution shader checks each pixel again, rejects HUD and covered pixels, blends in 25% steps and measures what was actually written. A transferred trial has to earn its next success at the destination. Ten measured successes earn one preference vote. On normal exit the engine saves changed votes under `captures/AutoCorrect`. No images, badge changes or display settings go into that file.

## Reading a session

Packaged builds use `%LOCALAPPDATA%\SyPlay3D`. If only the pre-0.2 data folder exists, both the launcher and renderer keep using it. Preferences live in `Library.json`. Development builds keep captures under the checkout. The default launcher language is English. [French strings](../src/launcher/locales/fr.json) use their English counterparts as keys.

| In `captures/engine.log` | Read it as |
| --- | --- |
| `depth survey`, `stereo continuity` | Candidate selection, interrupted copies and GPU mismatches |
| `Embedded HUD`, `stationary` | Total protected pixels and the subset found by the stationary-stroke pass in the numbered sample |
| `flow`, `tracked`, `moved`, `transfers` | Tracking backend, matches, region changes and active trials that moved |
| `candidates`, `trials`, `confirmed` | Region/class observations, trials started and preferences earned. Several observations can describe a single incident. |
| `sparse`, `gain`, `waiting` | Too few probes, insufficient improvement or insufficient history |
| `motion`, `conflict`, `cooldown`, `capacity` | Uncertain or ambiguous tracking, temporary hold or no free slot |
| `vanished`, `prediction`, `measured` | Lost support, prediction no longer convincing, or the actual result failed to improve |
| `AutoCorrect decisions` | Latest example per changed reason, with inspection, tile, probe count and errors for the original and both estimates |

**Ctrl + Alt + C** saves a local capture and marks an incident for two seconds of closer inspection. It cannot force a correction. With missing depth the report can end in `_flat.txt`. A sampled HUD measurement may predate the marked frame.

The [pacer](../src/core/pacer.h) aims to pick up a completed frame close to refresh. Its two logged delays describe frame age at pickup and the wait from pickup to Windows' reported refresh. A Cyberpunk run at 24 Hz averaged 26.5 + 8.8 = 35.3 ms across 3,151 matched frames. This excludes the display's own processing and does not measure input-to-photon latency. A previous run used different settings and timing instrumentation, so it cannot isolate an improvement from any one change.
