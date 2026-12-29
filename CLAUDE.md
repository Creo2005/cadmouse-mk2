# CAD Mouse MK2 (maximweb) – local rework

3D mouse on a Seeed XIAO RP2350 that enumerates as a 3Dconnexion SpaceMouse Compact
(VID 0x256F / PID 0xC635) so the official 3DxWare driver picks it up.

## Build / flash

- PlatformIO project at the repo root (`platformio.ini`), sources in `firmware/`.
- **Display build variants** (`DISPLAY_TYPE` in config.h, set per env; `OLED_ENABLED` is derived from it):
  `pio run -e RP2350` = `DISPLAY_OLED_12864` (default, settings menu), `pio run -e RP2350_nodisplay` =
  `DISPLAY_NONE` (no OLED code at all, ~263 KB vs ~362 KB: speed as 1-4 green blinks, hold both
  buttons ~1 s + release = recalibration, sensor error = red spinner). `DISPLAY_ROUND_GC9A01` (2) is
  reserved for the Waveshare round LCD: config.h stops with `#error` until the back-end exists, and a
  commented `[env:RP2350_round]` waits in platformio.ini. Envs share `[rp2350_common]` and each sets
  DISPLAY_TYPE once (overriding a base -D gave "redefined" warnings). main.cpp always includes
  `oled_display.h` (shared enums); only the `oledDisplay` object and its calls are
  `#if OLED_ENABLED`. Build both variants after display-related changes.
- Build + flash: `~/.platformio/penv/Scripts/pio.exe run -t upload` (env `RP2350`). Upload is
  `upload_protocol = custom` → `tools/serial_update.py`: **firmware update over the USB serial port**
  (`serial_update` in main.cpp: `#FWUPDATE <size> <md5>`, gzipped image in 4 KB blocks acked with `#K`,
  `Updater` stores it in LittleFS, `rp2040.reboot()`, the core's OTA loader installs it; ~7 s). No
  ROM bootloader involved. Falls back to picotool when the device is in the bootloader or the
  firmware doesn't answer `#PING`. `#FILES` lists LittleFS contents. The command line works from
  PuTTY: echo, backspace, CR/LF/CRLF, case-insensitive, `#` optional, unknown -> command list.
  Replies are dropped while the terminal doesn't assert DTR (TinyUSB CDC). `#STATE` prints state, sensor read
  status (bit n = sensor n+1 failed), free heap, uptime, fault start ms / shown, last OLED status
  (`OledDisplay::Status` index: 0 starting, 1 running, 3 sensor error).
- Sensor error recovery (`HallSensorController::begin` on reconnect): frees the TLx493D library's
  allocations (it mallocs per init – a reconnect loop used to exhaust RAM and freeze), holds SDA/SCL
  low 50 ms with the sensors off (else they stay powered via the pull-ups, keep their old I2C address
  and the re-init collides), SENSOR_ERROR restores the sleep clocks first; RUNNING has a 1 s start
  grace for the filtered-data timeout. Faults during RUNNING/SLEEP are retried quietly
  (`begin/update/end_sensor_fault`, `StateMachine::set_sensor_error_quiet`): screen and LEDs keep their
  state and only show "Sensor error" + red spinner after `SENSOR_ERROR_SHOW_DELAY_MS` (3.5 s); a fault
  from SLEEP goes back to SLEEP after recovery, one from RUNNING resumes without the green blink.
  While recovering quietly the home screen blinks a 2x2 dot in the very top right corner
  (`OledDisplay::setRecovering`, 400 ms, only that 8x8 tile is re-sent). `#SENSOROFF` (serial test
  command) cuts the sensors' power to trigger a real fault: recovery takes ~1.2 s, heap stays constant
  (the library's `init()` also leaks its board-support object; `begin()` frees it before `deinit()`). Seen once: error during sleep, stuck on "Запуск..." until replug. 20/20 updates OK through the
  user's external hub, where the ROM bootloader path failed ~1 in 5.
- LittleFS is 768 KB (0x1013F000-0x101FF000; was 64 KB at 0x101EF000). `fs_migration::run()` copied
  the old files once on first boot (old FS lies inside the new one; mounted read-only first).
  At start-up `firmware.bin` / `otacommand.bin` (finished OTA) are deleted.
- A serial logger holding COM8 blocks the upload – stop it first. The mouse must be plugged in.
- Flashing through the user's external hub (USB 214B:7250, cheap chip) can leave the port in
  "Device Descriptor Request Failed" (code 43) until the hub is reset; PC case ports are fine.
  Mitigations: `HIDController::begin` stays detached 500 ms (was 10 ms), and the upload "touch 1200"
  goes through `__wrap__Z21TinyUSB_Port_EnterDFUv` (linker `--wrap` in platformio.ini): disconnect,
  300 ms, then `reset_usb_boot`. Test: before 1 failure in 2 flashes, after ~1 in 5-7.
  `tools/usb_flash_stress.py` (touch -> bootloader -> load -> firmware, timed) shows every failure is
  the chip's ROM bootloader not enumerating through this hub; load and firmware restart never fail.
  A 1.5 s gap before the jump didn't help (ROM-side, like RP2040-E5) – kept at 300 ms.
  Reset the hub without reboot (admin): `Get-PnpDevice -PresentOnly | Where-Object InstanceId -like
  'USB\VID_214B&PID_7250*' | ForEach-Object { pnputil /remove-device $_.InstanceId }; pnputil /scan-devices`
- The firmware is a heavily diverged rework of upstream `maximweb/cad-mouse-mk2`: port upstream
  PRs by hand, never merge. Already ported: PR #6 (no fixed HID report interval, 1 ms poll) and
  PR #7 (EKF without backward solve) – they fixed the "discrete"/steppy motion.
- **GitHub**: https://github.com/Creo2005/cadmouse-mk2 (public, CC BY-NC-SA 4.0 from maximweb). Actions
  (`.github/workflows/build.yml`) builds RP2350, RP2350_nodisplay, RP2040, RP2350_round on every push and
  runs the unit tests; a `v*` tag publishes a release with the .uf2 files. STEP models live in `cad/`.
- **Firmware version** comes from git + Conventional Commits (`tools/versioning.py`, used by the
  `tools/git_version.py` pre-script): release tag -> `MK2-v1.2.0`; otherwise the next version from
  the commits since the last tag + `-dev.N` (`MK2-v1.2.0-dev.3`); `*` = uncommitted edits. Bump: `!` /
  `BREAKING CHANGE` major, `feat` minor, anything else patch. Old tags `v1.0` / `v1.1` = x.y.0.
  config.h only has a fallback for builds outside git.
- **Releases / changelog**: `python tools/release.py next | changelog | notes <tag> | release [--push]`.
  `release` regenerates `CHANGELOG.md`, commits `chore(release): vX.Y.Z` (left out of the changelog),
  makes an annotated tag; pushing the tag lets CI build and publish the release with
  `release.py notes` as the body. Commit messages must stay Conventional (others land in "Other changes").
- **This folder is a git checkout** of github.com/Creo2005/cadmouse-mk2 (`main`, since 2026-12-03).
  Repo-local identity `Creo2005 <Creo2005@users.noreply.github.com>` (matches the history; keeps the
  personal email out of the public repo).
- **Unit tests** (`pio test -e native`, `firmware/test/test_filter`): dipole model (all axes react,
  analytic translation Jacobian vs central difference), EKF converges to a static pose from the
  model's own readings (error ~1e-6 mm), NaN readings rejected, normalization deadzone/range. Built
  on the PC with a stub `firmware/test/stubs/Arduino.h`; only `lib/filter` is compiled there.
- **Watchdog** (`src/watchdog.*`, `WATCHDOG_TIMEOUT_MS` 2000, 0 = off): started at the end of setup(),
  fed at the top of loop() only while `CoreMailbox::core1Responsive()` (core 1 took a sample within
  `WATCHDOG_CORE1_STALL_MS`, or is sleeping / has nothing to do). Paused around the calibration fit,
  the serial firmware update (re-armed in `fail()`) and the menu reboot. `#STATE` prints
  `wdt_reboot=1` after a watchdog reset (`watchdog_enable_caused_reboot()`, not set by rp2040.reboot()).
- **Wake from sleep** (`lib/filter/wake_detector.h`, used by `SleepController`): the same sensor axis must be
  >= `SLEEP_WAKE_THRESHOLD` off the baseline in `SLEEP_WAKE_CONFIRM_SAMPLES` (3) samples in a row (50 ms apart
  once the first one is seen), the baseline needs 3 agreeing samples too. Before, one corrupted sample
  woke the mouse. Buttons wake by their physical state; HID reports no longer count (a pending one sent on
  USB resume could wake it). `#STATE` prints `#SLEEP wakes= last=motion|button rejected= delta= (x100) axis=`:
  check it if the mouse still wakes by itself. The cause was found in the code, not caught on the device.
- **Core 1 waits with WFE** (`CoreMailbox::waitForWork()`) instead of spinning when there is no new
  sample; `publishRaw`, `setCore1Sleeping` and `requestFilterReset` send SEV.
- **OLED bus**: `OledDisplay` uses its own U8g2 byte callback on `g_oled_wire` (RP2350: Wire = i2c0;
  RP2040: Wire1 = i2c0, because there Wire = i2c1 is the sensor bus – the stock U8g2 HW_I2C driver
  re-routed the sensors' Wire to D6/D7). Clock `OLED_I2C_CLOCK` = 1 MHz (was 400 kHz; a page took
  ~2.4 ms, now ~1.2 ms). Not yet confirmed on the user's module: if the picture is garbled, 400000.
- main.cpp split so far: `watchdog.*`, `fs_migration.*`, `usb_dfu.cpp` (the EnterDFU wrap),
  `lite_profiler.*`. The menu/settings code is still in main.cpp (one anonymous namespace, tightly
  coupled to the loop) – split it when the round display back-end is written.

## Mechanics: knob spring v3 (in use)

- Goal was equal finger force on all 6 axes (spring v2 in ABS made pushes ~6x heavier than tilts).
- "spring v3" component in Fusion design "CAD Mouse MK2 v32/v33", inside Knob (Assembly), same
  holes/ring/bosses as v2 (v2 is hidden, not deleted). Leg layout: radial spoke at 226° → arc at
  r15 to 265.5° (w 0.8) → U-link at 264° → arc at r17.2 218.5°–265.3° (w 0.6); legs 2 mm tall,
  ring/bosses/hub 4 mm, fillets 0.4 mm.
- Real knob outer radius is ~23–25 mm (Fusion bounding box of 35 mm is loose). With R≈24, v3 +
  the current travel values give ~1.2 N full scale on all axes.
- Steel keyboard-spring version was designed and then dropped: inside the knob the ring radius is
  limited to ~16–17 mm (knob inner wall r~18), so it can't beat v3; outside needs a visible collar.
- Spring-specific firmware values must only be flashed after the matching spring is fitted
  (v3 values on a v2 spring caused heavy drift).

## Firmware tuning for spring v3 (`firmware/include/config.h`)

- `NORMALIZATION_X/Y_MAX/MIN 0.7`, `NORMALIZATION_Z_MAX 0.45`, `NORMALIZATION_Z_MIN 0.45`,
  `DEADZONE_TRANSLATION_THRESHOLD 0.12`. Spring v2 values (X/Y 1.1, Z 0.65/0.95, deadzone 0.075)
  are kept in a comment.
- `CALIBRATION_FIT_RZ_MIN/MAX ±3°` (was ±1°): v3 rests ~1.7° twisted; with ±1° the fit was
  rejected and the old calibration stayed active, which looked like Z drift.
- `DEBUG_POSE_SERIAL 1` streams raw/corrected pose over COM8 as integers (µm / mdeg; printf has no
  float support). `DEBUG_CALIBRATION_SERIAL`, `DEBUG_HID_COMMANDS_SERIAL` for the other debug output.

## Features added in this rework

- **3DxWare host commands** (`HID_HOST_COMMANDS_ENABLED`): LED output report ID 4 ("LEDs Active")
  and vendor feature reports 5..19; "LEDs Active" and "Calibrate" from 3DxWare work. Logged with
  `#HOSTLOG` (last 48 SET/GET transfers): 3DxWare's "Calibrate" sends no command of its own, it only
  blinks the LED (report 4 toggled every 250 ms for ~4 s, then 01). main.cpp applies / toasts an LED
  state only after it is steady for 800 ms, and 4 toggles within 2.5 s start the device's own
  calibration (CALIBRATE_COLLECT, at most once per 20 s). The 3DxWare
  speed/reverse sliders are driver-side only (stored on the PC under
  `%APPDATA%\3Dconnexion\3DxWare\Cfg`); the device cannot read or write them.
- **Buttons**: single presses are held back 60 ms (`BUTTON_CHORD_WINDOW_MS`) to detect both-button
  chords; chords never reach the host.
  - Single chord click → cycle speed mode 1/2/3/4 (gains 0.25/0.5/1.0/2.0, shown as 50%/100%/200%/400% relative to `SENSITIVITY_PERCENT_REF` = mode 2; default 3), immediately. `SENSITIVITY_MODE_COUNT` (4) drives the cycle, the Speed editor and the chevrons/bars (home: 4 chevrons 8 px wide, pitch 9; minimal view centered x 34..93; editor bars x 30..97, heights 4/7/10/13).
    Gain is applied in `HIDController::makeReportAxes`; stored in LittleFS `/sensitivity.bin`.
  - Long hold (~1 s) → settings menu on the OLED (without an OLED: recalibration on release);
    10 s hold → USB bootloader.
- **OLED** 128x64 SSD1306 (`OLED_CONTROLLER 1`) on its own I2C0 bus: SDA = D6/GPIO0,
  SCL = D7/GPIO1, 3V3. U8g2 library, module `firmware/lib/oled_display`. Home screen has no header (full
  screen): big speed mode digit + four ">" chevrons (filled = active level, `draw_step_chevrons`) + speed in % on the left, live bars for all 6 axes in 10-px rows on the
  right (only a changed row's 2 pages are re-sent, ~5 ms each) and status, redraws only on change, plays a CRT switch-off animation (`POWER_TRANSITION_MS`, 1 s; 2 s felt too slow) (`drawCrtOffFrame`; contrast fading looked steppy)
  while the LEDs fade over the same time (gamma-corrected); on wake the same animation runs in reverse and the LEDs
  fade in in parallel, and turns off in SLEEP and while USB is suspended. The user's module
  is now single-color white (`OLED_TWO_COLOR 0`, boot animation uses the full screen); the old one was
  two-color (rows 0..15 yellow) – `OLED_TWO_COLOR 1` keeps the boot animation in rows 16..63.
  Green LED mode blinks are only a fallback when no OLED is detected.
- **Animations** (`oled_display.cpp`): settings sheet slides up from the bottom on open and down on
  close (`composeSlide`, 187 ms); the menu focus stripe slides / list scrolls by pixels (XOR stripe,
  110 ms); speed mode digit on the home screen morphs (scanline-run interpolation, `morph_*`); editor
  values are NOT animated (the morph hid values while scrolling fast – removed on request); speed step bars fill/empty in turn on the home screen and in the Speed editor.
- **Settings menu** (long press both buttons): push the knob forward/backward to move through the list
  (`MENU_NAV_SIGN`), left button opens a full-screen editor where pushing the knob right/left changes the value
  (`MENU_EDIT_SIGN`); the editor stops at the first/last value (no wrap-around); left = confirm, right = back/cancel. No motion or buttons reach the host while
  it is open, and the device doesn't sleep. Items: calibrate (first, so it is reachable without
  moving the knob – the cursor ignores the knob until it has been centered once), Speed, LEDs submenu (color, brightness or off,
  motion glow color or off), screen brightness, boot animation, sleep timeout, menu auto-close
  timeout (10 s..2 min/never, default 30 s), language, Info screen, Reboot submenu (restart / USB flashing mode). No Back/Exit rows:
  the right button goes back / closes the menu. Info screen (scroll with forward/backward push, any
  button returns): `FIRMWARE_VERSION`, build date, USB VID:PID, chip/clock, temperature, free RAM, uptime,
  usage time, calibration, speed. Usage time ("Наробіток") = knob deflected outside the menu + `USAGE_DEBOUNCE_MS` (10 s)
  before/after each movement, stored in LittleFS `/usage.bin` (saved when idle with >=1 min unsaved, and
  before a menu reboot). Calibration starts after a 3 s hands-off countdown.
  Long press both buttons inside the menu also starts calibration (on release). Menu clicks act on
  button release and are ignored when both buttons were involved.
  Settings in LittleFS `/settings.bin` (struct `UserSettings`, version 4; older versions are
  migrated by stored size).
- **Response submenu** (Відгук/Response): curve (power 1/1.5/2/3, default 1.5), rotation speed vs
  translation (50..200% in 1% steps, default 115%; holding the knob in the editor speeds up for
  ranges > 20 options; `ROTATION_GAIN` is applied in `HIDController::makeReportAxes`
  on top of the speed mode gain – applying it before the speed gain capped rotation at 50% in mode 2), deadzone push
  (6..20%, default 12%) and tilt (4..15%, default 7.5%), smoothing (EKF process noise 0.4/1.0/2.5;
  a change re-initializes the filter), precision button (off/left/right) + precision speed (5..95%, default 25%):
  a double click on that button toggles precision mode (speed x precision %, home screen shows the
  effective % inverted); a single click on it reaches the host as a short tap after the 350 ms
  double-click window, holding it is not forwarded. These are `g_rt_*` runtime values
  behind the `DEADZONE_*`, `RESPONSE_CURVE_POWER`, `EKF_PROCESS_NOISE_STD` macros (defaults =
  `*_DEFAULT`); `UserSettings` v14 (sleep / saver became minute values in v11, saver_theme v12, saver_text v13, saver_led v14) (v6 stored the rotation as a table index, migrated on load).
- **Diagnostics** list (no submenu – the user rejected a separate Sensors/Center submenu): first row
  "Центр/Center >"; in the list left = open Center, right = back to the menu; leaving Center returns
  to the list. Center = `center_draw` / `OledDisplay::drawCenter`: top-view x/y plot (crosshair = calibrated center, XOR "+"
  = real rest center = `RestOffset` offset, dot = live pose before the correction = `g_dbg_raw_pose`,
  now always written by core 1) + z bar, X/Y/Z/|d| of the rest center in um, auto scale ±100..5000 um,
  refresh 30 ms (~30 fps; 150 ms looked choppy), any button goes back. The "Center" row is drawn
  selected via `drawInfo(..., highlight)` (inverted stripe). Plot +y is drawn up; axis signs not verified on the device.
- **Diagnostics** sensors screen: raw sensor values, noise (EMA std), RestOffset zero (um / mdeg),
  filter rate, calibration fit error. Calibration fit RMS + usage time at calibration are stored in
  `/calinfo.bin`; Diagnostics shows the error as % of the rest field + raw value, e.g. "6.6% (2.74)" (field
  stored in calinfo since this change; older files use the live field); Info shows the rating by percent
  (good < 10 < fair < 20 < poor; a normal calibration on the user's mouse: 2.74 at a ~41 field) and
  usage since calibration. Auto re-zero already existed (`RestOffset`); a separate temperature
  model was not added because RestOffset removes slow drift whenever the knob is at rest.
- **Factory reset** (Reboot submenu, asks Yes/No): deletes settings, speed, usage, calibration and
  calinfo, restarts.
- **Display submenu** (Екран/Display): screen brightness (10 levels, contrast 26..255 in 10 % steps,
  minimum 1 = still lit; `UserSettings` v15 maps the old 5 levels to the nearest new one), home view (`OledDisplay::Layout`: bars /
  3D cube mirroring the knob / joystick square + Z bar + rotation dials / minimal big speed % / graph = 3.5 s history of push & tilt
  strength / horizon = attitude indicator / radar / gauges = two dials / equalizer with peak hold),
  Screensaver submenu (`PAGE_SAVER`: Delay, "Підсвітка/LEDs" = LEDs during the screensaver on / breathing / off
  (`UserSettings::saver_led` v14, default breathing; `LEDController::set_saver_led`: off fades out over 1 s;
  off/breathing win over a re-set of the running light; 3DxWare's repeated "LEDs Active" command is only
  applied on a change – re-applying it every time flashed the LEDs through the screensaver;
  grayed out like the themes while there is no screensaver), divider, the theme rows directly, then divider + Text row
  when the Text theme is selected; theme/text rows grayed out while Delay is off). Back navigation uses
  `page_parent()` and a per-page `back_cursor`. (`PAGE_THEMES` / `MENU_SAVER_THEME` are unused now.)
  Screensaver themes:
  cube, stars, rain, Conway's life with reseed when stalled, Lissajous, Text, Matrix-style falling
  katakana + digits (`u8g2_font_b10_t_japanese1`, mirrored per cell like in the film, ~24 KB flash; 16 streams (7-16 chars) of 8 x 10 px cells scrolling pixel by pixel, bold head, plain characters (no fading: SSD1306 is 1-bit; a checkerboard and flicker-based fading
  were both tried and rejected by the user as looking like a broken screen), 25 fps at 400 kHz, katakana + Latin + digits + signs – U8g2 has
  no half-width katakana), snow piling up around a Christmas tree (`draw_xmas_tree`: 3 tiers with dark separator lines, blinking ornaments, twinkling star) plus a tiny Santa sleigh with 2 reindeer (`draw_santa`) crossing the sky behind it every 15-45 s (random height and direction), eyes (desk-buddy style: 7 expressions eased between, random change every
  1.5-5 s with a random glance, random blink every 2.5-6.5 s), tesseract (4D hypercube turning in
  the XW + ZW planes, 4D -> 3D -> 2D perspective; round: hue by w, depth shading, front glow, 8.6 ms
  per frame); selected theme marked with a check mark at the right end of the row (`MENU_ROW_CHECKED`,
  round: `check_mark` at x 184.5 = same margin to the pill's top, bottom and right end; drawn along
  its path in 260 ms when it moves to another row, the old one erases backwards: `m_chk_*`,
  `checkLevel`, snaps on another screen; the calibration result check / cross draws the same way,
  `path2` / `stroke`, 120 ms delay + 420 ms); grayed out without a screensaver).
  Stars: in the last `SAVER_HYPER_MS` (3 s) before sleep the stars accelerate to light speed (long
  bright streaks; main.cpp calls `setSleepIn(ms left)` every RUNNING loop, 0xFFFFFFFF = not counting:
  menu open / sleep never; not in previews). Rain: random lightning bolt every 8-25 s (round: jagged
  main stroke + 1-2 branches with glow over the sky flash, `bolt_make`; OLED: 2-px line + branch, on
  60 ms / off 70 ms / on 300 ms). Life on the round display: 60x60 grid, 4 px pitch, AA dots that grow
  / shrink over ~170 ms, glow on young cells, hue by age + distance from the center, dying cells
  cool to blue, faint petri-dish dot grid; generation computed in place with two row buffers. With the
  Text theme selected the list shows a divider + "Текст/Text" item: character editor (left/right =
  cursor, forward/back = character, up to 12 chars: Latin, Ukrainian without ґ, digits, basic signs;
  stored as UTF-8 in `UserSettings::saver_text`, default "MK2", drawn with the 10x20 Cyrillic font), screensaver (dimmed, LEDs breathe 0..50% of LED_BRIGHTNESS over 4 s via
  `LEDController::set_breathing`; timeout off / 1..60 min, default 1 min; off = the home screen only
  dims after `OLED_DIM_AFTER_MS`). Sleep timeout: 30 s, 1..60 min (1 min steps), never. Screensaver
  max = sleep - 1 min (60 with never); sleep <= 1 min disables it (menu row grayed out,
  `menu_item_disabled`); shortening sleep clamps the screensaver to the new max, sleep timeout, menu auto-close, boot animation. Cube/joystick/... views
  are rendered on change (graph and equalizer peaks keep animating until they settle) (max 25 fps) and streamed one 8-px page per call (~2.4 ms) so HID isn't
  blocked. Cube axis mapping/signs are a best guess – ask the user if a direction looks inverted.
- **Previews** (hold left alone ~1 s, `list_left_since_ms`): in the Screensaver submenu → full-screen
  preview of the row's theme (or the selected theme on Delay/Text), normal brightness, LEDs breathe,
  any button or a clear knob push ends it (`OledDisplay::startSaverPreview` / `saverPreviewFrame` /
  `endSaverPreview`). On the Home view row or in its editor → the home screen in that layout with live
  axes (`startHomePreview`: hands the screen back to update()), only a button ends it. The press that
  starts/ends a preview never counts as a menu click (`gesture_both`).
- **Toasts** (`OledDisplay::toast`): precision on/off, 3DxWare LED on/off, "please calibrate" once
  after power-up when there is no calibration or the fit is rated poor (> 20 %).
- **Menu header**: "n/count" on the right; after 1.2 s on an item the title is replaced by a scrolling
  one-line help (`menu_help()` in main.cpp).
- **Burn-in protection**: home screen moves by 1 px every `OLED_BURNIN_SHIFT_MS` (3 min, 4
  positions) and dims to 1/8 after `OLED_DIM_AFTER_MS` (60 s) without knob/button input.
- **Calibration screen**: during CALIBRATE_COLLECT/COMPUTE the OLED shows the stages (hands off /
  collecting with progress bar / computing, `drawCalibration`); the outcome comes from
  `StateMachine::get_last_calibration_result()` + result sequence number and is shown for 4 s
  (`showCalibrationResult`): success, success not saved, failed (previous kept), failed (none),
  sample timeout. Runtime values used by LED/sleep code are `g_rt_*` globals that
  `config.h` macros (`LED_BRIGHTNESS`, `LED_RUNNING_COLOR`, ...) point to – don't use those
  macros in `#if`.
- **Language**: Ukrainian (default) and English, UTF-8 strings, U8g2 `_t_cyrillic` fonts
  (6x12 / 7x13 / 10x20). The fonts have і ї є but not ґ – avoid words with ґ. Lines fit ~21 chars
  in the small font.
- **Boot animation** (on by default, setting "Заставка"): rotating cube-in-cube, "CAD Mouse" title
  wipe, underline sweep, `FIRMWARE_VERSION` typewriter, fade out, then the status screen fades in
  (~3.6 s, `drawBootFrame`).
- **Demo GIFs** in `media/` are rendered on the PC by Python ports of the OLED drawing code using
  the real U8g2 font data (`tools/oled_sim.py` = fonts/canvas/renderer). Only update the ports
  and regenerate the GIFs when the user asks for it (not on every screen change). Regenerate (fonts = `.pio/libdeps/RP2350/U8g2/src/clib/u8g2_fonts.c`):
  - `python tools/render_boot_gif.py <fonts> media/boot_animation.gif`
  - `python tools/render_calibration_gif.py <fonts> media/calibration.gif media/calibration_results.gif`
  - `python tools/render_home_gifs.py <fonts> media` → `media/home_<view>.gif` for all 9 home views
    (own ports of drawHome / drawAxisRow / drawRightView, white single-color panel, scripted knob motion).
    The boot/calibration scripts still use the old two-color render and the old status screen.
- **Round LCD media** (`media/round/`, used by both READMEs): `python tools/render_round_media.py`
  compiles `tools/round_sim/sim.cpp` + the real `lib/round_display` code + Arduino_GFX + U8g2 font
  data with `python -m ziglang c++` (pip `ziglang`; no other C++ compiler on this PC), stubs in
  `tools/round_sim/stubs` (Arduino, Pico SDK; SPI/DMA feed a GC9A01 emulator: CASET/RASET/RAMWR),
  virtual millis(), scripted scenes (boot, 9 home views, speed modes, menu -> Display -> Home view
  editor, calibration, 10 savers via preview) -> GIFs + contact sheets. The user wants screenshots rendered on the PC, not captured from the device.
  Menu labels in sim.cpp are copied by hand from main.cpp.

## Backups (`builds/`)

- `backup_spring-v3_2026-11-17/` – first good v3 travel values.
- `backup_smooth_2026-11-17/` – after PR #6/#7 ports (uf2 + full source).
- `backup_balanced_2026-11-17/` – adds Z_MIN 0.45.
- Builds with sensitivity modes / OLED / menu are not backed up yet.

## Planned: round color display (next step: Fusion mount)

- User chose the **Waveshare 1.28inch LCD Module** (GC9A01, 240x240, SPI; PCB round Ø37.5 with a
  bump, visible Ø32.4, PH2.0 8-pin cable). **Non-touch version** (user won't buy the touch one).
  Its STEP model is now only inside `cad/CAD Mouse MK2.step` (`Waveshare 1.28in Round Display`; the
  separate no-glass .stp from the repo root was removed).
  Measured from it (PCB bottom = z 0): PCB Ø37.5, 1.27 thick, bump to r 20.6 (y-) ; LCD panel on top
  Ø35.7, z 1.27-2.52 (active Ø32.4 at z 2.45); back side: JST PH 8-pin SMD right-angle connector
  x -9.9..10.2, y 3.4..11.7, 5.4 mm deep (z -5.39); 4 brass inserts at ~(±13, ±9) 2.56 deep; other
  parts <= 1.0 mm. Stack with connector 7.9 mm, without the connector/inserts ~3.5 mm.
- Decision: **keep the original JST PH 8-pin connector + cable** (no soldering at the display, so it
  stays easy to take apart). The mount must fit the 7.9 mm stack and the side-entry plug (not in the
  STEP – add a placeholder, standard JST PH dims or the user's measurement): turn the module so
  connector/plug clear the 3 bosses (r 12.75) and posts (r 11); the plug end likely needs a taller cap
  (~3-5 mm) or a notch, since it reaches ~r 20 vs the bore r 17.75. Leave cable slack (spring).
- Measured in Fusion "CAD Mouse MK2 v52": the OLED (`OLED TEMU 0.96 in` / `Part2`, 26.2 x 26.4 x
  2.8 mm) sits in a pocket of the knob **top cap** (`Knob v11` / `Component198`, z 53.0-58.1, outer
  Ø46.5, flat top face Ø40.5, window 24.5 x 14). Below the cap the knob bore is Ø35.5 (r 17.75) with
  3 bosses to r 12.75 (z 44-52) and posts to r 11 (z 50-52) – the module must live in a new, maybe
  1-2 mm taller cap, not in the bore. Knob shell outer Ø46-49.
- **Mount designed (2026-11-19, "CAD Mouse MK2" v53, not saved by me):** new components under
  `Knob (Assembly)`: `Knob LCD Body`, `Knob LCD Cap`, `LCD Waveshare 1.28` (STEP import). Originals
  (Component197 body, Component198 cap, OLED Part2) are kept, only hidden. Design is direct-modelling;
  the knob assembly sits 25 mm above world (transform in cm!). World z: body top 53.0 (unchanged),
  cap top 60.02 (old 58.15, +1.87), outer r23.39 unchanged, top edge = 45° chamfer (r21.05->22.22)
  + the old r4 round so the cap prints upside down without support. USB = back = +y, buttons at ±x.
  Display not rotated: image top (connector side) toward the USB/back (+y), FPC tab to the front
  (assumed: the GC9A01 image top is opposite the flex tab; firmware rotation fixes it if not).
  PCB bottom 56.2. The user replaces the side-entry SMD JST with a through-hole vertical PH 8-pin
  facing down (placed by the user in the model: x -9.9..10.2, y 4.0..11.0, bottom z 49.44), right
  above the stem's wire canal (exits the stem top z 35 at (0, 7.9), Ø3.2), so the wires run straight
  down through the spring's gap (x ±2 at y 8, wider toward y 10) into the canal. Checked: no clash
  with body/cap/spring parts (also during the twist), space under the connector free down to z 43. Cap: lip 1.2 thick, window r16.4,
  panel pocket r18.03, PCB pocket r18.97 + tab pocket (0.2 mm all round), PCB rests on the cap step
  at 57.47; skirt r18.97-20.2 z50.7-53 with 3 lugs (locked at 30/150/270°, ±6.5°, 45° top slope).
  Body: OLED screw lobes removed, spring insert holes kept in place (r2.17 at (0,16.5), (±14.29,-8.25)).
  Twist-lock: socket in the body top, grooves with a 45° ceiling + open entry slots, 3 lugs on the cap
  skirt (locked at 30/150/270°); insert the cap at +20°, turn clockwise to lock. Display support: ring
  ledge r15.4-18.7 with a 45° underside, top 0.2 below the 4 brass standoffs (replaced 3 Ø2.8 posts the
  user found too thin to print); no preload (user wants no force; foam pad if it rattles).
  **Current state is the user's own fix:** the user reverted my later edits (seam moved up to z 55,
  hole re-cuts – "all wrong") and instead widened the upper knob by ~1.5 mm in diameter (outer r 23.39
  -> ~23.95 from z ~48 up; still smaller than the lower part, r 24.1 at z 44), which removed the thin
  wall above the lock grooves. Body top z 53.46, cap z 50.7-60.02. Lesson: for thin walls, ask before
  restructuring – a slightly larger diameter was the simple fix the user preferred.
- Wiring (back pads, hardware SPI1): D17 SCK, D15 MOSI, D18 CS, D16 DC, D14 RST, D13 BL (PWM),
  3V3, GND; all current pins stay. D11/D12 stay free (I2C0, e.g. accelerometer). The display moves
  with the knob: keep its 7-8 wires slack so the spring isn't stiffened.
- **Wired and verified 2026-12-02** with `firmware/src/lcd_test.cpp` (temporary: raw Pico SDK SPI1
  at 40 MHz, Waveshare init sequence, MADCTL 0x08, inversion on; runs at boot + `#LCDTEST` serial
  command = color fills + orientation pattern). Colors correct, not mirrored, image top is opposite
  the FPC tab – matches the mount, no rotation needed. Remove the test once the real back-end exists.
- **Round LCD build (2026-12-02):** `pio run -e RP2350_round` (DISPLAY_TYPE 2, `ROUND_LCD_ENABLED`),
  full UI incl. settings menu. `RoundDisplay` (firmware/lib/round_display) has the same public API
  as `OledDisplay`; main.cpp drives either via `HOME_DISPLAY` (all former `#if OLED_ENABLED`
  blocks are `#ifdef HOME_DISPLAY`). Files: `round_gfx.*` = band canvas + AA shapes (`ring`,
  `arc_round`, `capsule`, 0 deg = up, clockwise) + text, read its FRAME MODEL comment;
  `round_display.cpp` = GC9A01 driver (DMA, 16-bit SPI1 `ROUND_LCD_SPI_HZ` 50 MHz), frame
  pipeline (6 bands of 240x40, one band rendered per update(), render must be a pure function
  of state, animation state advances once per frame in startFrame / step()), views: wheel menu
  (selected row in a fixed pill, help text wraps below after 1.2 s, scroll arc on the right
  rim; rows flagged `MENU_ROW_SUBMENU` by main.cpp get a "->" arrow at x 191 instead of the ">"
  value, long labels shift left to clear it; the OLED ignores the flag), editor (270 deg range arc + knob, curved twist arrows `twist_arrow` instead of < > (18 deg arcs at r 93, also in the text editor where
  a twist moves the cursor; at the first / last value the arrow fades to kAccentDim over `kArrowFadeMs`
  220 ms, `m_arrow[]` eased in startFrame, step capped at 34 ms because idle screens draw no frames; the range arc glides to a new value, `m_arc_t`, exponential ease `kArcEaseMs` 70); values change with a knob twist on the round build:
  `MENU_TWIST_SIGN` -1 = clockwise next, `MENU_TWIST_THRESHOLD`; direction not verified on the device), text editor, info (4 centered label/value entries),
  Center (round plot + Z arc), messages (drawn synchronously), calibration, boot animation
  (X/Y/Z rings + cube-in-cube), menu open/close and sleep/wake as an iris (`set_clip_radius`)
  or, Display -> "Ефект сну/Sleep effect" = CRT TV (`UserSettings::power_anim` v16, round build only,
  `setPowerAnimation`): `captureCrt` renders the current screen into `g_static`, `composeCrt` squashes it
  vertically toward phosphor white, then a glowing line, then a fading dot (reverse on wake); the
  backlight stays on during the effect and goes off at its end; not checked on the device;
  menu screen changes slide horizontally (300 ms, accelerate-decelerate; deeper = from the right,
  back to a visited screen = from the left: `noteScreen` keeps a stack of view+title keys,
  `composeSweep` shifts rows; the old screen is the last full menu frame captured into `g_static`,
  which invalidates the home static cache). A radial clock-hand sweep was tried and rejected;
  menu title is drawn last so scrolled rows never cover it;
  `round_home.cpp` = the 9 home layouts as round designs; `round_saver.cpp` = the 10 screensaver
  themes (shared 8 KB state block; Life is the largest, 7.4 KB). Arduino_GFX 1.6.9 is only the drawing/font engine.
  Text is anti-aliased: `round_fonts.cpp` (generated by `python tools/gen_round_fonts.py
  <u8g2_fonts.c> [preview.png]`, ~130 KB) holds 4-bit smooth twins of the U8g2 fonts, rendered
  from DejaVu Sans (matplotlib's copy) with the cap height matched and logisoso narrowed to its
  width; `rgfx::text()` swaps them in by font pointer (Matrix katakana stays U8g2).
  Backlight PWM GPIO17 (gamma, fades; dims after `OLED_DIM_AFTER_MS`, 35 % during the saver).
  **Speed (2026-12-03):** the round env runs the CPU at 240 MHz (`board_build.f_cpu`, core voltage
  unchanged; flash stays at clk_sys/4). The SDK then leaves clk_peri on 48 MHz, so
  `PowerManager::begin()` puts it back on clk_sys / 2 = 120 MHz before any peripheral starts ->
  LCD SPI 60 MHz (at 150 MHz only 37.5 MHz was possible; `ROUND_LCD_SPI_HZ` is an upper limit).
  `ROUND_LCD_MAX_FPS` 60. Bands whose pixels hash the same as on the panel are not sent again.
  Hot drawing functions are `__not_in_flash_func` (XIP cache misses made rendering ~25 % slower
  in the live loop). Arcs: solid inside filled directly, edge distances instead of atan2.
  Serial: `#STATE` adds a `#LCD fps=... render_avg=...` line, `#LCDBENCH` redraws for 3 s (read
  #STATE during it), `#LCDPROF` renders every home view / saver off-screen and prints the time per
  band and in ring/line/text. Measured: bars view 25 -> 44 fps (limit now = render ~1.8 ms per band
  + ~1.7 ms of sensor work per loop); Lissajous saver is the slowest view (~18 ms per frame).
  **Static layer cache:** `g_static` (full 240x240 frame, 115 KB RAM) holds the static parts of
  the bars / minimal / joystick / radar / gauges home views; `round_home::render(..., layer)` draws
  LAYER_STATIC once per look (`static_sig`: layout, mode, level animation, %, precision, language),
  then each frame copies the band and draws only LAYER_DYNAMIC on top (`RoundDisplay::renderHome`;
  not used under an iris or the menu transition). Anything the moving parts must cover is drawn in
  the dynamic layer (e.g. the rim ticks). `#LCDPROF` checks cached vs full redraw (`diff=0`).
  Bars: 7.7 -> 2.2 ms per frame, 53 fps; the rest of the loop (sensor reads ~1.7 ms, one band
  per loop pass) is now the limit. Cube / graph / horizon / equalizer are not split yet.
  **Snow saver tree (2026-12-03):** half the old size (~90 px, star y 139, trunk 208-226), a fir
  of 6 drooping jagged tiers with per-pixel needle shading (`tree_static_render`), snow clumps,
  baubles, twinkling garland lights (`tree_light`, cheap per-pixel glow) and a five-point star.
  The static body is cached in `g_tree_cache` (70x84 px, 11.8 KB; per-band bits, never built
  under an iris clip -> `rgfx::clip_radius()`); sky stars are kept out of that rectangle.
  Ground is a flat snowfield (top `kGroundY` 221, the user found the old circle-following bank
  looked like a pit); fresh snow piles only up to 6 px, melts above kW*3. Snowbank columns are
  written straight into the band buffer. Santa's sleigh + 2 reindeer (same ~58x20 px size as
  the old 2-px pixel art) are AA capsules drawn into a sprite (`santa_build`, rebuilt in
  snow_step while visible, ~3000 pixel evaluations; gallop with 2-segment legs, 0.6 s cycle,
  Rudolph's red nose in front), `santa_render` only blends it in, mirrored for leftward flight. Frame 2.4 ms, worst band 0.77 ms (was ~5 ms / frame).
  `#LCDPROF` also prints `bands_max=` (worst time of each band).
  Not yet checked on the device: look of every screen, axis directions of the home views,
  per-band render times (target < 1.5 ms).
  **Theme + wallpaper (2026-12-03):** Display -> "Тема/Theme" (dark / light) and "Шпалери/Wallpaper"
  (none + 10 abstract designs: Aurora, Sunset, Ocean, Nebula, Pastel, Lava, Forest, Ripples, Silk,
  Prism), `UserSettings` v17 `ui_theme` / `wallpaper`, round build only, applied live while editing
  (the editor's background is the preview). `round_gfx` palette (`kBlack`, `kWhite`, ...) is now
  runtime: `rgfx::set_style(theme, wallpaper)` swaps the palette (names = dark roles: in light
  kBlack is the light background, kWhite the dark text) and builds the wallpaper on a 61x61 RGB888
  grid (`round_wallpaper.cpp`, procedural, dark theme x0.42, light 0.62 + 0.38 c); `begin_band`
  fills bands from it (bilinear + 4x4 Bayer dither, `wallpaper_row`). `scale()` fades toward kBlack
  = background / wallpaper average. `set_plain(true)` (dark palette on black) for screensavers,
  saver preview, boot and the other full-screen views (`renderBand`). Home static cache key includes `style_sig()`. Designs
  must stay soft (the 4 px grid turns sharp edges into steps - Ocean crests had to be softened).
  Not measured on the device: band fill cost of the wallpaper (~10k px per band).
  Menu pill over a wallpaper = liquid glass (`rgfx::glass_pill`): frosted 5-tap blur of the
  wallpaper, lens bend near the rim (up to 11 px), tint (dark: slate 30 %, light: white 42 %), gloss
  on the upper half, specular rim from the top left + softer glow bottom right, AA edge, dithered.
  Built once per style + geometry into a box cache, then copied each frame (only the shape's span);
  must be drawn straight onto the background. Without a wallpaper: solid kPanel pill (`fill_pill`).
  Two cache slots (`GlassCache`): 0 = menu pill (200x50, 20 KB), 1 = toast (box up to 170x170,
  57 KB). Toasts are pills over the center sized to the text (r 24, or r 30 with two wrapped lines;
  keep toast texts short - no more than 2 lines), glass over a wallpaper, else solid with an accent
  rim; the home screen fades toward the background behind a toast (`renderToast`). Sim scene
  `check_glass_toast`.
  README gallery: `media/round/wallpapers.png` / `wallpapers_light.png` (sim scenes `wallpapers`,
  `wallpapers_light`, frame i*10+8) and `wallpaper_editor.gif`.
  **User rule: all round-display UI must be round-friendly** (arcs, rings, centered text, round
  badges) – no rectangular panels or square layouts inside the circle.

## Ideas parked by the user ("maybe later")

- **Clock on the OLED**: the OS can't push time over HID. Plan: built-in PowerShell script +
  Task Scheduler (logon/unlock/resume/device connect) writes `T<ISO time>` to the CDC serial port;
  firmware keeps time with `millis()` and shows `--:--` until synced (no battery RTC).
- **Wireless**: recommended a separate USB dongle board running the current USB SpaceMouse HID part
  (guaranteed 3DxWare compatibility) with a radio link (nRF24 / ESP-NOW / BLE) from the mouse.
  Alternative: pin-compatible XIAO nRF52840/ESP32-S3 with direct BLE HID, but 3DxWare acceptance of a
  non-genuine BLE device is unverified and the firmware needs porting. A LiPo of 300–600 mAh fits;
  the LEDs dominate current draw.
- Rejected: on-device per-program profiles – the user needs automatic per-app switching and uses
  3DxWare profiles for that.
- Not now: per-axis speed/reverse/locks in the device menu.
