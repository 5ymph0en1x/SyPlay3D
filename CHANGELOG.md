# Release notes

## 0.3.0

**Walk through the door. The relief comes with you.** 0.2.0 could open stereo in many games. This version keeps it there, steadier, and remembers what it learned.

### What changes when you play

- **Relief that lasts.** In Direct3D 12, doorways, dark corridors, quick turns and bare walls no longer send the picture back to flat as long as one movement of the eye explains what changed. Games that draw their depth into another texture almost every picture are followed too. When depth returns, relief returns with it.
- **Textures and contours that stand still.** Grids, bars and wires stop flickering between near and far. In a moving picture, the edge of the relief follows the edge drawn by the colours.
- **An interface kept in one piece.** What keeps its colour while the scene behind it comes closer is the interface. Gauges, icons, key hints and counters no longer need to look like thin text to be protected.
- **A memory for each game.** With AutoCalibrate ticked, SyPlay3D keeps a map of the interface and a note of where the depth was found, per game and picture size. Both are checked again on every picture. **Retrain** forgets them. No image is saved.
- **Games from anywhere.** Use **Add folder** for games outside Steam. Two games with the same EXE name learn separately.
- **A projector that finds its way back.** SyPlay3D recognises your display after Windows gives it a new name, and keeps its format.
- **Plain explanations.** The launcher says why a picture stays flat and warns about in-game frame generation. AutoBudget lightens edge filtering when the GPU is short of time.

### Install or upgrade

1. Use Windows 10 or 11 x64 with .NET Framework 4.8 and a single-player Direct3D 11 or 12 x64 game without anti-cheat.
2. Download `SyPlay3D-0.3.0-win64.zip` from **Assets** and verify its SHA-256. The build is unsigned. Extract the entire folder and open **SyPlay3D.exe**.
3. Press **Test 3D · 10 s**. The orange ball should appear closer than the blue one.
4. New game: close it and choose **Prepare game for 3D**. Already prepared: choose **Manage → Update capture add-on**. Your settings, profiles and ReShade mode are kept.
5. Turn off frame generation in the game and press **Play in 3D**. Recreate desktop shortcuts if you moved the launcher.

### What was tested

Stereo was played in Hellraiser: Revival, StarRupture and Valor Mortis. Learning and saving the interface were confirmed in Valor Mortis. Starting again from that memory was checked with the real renderer on a test game.

### Known limits

Interface elements that let a lot of the scene show through can escape detection. Wires thinner than half a pixel may still shimmer while moving. Menus and films can stay flat. **Resident Evil Requiem** crashed at startup on the tested build, **Hogwarts Legacy** still needs an indoor retest and **LeiaSR** awaits validation on a physical panel.

**Ctrl + Alt + 0** compares with the flat image. **Ctrl + Alt + C** saves a local diagnostic that can contain the game picture. Keep it private.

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
