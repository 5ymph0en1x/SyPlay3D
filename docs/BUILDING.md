# Building SyPlay3D 0.2.0 on Windows

[Player setup](../README.md#quick-start) · [Architecture](ARCHITECTURE.md) · [Contributing](../CONTRIBUTING.md)

## Tools

- Windows 10 or 11 x64, .NET Framework 4.8 and WPF
- Visual Studio 2022 with Desktop development with C++ and a Windows SDK
- CMake 3.25 or newer and PowerShell 7 (`pwsh`)

Run from the repository root. The launcher uses the .NET Framework compiler installed with Windows. No NuGet restore is needed. The checkout includes two [NVIDIA Optical Flow API headers](../third_party/nvof/README.md) with their MIT notices. The optional runtime comes from the graphics driver. No driver DLL is packaged.

## Preview without vendor SDKs

```powershell
pwsh -NoProfile -File .\build.ps1
.\build\Release\sj3d_tests.exe --warp autocorrect
.\build\Release\SyPlay3D.exe
```

Select **Desktop window** and **Test 3D · 10 s** to run a synthetic scene without changing display modes. The preview does not require the capture add-on or a game. Keep the `build\Release` layout. During development the renderer finds `shaders` and `profiles` two levels above its executable. The packaged version uses resources under `runtime`.

## Capture and release dependencies

1. Place the [ReShade 6.8.0 SDK include directory](https://github.com/crosire/reshade/tree/v6.8.0/include) under `third_party\reshade\include`, including `reshade.hpp` and its sibling headers. CMake only creates the add-on target when these headers are present.
2. For offline game preparation and the release ZIP, obtain the unmodified x64 **full add-on support** builds from [ReShade](https://reshade.me/). Put both DLLs in `third_party\reshade`. [Packaging](../tools/package.ps1) checks their exact SHA-256 digests. A different binary will fail validation.
3. For the single Windows archive, supply a native LeiaSR x64 SDK. The tested version is 1.36.2.16664. The SDK root contains `include\sr\weaver\dx11weaver.h`, `lib`, `third_party\OpenCV` and `License.txt`. A development build can omit this adapter. The release includes the adapter and SDK notice. Users with compatible panels install their vendor software separately.

| Tested ReShade runtime | Local file |
| --- | --- |
| Standard, 6.8.0 | `third_party\reshade\ReShade64.dll` |
| Compatibility and Capture only, 6.9.0 | `third_party\reshade\ReShade64-6.9.0.dll` |

Reconfigure after adding headers. Place the LeiaSR SDK under `third_party\leiasr` or pass its root to `build.ps1` with `-LeiaSdk`.

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
pwsh -NoProfile -File .\build.ps1
```

For an external ReShade SDK use the additional CMake argument `-DSYPLAY_RESHADE_DIR:PATH=D:/SDKs/reshade`. This selects the headers and the optional hardware test runtimes. The development launcher and packaging script still read the two DLLs from the checkout's ignored folder.

The add-on target retains its historical name `sylc_jeux3d.addon64`. The launcher installs it as `SyPlay3D.addon64`. Avoid duplicate copies. Rebuild the launcher after changing the add-on so its embedded hash matches. The exact strings in existing installation receipts and calibration file headers are compatibility data.

## Tests

```powershell
.\build\Release\sj3d_tests.exe --warp
.\build\Release\sj3d_tests.exe --warp embedded_hud
.\build\Release\sj3d_tests.exe --warp depth_order
```

WARP is the software renderer. The native harness includes hardware-only cases in its final count. Look for `NOT DONE` lines. HLSL compiles at runtime, so build success alone does not validate shaders. The default tests need no game captures.

With the capture add-on and both runtimes available, close other instances before exercising the launcher. The checks use disposable game fixtures and a hidden WARP session. The preview option renders the English, French and LeiaSR windows to PNG.

```powershell
.\build\Release\SyPlayTests.exe --integration --preview
```

On a physical GPU, `sj3d_tests.exe autocorrect_bidirectional` checks a moving defect and a depth discontinuity. Check for an unavailable-backend message. `sj3d_tests.exe framegen_nvidia` checks the direction of hardware flow. The optional `sj3d_tests.exe addon` group uses ReShade with synthetic Direct3D applications. No game installation is needed for those tests.

The optional `SJ3D_STAR_REPLAY` and `SJ3D_PLANET_REPLAY` groups refer to specific private regression fixtures. Leave them unset in a fresh checkout. The synthetic cases include moving text, changing depth, rejected repairs and a moving anomaly that must earn a measured improvement before it can count toward a local preference.

## Package the Windows release

```powershell
pwsh -NoProfile -File .\tools\package.ps1
Get-FileHash ..\SyPlay3D-Releases\0.2.0\SyPlay3D-0.2.0-win64.zip -Algorithm SHA256
```

The script builds Release, validates the launcher version, checks both official profiles against [their manifest](../profiles/official.txt), extracts the ZIP into a fresh path with spaces and non-ASCII characters, compares hashes and tests the extracted program. The ZIP contains the selected runtimes and notices. SDK installations, games, test programs, personal settings and recorded frames stay out.

By default the script writes to `..\SyPlay3D-Releases\0.2.0\`, beside the checkout. Use `-Destination` to select another directory. Launcher previews remain in the temporary validation tree under `build`.

| Output | Use on GitHub Releases |
| --- | --- |
| `SyPlay3D-0.2.0-win64.zip` | Attach the tested Windows package. |
| `SyPlay3D-0.2.0-win64.zip.sha256` | Attach the matching checksum. |
| `SyPlay3D-0.2.0.md` | Paste the contents into the release description. |

Keep the version section in [CHANGELOG.md](../CHANGELOG.md) self-contained. Packaging copies that section into the description and appends the archive’s SHA-256. Regenerate all three files together if the package changes. The script does not create a tag or publish a release.

## Developer tools

| Program | Use |
| --- | --- |
| `sj3d_engine.exe --outputs` | Read the detected display inventory without changing display modes |
| `sj3d_source.exe --hud --seconds 10 --fps 24` | Feed a short synthetic scene to the renderer |
| `sj3d_engine.exe --signal anaglyph` | Preview a connected source in a desktop window |
| `sj3d_record.exe --every 8 --max 4` | Record a small set of frames locally instead of displaying the game |
| `sj3d_still.exe --game Cyberpunk2077 --signal anaglyph input.sj3d output.png` | Render one recorded frame through the shaders |

The [frame generation lab](../tools/framegen_lab.ps1) writes its report and synthetic frames under `build\FrameGen`. Run the standalone `sj3d_framegen.exe` from the repository root for the same default path.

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
