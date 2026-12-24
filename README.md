# SyPlay3D

![Illustration of a projector casting a midnight skyline, with an orange sphere floating into the room and a blue one in the distance](docs/images/syplay3d-cinema.png)

**Give your game a second eye.** SyPlay3D uses the depth your game already renders to build a view for each eye. If the game can draw the second eye itself, SyPlay3D lets it. Play on a 3D projector, a TV, a compatible glasses-free display or a virtual screen in your headset. Got red/cyan glasses? [Try a real frame right here](#try-it-in-3d).

[Releases](https://github.com/5ymph0en1x/SyPlay3D/releases) · [Quick start](#quick-start) · [How it works, in pictures](#how-it-works-in-pictures) · [Game support](#what-can-i-play) · [War stories](#war-stories) · [Under the hood](docs/ARCHITECTURE.md) · [Build](docs/BUILDING.md) · [Release notes](CHANGELOG.md)

> **New in 0.7.0.** In Night City, a marker that says 80 M no longer hangs at arm’s length: each one [sits on what it covers](#night-city-bends-the-paperwork). Games that [draw both eyes themselves](#some-games-can-draw-both) got most of the attention: S.T.A.L.K.E.R. 2 joins them, the gun in your hand is one gun again, and Exact no longer insists on HDR. A hungry game no longer makes the glasses open on the wrong eye. [Release notes](CHANGELOG.md)

## Why this exists

There’s a Sony VPL-HW55ES in the room. It still throws a gorgeous 3D picture. The awkward part is convincing a modern PC game to send it two views.

A game already spends a fair amount of GPU time working out which things are in front of which other things. SyPlay3D borrows that answer. A ReShade add-on captures the colour frame and its **depth buffer**. A separate renderer shifts visible surfaces by different amounts for each eye, estimates the newly exposed slivers of background, then puts the interface back.

Lately we have also learned to ask. Some engines still know how to draw a second view. In that case the best thing SyPlay3D can do is hold the door open and look after the subtitles.

Try walking through a doorway. The frame should pass close by, the corridor should open up behind it, and the subtitle should remain one perfectly boring subtitle. We have developed a considerable appreciation for boring subtitles.

### The rules we build by

- **One awkward game should teach the next one something.** Put the strange case on a repeatable test bench. Keep a measurement in a profile when it really belongs to that game.
- **A flat frame beats a wrong pair.** When depth no longer matches the picture, stop guessing. A moving camera makes yesterday’s excellent depth buffer a particularly bad idea.
- **It’s your installation.** Show the files before setup, respect existing mods, keep a receipt and check hashes before removal. Learning and diagnostics stay on the PC.
- **The picture has the last word.** A setting, a log or a game may claim there are two views. We look.

## Quick start

**Windows 10 or 11 x64 · .NET Framework 4.8 · single-player Direct3D 11 or 12 x64 games without anti-cheat.**

1. **Unzip and test.** Download the Windows x64 ZIP from [Releases](https://github.com/5ymph0en1x/SyPlay3D/releases), extract the whole folder and open **SyPlay3D.exe**. Pick your display and press **Test 3D · 10 s**. No game file is touched.
2. **Prepare your game once.** Steam games appear by themselves. Use **Add a folder** for the others. With the game closed, choose **Prepare game for 3D** and check the path.
3. **Play in 3D.** Turn off frame generation in the game, press **Play in 3D** and walk around. SyPlay3D finds the depth, sets the convergence and learns the interface while you play.

That is all. There is no shader to pick, no depth buffer to hunt for and no slider you have to understand first.

![SyPlay3D with Cyberpunk 2077 chosen in a grid of game covers, ready to play in 3D](docs/images/launcher.png)

<details>
<summary><b>Good to know before the first game</b></summary>

- **The display.** For a projector or TV, extend the desktop and leave your monitor primary.
- **The download.** The build is unsigned. Compare its SHA-256 with the checksum next to it. GitHub’s source archives need a [local build](docs/BUILDING.md).
- **The setup.** It works offline, includes both tested ReShade builds and can reuse a compatible installation. The launcher goes online for two things, and only when you press their button. **Check**, beside the ReShade mode, reads the list of ReShade versions on GitHub and downloads nothing. **Find them on Steam** sends the titles of the games without a cover, and downloads their pictures. The launcher can detect some protected games. It cannot certify every one. Stop if a conflict is reported.
- **Updating.** From 0.6.0, your games need nothing. A game prepared with 0.3.0 or 0.4.0 can go straight to **Play in 3D** and use its depth. An amber dot on **Setup** means the capture add-on has an update. Close the game and choose **Setup → Update capture add-on** to get the rest. The game’s two eyes need it. ReShade, its mode and your learned profile stay in place.
- **Outside Steam.** SyPlay3D launches the selected EXE directly. If a game has several, check **Setup → Game executable**. Some games still need their store client.
- **[Tidying the library](docs/images/library.png).** Click **×** on a cover to hide the game. Its files and its settings stay put. **Folders and hidden games** brings it back. To stop scanning a whole folder you added, use **Remove** on the same page.
- **Covers.** They come from Steam’s files on your PC. Right-click a cover to choose your own picture. The sign on a cover says which 3D the game is ready for. **Native 3D**: its own two eyes, seen on this PC. **3D**: built from its depth. **3D to try**: prepared, not seen yet. **Update**: the capture add-on comes first. An amber dot: a newer one is waiting, and the game plays without it.
- **Keyboard and controller.** **Enter** plays, **Escape** goes back to the library, **Ctrl + F** searches and **F5** looks for games again. On a controller, **A** chooses, **B** goes back, **LB** and **RB** change the page and **Start** plays. We have yet to try a real one.
- **Badges.** **Verified profile** means the SyPlay3D author checked it. **Learned on this PC** comes from AutoCalibrate. **Tested on this PC** means both of the game’s eyes were seen here. A listing alone says nothing about compatibility.
- **Frame generation warning.** A saved option can be dormant and a repeated frame can have another cause. If depth drops, switch frame generation off in the game and retry the same scene. Upscaling can stay on when the relief comes from depth. SyPlay3D leaves the game’s configuration alone, with [two exceptions](#some-games-can-draw-both) that it shows you and asks about first.

</details>

[Player guide](docs/beta/README.txt) · [Report a problem](CONTRIBUTING.md)

## How it works, in pictures

Stereo 3D has a reputation for being complicated. Most of it fits in five drawings.

### One picture becomes two

![Diagram. The game gives a picture and its depth. SyPlay3D builds a left and a right view, lays the interface back on top and sends both to the display](docs/images/how-it-works.svg)

Your eyes sit a few centimetres apart, so each sees near things in a slightly different place. The game already knows how far away everything is. SyPlay3D uses that depth to move each surface by the right amount for each eye. **The game draws its picture once**, as usual.

### Some games can draw both

![Diagram. The game draws a left and a right view in one picture, with one interface laid across the two. SyPlay3D takes the interface off, gives each eye its own whole view and lays the whole interface over both](docs/images/two-real-views.svg)

Many Unreal Engine 5 games can draw a real view for each eye when they are started the right way. There is no depth to find and no hidden background to estimate. The second camera saw it. This route is experimental and for Unreal games only. On our own screen it looks very good indeed.

1. In the game, turn off frame generation, **DLSS**, **FSR** and **XeSS**. An upscaler that only knows one eye can empty the other.
2. In SyPlay3D open [**Relief**](docs/images/relief.png). The launcher reads the game’s program without starting it and says whether it can draw both eyes. Choose **The game’s two eyes**, or **Automatic** to use them wherever they are known to exist.
3. Start in **Light**. **Exact** asks for views of exactly the size of your screen’s eye, once SyPlay3D has taken the interface off the picture. In Direct3D 12 that works with or without HDR. Until then it costs as much as **Maximum**, which draws the largest picture and lets your graphics card know about it. If the launcher does not recognise the game’s program, Exact opens after a first game.

The interface is the awkward part. The game draws it once, across both views, so one eye would get the health bar and the other the mission. In Direct3D 12, SyPlay3D takes it off and lays all of it over each eye. If it cannot, the engine log says why.

SyPlay3D may ask to add a line to the game’s own files. One is `Game.ini`, for a window larger than the screen. The other is `Engine.ini`, to turn off what Unreal can get wrong in the right eye: a [depth blur that goes neon](#the-right-eye-that-went-neon), reflections that do, or water that remembers everything it has seen. It shows you the file and what goes in, and asks once. **Remove 3D** puts everything back, and **Depth** is one click away if you preferred the old way.

### Strength and convergence are two different things

![Diagram seen from above. One ball floats in front of the screen, another sits behind it. Strength stretches the distance between them, convergence moves both together](docs/images/strength-and-convergence.svg)

- **Stereo strength** decides how deep the world is. More is not better. Start low and raise it until it feels natural.
- **Convergence** decides which distance sits exactly on the screen. Nearer things come into the room, the rest goes behind the glass. SyPlay3D follows the scene for you. Use **Ctrl + Alt + ← / →** if you prefer to steer.

### It knows your interface from the world

![Diagram. A gauge keeps its colour while the scene behind it comes closer. SyPlay3D concludes that it belongs to the interface and remembers its place](docs/images/learning-the-interface.svg)

A health bar cut in two by a passing wall is the fastest way to ruin 3D. So SyPlay3D watches what an eye would watch. When the scene behind something comes closer and that thing keeps its colour, it is the interface. Text, gauges and icons are then kept in one piece. A sign on a wall is text too, so it has to stay still while you turn before it counts. Elements that let a lot of the scene show through can still escape.

**What is learned stays learned.** With **AutoCalibrate** on, each game keeps a map of its interface and a note of where its depth was found. The next session starts from them, and every picture still has to confirm them. **Retrain** forgets them. It all stays on your PC, and no image is saved.

### Sometimes flat is the right answer

![Diagram. Depth contours that fit the picture give 3D. Shifted, upside-down or missing depth leaves the picture flat](docs/images/why-flat.svg)

A game holds many depth buffers: shadows, mirrors, yesterday’s camera. SyPlay3D compares their contours with the picture and only trusts the one that fits. A menu, a film or a loading screen often has none. If you see **No depth**, walk into a real scene first. Nothing needs to be retrained.

### What people often get wrong

| You may have heard | What actually happens |
| --- | --- |
| “The game must support 3D.” | It only has to give a usable depth buffer. Many Direct3D 11 and 12 games do. |
| “3D means things flying at my face.” | Most of the pleasure is behind the glass. Your screen becomes a window. |
| “Both views are drawn by the game.” | Usually the game draws one and SyPlay3D builds the pair. [Some Unreal games](#some-games-can-draw-both) now draw both. This row used to be shorter. |
| “I need to learn the settings.” | Walk around. AutoCalibrate looks for 16 different views. Staring at one wall counts as one. |
| “Flat means it is broken.” | A flat picture beats a wrong pair. Depth comes back when it can be trusted. |
| “Frame generation helps.” | Invented pictures have no depth of their own. Turn it off in the game. Upscaling is fine with depth and trouble with two eyes. |

## What can I play?

| Game | What we know |
| --- | --- |
| [Prey (2017)](profiles/Prey.ini) | **Verified profile** · D3D11. Measured crosshair position. |
| [Cyberpunk 2077](profiles/Cyberpunk2077.ini) | **Verified profile** · D3D12. Dynamic convergence, curved HUD, objective markers and HDR-to-SDR settings. |
| The Planet Crafter | Tested locally. The capture add-on can find a clean scene on an intermediate texture. |
| Valor Mortis | **Two real eyes.** Played at every sharpness, up to 2560 × 2880 per eye. Turn off its depth blur when the launcher offers. |
| Clive Barker’s Hellraiser: Revival | **Two real eyes** with its upscaler off, interface included. From depth, it remains our toughest teacher for doorways and dark corridors. |
| S.T.A.L.K.E.R. 2 | **Two real eyes**, interface included. Say yes when the launcher offers its lines for `Engine.ini`, or the right eye sees green sparks on metal and old pictures piling up on water. Turn off **Async compute** in the game’s graphics options, or the right eye loses the sunlight. |
| StarRupture | **Two real eyes**, but the interface stays in the picture, half on each side. From depth it is whole. |
| Dying Light: The Beast | Played in stereo with HDR on. It made us look twice at every rock, leaf and quest marker. |
| Hogwarts Legacy | Outdoor stereo observed. Some interiors lost depth. A command-list replay explains one case. A full in-game retest is still needed. |
| Resident Evil Requiem | **Startup crash on the tested build**, including Capture only. If available, use **Setup → Startup diagnostics → Pause ReShade and SyPlay3D**, then launch from Steam. |

Unverified games may work, render flat or fail to start. The three per-game modes are **Standard** (ReShade 6.8.0), **Compatibility** (6.9.1) and **Capture only** (6.9.1, effects runtime disabled). SyPlay3D remembers a mode after at least 60 original frames with depth over at least five seconds. A splash screen has yet to earn a passing grade.

**Read, not played.** The Mound, Cronos, Guns of Eschaton, Directive 8020 and the Black Myth: Wukong benchmark carry the code for two eyes. Whether they put on a good show with it is a question for whoever owns them. [Tell us](CONTRIBUTING.md).

### When a game stays flat

A menu can be perfectly flat. Walk into a detailed scene. If it stays flat, the launcher explains whether it found no usable scene, cannot safely copy depth, is still checking a candidate or saw the image and depth disagree. Wait for alignment before retraining. A new profile cannot create missing depth.

**Capture limits.** A game that keeps its only scene depth in a compute-written texture without a usable depth-stencil view is outside the current capture path. Direct3D 12 also needs a single 2D slice and mip level with 1, 2, 4 or 8 samples. A flat frame alone cannot identify which limitation applies. [Read the diagnostic codes](docs/ARCHITECTURE.md#reading-a-depth-loss).

## Try it in 3D

Put the **red lens over your left eye** and the **cyan lens over your right**. The orange ball on the left should look closer than the blue one. Close each eye in turn and watch the gap between the thin posts and the back wall change.

![Red/cyan anaglyph from the SyPlay3D test scene with a near orange ball, three vertical posts, a green crosshair and a distant blue ball](docs/images/anaglyph.png)

This is a frame from the [synthetic test scene](shaders/scene.hlsl), rendered through the [same stereo shaders](shaders/relief.hlsl) as a game. The [output shader](shaders/pack.hlsl) takes red from the left view and green and blue from the right. **Test 3D · 10 s** lets you see it in motion.

## Display formats

![Five ways to show the pair on a TV, projector or monitor. Frame packing, half side by side, top and bottom, red/cyan and LeiaSR](docs/images/display-formats.svg)

Not sure which one to pick? On a 3D projector or TV, try frame packing first. If the picture appears doubled, your TV is waiting for you to choose its 3D mode in its own menu.

| Output | Signal |
| --- | --- |
| HDMI frame packing | 1080p per eye at 24 Hz, or 720p per eye at 60 Hz with a 50 Hz fallback |
| Side by side / top and bottom | 1920 × 1080 combined. Each eye gets 960 × 1080 or 1920 × 540 respectively. 24 Hz or 60 Hz with a 50 Hz fallback |
| Red/cyan anaglyph | Desktop window |
| Full-SBS | Borderless 3840 × 1080 window or a pair fitted to the primary desktop |
| Full-SBS for XR glasses | Secondary 3840 × 1080 display at 60 Hz |
| Katanga · experimental | Full-resolution shared D3D11 texture for VRScreenCap |
| Shutter Glasses · experimental | Full-resolution alternating eyes on a fixed-refresh primary display with a prepared Leap Motion |
| LeiaSR · experimental | Compatible glasses-free display at native resolution, vendor software and eye tracking required |

The launcher lists the modes the driver exposes. Selecting 60 Hz on HDMI is explicit. Check the entire path, including any wireless link. Start with low stereo strength. Stop if viewing feels uncomfortable.

### LeiaSR

Choose the compatible display at its native resolution, turn Windows HDR off and run **Test 3D**. Check eye tracking and the return to 2D. The adapter comes with SyPlay3D. You still need the manufacturer’s software.

Find a white subtitle over a dark scene. If a faint second line has joined it, try **Reduce ghosting**. Leave the camera where it is and press **Ctrl+Alt+G** to compare. Press it again to go back. The correction is off by default. SyPlay3D remembers your choice for each game.

[**Adjust**](docs/images/leiasr.png) lets you change image contrast and black lift. If the shadows look washed out, bring the black lift down a little. After a test or a game, **Panel + image** means the display also lets us adjust its own correction. With **Image only**, the display looks after that part. **Preset** recalls the suggested values. Switch off **Reduce ghosting** to return to the display defaults. The effect through a real panel still needs checking.

### Shutter glasses

On the **Screen** page, hold **Ctrl** while clicking the **3D format** dropdown. Choose **Shutter Glasses · Leap Motion** at the top. A prepared game is ready for **Play in 3D** right there. [The glasses controls](docs/images/shutter.png) take the place of the two display menus. **Use another screen** brings them back. SyPlay3D remembers the choice per game.

Use a fixed-refresh primary display and a borderless game. The reference setup is a 2560 × 1440 OLED at 360 Hz, compatible Sony infrared glasses and a Leap Motion running the glasses emitter. SyPlay3D prepares a 2013 Leap Motion Controller (firmware 1.7.0) itself, after a warning you have to accept. [What it writes, and the risk](docs/SHUTTER.md#preparing-the-leap-motion).

Start at **60 Hz** with **Brighter**. If you see double contours, try **Less ghosting**. If the wrong eye sees the light, **Calibrate the glasses** opens a flashing card with **Swap eyes**, timing controls and its own **Play in 3D** button. **Fine tuning…** opens the blind comparison and projector controls in the same launcher. The glasses have their own timing. **AutoCalibrate** still has the game to think about.

With Windows HDR enabled, the sequential path keeps HDR games in linear scRGB. SDR compensation is limited by the display's reported peak. If the emitter stops following the screen, the output returns to a single view. [Hardware, projector clock, diagnostics and test procedure](docs/SHUTTER.md).

### VR headsets and XR glasses

For the small print in a cockpit, the other 960 columns make quite a difference. **Full-SBS** puts two 1920 × 1080 pictures next to one another. The old **Side by side** still fits both eyes into the width of one 1080p signal.

Start with **Test 3D · 10 s**. The orange ball should be closer than the blue one. Keep the game in borderless mode. The game appears on a virtual screen. The headset app handles tracking and streaming.

| What your viewer captures | What to choose in SyPlay3D |
| --- | --- |
| One window | **Desktop window → Full-SBS · Borderless window**. Capture **SyPlay3D - Full-SBS** and select Full-SBS in the viewer. The window stays at 3840 × 1080 even if part of it falls outside the monitor. |
| The whole desktop | **Desktop window → Full-SBS · Fit desktop**. Stream the main display with the game in focus. A 2560 × 1440 monitor carries two 1280 × 720 views with black bars. The desktop mode stays unchanged. |
| A shared GPU texture | [**Desktop window → Katanga · VRScreenCap**](docs/images/katanga.png). Once the left-eye preview appears, start [VRScreenCap](https://github.com/artumino/VRScreenCap/releases). The preview can be minimized. Keep both programs on the same GPU. |
| XR glasses connected as an extended display | Enable the glasses' 3D mode, refresh the display list and choose their **3840 × 1080 · 60 Hz** format. Windows must already offer that mode on the secondary display. |

Use the first two options with a viewer that supports splitting a Full-SBS image. For Virtual Desktop or Steam Link, check which screen or window the receiving app actually captures and whether it can split the eyes. If you see two images side by side, enable stereo viewing in the receiver. If an edge is missing, try **Fit desktop**. These paths use SDR. The XR display path targets 60 Hz. Headset and glasses compatibility still needs device testing.

### When Windows gives your projector a new name

Our Sony came back from a reconnect with a new Windows ID, the same EDID and precisely zero custom timings. Seven game profiles were pointing at a perfectly good projector that Windows insisted it had never met.

SyPlay3D now remembers a fingerprint of the display’s EDID with the game’s format. A unique match can follow the projector to a new port. For [an explicitly registered NVIDIA output](docs/ARCHITECTURE.md#projector-recovery), the launcher also checks for missing frame-packing modes at startup, on **Refresh** and after an idle reconnect. The projector may blink as each approved timing is tested. The desktop returns to its previous mode. A side-by-side profile stays side by side.

## War stories

### The right eye that went neon

Valor Mortis gave us a beautiful left eye. The right one had gone to a nightclub. Magenta, red and electric blue, in a game about the Napoleonic wars.

We suspected ourselves first, which is only polite. With SyPlay3D out of the way the neon stayed. So we followed the right eye through the game’s frame, one step at a time. Before the depth blur its brightest value was 3.8 and nothing was below zero. After it, the brightest was 136 and **929 values were negative**. That is light darker than darkness. Bloom then took it round the room and introduced it to everyone.

Unreal can draw its depth of field wrong in a second view. The cure is a single line in the game’s own settings, and the launcher asks before writing it. Prey no longer holds the record for the shortest fix alone.

### The Leap Motion obeyed 240 orders a second and lit nothing

A 2013 Leap Motion has two infrared cameras and three infrared lamps. It was built to watch hands. Shutter glasses want infrared flashes. You can see where this is going.

First it listened. The projector talks to its glasses in flashes of 20 millionths of a second, and the Leap takes about 206 pictures a second. That is reading a newspaper through a keyhole on a passing train. We folded more than 12,000 pictures into a single beat and the code came out. [Andrew Woods and Jesse Helliwell](http://cmst.curtin.edu.au/wp-content/uploads/sites/4/2016/05/2011-17-woods-helliwell-3D-Sync-IR.pdf) had measured Sony’s glasses in 2011, and [Open3DOLED](https://github.com/open3doled/open-3d-oled) had worked out which order is which. Our measurements agree with theirs. It is good manners to check, and better manners to say thank you.

Then it had to speak. Our first attempt sent 240 orders a second, missed none of them, and lit nothing at all. The camera only learns which way round its lamps are wired while it is taking pictures, and we had thoughtfully switched it off. Counting orders says nothing about light. So we asked the other camera, which has the advantage of being able to see. It went from 2 to 63. The glasses opened.

### A window four times the size of the screen

To give each eye a full picture, the game has to draw one larger than the screen. Valor Mortis can be told so in a file. It deletes that file **six milliseconds** before saving its own settings, a level of tidiness we can only admire. The launcher now asks first, writes the line and locks the file. **Remove 3D** gives yours back.

Then the mouse. Windows was happy to run a window that size and kept the pointer in a quarter of it. The capture add-on now lets the screen stand for the whole window. Every button in the menu is once again a place you can go.

### The line that took several minutes to cross the screen

A flickering line was climbing the OLED. You could go and make coffee and it would still be on its way up.

At 360 Hz, a pair of glasses running at 60 beats a second gets six refreshes to play with. At 48 it gets seven and a half. Even with six, the top and bottom of the screen light up at different times. Round an opening to a whole refresh and somewhere down the picture two neighbouring rows disagree about which one to use. As the two clocks drift, so does the disagreement.

We now give each row [its share of the light](shaders/sequential.hlsl). The [test](tests/test_sequential.cpp) moves the clocks past one another and checks 97 rows at a time. It takes considerably less time than the coffee.

### Hellraiser and the art of walking through a door

A dark corridor, a doorway, and the world went flat for seconds. We blamed the depth. The depth was fine. The corridor was so dark that the colours had nothing left to say about it, and our sensor took silence for a no.

You do not stop believing in a room because you blinked. So each new picture now has to be explained by **one single movement of the eye**. What it uncovers must have been hidden before: behind something nearer, or outside the frame. That is all that ever happens at a door. Agreement adds up, silence fades slowly, and [a contradiction ends it](src/core/conviction.h). We replayed the moments where it used to give up. Strict proof alone kept 6% of those pictures in relief. With this rule, 99%.

Black is the exception we like best. During a fade, one depth map stayed 99.5% stable behind an image nobody could see. Even a monster that stands perfectly still needs to be visible.

### The bar that could not decide where it was

Railings, grids and wires used to flicker. Games that smooth their edges tremble by a fraction of a pixel in every picture. Where a bar covers half a pixel, the depth was the bar’s in one picture and the wall’s in the next, under a colour that never changed. The [cure](shaders/steady.hlsl) came from the eye, which trembles too and still sees a steady world.

### Prey put the crosshair where we weren’t looking

We started at the centre of the screen. Prey started at **57.5% of the height**. Six pictures agreed. At 1440p that is a 108-pixel disagreement about where the player is looking. Our favourite part of this bug is the length of the [fix](profiles/Prey.ini). One line. Later we gave AutoCalibrate the captures without the answer. It came back with 0.575.

### Night City bends the paperwork

Cyberpunk curves its interface like the glass of an old television. Near a corner, the difference reached about **45 pixels**. A yellow objective and its distance could part company on the way into stereo. We measured the bend, and read every marker where the game shows it. [The shader](shaders/markers.hlsl) puts each one, number and all, on what it covers. The game never tells us where the mission is.

### The Planet Crafter taught us to look up

We went hunting for a bad counter in the top-right corner and found a much larger problem. The depth map was upside down. Separating the HUD had worked on an intermediate texture, but the sky was still getting instructions meant for the ground. Now the [layer analyser](src/core/layer_analysis.cpp) compares scene edges with depth edges both ways up. It checks which orientation fits before stereo projection. The entire planet gets the benefit of a bug report about a few digits.

### Hogwarts had depth outdoors. The castle had other plans.

One indoor trace contained **25 command lists**. List 2 cleared depth. List 4 issued 64 draws. The resource transition came later. A detector looking for the entire story on one list could spend the term at Hogwarts without seeing a wall. The [tracker](src/addon/depth_order.h) follows actual submission order. The replay recovered the relationship between the lists, while the missing pixels still prevent a verdict on that room.

### StarRupture needed a laser to turn the 3D on

The player fired. The world gained depth. A few seconds later, flat again. One log showed **965 consecutive flat frames**. Two captures three seconds apart pointed to the same depth surface. The last writer had zero CPU-visible vertices in one and 126 in the other.

A direct draw with zero work and an indirect draw whose count lives on the GPU are very different things. Our old bookkeeping could invalidate a good copy and then decline to save its replacement. The [capture code](src/addon/addon_d3d12.cpp) now distinguishes the two and verifies the copy against a GPU marker. One later post-loading stretch delivered **8,850 stereo scenes and zero flat frames**. That is one measured stretch. We still keep the test.

### A projector, a wireless box and a very short victory lap

Windows offered 60 Hz. The projector accepted it. The Sony IFU-WH1 wireless link on the test setup heated up and dropped the picture. The driver had been asked a very precise question about a display mode. Nobody had interviewed the box in the middle. That rig stays at **1080p frame packing, 24 Hz**.

## What SyPlay3D watches while you play

[AutoBudget](docs/ARCHITECTURE.md#autobudget) times the work of reconstructing both eyes. If it repeatedly strains the frame budget, edge filtering gets simpler while stereo strength and convergence stay the same. Full filtering returns once the GPU has room again.

A camera pan gives us two different clues. **HUD text stays on the glass. A reconstruction error can travel with the scenery.**

The [HUD detector](shaders/embedded_hud.hlsl) looks for colours that stay while the depth behind them changes, and for thin strokes that hold still over a moving background. [AutoCorrect](src/relief/autocorrect.cpp) can follow an anomaly with bidirectional NVIDIA Optical Flow even with interpolation off. It tests two repairs on uncovered pixels, checks the rendered result and backs out if the improvement disappears. Without compatible flow it evaluates fixed regions. [Technical notes and test recipes](docs/ARCHITECTURE.md)

| During play | Action |
| --- | --- |
| **Ctrl + Alt + 0** | Compare with the flat image |
| **Ctrl + Alt + H** | Compare the HUD with and without separation |
| **Ctrl + Alt + O** | Toggle the additional OCR, motion and depth checks on embedded text |
| **Ctrl + Alt + C** | Mark an incident and save a local diagnostic capture |
| **Ctrl + Alt + ↑ / ↓** | Adjust stereo strength, or the distance between the game’s two eyes |
| **Ctrl + Alt + W** | With the game’s two eyes, adjust that distance for the weapon in your hand only, once you have walked a few steps |
| **Ctrl + Alt + ← / →** or **Ctrl + Alt + F** | Adjust convergence or toggle automatic convergence |
| **Ctrl + Alt + S** | Switch the game’s two eyes on or off when they are drawn side by side |
| **Ctrl + Alt + Page Up / Page Down** | Bring the interface closer or send it further away |
| **Ctrl + Alt + M** | Put the game’s markers on what they cover, or back on the interface |
| **Ctrl + Alt + G** | Compare LeiaSR ghost reduction with the original while correction is enabled |
| **Ctrl + Alt + T** / **Ctrl + Alt + X** | Show or hide the shutter test card / swap eyes |
| **Ctrl + Alt + comma** / **Ctrl + Alt + period** | Move shutter timing by −0.1 / +0.1 ms |
| **Ctrl + Alt + End** | Stop Full-SBS, Katanga, LeiaSR or Shutter Glasses and leave the game running |

When depth goes missing for a moment, the surfaces measured last are followed for up to 180 ms at the strength you chose. After that the picture goes flat until something can be proved again.

**Did the game just go flat?** Every depth measurement goes to `engine.log` by itself. With `engine.previous.log`, the half before it, it never takes more than 64 MB. That is about an hour of play, so save both soon after. Search for `Depth geometry` to see [how the candidates scored](docs/ARCHITECTURE.md#competing-depth-surfaces). **Ctrl + Alt + C** on a flat picture also saves what the capture saw, with the picture as a PNG. Look at it before you share it.

A single camera cannot see behind a foreground object. Fine edges can still ghost, text can escape detection and menus can remain flat. If you find a good failure, [tell us how to reproduce it](CONTRIBUTING.md). Share a redacted text excerpt. Keep game captures, binaries and personal paths private.

[License](LICENSE) · [Third-party notices](docs/beta/NOTICES.txt) · Unofficial fan project, independent of the games’ developers and publishers.
