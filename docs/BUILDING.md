# Building SyPlay 3D on Windows

[Player setup](../README.md#quick-start) · [Architecture](ARCHITECTURE.md)

## Tools

- Windows 10 or 11 x64 with .NET Framework 4.8 and WPF
- Visual Studio 2022 with the Desktop development with C++ workload and a Windows SDK
- CMake 3.25 or newer and PowerShell 7 (`pwsh`)

Run the commands below from the repository root. The launcher's build script uses the .NET Framework compiler installed with Windows. No NuGet restore is needed.

## Build a preview without ReShade

```powershell
pwsh -NoProfile -File .\build.ps1
.\build\Release\SyPlay3D.exe
```

Choose **Test 3D · 10 s**. For a test with no display mode changes, select **Desktop window**. The launcher can run its synthetic scene without the add-on. Playing the game requires the full build.

Keep the `build\Release` layout. During development the renderer finds `shaders` and `profiles` two levels above its executable. The packaged version uses resources under `runtime` next to the renderer.

## Build the capture add-on

Use the [ReShade 6.8.0 SDK headers](https://github.com/crosire/reshade/tree/v6.8.0/include). Copy the complete `include` directory to `third_party\reshade\include` so it contains `reshade.hpp` and its sibling headers. Reconfigure after adding headers to an existing build.

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
pwsh -NoProfile -File .\build.ps1
```

To use an SDK directory outside the checkout, configure with an additional `-DSYPLAY_RESHADE_DIR:PATH=D:/SDKs/reshade`. The chosen directory must contain `include`. The optional hardware integration tests also look for `ReShade64.dll` there. Obtain the x64 full add-on runtime separately from [ReShade](https://reshade.me/). The launcher checks the tested version by SHA-256.

The build target keeps the historical name `sylc_jeux3d.addon64` for compatibility. The launcher installs a new copy as `SyPlay3D.addon64`. A supported legacy installation is recognized in place. Never install two copies in the same game.

## Tests

Close running copies of SyPlay and the game before integration tests. Run each command separately.

```powershell
.\build\Release\sj3d_tests.exe --warp
.\build\Release\SyPlayTests.exe --integration --preview
```

- WARP is the software renderer. The native harness registers hardware-only cases too. Lines beginning with `NOT DONE` identify skipped checks, even when the summary reports zero failures.
- The launcher checks use disposable fixtures. The integration option runs a hidden WARP renderer and tests both a timeout and a short connection to a synthetic source. The preview option renders the English and French windows to PNG without showing them.
- To run a subset of native tests, append a name fragment such as `markers_` or `pacer` after `--warp`. HLSL is compiled at runtime, so build success alone does not validate shaders.
- The optional command `.\build\Release\sj3d_tests.exe addon` uses the graphics card and a real ReShade runtime with synthetic Direct3D applications. It requires the complete build and the local DLL. It can take several minutes.

## Package the Windows beta

```powershell
pwsh -NoProfile -File .\tools\package.ps1
```

The script uses an explicit file list. It builds Release, extracts the ZIP to a fresh path with spaces and non-ASCII characters, compares hashes, then exercises the extracted renderer and launcher. The test binary is added to the validation directory only after extraction.

The `out` folder contains the Windows ZIP, its SHA-256 checksum and an English launcher screenshot. Attach the ZIP and checksum to a GitHub Release. Leave the SDK, ReShade runtime, test binaries, logs, settings and captures out of the release.

## Developer tools

| Program | Use |
| --- | --- |
| `sj3d_engine.exe --outputs` | Read the detected display inventory without changing display modes |
| `sj3d_source.exe --hud --seconds 10 --fps 24` | Feed a short synthetic scene to the renderer |
| `sj3d_engine.exe --signal anaglyph` | Preview a connected source in a desktop window |
| `sj3d_record.exe --every 8 --max 4` | Record a small set of frames locally instead of displaying the game |
| `sj3d_still.exe --game Cyberpunk2077 --signal anaglyph input.sj3d output.png` | Render one recorded frame through the shaders |

The recorder and renderer are alternative consumers of the same stream. The recorder can take over from a running renderer. Keep recordings private. The optional Python utilities `tools/look.py` and `tools/zoom.py` use NumPy and OpenCV.

### Replay your own marker captures

For a local regression set, put a text manifest next to 2560 × 1440 Cyberpunk captures with a separate HUD layer. Each line contains a file name without spaces followed by the expected centre of the icon in the original UI layer. Use `0 0` for an image with no in-scene marker. The following entries are illustrative.

```text
street.sj3d 1250 620
menu.sj3d 0 0
```

```powershell
$env:SJ3D_MARKER_REPLAY = (Resolve-Path .\captures\markers.txt).Path
try { .\build\Release\sj3d_tests.exe --warp markers_replay }
finally { Remove-Item Env:\SJ3D_MARKER_REPLAY }
```

Use examples with a single isolated yellow objective or no objective. The replay check looks for stray HUD pixels in the marker region. Unrelated overlay text in this region can affect the result.
