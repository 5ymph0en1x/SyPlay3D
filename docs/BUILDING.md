# Building SyPlay3D 0.6.0 on Windows

[Player setup](../README.md#quick-start) · [Architecture](ARCHITECTURE.md) · [Contributing](../CONTRIBUTING.md)

## Tools

- Windows 10 or 11 x64, .NET Framework 4.8 and WPF
- Visual Studio 2022 with Desktop development with C++ and a Windows SDK with C++/WinRT headers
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
2. For offline game preparation and the release ZIP, obtain the unmodified x64 **full add-on support** builds from [ReShade](https://reshade.me/). Put both DLLs in `third_party\reshade`. [Packaging](../tools/package.ps1) checks their exact SHA-256 digests. A different binary will fail validation. `powershell -File tools\reshade_news.ps1` asks GitHub whether a newer ReShade is out. With `ReShade64-6.9.0.dll` kept beside them, the launcher checks also cover the update of games prepared with 0.4.0.
3. For the single Windows archive, supply a native LeiaSR x64 SDK. The tested version is 1.36.2.16664. The SDK root contains `include\sr\weaver\dx11weaver.h`, `lib`, `third_party\OpenCV` and `License.txt`. A development build can omit this adapter. The release includes the adapter and SDK notice. Users with compatible panels install their vendor software separately.

| Tested ReShade runtime | Local file |
| --- | --- |
| Standard, 6.8.0 | `third_party\reshade\ReShade64.dll` |
| Compatibility and Capture only, 6.9.1 | `third_party\reshade\ReShade64-6.9.1.dll` |

Reconfigure after adding headers. Place the LeiaSR SDK under `third_party\leiasr` or pass its root to `build.ps1` with `-LeiaSdk`.

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
pwsh -NoProfile -File .\build.ps1
```

For an external ReShade SDK use the additional CMake argument `-DSYPLAY_RESHADE_DIR:PATH=D:/SDKs/reshade`. This selects the headers and the optional hardware test runtimes. The development launcher and packaging script still read the two DLLs from the checkout's ignored folder.

The add-on target retains its historical name `sylc_jeux3d.addon64`. The launcher installs it as `SyPlay3D.addon64`. Avoid duplicate copies. Rebuild the launcher after changing the add-on so its embedded hash matches. The exact strings in existing installation receipts and calibration file headers are compatibility data.

The path of `pwsh` is stored at configuration. If PowerShell moved since, pass `-DSYPLAY_PWSH:FILEPATH=<path to pwsh.exe>` to CMake once.

## Tests

The portable Windows OCR worker is built as a dependency of the engine. Keep
`sj3d_ocr.exe` next to `sj3d_engine.exe` in the packaged runtime. The helper
uses the Windows recogniser if available. The engine includes a local detector
and can run independently. No helper is installed in the game directory.

Run `sj3d_tests.exe hud_text_ocr_worker` to exercise three separate worker
lifetimes. Set `SJ3D_TEST_OCR=windows` on a machine with recognition languages
to require Windows results. In an isolated test folder without the helper,
set `SJ3D_TEST_OCR=local` to require fallback. The `depth_scene_pass` tests
cover the alternating checkpoints, including eight timings taken from a
real incident, with simulated witness observations.

```powershell
.\build\Release\sj3d_tests.exe --warp
.\build\Release\sj3d_tests.exe --warp embedded_hud
.\build\Release\sj3d_tests.exe --warp depth_order
.\build\Release\sj3d_tests.exe leia_
.\build\Release\sj3d_tests.exe --warp leia_
```

WARP is the software renderer. The native harness includes hardware-only cases in its final count. Look for `NOT DONE` lines. HLSL compiles at runtime, so build success alone does not validate shaders. The default tests need no game captures.

With the capture add-on and both runtimes available, close other instances before exercising the launcher. The checks use disposable game fixtures and a hidden WARP session. The preview option renders the library, output choices, glasses and LeiaSR controls in English and French using test data.

```powershell
.\build\Release\SyPlayTests.exe --integration --preview
.\build\Release\SyPlayOLEDTests.exe --render .\build\oled-pages
```

The launcher build embeds both WPF windows in `SyPlay3D.exe`. The two test executables stay in the development build. Package validation checks the resources in the shipping executable and exercises the advanced glasses dialog in both languages.

To exercise the upgrade path, point `SYPLAY_TEST_030` at an intact copy of the 0.3.0 `SyPlay3D.addon64` before running `SyPlayTests.exe`. The [launcher checks](../tests/LauncherChecks.cs) verify its hash and use a temporary game folder. Leave the variable unset if you do not have that fixture.

To refresh the public screenshots, use the previews in `build\Release`. `launcher-shutter.png`, `launcher-katanga.png` and `launcher-leia-tuning.png` correspond to `shutter.png`, `katanga.png` and `leiasr.png` in [docs/images](images). `launcher.png`, `library.png` and `relief.png` show covers of games named in the README and a made-up folder. Keep real library inventories private.

On a physical GPU, `sj3d_tests.exe autocorrect_bidirectional` checks a moving defect and a depth discontinuity. Check for an unavailable-backend message. `sj3d_tests.exe framegen_nvidia` checks the direction of hardware flow. The optional `sj3d_tests.exe addon` group uses ReShade with synthetic Direct3D applications. No game installation is needed for those tests.

Run `sj3d_tests.exe addon12_depth_queue_early` on a graphics card with the debug layer. The two-plane case must produce a second measured candidate with `early 1`. The stencil-only case must stay excluded. Both cases verify the source markers, the selected depth and the absence of late flat pictures.

See [the decision study](DECISION-STUDY.md) for the passive D3D12 observer, the adjacent-only control and the `--study` journal summary.

Run `sj3d_tests.exe --warp decisions` for the low-contrast, fade, expiry, writer and replay regressions. Use `sj3d_decisions.exe --details engine.log` to compare the decisions at the same probe times. Check the join count and baseline differences. A dark probe accepted during the fade check fails the replay. A shorter retry interval is an opportunity to measure again. Only a new run can show how many displayed frames it saves.

Run `sj3d_tests.exe bridge12_signals` without `--warp` to check the observer on the hardware adapter. The moving-stripe test deliberately matches only the following colour, even though that picture is flat. The paired test compares the geometry result and output pixels with and without observation. The CPU timing line measures grid history and arithmetic only.

To test the incident log on a graphics card, run `sj3d_tests.exe addon12_depth_queue_lifecycle` from the build output directory. The synthetic D3D12 game keeps its texture alive while moving the writer to another thread for 45 pictures. The reader must report a loss and recovery on the same resource.

Run `sj3d_tests.exe --warp` with `side_by_side`, `own_views`, `views_`, `interface_lift` and `steps_` for games that draw both eyes. The pictures are synthetic and no Unreal game is needed. `sj3d_engine.exe --views-of <program>` reads a game’s program without starting it and prints what it found.

Run `sj3d_tests.exe conviction`, `witness`, `steady` and `learned_game` for continuity, depth placement, steady planes and the memory of a game. They need no game and no capture.

Run `sj3d_tests.exe inertia` and `sj3d_tests.exe --warp inertia` for tracking, interruption timing, cuts, HDR and binary reacquisition. The engine enables tracking by default. Use `sj3d_engine.exe --no-inertia` with the usual engine arguments for a control run.

Run `sj3d_tests.exe relief_` for projection, including the isolated-row, group-boundary and diagonal-line checks. The first case compares both eyes in the full and economy modes. Use `sj3d_tests.exe inertia_single_tracking` for the separate case of a failed motion match between measured frames.

Run `sj3d_tests.exe depth_scene_pass` and `sj3d_tests.exe depth_lineage` for interleaved depth sources. On hardware, `sj3d_tests.exe addon12_depth_queue_stamped_scene` checks the same scene under both ReShade versions with an alias barrier before the stamped draw and additional draws after it. Use `sj3d_tests.exe addon12_pool` to check both rotating depth buffers and a deliberately misaligned control.

For a targeted D3D12 check, run `sj3d_tests.exe addon12_depth_queue_competing` from the build output directory with the graphics debug layer installed. The fixture checks the colour and depth markers against each other, even when the busier surface is a decoy. It also checks that automatic geometry records arrive before a pass diary is requested and contain separate scores for both eligible candidates. The saved-copy fixture deliberately misses every eleventh scene copy after warm-up while the decoy remains available. Set `SYPLAY_TEST_RESHADE` to `6.9` or `capture-only` to test the other two modes. A `NOT DONE` message means the fixture did not run.

The optional `SJ3D_STAR_REPLAY` and `SJ3D_PLANET_REPLAY` groups refer to specific private regression fixtures. Leave them unset in a fresh checkout. The synthetic cases include moving text, changing depth, rejected repairs and a moving anomaly that must earn a measured improvement before it can count toward a local preference.

### Reproduce a capture or GPU issue

Start with the smallest test that exercises the failing rule.

~~~powershell
.\build\Release\sj3d_tests.exe --warp capture_guard
.\build\Release\sj3d_tests.exe --warp depth_survey
.\build\Release\sj3d_tests.exe --warp layers_regions
.\build\Release\sj3d_tests.exe --warp bridge12_geometry_log
.\build\Release\sj3d_tests.exe --warp bridge12_lifecycle
.\build\Release\sj3d_tests.exe --warp bridge12_signals
.\build\Release\sj3d_tests.exe --warp game_framegen
.\build\Release\sj3d_tests.exe --warp auto_budget
~~~

For an off-screen 2560 × 1440 test on a physical GPU, run the following in a fresh shell. The bench alternates full and reduced edge processing on the same synthetic frame. It discards the first eight renders and reports the median of twelve valid timings per mode when all queries complete. The last number measures reconstruction alone. The bench waits for timestamp results. The live renderer never waits for them.

~~~powershell
$env:SJ3D_GPU_BENCH = '1'
.\build\Release\sj3d_tests.exe auto_budget_pass_benchmark
~~~

For a live comparison, use the same scene, refresh rate and stereo settings with and without the renderer option `--full-quality`. Compare the `GPU passes` and missed-frame counts. A synthetic timing is not a game frame rate.

## Same pictures as before

After moving code or changing a shared path, compare the pictures with those of an earlier build, byte for byte. A recorded capture is replayed on the software renderer in four ways: one view, two views, two whole views, and one view taken as two. No game is started.

```powershell
pwsh -NoProfile -File .\tools\same_pictures.ps1 -Reference <folder of the earlier build> -Capture <file.sj3d>
```

## Package the Windows release

```powershell
pwsh -NoProfile -File .\tools\package.ps1
Get-FileHash ..\SyPlay3D-Releases\0.6.0\SyPlay3D-0.6.0-win64.zip -Algorithm SHA256
```

The script builds Release, validates the launcher version, checks both official profiles against [their manifest](../profiles/official.txt), extracts the ZIP into a fresh path with spaces and non-ASCII characters, compares hashes and tests the extracted program. The only application at the top level is `SyPlay3D.exe`. Keep `README.txt`, `SHUTTER.md` and the notices alongside it. The renderer, test scene, calibration program, decision replay, adapters, profiles and shaders live under `runtime`. SDK installations, games, test programs, personal settings and recorded frames stay out.

By default the script writes to `..\SyPlay3D-Releases\0.6.0\`, beside the checkout. Use `-Destination` to select another directory. Launcher previews remain in the temporary validation tree under `build`.

| Output | Use on GitHub Releases |
| --- | --- |
| `SyPlay3D-0.6.0-win64.zip` | Attach the tested Windows package. |
| `SyPlay3D-0.6.0-win64.zip.sha256` | Attach the matching checksum. |
| `SyPlay3D-0.6.0.md` | Paste the contents into the release description. |

Keep the version section in [CHANGELOG.md](../CHANGELOG.md) self-contained. Packaging copies that section into the description and appends the archive’s SHA-256. Regenerate all three files together if the package changes. The script does not create a tag or publish a release.

### Distribution checks

The package verifies the hashes of both ReShade DLLs, the two NVIDIA Optical Flow headers and the reviewed LeiaSR SDK notice. The adapter links against the SDK import libraries. The allowlist excludes the Leia runtime and SDK libraries. Preserve the MIT notice and review the separate third-party terms when changing SDKs. Compare the actual SDK files and adapter dependencies before approving a new hash. A notice digest alone cannot establish the binary's provenance.

For a signed build, sign the first-party native files in the release build directory through your signing process. The capture add-on must be signed **before** running the launcher build because its exact digest is embedded into the launcher. Rebuild the launcher with `pwsh -File .\tools\build_launcher.ps1 -Destination .\build\Release`, sign it last and run `pwsh -File .\tools\package.ps1 -SkipBuild -RequireSignature`. This opt-in gate requires a valid Authenticode signature with one common signer for all first-party executables, the adapter and the add-on. It never signs a file, uses a private key or changes ReShade. A signed capture has a different hash. Keep the exact released binary as a fixture for the next upgrade test.

## Developer tools

| Program | Use |
| --- | --- |
| `sj3d_engine.exe --outputs` | Read the detected display inventory without changing display modes |
| `sj3d_engine.exe --outputs --edid` | Append the local display fingerprint and a 3840 × 1080 at 60 Hz availability flag. Keep this output private. |
| `sj3d_engine.exe --signal fsbs` | Borderless 3840 × 1080 window. Add `--fit-desktop` for whole-desktop streaming. |
| `sj3d_engine.exe --signal fsbs --screen 2 --hz 60` | Use an existing 3840 × 1080 timing on secondary screen 2. Verify its number with `--screens` first. |
| `sj3d_engine.exe --signal katanga` | Export a full-size pair on the game GPU and show a mono preview. Start VRScreenCap after the preview appears. |
| `sj3d_tests.exe katanga` and `sj3d_tests.exe full_sbs` | Exercise both outputs without a headset. Repeat each command with `--warp` for the software renderer. |
| `sj3d_tests.exe leia_` | Run D3D11 packing and colour tests with a simulated weaver. A physical panel is needed to assess optical crosstalk. |
| `sj3d_engine.exe --views-of game.exe` | Say whether an Unreal game’s program can draw both eyes. The program is read, never run. |
| `sj3d_engine.exe --leiasr-info` | Check vendor software and display detection before a panel test. |
| `sj3d_engine.exe --signal leiasr --leia-mode panel --leia-strength 1.30 --leia-contrast 0.97 --leia-squeeze 0.95 --leia-lift 0.02` | Try the launcher preset. Mode accepts `panel`, `off`, `static` or `dynamic`. The respective numeric ranges are 0–3, 0.50–1, 0.70–1 and 0–0.10. Omit the tuning options to keep the panel defaults and original image. |
| `sj3d_tests.exe --warp sequential` and `sj3d_tests.exe leap` | Check timing, linear HDR and simulated emitter behaviour. Omit `--warp` for the interactive presentation tests on a real screen. |
| `SyPlayOLEDTests.exe` | Check both languages, UI rendering, settings and journal parsing. The optional `--engine` test briefly shows a full-screen test card. |
| `sj3d_engine.exe --signal sequential --clock-leap --seq-hz 60 --seq-lit 2 --stats` | Start the [shutter output](SHUTTER.md) with a prepared Leap. Add `--seq-card` for the flashing alignment card. |
| `sj3d_source.exe --hud --seconds 10 --fps 24` | Feed a short synthetic scene to the renderer |
| `sj3d_engine.exe --signal anaglyph` | Preview a connected source in a desktop window |
| `sj3d_record.exe --every 8 --max 4` | Record a small set of frames locally instead of displaying the game |
| `sj3d_still.exe --game Cyberpunk2077 --signal anaglyph input.sj3d output.png` | Render one recorded frame through the shaders |

The [frame generation lab](../tools/framegen_lab.ps1) writes its report and synthetic frames under `build\FrameGen`. Run the standalone `sj3d_framegen.exe` from the repository root for the same default path.

The recorder and renderer are alternative consumers of the same stream. The recorder can take over from a running renderer. Keep recordings private. The optional Python utilities `tools/look.py` and `tools/zoom.py` use NumPy and OpenCV.

### Replay depth decisions

The CPU-only target needs no GPU, running game, ReShade installation or display change. From the project root after CMake configuration, run the following in PowerShell.

```powershell
cmake --build build --config Release --target sj3d_decisions
$data = Join-Path $env:LOCALAPPDATA 'SyPlay3D'
if (!(Test-Path -LiteralPath $data)) { $data = Join-Path $env:LOCALAPPDATA 'SyPlay 3D' }
.\build\Release\sj3d_decisions.exe --details (Join-Path $data 'captures\engine.log')
```

The ZIP includes `runtime\sj3d_decisions.exe`. Supply one or more local engine logs. Omit `--details` for one summary per scored session. Redirect output to a text file if needed. Output may include executable names and session timestamps.

| Field | Reading |
| --- | --- |
| First 3/3, 3/4, 3/5 | First probe number reaching three votes in each window. A dash means no decision. |
| Earlier / probes earlier | Count and sum of advances relative to three consecutive votes in sequences confirmed by the recorded sensor. |
| Without confirmation | A simulated quorum in a sequence that ended without recorded validation. Inspect before considering a rule change. |
| Contradicted | A negative vote or orientation switch followed the simulated decision within that sequence. |
| No quorum by recorded confirmation | The rule did not reach three votes before the recorded decision ended the comparison. |
| Early | A V2 probe of an early GPU copy. V1 logs cannot identify these copies. |

Exit codes are 0 for a clean comparison, 1 for no probes and 2 for invalid input, lost measurements or I/O errors. An old log without scores cannot measure the effect of this change. See [the decision contract](ARCHITECTURE.md#replaying-a-decision) before interpreting results.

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
