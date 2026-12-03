# Changelog

All notable changes, generated from the [Conventional Commits](https://www.conventionalcommits.org/)
messages by `python tools/release.py changelog`. Versions follow [Semantic Versioning](https://semver.org/):
`feat` = minor, `fix` and the rest = patch, `!` / `BREAKING CHANGE` = major.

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
