SyPlay3D  |  Windows x64  |  0.7.0

Unofficial fan project. CD PROJEKT RED has not endorsed or approved it.
For Windows 10 or 11 x64 with .NET Framework 4.8. Steam is optional.
Profiles are included for Prey and Cyberpunk 2077.

IN THREE STEPS

1. Open SyPlay3D.exe, pick your display and press Test 3D.
2. Close your game and choose Prepare game for 3D. Once per game.
3. Turn off frame generation in the game and press Play in 3D.
   Walk around. SyPlay3D learns the rest while you play.

In Test 3D, the orange ball should be nearer than the blue one. If the
blue one wins, check which picture each eye is getting.

UPGRADING

Extract the whole ZIP into a fresh folder. Open SyPlay3D.exe and keep
runtime beside it. Your games, settings and learned profiles are kept.
Recreate shortcuts if you moved the launcher.
The capture add-on is new. A game prepared with an earlier version can
play from its depth at once. The game's two eyes need the new one,
and so does the cure for streets of horizontal lines: close the game
and choose Setup > Update capture add-on.

NEW IN 0.7.0

* Cyberpunk 2077: a marker and its distance now sit on what they
  cover, not on one sheet with the map. Ctrl+Alt+M puts them back.
* The Leap Motion is checked again before it restarts.
* A preparation cut short is not started again without you.
* A game that fills the graphics card no longer makes the picture
  jump from one eye to the other.
* Cyberpunk 2077: a street whose lines all run the same way no
  longer flattens the relief every few seconds.
* Ctrl+Alt+C in relief also keeps two seconds of every depth the
  game draws, to find where holograms and glass are kept.
* S.T.A.L.K.E.R. 2 is recognised as a game that draws both eyes.
* Exact opens at once for a game whose program is recognised.
* A game that leaves the window it was started in is asked back.
* Reflections in the wrong colour can be turned off, like the blur.
* So can the old pictures that pile up on water in the right eye.
* A game that puts both eyes on the left gets its right one back.
* The weapon in your hand no longer splits in two. The scene keeps
  its depth. Walk a few steps first.
* The keys for the two eyes show on the screen what they changed.
* S.T.A.L.K.E.R. 2: turn off Async compute in its graphics options,
  or the right eye loses the sunlight. The launcher tells you.
* A menu that blurs the scene behind it is no longer cut in two.
* Without HDR, more games show their whole interface to each eye.
* Exact no longer needs HDR in Direct3D 12 games.
* No more "No depth" while a game draws both eyes.
* Exact works in Full-SBS and follows a resized window.
* Exact stays through a loading screen, a menu or a dark night.
* Covers say which 3D a game has: Native 3D, 3D or 3D to try.
* A cover says Update when the game's two eyes need one.
* Ctrl+Alt+0 puts the interface back on the screen too.
* The engine's log erases its oldest lines and keeps to 64 MB.

NEW IN 0.6.0

* Some Unreal Engine 5 games can draw both eyes themselves.
* Relief is followed for a moment when depth goes missing.
* Edges stay clean at dusk, in HDR and with upscaling.
* Text on the glass is told apart from text in the world.
* The launcher has covers, four pages, keyboard and controller.
* The Leap Motion is prepared from the launcher.
* Compatibility and Capture only use ReShade 6.9.1.

THE NEW WINDOW

Your games are a grid of covers. Four pages sit under the game you
chose, and Play in 3D stays where it is.

  Library   your games, and "Folders and hidden games"
  Relief    how the relief is made, sharpness, depth blur, 3D
            interpolation, AutoCalibrate
  Screen    where the game is shown, and the settings of the glasses
  Setup     executable, ReShade mode, cover, shortcut, diagnostics,
            retraining, Remove 3D

An amber dot on Setup means the capture add-on or ReShade has an update.
Covers come from Steam's files on your PC. "Find them on Steam" sends
the titles of the games without a cover, only when you press it.
Right-click a cover to choose your own picture.
Enter plays, Escape goes back, Ctrl+F searches, F5 looks for games
again. On a controller A chooses, B goes back, LB and RB change the
page, Start plays. Controllers have not been tried on real hardware yet.

GAMES THAT DRAW BOTH EYES · UNREAL ENGINE, EXPERIMENTAL

Many Unreal Engine 5 games can draw a true view for each eye. No
depth map is needed and nothing is guessed. SyPlay3D reads the
game's program without starting it and says whether it can.

1. In the game, turn off DLSS, FSR, XeSS and frame generation.
2. Close it. In SyPlay3D choose Relief > The game's two eyes, or
   Automatic. Update the capture add-on if offered.
3. Press Play in 3D and walk around.

Sharpness, on the same page: Light keeps the game's resolution, and
each eye gets half of its width. Maximum draws the largest picture.
Exact asks for views of exactly the size of your screen's eye, half
of what Maximum draws, once SyPlay3D has taken the interface off the
picture. In Direct3D 12 that works with or without HDR. Until then it
costs as much as Maximum. If the launcher does not recognise the
game's program, Exact opens after a first game in Light.

  Ctrl+Alt+Left, Right      the scene behind or in front
  Ctrl+Alt+Up, Down         how far apart the eyes are
  Ctrl+Alt+W                the same, for the weapon in your hand only
  Ctrl+Alt+Page Up, Down    the interface closer or further away
  Ctrl+Alt+S                two views or one, and back

The new value shows at the top of the picture. Held down, Up and Down
stop at 100 %, the game's own distance: press again to go further.
If it says the weapon is not found yet, walk a few steps.

These are kept for each game. If one eye loses its scenery, the
other is shown to both and SyPlay3D says what to turn off: most
often the upscaler. Title screens and films are shown flat. If a
game draws a single view, choose Depth.
Never use a capture add-on in a game with anti-cheat.

What SyPlay3D may ask to write in the game's own settings:

* Game.ini, when Maximum or Exact needs a window larger than the
  screen. The file is read-only while the line is there.
* Engine.ini, to turn off the game's depth blur. Unreal Engine can
  draw it wrong in the right eye, which then fills with neon colours.
  Tried in Valor Mortis only. A game can put its own value on top.
  A second line turns off Lumen's reflections, when they leave sparks
  of colour on metal and wet ground. A third turns off a smoothing of
  what is seen through water, when old pictures pile up there. Both
  are offered for S.T.A.L.K.E.R. 2.

You are asked first, once per game, and any original is kept beside
it. To change your mind: the switches "Turn off the game's ..." under
Relief.
Remove 3D gives the game its own files back.

SHUTTER GLASSES

Use compatible Sony infrared glasses, a 2013 Leap Motion Controller and
a fast fixed-refresh primary monitor. Run the game in borderless mode.
On the Screen page, hold Ctrl while clicking the 3D format dropdown.
Choose Shutter Glasses at the top. The launcher remembers it per game.
Click Prepare Leap Motion and read the warning. SHUTTER.md says what is
written and what can go wrong. Once you accept it for a device, it is
prepared again by itself each time it is plugged in. Unplugging it
returns it to its maker's firmware. Only firmware 1.7.0 is accepted.
Start with 60 Hz and Brighter. Calibrate the glasses opens an optional
flashing card. Use the minus and plus buttons or Swap eyes. Click Play in
3D to continue into a prepared game, or Done to return. Choose Fine
tuning for blind comparisons or projector timing. Back to SyPlay3D
returns to the library and keeps your settings.
Ctrl+Alt+T toggles the card. Ctrl+Alt+X swaps eyes. Ctrl+Alt+comma/period
adjust timing. Ctrl+Alt+End stops the engine.
The settings of the glasses are the same for every game.
AutoCalibrate learns about the game. It can do nothing about the time it
takes a lens to open. Use the card for that.

FULL-SBS AND KATANGA

Select Desktop window, then pick the format your viewer can capture.

* Full-SBS · Borderless window gives you a 3840 x 1080 window named
  SyPlay3D - Full-SBS. Capture the window itself and enable Full-SBS
  in your viewer. A smaller monitor may show only part of this window.
* Full-SBS · Fit desktop puts both eyes on the main screen. Black bars
  preserve their shape. Use this when streaming the whole desktop.
  Keep the game in focus and use borderless mode.
* Katanga · VRScreenCap shares the original size of each eye. Start
  VRScreenCap after the mono preview appears. Both programs need the
  same GPU. Close other Katanga senders first.

For XR glasses, extend the desktop and switch the glasses to 3D.
Refresh the display list and select the glasses and Full-SBS at 60 Hz.
This requires a secondary screen with a 3840 x 1080 mode.
The window options leave the desktop mode alone. The glasses mode asks
Windows to restore the previous mode on exit. All three Full-SBS options
and Katanga use SDR. Ctrl+Alt+End stops the output. Testing with actual
headsets and XR glasses is still needed.

WHAT THE GAME REMEMBERS

Relief lasts through doorways, dark places and quick turns. When depth
goes missing, the last measured surfaces are followed for 180 ms at
most, at the strength you chose. Then the picture goes flat until depth
is proved again.
Grids, bars, wires and contours are steadied.
The interface is recognised because it keeps its colour while the scene
behind it comes nearer or goes away. Bars, icons, key hints and counters
are kept in one piece. A very transparent interface can escape.
Text must also hold still while you turn, or it is a sign in the world.
Ctrl+Alt+O compares with and without this check.
With AutoCalibrate on, a map of the interface and the place
where the depth was found are kept for each game and picture size. The
next session starts from them, and every picture still has to confirm
them. Retrain forgets them. Without AutoCalibrate they are neither read
nor written. They contain no image.

TRY STEREO BEFORE INSTALLING THE ADD-ON

1. Extract the whole SyPlay3D folder to a permanent location and open
   SyPlay3D.exe. Check the release notes for signing status.
2. For a projector, extend your desktop and keep your usual monitor as
   the primary display. Check which display is selected. Driver modes
   alone cannot guarantee hardware compatibility.
   Check your HDMI connection before selecting 60 Hz. SyPlay3D keeps
   1080p frame packing at 24 Hz.
3. Select Test 3D for a 10-second synthetic scene without the game.
   For side by side or top and bottom, set the same format on your TV.
   The anaglyph format requires red and cyan glasses. Stop and reduce
   stereo depth if the image feels uncomfortable.

RECONNECTING A PROJECTOR

SyPlay3D remembers a display fingerprint with each game. A unique match
can follow a projector to a different port without changing the format.
Automatic restoration of missing NVIDIA frame-packing modes requires a
local FramePacking.json approval next to Library.json. It checks at startup,
on Refresh and on reconnect while idle. The projector may blink briefly.
Only previously approved 1080p24 and 720p50 timings are eligible. Remove
the approval file and restart to disable restoration. Existing driver
modes are retained. The project documentation covers registration.

GLASSES-FREE DISPLAY · LEIASR INCLUDED

SyPlay3D automatically offers this experimental output on compatible displays.
Only these displays require the manufacturer's software. Install it
(Odyssey 3D Hub for Samsung), check the USB connection and verify eye
tracking. Use native resolution, turn Windows HDR off and close any other
3D conversion software. Refresh the display list and select the display
marked LeiaSR. The desktop refresh rate stays unchanged.
Run the 10-second test without a game. The orange ball should look closer
than the blue one. Move your head slightly and check that the desktop
returns to 2D at the end. Use borderless mode in the game. Ctrl+Alt+End
stops 3D. If the panel is missing, open PowerShell in the launcher folder
and run the following command.
.\runtime\sj3d_engine.exe --leiasr-info
Please report the output, monitor model and display software version.

If bright text shows double edges, try Reduce ghosting. The setting is off
by default and saved per game. With it enabled, press Ctrl+Alt+G during
play to compare your changes with the original. Press again to switch back.
Adjust lets you change image contrast and black lift. If Test 3D detects
panel controls, you can also change the correction mode, strength and
panel contrast. Preset restores the suggested values. For darker shadows,
try reducing black lift. Switch off Reduce ghosting to use the display defaults.
Full panel control appears as Panel + image. With Image only, the
manufacturer's software handles the panel correction. We still need
a physical panel to judge the result through the lenses.

ONE-TIME GAME SETUP

4. Close the game. Search the library by title, EXE or Steam AppID.
   Steam installations appear automatically. For other games, choose
   Add a folder and select a game or the folder containing several games.
   You can also add a missing Steam library here.
   Non-Steam games start via their EXE. Check Setup → Game
   executable if there is more than one choice. A store client may still
   be required.
   Click × on a cover to hide the game. Other games in the
   same folder remain visible. SyPlay3D keeps your files and settings.
   Choose Folders and hidden games to show a title again. Adding its specific
   game folder or opening its SyPlay3D desktop shortcut also restores it.
   Remove, on the same page, stops scanning a folder you added manually.
   Steam may still detect its games automatically.
   Verified profile means the author of SyPlay3D checked it. Learned on
   this PC comes from AutoCalibrate. If both exist, the first is shown.
   Hover over the word to see if local settings are enabled.
   A game not tested yet may be incompatible. Only use Direct3D 11 or 12 x64
   games without anti-cheat. The launcher cannot detect every protection.
   If in doubt, stop here.
5. If the game is ready, go to step 7. Otherwise select Prepare game for 3D.
   Check the executable path and confirm. SyPlay3D installs ReShade x64
   and its capture add-on offline. If the game already uses a compatible
   copy of ReShade, SyPlay3D adds only the capture add-on. Keep the installation
   receipt SyPlay3D.install for removal.
   When offered, close the game and select Update capture add-on. This
   enables automatic Direct3D 12 depth selection, Direct3D 11 HUD capture
   on intermediate textures and 2×, 4× and 8× MSAA depth capture. SyPlay3D
   keeps ReShade and your settings.
   If the game stays in NO DEPTH, check Setup for an optional capture
   update. The new sensor tests competing DirectX 12 depth buffers
   separately, including when another graphics queue rendered the scene.
   Stereo starts after three matching measurements in a game scene.
   The update keeps the current ReShade mode and game settings.
6. If a conflict occurs, the launcher identifies the file and leaves it
   unchanged. If the folder is locked, close the game, check write access
   and select Refresh.
7. Disable frame generation in the game. Select Play in 3D. If REDlauncher
   appears for Cyberpunk, press Play.
   Menus may remain flat.
   A frame generation notice can come from saved game settings or from
   repeated presentations seen during play. The latter is an estimate.
   Upscaling can stay on when the relief comes from depth. SyPlay3D
   writes in the game's settings only after asking, for its two eyes.
   Its own interpolation is a separate option.

CHOOSE A RESHADE MODE FOR ONE GAME

Close the game and open Setup → ReShade mode. It is available for
a clean setup or when SyPlay3D owns all the original files exclusively.

• Standard uses ReShade 6.8.0. This is the initial default.
• Compatibility uses ReShade 6.9.1 with the effects runtime.
• Capture only uses ReShade 6.9.1 with capture active and the effects
  runtime disabled for this game. Try it if Compatibility fails.

Confirm the change. If paused, select Resume 3D. Start the game from
SyPlay3D and enter a 3D scene. The highlighted mode is the current one.
“Last mode that worked” names the last one that displayed at least
60 frames with depth over at least 5 seconds. SyPlay3D suggests it when
preparing the game again. A failed launch or a flat menu leaves that
choice intact. Other games keep their own settings.

IF THE GAME CLOSES AT STARTUP

After repeated interruptions of the video feed at startup, the shortcut
opens the launcher and waits for your choice. Setup → Diagnostics saves
a local summary of the selected game's last session when available in
the recent log. An interruption alone cannot identify the cause.

If SyPlay3D exclusively manages ReShade, its configuration and the capture
add-on, close the game and open Setup → Startup diagnostics.
Each option asks for confirmation and renames a single file. Start the
game normally.

• Pause ReShade and SyPlay3D disables both for this game.
• Pause capture only keeps ReShade active. If the game still closes,
  the issue can occur without the capture add-on.

The pause persists after you close the launcher. Between tests, close
the game and select Resume 3D to restore the original name. Neither
pausing nor resuming launches a game.

PLAYING

Relief includes “NVIDIA 3D interpolation · beta”, off by default
for each game. Keep in-game frame generation off. SyPlay3D uses NVIDIA
Optical Flow 5.0 with a compatible GPU and driver. On a 24 Hz display it
only intervenes at a steady 10 to about 13 source frames per second. It
can add latency and distort edges. Switch it off to return to standard 3D.
The 10-second demo and AutoCalibrate use original frames. SyPlay3D
interpolation is unavailable with Shutter Glasses.

SyPlay3D AutoCalibrate defaults to on for games without a supplied profile.
To try it with Prey or Cyberpunk, switch it on in Relief before playing. The renderer
analyses gameplay in the background and reuses the learned profile on
subsequent launches. Frames stay in memory. Only settings and summary
statistics are saved in the local SyPlay3D folder. Switch it off before
your next session to restore the supplied profile.

To start over, select the game and choose Setup → Retrain.
AutoCalibrate starts a new run the next time you play. Your previous
profile stays on disk until a new one is saved. The same button cancels
it before playing.

3D can start as soon as the game supplies depth. To learn a profile, the
banner and launcher count distinct scenes out of 16, then HUD samples if
needed. Explore different places. The launcher also counts samples out of
60, including duplicates. If the banner says No depth, collection resumes
when depth returns. Profile applied confirms that the profile was saved.
If you quit early, collection starts over next time.

In Direct3D 12, SyPlay3D checks available depth buffers against scene edges.
It can also save depth before the game clears it. The view may stay in 2D
during selection. This runs automatically and requires no retraining.

Setup → Desktop shortcut saves a shortcut for the selected game.
Keep the extracted folder in place. Steam still works as usual.
The capture plug-in copies no frames while the renderer is inactive.
The shortcut does not bypass REDlauncher.

SyPlay3D checks depth orientation and HUD transparency automatically.
With AutoCalibrate enabled, SyPlay3D can add missing settings to your existing
Local profile after 16 distinct usable views.

SyPlay3D prefers a clean scene captured before the game draws its interface.
Otherwise it looks for high-contrast text and stationary elements against a
moving background. Uncertain elements can stay at scene depth. The left and right edges
gradually return to screen depth. Press Ctrl+Alt+H to compare with the HUD
left in the scene. Press again to restore processing. Faint text may still
distort and some scene details may be mistaken for text. Ctrl+Alt+C saves
a local diagnostic capture with depth. If depth is unavailable, the shortcut
saves a text report ending in _flat.txt. Use it during gameplay.

AutoCorrect watches for isolated defects in reconstructed background
areas. Ctrl+Alt+C also flags an incident for review. The short image
history stays on the GPU. NVIDIA Optical Flow tracks moving defects
even with frame interpolation off. Fixed regions are used when flow
is unavailable. The report lists trials and reasons for rejection.
HUD detection also checks for stationary text over a moving background.
Validated preferences are stored separately from profiles in
captures\AutoCorrect. SyPlay3D leaves the image alone when unsure.

Ctrl+Alt+0 compares with 2D. Ctrl+Alt+M puts the game's markers on what they cover, or back.
Ctrl+Alt+Up or Down adjusts depth for this session. The launcher's
preferences are saved separately. Quitting the game stops the renderer.
Stop 3D leaves the game running. After a crash, reconnect the same display
and restart the renderer to allow recovery of its previous mode.

LIVE DEPTH TRACKING

On Direct3D 12, SyPlay3D checks every depth copy against its picture.
One movement of the camera has to explain where each surface went. What
appears must have been hidden before. Agreement adds up over time and
fades slowly, so a dark moment can be crossed. A contradiction ends it.
Both eyes always use the colour and depth of the same picture.
A new depth source, a very dark start or missing copies can still leave
the picture flat for a moment.

OFFLINE DEPTH REPLAY

From a terminal in this folder, run the following with your own log path.

runtime\sj3d_decisions.exe --details "path to your captures\engine.log"

The tool reads recorded geometry probes and compares three voting windows.
It never starts the game or changes the display. Counts indicate earlier
decisions in probes. Verify actual stereo quality in the game. Logs from
before geometry reporting cannot supply the evidence required for replay.

LIMITATIONS AND FEEDBACK

With Depth, both views are rebuilt from a single frame and its depth.
Text echoes and imperfect edges are possible. Projector modes may be
saved temporarily in Windows during the session. The launcher leaves
saves alone and asks before it adds a line to a game's settings.
Settings and logs are stored locally
in %LOCALAPPDATA%\SyPlay3D. Existing installations keep their old data
folder if the new one is absent. No telemetry. The launcher goes online for
two things, only when you press their button. Check, beside the ReShade
mode, reads the list of ReShade versions on GitHub and downloads nothing.
Find them on Steam sends the titles of the games without a cover and
downloads their pictures. Setup → Diagnostics writes
a local text file for your review. When reporting an issue, include your
hardware, game title and version, 3D format and steps to reproduce it.

REMOVAL

The × on a cover only hides the game. If necessary, bring it back with
Folders and hidden games before removing the capture add-on.

Close each game, select it and choose Setup → Remove 3D. Check the file list and
confirm. The launcher checks its receipt and the file hashes. It keeps
edited settings, other add-ons, logs and pre-existing or shared copies
of ReShade. A missing receipt or modified binaries can prevent removal.
Remove your shortcut and, if desired, local
data once normal display settings are restored. Keep any captures.

WHEN DEPTH STOPS

Move past the menu and look around a detailed scene. With the new capture
add-on, sustained flat output can show a short reason in the launcher.
Checking depth alignment means SyPlay3D is still comparing surfaces. If
the image and depth disagree or capture is unsafe, save a local diagnostic
with Ctrl+Alt+C. Training cannot restore inaccessible depth. Compute-only
depth without a usable depth-stencil view and array-only D3D12 depth are
outside the current capture path.

Ctrl+Alt+C on a flat picture saves it as a PNG with two seconds of capture
measurements. In relief the same measurements, for every depth the game
draws, go into a folder named after the capture. Both can contain private
screen content. Keep them local.

In a Direct3D 12 game shown from its own two eyes, the text report also
says what each eye held before and after each drawing step. If one eye
has wrong colours, press the keys while you see them.

Direct3D 12 measurements go to engine.log by themselves. Search for
"Depth geometry" to compare the chosen buffer and its rivals, and for
"Depth lifecycle" to see what happened around a return to flat output.
"Learned game" tells what was remembered when the game started.
The project documentation explains every field.

EXPERIMENTS

These options are off by default. Keep frame generation off. Set the
variable to the game's executable name, including .exe, before starting
SyPlay3D.exe. The benefit depends on the scene.

SYPLAY_BUBBLE_SESSION    Stereo strength that follows each surface.
SYPLAY_REGIONAL_SESSION  The same, and a doubtful area can go flat alone.
SYPLAY_SCANNER_SESSION   Gentler strength before a likely interruption.
                         Needs SYPLAY_REGIONAL_SESSION.
SYPLAY_GRID_SESSION      Records small colour and depth grids in
                         captures\DepthGrids. Private screen content.

AutoBudget can simplify edge filtering when the GPU is consistently busy.
It leaves the stereo strength, convergence and display mode unchanged.
