SyPlay3D  |  Steam  |  0.2.0

Unofficial fan project. CD PROJEKT RED has not endorsed or approved it.
For Windows 10 or 11 x64, .NET Framework 4.8 and Steam.
Profiles are included for Prey and Cyberpunk 2077.

TRY STEREO BEFORE INSTALLING THE ADD-ON

1. Extract the whole SyPlay3D folder to a permanent location and open
   SyPlay3D.exe. This build is unsigned.
2. For a projector, extend your desktop and keep your usual monitor as
   the primary display. Check which display is selected. Driver modes
   alone cannot guarantee hardware compatibility. No modes are created.
   Check your HDMI connection before selecting 60 Hz. SyPlay3D keeps
   1080p frame packing at 24 Hz.
3. Select Test 3D for a 10-second synthetic scene without the game.
   For side by side or top and bottom, set the same format on your TV.
   The desktop window requires red and cyan glasses. Stop and reduce
   stereo depth if the image feels uncomfortable.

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

ONE-TIME GAME SETUP

4. Close the game. In Steam Library, search by title or AppID.
   If a game is missing, choose Add Steam library and select the folder
   containing steamapps or the game folder under steamapps\common.
   Only installed Steam games are listed. Use Manage to select the game
   executable or forget a folder you added.
   Official means the author of SyPlay3D verified the profile. Local means
   AutoCalibrate learned a profile on this PC. If both exist, the badge
   stays Official. Hover over the game to see if local settings are enabled.
   An Unverified game may be incompatible. Only use Direct3D 11 or 12 x64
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
   If the game stays in NO DEPTH, check Manage for an optional capture
   update. It supports depth capture across two DirectX 12 queues.
   Stereo starts after three matching measurements in a game scene.
   The update keeps the current ReShade mode and game settings.
6. If a conflict occurs, the launcher identifies the file and leaves it
   unchanged. If the folder is locked, close the game, check write access
   and select Refresh.
7. Disable frame generation in the game. Select Play in 3D. If REDlauncher
   appears for Cyberpunk, press Play.
   Menus may remain flat.

CHOOSE A RESHADE MODE FOR ONE GAME

Close the game and open Manage → ReShade mode. The menu is available for
a clean setup or when SyPlay3D owns all the original files exclusively.

• Standard uses ReShade 6.8.0. This is the initial default.
• Compatibility uses ReShade 6.9.0 with the effects runtime.
• Capture only uses ReShade 6.9.0 with capture active and the effects
  runtime disabled for this game. Try it if Compatibility fails.

Confirm the change. If paused, select Resume 3D. Start the game from
SyPlay3D and enter a 3D scene. The check mark shows the current choice.
Remembered marks the last mode that displayed at least 60 frames with
depth over at least 5 seconds. SyPlay3D suggests it when preparing the game
again. A failed launch or a flat menu leaves that choice intact. Other
games keep their own settings.

IF THE GAME CLOSES AT STARTUP

After repeated interruptions of the video feed at startup, the shortcut
opens the launcher and waits for your choice. Export diagnostics saves
a local summary of the selected game's last session when available in
the recent log. An interruption alone cannot identify the cause.

If SyPlay3D exclusively manages ReShade, its configuration and the capture
add-on, close the game and open Manage → Startup diagnostics. Each option
asks for confirmation and renames a single file. Start the game from Steam.

• Pause ReShade and SyPlay3D disables both for this game.
• Pause capture only keeps ReShade active. If the game still closes,
  the issue can occur without the capture add-on.

The pause persists after you close the launcher. Between tests, close
the game and select Resume 3D to restore the original name. Neither
pausing nor resuming launches a game.

PLAYING

Manage includes “NVIDIA 3D interpolation · beta”, off by default for each
game. Keep in-game frame generation off. SyPlay3D uses NVIDIA Optical Flow
5.0 with a compatible GPU and driver. On a 24 Hz display it only intervenes
at a steady 10 to about 13 source frames per second. It can add latency
and distort edges. Uncheck it to return to standard 3D. The 10-second
demo and AutoCalibrate use original frames.

SyPlay3D AutoCalibrate defaults to on for games without a supplied profile.
To try it with Prey or Cyberpunk, check the box before playing. The renderer
analyses gameplay in the background and reuses the learned profile on
subsequent launches. Frames stay in memory. Only settings and summary
statistics are saved in the local SyPlay3D folder. Uncheck the box before
your next session to restore the supplied profile.

To start over, select the game, click Local and choose Retrain. For an
Official game with a local profile, choose Retrain under Manage. AutoCalibrate
starts a new run the next time you play. Your previous profile stays on
disk until a new one is saved. Use the same menu to cancel before playing.

3D can start as soon as the game supplies depth. To learn a profile, the
banner and launcher count distinct scenes out of 16, then HUD samples if
needed. Explore different places. The launcher also counts samples out of
60, including duplicates. If the banner says No depth, collection resumes
when depth returns. Profile applied confirms that the profile was saved.
If you quit early, collection starts over next time.

In Direct3D 12, SyPlay3D checks available depth buffers against scene edges.
It can also save depth before the game clears it. The view may stay in 2D
during selection. This runs automatically and requires no retraining.

Create desktop shortcut saves a shortcut for the selected game and its settings.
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

Ctrl+Alt+0 compares with 2D. In Cyberpunk, Ctrl+Alt+M switches objective placement.
Ctrl+Alt+Up or Down adjusts depth for this session. The launcher's
preferences are saved separately. Quitting the game stops the renderer.
Stop 3D leaves the game running. After a crash, reconnect the same display
and restart the renderer to allow recovery of its previous mode.

LIMITATIONS AND FEEDBACK

The two views are reconstructed from a single frame and its depth buffer.
Text echoes and imperfect edges are possible. Projector modes may be
saved temporarily in Windows during the session. The launcher leaves the game's
graphics settings and saves alone. Settings and logs are stored locally
in %LOCALAPPDATA%\SyPlay3D. Existing installations keep their old data
folder if the new one is absent. No telemetry. Export diagnostics writes
a local text file for your review. When reporting an issue, include your
hardware, game title and version, 3D format and steps to reproduce it.

REMOVAL

Close each game, select it and choose Remove 3D. Check the file list and
confirm. The launcher checks its receipt and the file hashes. It keeps
edited settings, other add-ons, logs and pre-existing or shared copies
of ReShade. A missing receipt or modified binaries can prevent removal.
Remove your shortcut and, if desired, local
data once normal display settings are restored. Keep any captures.
