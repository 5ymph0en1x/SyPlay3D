# Release notes

## 0.6.0

**Some games have had a second eye all along. We started asking.** SyPlay3D takes one picture and its depth, and builds two views. Most games still work that way. A good many Unreal Engine 5 games can draw a real view for each eye, provided somebody asks before they start.

### When the game draws both eyes

Experimental. On our own screen it looks very good indeed.

- **Nothing to guess.** Behind a near object there is no gap to fill. The second camera simply saw what was there. Open **Relief**, choose **The game’s two eyes** and press **Play in 3D**. The launcher reads the game’s program without starting it and tells you whether it can.
- **Who can.** Valor Mortis, Hellraiser: Revival, StarRupture, The Mound, Cronos, Guns of Eschaton, Directive 8020 and the Black Myth: Wukong benchmark carry the code. We have seen both views in the first three. We have read the other five, which is a different sport.
- **How sharp.** **Light** gives each eye half the width of the usual picture. **Exact** asks for one drawn pixel per pixel shown. It unlocks once SyPlay3D has seen the interface come off by itself, which in Unreal means HDR on. **Maximum** draws the largest picture it can and sends the bill to your graphics card.
- **One interface, two eyes.** The game draws its interface once, across both views. Left alone, one eye gets the health bar and the other gets the mission. In Direct3D 12, SyPlay3D takes the interface off and gives each eye all of it. StarRupture won’t let go of its own yet.
- **It tells you what went wrong.** An upscaler can wipe the scenery from one eye. The other eye fills in and SyPlay3D says what to turn off. Title screens and films stay whole and flat.
- **Neon in the right eye.** Unreal can draw a game’s depth blur wrong in its second view. The launcher offers to add one line to the game’s `Engine.ini`, asks once and takes the line back when you return to **Depth**.

### When the game draws one

- **Fewer trips back to flat.** If depth goes missing for a moment, SyPlay3D follows the surfaces it last measured, for 180 ms at most. The strength you chose stays the strength you see. After that, flat. We still prefer flat to wrong.
- **Edges that hold on.** Dark dashes used to come loose from branches, blades and rooftops, mostly at dusk in HDR or with upscaling on. They now stay with whatever they were part of.
- **A quest is not a road sign.** Both are text. Turn the camera and only one of them stays put. SyPlay3D now checks. The reading happens on your PC and no words are kept. **Ctrl+Alt+O** compares.

### A new window

- **Covers.** Your games are a grid of covers with four pages under it: **Library**, **Relief**, **Screen** and **Setup**. **Play in 3D** no longer moves around. **Manage** has retired.
- **Where covers come from.** Steam’s own files on your PC. **Find them on Steam** sends the titles of the games without one, when you press it and at no other time.
- **From the sofa.** Keyboard and controller both work the window. The controller has only been tested against a program pretending to be a controller. If you own a real one, you outrank it.
- **ReShade 6.9.1** now runs **Compatibility** and **Capture only**. Standard stays on 6.8.0. A game prepared with 6.9.0 carries on until you choose **Setup → Update ReShade**.

### The Leap Motion gets ready by itself

0.4.0 asked for a prepared Leap Motion and left the preparing to you. **Prepare Leap Motion…** now does it in about ten seconds. Read the warning first. It is short and it means what it says. Unplug the Leap and it goes back to watching hands. Plug it in and SyPlay3D prepares it again.

Only the 2013 controller with firmware 1.7.0 is accepted, and we proved this on a single one. `SHUTTER.md` has the details and the risk.

### Install or upgrade

1. Use Windows 10 or 11 x64, .NET Framework 4.8 and a single-player Direct3D 11 or 12 x64 game without anti-cheat.
2. Extract the whole **SyPlay3D-0.6.0-win64.zip** into a fresh folder and open **SyPlay3D.exe**. Keep the **runtime** folder beside it.
3. Press **Test 3D · 10 s**. The orange ball should be nearer than the blue one.
4. A game prepared with 0.4.0 can play from its depth straight away. **The capture add-on has changed**, so close the game and choose **Setup → Update capture add-on** for everything else. The game’s two eyes insist on it. ReShade, its mode and your profiles stay in place.
5. For a new game, close it and choose **Prepare game for 3D**. Recreate shortcuts if you moved the launcher.
6. Turn off frame generation in the game. For the game’s two eyes, turn off DLSS, FSR and XeSS as well.

### What we could check here

Valor Mortis has been played in two eyes at every sharpness, including 2560 × 1440 per eye in **Exact**. Hellraiser shows both views with its interface whole once its upscaler is off. The depth blur line has been tried in Valor Mortis only, and a game may put its own value on top.

Headsets, XR glasses and LeiaSR panels still need eyes other than ours. If you have some, tell us what you plugged in and which ball won.

Thanks to [Open3DOLED](https://github.com/open3doled/open-3d-oled) for working out which order opens which eye, and to [leap-fw](https://github.com/sachmata/leap-fw) and [fx3lafw](https://github.com/zeldin/fx3lafw) for the way into the Leap.

## 0.4.0

**Two eyes, a little more room.** The Sony projector is still here. It now has to share the glasses.

### Where to put the second picture

- **Full-SBS.** A 1920 × 1080 desktop signal used to leave each eye 960 columns. For the small print in a cockpit, we would rather have all 1920. Choose **Desktop window → Full-SBS · Borderless window** to capture the 3840 × 1080 window. If your streaming app takes the whole screen, try **Fit desktop**. Both leave the desktop mode alone.
- **XR glasses.** Extend the desktop, put the glasses in 3D mode and select their existing 3840 × 1080 mode at 60 Hz. SyPlay3D asks Windows for the previous mode back on exit. Half-SBS and HDMI frame packing work as before.
- **Katanga.** Choose **Desktop window → Katanga · VRScreenCap**. Seeing one eye in the preview is a good sign. Both eyes, with the HUD, are in a shared texture at the game’s resolution per eye. Start VRScreenCap on the same GPU.
- **Shutter Glasses.** Hold **Ctrl** while clicking **3D format**. Choose **Shutter Glasses · Leap Motion** and press **Play in 3D**. You need compatible infrared glasses, a prepared Leap and a fast primary display at fixed refresh. The emitter image and preparation tools are separate. **Calibrate glasses** opens an optional flashing card. **Advanced…** lets you try 48 and 60 beats a second without knowing which is which.
- **LeiaSR.** Try **Reduce ghosting** on a bright subtitle over a dark scene. Compare with **Ctrl+Alt+G**. The setting is off by default and remembered per game. **Adjust** offers image controls and, where available, the display’s own correction.

Shutter output can carry HDR10 and scRGB through both eyes and the HUD. With Windows HDR on, **SDR boost** can give back some of the light lost while the glasses are shut. Full-SBS, Katanga and LeiaSR use SDR.

### One launcher, a shorter menu

Open the game list and click **×** beside the title you want to hide. The other games in that folder stay where they were. **Manage → Hidden games** brings a game back with its settings. **Manage → Remove folder** stops scanning a folder you added.

### Install or upgrade

1. Use Windows 10 or 11 x64, .NET Framework 4.8 and a single-player Direct3D 11 or 12 x64 game without anti-cheat.
2. Extract the whole **SyPlay3D-0.4.0-win64.zip** into a fresh folder. Open **SyPlay3D.exe**. The advanced glasses controls live in it too. Keep the **runtime** folder beside it.
3. Press **Test 3D · 10 s**. The orange ball should be nearer than the blue one. **Ctrl+Alt+End** stops the new outputs and LeiaSR.
4. A game prepared with 0.3.0 can play straight away. For a new game, close it and choose **Prepare game for 3D**. Only update the capture add-on if offered. Recreate shortcuts if you moved the launcher.
5. Turn off frame generation in the game and press **Play in 3D**.

### What we could check here

We checked the two eyes and their order on the GPU and in software. A second process opened the Katanga texture. The LeiaSR tests used a simulated weaver. We still need eyes behind the actual headsets, XR glasses and glasses-free panels. If you have one, tell us the model, resolution, refresh rate and what you used to view the pair.

Thanks to [oneup03](https://github.com/oneup03/3D-Skills) for pointing us to Katanga and for the notes on LeiaSR and crosstalk.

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
