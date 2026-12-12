SyPlay 3D  |  Cyberpunk 2077  |  Beta 0.1.0-beta.1

Unofficial fan project. CD PROJEKT RED has not endorsed or approved it.
For Windows 10 or 11 x64, .NET Framework 4.8 and Cyberpunk 2077 on PC.
English is the default language. French is available in the launcher.
Steam is the primary target. GOG and Epic support is experimental.

TRY STEREO BEFORE INSTALLING THE ADD-ON

1. Extract the whole SyPlay 3D folder to a permanent location and open
   SyPlay3D.exe. This beta is unsigned.
2. For a projector, extend your desktop and keep your usual monitor as
   the primary display. Check which display is selected. Driver modes
   alone cannot guarantee hardware compatibility. No modes are created.
3. Select Test 3D for a 10-second synthetic scene without the game.
   For side by side or top and bottom, set the same format on your TV.
   The desktop window requires red and cyan glasses. Stop and reduce
   stereo depth if the image feels uncomfortable.

ONE-TIME GAME SETUP

4. Close the game. If needed, locate the game executable at
   Cyberpunk 2077\bin\x64\Cyberpunk2077.exe in the launcher.
5. If the add-on is detected, go to step 7. Otherwise install ReShade
   6.8.0 x64 with full add-on support from https://reshade.me/ for the
   game, selecting DirectX 12. No effect packs required. Keep the
   default add-on search folder. If you have existing mods, a different
   ReShade version or another injector, do not overwrite them. Stop
   and report conflicts.
6. Select Refresh and Install. With your approval, the launcher adds
   only SyPlay3D.addon64 and SyPlay3D.install to bin\x64. The game folder
   must be writable.
7. Disable frame generation in the game. Select Play in 3D. If REDlauncher
   appears, press Play. For GOG or Epic, if direct launch fails, start
   the game from your store and select Play in 3D to connect to it.
   Menus may remain flat.

PLAYING

Create desktop shortcut starts a session using your saved profile.
Keep the extracted folder in place. Steam still works as usual.
The capture plug-in copies no frames while the renderer is inactive.
The shortcut does not bypass REDlauncher.

Ctrl+Alt+0 compares with 2D. Ctrl+Alt+M switches objective placement.
Ctrl+Alt+Up or Down adjusts depth for this session. The launcher's
preferences are saved separately. Quitting the game stops the renderer.
Stop 3D leaves the game running. After a crash, reconnect the same display
and restart the renderer to allow recovery of its previous mode.

LIMITATIONS AND FEEDBACK

The two views are reconstructed from a single frame and its depth buffer.
Text echoes and imperfect edges are possible. The display mode is saved
temporarily in Windows during the session. The launcher leaves the game's
graphics settings and saves alone. Settings and logs are stored locally
in %LOCALAPPDATA%\SyPlay 3D. No telemetry. Export diagnostics writes
a local text file for your review. When reporting an issue, include your
hardware, store, game version, 3D format and steps to reproduce it.

REMOVAL

Close the game. Use Remove add-on from the same launcher version before
deleting the folder or upgrading. Earlier sylc_jeux3d installations
use their original removal tool. ReShade is managed separately with
its official installer. Remove your shortcut and, if desired, local
data once normal display settings are restored. Keep any captures.
