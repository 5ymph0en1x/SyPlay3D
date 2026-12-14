# SyPlay3D

![Illustration of a projector casting a midnight skyline, with an orange sphere floating into the room and a blue one in the distance](docs/images/syplay3d-cinema.png)

**Give a Steam game a second eye.** SyPlay3D uses the depth your game already renders to build a view for each eye. Play on a 3D projector, TV or compatible glasses-free display. Got red/cyan glasses? [Try a real frame right here](#try-it-in-3d).

[Releases](https://github.com/5ymph0en1x/SyPlay3D/releases) · [Quick start](#quick-start) · [Game support](#what-can-i-play) · [War stories](#war-stories) · [Under the hood](docs/ARCHITECTURE.md) · [Build](docs/BUILDING.md) · [What’s new in 0.2.0](CHANGELOG.md)

## Why this exists

There’s a Sony VPL-HW55ES in the room. It still throws a gorgeous 3D picture. The awkward part is convincing a modern PC game to send it two views.

A game already spends a fair amount of GPU time working out which things are in front of which other things. SyPlay3D borrows that answer. A ReShade add-on captures the colour frame and its **depth buffer**. A separate renderer shifts visible surfaces by different amounts for each eye, estimates the newly exposed slivers of background, then puts the interface back.

Try walking through a doorway. The frame should pass close by, the corridor should open up behind it, and the subtitle should remain one perfectly boring subtitle. We have developed a considerable appreciation for boring subtitles.

### The rules we build by

- **One awkward game should teach the next one something.** Put the strange case on a repeatable test bench. Keep a measurement in a profile when it really belongs to that game.
- **A flat frame beats a wrong pair.** When depth no longer matches the picture, stop guessing. A moving camera makes yesterday’s excellent depth buffer a particularly bad idea.
- **It’s your installation.** Show the files before setup, respect existing mods, keep a receipt and check hashes before removal. Learning and diagnostics stay on the PC.

## Quick start

**Windows 10 or 11 x64 · .NET Framework 4.8 · Steam · Direct3D 11 or 12 x64.** Use single-player games without anti-cheat. The launcher can detect some protected installations. It cannot certify every game.

1. Find `SyPlay3D-0.2.0-win64.zip` and its matching checksum under [Releases](https://github.com/5ymph0en1x/SyPlay3D/releases) when available. Extract the whole folder and open **SyPlay3D.exe**. The build is unsigned. GitHub’s source archives need a [local build](docs/BUILDING.md).
2. Select your display and **Test 3D · 10 s**. For a projector or TV, extend the desktop and leave your monitor primary. The test works before you change a single game file.
3. Pick an installed Steam game. Search by title or AppID, or select **Add Steam library** for a missing folder. **Official** means the SyPlay3D author verified this profile. **Local** means this PC learned it. A listing alone says nothing about compatibility.
4. Close the game, choose **Prepare game for 3D** if offered and check the path. The Windows package includes both tested ReShade builds. Setup works offline and can reuse a compatible installation. Stop if a conflict is reported.
5. Turn off in-game frame generation. Select **Play in 3D**. If another launcher appears, start the game there too. **Stop 3D** leaves the game running.

**3D can start on the first usable scene.** AutoCalibrate learns in the background. Move through different rooms or look outdoors. It looks for 16 distinct usable views in up to 60 samples. Looking at the same wall for a minute makes you an expert on the wall. It still counts as one view.

![SyPlay3D 0.2.0 in English, with Steam game selection, display format and stereo depth controls](docs/images/launcher.png)

[Player guide](docs/beta/README.txt) · [Report a problem](CONTRIBUTING.md)

## What can I play?

| Game | What we know |
| --- | --- |
| [Prey (2017)](profiles/Prey.ini) | **Official** · D3D11. Measured crosshair position. |
| [Cyberpunk 2077](profiles/Cyberpunk2077.ini) | **Official** · D3D12. Dynamic convergence, curved HUD, objective markers and HDR-to-SDR settings. |
| The Planet Crafter | Tested locally. The capture add-on can find a clean scene on an intermediate texture. |
| StarRupture | Stereo observed in play. Depth continuity and foreground edges remain regression cases. |
| Hogwarts Legacy | Outdoor stereo observed. Some interiors lost depth. A command-list replay explains one case. A full in-game retest is still needed. |
| Resident Evil Requiem | **Startup crash on the tested build**, including Capture only. If available, use **Manage → Startup diagnostics → Pause ReShade and SyPlay3D**, then launch from Steam. |

Unverified games may work, render flat or fail to start. The three per-game modes are **Standard** (ReShade 6.8.0), **Compatibility** (6.9.0) and **Capture only** (6.9.0, effects runtime disabled). SyPlay3D remembers a mode after at least 60 original frames with depth over at least five seconds. A splash screen has yet to earn a passing grade.

## Try it in 3D

Put the **red lens over your left eye** and the **cyan lens over your right**. The orange ball on the left should look closer than the blue one. Close each eye in turn and watch the gap between the thin posts and the back wall change.

![Red/cyan anaglyph from the SyPlay3D test scene with a near orange ball, three vertical posts, a green crosshair and a distant blue ball](docs/images/anaglyph.png)

This is a frame from the [synthetic test scene](shaders/scene.hlsl), rendered through the [same stereo shaders](shaders/relief.hlsl) as a game. The [output shader](shaders/pack.hlsl) takes red from the left view and green and blue from the right. **Test 3D · 10 s** lets you see it in motion.

## Display formats

| Output | Signal |
| --- | --- |
| HDMI frame packing | 1080p per eye at 24 Hz, or 720p per eye at 60 Hz with a 50 Hz fallback |
| Side by side / top and bottom | 1920 × 1080 combined at 24 Hz or 60 Hz with a 50 Hz fallback |
| Red/cyan anaglyph | Desktop window |
| LeiaSR · experimental | Compatible glasses-free display at native resolution, vendor software and eye tracking required |

The launcher offers existing modes. Selecting 60 Hz is explicit. Check the entire HDMI path, including any wireless link. Start with low stereo strength. Stop if viewing feels uncomfortable. The LeiaSR adapter ships in the same archive. Physical panel validation is still pending.

## War stories

### Prey put the crosshair where we weren’t looking

We started at the centre of the screen. Prey started at **57.5% of the height**. Six pictures agreed. At 1440p that is a 108-pixel disagreement about where the player is looking. Our favourite part of this bug is the length of the [fix](profiles/Prey.ini). One line. Later we gave AutoCalibrate the captures without the answer. It came back with 0.575.

### Night City bends the paperwork

Cyberpunk curves its interface like the glass of an old television. Near a corner, the difference reached about **45 pixels**. A yellow objective and its distance could part company on the way into stereo. We measured the bend, mapped the icon back to the original HUD coordinates and kept the number with it. [The shader](shaders/markers.hlsl) estimates depth from nearby surfaces. The game never tells us where the mission is.

### The Planet Crafter taught us to look up

We went hunting for a bad counter in the top-right corner and found a much larger problem. The depth map was upside down. Separating the HUD had worked on an intermediate texture, but the sky was still getting instructions meant for the ground. Now the [layer analyser](src/core/layer_analysis.cpp) compares scene edges with depth edges both ways up. It checks which orientation fits before stereo projection. The entire planet gets the benefit of a bug report about a few digits.

### Hogwarts had depth outdoors. The castle had other plans.

One indoor trace contained **25 command lists**. List 2 cleared depth. List 4 issued 64 draws. The resource transition came later. A detector looking for the entire story on one list could spend the term at Hogwarts without seeing a wall. The [tracker](src/addon/depth_order.h) follows actual submission order. The replay recovered the relationship between the lists, while the missing pixels still prevent a verdict on that room.

### StarRupture needed a laser to turn the 3D on

The player fired. The world gained depth. A few seconds later, flat again. One log showed **965 consecutive flat frames**. Two captures three seconds apart pointed to the same depth surface. The last writer had zero CPU-visible vertices in one and 126 in the other.

A direct draw with zero work and an indirect draw whose count lives on the GPU are very different things. Our old bookkeeping could invalidate a good copy and then decline to save its replacement. The [capture code](src/addon/addon_d3d12.cpp) now distinguishes the two and verifies the copy against a GPU marker. One later post-loading stretch delivered **8,850 stereo scenes and zero flat frames**. That is one measured stretch. We still keep the test.

### A projector, a wireless box and a very short victory lap

Windows offered 60 Hz. The projector accepted it. The Sony IFU-WH1 wireless link on the test setup heated up and dropped the picture. The driver had been asked a very precise question about a display mode. Nobody had interviewed the box in the middle. That rig stays at **1080p frame packing, 24 Hz**.

## What 0.2.0 watches while you play

A camera pan gives us two different clues. **HUD text stays on the glass. A reconstruction error can travel with the scenery.**

The [HUD detector](shaders/embedded_hud.hlsl) looks for stationary coloured strokes through three local background movements, checks their shape and tests the surrounding depth. [AutoCorrect](src/relief/autocorrect.cpp) can follow an anomaly with bidirectional NVIDIA Optical Flow even with interpolation off. It tests two repairs on uncovered pixels, checks the rendered result and backs out if the improvement disappears. Without compatible flow it evaluates fixed regions. [Technical notes and test recipes](docs/ARCHITECTURE.md)

| During play | Action |
| --- | --- |
| **Ctrl + Alt + 0** | Compare with the flat image |
| **Ctrl + Alt + H** | Compare the HUD with and without separation |
| **Ctrl + Alt + C** | Mark an incident and save a local diagnostic capture |
| **Ctrl + Alt + ↑ / ↓** | Adjust stereo strength |
| **Ctrl + Alt + ← / →** or **Ctrl + Alt + F** | Adjust convergence or toggle automatic convergence |
| **Ctrl + Alt + M** | Switch supported Cyberpunk objectives between scene and HUD |

A single camera cannot see behind a foreground object. Fine edges can still ghost, text can escape detection and menus can remain flat. If you find a good failure, [tell us how to reproduce it](CONTRIBUTING.md). Share a redacted text excerpt. Keep game captures, binaries and personal paths private.

[License](LICENSE) · [Third-party notices](docs/beta/NOTICES.txt) · Unofficial fan project, independent of the games’ developers and publishers.
