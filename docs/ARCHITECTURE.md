# How SyPlay3D turns one camera into two views

[Player guide](../README.md) · [Build and test](BUILDING.md) · [Release history](../CHANGELOG.md)

```mermaid
flowchart TD
    G[Game · D3D11 or D3D12] --> C[ReShade capture add-on]
    C -->|Shared GPU textures| R[D3D11 renderer]
    R --> T{Two views from the game?}
    T -->|Yes| B[Cut, measure and check both eyes]
    B --> H
    T -->|No| D{Usable depth?}
    D -->|No| Flat[Flat image]
    D -->|Yes| S[Separate HUD and orient depth]
    S --> F[Optional interpolation]
    F --> E[Reconstruct both eyes]
    E --> A[AutoCorrect on SDR when available]
    A --> H[Restore current HUD]
    H --> P{Selected output}
    Flat --> P
    P --> O[HDMI, desktop window, XR display or LeiaSR]
    P -->|Full-SBS shared texture| K[External Katanga reader]
    P -->|Newest complete pair| Q[Sequential presenter]
    Q --> V[Fast primary display and timed glasses]
    S -->|Distinct originals| L[Local AutoCalibrate profile]
    S <-->|Interface map, depth recipe| M[Memory of the game]
    M -.->|Where to look first| C
```

## Where to start

Follow one picture from the [draw counters](../src/addon/frame_watch.cpp) through the [D3D12 capture](../src/addon/addon_d3d12.cpp), [survey](../src/addon/depth_survey.h), [GPU bridge](../src/bridge/producer12.cpp) and [renderer](../src/apps/engine.cpp). The [capture tests](../tests/test_frame_watch.cpp) run without a game. The [build guide](BUILDING.md) includes focused commands and an off-screen GPU benchmark.

## Getting the right two textures

The [capture add-on](../src/addon) observes rendering passes inside the game. The [bridge](../src/bridge) publishes colour, available depth and, when possible, either the scene before the interface or the interface layer. It keeps the original protocol identifiers for existing installations. No consumer means no frame copies. The recording tool and the renderer compete for that same stream.

A large depth texture is a candidate. It might belong to a shadow map, to an earlier view or to a later clear. In D3D12 the [survey](../src/addon/depth_survey.h) ranks alternatives and the [submission tracker](../src/addon/depth_order.h) follows actual execution order across command lists. The add-on can save a scene before a destructive clear. Across supported graphics queues it checks a GPU marker before accepting a saved copy. An empty direct draw and an indirect draw with an unknown argument count require different handling.

The [geometry check](../src/bridge/survey12.cpp) compares depth structure with visible image edges. A title screen or a fade may supply too little evidence. Brief interruptions can retain the complete previous pair. Colour from one moment must never be combined with stale depth from another. When confidence runs out, expect a flat picture. Retraining a profile cannot create a missing depth buffer.

## Two views, one interface

1. [Colour conversion](../shaders/colour.hlsl) maps HDR input to the working SDR image unless the sequential display accepts linear scRGB. [Layer analysis](../src/core/layer_analysis.cpp) checks depth orientation and HUD blending.
2. Where native layers are available, the renderer uses them. Otherwise the [embedded HUD detector](../shaders/embedded_hud.hlsl) checks strokes, shapes and local depth. Its temporal pass compares screen coordinates while neighbouring colours move. Four out of sixteen local probes must agree on one displacement. A coloured stroke needs three such movements and support from both stroke orientations. Filled gauges and icons are found by a second question, described under [Recognising an interface](#recognising-an-interface). Only current-frame pixels go back into the eyes.
3. [NVIDIA interpolation](../src/relief/framegen.cpp) is an opt-in per-game experiment. When timing permits, it interpolates the colour and depth together before stereo projection. It can add latency. The launcher leaves it off for shutter glasses. Keep the game's own frame generation disabled.
4. [Relief](../shaders/relief.hlsl) computes disparity about the convergence plane and projects foreground and background. A single view cannot reveal the texture hidden behind an object. Reconstruction estimates those missing pixels. Coverage in each eye distinguishes invented pixels from visible surfaces.
5. [AutoCorrect](../src/relief/autocorrect.cpp) checks these estimates before HUD composition. [Interface composition](../shaders/interface.hlsl) can put the reticle and [what a game pins on its world](../shaders/markers.hlsl) at the depth of what each covers. It has no access to the game's world coordinates.
6. [Packing](../shaders/pack.hlsl) produces frame packing, Half-SBS, Full-SBS, top-and-bottom or anaglyph. Katanga publishes a shared pair. The sequential presenter times the two eyes against the display scan. The optional [LeiaSR adapter](../src/apps/leia_sdk.cpp) uses the vendor weaver on compatible displays. Its integration has software coverage. Tracking and 2D recovery still need a real panel test.

### A game that draws both eyes

An Unreal Engine game started with `-emulatestereo` draws two views side by side. No depth is read and nothing is reconstructed. The route has its own files, and the rest of the engine only asks it for two eyes.

| Piece | What it answers |
| --- | --- |
| [Own views](../src/bridge/own_views.h) | Finds, in the game's program, the table of the stereo device Unreal carries for emulation: the size of each view, the distance between the cameras, the framing. The same search reads a file on disk for the launcher (`sj3d_engine --views-of <program>`) and the running game for the capture add-on. |
| [Side by side](../src/relief/side_by_side.h) | Cuts the picture into two eyes and measures it: how alike the halves are, at what offset, how much detail each holds. |
| [Views watch](../src/relief/views_watch.h) | Three questions asked of those measurements: has an eye lost its scenery, are there two views at all, do the views follow the size that was asked. |
| [The route](../src/apps/own_views_route.h) | Settings of each game, the keys, what is told to the capture and to the launcher, the account written when the game leaves. |

The interface is drawn once across both views, so each eye would get half of it. In HDR, Unreal draws it apart and the capture sends it so. Without HDR it is blended straight over the views: the capture makes the game's copies of its views a second time, into [a picture of its own](../src/addon/parts_watch.h) that never gets the interface, and the engine [takes the difference](../src/relief/interface_lift.h). Views of an eye's exact size leave a part of the window bare, and the interface covers that too. In the second case there would be nothing to compare there: with each view it copies, the capture lays [more copies of it](../src/addon/parts_watch.h) over the rest of its half, in the game's picture and in its own. It tells the engine the size of the views it did that for, and [the engine](../src/relief/views_watch.h) keeps smaller views only on that word.

A game that lays its interface apart often copies each view into its finished picture itself. The [size of those copies](../src/addon/parts_watch.h) is the size of the views, whatever they show, and it settles the matter. Old pictures under the views once passed for the views themselves in the dark of S.T.A.L.K.E.R. 2.

Elsewhere the engine looks under the smaller views to see whether the game still draws them. Something alive there is not enough to say it does not: a menu or a loading picture over the whole window looks the same. The two views must be seen above it as well, three looks in a row. The full size is then taken back, and the smaller one is asked for and proven again. The third time within minutes is the last.

A game may put its picture together on one queue and copy it onto the shown one on another. The order of the submissions does not say which picture that copy is of: a game that is ahead submits the next one first. So the card says it. Each view is copied with a number, read back where the game copies its picture, and the interface is taken apart only after eight agree in a row.

A difference alone does not say how solid the interface is: a grey menu over a grey wall changes little. The [shader](../shaders/interface_lift.hlsl) measures how much of the scene's own variation still shows around each pixel. None, and the panel is solid, whatever its colour. This matters because each eye gets the panel over another part of the scene than the one it was taken from.

Unreal can draw its depth of field wrong in the second view. In the one damaged Valor Mortis capture we have, the right eye was clean before that step and held negative values after it, up to 136 at the other end. Bloom then spread them. The [step trace](../src/addon/step_trace.h) that found it copies a few rows before and after each drawing pass and counts each half apart. It runs for one picture, on **Ctrl+Alt+C**. The launcher’s answer is `r.DepthOfFieldQuality=0` in the player’s `Engine.ini`, [written after a yes and given back](../src/launcher/GameIni.cs).

Lumen's reflections can go wrong in that second view as well. In S.T.A.L.K.E.R. 2 the right eye gets green sparks on metal and wet ground, and Epic's forum has the same report for Unreal 5.5.4. That is an inference from the picture: no step trace of this game with them on exists. With the reflections turned off, the sparks are gone. The launcher offers `r.Lumen.Reflections.Allow=0`, in the same file and the same question.

What shows through water or glass goes wrong for another reason, and this one was read in the program. Before Unreal bends the picture behind such a surface, it smooths it over time, for the first view alone. Both views then take the result. The right half of it is never written, so the right eye looks through the water at whatever that memory held: the last picture, which held the one before. In S.T.A.L.K.E.R. 2 the reeds piled up over the pond. The step trace shows a single compute pass there for two views. `r.Refraction.Blur.TemporalAA=0` leaves that smoothing out, and both eyes take the picture itself. Same file, same question. That the pond is whole again is for a player to confirm.

S.T.A.L.K.E.R. 2 has an **Async compute** option that sets eleven variables of the engine, above what `Engine.ini` can say. With it, the shadow of the sun or the moon is projected once and used for both views: the right one gets no direct light. It also sends Nanite's culls to another queue, where they run while the other eye is drawn. The launcher [reads that option](../src/launcher/GameIni.cs) in the game's settings and says so. It never writes there: the game writes that file again each time it closes. The cause was read in the program. That the light comes back with the option off is for a player to confirm.

A menu may blur what is behind it: Unreal then draws on the picture and on the layer of the interface at once, which empties the layer there. The [watch](../src/addon/layer_watch.h) counts such a draw as one more on the layer. Any other opaque draw across a layer still means that it is not one.

The table of the stereo device is recognised by the bytes of its functions, as Microsoft's compiler and Clang build them. A program that holds both shapes is refused, as one that holds two tables is.

A game may leave the window it was started in when it reads its own settings. The add-on then calls the function by which Unreal itself changes its resolution, found by [the one text it writes](../src/bridge/own_views.cpp), on the thread that owns the window. No byte of the game's code is changed. It asks at most [four times in a row](../src/bridge/wide_window.h). A game may also go to full screen with a picture as large as asked: Windows makes its window the screen's size and stretches the picture. Its menus are laid out for the picture and its pointer is told for the window, so it is asked again then too.

Maximum and Exact need a window larger than the screen. Windows keeps the pointer on the screen, which is then only a part of that window. The add-on scales the positions the game reads so that the screen stands for all of it.

Without HDR the interface stays in the picture, half in each eye, when the game draws its views straight onto the shown picture, when black bars leave a part of it uncovered, or when a menu starts with an opaque blur of the whole view.

Two rules hold it together. A setting or a report is a belief: **the picture decides**. And what is shown changes only on **two independent proofs**: no view is called missing because the game stopped asking for one, unless the picture also stopped looking like a pair. A near scene brings the two views closer without changing their framing: views the capture framed and counted stay whole, up to a quarter of their width.

A weapon is held so close that its two pictures do not fuse with the eyes as far apart as the scene wants them. It alone gets eyes of its own, a quarter as far apart. The add-on knows where the game puts each eye, finds that place in the constants of the view, and for the weapon’s draws binds a copy where the eye stands nearer the middle, this picture’s and the last one’s. Depth, occlusion and materials stay the game’s. [Which draws are the weapon](../src/addon/weapon_eyes.h) is measured: a mesh that stays whole within two metres of the eye on every side while the player walks six metres or turns 130 degrees. Two metres forward or back are enough, twice, or once when something is known to be in the hand. What was in sight then lies behind now, unless it came along. The card counts the triangles beyond that distance, in draws made again without a pixel. Unreal Engine 5 leaves most of its draws to the card: their numbers are written where only the card reads them, and ReShade does not say with which command signature. [One entry of the card’s command list](../src/addon/indirect_hook.h) is therefore replaced, in a game with two views only, and such a draw is measured and made again exactly as it came. What Nanite draws goes through no draw of its own, see below. Direct3D 12 only. Flashes, smoke and other effects made of many small sprites keep the scene’s distance.

Nanite reads the place of every piece in one table that both eyes share. [The add-on](../src/addon/nanite_eyes.h) recognises Nanite's own compute steps by the resources they declare, finds the table by what is in it, and looks for the pieces that go with the player: where they stand from the eye must hold while the player walks and turns, and nothing else must explain it as well. The table is trusted when enough of its pieces are named back by what they belong to. In S.T.A.L.K.E.R. 2 one in four is not, and goes by a number of its own: those are followed as well. Where the view looks comes from the one matrix the game's own culls read to reach the picture, at byte 192 of the view. The first matrix there is another one. We first took it for the view's axes: everything seemed to stand at the eye itself, and the gun was never recognised. An eye must now stand to the side of where it looks, or that view is left alone and the report counts it as crooked. A piece that sits at the eye, where turning says nothing, is told by turning itself. Right before the culls of an eye those pieces are moved aside in the table, on the card, by what the eyes of the weapon are closer. They are moved again before that eye is lit, and put back before the shadows. This needs the culls on the queue that draws. On a compute queue nothing is moved, and the report says why. So far this is proven in a game of our own that lays its table out as Unreal 5.5 does, not in a published one.

Where the screen stands in the scene (`horizon`), how far apart the cameras are (`spacing`), and what the player holds (`weapon`), and the depth of the interface are kept in `views-<program>.ini`, beside the captures.

### LeiaSR and ghost reduction

The engine loads the versioned `SyPlayOpenLeiaV2` entry point to keep older adapters with a different virtual interface out of the render path. The weaver receives encoded SDR pixels through ordinary UNORM views. Before initializing the context, the adapter sets both shader sRGB conversion flags so that the weaver can cancel crosstalk in linear light. See [oneup03's LeiaSR guide, A.11](https://github.com/oneup03/3D-Skills/blob/main/leiasr-integration/SKILL.md).

The public 1.36.2 SDK omits the optional `IWeaverSettings1` declaration. The [adapter](../src/apps/leia_sdk.cpp) isolates the fallback declaration based on [SR-lib](https://github.com/bo3b/SR-lib/blob/api_expansion/SR.hpp). Recheck the binary interface against the runtime on SDK upgrades. [LeiaOutput](../src/apps/leia_output.cpp) reads the original settings once per weaver and scales both crosstalk factors and contrast from that baseline on changes. It restores the originals when comparing or closing. An absent interface, invalid calibration or failed write leaves image-only controls. The launcher learns which controls to show from the engine during a test or game.

The optional [SDR adjustment](../shaders/pack.hlsl) follows [output3d, section 3.4](https://github.com/oneup03/3D-Skills/blob/main/output3d/SKILL.md). One draw packs both eyes, approximates linear light with gamma 2.2, compresses contrast around mid-gray, raises the black floor and re-encodes. Padding stays black. Neutral settings keep the original two copies. Diagnostic captures use the original eyes. The per-game preset keeps the panel mode and applies 1.30× strength, 97% panel contrast, 95% image contrast and 2% black lift. **Ctrl+Alt+G** compares against the original without editing saved settings.

### Shutter glasses

The [launcher](../src/launcher/Glasses.cs) offers the Leap output on a Ctrl-click of the format picker. It keeps the saved format independent of the temporary menu entries. The optional card runs with `--seq-card --owner` and the Leap clock. In this configuration the engine ignores game producers and leaves the launcher's controls above the pattern. It reports timing changes through `SYPLAY CARD` and clock status through `SYPLAY LEAP`. A request to play waits for a successful calibration exit and rechecks the installation before starting a game session.

**Advanced…** opens the [glasses window](../src/oled/Oled.cs) in the launcher process. Both views share the same shutter options. While the dialog is open, the launcher defers display refresh and blocks a second session. On close the dialog stops its engine and the launcher refreshes the controls and language.

The [sequential presenter](../src/apps/sequential_output.cpp) uses its own D3D11 device on the rendering adapter. At times Windows serves the program in front before every ordinary GPU priority (1 to 15). A game that fills the card then held each copy for a whole picture of its own. This device and the engine's therefore ask for [absolute priority 16](../src/core/gpu.cpp), the first that goes before it; the process itself stays at "high". A shared fence publishes a complete pair. Each screen band picks the newest ready pair at the beginning of a beat and keeps it through both eyes. The Leap clock divides the display clock by a rational ratio. The optional projector has its own vertical blank clock and drift monitor. The emitter pilot publishes its state directly to the presentation thread.

The [display probe](../src/apps/shutter_display.h) matches the selected Windows display name. An HDR transition restarts the presenter, preserving calibration. PQ is decoded to linear BT.709, while scRGB passes through. Floating-point layers, restored HUD and eyes remain FP16. The SDR branch decodes the final eyes through their sRGB views. [EyeLight](../shaders/sequential.hlsl) applies the row weight in linear light on the FP16 chain. See the [operating guide](SHUTTER.md).

### Full-SBS and Katanga

The [renderer](../src/apps/engine.cpp) selects both eyes after HUD restoration and the calibration overlay. The same D3D11 stage serves games captured through either D3D11 or D3D12. Both outputs use the existing SDR conversion and preserve the flat fallback when depth is absent.

The [layout](../src/core/layout.cpp) keeps the 960 × 1080 slots of Half-SBS separate from the 1920 × 1080 slots of Full-SBS. Window capture uses a fixed native client area. Whole-desktop capture centers a 16:9 slot in each half of the primary screen, then fits the source into each slot. This overlay passes clicks through and hides when the game loses focus. The XR path checks the secondary display's advertised modes before using the existing loan and recovery logic.

[KatangaOutput](../src/apps/katanga_output.cpp) draws both encoded UNORM views into a single BGRA8 UNORM render target. Each eye retains its original width and height. The shader sets alpha to one. The local left-eye preview is optional on each frame and its swap chain never gates publication. CPU readback is reserved for an explicit PNG dump or a test.

The interop contract follows [oneup03's guide](https://github.com/oneup03/3D-Skills/blob/main/output3d/SKILL.md), the [UU3D producer](https://github.com/oneup03/UU3D/blob/flat3d-afw/src/mods/vr/flat3d/Flat3DKatanga.cpp) and the [VRScreenCap dev8 reader](https://github.com/artumino/VRScreenCap/blob/v0.4.0-dev8/src/loaders/katanga_loader.rs).

- Create a D3D11 shared texture on the game's adapter. Publish its legacy KMT value in the low 32 bits of the eight-byte `Local\KatangaMappedFile` slot. A zero value means there is no pair.
- Serialize setup with `KatangaSetupMutex`. Keep the old texture live until the replacement's first draw completes. Exchange the handle atomically and clear only the value owned by this publisher.
- On subsequent frames, [Flush1](https://learn.microsoft.com/en-us/windows/win32/api/d3d11_3/nf-d3d11_3-id3d11devicecontext3-flush1) schedules the optional `Local\KatangaFrameReady` event at GPU completion. Polling consumers can ignore the event. The protocol provides no acknowledgement that a reader has finished sampling.
- [Native tests](../tests/test_katanga.cpp) give named objects a private suffix. They verify the byte order, eye boundaries, resolution changes, teardown and contention. A separate process opens the texture using only the mapping and its own D3D11 device.

### Believing a depth between two proofs

A strict proof needs light, contours and motion. A doorway in the dark offers none of them. Between two strict proofs the D3D12 bridge keeps a [belief](../src/core/conviction.h) and asks two things of every pair of neighbouring originals.

- **Continuity.** One movement of the eye has to explain where every surface went. A new point is legitimate if it was hidden behind something nearer or outside the frame.
- **Coincidence.** When a contour sweeps over a point, depth and colour change in the same picture. A late depth changes afterwards. Each swept point is a ballot.

Ballots add up like log likelihoods and fade over about a second. Belief never starts on its own: a strict proof must come first. A contradiction is not shown, and a lasting one ends the belief. Every displayed picture still carries its own colour, its own depth and a valid GPU receipt.

The [witness](../src/core/witness.h) compares a depth with the same depth moved by one cell in four directions and turned upside down. Only the right place wins, in the dark and in fog as well. Where every contour runs the same way, a depth moved along them fits as well as the right one: such a reading keeps a relief already earned, and never earns one. A [lineage](../src/addon/depth_lineage.h) follows the scene when a game rents another depth texture almost every picture, as long as a single one can be the scene.

### Steady planes

Temporal antialiasing moves the camera by a fraction of a pixel in each picture. Under a still colour, a pixel at the edge of a thin bar receives the depth of the bar, then of the wall. The [steady pass](../shaders/steady.hlsl) gives it to the plane found there most often. Where the picture moves, the edge drawn by the colours decides. A plane is kept only when the current depth has just found the other one of the pair. Run the engine with `--no-steady` to compare.

### Following a relief for a moment

Depth can go missing for a picture or two without the scene going anywhere. [Inertia](../src/relief/inertia.h) then looks for each surface of the last measured original in the current picture and moves its disparity along. It always searches from that measured original. Following a followed picture would add up its mistakes and keep a dead scene alive.

- **A deadline, set once.** 150 ms, or 180 ms when depth has come back at least twice within a second. It shrinks when the GPU is short of time. A measured original is the only thing that renews it.
- **All or nothing.** The strength is the one the player chose until the deadline, then zero. After a loss, full strength returns only once enough measured pictures have been counted.
- **Nothing learns from it.** Capture, profiles, the interface map and convergence never receive a followed depth. Every pixel shown comes from the current picture.

Run the engine with `--no-inertia` to compare.

### Edges between two depths

When upscaling is on, depth is smaller than the picture and its edge can sit a pixel or two beside the visible one. [Relief](../shaders/relief.hlsl) allows for that margin and lets each pixel’s colour say which surface it belongs to. In HDR a dark scene holds very small linear values, so two sides that differ plainly to the eye are nearly equal as numbers. Their ratio is compared as well as their difference.

### Recognising an interface

A pixel that keeps its colour while the depth behind it changes is evidence of an interface. The [detector](../shaders/embedded_hud.hlsl) gathers that evidence per pixel and, in a map of 320 × 180 cells, where the interface usually is. In a sure cell a new digit is protected at once. The map only says where to look. What is protected always comes from the picture on screen. A [small rule](../src/relief/hud_route.h) decides whether a picture is separated, only observed or left alone, so a film or a native interface layer does not erase the map. Very transparent elements give too little evidence.

Text gets a second opinion because signs in the world are text too. At most twice a second a grey copy of the picture goes to a [reader](../src/relief/hud_text.h). It asks Windows’ own text recogniser through a [small helper](../src/apps/ocr.cpp), and a built-in detector works when Windows has nothing to offer. Both return boxes. No words are kept or compared, nothing goes online, and only counts reach the log. The renderer then checks each stroke in the current picture. It has to stay on the glass while the scene behind it moves. **Ctrl+Alt+O** switches this check off and on.

## Three kinds of learning

**[Game discovery](../src/launcher/Games.cs)** reads installed Steam manifests and scans additional game folders only after the user picks them. The two lists stay separate so a missing Steam manifest cannot turn a library into a loose executable scan. Detection reads file headers. Preparing or starting a folder game rechecks the EXE, architecture and protection markers. Launch uses the full path with shell execution disabled.

Steam preferences and shortcuts keep the AppID and existing profiles retain their executable base name. For a folder game, the installation path identifies preferences and the selected EXE path identifies the shortcut, AutoCalibrate and AutoCorrect. Each key uses the first 128 bits of SHA-256 over the absolute, uppercased UTF-8 path. Moving the game changes its keys. The renderer accepts only `local-` followed by 32 uppercase hex digits with `--local-profile`. The real executable name still identifies the capture session.

The [library page](../src/launcher/Library.cs) keeps the complete catalogue for name collisions and a separate list of visible games. **×** stores one installation key in `Library.json` under `HiddenGames`. Hiding a second `Game.exe` cannot make the first one the sole owner of a learned profile. A scan of the parent folder honours the hidden list. Restoring a title, picking its own folder again or starting its SyPlay3D shortcut clears that key. **Remove** forgets a manual scan location. Steam discovery still reads its own manifests.

The sign on a cover reads the receipt beside the game and the notes in `Library.json`, and [verifies nothing](../src/launcher/Games.cs). What was seen of a game’s two eyes holds for the size and date of its program: an update of the game starts again at **3D to try**.

[Covers](../src/launcher/Artwork.cs) come from the player’s own picture, then Steam’s cache on this PC, then the icon of the program. Those files are only read. The launcher goes online on two buttons. **Find them on Steam** sends the titles of the games without a cover. **Check** asks GitHub for the [list of ReShade versions](../src/launcher/ReShadeNews.cs) and downloads nothing. The [controller](../src/launcher/Gamepad.cs) is read while the launcher is in front and no game runs.

**[AutoCalibrate](../src/core/autocalibrate.cpp)** measures game-specific parameters from original scenes. It seeks 16 distinct usable views, with a ceiling of 60 samples. A repeat can advance the sample counter without adding a scene. A completed local profile lives in `captures/AutoCalibrate`. Retraining keeps the existing file until its replacement is ready. The [official list](../profiles/official.txt) binds each author-reviewed profile to an AppID, executable and SHA-256 digest. A successful local training run cannot grant the **Verified profile** badge.

**[AutoCorrect](../shaders/autocorrect.hlsl)** examines small reconstruction errors at most once per 125 ms on fresh originals. Its 16-entry GPU ring uses at most 384 × 216 samples per entry, 20.25 MiB in total. Its optical-flow session is independent of interpolation. A mobile track must agree in both directions and pass colour, depth, disparity, mask and consistency checks. With no compatible driver the policy uses fixed regions.

Two axial estimates at radii 1 and 3 compete against an independent reference. The policy requires at least two probes, an average starting error of 24/255 and more than 30% estimated improvement. Three favourable observations in five may include isolated gaps. Contrary evidence breaks the chain. Two consecutive observations can suffice after a manual mark, for a known preference, or when both observations have four or more probes, average error at least 128/255 and gain at least 60%.

Up to 16 trials can run at once. The full-resolution shader checks each pixel again, rejects HUD and covered pixels, blends in 25% steps and measures what was actually written. A transferred trial has to earn its next success at the destination. Ten measured successes earn one preference vote. On normal exit the engine saves changed votes under `captures/AutoCorrect`. No images, badge changes or display settings go into that file.

**[The memory of a game](../src/core/learned_game.h)** keeps two hints from one session to the next: the interface map and the [depth recipe](../src/core/depth_recipe.h), which is the place, format and relative size of the depth that was believed. They live in `captures/Learned/<game>-<width>x<height>.sjlearn`, one file per game and picture size. A damaged file or one from another version is ignored. Reloaded cells start below the level at which they protect anything. The recipe tells the capture which candidate to examine first and gives it no vote. Without AutoCalibrate nothing is read or written. Retraining deletes the files of that game only. They contain no picture.

## Reading a session

Packaged builds use `%LOCALAPPDATA%\SyPlay3D`. If only the pre-0.2 data folder exists, both the launcher and renderer keep using it. Preferences live in `Library.json`. Development builds keep captures under the checkout. On first use the launcher follows a French Windows UI and otherwise starts in English. The launcher and the advanced glasses window share the saved choice. [French launcher strings](../src/launcher/locales/fr.json) use their English counterparts as keys. [Glasses pages](../src/oled/Texts.cs) keep both languages together.

Depth measurements fill about 50 MB of `captures/engine.log` an hour. [The journal](../src/core/journal_file.h) keeps to 64 MB on the disk, in two halves: `engine.log`, once it holds 32 MB, takes the place of `engine.previous.log`, which is lost. So a session of more than half an hour can lose its beginning. The full half is renamed while it is open and closed on a thread of its own. Closing it took two seconds here, and the picture would have waited. Larger files from an earlier version are cut down to their last 32 MB when an engine starts. The launcher reads the end of both when it looks for games that stop at the start.

| In `captures/engine.log` | Read it as |
| --- | --- |
| `depth survey`, `stereo continuity` | Candidate selection, interrupted copies and GPU mismatches |
| `Embedded HUD`, `stationary` | Total protected pixels and the subset found by the stationary-stroke pass in the numbered sample |
| `Learned game`, `Depth recipe` | What was remembered at the start, and where the depth has just been found |
| `flow`, `tracked`, `moved`, `transfers` | Tracking backend, matches, region changes and active trials that moved |
| `candidates`, `trials`, `confirmed` | Region/class observations, trials started and preferences earned. Several observations can describe a single incident. |
| `sparse`, `gain`, `waiting` | Too few probes, insufficient improvement or insufficient history |
| `motion`, `conflict`, `cooldown`, `capacity` | Uncertain or ambiguous tracking, temporary hold or no free slot |
| `vanished`, `prediction`, `measured` | Lost support, prediction no longer convincing, or the actual result failed to improve |
| `AutoCorrect decisions` | Latest example per changed reason, with inspection, tile, probe count and errors for the original and both estimates |
| `Katanga: Full-SBS` | Width of both eyes together, height, pixel format and adapter. The preview shows the left eye. |
| `LeiaSR: panel defaults`, `LeiaSR: profile`, `LeiaSR: comparison` | Original calibration, active SDR settings and the comparison requested with Ctrl+Alt+G |
| `sequential: capture to scan`, `sequential: DXGI slip` | Timed presentation and grouped late scans. [Read the timing notes](SHUTTER.md#files-and-diagnostics) before interpreting the figures. |

**Ctrl + Alt + C** saves a local capture and marks an incident for two seconds of closer inspection. It cannot force a correction. With missing depth the report can end in `_flat.txt`. In relief, [two seconds of every depth the sensor measures](../src/apps/flat_capture.h), the one in use and the others, go into a folder named after the capture. A sampled HUD measurement may predate the marked frame.

The [pacer](../src/core/pacer.h) aims to pick up a completed frame close to refresh. Its two logged delays describe frame age at pickup and the wait from pickup to Windows' reported refresh. A Cyberpunk run at 24 Hz averaged 26.5 + 8.8 = 35.3 ms across 3,151 matched frames. This excludes the display's own processing and does not measure input-to-photon latency. A previous run used different settings and timing instrumentation, so it cannot isolate an improvement from any one change.

## Projector recovery

[Screen inventory](../src/apps/screen.cpp) has two different keys. The Windows interface ID selects an active output now. A SHA-256 digest of its complete EDID can match a saved profile to a new interface later. Each 128-byte block must pass its checksum. A missing extension, cloned desktop, duplicate fingerprint or incomplete identity prevents automatic matching. Two identical units connected one at a time can still advertise exactly the same bytes. An HDMI intermediary can also change the EDID.

The launcher keeps `TargetEdid` alongside the game’s chosen format. A saved fingerprint takes precedence over an old port. The engine rechecks both keys at launch. An unavailable saved format stays unselected. The read-only command `sj3d_engine.exe --outputs --edid` adds two fields to each inventory row. Column 14 is the fingerprint or a dash. Column 15 is 1 if Windows offers 3840 × 1080 at 60 Hz and 0 otherwise. The original `--outputs` format is unchanged.

### Opting one projector into automatic restoration

Use this only for a secondary projector on an NVIDIA output with known working frame-packing timings. The launcher can recognize a display without permission to add timings. To approve restoration, put a local `FramePacking.json` beside `Library.json`. Use the 64 hexadecimal digits in **column 14** of the projector’s `--outputs --edid` row for `Edid`. A dash means no usable fingerprint. Keep it private. Set each flag only for a timing already verified on that link. The placeholder below deliberately cannot match.

```json
{
  "Edid": "REPLACE_WITH_THE_64_UPPERCASE_HEX_DIGITS",
  "PreviousIds": [],
  "Restore1080p24": true,
  "Restore720p50": false
}
```

`PreviousIds` is optional. It accepts decimal interface IDs as strings to associate profiles from older releases with this fingerprint. Only list IDs independently confirmed to belong to the same display. Remove the file and reopen SyPlay3D to disable automatic restoration. Timings already saved in the driver remain available. Neither the file nor a real fingerprint ships in a release.

At startup, on refresh and after a debounced idle display change, the [launcher](../src/launcher/Runtime.cs) checks the approved modes against the raw driver list. It sends at most one restoration request per launcher run. Repeated driver notifications cannot trigger another trial. The native helper refuses the primary display, ambiguous identities, an active engine and an outstanding desktop loan. It repeats discovery before each missing timing, records the previous desktop, asks NVIDIA to test and save the mode on this output, ends the trial and verifies the desktop and mode list. Failure stops the sequence. A pending desktop recovery note survives an interrupted trial.

| Authorized format | Driver timing | Automatic creation |
| --- | --- | --- |
| 1080p per eye | 1920 × 2205 at 24 Hz | Only with `Restore1080p24` |
| 720p per eye | 1280 × 1470 at 50 Hz | Only with `Restore720p50` |
| 720p per eye at 60 Hz | 1280 × 1470 at 60 Hz | Never |

## Contracts for capture changes

| Boundary | Invariant and failure behaviour |
| --- | --- |
| A draw inside a D3D12 bundle | Save the work of each writing draw at record time. Preserve the actual direct vertex count, indirect count and depth comparison votes. A final read-only pipeline cannot erase preceding writers. Replay against the caller's bound depth. An explicit pipeline change persists on the parent. |
| A second direct queue | Each candidate carries its own writer queue, depth resource and optional stamp. One foreign source per submission. A stamp can authenticate only its own saved copy. A mixed writer, uncertain order or missing required proof excludes that candidate. |
| Survey selection | Each candidate has a parallel texture. A selected index must resolve to the same token, depth resource, site and orientation. Never retain track pointers over a survey mutation. A forgotten token cannot validate a new resource at the same address. |
| Missing copy | A brief gap may hold a complete verified pair. Recovery never combines new colour with stale depth. A private probe cannot become a displayed frame. |
| Several windows | Rank visible foreground windows above background, tool and hidden windows. A challenger needs three presentations at most 250 ms apart. An incumbent expires after one second. A handover discards mixed evidence. |
| Submission contention | A writer on another thread can trigger a wait until 0.3 ms after the recorded touch. The diary reports actual count, total and maximum duration. Scheduling can make observed waits longer. |
| ReShade log | Errors and other messages have separate 128-entry rings and independent limits of 16 admissions per second. Repeat suppression expires after five seconds for errors and thirty for other levels. The host callback runs outside the lock. |

### Reading a depth loss

After five seconds of flat frames the renderer requests a diary. Persistent losses are sampled again at intervals of at least fifteen seconds. The launcher shows a short reason in the existing status area. The engine journal includes the machine-readable code and the survey summary. The next actual stereo frame clears the warning.

| Code | Interpretation |
| --- | --- |
| NO_SCENE | No sufficiently active scene-shaped depth was observed. This includes menus. It does not establish how the game generated its depth. |
| INACCESSIBLE | A depth candidate could not be copied or failed a capture eligibility check. Inspect format, samples, arrays, mip levels and queue exclusions. |
| UNSAFE_STATE | The resource state was uncertain. A speculative transition could damage the game's rendering. |
| CHECKING | A plausible candidate is waiting for geometry checks. |
| MISALIGNED | All current candidates failed the image alignment test. |
| INTERRUPTED | A previously available path or recorded scene was lost. |

D3D12 requires an eligible depth-stencil texture, one 2D slice, one mip and 1, 2, 4 or 8 samples. A title whose only depth is written through a compute UAV without a usable depth-stencil view is outside this capture path. The same applies to array-only D3D12 depth. No profile can turn one of these resources into a supported view.

## Competing depth surfaces

The D3D12 survey considers up to four otherwise eligible foreign candidates in draw-score order. The primary gets a small ranking preference. Three consistent geometry measurements are required for each foreign surface. Votes belong to the resource, writer queue, capture site and depth convention. A changed route starts over. Resource destruction, output changes and a failed GPU receipt invalidate evidence.

A challenger that needs a different GPU source gets a private measurement on its own turn. The renderer keeps its last complete pair while the private slot stays unavailable to readers until the fence completes. A later selection uses fresh colour and depth. The bridge never combines the winner's texture with the challenger's proof.

An established route normally gets a new probe after 850 ms. Fewer than 100 edges, a HUD covering at least half the grid or an ambiguous orientation do not by themselves contradict it. A weak result brings the next probe forward. Only a positive observation renews the 1.8 s trust window. A short [continuity allowance](#depth-signals) can keep the active route available at that deadline. After expiry the route has to earn three votes again, even if it is now the sole local primary.

On the first clear mismatch, the active route stops supplying depth. A validated rival that outranks the previous score can win immediately. A weaker rival waits for confirmation even if it also has three positive votes. Otherwise the sensor can check the original route privately within 95 ms of the last delivered pair. A positive result in the same orientation restores that route. A second mismatch, a changed orientation or an expired deadline cancels this shortcut. A separate two-picture allowance covers missing copies within the same time limit. The sensor never attaches old depth to fresh colour.

The [optional score channel](../src/bridge/geometry_log.h) is separate from the picture bridge and the pass diary. The add-on sends numeric results for every completed D3D12 probe, including private challengers. A 512-entry ring separates the render thread from file I/O. The engine filters by connection generation, reports overruns and writes `Depth geometry` lines to `engine.log`. Older add-ons can still deliver pictures without this channel.

- `#` identifies a route for this capture device. `primary` indicates draw ranking. `selected` is the chosen route at submission, with zero meaning none. Picture number and elapsed milliseconds identify the original measurement.
- `upright` and `flip` are raw edge matches. `alignment` smooths accepted matches with a weight of 0.35 on each new score. The state and bounded vote counts describe the result after evaluation. An expired token only has raw evidence.
- A candidate discarded before measurement has no geometry score. An invalid GPU receipt also discards its probe. Use the depth survey or a manual capture for submission details.

### Replaying a decision

[DepthVotes](../src/core/depth_votes.h) is shared by the D3D12 survey and the [offline reader](../src/apps/decision_replay.h). Each track keeps at most five vote deadlines. Three matching observations are always required for acquisition. A new source, a changed orientation and a hard loss require consecutive votes. Only a previously validated route that reached its trust deadline while uncertain starts the wider window. This clears every old vote. A neutral observation occupies a slot only with sufficient edges, less than half HUD coverage and a finite lead in the same orientation. It contributes no vote and cannot renew trust. A contradiction or an unusable reading closes that wider window. No capture, ranking, shader or presentation pass was added.

Replay compares three, four and five slots on the same recorded sequence. Each confirmation needs three positive probes within 1.8 seconds. The 95 ms private recheck has its own existing contract and is excluded. The reader keeps separate histories per session, route, size and capture site. It discards pending history across broken records, missed measurements, backwards timestamps and duplicate or out-of-order pictures. An early decision followed by a negative vote or a sign reversal before the recorded confirmation is flagged.

V1 contributes the original positive and negative counters. V2 supplies evidence directly. The sensor writes the existing monotonic probe submission tick into V2 journal lines. For older journals the reader subtracts probe age from the whole-second write time and keeps submission order. Legacy timing is approximate. Submission and evaluation can differ by GPU readback time.

The first decision is an index into a fixed probe sequence. A live decision changes which probes run next. The log lacks full textures, per-tile scores and discarded GPU receipts. Replay cannot establish visual correctness or predict a new percentage of stereo frames. The original DXGI interruption counters describe only interruptions followed by a return to stereo.

### Saving a competing surface early

Hellraiser sometimes clears a second full-size DSV, draws into it and sends both planes straight to shader read on the same list. By the time the renderer asks about the surface, its memory may already have been reused. When the survey sees competing candidates that need a receipt, it arms the next eight source pictures for an earlier checkpoint. The existing per-device backup budget of 192 MiB still applies.

The [recorder](../src/addon/addon_d3d12.cpp) requires a same-list clear, a depth-writing draw with a writable DSV and an unambiguous exit from depth write into combined pixel and non-pixel shader read. ReShade omits the plane index. A two-plane format needs two matching transitions. One anonymous transition is insufficient. A conflicting transition, a clear or an alias cancels the pending checkpoint. Outside render passes the next safe command can save plane zero and restore its read state. A later write invalidates that copy. The exact writer queue, submission order and GPU stamp remain mandatory. A failed stamp cannot cast a vote.

### Regional and adaptive evidence

The [edge pass](../src/core/layer_analysis.cpp) also sums the existing 320 × 180 probe into four columns and three rows. It needs no additional readback. A cell needs at least 16 edges, a match of 0.30 and a lead of 0.16 over the opposite orientation. The original global vote still wins when available. The [D3D12 survey](../src/addon/depth_confidence.h) can accept a weaker overall match only if all of the following hold.

- At least three cells across two rows and two columns agree. No strong cell points the other way. Supporting cells contain at least a quarter of all edges.
- At least eight of the original 16 × 16 tiles agree and outnumber opponents at least three to one. The global orientation lead reaches 0.08. The 100-edge minimum and 50% HUD exclusion still apply.
- The match clears a regional floor of 0.18 at startup. A new route still requires three independent positive probes. Regional decisions get another measurement after 250 ms when a probe slot is available.

Each tracked route in this game session keeps two rolling sets of up to 16 distinct, globally validated scene signatures, one below 1,200 edges and one at or above it. After three references in a set, the floor is half its lower quartile, bounded to 0.14–0.22. Neither regional matches nor repeated signatures train this distribution. Changing orientation clears both sets. Replacing a writer or destroying a route discards its history. No reference data is persisted to a game profile.

The optional V2 score channel appends `regions`, `evidence`, `regional floor`, `anchors` and `early`. The two hexadecimal masks give upright and inverted support in depth coordinates. Bit zero denotes the top left cell and bit eleven the bottom right. `early 1` identifies a probe of the earlier stamped copy. The engine can still consume V1 scores from an older sensor.

## Depth lifecycle

The D3D12 sensor sends a separate, optional stream of numerical observations to the engine. A device-local `R` number is assigned at resource creation. `born` is the monotonic tick of that callback in milliseconds. Destroying a watched resource emits a final record. The next allocation gets a fresh number even if the driver reuses the address. A survey token such as `#1` identifies a candidate route and can restart on reset. A `Q` number identifies a queue while it lives. Zero means unavailable, including exhaustion of the 16 queue slots. Neither handles nor image data enter this stream.

The trigger is the first successfully presented flat original after a depth-bearing original. Private probes, busy slots, generated midpoints and held pairs cannot trigger it. An in-game menu can. The sensor does not know which scene the player intended to view.

- Find `Depth lifecycle: loss` and `recovery`. The two `shown` numbers identify the first flat and first restored originals. `interval_ms` measures successive loss onsets. `duration_ms` measures time to recovery. Log prefixes show flush time, so use `tick` for timing.
- Match `picture` with `Depth geometry`. The `result-for` number identifies the earlier probe that just completed. Check `selected`, `probe` and the delivery status separately. A queued depth copy can still fail its receipt later. `GPU ok/bad` gives cumulative counts and `last-bad-picture` identifies the most recently rejected receipt.
- Compare `R`, draw counts, indirect draws, vertices, clear values, lost draws and partial clears across the transition. A stable number proves only that the resource survived. Multiple passes can reuse one allocation. An alias barrier alone cannot prove a particular texture was overwritten.
- The five serials in `clear/write/copy/alias/last` are command list submissions within that picture. Compare them with `colour`, the back buffer submission. Zero means there was no surviving observation. Compare the cut's draw count and stamp with the requested `expected` stamp. `armed` describes the backup at inspection time. The flag alone cannot establish that the copy succeeded.
- The sensor reports up to four resources, prioritising the primary and last published depth, then the existing candidate order. A candidate may have no geometric score. `excluded` is a bit mask for missing queue (1), other queue (2), dimension (4), array (8), mips (16), samples (32), flags (64) and format (128). Queue refusals also carry the specific reason.

The mapping and the engine history each hold 512 records. The engine samples up to 1.5 seconds before a loss, the outage itself and 0.5 seconds after recovery. It retains extra detail at both transitions and around delayed negative feedback. A burst limit of 48 entries per ten seconds bounds output. Check for `channel missed`, `history overrun`, `rate limited` and `still open` before drawing conclusions. A sensor from an earlier preview can still supply geometry scores independently.

## Depth signals

`Depth signals` is an optional D3D12 diagnostic stream. Match `picture` and the candidate number to `Depth geometry`, then use `R` to find the resource in `Depth lifecycle`. The time is the monotonic tick of the submission. A row is reported one original later, or flushed with a missing neighbour. The live sensor computes contrast and depth continuity as soon as the current readback clears its GPU receipt. The later colour comparison remains diagnostic. A missing grid leaves the existing geometry test in charge.

### Conditional continuity

A low score on a dim contour can mean poor visibility. The sensor checks the colour change at depth boundaries against both the surrounding pixels and the scene average. A weak match must lead in the established orientation by at least 0.04, reach 0.06 and face no strong opposing region. The [contrast check](../src/addon/depth_confidence.h) needs at least 64 visible boundaries covering half the depth edges, a jump of 6 to under 24 RGB levels, at least twice the scene average, and relative sharpness of at least 0.16. The normal edge-count and HUD exclusions apply.

On an active, previously validated route this becomes `evidence continuity` only if at least 95% of the depth samples agree and 60% of the boundaries persist from the immediately preceding original. It is a neutral reading. It never acquires a route, teaches a threshold, restores a suspended source or refreshes the last positive vote. It can cover 250 ms from the reading, capped at 500 ms beyond the normal 1.8 s deadline. Missing or older references cannot renew it. Each eye still receives fresh matching colour and depth.

After a rejection the sensor may check a previously proven source again after 125 ms for up to three seconds after the last positive evidence. This includes a new tracking number for the same live texture, writer, site and Z convention. Previous votes stay with the original number. A featureless image with weak geometry blocks continuity and accelerated retries. The normal probe slot limit, competing sources, GPU receipts and the global 60 ms throttle still apply.

### Offline comparison

Run `sj3d_decisions --details engine.log`. [Signal replay](../src/apps/signal_replay.h) joins the separate streams by session, picture, monotonic tick and token. It applies the logged spatial evidence twice through the live track logic, with and without the new constraints. Check baseline trust differences before interpreting extra probes. A lifecycle record must identify the texture lifetime and queue for a cross-token retry estimate. The tool reports eligibility, not hypothetical scores in unsampled gaps. It uses recorded probe times, rounded measurements and assumes continued delivery on the same route during a simulated extension. Older logs can lack observations. Masked edges in a three-colour comparison can reduce the logged support count, so replay can be more conservative than the live decision. The temporal scores themselves never influence validation.

### Sampling cost

The ordinary probes can be 850 ms apart. Sampling two of them would be a poor way to test a one-picture lag. Instead, a small compute pass reads the colour and a depth snapshot already prepared for publication or a joined cross-queue probe. It observes 160 × 90 points, resolves MSAA to the nearest sample and masks native alpha when available. It cannot see embedded HUD as a separate layer. During flat output it can still collect adjacent colour. A local private candidate with no matching readable snapshot has no diagnostic depth report.

The pass uses a separate descriptor heap and four asynchronous slots. It runs on eligible submissions starting with a probe and stops after 1.5 s without another. Each grid is 115,200 bytes. The existing completion fence and stamp receipts gate CPU access. A bad receipt invalidates the slot and the comparison history. A busy observer skips work. No new fence wait or full-size texture is needed. Only numbers enter the dedicated shared log. Older engines and sensors retain the previous picture, geometry and lifecycle protocols.

### Reading a row

- **Depth alone.** `occupied` is the fraction of samples with finite non-clear depth after normalising reversed Z. `reference` and `dt_ms` identify the comparison picture. Prefer the previous original. A preceding probe up to 1.5 s old can supply a depth reference during a gap. Both require the same session, resource, route, orientation and dimensions. `overlap` counts valid pairs where at least one sample is non-clear. `stable` gives the fraction agreeing within 5% of the larger value. `retained` is the fraction of current boundaries found at the same position, axis and direction. Camera motion can lower both numbers. A static empty buffer offers no confirmation.
- **Contrast.** `luma` is mean encoded brightness on a 0–255 scale. `contrast` is the average maximum RGB channel difference over adjacent samples. `at-edges` measures that difference along depth boundaries. `relative` expresses local edge sharpness relative to neighbouring changes. A sharp but dim contour can retain a strong relative response while the absolute colour match falls. These are clipped code values, including for HDR.
- **Time.** `colour[-1/0/+1]` scores each available colour against the **same centre depth edges**. The first score uses the previous original, the middle uses the current original and the last uses the next. A neighbour must have an adjacent picture ID in the same view and be within 100 ms. `compared` counts edges shared after masking. The three scores use the same positions and orientation. These lower-resolution scores have their own scale. Compare them to each other. A repeated lead on moving contours warrants investigation. A tie, cut or single high value cannot establish a timing fault.

`NA` marks unavailable evidence, including fewer than 32 valid depth pairs for stability or 12 usable contours for colour matching. Missing pictures are never filled with the nearest probe. A nonzero `Depth signals: ... records missed` count reports a reader overrun. Existing logs cannot reconstruct these measurements.

## In-game frame generation

The launcher reads explicit DLSS, FSR or XeSS frame-generation switches from matching Unreal `GameUserSettings.ini` files for `*-Win64-Shipping.exe`. The setting may be dormant. This check is read-only and does not change the player's SyPlay3D interpolation preference.

The [runtime detector](../src/apps/game_framegen.h) compares increments in D3D12 presentations without a draw to new submissions over successive reporting windows. It waits for scene depth, at least 24 sent pictures per window and three consistent windows near one, two or three extra presentations per original. Two consecutive windows with at least 20% flat pictures raise a depth-loss warning. Two windows outside those cadence bands clear the signal. Counter resets discard old evidence. Repetition alone cannot identify a vendor or prove causality. The detector has no authority over depth selection.

## AutoBudget

The [policy](../src/core/auto_budget.h) uses completed timestamp queries from an eight-slot ring. Six additional markers bracket depth setup, disparity, matte and the two eyes. The outer measurement includes the rest of rendering. These passes do not account for the game itself. Disjoint, missing and out-of-order results are ignored. WARP keeps full quality.

Twelve consecutive eligible timings above 85% of the display period, with matte and eyes above 30%, enable economy mode. Ninety below 65% restore full quality. Old in-flight timings cannot immediately reverse the change. The two eyes always use one decision. Flat frames never train the controller.

The [renderer](../src/relief/relief.cpp) keeps the same disparity and convergence. Economy mode reduces the matte radius from three pixels to two and uses horizontal background reconstruction instead of fitting a slope. Each eye searches the required positive and negative half-displacements separately plus support for the matte and rounding. Narrowing that search below the surface displacement can create a hole. Run the two-eye regression cases before changing the bound. The engine option `--full-quality` keeps full edge processing for comparisons.
