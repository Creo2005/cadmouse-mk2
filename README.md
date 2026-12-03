# CAD Mouse MK2 — reworked firmware

**English** | [Українська](README.uk.md)

[![Build firmware](https://github.com/Creo2005/cadmouse-mk2/actions/workflows/build.yml/badge.svg)](https://github.com/Creo2005/cadmouse-mk2/actions/workflows/build.yml)

Firmware for the [CAD Mouse MK2](https://github.com/sb-ocr/cad-mouse-mk2) 6-DoF space mouse by sb-ocr,
based on the alternative EKF firmware by [maximweb](https://github.com/maximweb/cad-mouse-mk2) and heavily reworked.
The original projects are no longer developed; this repository continues the firmware.

The mouse enumerates as a **3Dconnexion SpaceMouse Compact** (VID `0x256F`, PID `0xC635`),
so the official **3DxWare** driver picks it up and every CAD program that supports a SpaceMouse works with it.

![Round LCD: home screen](media/round/home_bars.gif) ![Round LCD: settings menu](media/round/menu.gif) ![Round LCD: tesseract screensaver](media/round/saver_tesseract.gif)

The 128x64 OLED version:

![Home screen](media/home_bars.gif) ![Boot](media/boot_animation.gif) ![Calibration](media/calibration.gif)

## What's new compared to maximweb's firmware

- **Round 1.28" color LCD** in the knob cap, or a **128x64 OLED** (SSD1306/SH1106), with a full **settings menu**: speed, response curve, rotation vs translation speed,
  deadzones, smoothing, precision mode, LEDs, screen, screensaver, sleep, language (Ukrainian / English), Info and Diagnostics.
- **9 home-screen views** (bars, 3D cube, joystick, minimal, graph, horizon, radar, gauges, equalizer) and screensavers
  (cube, stars, rain, Life, Lissajous, Matrix, Christmas tree, eyes, tesseract, your own text).
- **4 speed modes** switched by clicking both buttons; **precision mode** by double click.
- **3DxWare host commands**: "LEDs Active" and "Calibrate" from the driver work.
- **Firmware update over the USB serial port** (~7 s, no BOOT button, no bootloader drive).
- Robust **sensor-error recovery** without replugging, burn-in protection, usage counter, factory reset.
- Smoother motion: ported upstream PR #6 (1 ms HID poll) and PR #7 (EKF without backward solve).
- Values tuned for the **printed "spring v3"** knob spring (equal finger force on all 6 axes).
- **Hardware watchdog**: if the firmware ever hangs (either core), the mouse restarts by itself in ~2 s.
- Core 1 sleeps between sensor samples instead of spinning; the OLED bus runs at 1 MHz (shorter stalls of the main loop).
- **Unit tests** of the dipole model, Kalman filter and normalization run on every push.

Changes per version: [`CHANGELOG.md`](CHANGELOG.md). Detailed engineering notes: [`CLAUDE.md`](CLAUDE.md). The original maximweb documentation
(dipole model, EKF, LED codes, tuning guide): [`firmware/README.md`](firmware/README.md).

## Round display

The round **Waveshare 1.28" LCD** (GC9A01, 240x240, color) sits in a new knob cap and replaces the OLED.
Everything is redrawn for a round screen: anti-aliased graphics and text, arcs and rings instead of boxes,
iris and slide animations, up to 60 fps. The pictures below are rendered on the PC from the real firmware
drawing code (see [Rendering the screenshots](#rendering-the-screenshots)).

| Boot | Calibration | Speed modes (click both buttons) |
| :---: | :---: | :---: |
| ![Boot animation](media/round/boot.gif) | ![Calibration](media/round/calibration.gif) | ![Speed modes](media/round/speed_modes.gif) |

**Settings menu** (hold both buttons ~1 s): push the knob forward/back to scroll, left button opens,
twist the knob to change a value, right button goes back.

![Settings menu](media/round/menu.gif)

**9 home views** (Display → Home view), all following the knob live:

| Bars | Cube | Radar |
| :---: | :---: | :---: |
| ![Bars](media/round/home_bars.gif) | ![Cube](media/round/home_cube.gif) | ![Radar](media/round/home_radar.gif) |

![All home views](media/round/home_views.png)

**10 screensavers** (Display → Screensaver):

| Tesseract | Christmas tree | Matrix |
| :---: | :---: | :---: |
| ![Tesseract](media/round/saver_tesseract.gif) | ![Snow](media/round/saver_snow.gif) | ![Matrix](media/round/saver_matrix.gif) |

![All screensavers](media/round/screensavers.png)

In the stars screensaver the stars jump to light speed in the last 3 seconds before the mouse goes to
sleep; the rain screensaver has random lightning.

**Sleep effect** (Display → Sleep effect): the screen goes to sleep and wakes up either as an iris or
like an old CRT TV (the picture collapses into a glowing line, then a fading dot).

| Iris | CRT TV |
| :---: | :---: |
| ![Iris sleep effect](media/round/sleep_iris.gif) | ![CRT sleep effect](media/round/sleep_crt.gif) |

**Theme and wallpapers** (Display → Theme / Wallpaper): dark or light look, and 10 abstract
backgrounds for the home screen and menus (screensavers stay dark). The editor shows each wallpaper
live while you twist through them; the wallpaper is dimmed in the dark theme and pale in the light one
so the text stays readable. Over a wallpaper the menu's selection pill and the pop-up messages are
**liquid glass**: frosted, with a lens-like rim that bends the background and a light highlight.

![Pop-up messages as glass pills](media/round/toasts.png)

![Wallpaper editor](media/round/wallpaper_editor.gif)

![Wallpapers, dark theme](media/round/wallpapers.png)

![Wallpapers, light theme](media/round/wallpapers_light.png)

## Firmware variants

GitHub Actions builds every variant on each push. Ready `.uf2` files:

- **Releases** → https://github.com/Creo2005/cadmouse-mk2/releases (tagged versions)
- **Actions** → the latest run → *Artifacts* (every commit, requires a GitHub login)

| File | Board | Display | Notes |
| --- | --- | --- | --- |
| `cadmouse-RP2350-oled.uf2` | Seeed XIAO RP2350 | 128x64 I2C OLED | Main variant. Also works without the OLED connected (falls back to LED blinks). |
| `cadmouse-RP2350-nodisplay.uf2` | Seeed XIAO RP2350 | none | No display code at all, smaller. Speed = 1–4 green blinks, hold both buttons ~1 s and release = recalibration. |
| `cadmouse-RP2040-oled.uf2` | Seeed XIAO RP2040 | 128x64 I2C OLED | Original board. The OLED gets its own I2C bus (it used to steal the sensor bus). Experimental: not tested on hardware. |
| `cadmouse-RP2350-round.uf2` | Seeed XIAO RP2350 | Waveshare 1.28" round GC9A01 (SPI) | Full UI on the round color screen, CPU at 240 MHz. Needs the new knob cap that holds the display. |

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
pio run -e RP2350_round -t upload      # round LCD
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
| In an editor: push the knob left/right (round LCD: twist the knob) | Change the value |

## Hardware

- Board: **Seeed XIAO RP2350** (pin-compatible with the original XIAO RP2040), sensor PCB of the CAD Mouse MK2.
- OLED 128x64 I2C on its own bus: **SDA = D6, SCL = D7, VCC = 3V3, GND**. Auto-detected at 0x3C/0x3D.
  `OLED_CONTROLLER` in `firmware/include/config.h`: 1 = SSD1306 (0.96"), 2 = SH1106 (1.3").
  The bus runs at 1 MHz (`OLED_I2C_CLOCK`); if the picture is garbled or stays dark, set it to `400000`.
- Round LCD (Waveshare 1.28", GC9A01, SPI1, on the XIAO's back pads): D17 SCK, D15 MOSI, D18 CS, D16 DC, D14 RST,
  D13 backlight, 3V3, GND. The display turns with the knob: leave the wires slack so they don't stiffen the spring.

## CAD models (`cad/`)

`CAD Mouse MK2.step` — the whole mouse in one STEP file (opens in Fusion, FreeCAD, SolidWorks, ...):

- base, sensor board, stem, buttons, knob with the LEDs and diffuser;
- knob springs: **spring v3** (printed, used with this firmware) and the original spring v2;
- both knob caps: the **OLED** cap and the new **round LCD** cap (`Knob LCD Body` + `Knob LCD Cap`, twist-lock)
  with the Waveshare 1.28" display module in place.

## Building

```sh
pip install platformio
pio run -e RP2350             # firmware in .pio/build/RP2350/firmware.uf2
pio run -e RP2350_nodisplay
pio run -e RP2040
pio run -e RP2350_round       # round LCD
```

Settings (LED count, pins, speed gains, spring travel, deadzones, emulated SpaceMouse model) are in
[`firmware/include/config.h`](firmware/include/config.h).

```sh
pio test -e native            # unit tests on the PC (dipole model, EKF, normalization)
```

### Rendering the screenshots

The round-display pictures in `media/round/` are rendered on the PC: `tools/round_sim` compiles the firmware's
drawing code (`firmware/lib/round_display`, Arduino_GFX, the U8g2 fonts) with stubs for the hardware, plays
scripted scenes on a virtual clock and captures what the GC9A01 would receive.

```sh
pio run -e RP2350_round            # once: downloads the libraries
pip install ziglang pillow         # C++ compiler (Zig's clang) + image library
python tools/render_round_media.py
```

**Version and releases.** Commit messages follow [Conventional Commits](https://www.conventionalcommits.org/)
(`feat: ...`, `fix: ...`, `feat!: ...` for breaking changes), and the version comes from them
(see [`CHANGELOG.md`](CHANGELOG.md)):

- a build of release tag `v1.2.0` shows `MK2-v1.2.0` (Info screen, boot animation, `#PING`);
- between releases the build shows the *next* version worked out from the commits since the last tag,
  e.g. `MK2-v1.2.0-dev.3` (3 commits, at least one `feat`); uncommitted changes add a `*`;
- `feat` raises the minor number, `fix` and everything else the patch number, `!` / `BREAKING CHANGE` the major one.

```sh
python tools/release.py next              # next version and the commits it is based on
python tools/release.py changelog         # rewrite CHANGELOG.md (new commits under "Unreleased")
python tools/release.py release --push    # CHANGELOG.md + "chore(release): vX.Y.Z" commit + tag, pushed
```

Pushing the tag makes GitHub Actions build all variants and publish the release with the `.uf2` files and
that version's changelog as the release notes.

## License and credits

- Hardware and original firmware: [sb-ocr/cad-mouse-mk2](https://github.com/sb-ocr/cad-mouse-mk2).
- EKF firmware this work is based on: [maximweb/cad-mouse-mk2](https://github.com/maximweb/cad-mouse-mk2).
- License: **CC BY-NC-SA 4.0** (inherited from the original, see [`LICENSE`](LICENSE)) — non-commercial use only.
- The firmware reuses a 3Dconnexion VID/PID. That is fine for personal use, not for a commercial product.
