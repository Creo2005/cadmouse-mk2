# CAD Mouse MK2 — reworked firmware

**English** | [Українська](README.uk.md)

[![Build firmware](https://github.com/Creo2005/cadmouse-mk2/actions/workflows/build.yml/badge.svg)](https://github.com/Creo2005/cadmouse-mk2/actions/workflows/build.yml)

Firmware for the [CAD Mouse MK2](https://github.com/sb-ocr/cad-mouse-mk2) 6-DoF space mouse by sb-ocr,
based on the alternative EKF firmware by [maximweb](https://github.com/maximweb/cad-mouse-mk2) and heavily reworked.
The original projects are no longer developed; this repository continues the firmware.

The mouse enumerates as a **3Dconnexion SpaceMouse Compact** (VID `0x256F`, PID `0xC635`),
so the official **3DxWare** driver picks it up and every CAD program that supports a SpaceMouse works with it.

![Home screen](media/home_bars.gif) ![Boot](media/boot_animation.gif) ![Calibration](media/calibration.gif)

## What's new compared to maximweb's firmware

- **128x64 OLED** (SSD1306/SH1106) with a full **settings menu**: speed, response curve, rotation vs translation speed,
  deadzones, smoothing, precision mode, LEDs, screen, screensaver, sleep, language (Ukrainian / English), Info and Diagnostics.
- **9 home-screen views** (bars, 3D cube, joystick, minimal, graph, horizon, radar, gauges, equalizer) and screensavers
  (cube, stars, rain, Life, Lissajous, Matrix, Christmas tree, eyes, your own text).
- **4 speed modes** switched by clicking both buttons; **precision mode** by double click.
- **3DxWare host commands**: "LEDs Active" and "Calibrate" from the driver work.
- **Firmware update over the USB serial port** (~7 s, no BOOT button, no bootloader drive).
- Robust **sensor-error recovery** without replugging, burn-in protection, usage counter, factory reset.
- Smoother motion: ported upstream PR #6 (1 ms HID poll) and PR #7 (EKF without backward solve).
- Values tuned for the **printed "spring v3"** knob spring (equal finger force on all 6 axes).
- **Hardware watchdog**: if the firmware ever hangs (either core), the mouse restarts by itself in ~2 s.
- Core 1 sleeps between sensor samples instead of spinning; the OLED bus runs at 1 MHz (shorter stalls of the main loop).
- **Unit tests** of the dipole model, Kalman filter and normalization run on every push.

Detailed engineering notes: [`CLAUDE.md`](CLAUDE.md). The original maximweb documentation
(dipole model, EKF, LED codes, tuning guide): [`firmware/README.md`](firmware/README.md).

## Firmware variants

GitHub Actions builds every variant on each push. Ready `.uf2` files:

- **Releases** → https://github.com/Creo2005/cadmouse-mk2/releases (tagged versions)
- **Actions** → the latest run → *Artifacts* (every commit, requires a GitHub login)

| File | Board | Display | Notes |
| --- | --- | --- | --- |
| `cadmouse-RP2350-oled.uf2` | Seeed XIAO RP2350 | 128x64 I2C OLED | Main variant. Also works without the OLED connected (falls back to LED blinks). |
| `cadmouse-RP2350-nodisplay.uf2` | Seeed XIAO RP2350 | none | No display code at all, smaller. Speed = 1–4 green blinks, hold both buttons ~1 s and release = recalibration. |
| `cadmouse-RP2040-oled.uf2` | Seeed XIAO RP2040 | 128x64 I2C OLED | Original board. The OLED gets its own I2C bus (it used to steal the sensor bus). Experimental: not tested on hardware. |
| *round LCD* | Seeed XIAO RP2350 | Waveshare 1.28" round GC9A01 | **Planned.** The mount is designed (see `cad/`), the firmware back-end is not written yet. |

## Flashing

### First time (UF2 drive)

1. Unplug the mouse. Hold the **BOOT** button on the XIAO and plug the USB cable in.
   On a mouse that already runs this firmware: hold **both mouse buttons for 10 s** instead.
2. A drive named `RP2350` (or `RPI-RP2` for RP2040) appears.
3. Copy the matching `.uf2` file onto it. The mouse reboots by itself.
4. On the first start the mouse calibrates itself. **Don't touch the knob** while the LEDs spin blue.

### Updates from source (no BOOT button)

With [PlatformIO](https://platformio.org/) installed and the mouse plugged in:

```sh
pio run -e RP2350 -t upload            # OLED variant
pio run -e RP2350_nodisplay -t upload  # no display
```

The upload goes over the mouse's USB serial port (`tools/serial_update.py`) and takes ~7 s.
Close any serial monitor that holds the port first. If the firmware does not answer, the script falls back to picotool.

## Setup on the PC

1. Install **3DxWare 10** from 3dconnexion.com.
2. Plug in the mouse: Windows shows a *SpaceMouse Compact* plus a `USB Serial Device (COMx)` used for debug output and updates.
3. Axis directions, speed and per-program settings are set in 3DxWare.

## Controls

| Action | Result |
| --- | --- |
| Click both buttons | Next speed mode (50 / 100 / 200 / 400 %) |
| Double click the precision button (set in the menu) | Precision mode on/off |
| Hold both buttons ~1 s | Settings menu (without a display: recalibration on release) |
| Hold both buttons 10 s | USB bootloader (UF2 drive) |
| In the menu: push the knob forward/back | Move through the list |
| In the menu: left button / right button | Open / confirm — back / cancel |
| In an editor: push the knob left/right | Change the value |

## Hardware

- Board: **Seeed XIAO RP2350** (pin-compatible with the original XIAO RP2040), sensor PCB of the CAD Mouse MK2.
- OLED 128x64 I2C on its own bus: **SDA = D6, SCL = D7, VCC = 3V3, GND**. Auto-detected at 0x3C/0x3D.
  `OLED_CONTROLLER` in `firmware/include/config.h`: 1 = SSD1306 (0.96"), 2 = SH1106 (1.3").
  The bus runs at 1 MHz (`OLED_I2C_CLOCK`); if the picture is garbled or stays dark, set it to `400000`.
- Planned round LCD (Waveshare 1.28", GC9A01, SPI1): D17 SCK, D15 MOSI, D18 CS, D16 DC, D14 RST, D13 backlight, 3V3, GND.

## CAD models (`cad/`)

- `CAD Mouse MK2 v21.step` — the full mouse assembly.
- `Waveshare 1.28in Round Display-No Glass.stp` — the round LCD module used to design its mount in the knob cap.

## Building

```sh
pip install platformio
pio run -e RP2350             # firmware in .pio/build/RP2350/firmware.uf2
pio run -e RP2350_nodisplay
pio run -e RP2040
```

Settings (LED count, pins, speed gains, spring travel, deadzones, emulated SpaceMouse model) are in
[`firmware/include/config.h`](firmware/include/config.h).

```sh
pio test -e native            # unit tests on the PC (dipole model, EKF, normalization)
```

**Version and releases.** The version is taken from the git tag: a build of tag `v1.1` shows `MK2-v1.1`,
three commits later `MK2-v1.1+3`, with uncommitted changes a `*` is added (Info screen, boot animation,
`#PING`). To publish a release, push a tag: `git tag v1.1 && git push origin v1.1`.

## License and credits

- Hardware and original firmware: [sb-ocr/cad-mouse-mk2](https://github.com/sb-ocr/cad-mouse-mk2).
- EKF firmware this work is based on: [maximweb/cad-mouse-mk2](https://github.com/maximweb/cad-mouse-mk2).
- License: **CC BY-NC-SA 4.0** (inherited from the original, see [`LICENSE`](LICENSE)) — non-commercial use only.
- The firmware reuses a 3Dconnexion VID/PID. That is fine for personal use, not for a commercial product.
