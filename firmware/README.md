# CAD Mouse MK2 - Alternative Firmware

This is an alternative implementation for the awesome CAD Mouse MK2
([Code](https://github.com/sb-ocr/cad-mouse-mk2), [YouTube Video](https://youtu.be/62xlzGs8LXA), [Instructables](https://www.instructables.com/CAD-Mouse-MK2-a-6DoF-Space-Mouse-Using-Magnets), [preassembled PCB](https://ocrlab.myshopify.com/products/sensor-board-cad-mouse-mk2))

*I am not affiliated with the original author in any kind.*

I opted for a reimplementation rather than a fork because I wanted to learn how it works. Yet, several features closely follow the original implementation.

## Hardware

I chose a (pin compatible) SeeedStudio XIAO RP2350 instead of the original RP2040 because the former has

- generally more processing power
- hardware accelerated floating point capabilities

The PCB is a preassembled one I bought. Only hickup was a broken LED.
Hence my config.h contains setting for 7 instead of original 8 LEDs.

## PlatformIO Environments

The project now provides two PlatformIO environments:

- `RP2040`
- `RP2350`

`RP2350` is currently the default environment in `platformio.ini`.

Prebuilt firmware: see the [Releases](https://github.com/Creo2005/cadmouse-mk2/releases) page (built by GitHub Actions).
To flash, hold BOOT while plugging in the board (or hold both mouse buttons for 10 s on a board that already
runs this firmware) and copy the matching `.uf2` onto the drive that appears.

## USB Identity and 3Dconnexion Driver Support

The device enumerates as a genuine 3Dconnexion model so the official 3DxWare driver (Windows/macOS)
recognizes it and CAD applications can use it without extra tools. The emulated model is selected with
`SPACEMOUSE_MODEL` in `config.h`:

| `SPACEMOUSE_MODEL` | Emulated device                       | VID / PID         | HID reports                                                       |
| -----------------: | ------------------------------------- | ----------------- | ----------------------------------------------------------------- |
|      `1` (default) | SpaceMouse Compact (wired, 2 buttons) | `0x256F / 0xC635` | ID 1: X,Y,Z / ID 2: Rx,Ry,Rz (3 x int16 each), ID 3: 16 button bits |
|                `2` | SpaceMouse Pro Wireless (cabled)      | `0x256F / 0xC631` | ID 1: X,Y,Z,Rx,Ry,Rz (6 x int16), ID 3: 32 button bits              |

- Manufacturer string is `3Dconnexion`; the product string is the model name.
- `config.h` values are applied at runtime. Also update `usb_pid` / `usb_product` in `platformio.ini`
  when switching models so the very first enumeration already matches.
- The firmware always re-enumerates USB at startup so the host picks up the identity and the HID interface.
- 3DxWare parses the reports by byte position, so report IDs and sizes must match the emulated model.
- Axis values are in `[-AXIS_LIMIT, AXIS_LIMIT]`; `AXIS_LIMIT` is `350`, the range genuine devices use.
- Left button = bit 0, right button = bit 1; both can be reassigned in 3DxWare.
- With the Compact's split reports, every pose update is sent as two reports (translation, then rotation).
  The HID poll interval is 1 ms in that mode so the rotation half follows immediately.
- Model `2` (Pro Wireless) is confirmed working with 3DxWare 10.9.15. Model `1` (Compact) follows the
  Compact's known report layout; if 3DxWare does not react to motion with it, switch to model `2`.

Windows shows the board as a USB composite device: a `USB Serial Device (COMx)` used for debug output,
plus a `HID-compliant device` under Human Interface Devices, which is the SpaceMouse interface.

Setup: install 3DxWare 10, flash the firmware and plug in the mouse. After switching models, unplug and
replug it. Axis directions can be inverted in the 3DxWare settings or in `HIDController::makeReportAxes()`.

*This reuses a 3Dconnexion VID/PID, which is fine for personal use but not for a commercial product.*

## Performance Status

- **RP2040 (after recent performance improvements):**
  - Filter runtime is roughly **6.6 ms** on average.
  - HID report interval is set to **7 ms**, which corresponds to about **142.9 Hz**.
- **RP2350 (before recent performance improvements):**
  - HID report interval was set to **4 ms** (**250 Hz**), with a noted Core1 roundtrip time of about **2 ms** (from `config.h` comment).
  - Post-improvement numbers on RP2350 are not measured yet.

## Features

### Concept

The core idea was to improve the sensor processing / motion engine with

- a physics based dipole model
- in combination with an extended Kalman filter
- using dual-core capabilities of the MCU for the filtering

#### Dipole Physics Model

- The physics model represents each magnet by a dipole equation at the center of each magnet.
- The Hall-sensors are assumed to be in an equilateral triangle in a x-y-plane.
- The magnets are assumed to be in an equilateral triangle
  - in a x-y-plane above the sensors in neutral position
  - fixed to each other but transalted or rotated around the springs center
- [An external test recording raw readings at various known fixed positions revealed that a single dipole per magnet is sufficient to predict raw readings](https://github.com/sb-ocr/cad-mouse-mk2/issues/19#issuecomment-4987111997)

#### Kalman Filter and Postprocessing

- The sensor data are read in main loop and sent to Core1 for filtering
- an Extended Kalman filter based on the physics model then filter and predicts smooth x,y,z,rx,ry,rz state, as well as their (angular) velocities vx,vy,vz,vrx,vry,vrz
- Postprocessing does
  - normalize the translation (mm) and rotation (deg / rad) to [-1,1] -> still need to expose the limits
  - translation and rotation vectors are independently deadzones by calculating their vector magnitude, so we don't have any jitter in neutral position
  - to isolate movements, the combined state vector is cubed and renomarlized to pronounce movements of a dominant axis

### Calibration

Calibration is done in firmware by

- collecting and averaging sensor data
- fitting each magnets dipole magnetic moment via the dipole physics engine to best represent the Hall sensor magnetic field data
- fitting tiny x,y,z,rx,ry,rz offsets due to slight assembly inacuracies also using the dipole physics engine
- persisting the calibration results to file with LittleFS

Initial start triggers calibration and attempts to store it to LittleFS. Consecutive calibrations are started from the settings menu (long press of both buttons; "Calibrate" is the first item, so it works without moving the knob even if the current calibration is bad; a second long press inside the menu also starts it); without an OLED the long press starts a calibration directly. With the OLED, an interactive screen shows the three stages (hands off the knob, collecting data with a progress bar, computing) and then the result: success (saved / not saved) or failure (previous calibration kept / no calibration / no sensor data) for 4 s.

### Button Combos

| Both buttons | Result |
| ------------ | ------ |
| Click (press both together and release within 0.4 s) | Cycle sensitivity mode 1 (0.25×) → 2 (0.5×) → 3 (1.0×) → 4 (2.0×) → 1. The OLED shows the mode (it turns off in sleep and while the host is suspended). Without a connected OLED, the LEDs blink green 1 to 4 times instead, also at power-up and wake. The mode is saved and restored after a restart. Gains: `SENSITIVITY_GAIN_MODE1..4` in `config.h`. |
| Hold about 1 s | Open the settings menu on the OLED: speed, LEDs submenu (color, brightness or off, motion glow color or off), screen brightness, boot animation (on by default: rotating wireframe cube, title wipe, fade into the status screen; about 3.6 s at power-up), sleep timeout, menu timeout, language (Ukrainian by default, or English), calibrate, an Info screen (firmware version and build date, USB ID, chip and clock, temperature, free RAM, uptime, usage time, calibration and speed; usage time counts only while the knob moves outside the menu, plus 10 s before and after each movement), and a Reboot submenu (restart, or reboot into the USB flashing mode where the UF2 drive appears). There are no Back/Exit rows: the right button goes back or closes the menu. Push the knob forward/backward to move through the list; left button opens the selected item in a full-screen editor, where pushing the knob right/left changes the value (right = next). Left button = confirm, right button = back/cancel. Values preview live and are saved on confirm (`/settings.bin`). No motion or buttons reach the host while the menu is open; it closes after the "Menu timeout" setting (10 s to 2 min or never, default 30 s) without input. Flip `MENU_NAV_SIGN` / `MENU_EDIT_SIGN` in `config.h` if a direction is reversed. |
| Hold about 1 s, then release (no OLED connected) | Recalibration. A single blue blink confirms the combo; calibration (blue spinner) starts when both buttons are released. |
| Hold 10 s or longer (`BOOTLOADER_HOLD_MS`) | Reboot into the USB bootloader. The LEDs turn off and the board appears as a removable drive (`RP2350` / `RPI-RP2`); copy a new `.uf2` onto it. No calibration is started. |

The bootloader combo works in every state, including sensor error and sleep.

- Pressing both buttons within `BUTTON_CHORD_WINDOW_MS` (60 ms) makes a chord that is never sent to
  the host. To tell a chord from a normal click, a single button press reaches the host up to 60 ms later.

- The calibration combo only starts a calibration during normal operation (white or orange LED),
  not in boot, sensor error or sleep states. It starts on release, so the knob is not pressed while
  samples are collected. The combo itself is not forwarded to the host as button presses
  once it is recognized, and both buttons are reported as released.
- Keep your hand off the knob while the blue spinner is shown.
- A fit is rejected if any magnetic moment or offset ends up on its fit bound
  (`CALIBRATION_FIT_*`), is too small, or is not a finite number. A saturated fit usually means the knob
  is not seated or a magnet is missing or flipped.
- A calibration file loaded at startup is validated with the same rules. An invalid or corrupted file is
  rejected and a fresh calibration starts.
- Recovering from a sensor error keeps the calibration that is already active. It does not reload the
  file or start an unrequested calibration. If no calibration is available, the device runs without one
  (orange LED) until you trigger one with the button combo.
- The EKF is restarted after every new calibration, and also restarts itself if its state ever becomes
  non-finite or diverges.

### LED Color Codes

All firmware LED colors use `0xRRGGBB` values from `firmware/include/config.h`.
Permanent effects describe the current state and remain active until another
state changes them. Queued animations are one-time event notifications and
restore the relevant permanent effect afterwards.

#### Permanent Colors and Effects

| Constant                                | Hex code   | Color  | Effect                     | Meaning                              |
| --------------------------------------- | ---------- | ------ | -------------------------- | ------------------------------------ |
| `LED_BOOT_COLOR`                        | `0xFFFF00` | Yellow | Solid                      | Boot state                           |
| `LED_ERROR_COLOR`                       | `0xFF0000` | Red    | Full spinner               | Sensor error                         |
| `LED_CALIBRATION_COLOR`                 | `0x0000FF` | Blue   | Full spinner               | Calibration in progress              |
| `LED_RUNNING_COLOR`                     | `0xFFFFFF` | White  | Solid; optional input glow | Normal running with calibration      |
| `LED_RUNNING_WITHOUT_CALIBRATION_COLOR` | `0xFF6600` | Orange | Solid                      | Running without calibration          |
| `LED_INPUT_GLOW_COLOR`                  | `0x00FFFF` | Cyan   | Dynamic input glow         | Input feedback during normal running |
| internal `0x000000`                     | `0x000000` | Black  | Off                        | LEDs switched off, including sleep   |

#### One-Time Queued Animations

All entries below use `queue_blinking_animation` with 200 ms on and 200 ms
off durations. The blink count is part of the event code and should remain
unique for different events that use the same color.

| Constant                        | Hex code   | Color   | Blinks | Event                                                          |
| ------------------------------- | ---------- | ------- | -----: | -------------------------------------------------------------- |
| `LED_SUCCESS_COLOR`             | `0x00FF00` | Green   |      1 | Sensor check succeeded                                         |
| `LED_CALIBRATION_SUCCESS_COLOR` | `0x00FFFF` | Cyan    |      1 | Calibration file loaded successfully                           |
| `LED_CALIBRATION_FAILURE_COLOR` | `0xFF00FF` | Magenta |      1 | Filesystem initialization failed at startup                    |
| `LED_CALIBRATION_FAILURE_COLOR` | `0xFF00FF` | Magenta |      2 | Calibration file missing, unreadable or invalid; fresh calibration starts |
| `LED_CALIBRATION_FAILURE_COLOR` | `0xFF00FF` | Magenta |      3 | Calibration sample collection timed out; sensors are reconnected and the previous calibration (if any) stays active |
| `LED_CALIBRATION_FAILURE_COLOR` | `0xFF00FF` | Magenta |      4 | Fresh calibration succeeded, but saving failed                 |
| `LED_CALIBRATION_FAILURE_COLOR` | `0xFF00FF` | Magenta |      5 | Fresh calibration failed; existing calibration remains active  |
| `LED_CALIBRATION_FAILURE_COLOR` | `0xFF00FF` | Magenta |      6 | Fresh calibration failed; no calibration is available          |
| `LED_SUCCESS_COLOR`             | `0x00FF00` | Green   |      2 | Fresh calibration succeeded and was saved                      |

The blink code is unique for every event within a color. Filesystem and
calibration-file failures intentionally use the same Magenta family because
the filesystem is currently used exclusively for calibration persistence.
`LED_CALIBRATION_SUCCESS_COLOR` and `LED_INPUT_GLOW_COLOR` also share
`0x00FFFF`, but one is a queued event and the other is a permanent dynamic
effect.

### Quick Tuning Guide

The filtering pipeline is applied in this order:

1. The dipole model and EKF estimate the physical pose: translation in mm and
   rotation in radians.
   - `EKF_PROCESS_NOISE_STD`: controls how much the estimate can respond to
     model changes. Higher values are more responsive but noisier; lower values
     are smoother but slower.
   - `EKF_SENSOR_NOISE_STD`: controls how much the EKF trusts sensor readings.
     Higher values produce smoother output; lower values follow the sensors more
     directly.
   - For EKF tuning, temporarily use very low thresholds in step 3 (around
     `0.005` to `0.02`); otherwise, the deadzone may hide the residual jitter
     being assessed.
2. Normalization scales pose values relative to their configured limits. Values
   may temporarily exceed `[-1, 1]`; the later isolation step 4 bounds the
   final pose output to that range.
   - `NORMALIZATION_*_MAX` / `NORMALIZATION_*_MIN`: define the physical movement
     required to reach normalized `+1` or `-1`. Translation limits are in mm;
     rotation limits are configured in degrees and converted to radians
     internally. Separate positive and negative limits allow asymmetric
     behavior to be tuned, for example when pulling the knob up requires a
     different effort than pushing it down.
3. Separate translation and rotation deadzones remove small residual drift.
   - `DEADZONE_TRANSLATION_THRESHOLD`: removes small translation movement around
     zero.
   - `DEADZONE_ROTATION_THRESHOLD`: removes small rotation movement around zero.
   - Both thresholds use the magnitude of their respective 3-dimensional
     vector, so a combined translation or rotation movement is evaluated as a
     whole rather than axis by axis.
   - With the current value of `0.05`, magnitudes below 5% of the normalized
     range are treated as zero, filtering residual drift and noise after EKF
     processing.
   - Values outside the deadzone are rescaled to preserve the full usable
     range.
4. 6DoF isolation emphasizes the dominant movement and suppresses unintended
   secondary axes.
   - `ISOLATION_POWER`: controls how strongly the dominant movement is emphasized
     across all six degrees of freedom. Higher values make an isolated shift or
     tilt cleaner by suppressing smaller unintended components; lower values
     preserve more blended movement.
5. The normalized values are converted into HID reports.
   - `AXIS_LIMIT`: sets the maximum HID output value. Higher values produce
     faster maximum on-screen motion; lower values reduce maximum speed without
     changing the physical normalization.

The EKF also estimates velocity components. They retain their physical units;
for example, moving 1 mm in 1 second corresponds to 1 mm/s. During
postprocessing, pose and velocity values use the same configured limits (each
value picks the `MIN` or `MAX` limit by its own sign) and then receive the same
deadzone and isolation gains. This removes physical units
from the pose representation while keeping velocity changes consistent with
the corresponding pose changes.

For example, with a 2 mm translation limit, 1 mm becomes `0.5` and `0.5 mm/s`
becomes `0.25` normalized units per second.

Only the six pose components are sent in the HID report. We still process
velocities consistently because the additional cost is negligible and keeps
future or alternative uses of the velocity data correct.

### Robustness

- Outside the running states no pose is produced, so the firmware reports a zero pose. The view in the
  CAD application stops if a sensor fails or calibration starts while the knob is deflected.
- Button releases are never dropped, including right after a long press, so a button cannot stay
  "held" on the host.
- Waking the device with a button press is reported as a single press.
- The LED shows orange whenever the device runs on default (uncalibrated) parameters.
- The EKF sanitizes non-finite Jacobian entries and clamps covariance off-diagonals to
  `|P_ij| <= sqrt(P_ii * P_jj)` to keep the covariance well-conditioned on long runs. The full
  Joseph-form update is not used because it is too expensive for the RP2040's time budget.

### ToDo

The filter settings and normalization limits may need further tuning.
