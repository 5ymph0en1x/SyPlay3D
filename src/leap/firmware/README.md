# The two programs SyPlay3D gives a Leap Motion

Both are built from the sources in [`firmware/leap/`](../../../firmware/leap/). They are kept here as binaries: the build embeds or ships them byte for byte and never rebuilds them.

| File | What it is |
| --- | --- |
| `leap_slot0-libre.img` | The loader, 8 776 bytes, SHA-256 `dd49f30aa34a68f1c3915fbd9148f62fd5d6581ba412984438561fd62e8c1cf8`. `SyPlayLeap.exe` carries it and writes it to the free firmware slot of the Leap Motion. It takes its own mark off at its first start, so the device is back on its maker's firmware as soon as it is unplugged. |
| `emitter.img` | The emitter. The engine loads it into the memory of a prepared Leap Motion, where it beats the shutter glasses. Nothing of it is written to flash. Shipped as `runtime/leap/emitter.img`. |

`SyPlayLeap.exe` checks the loader's hash against the image it carries each time it starts, and refuses to run if they differ.

Neither file holds code from the chip's maker or from the device's maker. The chip's register definitions come from the headers of [fx3lafw](https://github.com/zeldin/fx3lafw) (MIT licence, see `firmware/leap/tiers/fx3lafw/`).
