// Firmware version shown on the OLED info screen
// Set by tools/git_version.py from the git tag (e.g. MK2-v1.1, MK2-v1.1+3 = 3 commits later,
// "*" = uncommitted changes); this value is only used when building without git.
#ifndef FIRMWARE_VERSION
#define FIRMWARE_VERSION "MK2-r1.0"
#endif

// Usage time ("Usage" on the info screen): knob movement plus this much before and after
#define USAGE_DEBOUNCE_MS 10000

// =============================================================================
// HARDWARE
// Set once for the physical board and wiring. These values normally stay fixed.
// =============================================================================

// Button and LED pins
#define PIN_RIGHT_BTN D0
#define PIN_LEFT_BTN D2
#define PIN_LED_DATA D3
#define PIN_LED_LS D1

// Hall sensor power pins
#define PIN_MAG1_LS D10
#define PIN_MAG2_LS D9
#define PIN_MAG3_LS D8

// =============================================================================
// VISUALS
// LED colors, brightness, input glow, and power-transition effects.
// =============================================================================

#define LED_COUNT 8
// Runtime values below can be changed from the on-device settings menu
// (long press both buttons) and are stored in /settings.bin. The numbers
// here are only the defaults used before anything was saved.
#include <stdint.h>
extern uint8_t g_rt_led_brightness;
extern uint32_t g_rt_led_running_color;
extern bool g_rt_glow_enabled;
extern uint32_t g_rt_glow_color;
extern uint32_t g_rt_inactivity_timeout_ms;
// Motion settings from the Response submenu (read by the filter on core 1)
extern float g_rt_deadzone_translation;
extern float g_rt_deadzone_rotation;
extern float g_rt_response_power;
extern float g_rt_ekf_process_noise;
extern float g_rt_rotation_gain;

#define LED_BRIGHTNESS_DEFAULT 40 // 0..255; base brightness for permanent LED effects
#define LED_BRIGHTNESS g_rt_led_brightness
#define LED_BOOT_COLOR 0xFFFF00                        // Yellow
#define LED_ERROR_COLOR 0xFF0000                       // Red
#define LED_SUCCESS_COLOR 0x00FF00                     // Green
#define LED_CALIBRATION_COLOR 0x0000FF                 // Blue
#define LED_CALIBRATION_SUCCESS_COLOR 0x00FFFF         // Cyan
#define LED_CALIBRATION_FAILURE_COLOR 0xFF00FF         // Magenta
#define LED_RUNNING_COLOR_DEFAULT 0xFFFFFF // White
#define LED_RUNNING_COLOR g_rt_led_running_color
#define LED_RUNNING_WITHOUT_CALIBRATION_COLOR 0xFF6600 // Orange

// Input glow effect during normal running
#define LED_USE_INPUT_GLOW_EFFECT g_rt_glow_enabled
#define LED_INPUT_GLOW_COLOR_DEFAULT 0x00FFFF // Cyan
#define LED_INPUT_GLOW_COLOR g_rt_glow_color
#define LED_INPUT_GLOW_MIN_BRIGHTNESS 10  // 0..255; floor for input glow, must be <= LED_BRIGHTNESS and MAX
#define LED_INPUT_GLOW_MAX_BRIGHTNESS 255 // 0..255; peak input-glow brightness, must be >= LED_BRIGHTNESS and MIN

// Power-transition effects
// Sleep / wake transition: the LEDs fade and the OLED plays its CRT off/on animation
// in parallel, both over this duration
#define POWER_TRANSITION_MS 1000
#define LED_FADE_OFF_DURATION_MS POWER_TRANSITION_MS // LEDs fade off before sleep
#define LED_FADE_ON_DURATION_MS POWER_TRANSITION_MS  // LEDs fade on after wake

// =============================================================================
// RUNTIME AND POWER MANAGEMENT
// State transitions, inactivity, and low-power behavior.
// =============================================================================

#define BOOT_DELAY_MS 1000                        // Delay before the initial sensor check
#define SENSOR_RECONNECT_DELAY_MS 1000            // Delay before retrying a failed sensor connection
#define RUNNING_STATE_INACTIVITY_TIMEOUT_MS_DEFAULT 60000 // 60 seconds until LEDs turned off due to inactivity
#define RUNNING_STATE_INACTIVITY_TIMEOUT_MS g_rt_inactivity_timeout_ms

#define SLEEP_SAMPLE_INTERVAL_MS 100      // Poll sensors and buttons at 10 Hz while waiting for motion
#define SLEEP_WAKE_THRESHOLD 5.0f         // > 0; per-axis field change required to resume normal processing
#define SLEEP_WAKE_CONFIRM_SAMPLES 3      // >= 1; samples in a row over the threshold (one corrupted sample must not wake)
#define SLEEP_CONFIRM_INTERVAL_MS 50      // Sample spacing while confirming; long enough for a new low-power measurement
#define SLEEP_BASELINE_ALPHA 0.02f        // 0..1; baseline adaptation rate while idle
#define SLEEP_WAKE_GRACE_MS 1000          // Grace period preventing immediate sleep after wake
#define SLEEP_SENSOR_ERROR_TIMEOUT_MS 500 // Timeout adapted to the lower sensor update rate

// Board-specific timeout for filtered data reception from Core 1
#ifdef BOARD_RP2350
#define RUNNING_STATE_READ_ERROR_TIMEOUT_MS 50
#else
#ifdef BOARD_RP2040
#define RUNNING_STATE_READ_ERROR_TIMEOUT_MS 100
#else
#define RUNNING_STATE_READ_ERROR_TIMEOUT_MS 200
#endif
#endif

// =============================================================================
// INPUT
// =============================================================================

#define BUTTON_COMBO_WINDOW_MS 500 // Time window for recognizing a combined long press

// Both buttons pressed together (within BUTTON_CHORD_WINDOW_MS) form a "chord" that
// is never sent to the host. A single button press is reported to the host after
// this window, so normal clicks are delayed by at most this much.
#define BUTTON_CHORD_WINDOW_MS 60
#define BUTTON_CHORD_CLICK_MAX_MS 400     // A chord released within this time counts as a click

// Sensitivity modes, cycled 1 -> 2 -> 3 -> 4 -> 1 by clicking both buttons together once.
// The gain scales the final output (like a DPI switch); values above 1 reach full
// speed with less knob deflection. The LEDs blink the new mode number (1-3 blinks).
// The selected mode is stored and restored after a restart.
#define SENSITIVITY_GAIN_MODE1 0.25f // slowest
#define SENSITIVITY_GAIN_MODE2 0.5f  // slow
#define SENSITIVITY_GAIN_MODE3 1.0f  // full speed (original behaviour)
#define SENSITIVITY_GAIN_MODE4 2.0f  // fast: full output at half the knob deflection
#define SENSITIVITY_MODE_COUNT 4
// Precision mode (Response submenu): double click the chosen button to toggle it;
// while on, the speed is multiplied by the menu "Precision speed" (5..95 %, default 25 %)
#define PRECISION_CLICK_MAX_MS 350  // a press longer than this is not a click
#define PRECISION_DOUBLE_CLICK_MS 350 // max gap between the two clicks
// Speed is shown in percent relative to this gain (mode 2 = 100%: 50% / 100% / 200% / 400%)
#define SENSITIVITY_PERCENT_REF SENSITIVITY_GAIN_MODE2
#define SENSITIVITY_MODE_DEFAULT 3
#define SENSITIVITY_LED_COLOR 0x00FF00 // Green blinks
#define SENSITIVITY_LED_BLINK_MS 150

// =============================================================================
// DISPLAY (build variant, chosen by the PlatformIO env: -DDISPLAY_TYPE=...)
//   DISPLAY_NONE        no display: speed mode shown by LED blinks, holding both buttons
//                       (~1 s) arms a recalibration that starts on release; no settings menu
//   DISPLAY_OLED_12864  128x64 I2C OLED (SSD1306/SH1106) with the settings menu (default)
//   DISPLAY_ROUND_GC9A01 Waveshare 1.28" round 240x240 color LCD (GC9A01, SPI1): home view,
//                       calibration and status screens; no settings menu yet (buttons as
//                       with DISPLAY_NONE)
// =============================================================================
#define DISPLAY_NONE 0
#define DISPLAY_OLED_12864 1
#define DISPLAY_ROUND_GC9A01 2
#ifndef DISPLAY_TYPE
#define DISPLAY_TYPE DISPLAY_OLED_12864
#endif
#if DISPLAY_TYPE != DISPLAY_NONE && DISPLAY_TYPE != DISPLAY_OLED_12864 && DISPLAY_TYPE != DISPLAY_ROUND_GC9A01
#error "Unknown DISPLAY_TYPE"
#endif
#if DISPLAY_TYPE == DISPLAY_ROUND_GC9A01 && !defined(BOARD_RP2350)
#error "The round LCD is wired to the XIAO RP2350 back pads"
#endif

// Round LCD on SPI1 (XIAO RP2350 back pads): D17 SCK (GPIO10), D15 MOSI (GPIO11),
// D18 CS (GPIO9), D16 DC (GPIO12), D14 RST (GPIO16), D13 backlight PWM (GPIO17).
// Image top = the side opposite the flex tab (verified), so no rotation is needed.
#define ROUND_LCD_ENABLED (DISPLAY_TYPE == DISPLAY_ROUND_GC9A01)
#define ROUND_LCD_SPI_HZ 62500000      // highest rate <= this: clk_peri/2 = 60 MHz at 240 MHz CPU; 37.5 MHz verified with flying wires
#define ROUND_LCD_BRIGHTNESS 200       // backlight 0..255
#define ROUND_LCD_DIM_BRIGHTNESS 25    // after OLED_DIM_AFTER_MS without input
#define ROUND_LCD_MAX_FPS 60

// 128x64 I2C OLED on its own bus (I2C0): SDA = D6 (GPIO0), SCL = D7 (GPIO1),
// VCC = 3V3. Auto-detected at 0x3C/0x3D; with this build the firmware still runs without it
// (falls back to the no-display behaviour at runtime).
// OLED_CONTROLLER: 1 = SSD1306 (most 0.96" modules), 2 = SH1106 (most 1.3" modules;
// use it if the picture is shifted with a garbage column on one edge).
#define OLED_ENABLED (DISPLAY_TYPE == DISPLAY_OLED_12864)
#define OLED_CONTROLLER 1
// OLED_TWO_COLOR: 1 = two-color module (rows 0..15 yellow): the boot animation stays
// in rows 16..63. 0 = single-color module: the boot animation uses the full screen.
#define OLED_TWO_COLOR 0
// Burn-in protection on the home screen: content moves by 1 px every few minutes
// and the screen dims after a while without touching the knob or buttons
#define OLED_BURNIN_SHIFT_MS 180000
#define OLED_DIM_AFTER_MS 60000
#define SAVER_HYPER_MS 3000 // stars screensaver: accelerates to light speed this long before sleep
#define OLED_DIM_DIVISOR 8
#define OLED_PIN_SDA D6
#define OLED_PIN_SCL D7
#define OLED_CONTRAST 128
// OLED I2C clock. SSD1306/SH1106 are specified for 400 kHz, but nearly all modules run at
// 1 MHz, which halves the time a screen update blocks the main loop (and HID reports).
// If the picture is garbled or the screen stays dark, go back to 400000.
#define OLED_I2C_CLOCK 1000000

// Settings menu (long press both buttons, needs the OLED). Push the knob forward /
// backward to move through the list, twist it to change a value in the editor.
// Left button = select / confirm, right button = back / cancel.
#define MENU_NAV_SIGN 1.0f          // set to -1.0f if forward/backward are swapped
#define MENU_NAV_THRESHOLD 0.35f    // normalized push needed for one step
#define MENU_NAV_RELEASE 0.15f      // push must return below this before the next step
#define MENU_EDIT_SIGN 1.0f         // set to -1.0f if left/right push changes values the wrong way
#define MENU_EDIT_THRESHOLD 0.35f   // normalized left/right push needed for one step
// Round LCD: the value editor is turned with a twist of the knob instead of a left/right push
#define MENU_TWIST_SIGN -1.0f       // clockwise (seen from above) = next value; set to 1.0f if reversed
#define MENU_TWIST_THRESHOLD 0.35f  // normalized twist needed for one step
#define MENU_NAV_REPEAT_DELAY_MS 450
#define MENU_NAV_REPEAT_MS 180

// Both buttons held (about 1 s long press) -> settings menu (without an OLED: recalibration, started on release).
// Both buttons held for at least this long -> reboot into the USB bootloader
// (the board appears as a removable drive to copy a new .uf2 onto).
#define BOOTLOADER_HOLD_MS 10000

// =============================================================================
// CALIBRATION
// Sample collection, acceptance criteria, and fit bounds.
// =============================================================================

#define CALIBRATION_SAMPLE_COUNT 100                                                               // 10..255; samples collected for calibration
#define CALIBRATION_SAMPLE_DELAY_MS 20                                                             // > 0; interval between collected samples
#define CALIBRATION_SAMPLE_TIMEOUT_MS (CALIBRATION_SAMPLE_COUNT * CALIBRATION_SAMPLE_DELAY_MS * 5) // 5x nominal collection time
#define CALIBRATION_DATA_STD_THRESHOLD 0.5f                                                        // >= 0; maximum accepted standard deviation for stable samples
#define CALIBRATION_SETTLE_DELAY_MS 750                                                            // Wait after releasing the buttons so the knob springs back before sampling

// Fit bounds constrain the calibration optimizer to physically plausible values.
// Magnetic moments use one symmetric magnitude bound, while assembly offsets
// use separate lower and upper bounds for each translation and rotation axis.
#define CALIBRATION_FIT_MOMENT_BOUNDS 0.5f // > 0; symmetric +/- fit bound in A/m^2
#define CALIBRATION_FIT_MOMENT_MIN 0.05f   // >= 0 and <= BOUNDS; minimum accepted magnitude in A/m^2

#define CALIBRATION_FIT_X_MIN -1.0f  // mm; must be <= X_MAX
#define CALIBRATION_FIT_X_MAX 1.0f   // mm; must be >= X_MIN
#define CALIBRATION_FIT_Y_MIN -1.0f  // mm; must be <= Y_MAX
#define CALIBRATION_FIT_Y_MAX 1.0f   // mm; must be >= Y_MIN
#define CALIBRATION_FIT_Z_MIN -1.0f  // mm; must be <= Z_MAX
#define CALIBRATION_FIT_Z_MAX 1.0f   // mm; must be >= Z_MIN
#define CALIBRATION_FIT_RX_MIN -1.0f // degrees; must be <= RX_MAX
#define CALIBRATION_FIT_RX_MAX 1.0f  // degrees; must be >= RX_MIN
#define CALIBRATION_FIT_RY_MIN -1.0f // degrees; must be <= RY_MAX
#define CALIBRATION_FIT_RY_MAX 1.0f  // degrees; must be >= RY_MIN
#define CALIBRATION_FIT_RZ_MIN -3.0f // degrees; must be <= RZ_MAX (was -1; spring v3 rests just over 1 deg twisted)
#define CALIBRATION_FIT_RZ_MAX 3.0f  // degrees; must be >= RZ_MIN (was 1)

// =============================================================================
// DIPOLE MODEL
// =============================================================================

// Initial magnetic moment for each magnet. Also used as the calibration start
// value when no stored calibration is available.
#define DIPOLE_MODEL_MAGNETIC_MOMENT_DEFAULT 0.18f // A*m^2

// =============================================================================
// EXTENDED KALMAN FILTER
// =============================================================================

#define EKF_PROCESS_NOISE_STD_DEFAULT 1.0f // > 0; process noise standard deviation; higher = more responsive/noisy
#define EKF_PROCESS_NOISE_STD g_rt_ekf_process_noise // menu "Smoothing": 0.4 / 1.0 / 2.5 (applied on filter re-init)
#define EKF_SENSOR_NOISE_STD 5.0f  // > 0; sensor noise standard deviation; higher = smoother/less sensor trust

// Jacobian strategy: fully recomputed every update step.
// 0: Fully numeric finite differences
// 1: Hybrid (analytic translation dB/dx,dB/dy,dB/dz + numeric rotation dB/drx,dB/dry,dB/drz)
#define EKF_JACOBIAN_MODE 1

// =============================================================================
// POSTPROCESSING
// Normalization, deadzones, and 6DoF dominant-axis isolation.
// =============================================================================
//
// Physics model assumes (USB port facing away from user):
// - x: right(+ / MAX), left(- / MIN)
// - y: forward(+ / MAX), backward(- / MIN)
// - z: up(+ / MAX), down(- / MIN)
// - rx: roll backward(+ / MAX), roll forward(- / MIN)
// - ry: pitch right(+ / MAX), pitch left(- / MIN)
// - rz: yaw left(+ / MAX), yaw right(- / MIN)
//
// HID report mapping flips y, z, ry, and rz signs for driver support. The
// normalization limits below keep the physical MIN/MAX direction convention.
// To tune asymmetric movement, decrease the corresponding positive MAX or
// negative MIN value. For example, decreasing NORMALIZATION_Z_MAX makes upward
// movement more sensitive.
// Translation limits for spring v3. Spring v2 values: X/Y 1.1, Z 0.65 up / 0.95 down,
// DEADZONE_TRANSLATION_THRESHOLD 0.075.
#define NORMALIZATION_X_MAX 0.7f  // Positive x movement for normalized +1, in mm
#define NORMALIZATION_X_MIN 0.7f  // Magnitude of negative x movement for normalized -1, in mm
#define NORMALIZATION_Y_MAX 0.7f  // Positive y movement for normalized +1, in mm
#define NORMALIZATION_Y_MIN 0.7f  // Magnitude of negative y movement for normalized -1, in mm
#define NORMALIZATION_Z_MAX 0.45f // Positive z movement for normalized +1, in mm; lower for more sensitivity
#define NORMALIZATION_Z_MIN 0.45f // Magnitude of negative z movement for normalized -1, in mm (was 0.65; 0.45 evens push-down force with the other axes)
#define NORMALIZATION_RX_MAX 4.25f // Positive rx rotation for normalized +1, in degrees
#define NORMALIZATION_RX_MIN 4.25f // Magnitude of negative rx rotation for normalized -1, in degrees
#define NORMALIZATION_RY_MAX 4.25f // Positive ry rotation for normalized +1, in degrees
#define NORMALIZATION_RY_MIN 4.25f // Magnitude of negative ry rotation for normalized -1, in degrees
#define NORMALIZATION_RZ_MAX 3.4f // Positive rz rotation for normalized +1, in degrees
#define NORMALIZATION_RZ_MIN 3.4f // Magnitude of negative rz rotation for normalized -1, in degrees

#define DEADZONE_TRANSLATION_THRESHOLD_DEFAULT 0.12f // (0.075 with v2 limits; 0.12 keeps the same deadzone in mm) Normalized x/y/z magnitude; 0.075 = 7.5% deadzone. Scales with NORMALIZATION_*: lowering the limits shrinks it physically, so raise this to compensate
#define DEADZONE_ROTATION_THRESHOLD_DEFAULT 0.075f    // Normalized rx/ry/rz magnitude; 0.075 = 7.5% deadzone
// Menu-adjustable (Response submenu); the *_DEFAULT values above are the defaults
#define DEADZONE_TRANSLATION_THRESHOLD g_rt_deadzone_translation
#define DEADZONE_ROTATION_THRESHOLD g_rt_deadzone_rotation
#define RESPONSE_CURVE_POWER g_rt_response_power
// Rotation output relative to translation (menu "Rotation": 85..200 %), applied in the HID
// report on top of the speed mode gain (so it raises the rotation top speed in modes 1/2)
#define ROTATION_GAIN_DEFAULT 1.15f
#define ROTATION_GAIN g_rt_rotation_gain
#define ISOLATION_POWER 3.0f                 // > 0; dominant-axis snapping strength; 1=none, 3=strong; 1, 2, 3, 0.5 optimized
#define RESPONSE_CURVE_POWER_DEFAULT 1.5f            // > 0; overall deflection->output curve; 1=linear (most sensitive), 3=cubic (was the old behavior); 1, 1.5, 2, 3, 0.5 optimized

// Rest-offset compensation (drift fix). The calibration fit is never exact and
// sensors drift with temperature, so the untouched knob does not read exactly
// zero. The rest pose is captured after every filter reset and then slowly
// tracked while the knob sits inside the deadzone.
#define REST_OFFSET_ENABLED 1                // 0 = off, 1 = on
#define REST_OFFSET_CAPTURE_SETTLE_S 0.5f    // EKF convergence time after a reset before capturing
#define REST_OFFSET_CAPTURE_SAMPLES 100      // Filter steps averaged for the rest pose capture
#define REST_OFFSET_CAPTURE_MAX 0.5f         // Normalized; larger poses are not treated as rest (knob held)
#define REST_OFFSET_CAPTURE_MAX_STD 0.02f    // Normalized; per-axis std required for a stable capture
#define REST_OFFSET_TRACKING_TAU_S 5.0f      // Time constant for following slow drift inside the deadzone
#define REST_OFFSET_TRACKING_WINDOW 2.0f     // >= 1; also track (slowly) up to this multiple of the deadzone
#define REST_OFFSET_TRACKING_OUTER_TAU_S 10.0f // Slower time constant between the deadzone and the window

// =============================================================================
// HID OUTPUT
// =============================================================================

// USB identity reported to the host. 3DxWare (Windows/macOS) only binds to
// genuine 3Dconnexion VID/PIDs, so the device impersonates a real model.
// Applied at runtime; keep usb_pid / usb_product in platformio.ini in sync so
// the very first enumeration already matches.
//
// SPACEMOUSE_MODEL selects which device is emulated:
//   1 = SpaceMouse Compact (wired, 2 buttons)         PID 0xC635
//       Split axis reports: ID 1 = X,Y,Z / ID 2 = Rx,Ry,Rz, 16-bit button report (ID 3)
//   2 = SpaceMouse Pro Wireless, cabled               PID 0xC631
//       Single 6-axis report (ID 1), 32-bit button report (ID 3)
#define SPACEMOUSE_MODEL 1

#define SPACEMOUSE_USB_VID 0x256F
#define SPACEMOUSE_USB_MANUFACTURER "3Dconnexion"
#if SPACEMOUSE_MODEL == 1
#define SPACEMOUSE_USB_PID 0xC635
#define SPACEMOUSE_USB_PRODUCT "SpaceMouse Compact"
#define SPACEMOUSE_SPLIT_AXIS_REPORTS 1
#define SPACEMOUSE_BUTTON_REPORT_BITS 16
#elif SPACEMOUSE_MODEL == 2
#define SPACEMOUSE_USB_PID 0xC631
#define SPACEMOUSE_USB_PRODUCT "SpaceMouse Pro Wireless (cabled)"
#define SPACEMOUSE_SPLIT_AXIS_REPORTS 0
#define SPACEMOUSE_BUTTON_REPORT_BITS 32
#else
#error "Unknown SPACEMOUSE_MODEL"
#endif

// Positive HID logical limit; the report range is [-AXIS_LIMIT, +AXIS_LIMIT].
// Must stay within the signed 16-bit range; no runtime clamp is applied.
#define AXIS_LIMIT 350 // 1..32767; 350 matches genuine 3Dconnexion devices (3DxWare scales to this range)

// Accept commands from 3DxWare: "LEDs Active" (LED output report ID 4) and
// device commands such as "Calibrate" (vendor feature reports IDs 5..19).
// Set 0 to fall back to the plain input-only HID descriptor.
#define HID_HOST_COMMANDS_ENABLED 1

// Axes reports are sent as soon as Core 1 delivers a new pose (no fixed report
// interval, ported from upstream PR #6); the USB poll interval is 1 ms.

// =============================================================================
// WATCHDOG
// The hardware watchdog reboots the mouse if the main loop hangs or core 1 stops
// processing sensor samples. Long, known-blocking work (calibration fit, firmware update
// over the serial port) pauses it. 0 = off.
// =============================================================================
#define WATCHDOG_TIMEOUT_MS 2000
#define WATCHDOG_CORE1_STALL_MS 1000 // core 1 may leave a sensor sample unprocessed this long

// =============================================================================
// DEBUGGING AND PROFILING
// =============================================================================

// Profiling levels: 0 = off, 1 = lightweight throughput telemetry, 2 = detailed sections.
#define PERFORMANCE_PROFILING_LEVEL 0 // 0..2; values >2 behave like level 2

#if PERFORMANCE_PROFILING_LEVEL > 0
#define ENABLE_PERFORMANCE_PROFILING 1
#endif

#define PERFORMANCE_PRINT_INTERVAL_MS 3000

// Central debug switches (0 = off, 1 = on)
#define DEBUG_MAIN_SERIAL 0
#define DEBUG_POSE_SERIAL 0 // Set 1 to stream raw/corrected pose at 10 Hz (CSV lines starting with POSE)
#define DEBUG_MAIN_PRINT_CORE1_DURATION 0
#define DEBUG_STATE_MACHINE_SERIAL 0
#define DEBUG_CALIBRATION_SERIAL 0
#define DEBUG_DIPOLE_MODEL_SERIAL 0
#define DEBUG_KALMAN_FILTER_SERIAL 0
#define DEBUG_HID_COMMANDS_SERIAL 0 // Log commands received from 3DxWare (lines starting with HIDSET / HIDGET)
