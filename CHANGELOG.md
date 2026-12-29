# Changelog

All notable changes, generated from the [Conventional Commits](https://www.conventionalcommits.org/)
messages by `python tools/release.py changelog`. Versions follow [Semantic Versioning](https://semver.org/):
`feat` = minor, `fix` and the rest = patch, `!` / `BREAKING CHANGE` = major.

## v1.2.1 - 2026-12-29

### Bug fixes

- stop the mouse from waking up by itself ([6958a01](https://github.com/Creo2005/cadmouse-mk2/commit/6958a01f8566904fe43304ca5a7ddfd88b7fe3c7))
  - a wake-up needs the same sensor axis off its baseline in 3 samples in a row; one corrupted sample was enough before
  - the sleep baseline is taken from 3 agreeing samples
  - only the knob and the buttons wake the mouse, a HID report sent during sleep no longer does
  - #STATE prints the wake-up count, the last cause and the ignored glitches
  - unit test for the wake detector

## v1.2.0 - 2026-12-04

### Features

- slide toasts in and out from the bottom with an overshoot ([81a4fc3](https://github.com/Creo2005/cadmouse-mk2/commit/81a4fc33a1d8fa9272c64407b7f27bd164f4febb))
- changelog and versions from Conventional Commits ([78489c7](https://github.com/Creo2005/cadmouse-mk2/commit/78489c7f0836723770b95e0b6bbc73f2a4385041))
  - tools/versioning.py: next version from the commits since the last tag (feat = minor, fix and the rest = patch, ! / BREAKING CHANGE = major)
  - tools/release.py: next, changelog, notes <tag>, release [--push]
  - firmware version between releases = next version + -dev.N (MK2-v1.2.0-dev.3)
  - CHANGELOG.md generated from the history; the GitHub release job uses the version's changelog section as the release notes

### Bug fixes

- start calibration from 3DxWare's Calibrate instead of flooding LED toasts ([d530e5c](https://github.com/Creo2005/cadmouse-mk2/commit/d530e5c88816569337c8853bb6fd630cac38cf40))
  - 3DxWare's Calibrate only blinks the LED (report 4 every 250 ms for ~4 s); 4 toggles within 2.5 s now start the device calibration
  - an LED state from 3DxWare is applied and toasted only after it is steady for 800 ms
  - #HOSTLOG serial command prints the last 48 host SET/GET reports

## v1.1 - 2026-12-03

### Features

- round color LCD build with full UI, themes and wallpapers ([27678bd](https://github.com/Creo2005/cadmouse-mk2/commit/27678bd3b8fedc9e25d19de115f37e9a121bf55a))
  - RP2350_round: Waveshare 1.28" GC9A01 display in a new knob cap, DMA band renderer, anti-aliased graphics and fonts, 9 home views, 10 screensavers, wheel menu, editors, calibration and boot animations, iris / CRT sleep effects
  - dark / light theme and 10 procedural wallpapers with a live editor; liquid-glass menu pill and pill-shaped glass toasts
  - screensaver updates: light-speed stars before sleep, lightning in the rain, smoother Life
  - PC renderer (tools/round_sim) for the README screenshots and GIFs
  - CAD: single updated assembly STEP with the round LCD cap and spring v3
  - README: round display section, theme / wallpaper gallery, sleep effects, toasts

### Bug fixes

- stop the cube home view from leaving a frozen copy behind ([bfc83ac](https://github.com/Creo2005/cadmouse-mk2/commit/bfc83acda2b0bbfff8c643d007fac713fe1d0020))

### Other changes

- Watchdog, RP2040 OLED bus fix, 1 MHz OLED, core 1 WFE, git version, unit tests ([718b093](https://github.com/Creo2005/cadmouse-mk2/commit/718b093a1c2efb269deddfc6a50704b639c4a8de))
  - Hardware watchdog (2 s) fed while core 1 keeps up; paused around the calibration fit, serial firmware update and menu reboot; #STATE shows wdt_reboot
  - RP2040: the OLED gets its own I2C0 bus (Wire1) through a custom U8g2 byte callback; the stock HW_I2C driver re-routed the sensors' Wire to D6/D7
  - OLED_I2C_CLOCK 1 MHz (was 400 kHz): shorter main loop stalls per page
  - Core 1 sleeps with WFE between samples instead of spinning (SEV on publish)
  - FIRMWARE_VERSION from git describe (tools/git_version.py), CI fetches tags
  - Unit tests on the PC (pio test -e native): dipole model, Jacobian, EKF convergence, NaN rejection, normalization; run in GitHub Actions
  - main.cpp: watchdog, fs_migration, USB DFU wrap, lite profiler moved to own files

## v1.0 - 2026-11-29

### Other changes

- **ci:** update actions to current major versions ([5b3517c](https://github.com/Creo2005/cadmouse-mk2/commit/5b3517c6fd525300d5910c5d7249327fc4b530d1))
- CAD Mouse MK2 reworked firmware, CAD models, CI builds ([bc9b2f4](https://github.com/Creo2005/cadmouse-mk2/commit/bc9b2f47d0e3846fe2e3cace8d48d266f534ba40))
