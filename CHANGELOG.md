# Release notes

## 0.7.0

**A second pair of eyes went over the code.** Fitting, for this project. They came back with six remarks. All six were right, and we found a seventh on the way.

### The Leap Motion

- **The same Leap from start to finish.** Before asking a Leap to restart, SyPlay3D now checks that it is the one it has just written to. It used to check the firmware version only, which is the same on every Leap we accept. Fine, until you own two.
- **Cut short means failed.** If the power or the program went away during a preparation, the next one could start without asking. It now waits for you. If your PC cannot keep that note, nothing is written to the Leap.
- **First in the queue.** Some evenings, Windows lets the program in front use the graphics card before everyone else. That is your game. A hungry one then kept SyPlay3D waiting for a whole picture at a time, and the glasses opened on the wrong eye several times a second. SyPlay3D now asks in a way Windows does listen to, takes what it needs and hands the card straight back. Every other 3D output gets its pairs sooner too.

### The game’s two eyes

- **Two left eyes.** Guns of Eschaton draws both views, then puts the second one down on top of the first. The left half got the right eye, and the right half kept whatever it had last been given. SyPlay3D now puts each view back in its half.
- **Half an interface per eye is not a whole one.** Without HDR, a game that finishes its picture on one of the graphics card’s queues and shows it from another kept half of its interface in each eye. Guns of Eschaton does. SyPlay3D now asks the card which picture is which, and each eye gets all of the interface.
- **Exact, HDR optional.** Exact draws each view at the size you see it, in a window with room to spare. Without HDR, the interface over that spare room had nothing behind it to be told apart from, so Exact stayed locked. In Direct3D 12, SyPlay3D now fills the gap with a second copy of the view. Nobody ever sees it, and it has never complained.
- **S.T.A.L.K.E.R. 2 speaks another dialect.** Its program is built with a different compiler from the others, so we looked straight at the code for two eyes and did not recognise it. We do now.
- **Exact opens at once.** For a program we recognise, there is no more qualifying round in Light. Until the interface has come off the picture, Exact simply costs as much as **Maximum**.
- **Exact comes back.** A menu or a loading picture painted across the whole window looked like a game that had stopped following. Exact was then given up until you restarted. So could a dark night, which is a lot to hold against a game set in Chornobyl. SyPlay3D now reads the size of each view where the game itself copies it, day or night, and a game that did wander off gets asked again.
- **A blurred menu is still a menu.** Unreal blurs the scene behind some menus by painting the picture and the interface in one go. SyPlay3D took that for a brand new picture and left the menu cut in two, half in each eye. It now comes out whole.
- **The window it was given.** A game can start at the size we ask, then read its own settings and go back to its old habits. SyPlay3D asks again, politely, through the game’s own function. After four refusals in a row it takes the hint. S.T.A.L.K.E.R. 2 had a craftier version: full screen, with a picture still of the right size. It looked perfect until you pressed Escape and clicked **Continue** somewhere next to **Continue**. SyPlay3D now watches the window as well as the picture.
- **Reflections in the wrong colour.** Unreal can also get Lumen’s reflections wrong in the right eye: green sparks on metal and wet ground. For S.T.A.L.K.E.R. 2 the launcher offers a second line for `Engine.ini`, in the same question as the depth blur. The sparks are gone there. Every other Unreal game has the switch under **Relief**.
- **A pond with a memory.** Unreal smooths what you see through water for the left eye alone, then hands the result to both. In S.T.A.L.K.E.R. 2, the pond in the right eye kept every reed that had ever passed in front of it. The launcher offers a third line for `Engine.ini`, in that same question.
- **A weapon you can look at.** With two real eyes, the gun in your hand sits closer to your nose than any gun should, and you saw two of them. SyPlay3D now draws what you hold, and only that, with its eyes closer together. The scene keeps all its depth. It takes two or three steps to work out what is yours. **Ctrl+Alt+W** changes how close. S.T.A.L.K.E.R. 2 hands nearly all its drawing over to the graphics card, gun included, and tells nobody else what is in it. SyPlay3D now looks there too. The gun itself is drawn by Nanite, from one list that both eyes share. So it is moved aside for one eye, then for the other, then put back before anybody notices.
- **Say something.** The keys that move the eyes, the weapon and the screen worked in complete silence. The value now shows at the top of the picture for a moment. If the weapon has not been recognised yet, it says that instead of nodding politely. Held down, **Ctrl+Alt+Up** stops at 100 %, the game’s own distance. Press again to go beyond, if you insist. **Ctrl+Alt+X** speaks up too. It gives each eye the other’s picture, it sits right next to the weapon’s key, and it is remembered next time. We lost an evening to it.
- **One sun for two eyes.** With **Async compute** on, S.T.A.L.K.E.R. 2 works out its sunlight once, for the left eye, and the right one stays in the shade. The gun cannot be put right either. The launcher tells you when it is on. Turn it off in the game’s graphics options.
- **No depth? None needed.** AutoCalibrate could show **No depth** over a game that was drawing both eyes perfectly well. The launcher could say **Depth interrupted** too. Both now keep quiet.
- **Exact in Full-SBS.** It was offered and then ignored, so your graphics card drew pixels nobody saw. Each eye now gets the size it is shown at.
- **2D is flat again.** With **Ctrl+Alt+0**, an interface you had moved closer or further away stayed there. It now joins the rest of the picture on the screen.
- **Resizing in Exact.** Changing the size of the window could leave each eye with the wrong crop. SyPlay3D asks the game again.

### Relief built from the depth

- **Night City is full of horizontal lines.** To make sure the depth still belongs to the picture, SyPlay3D slides it one notch in each direction and expects the fit to get worse. Blinds, shelves and neon tubes all run the same way, so sliding the depth along them changes nothing at all. The check could not decide, and after 1.8 seconds without an answer the relief went flat, then came back a second later with the screen starting over from scratch. In Cyberpunk 2077 that was every eight seconds or so, in the wrong street. A depth that still fits across the lines, and is not upside down, now keeps the relief it has already earned. Earning it still takes the whole check.
- **Eighty metres, at arm’s length.** Night City pins a marker on everything: a job, a shop, somewhere to eat. Each one gives its distance in metres, and SyPlay3D hung them all on one sheet in front of the scene, beside the map. The eye read 80 M on something it could have touched. Each marker now goes on what it covers: the far end of the street, the barrier, the head it points at. SyPlay3D knows no drawing and no colour. A small thing that slides across the picture when you turn is pinned on the world. The map and the quest text never slide, and stay on the sheet. A marker that sits exactly still for two seconds while the view changes goes back to it. So does one that reaches the border of the picture, or that stands on a shade of the interface, such as the shadow under a tutorial box: the sheet already carries what you see through that. For games that hand over their interface on its own, as Cyberpunk 2077 does. **Ctrl+Alt+M** puts everything back on one sheet.
- **Every depth the game draws.** A hologram hangs in the air and, as far as the depth is concerned, is not there. It takes the distance of whatever stands behind it. We met one in Night City spread over a palm tree, a motorway and the sky. Some games keep such things in a second depth of their own. In relief, **Ctrl+Alt+C** now also keeps two seconds of every depth the game draws, the one in use and the others, in a folder beside the capture. It cures nothing yet. It tells us where to look.

### The launcher

- **Which 3D, exactly?** Every prepared game used to say **3D** on its cover, which was true and not much help. **Native 3D** is the game’s own two eyes, seen working on your PC. **3D** is built from the depth. **3D to try** is ready and waiting for you.
- **Updates, where you choose.** A cover says **Update** when the game’s two eyes need the new capture add-on. An amber dot means one is waiting, and the game plays without it.
- **One line to read.** Whether the game is ready now stands out. Where it comes from has learned to speak more softly.
- **Bright pictures.** On a pale cover picture, the language button all but vanished. Every word in the window is now measured against the worst that can sit behind it, and has to win by seven to one.
- **Relief strength** is what the panel on the right sets, so that is what it is called. The **Relief** page decides how the relief is made.

### The diary

- **It had a lot to say.** The engine writes every depth measurement in `engine.log`, and nothing ever told it to stop. Ours had reached 503 MB after ten hours of play. It now keeps to 64 MB, even in the middle of a long session, and forgets the oldest lines first. The one you already have is cut down the next time you play.

### Install or upgrade

1. Extract the whole **SyPlay3D-0.7.0-win64.zip** into a fresh folder and open **SyPlay3D.exe**. Keep the **runtime** folder beside it. Recreate shortcuts if you moved the launcher.
2. **Already have games prepared?** The capture add-on is new. Close the game and choose **Setup → Update capture add-on**. The game’s two eyes insist on it. Playing from the depth does not, but the cure for Night City’s lines is in the new one.
3. **New here?** Use Windows 10 or 11 x64, .NET Framework 4.8 and a single-player Direct3D 11 or 12 x64 game without anti-cheat. Press **Test 3D · 10 s**: the orange ball should be nearer than the blue one. Then close the game and choose **Prepare game for 3D**.

### What we could check here

Our test programs have tried every correction but **Depth interrupted**, which we have only reread. The two left eyes are cured in Guns of Eschaton itself. Its interface now comes off whole there too, by the engine’s own log. Exact without HDR works there as well, by the same log. In S.T.A.L.K.E.R. 2 itself the hands come together. The cure for the gun, the blurred menu and Exact at night have only met a program of ours that does as the game does. That **Async compute** takes the sunlight away, we read in the game’s own program. If yours says otherwise, tell us. In S.T.A.L.K.E.R. 2 the second line clears the right eye, and Exact held for the whole of our last session. Its return after a loading screen has only been tried in our test programs. If a game will not have Exact, SyPlay3D gives the views their full size back and the engine log says why. Night City’s lines were replayed from the engine’s log of our own session, measurement by measurement: the relief stays where it had gone flat fifteen times. Played since, the relief held for close to four minutes in a row, by the engine’s log. The markers were laid on pictures kept from our own evening in Night City: chevrons over heads across the street, a parcel, a quest eighty metres off. On the one we measured, those clear of the tutorial’s shadow sit within a pixel of the scene behind them, and the map stays put. One picture cannot turn its head, so we went back and turned ours: played since in Night City, the markers sit where they should. The finer rules, such as the two seconds that send a still marker back to the sheet, have only met pictures we moved ourselves. Keeping every depth was tried on a test program that draws two. What Cyberpunk’s second one holds, nobody has looked at yet. No real game has shown the others yet, and the two about the Leap have not met a real one. If yours refuses to be prepared, it stays on its maker’s firmware. Send us `leap\<id>\report.txt` from the captures folder.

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
