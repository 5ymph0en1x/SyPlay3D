# Release notes

## 0.2.0

**Give your Steam library a second eye.** The first beta opened on Cyberpunk 2077. This one opens on the games you have installed. You can try the display test before touching a single game file, then let SyPlay3D learn as you play.

### The case of the accidental 3D switch

In StarRupture, firing a laser would switch the world into stereo. A few seconds later everything went flat. Two captures showed the same depth surface. What changed was how the game submitted its draws. The CPU could see zero vertices while the GPU still had work to do.

The Direct3D 12 capture add-on now follows submitted command lists, distinguishes indirect draws from empty draws and checks the depth copy with a GPU marker. One trace had **965 consecutive flat frames**. A later run held stereo for **8,850 scenes** after loading. We kept the regression test.

### What changes when you play

- **Find a game.** Search installed Steam games by title or AppID, or add another Steam library. **Prey (2017)** and **Cyberpunk 2077** carry the author-verified **Official** badge. Other titles are experiments until tested.
- **Prepare it offline.** The launcher checks for conflicts and records the files it installs. Managed setups can switch between Standard (ReShade 6.8.0), Compatibility and Capture only (both 6.9.0). SyPlay3D remembers a mode after at least 60 original frames with depth over at least five seconds.
- **Start moving.** Stereo can begin on the first usable scene. AutoCalibrate looks for 16 distinct views, shows progress and saves a **Local** profile. Use the badge to retrain.
- **Watch the edges.** Direct3D 11 can pick up a clean scene before the HUD is drawn. The visual detector also looks for text that stays put while the scenery moves. AutoCorrect tests repairs and rolls them back if the improvement disappears. It can track moving defects with NVIDIA Optical Flow even with interpolation off.
- **Choose your display.** One download covers HDMI frame packing, side by side, top and bottom, red/cyan glasses and experimental LeiaSR. Selecting 60 Hz is optional. The 1080p frame-packing mode remains at 24 Hz.

### Install or upgrade

1. Use Windows 10 or 11 x64, .NET Framework 4.8 and Steam. Pick a single-player Direct3D 11 or 12 x64 game without anti-cheat. Turn off in-game frame generation.
2. Download `SyPlay3D-0.2.0-win64.zip` from **Assets** and verify its SHA-256. The build is unsigned. Extract the entire folder to a permanent location and open **SyPlay3D.exe**.
3. Run **Test 3D · 10 s**. The orange ball should appear closer than the blue one. With the game closed, choose **Prepare game for 3D** or **Update capture add-on** when offered, then **Play in 3D**. Existing local settings and installation receipts are recognised. Recreate shortcuts if you move the launcher.

### Known limits

**Resident Evil Requiem** crashed at startup on the tested build, even in Capture only. For an existing managed installation, use **Manage → Startup diagnostics → Pause ReShade and SyPlay3D** if available, then launch from Steam. **Hogwarts Legacy** still needs an indoor depth retest. **LeiaSR** awaits validation on a physical panel.

Some menus stay flat and fine edges can still ghost. **Ctrl + Alt + 0** compares the flat image. **Ctrl + Alt + C** saves a local diagnostic. If you report a problem, include the scene, display mode and steps to reproduce it. Keep captures and personal paths private.

## 0.1.0-beta.1

The first Windows beta targets **Cyberpunk 2077 on Steam** with a secondary 3D display. Use the ten-second test scene to check your setup before installing the capture add-on.

### What's included

- A Windows launcher with English as the default language and an optional French translation.
- A desktop shortcut that starts the renderer and launches the game with the saved profile.
- HDMI frame packing, side-by-side, top-and-bottom and red/cyan anaglyph outputs.
- Automatic convergence, independent HUD placement and scene-aware tracking for supported yellow objectives.
- Local diagnostics and selective removal of the SyPlay capture add-on.

### Before installing

Download `SyPlay3D-0.1.0-beta.1-win64.zip` and its matching `.sha256` file from the release assets. Extract the entire folder and open `SyPlay3D.exe`. The binaries are unsigned. The game and [ReShade 6.8.0 x64 with full add-on support](https://reshade.me/) are separate requirements for gameplay.

If you have an older SyPlay installation, use its own removal tool before switching versions. Keep any existing third-party files intact. [Read the setup guide](docs/beta/README.txt).

### Known limits

GOG and Epic support is experimental. REDlauncher may require an extra click. Disable frame generation. Some menus stay flat, and the reconstructed scene can show text echoes or edge artifacts. Display support depends on the modes available to Windows and the connected hardware.

This is an unofficial fan project. CD PROJEKT RED has not endorsed or approved it.
