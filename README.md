# SyPlay 3D

**Play Cyberpunk 2077 in stereoscopic 3D on a compatible projector or TV.** SyPlay 3D uses the game's image and depth buffer to reconstruct a view for each eye. Try a ten-second test scene before installing anything in the game.

[Quick start](#quick-start) · [Display formats](#display-formats) · [Build from source](docs/BUILDING.md) · [How it works](docs/ARCHITECTURE.md) · [Release notes](CHANGELOG.md)

![SyPlay 3D launcher with Cyberpunk 2077 selected, a secondary display at 24 Hz, and a stereo depth slider](docs/images/launcher.png)

## Quick start

1. Open **Releases** on this repository. Download `SyPlay3D-0.1.0-beta.1-win64.zip` from the release assets. GitHub's automatic source archives require a [local build](docs/BUILDING.md).
2. Extract the entire folder and open **SyPlay3D.exe**. The first launch uses English. Select **French** to switch languages.
3. For a projector or TV, extend your Windows desktop and keep your usual monitor as the primary display. Choose the destination and select **Test 3D · 10 s**. The test works without Cyberpunk or ReShade.
4. Close the game. If detection fails, use **Locate game** and select `Cyberpunk 2077\bin\x64\Cyberpunk2077.exe`. If SyPlay already detects its capture add-on, skip to step 6.
5. Install [ReShade 6.8.0 x64 with full add-on support](https://reshade.me/) separately for DirectX 12. No effect packs are required. Select **Refresh**, then **Install** in SyPlay. If you already use another injector or ReShade build, check [compatibility](#compatibility) before changing files.
6. Disable frame generation in the game and select **Play in 3D**. REDlauncher may ask you to press Play. Use **Create desktop shortcut** to start future sessions with your saved settings.

Quitting the game stops the renderer and restores the previous display mode. **Stop 3D** leaves the game running. See the [player guide](docs/beta/README.txt) for recovery, diagnostics and removal.

## Display formats

| Output | Signal | Player setup |
| --- | --- | --- |
| HDMI frame packing | 1080p per eye at 24 Hz or 720p per eye at 50 Hz | Compatible projector or TV with the corresponding Windows mode |
| Side by side | 1920 × 1080 at 24 or 50 Hz | Select side by side on the display |
| Top and bottom | 1920 × 1080 at 24 or 50 Hz | Select top and bottom on the display |
| Anaglyph | Desktop window | Red/cyan glasses |

The launcher lists existing driver modes on secondary displays. Check your display's own 3D support. If viewing feels uncomfortable, stop and lower the stereo depth before trying again.

## What changes in the game?

- The screen plane follows the scene as you move from a narrow corridor to an open road.
- The renderer separates the HUD from the scene. The crosshair and supported yellow objectives can follow the depth of nearby scenery while subtitles remain flat.
- The launcher saves the display, format, language, stereo strength and objective placement. Keyboard adjustments apply to the current session.

| Shortcut during play | Effect |
| --- | --- |
| Ctrl + Alt + 0 | Compare with the flat image |
| Ctrl + Alt + M | Switch objective placement between the scene and the HUD |
| Ctrl + Alt + ↑ / ↓ | Increase or decrease stereo strength |
| Ctrl + Alt + ← / → | Adjust convergence |
| Ctrl + Alt + F | Toggle automatic convergence |
| Ctrl + Alt + Page Up / Page Down | Move the HUD closer or farther away |

## Compatibility

- **Windows 10 or 11 x64**, .NET Framework 4.8 and your own PC copy of Cyberpunk 2077. The beta is unsigned.
- **Steam** is the primary target. GOG and Epic detection are experimental. The [Prey profile](profiles/Prey.ini) is available to developers through the command-line tools.
- **ReShade** is a separate dependency. This beta checks the tested full add-on build by hash. Keep existing mod files intact if a conflict is reported. Use SyPlay only with supported single-player games without anti-cheat.
- **Reconstruction limits** include imperfect edges where one eye sees behind an object, occasional text echoes and flat menus. The renderer estimates visible depth from one game view. It does not provide positional VR tracking.

## Help improve the beta

Use **Export diagnostics** to save a local text report. Review it before sharing. Include the display model, signal, game version, store and steps to reproduce the issue. [Testing and reporting guide](CONTRIBUTING.md)

SyPlay 3D is an unofficial fan project. CD PROJEKT RED has not endorsed or approved it. No game files or ReShade binaries are included. See [third-party notices](docs/beta/NOTICES.txt).
