# Testing and reporting issues

Reports from different projectors, TVs and GPUs are especially useful for this beta.

## Before opening an issue

1. Note the launcher version, Windows version, GPU, driver, Steam AppID or non-Steam EXE name, game build and ReShade mode.
2. Run **Test 3D · 10 s** without the game. If you have red/cyan glasses, compare the desktop window with the external display.
3. For an in-game issue, identify a short route or scene that reproduces it. Use **Ctrl + Alt + 0** to compare with the flat image. For yellow objective markers, also try **Ctrl + Alt + M**. For HUD or depth issues, try a short pan and press **Ctrl + Alt + C** while the problem is visible. Include the relevant lines from the text report, such as `Embedded HUD`, `AutoCorrect decisions` or `depth survey`. The companion `.sj3d` file contains the game image and must stay local.
4. Record what you expected, what happened and whether the display returned to its original resolution and refresh rate.

If the problem involves an existing mod or a different ReShade version, list it. Leave the existing installation intact while reporting the conflict.

## What to share

**Export diagnostics** creates a local text file. Review it before attaching relevant lines to an issue. Remove personal identifiers, account names and local paths. Never attach credentials, save files, full game captures, game binaries or third-party DLLs.

## Developing locally

See [Building SyPlay3D](docs/BUILDING.md). For a proposed change, explain the problem and provide a repeatable test. Identify software-only checks and physical display tests separately. For a renderer change, compile and execute the relevant shaders through the native test harness.

Keep the English interface strings and the [French translation](src/launcher/locales/fr.json) in sync. Keep build products, profiles containing personal settings and recorded frames out of version control.
