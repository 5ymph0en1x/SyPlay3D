# Release notes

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
