# Shutter Glasses on Windows

The reference setup uses Sony infrared shutter glasses, a prepared Leap Motion and a 2560 × 1440 OLED running at a fixed 360 Hz. Each eye gets a full-resolution view. The game supplies one picture and its depth. For each beat SyPlay3D takes the newest complete pair it has ready. The renderer centres a smaller game image or crops a larger one. Match the game resolution to the panel for full coverage.

## Set up the display

1. Select the fast monitor as the primary Windows display. Set a fixed refresh rate and disable variable refresh for the game. Use borderless mode. SyPlay3D leaves the primary mode unchanged.
2. With the projector off, aim the prepared Leap at the glasses. The standard tracking firmware cannot drive them, so SyPlay3D prepares the device first. See [Preparing the Leap Motion](#preparing-the-leap-motion).
3. In **SyPlay3D.exe**, choose a game. On the **Screen** page, **hold Ctrl while clicking the 3D format dropdown**. Select **Shutter Glasses · Leap Motion** at the top. You can start from any display. Opening the list normally keeps this option hidden.
4. Click **Play in 3D**. A prepared game can start right away. For a new game, follow the usual preparation or compatibility check. The launcher remembers the output per game. **Use another screen** returns to the display controls.

Start with **60 Hz**, **Brighter** and **Brighter SDR games**. **Brighter** lights each picture for 2 refreshes of the screen, **Less ghosting** for 1.6. These settings follow the glasses from one game to the next. The choice to use the glasses belongs to each game. SyPlay3D interpolation is disabled for this output. **AutoCalibrate** learns game depth independently of glasses timing.

## Optional calibration

**Calibrate the glasses** opens a flashing full-screen card. Check one eye at a time. Aim for white on the left and black on the right. Use **Swap eyes** if reversed, then **−** and **+** to adjust the timing by 0.1 ms until the dark lens lets through as little light as possible.

Choose **Play in 3D** on the card to save the timing and start the prepared game. **Done** saves the timing and returns to the launcher. You can also adjust the glasses during play using the shortcuts below. Choose **Fine tuning…** to open the glasses page inside SyPlay3D. **Back to SyPlay3D** stops any running calibration engine before returning to the main window. Both windows use the same language and timing settings.

| Shortcut | Action |
|---|---|
| Ctrl+Alt+T | Toggle the card in a game or exit the launcher's calibration card |
| Ctrl+Alt+comma / period | Adjust the offset by −0.1 / +0.1 ms |
| Ctrl+Alt+X | Swap eyes |
| Ctrl+Alt+End | Stop the engine |

The overlay hides when the game loses focus. The calibration card can stay visible without a game. If the Leap stops following the display, the presenter returns to a single view. Synchronization resumes after the clock stabilizes. A busy device may already be in use by another player. Close that application and wait for reconnection.

## Compare light and timing

First compare **Brighter** and **Less ghosting**, 2 and 1.6 lit refreshes, at 60 beats/s. Keep the same scene, offset, white level and HDR setting. Try the card for leakage and a fast camera turn for comfort. Check dark details, bright areas and HUD legibility. The maximum lit duration reserves a dark interval for lens switching.

For a blind comparison at 360 Hz, calibrate both rates first. Choose **Fine tuning…** and enable **Blind test**. SyPlay3D randomly assigns 48 and 60 beats/s to A and B. Start and stop the engine in the advanced window for each pass. Select B between passes. **Reveal** displays the mapping and keeps the selected rate.

The Leap needs at least four monitor refreshes per beat. At 360 Hz you have six for a beat at 60 Hz. At 48 Hz you get seven and a half, or fifteen refreshes for two beats. A fractional beat can begin between vertical blanks. Each line receives a share of the light for its lens. The reference screen and Leap share one clock. A projector uses an independent clock and needs drift monitoring.

## HDR and SDR

With Windows HDR on, the engine checks the selected display and requests an FP16 scRGB swap chain. HDR10 is converted from PQ and BT.2020 to linear scRGB. The scene, foreground and background layers, game HUD and both eyes retain floating-point colour. The optional eight-bit AutoCorrect and CUDA repair passes are bypassed for native HDR. An HDR mode change recreates the presenter. If the output refuses HDR, the engine logs the refusal and uses the SDR path.

Only SDR games with a real glasses clock and the normal line-weighted presenter use compensation. Gain is limited to the lower of refreshes per beat divided by lit refreshes, and reported peak divided by Windows SDR white. At 360 Hz, 60 beats/s and 1.6 lit refreshes, 1000 / 280 limits the requested 3.75 to **3.57**. Unknown white or peak, a flat fallback, the test card and HDR games receive no boost. The number describes the requested signal. Panel brightness limiting and the glasses affect what you see.

## Preparing the Leap Motion

Supported: the Leap Motion Controller of 2013 with firmware 1.7.0. Anything else is refused.

- With **Shutter Glasses · Leap Motion** selected, the launcher offers **Prepare Leap Motion…** and shows a warning. Once you accept it for that device, SyPlay3D writes a 9 KB loader to the free firmware slot. It takes about ten seconds. Do not unplug the device meanwhile. Close the Leap Motion software first if it is running.
- The firmware the device runs is not modified. Whatever the free slot held before is erased for good.
- The loader removes its own start mark the first time it runs. Unplug the Leap and it is back on its maker's firmware, with its own software. SyPlay3D prepares it again by itself the next time. The emitter only ever lives in memory.
- The risk: this was proven on one device. If the loader stopped in its very first milliseconds on yours, the Leap would no longer start. Repairing it would mean opening it and rewriting its memory with an SPI clip. You do this at your own risk.
- If a preparation fails, the Leap returns to its maker's firmware by itself within half a minute or so. SyPlay3D then waits for you to ask again. It does the same if a preparation was cut short, by a power cut for instance. If the Leap does not come back, unplug it and plug it in again.
- `leap\<id>\report.txt` in the captures folder says what the PC saw, step by step. It holds no personal data. Send it with a bug report.

`runtime\SyPlayLeap.exe`, run by hand, shows the same warning in a console. The loader and the emitter are built from `firmware/leap`.

## Files and diagnostics

Packaged builds use `%LOCALAPPDATA%\SyPlay3D\captures`, or the existing `SyPlay 3D\captures` folder for a legacy install. Development builds use the checkout's `captures` directory. The emitter ships as `runtime\leap\emitter.img`. A `leap\emitter.img` in the captures folder takes precedence. Each prepared device has its records in `leap\<id>`. Both windows share `shutter.ini`. Calibration is kept separately in `sequential-leap.ini`, `sequential-leap-48.ini` and `sequential.ini` for the projector.

In the Windows ZIP, open PowerShell in the folder containing SyPlay3D.exe and run `Set-Location .\runtime`. These commands run the default setup, the shorter light interval, and a 48-beat comparison without SDR boost.

```powershell
.\sj3d_engine.exe --signal sequential --clock-leap --seq-hz 60 --seq-lit 2 --stats
.\sj3d_engine.exe --signal sequential --clock-leap --seq-hz 60 --seq-lit 1.6 --stats
.\sj3d_engine.exe --signal sequential --clock-leap --seq-hz 48 --seq-lit 1.6 --no-seq-boost --stats
```

Use `--seq-file path` for a separate calibration and `--seq-card` to open directly on the card. A simulated clock (`--clock-simulated 60`) exercises presentation without an emitter. For projector timing use `--screens`, then replace `--clock-leap` and `--seq-hz` with `--clock-screen N` for a separate secondary display. This borrows 1280 × 1470 at 60 Hz and shows black on that display. The engine requests restoration when it exits. Use the Leap path to leave the projector off.

In `engine.log`, distinguish long presentation intervals from late scans reported by DXGI. A wake-up delay can be absorbed by the queue. The presenter groups late scans within 60 ms and logs their QPC time, refresh delay, maximum wait, pending GPU copies and longest `Present` over the last 16 turns. A long `Present` with copies pending means the card served the game first. `before the game on the card: yes (priority 16)` is the line that should prevent it. A superseded pair was ready when a newer pair won. A pair let go could not be submitted. Capture-to-scan uses the timestamp of the original and the first matched DXGI scan. Recent Windows activity is a latency estimate based on a timestamp only. It cannot establish when a game read a control or when a lens opened. A value of −1 means no matching measurement.
