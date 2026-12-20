# Testing and reporting issues

If the orange ball came out in front of the blue one, we would like to know what you plugged in. If the blue one came out in front, we would very much like to know what you plugged in.

## Before opening an issue

1. Note the launcher version, Windows version, GPU, driver, Steam AppID or non-Steam EXE name, game build and ReShade mode.
2. Run **Test 3D · 10 s** without the game. If you have red/cyan glasses, compare the desktop window with the external display.
3. For an in-game issue, identify a short route or scene that reproduces it. Use **Ctrl + Alt + 0** to compare with the flat image. For yellow objective markers, also try **Ctrl + Alt + M**. For HUD or depth issues, try a short pan and press **Ctrl + Alt + C** while the problem is visible. Include the relevant lines from the text report, such as `Embedded HUD`, `AutoCorrect decisions` or `depth survey`. The companion `.sj3d` file contains the game image and must stay local.
4. Record what you expected, what happened and whether the display returned to its original resolution and refresh rate.

If the problem involves an existing mod or a different ReShade version, list it. Leave the existing installation intact while reporting the conflict.

## Which picture reached which eye?

Use the [display report](.github/ISSUE_TEMPLATE/display_report.yml) for a working setup too. Give the model, connection, resolution and refresh rate. Tell us what happened in the ten-second test and what changed once the game took over.

| Output | The detail that helps |
| --- | --- |
| Full-SBS | Which app took the picture? Did it capture one window or the whole desktop? For XR glasses, did Windows offer 3840 × 1080 at 60 Hz? |
| Katanga | Name the reader and version. Did it see both eyes after the one-eye preview appeared? Were both programs on the same GPU? |
| Shutter Glasses | Give the monitor refresh, glasses and emitter, 48 or 60 beats/s, lit refreshes and Windows HDR state. Did the [card](docs/SHUTTER.md#optional-calibration) give white on the left and black on the right? |
| LeiaSR | Give the panel and software version, **Panel + image** or **Image only**, and what changed on the same bright edge with **Ctrl+Alt+G**. Did the desktop go back to 2D? |

## What to share

**Export diagnostics** creates a local text file. Review it before attaching relevant lines to an issue. Remove personal identifiers, account names, local paths and display fingerprints. Never attach credentials, save files, full game captures, game binaries or third-party DLLs.

## Developing locally

See [Building SyPlay3D](docs/BUILDING.md). For a proposed change, explain the problem and provide a repeatable test. Identify software-only checks and physical display tests separately. For a renderer change, compile and execute the relevant shaders through the native test harness.

Keep the English interface strings and the [French translation](src/launcher/locales/fr.json) in sync. The [advanced glasses pages](src/oled/Texts.cs) carry both languages together. Keep build products, profiles containing personal settings and recorded frames out of version control.
