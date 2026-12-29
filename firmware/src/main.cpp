#include <Arduino.h>

#include "config.h"

#include "button_controller.h"
#include "calibration.h"
#include "core_mailbox.h"
#include "dipole_model.h"
#include "extended_kalman_filter.h"
#include "hall_controller.h"
#include "hid_controller.h"
#include "led_controller.h"
#include "normalization.h"
// Included in every display variant: the settings / menu code shares the display enums
// (only the display object and its calls depend on the display type: HOME_DISPLAY = oledDisplay or roundDisplay)
#include "oled_display.h"
#include <Updater.h> // serial firmware update, independent of the display
#include "games.h"
#include "performance_profiler.h"
#include "power_manager.h"
#include "rest_offset.h"
#include "sleep_controller.h"
#include "state_machine.h"

#include <LittleFS.h>
#include "fs_migration.h"
#include "lite_profiler.h"
#include "lcd_test.h"
#include "round_display.h"
#include "watchdog.h"
#include "hardware/watchdog.h"

#if DEBUG_MAIN_SERIAL
#include "helpers.h"
#endif

#if DEBUG_MAIN_SERIAL
#define MAIN_LOG_PRINT(...) Serial.print(__VA_ARGS__)
#define MAIN_LOG_PRINTLN(...) Serial.println(__VA_ARGS__)
#define MAIN_LOG_PRINTF(...) Serial.printf(__VA_ARGS__)
#else
#define MAIN_LOG_PRINT(...)                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                            \
    do {                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                               \
    } while (0)
#define MAIN_LOG_PRINTLN(...)                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                          \
    do {                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                               \
    } while (0)
#define MAIN_LOG_PRINTF(...)                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                           \
    do {                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                               \
    } while (0)
#endif

#if DEBUG_MAIN_PRINT_CORE1_DURATION || DEBUG_MAIN_SERIAL
#define MAIN_TIMING_LOG_PRINT(...) Serial.print(__VA_ARGS__)
#define MAIN_TIMING_LOG_PRINTLN(...) Serial.println(__VA_ARGS__)
#define MAIN_TIMING_LOG_PRINTF(...) Serial.printf(__VA_ARGS__)
#else
#define MAIN_TIMING_LOG_PRINT(...)                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                     \
    do {                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                               \
    } while (0)
#define MAIN_TIMING_LOG_PRINTLN(...)                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   \
    do {                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                               \
    } while (0)
#define MAIN_TIMING_LOG_PRINTF(...)                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                    \
    do {                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                               \
    } while (0)
#endif

/*
    GLOBAL OBJECTS
*/

#ifdef BOARD_RP2350
// For RP2350, use the alternate I2C pins (SDA1, SCL1) for Wire1
HallSensorController hallController = HallSensorController(Wire1, PIN_MAG1_LS, PIN_MAG2_LS, PIN_MAG3_LS);
#else
// For RP2040, use the default I2C pins (SDA, SCL) for Wire
HallSensorController hallController = HallSensorController(Wire, PIN_MAG1_LS, PIN_MAG2_LS, PIN_MAG3_LS);
#endif
LEDController ledController = LEDController(PIN_LED_LS, PIN_LED_DATA, LED_COUNT);
DipoleModel dipoleModel = DipoleModel();
ExtendedKalmanFilter ekf = ExtendedKalmanFilter();
ButtonController buttonController = ButtonController(PIN_LEFT_BTN, PIN_RIGHT_BTN);
StateMachine stateMachine = StateMachine(ledController, dipoleModel);
HIDController hidController = HIDController();
SleepController sleepController = SleepController();
#if OLED_ENABLED
OledDisplay oledDisplay;
#define HOME_DISPLAY oledDisplay
#elif ROUND_LCD_ENABLED
RoundDisplay roundDisplay;
#define HOME_DISPLAY roundDisplay
#endif

float latest_estimated_state[12] = {0.0f};

// Written by Core 1, read by Core 0 (unsynchronized; fine for display / debug)
// Raw = filtered pose before the rest offset correction (Diagnostics > Center)
volatile float g_dbg_raw_pose[6] = {0.0f};
#if DEBUG_POSE_SERIAL
volatile float g_dbg_corrected_pose[6] = {0.0f};
#endif

// Current HID button bits sent to the host (bit 0 = left, bit 1 = right)
uint16_t g_hid_buttons = 0;

// After the calibration combo, ignore button presses until both are released,
// so the combo itself is not forwarded to the host as button presses.
bool g_suppress_buttons_until_release = false;

// Calibration combo recognized; calibration starts once both buttons are released
// (so the knob is not pressed while samples are collected)
bool g_calibration_armed = false;

// Sleep timer restart point: refreshed every loop while the menu is open or the
// device is not in a running state (calibration, sensor recovery, ...)
uint32_t g_sleep_timer_restart_ms = 0;
// Sensor fault handling: a fault that a reconnect fixes within SENSOR_ERROR_SHOW_DELAY_MS
// stays invisible (screen/LEDs keep their previous state); only a lasting one is shown.
constexpr uint32_t SENSOR_ERROR_SHOW_DELAY_MS = 3500; // covers two reconnect attempts
uint32_t g_sensor_fault_since_ms = 0;  // 0 = no fault in progress
bool g_sensor_fault_from_sleep = false; // fault started in SLEEP: go back to sleep after recovery
bool g_sensor_fault_shown = false;
int g_dbg_oled_status = -1; // last status given to the OLED (#STATE diagnostics)

// Time since both buttons have been held together (0 = not both held)
uint32_t g_both_buttons_held_since_ms = 0;

// Runtime-adjustable settings referenced by config.h (LED_BRIGHTNESS etc.)
uint8_t g_rt_led_brightness = LED_BRIGHTNESS_DEFAULT;
uint32_t g_rt_led_running_color = LED_RUNNING_COLOR_DEFAULT;
bool g_rt_glow_enabled = true;
uint32_t g_rt_glow_color = LED_INPUT_GLOW_COLOR_DEFAULT;
uint32_t g_rt_inactivity_timeout_ms = RUNNING_STATE_INACTIVITY_TIMEOUT_MS_DEFAULT;
float g_rt_deadzone_translation = DEADZONE_TRANSLATION_THRESHOLD_DEFAULT;
float g_rt_deadzone_rotation = DEADZONE_ROTATION_THRESHOLD_DEFAULT;
float g_rt_response_power = RESPONSE_CURVE_POWER_DEFAULT;
float g_rt_ekf_process_noise = EKF_PROCESS_NOISE_STD_DEFAULT;
float g_rt_rotation_gain = ROTATION_GAIN_DEFAULT;

// Sensitivity mode (1..3), cycled by clicking both buttons together
uint8_t g_sensitivity_mode = SENSITIVITY_MODE_DEFAULT;
// Precision mode (double click on the chosen button): speed x the precision factor
bool g_precision_on = false;
float g_precision_factor = 1.0f; // 1 when off
// Blink the current mode once normal operation starts (power-up, wake from sleep)
bool g_show_mode_pending = true;


namespace {
    constexpr const char* kSensitivityFile = "/sensitivity.bin";

    float sensitivity_gain(uint8_t mode)
    {
        switch (mode) {
            case 1: return SENSITIVITY_GAIN_MODE1;
            case 3: return SENSITIVITY_GAIN_MODE3;
            case 4: return SENSITIVITY_GAIN_MODE4;
            default: return SENSITIVITY_GAIN_MODE2;
        }
    }

    // Gain sent to the HID controller: speed mode x precision mode
    float output_gain()
    {
        return sensitivity_gain(g_sensitivity_mode) * g_precision_factor;
    }

    // Speed in percent, mode 2 = 100%
    long sensitivity_percent(uint8_t mode)
    {
        return lroundf(sensitivity_gain(mode) * 100.0f / SENSITIVITY_PERCENT_REF);
    }

    void sensitivity_percent_text(uint8_t mode, char* buf, size_t len)
    {
        snprintf(buf, len, "%ld%%", sensitivity_percent(mode));
    }

    void load_sensitivity_mode()
    {
        File f = LittleFS.open(kSensitivityFile, "r");
        if (f) {
            const int v = f.read();
            if (v >= 1 && v <= SENSITIVITY_MODE_COUNT) {
                g_sensitivity_mode = static_cast<uint8_t>(v);
            }
            f.close();
        }
    }

    void save_sensitivity_mode()
    {
        File f = LittleFS.open(kSensitivityFile, "w");
        if (f) {
            f.write(g_sensitivity_mode);
            f.close();
        }
    }

    void show_sensitivity_mode()
    {
#ifdef HOME_DISPLAY
        // The display shows the mode; the LED blinks are only a fallback without it
        if (HOME_DISPLAY.present()) {
            return;
        }
#endif
        // Blink the mode number: 1..4 green blinks
        ledController.queue_blinking_animation(SENSITIVITY_LED_COLOR, SENSITIVITY_LED_BLINK_MS, SENSITIVITY_LED_BLINK_MS, g_sensitivity_mode);
    }

    void cycle_sensitivity_mode()
    {
        g_sensitivity_mode = g_sensitivity_mode >= SENSITIVITY_MODE_COUNT ? 1 : g_sensitivity_mode + 1;
        hidController.setOutputGain(output_gain());
        save_sensitivity_mode();
        show_sensitivity_mode();
    }

    // ---- Button handling with chord (both buttons) detection ----
    // A press is held back for BUTTON_CHORD_WINDOW_MS. If the other button joins
    // within that window, the pair is a chord: never sent to the host, used for
    // device functions (click = sensitivity, long hold = settings menu, long hold = calibration,
    // 10 s hold = bootloader). Otherwise the press is reported normally.
    struct ChordState {
        bool prev_left = false;
        bool prev_right = false;
        bool pending = false;          // a press waiting for the chord window
        uint16_t pending_mask = 0;     // which button(s) started the pending press
        uint32_t pending_since_ms = 0;
        bool chord = false;            // both buttons down as a chord
        uint32_t chord_start_ms = 0;
        uint16_t tap_release_mask = 0; // buttons pressed and released inside the window
        uint32_t tap_release_at_ms = 0;
    } g_chord;

    bool is_running_state(StateMachine::State state)
    {
        return state == StateMachine::State::RUNNING || state == StateMachine::State::RUNNING_WITHOUT_CALIBRATION;
    }

    // Sensor fault during operation: retried quietly; screen/LEDs only show it when it lasts
    void begin_sensor_fault(uint32_t now, bool from_sleep)
    {
        if (g_sensor_fault_since_ms == 0) {
            g_sensor_fault_since_ms = now != 0 ? now : 1u; // never 0 (and never in the future: now | 1 was, and underflowed)
            g_sensor_fault_from_sleep = from_sleep;
            g_sensor_fault_shown = false;
            stateMachine.set_sensor_error_quiet(true);
        }
    }

    void update_sensor_fault(uint32_t now)
    {
        if (g_sensor_fault_since_ms != 0 && !g_sensor_fault_shown && static_cast<int32_t>(now - g_sensor_fault_since_ms) > static_cast<int32_t>(SENSOR_ERROR_SHOW_DELAY_MS)) {
            g_sensor_fault_shown = true;
            stateMachine.set_sensor_error_quiet(false);
            ledController.set_spinner(LED_ERROR_COLOR, 100, true, LEDController::SubMode::SPINNER_FULL);
        }
    }

    void end_sensor_fault()
    {
        g_sensor_fault_since_ms = 0;
        g_sensor_fault_shown = false;
        stateMachine.set_sensor_error_quiet(false);
    }

    void enter_running_state()
    {
        if (stateMachine.has_calibration()) {
            stateMachine.enter_RUNNING(); // does nothing if already in RUNNING state
        }
        else {
            stateMachine.enter_RUNNING_WITHOUT_CALIBRATION(); // does nothing if already in RUNNING_WITHOUT_CALIBRATION state
        }
    }

    // ---- User settings (changed from the on-device menu, stored in flash) ----
    // Languages: index 0 = Ukrainian (default), 1 = English. Strings are UTF-8.
    constexpr uint8_t kLangCount = 2;
    constexpr uint8_t LANG_UK = 0;
    constexpr uint8_t LANG_EN = 1;

    struct ColorOption {
        const char* name[kLangCount];
        uint32_t color;
    };
    constexpr ColorOption kColors[] = {
        {{"Білий", "White"}, 0xFFFFFF},
        {{"Червоний", "Red"}, 0xFF0000},
        {{"Помаранч.", "Orange"}, 0xFF5000},
        {{"Жовтий", "Yellow"}, 0xFFC000},
        {{"Зелений", "Green"}, 0x00FF00},
        {{"Блакитний", "Cyan"}, 0x00FFFF},
        {{"Синій", "Blue"}, 0x0000FF},
        {{"Фіолетов.", "Purple"}, 0x8000FF},
        {{"Рожевий", "Pink"}, 0xFF0080},
    };
    constexpr uint8_t kColorCount = sizeof(kColors) / sizeof(kColors[0]);

    const char* const kOffName[kLangCount] = {"Вимк.", "Off"};
    const char* const kOnName[kLangCount] = {"Увімк.", "On"};
    const char* const kPowerAnimNames[kLangCount][2] = {{"Діафрагма", "Кінескоп"}, {"Iris", "CRT TV"}};
    // Round LCD look: theme and wallpaper (0 = none, 1..10 = round_wallpaper.cpp designs)
    const char* const kUiThemeNames[kLangCount][2] = {{"Темна", "Світла"}, {"Dark", "Light"}};
    constexpr uint8_t kWallpaperCount = 11;
    const char* const kWallpaperNames[kLangCount][kWallpaperCount] = {
        {"Немає", "Сяйво", "Захід", "Океан", "Туманність", "Пастель", "Лава", "Ліс", "Хвилі", "Шовк", "Призма"},
        {"None", "Aurora", "Sunset", "Ocean", "Nebula", "Pastel", "Lava", "Forest", "Ripples", "Silk", "Prism"},
    };
    const char* const kLevelNames[] = {"", "1", "2", "3", "4", "5"}; // [0] = Off (localized)
    constexpr uint8_t kLedBrightness[] = {0, 10, 20, 40, 80, 160};   // index 0 = LEDs off
    // Screen brightness 1..10 in 10 % steps; level 1 still lights the screen (the old level 1 = 1/255
    // was practically off on the round LCD's gamma-corrected backlight). Index 0 unused.
    constexpr uint8_t kScreenLevelCount = 10;
    constexpr uint8_t kScreenContrast[kScreenLevelCount + 1] = {0, 26, 51, 77, 102, 128, 153, 179, 204, 230, 255};
    const char* const kScreenLevelNames[kScreenLevelCount + 1] = {"", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10"};

    // Sleep timeout code: 0 = 30 s, 1..60 = minutes, 61 = never
    constexpr uint8_t kSleepNever = 61;
    constexpr uint8_t kSleepCount = kSleepNever + 1;
    uint32_t sleep_ms(uint8_t code)
    {
        return code == 0 ? 30000u : (code >= kSleepNever ? 0xFFFFFFFFu : code * 60000u);
    }

    // Screensaver: 0 = off, 1..max minutes; it must start at least a minute before sleep
    // (sleep 1 min or less: no screensaver), at most 60 min
    uint8_t saver_max_minutes(uint8_t sleep_code)
    {
        if (sleep_code >= kSleepNever) {
            return 60;
        }
        return sleep_code <= 1 ? 0 : sleep_code - 1;
    }

    uint8_t saver_option_count(uint8_t sleep_code)
    {
        return saver_max_minutes(sleep_code) + 1;
    }

    const char* const kLanguageNames[kLangCount] = {"Українська", "English"};

    // Settings menu auto-close after this long without input
    const char* const kMenuTimeoutNames[kLangCount][6] = {
        {"10 с", "20 с", "30 с", "1 хв", "2 хв", "Ніколи"},
        {"10 s", "20 s", "30 s", "1 min", "2 min", "Never"},
    };
    constexpr uint32_t kMenuTimeoutMs[] = {10000, 20000, 30000, 60000, 120000, 0};
    constexpr uint8_t kMenuTimeoutCount = sizeof(kMenuTimeoutMs) / sizeof(kMenuTimeoutMs[0]);

    struct UserSettings {
        uint8_t version = 17;
        uint8_t led_color = 0;    // kColors index
        uint8_t led_level = 3;    // kLedBrightness index (3 = 40 = old default)
        uint8_t glow_color = 6;   // 0 = off, else kColors index + 1 (6 = Cyan)
        uint8_t screen_level = 4; // kScreenContrast index 1..10 (v15; 1..5 before)
        uint8_t sleep_index = 1;  // sleep code (sleep_ms(): 0 = 30 s, 1..60 min, 61 = never); v10 stored a table index
        uint8_t language = LANG_UK;
        uint8_t menu_timeout = 2; // kMenuTimeoutMs index (2 = 30 s)
        uint8_t boot_animation = 1; // OLED power-up animation on/off
        // v5: Response submenu
        uint8_t curve = 1;     // kCurvePower index (1 = 1.5, the old fixed value)
        uint8_t dz_trans = 2;  // kDeadzoneTrans index (2 = 0.12)
        uint8_t dz_rot = 2;    // kDeadzoneRot index (2 = 0.075)
        uint8_t smoothing = 1; // kProcessNoise index (1 = 1.0)
        uint8_t precision = 0; // 0 = off, 1 = left button, 2 = right button
        // v6
        uint8_t rot_pct = 115; // v7: rotation gain in percent (v6 stored a table index here)
        uint8_t prec_pct = 25; // v8: precision mode speed in percent (5..95, 5 % steps)
        uint8_t layout = 0;    // v9: home screen layout (OledDisplay::Layout)
        uint8_t saver = 1;     // screensaver minutes (0 = off); v9 stored 0/1, v10 a table index
        uint8_t saver_theme = 0; // v12: OledDisplay::SaverTheme
        char saver_text[32] = "MK2"; // v13: text of the "Text" screensaver theme (UTF-8)
        uint8_t saver_led = 1;       // v14: LEDs during the screensaver: 0 = on, 1 = breathing, 2 = off
        uint8_t power_anim = 0;      // v16: round LCD sleep / wake effect: 0 = iris, 1 = CRT TV
        uint8_t ui_theme = 0;        // v17: round LCD look: 0 = dark, 1 = light
        uint8_t wallpaper = 0;       // v17: round LCD home / menu background: 0 = none, 1..10
    } g_settings;

    constexpr uint8_t kRotationPctMin = 50;
    constexpr uint8_t kRotationPctMax = 200;

    constexpr float kCurvePower[] = {1.0f, 1.5f, 2.0f, 3.0f};
    constexpr uint8_t kCurveCount = 4;
    constexpr float kDeadzoneTrans[] = {0.06f, 0.09f, 0.12f, 0.15f, 0.20f};
    const char* const kDeadzoneTransNames[] = {"6%", "9%", "12%", "15%", "20%"};
    constexpr float kDeadzoneRot[] = {0.04f, 0.06f, 0.075f, 0.10f, 0.15f};
    const char* const kDeadzoneRotNames[] = {"4%", "6%", "7.5%", "10%", "15%"};
    constexpr uint8_t kDeadzoneCount = 5;
    constexpr float kProcessNoise[] = {0.4f, 1.0f, 2.5f};
    constexpr uint8_t kSmoothingCount = 3;

    constexpr const char* kSettingsFile = "/settings.bin";

    // LED on/off as requested by 3DxWare ("LEDs Active"), combined with the menu setting
    bool g_host_leds_on = true;

    void apply_settings()
    {
        const UserSettings& s = g_settings;
        g_rt_led_running_color = kColors[s.led_color].color;
        g_rt_led_brightness = s.led_level ? kLedBrightness[s.led_level] : kLedBrightness[1];
        g_rt_glow_enabled = s.glow_color != 0;
        g_rt_glow_color = s.glow_color ? kColors[s.glow_color - 1].color : 0;
        g_rt_inactivity_timeout_ms = sleep_ms(s.sleep_index);
        g_rt_response_power = kCurvePower[s.curve];
        g_rt_deadzone_translation = kDeadzoneTrans[s.dz_trans];
        g_rt_deadzone_rotation = kDeadzoneRot[s.dz_rot];
        g_rt_rotation_gain = s.rot_pct * 0.01f;
        if (g_rt_ekf_process_noise != kProcessNoise[s.smoothing]) {
            // The filter takes the noise setting when it is (re-)initialized
            g_rt_ekf_process_noise = kProcessNoise[s.smoothing];
            CoreMailbox::requestFilterReset();
        }
        ledController.set_host_enabled(g_host_leds_on && s.led_level != 0);
#ifdef HOME_DISPLAY
        HOME_DISPLAY.setContrast(kScreenContrast[s.screen_level]);
#if ROUND_LCD_ENABLED
        HOME_DISPLAY.setPowerAnimation(s.power_anim);
        HOME_DISPLAY.setStyle(s.ui_theme, s.wallpaper);
#endif
        HOME_DISPLAY.setLayout(s.layout);
        HOME_DISPLAY.setScreensaver(s.saver * 60000u);
        HOME_DISPLAY.setScreensaverTheme(s.saver_theme);
        HOME_DISPLAY.setScreensaverText(s.saver_text);
        HOME_DISPLAY.setLanguage(s.language == LANG_EN ? OledDisplay::LANG_EN : OledDisplay::LANG_UK);
#endif
        // Re-render the running light with the new color/brightness
        if (stateMachine.get_state() == StateMachine::State::RUNNING) {
            ledController.set_solid(LED_RUNNING_COLOR);
        }
    }

    void load_settings()
    {
        File f = LittleFS.open(kSettingsFile, "r");
        if (f) {
            uint8_t buf[sizeof(UserSettings)] = {0};
            const int n = f.read(buf, sizeof(buf));
            f.close();
            // Bytes stored by each file version; newer fields keep their defaults
            static const uint8_t kStoredSize[] = {0, 6, 7, 8, 9, 14, 15, 15, 16, 18, 18, 18, 19, 51, 52, 52, 53, 55};
            const uint8_t ver = n > 0 ? buf[0] : 0;
            if (ver < 1 || ver > 17 || n < kStoredSize[ver]) {
                return;
            }
            UserSettings s;
            memcpy(&s, buf, kStoredSize[ver]);
            if (ver == 6) {
                // v6 stored an index into 85/100/115/130/150/175/200 %
                static const uint8_t kV6Pct[] = {85, 100, 115, 130, 150, 175, 200};
                s.rot_pct = s.rot_pct < sizeof(kV6Pct) ? kV6Pct[s.rot_pct] : 115;
            }
            if (ver <= 10) {
                // v10 and older: sleep was an index into 30 s / 1 / 2 / 5 / 10 min / never
                static const uint8_t kOldSleep[] = {0, 1, 2, 5, 10, kSleepNever};
                s.sleep_index = s.sleep_index < sizeof(kOldSleep) ? kOldSleep[s.sleep_index] : 1;
                if (ver == 10) {
                    // index into off / 30 s / 1 / 2 / 5 / 10 min
                    static const uint8_t kOldSaver[] = {0, 1, 1, 2, 5, 10};
                    s.saver = s.saver < sizeof(kOldSaver) ? kOldSaver[s.saver] : 1;
                }
                else if (ver == 9) {
                    s.saver = s.saver ? 1 : 0; // on/off
                }
                else {
                    s.saver = 1; // not stored yet: default
                }
            }
            s.saver_text[sizeof(s.saver_text) - 1] = 0;
            if (ver < 13 || !s.saver_text[0]) {
                snprintf(s.saver_text, sizeof(s.saver_text), "MK2");
            }
            if (ver <= 14) {
                // v14 and older: 5 screen levels (contrast 1 / 40 / 100 / 180 / 255) -> nearest of 10
                static const uint8_t kOldScreen[] = {4, 1, 2, 4, 7, 10};
                s.screen_level = s.screen_level < sizeof(kOldScreen) ? kOldScreen[s.screen_level] : 4;
            }
            s.version = 17;
            const bool ok = s.saver_led <= 2 && s.power_anim <= 1 && s.ui_theme <= 1 && s.wallpaper < kWallpaperCount && s.led_color < kColorCount && s.led_level <= 5 && s.glow_color <= kColorCount && s.screen_level >= 1 && s.screen_level <= kScreenLevelCount && s.sleep_index < kSleepCount && s.language < kLangCount && s.menu_timeout < kMenuTimeoutCount && s.boot_animation <= 1 && s.curve < kCurveCount && s.dz_trans < kDeadzoneCount && s.dz_rot < kDeadzoneCount && s.smoothing < kSmoothingCount && s.precision <= 2 && s.rot_pct >= kRotationPctMin && s.rot_pct <= kRotationPctMax && s.prec_pct >= 5 && s.prec_pct <= 95 && s.prec_pct % 5 == 0 && s.layout < OledDisplay::LAYOUT_COUNT && s.saver <= 60 && s.saver_theme < OledDisplay::SAVER_THEME_COUNT;
            if (ok) {
                if (s.saver >= saver_option_count(s.sleep_index)) {
                    s.saver = saver_option_count(s.sleep_index) - 1;
                }
                g_settings = s;
            }
        }
    }

    void save_settings()
    {
        File f = LittleFS.open(kSettingsFile, "w");
        if (f) {
            f.write(reinterpret_cast<const uint8_t*>(&g_settings), sizeof(g_settings));
            f.close();
        }
    }

    // ---- Settings menu on the OLED ----
    // Double click both buttons opens it. Push the knob forward / backward to move
    // through the list; push it left/right to change a value in the full-screen editor.
    // Left button = select / confirm, right button = back / cancel.
    enum MenuItem : uint8_t {
        MENU_SPEED,
        MENU_LED_COLOR,
        MENU_LED_LEVEL,
        MENU_GLOW,
        MENU_SCREEN,
        MENU_SLEEP,
        MENU_LANGUAGE,
        MENU_CALIBRATE,
        MENU_EXIT, // unused: right button closes the menu
        MENU_MENU_TIMEOUT,
        MENU_BOOT_ANIM,
        MENU_LEDS, // opens the LED submenu
        MENU_BACK, // unused: right button goes back
        MENU_REBOOT,     // opens the reboot submenu
        MENU_RESTART,    // restart the firmware
        MENU_BOOTLOADER, // reboot into the USB flashing mode (UF2 drive)
        MENU_INFO,       // opens the information screen
        MENU_RESPONSE,      // opens the response submenu
        MENU_CURVE,         // response curve
        MENU_DZ_TRANS,      // deadzone, translation
        MENU_DZ_ROT,        // deadzone, rotation
        MENU_SMOOTHING,     // filter smoothing
        MENU_PRECISION,     // precision hold button
        MENU_DIAG,          // opens the diagnostics screen
        MENU_FACTORY_RESET, // asks, then deletes settings / calibration / usage and reboots
        MENU_ROT_GAIN,      // rotation speed relative to translation
        MENU_PREC_GAIN,     // precision mode speed
        MENU_DISPLAY,       // opens the display submenu
        MENU_LAYOUT,        // home screen layout
        MENU_SAVER,         // screensaver
        MENU_SAVER_THEME,   // opens the screensaver theme list
        MENU_THEME_CUBE,    // theme list rows, in OledDisplay::SaverTheme order
        MENU_THEME_STARS,
        MENU_THEME_RAIN,
        MENU_THEME_LIFE,
        MENU_THEME_LISSAJOUS,
        MENU_THEME_TEXT,
        MENU_THEME_MATRIX,
        MENU_THEME_SNOW,
        MENU_THEME_EYES,
        MENU_THEME_TESSERACT,
        MENU_SAVER_TEXT,    // edit the text of the "Text" theme
        MENU_SAVER_MENU,    // opens the screensaver submenu (timeout + theme)
        MENU_SAVER_LED,     // LEDs during the screensaver: on / breathing / off
        MENU_POWER_ANIM,    // round LCD: sleep / wake effect (iris / CRT TV)
        MENU_UI_THEME,      // round LCD: dark / light
        MENU_WALLPAPER,     // round LCD: home / menu background
        MENU_COUNT,
    };
    const char* const kMenuLabels[kLangCount][MENU_COUNT] = {
        {"Швидкість", "Колір", "Яскравість", "Світіння", "Яскравість екр.", "Сон через", "Мова", "Калібрування", "Вихід", "Автозакриття", "Заставка", "Світлодіоди", "Назад", "Перезавантаження", "Перезапуск", "Режим прошивки", "Інформація", "Відгук", "Крива", "Зона зсуву", "Зона нахилу", "Згладжування", "Точний режим", "Діагностика", "Скинути все", "Обертання", "Точна швидкість", "Екран", "Вигляд", "Затримка", "Тема", "Куб", "Зорі", "Дощ", "Життя", "Лісажу", "Напис", "Матриця", "Сніг", "Очі", "Тесеракт", "Текст", "Зберігач", "Підсвітка", "Ефект сну", "Тема", "Шпалери"}, // game names are not translated
        {"Speed", "Color", "Brightness", "Motion glow", "Screen bright.", "Sleep after", "Language", "Calibrate", "Exit", "Menu timeout", "Boot animation", "LEDs", "Back", "Reboot", "Restart", "Flashing mode", "Info", "Response", "Curve", "Deadzone push", "Deadzone tilt", "Smoothing", "Precision btn", "Diagnostics", "Factory reset", "Rotation", "Precision speed", "Display", "Home view", "Delay", "Theme", "Cube", "Stars", "Rain", "Life", "Lissajous", "Text", "Matrix", "Snow", "Eyes", "Tesseract", "Text", "Screensaver", "LEDs", "Sleep effect", "Theme", "Wallpaper"},
    };
    // Menu pages: main page and the LED submenu
    constexpr uint8_t PAGE_MAIN = 0;
    constexpr uint8_t PAGE_LEDS = 1;
    constexpr uint8_t PAGE_REBOOT = 2;
    constexpr uint8_t PAGE_GAMES = 3; // unused (the games list was removed; the game is an Info easter egg)
    constexpr uint8_t PAGE_RESPONSE = 4;
    constexpr uint8_t PAGE_DISPLAY = 5;
    constexpr uint8_t PAGE_THEMES = 6;
    constexpr uint8_t PAGE_SAVER = 7;
    constexpr uint8_t kPageCount = 8;
    // Screensaver page: delay, then (below a divider) the theme list, then the text row
    constexpr uint8_t kSaverPage[] = {MENU_SAVER, MENU_SAVER_LED, MENU_THEME_CUBE, MENU_THEME_STARS, MENU_THEME_RAIN, MENU_THEME_LIFE, MENU_THEME_LISSAJOUS, MENU_THEME_TEXT, MENU_THEME_MATRIX, MENU_THEME_SNOW, MENU_THEME_EYES, MENU_THEME_TESSERACT, MENU_SAVER_TEXT};
    // Where "back" goes from a page
    uint8_t page_parent(uint8_t page)
    {
        switch (page) {
            case PAGE_THEMES: return PAGE_SAVER;
            case PAGE_SAVER: return PAGE_DISPLAY;
            default: return PAGE_MAIN;
        }
    }
    constexpr uint8_t kThemesPage[] = {MENU_THEME_CUBE, MENU_THEME_STARS, MENU_THEME_RAIN, MENU_THEME_LIFE, MENU_THEME_LISSAJOUS, MENU_THEME_TEXT, MENU_THEME_MATRIX, MENU_THEME_SNOW, MENU_THEME_EYES, MENU_THEME_TESSERACT, MENU_SAVER_TEXT};
    constexpr uint8_t kMainPage[] = {MENU_CALIBRATE, MENU_SPEED, MENU_RESPONSE, MENU_LEDS, MENU_DISPLAY, MENU_LANGUAGE, MENU_INFO, MENU_DIAG, MENU_REBOOT};
#if ROUND_LCD_ENABLED
    constexpr uint8_t kDisplayPage[] = {MENU_SCREEN, MENU_UI_THEME, MENU_WALLPAPER, MENU_LAYOUT, MENU_SAVER_MENU, MENU_SLEEP, MENU_POWER_ANIM, MENU_MENU_TIMEOUT, MENU_BOOT_ANIM};
#else
    constexpr uint8_t kDisplayPage[] = {MENU_SCREEN, MENU_LAYOUT, MENU_SAVER_MENU, MENU_SLEEP, MENU_MENU_TIMEOUT, MENU_BOOT_ANIM};
#endif
    // right button = back / close: no Back / Exit rows // calibrate first: reachable without moving the knob
    constexpr uint8_t kLedPage[] = {MENU_LED_COLOR, MENU_LED_LEVEL, MENU_GLOW};
    constexpr uint8_t kRebootPage[] = {MENU_RESTART, MENU_BOOTLOADER, MENU_FACTORY_RESET};
    constexpr uint8_t kResponsePage[] = {MENU_CURVE, MENU_ROT_GAIN, MENU_DZ_TRANS, MENU_DZ_ROT, MENU_SMOOTHING, MENU_PRECISION, MENU_PREC_GAIN};
    const char* const kPageTitle[kLangCount][kPageCount] = {{"Налаштування", "Світлодіоди", "Перезавантаження", "Ігри", "Відгук", "Екран", "Тема зберігача", "Зберігач екрана"}, {"Settings", "LEDs", "Reboot", "Games", "Response", "Display", "Screensaver theme", "Screensaver"}};

    const uint8_t* page_items(uint8_t page, uint8_t& count)
    {
        if (page == PAGE_LEDS) {
            count = sizeof(kLedPage);
            return kLedPage;
        }
        if (page == PAGE_REBOOT) {
            count = sizeof(kRebootPage);
            return kRebootPage;
        }
        if (page == PAGE_RESPONSE) {
            count = sizeof(kResponsePage);
            return kResponsePage;
        }
        if (page == PAGE_DISPLAY) {
            count = sizeof(kDisplayPage);
            return kDisplayPage;
        }
        if (page == PAGE_SAVER) {
            // The text row only exists while the "Text" theme is selected
            count = g_settings.saver_theme == OledDisplay::SAVER_TEXT ? sizeof(kSaverPage) : sizeof(kSaverPage) - 1;
            return kSaverPage;
        }
        if (page == PAGE_THEMES) {
            // The text row only exists while the "Text" theme is selected
            count = g_settings.saver_theme == OledDisplay::SAVER_TEXT ? sizeof(kThemesPage) : sizeof(kThemesPage) - 1;
            return kThemesPage;
        }
        count = sizeof(kMainPage);
        return kMainPage;
    }
    const char* const kEditHint[kLangCount] = {"Ліва:OK  Права:назад", "Left:OK  Right:back"};

    struct MenuState {
        bool open = false;
        uint8_t page = PAGE_MAIN;
        uint8_t cursor = 0;      // index within the current page
        uint8_t main_cursor = 0; // main page position to return to from a submenu
        bool editing = false;
        uint8_t saved_mode = 0; // values before editing, restored on cancel
        UserSettings saved_settings;
        bool dirty = true;
        uint32_t last_input_ms = 0;
        // knob navigation (forward/backward push in the list, left/right push in the editor)
        int8_t nav_dir = 0;
        uint8_t nav_repeats = 0; // auto repeats of the current push (acceleration)
        uint32_t nav_next_ms = 0;
        bool armed = true;
        // information screen
        bool info = false;
        uint8_t info_scroll = 0;
        uint32_t info_left_since_ms = 0; // left held alone on the Info screen (easter egg)
        uint32_t info_drawn_ms = 0;
        // diagnostics screen
        bool diag = false;
        uint8_t diag_scroll = 0;
        uint32_t diag_drawn_ms = 0;
        // diagnostics: real center window
        bool center = false;
        uint32_t center_drawn_ms = 0;
        // second-level page (theme list): where to return in the display page
        uint8_t back_cursor[kPageCount] = {0}; // per page: cursor of the parent page to return to
        // text editor (screensaver text)
        bool text_edit = false;
        uint8_t text_chars[12] = {0}; // indexes into the character set
        uint8_t text_len = 0;
        uint8_t text_pos = 0;
        // factory reset confirmation (0 = no, 1 = yes)
        uint8_t reset_confirm = 0;
        // a game is running
        bool game = false;
        bool game_prev_left = false;
        bool game_prev_right = false;
        // screensaver preview (long press left in the screensaver submenu)
        bool preview = false;
        bool preview_home = false; // previewing a home view (knob stays live, only buttons end it)
        bool preview_prev_left = false;
        bool preview_prev_right = false;
        uint32_t preview_start_ms = 0;
        uint32_t list_left_since_ms = 0; // left held alone in a list (long press)
        // calibration countdown
        uint32_t calibrate_at_ms = 0;
        bool calibrate_wait_release = false; // long press in the menu: start once both are released
        bool prev_left = false;
        bool prev_right = false;
        bool gesture_both = false; // both buttons were down during the current press: no click
    } g_menu;

    uint8_t lang()
    {
        return g_settings.language < kLangCount ? g_settings.language : LANG_UK;
    }

    bool menu_is_open()
    {
        return g_menu.open;
    }

    void menu_open(uint32_t now)
    {
#ifdef HOME_DISPLAY
        if (!HOME_DISPLAY.present()) {
            return;
        }
        g_menu = MenuState();
        g_menu.open = true;
        g_menu.last_input_ms = now;
        g_menu.prev_left = buttonController.isLeftHeld();
        g_menu.prev_right = buttonController.isRightHeld();
        g_menu.gesture_both = g_menu.prev_left || g_menu.prev_right;
        g_menu.armed = false; // wait for the knob to be centered first
        g_hid_buttons = 0;
#else
        (void)now;
#endif
    }

    void menu_close()
    {
        g_menu.open = false;
        // Do not forward the button that closed the menu to the host
        g_suppress_buttons_until_release = true;
#ifdef HOME_DISPLAY
        HOME_DISPLAY.release();
#endif
    }

    void menu_restore_saved();

    // ---- Usage time ("Наробіток") ----
    // Counts the time the knob is deflected, plus USAGE_DEBOUNCE_MS before and after
    // each movement (gaps shorter than 2x the debounce count completely).
    // Stored in LittleFS; saved when idle with at least a minute unsaved, and before reboot.
    namespace usage {
        constexpr const char* kFile = "/usage.bin";
        uint64_t g_total_ms = 0;
        uint64_t g_saved_ms = 0;
        uint32_t g_last_tick_ms = 0;
        uint32_t g_active_end_ms = 0; // last movement + debounce
        bool g_has_active = false;

        void load()
        {
            File f = LittleFS.open(kFile, "r");
            if (f) {
                uint64_t v = 0;
                if (f.read(reinterpret_cast<uint8_t*>(&v), sizeof(v)) == sizeof(v)) {
                    g_total_ms = g_saved_ms = v;
                }
                f.close();
            }
        }

        void save()
        {
            if (g_total_ms == g_saved_ms) {
                return;
            }
            File f = LittleFS.open(kFile, "w");
            if (f) {
                f.write(reinterpret_cast<const uint8_t*>(&g_total_ms), sizeof(g_total_ms));
                f.close();
                g_saved_ms = g_total_ms;
            }
        }

        void update(uint32_t now, bool moving)
        {
            if (g_has_active) {
                const int32_t to_end = static_cast<int32_t>(g_active_end_ms - g_last_tick_ms);
                if (to_end > 0) {
                    const uint32_t dt = now - g_last_tick_ms;
                    g_total_ms += dt < static_cast<uint32_t>(to_end) ? dt : static_cast<uint32_t>(to_end);
                }
            }
            if (moving) {
                // Pre-roll: up to the debounce time before the movement, not
                // overlapping the previous active window
                uint32_t pre = USAGE_DEBOUNCE_MS;
                if (g_has_active) {
                    const int32_t idle = static_cast<int32_t>(now - g_active_end_ms);
                    pre = idle <= 0 ? 0 : (static_cast<uint32_t>(idle) < pre ? static_cast<uint32_t>(idle) : pre);
                }
                g_total_ms += pre;
                g_active_end_ms = now + USAGE_DEBOUNCE_MS;
                g_has_active = true;
            }
            g_last_tick_ms = now;

            const bool idle = !g_has_active || static_cast<int32_t>(now - g_active_end_ms) >= 0;
            if (idle && g_total_ms - g_saved_ms >= 60000) {
                save();
            }
        }
    } // namespace usage

    // ---- Calibration info: fit quality and the usage time at the last calibration ----
    namespace calinfo {
        constexpr const char* kFile = "/calinfo.bin";
        constexpr uint32_t kMagic = 0x494C4143; // "CALI"
        struct Data {
            uint32_t magic;
            float fit_rms;
            uint64_t usage_ms;
            float field; // mean rest field magnitude of the fit; 0 in files from before it was stored
        };
        constexpr size_t kOldSize = 16; // file without `field`
        Data g_data = {0, -1.0f, 0, 0.0f};
        bool g_valid = false;
        float g_live_field = 0.0f; // current rest field (diagnostics), used when `field` is unknown

        void load()
        {
            File f = LittleFS.open(kFile, "r");
            if (f) {
                Data d = {0, -1.0f, 0, 0.0f};
                const size_t n = f.read(reinterpret_cast<uint8_t*>(&d), sizeof(d));
                if (n >= kOldSize && d.magic == kMagic) {
                    if (n < sizeof(d)) {
                        d.field = 0.0f;
                    }
                    g_data = d;
                    g_valid = true;
                }
                f.close();
            }
        }

        void record(float fit_rms, float field)
        {
            g_data = {kMagic, fit_rms, usage::g_total_ms, field > 0.0f ? field : 0.0f};
            g_valid = true;
            File f = LittleFS.open(kFile, "w");
            if (f) {
                f.write(reinterpret_cast<const uint8_t*>(&g_data), sizeof(g_data));
                f.close();
            }
        }

        // Fit error as % of the rest field (-1 if the field is not known yet)
        float error_percent()
        {
            const float field = g_data.field > 0.0f ? g_data.field : g_live_field;
            return field > 1.0f && g_data.fit_rms >= 0.0f ? g_data.fit_rms * 100.0f / field : -1.0f;
        }

        // 0 = good, 1 = fair, 2 = poor. By percent of the field (a normal calibration on this
        // mouse: 2.74 at ~41 = ~6.6 %); raw 4 / 8 limits while the field is unknown.
        uint8_t rating()
        {
            const float pct = error_percent();
            if (pct >= 0.0f) {
                return pct < 10.0f ? 0 : (pct < 20.0f ? 1 : 2);
            }
            const float r = g_data.fit_rms;
            return r < 4.0f ? 0 : (r < 8.0f ? 1 : 2);
        }
    } // namespace calinfo

    // ---- Diagnostics: live raw readings, noise, filter rate ----
    namespace diag {
        float g_raw[9] = {0};
        float g_mean[9] = {0};
        float g_var[9] = {0};
        bool g_init = false;
        uint32_t g_count = 0;
        uint32_t g_window_ms = 0;
        uint32_t g_rate_hz = 0;

        void on_raw(const float r[9])
        {
            for (int i = 0; i < 9; ++i) {
                g_raw[i] = r[i];
                if (!g_init) {
                    g_mean[i] = r[i];
                    g_var[i] = 0.0f;
                }
                else {
                    const float d = r[i] - g_mean[i];
                    g_mean[i] += 0.02f * d;
                    g_var[i] += 0.02f * (d * d - g_var[i]);
                }
            }
            g_init = true;
            float field = 0.0f;
            for (int s = 0; s < 3; ++s) {
                field += sqrtf(g_mean[s * 3] * g_mean[s * 3] + g_mean[s * 3 + 1] * g_mean[s * 3 + 1] + g_mean[s * 3 + 2] * g_mean[s * 3 + 2]);
            }
            calinfo::g_live_field = field / 3.0f;
        }

        void on_filtered(uint32_t now)
        {
            ++g_count;
            if (now - g_window_ms >= 1000) {
                g_rate_hz = g_count * 1000u / (now - g_window_ms);
                g_count = 0;
                g_window_ms = now;
            }
        }

        // Fixed-point text (printf has no float support)
        void fmt(char* out, size_t n, float v, int decimals)
        {
            if (!(v == v)) {
                snprintf(out, n, "?");
                return;
            }
            const long scale = decimals == 2 ? 100 : (decimals == 1 ? 10 : 1);
            long x = lroundf(v * scale);
            const bool neg = x < 0;
            x = neg ? -x : x;
            if (decimals == 0) {
                snprintf(out, n, "%s%ld", neg ? "-" : "", x);
            }
            else {
                snprintf(out, n, "%s%ld.%0*ld", neg ? "-" : "", x / scale, decimals, x % scale);
            }
        }
    } // namespace diag

    // ---- Information screen ----
    constexpr int kInfoLines = 11;
    constexpr int kInfoRows = 4;

    void info_draw()
    {
#ifdef HOME_DISPLAY
        const bool uk = lang() == LANG_UK;
        static char v[kInfoLines][24];
        snprintf(v[0], sizeof(v[0]), "%s", FIRMWARE_VERSION);
        {
            // Build date from __DATE__ ("Nov 18 2026") -> "18.11.26 14:05"
            static const char kMonths[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
            const char* d = __DATE__;
            int month = 0;
            for (int m = 0; m < 12; ++m) {
                if (strncmp(d, kMonths + m * 3, 3) == 0) {
                    month = m + 1;
                }
            }
            snprintf(v[1], sizeof(v[1]), "%02d.%02d.%s %.5s", atoi(d + 4), month, d + 9, __TIME__);
        }
        snprintf(v[2], sizeof(v[2]), "%04X:%04X", SPACEMOUSE_USB_VID, SPACEMOUSE_USB_PID);
#if defined(BOARD_RP2350)
        const char* chip = "RP2350";
#else
        const char* chip = "RP2040";
#endif
        snprintf(v[3], sizeof(v[3]), "%s %lu%s", chip, static_cast<unsigned long>(rp2040.f_cpu() / 1000000UL), uk ? "МГц" : "MHz");
        const float temp = analogReadTemp();
        snprintf(v[4], sizeof(v[4]), "%d.%d C", static_cast<int>(temp), static_cast<int>(fabsf(temp) * 10.0f) % 10);
        snprintf(v[5], sizeof(v[5]), "%d %s", rp2040.getFreeHeap() / 1024, uk ? "КБ" : "KB");
        const uint32_t up_min = millis() / 60000UL;
        snprintf(v[6], sizeof(v[6]), uk ? "%luг %02luхв" : "%luh %02lum", static_cast<unsigned long>(up_min / 60), static_cast<unsigned long>(up_min % 60));
        const uint64_t use_min = usage::g_total_ms / 60000ULL;
        snprintf(v[7], sizeof(v[7]), uk ? "%luг %02luхв" : "%luh %02lum", static_cast<unsigned long>(use_min / 60), static_cast<unsigned long>(use_min % 60));
        if (!stateMachine.has_calibration()) {
            snprintf(v[8], sizeof(v[8]), "%s", uk ? "немає" : "none");
        }
        else if (calinfo::g_valid) {
            static const char* const kRating[kLangCount][3] = {{"добра", "норм.", "погана"}, {"good", "fair", "poor"}};
            snprintf(v[8], sizeof(v[8]), "%s", kRating[lang()][calinfo::rating()]);
        }
        else {
            snprintf(v[8], sizeof(v[8]), "OK");
        }
        sensitivity_percent_text(g_sensitivity_mode, v[9], sizeof(v[9]));
        if (calinfo::g_valid && usage::g_total_ms >= calinfo::g_data.usage_ms) {
            const uint64_t since_min = (usage::g_total_ms - calinfo::g_data.usage_ms) / 60000ULL;
            snprintf(v[10], sizeof(v[10]), uk ? "%luг %02luхв" : "%luh %02lum", static_cast<unsigned long>(since_min / 60), static_cast<unsigned long>(since_min % 60));
        }
        else {
            snprintf(v[10], sizeof(v[10]), "-");
        }

        static const char* const kLabels[kLangCount][kInfoLines] = {
            {"Прошивка", "Збірка", "USB", "Чип", "Темп.", "Вільна RAM", "Від запуску", "Наробіток", "Калібрування", "Швидкість", "Від калібр."},
            {"Firmware", "Built", "USB", "Chip", "Temp", "Free RAM", "Uptime", "Usage", "Calibration", "Speed", "Since cal."},
        };
        const char* values[kInfoLines];
        for (int i = 0; i < kInfoLines; ++i) {
            values[i] = v[i];
        }
        HOME_DISPLAY.drawInfo(uk ? "Інформація" : "Info", kLabels[lang()], values, kInfoLines, g_menu.info_scroll);
#endif
    }

    // ---- Diagnostics screen ----
    constexpr int kDiagLines = 9; // row 0 = "Center >" (left button opens it)

    void diag_draw()
    {
#ifdef HOME_DISPLAY
        const bool uk = lang() == LANG_UK;
        static char v[kDiagLines][32];
        snprintf(v[0], sizeof(v[0]), ">"); // left button opens the Center window
        char a[12], b[12], c[12];
        for (int s = 0; s < 3; ++s) {
            const float* r = &diag::g_raw[s * 3];
            const int d = (fabsf(r[0]) >= 100 || fabsf(r[1]) >= 100 || fabsf(r[2]) >= 100) ? 0 : 1;
            diag::fmt(a, sizeof(a), r[0], d);
            diag::fmt(b, sizeof(b), r[1], d);
            diag::fmt(c, sizeof(c), r[2], d);
            snprintf(v[s + 1], sizeof(v[s + 1]), "%s %s %s", a, b, c);
        }
        float noise[3];
        for (int s = 0; s < 3; ++s) {
            noise[s] = sqrtf((diag::g_var[s * 3] + diag::g_var[s * 3 + 1] + diag::g_var[s * 3 + 2]) / 3.0f);
        }
        diag::fmt(a, sizeof(a), noise[0], 2);
        diag::fmt(b, sizeof(b), noise[1], 2);
        diag::fmt(c, sizeof(c), noise[2], 2);
        snprintf(v[4], sizeof(v[4]), "%s %s %s", a, b, c);
        float off[6];
        RestOffset::get(off);
        snprintf(v[5], sizeof(v[5]), "%ld %ld %ld", lroundf(off[0] * 1000.0f), lroundf(off[1] * 1000.0f), lroundf(off[2] * 1000.0f)); // um
        constexpr float kRadToMdeg = 57295.78f;
        snprintf(v[6], sizeof(v[6]), "%ld %ld %ld", lroundf(off[3] * kRadToMdeg), lroundf(off[4] * kRadToMdeg), lroundf(off[5] * kRadToMdeg));
        snprintf(v[7], sizeof(v[7]), "%lu Hz", static_cast<unsigned long>(diag::g_rate_hz));
        if (calinfo::g_valid && calinfo::g_data.fit_rms >= 0.0f) {
            char raw[12];
            diag::fmt(raw, sizeof(raw), calinfo::g_data.fit_rms, 2);
            const float pct = calinfo::error_percent();
            if (pct >= 0.0f) {
                char p[12];
                diag::fmt(p, sizeof(p), pct, 1);
                snprintf(v[8], sizeof(v[8]), "%s%% (%s)", p, raw);
            }
            else {
                snprintf(v[8], sizeof(v[8]), "%s", raw);
            }
        }
        else {
            snprintf(v[8], sizeof(v[8]), "-");
        }
        static const char* const kLabels[kLangCount][kDiagLines] = {
            {"Центр", "Д1", "Д2", "Д3", "Шум", "Нуль мкм", "Нуль мград", "Частота", "Похибка"},
            {"Center", "S1", "S2", "S3", "Noise", "Zero um", "Zero mdeg", "Rate", "Cal error"},
        };
        const char* values[kDiagLines];
        for (int i = 0; i < kDiagLines; ++i) {
            values[i] = v[i];
        }
        HOME_DISPLAY.drawInfo(uk ? "Діагностика" : "Diagnostics", kLabels[lang()], values, kDiagLines, g_menu.diag_scroll, true, 0); // row 0 "Center >" is the selectable item
#endif
    }

    // ---- Diagnostics: real center ----
    // Real center = the rest pose RestOffset has learned (where the knob actually sits when
    // nobody touches it), relative to the calibrated center (pose 0 of the fitted model).
    // Live = the current filtered pose before that correction. mm -> um.
    void center_draw()
    {
#ifdef HOME_DISPLAY
        const bool uk = lang() == LANG_UK;
        float off[6];
        RestOffset::get(off);
        float rest[3], live[3];
        for (int i = 0; i < 3; ++i) {
            rest[i] = off[i] * 1000.0f;
            live[i] = g_dbg_raw_pose[i] * 1000.0f;
        }
        HOME_DISPLAY.drawCenter(uk ? "Центр" : "Center", rest, live, uk ? "мкм" : "um");
#endif
    }

    // Reboot submenu: confirmation text on the OLED, LEDs off, then reboot. In the
    // flashing mode the screen keeps the message until new firmware is copied.
    void menu_reboot(bool to_bootloader)
    {
        const bool uk = lang() == LANG_UK;
#ifdef HOME_DISPLAY
        if (to_bootloader) {
            HOME_DISPLAY.drawMessage(uk ? "Режим прошивки" : "Flashing mode", uk ? "Скопіюйте .uf2" : "Copy the .uf2");
        }
        else {
            HOME_DISPLAY.drawMessage(uk ? "Перезапуск..." : "Restarting...", "");
        }
#endif
        (void)uk;
        usage::save();
        ledController.off();
        wdt::pause();
        delay(400); // let the message be seen
        if (to_bootloader) {
            tud_disconnect(); // clean unplug first: some hubs fail the bootloader's enumeration otherwise
            delay(300);
            rp2040.rebootToBootloader(); // does not return
        }
        rp2040.reboot(); // does not return
    }

    // ---- Firmware update over the USB serial port (no ROM bootloader involved) ----
    // tools/serial_update.py sends "#FWUPDATE <size> <md5>", then the (gzipped) image in
    // 4 KB blocks, each acknowledged with "#K". The Updater stores it in LittleFS; after the
    // restart the core's OTA loader installs it. The USB connection only goes through the
    // firmware's own clean start-up, never through the chip's USB bootloader.
    namespace serial_update {
        char g_line[96];
        uint8_t g_len = 0;

        void show(uint8_t percent)
        {
#ifdef HOME_DISPLAY
            const bool uk = lang() == LANG_UK;
            char buf[16];
            snprintf(buf, sizeof(buf), "%u%%", percent);
            HOME_DISPLAY.drawMessage(uk ? "Оновлення..." : "Updating...", buf);
#else
            (void)percent;
#endif
        }

        void fail(const char* why)
        {
            wdt::start();
            Serial.print("#ERR ");
            Serial.print(why);
            Serial.print(" ");
            Serial.println(Update.getError());
#ifdef HOME_DISPLAY
            if (menu_is_open()) {
                menu_close();
            }
            HOME_DISPLAY.release();
#endif
        }

        void run(uint32_t size, const char* md5)
        {
            wdt::pause(); // the transfer blocks the loop; a failed update resumes in fail()
            if (!Update.begin(size)) {
                fail("begin");
                return;
            }
            if (!Update.setMD5(md5)) {
                fail("md5");
                return;
            }
            show(0);
            ledController.off();
            Serial.println("#READY");
            static uint8_t buf[1024];
            uint32_t got = 0;
            uint32_t block = 0;
            uint8_t shown = 0;
            uint32_t last_ms = millis();
            while (got < size) {
                int n = Serial.available();
                if (n <= 0) {
                    if (millis() - last_ms > 5000) {
                        Update.end(false);
                        fail("timeout");
                        return;
                    }
                    continue;
                }
                uint32_t want = static_cast<uint32_t>(n);
                want = want > sizeof(buf) ? sizeof(buf) : want;
                want = want > size - got ? size - got : want;
                want = want > 4096 - block ? 4096 - block : want; // never read past a block
                const size_t r = Serial.readBytes(buf, want);
                if (Update.write(buf, r) != r) {
                    Update.end(false);
                    fail("write");
                    return;
                }
                got += r;
                block += r;
                last_ms = millis();
                if (block == 4096 || got == size) {
                    block = 0;
                    Serial.println("#K"); // the host sends the next block only after this
                }
                const uint8_t pct = static_cast<uint8_t>(static_cast<uint64_t>(got) * 100 / size);
                if (pct >= shown + 5 || got == size) {
                    shown = pct;
                    show(pct);
                }
            }
            if (!Update.end()) {
                fail("end");
                return;
            }
            Serial.println("#OK");
            Serial.flush();
#ifdef HOME_DISPLAY
            HOME_DISPLAY.drawMessage(lang() == LANG_UK ? "Встановлення..." : "Installing...", "");
#endif
            usage::save();
            delay(200);
            rp2040.reboot(); // the OTA loader installs the image, then the new firmware starts
        }

        // Call every loop: collects a command line from the serial port
        void poll()
        {
            // Terminal friendly (PuTTY etc.): typed characters are echoed, backspace works,
            // Enter may send CR, LF or CRLF, commands are case-insensitive and the '#' is optional.
            static bool last_was_cr = false;
            while (Serial.available()) {
                const int c = Serial.read();
                if (c == '\n' && last_was_cr) {
                    last_was_cr = false; // second half of CRLF
                    continue;
                }
                last_was_cr = c == '\r';
                if (c == 8 || c == 127) { // backspace
                    if (g_len > 0) {
                        g_len--;
                        Serial.print("\b \b");
                    }
                    continue;
                }
                if (c == '\n' || c == '\r') {
                    g_line[g_len] = 0;
                    g_len = 0;
                    Serial.print("\r\n");
                    const char* cmd = g_line[0] == '#' ? g_line + 1 : g_line;
                    unsigned long size = 0;
                    char md5[40] = {0};
                    if (sscanf(g_line, "#FWUPDATE %lu %32s", &size, md5) == 2 && size > 0) {
                        run(static_cast<uint32_t>(size), md5);
                        return;
                    }
                    if (cmd[0] == 0) {
                        continue;
                    }
                    if (strcasecmp(cmd, "PING") == 0) {
                        Serial.print("#PONG " FIRMWARE_VERSION "\r\n");
                    }
                    else if (strcasecmp(cmd, "SENSOROFF") == 0) {
                        // Test: cut the sensors' power -> real fault; the reconnect powers them again
                        digitalWrite(PIN_MAG1_LS, LOW);
                        digitalWrite(PIN_MAG2_LS, LOW);
                        digitalWrite(PIN_MAG3_LS, LOW);
                        Serial.print("#SENSOROFF ok: sensors powered off, watch the recovery\r\n");
                    }
                    else if (strcasecmp(cmd, "STATE") == 0) {
                        // Diagnostics: state, sensor read status (0 = ok, bit n = sensor n+1 failed), RAM
                        float raw[9];
                        const uint8_t st = hallController.read(raw);
                        Serial.printf("#STATE %s sensors=%u heap=%d uptime=%lus fault=%lu shown=%d oled=%d wdt_reboot=%d\r\n", stateMachine.get_state_name().c_str(),
                                      static_cast<unsigned>(st), rp2040.getFreeHeap(), static_cast<unsigned long>(millis() / 1000),
                                      static_cast<unsigned long>(g_sensor_fault_since_ms), g_sensor_fault_shown ? 1 : 0, g_dbg_oled_status, wdt::g_caused_reboot ? 1 : 0);
                        // Sleep: wake-ups and their last cause, glitches ignored, last deviation (x100) and its axis (0..8)
                        const WakeDetector& wd = sleepController.detector();
                        Serial.printf("#SLEEP wakes=%lu last=%s rejected=%lu delta=%ld axis=%u\r\n", static_cast<unsigned long>(sleepController.wakeCount()),
                                      sleepController.wakeCount() == 0 ? "none" : (sleepController.lastWakeByMotion() ? "motion" : "button"),
                                      static_cast<unsigned long>(wd.rejected()), lroundf(wd.lastDelta() * 100.0f), static_cast<unsigned>(wd.lastAxis()));
#if ROUND_LCD_ENABLED
                        char lcd[200];
                        roundDisplay.stats(lcd, sizeof(lcd));
                        Serial.printf("%s\r\n", lcd);
#endif
                    }
                    else if (strcasecmp(cmd, "HOSTLOG") == 0) {
                        hidController.printHostLog(Serial);
                    }
                    else if (strcasecmp(cmd, "FILES") == 0) {
                        // Diagnostics: stored files and filesystem usage
                        FSInfo info;
                        LittleFS.info(info);
                        Dir dir = LittleFS.openDir("/");
                        while (dir.next()) {
                            Serial.printf("#F %s %u\r\n", dir.fileName().c_str(), static_cast<unsigned>(dir.fileSize()));
                        }
                        Serial.printf("#FS used %u of %u\r\n", static_cast<unsigned>(info.usedBytes), static_cast<unsigned>(info.totalBytes));
                    }
#if !ROUND_LCD_ENABLED
                    else if (strcasecmp(cmd, "LCDTEST") == 0) {
                        // Round LCD bring-up: red/green/blue/white fills, then the orientation pattern
                        wdt::pause();
                        const bool ok = lcd_test::run(true);
                        wdt::start();
                        Serial.print(ok ? "#LCDTEST done\r\n" : "#LCDTEST not available on this board\r\n");
                    }
#else
                    else if (strcasecmp(cmd, "LCDPROF") == 0) {
                        // Round LCD: render time per band of every home view and screensaver
                        wdt::pause();
                        roundDisplay.profile();
                        wdt::start();
                    }
                    else if (strcasecmp(cmd, "LCDBENCH") == 0) {
                        // Round LCD: redraw continuously for 3 s, then read the frame rate with #STATE
                        roundDisplay.bench(3000);
                        Serial.print("#LCDBENCH running 3 s\r\n");
                    }
#endif
                    else {
                        Serial.print("#? unknown command. Commands: STATE, FILES, PING, HOSTLOG, SENSOROFF, LCDTEST\r\n");
                    }
                }
                else if (g_len < sizeof(g_line) - 1) {
                    g_line[g_len++] = static_cast<char>(c);
                    Serial.write(static_cast<uint8_t>(c)); // echo
                }
                else {
                    g_len = 0;
                }
            }
        }
    } // namespace serial_update

    // Long press of both buttons inside the menu: calibrate without navigating,
    // so a broken calibration (knob reads off-center) can always be fixed.
    void menu_request_calibration()
    {
        if (g_menu.game) {
            return; // both buttons are game controls while playing
        }
        if (g_menu.editing) {
            g_menu.editing = false;
            menu_restore_saved();
        }
        g_menu.calibrate_at_ms = 0;
        g_menu.calibrate_wait_release = true;
        g_menu.dirty = true;
    }

    // Factory reset: settings, speed, usage time and calibration back to defaults
    // (game best scores are kept), then restart
    void factory_reset()
    {
        LittleFS.remove(kSettingsFile);
        LittleFS.remove(kSensitivityFile);
        LittleFS.remove(usage::kFile);
        LittleFS.remove(calinfo::kFile);
        Calibration::delete_calibration_data();
        usage::g_total_ms = usage::g_saved_ms = 0; // nothing left to save before the reboot
        menu_reboot(false);
    }

    void menu_restore_saved()
    {
        g_settings = g_menu.saved_settings;
        g_sensitivity_mode = g_menu.saved_mode;
        hidController.setOutputGain(output_gain());
        apply_settings();
    }

    // Number of options for an editable item
    uint8_t menu_option_count(uint8_t item)
    {
        switch (item) {
            case MENU_SPEED: return SENSITIVITY_MODE_COUNT;
            case MENU_LED_COLOR: return kColorCount;
            case MENU_LED_LEVEL: return 6;
            case MENU_GLOW: return kColorCount + 1;
            case MENU_SCREEN: return kScreenLevelCount;
            case MENU_SLEEP: return kSleepCount;
            case MENU_LANGUAGE: return kLangCount;
            case MENU_MENU_TIMEOUT: return kMenuTimeoutCount;
            case MENU_BOOT_ANIM: return 2;
            case MENU_CURVE: return kCurveCount;
            case MENU_DZ_TRANS:
            case MENU_DZ_ROT: return kDeadzoneCount;
            case MENU_SMOOTHING: return kSmoothingCount;
            case MENU_PRECISION: return 3;
            case MENU_ROT_GAIN: return kRotationPctMax - kRotationPctMin + 1; // 1 % steps
            case MENU_PREC_GAIN: return 19;                                   // 5..95 % in 5 % steps
            case MENU_LAYOUT: return OledDisplay::LAYOUT_COUNT;
            case MENU_SAVER: return saver_option_count(g_settings.sleep_index); // only below the sleep timeout
            case MENU_SAVER_LED: return 3;
            case MENU_POWER_ANIM: return 2;
            case MENU_UI_THEME: return 2;
            case MENU_WALLPAPER: return kWallpaperCount;
            case MENU_FACTORY_RESET: return 2;
            default: return 0;
        }
    }

    uint8_t menu_get(uint8_t item)
    {
        switch (item) {
            case MENU_SPEED: return g_sensitivity_mode - 1;
            case MENU_LED_COLOR: return g_settings.led_color;
            case MENU_LED_LEVEL: return g_settings.led_level;
            case MENU_GLOW: return g_settings.glow_color;
            case MENU_SCREEN: return g_settings.screen_level - 1;
            case MENU_SLEEP: return g_settings.sleep_index;
            case MENU_LANGUAGE: return g_settings.language;
            case MENU_MENU_TIMEOUT: return g_settings.menu_timeout;
            case MENU_BOOT_ANIM: return g_settings.boot_animation;
            case MENU_CURVE: return g_settings.curve;
            case MENU_DZ_TRANS: return g_settings.dz_trans;
            case MENU_DZ_ROT: return g_settings.dz_rot;
            case MENU_SMOOTHING: return g_settings.smoothing;
            case MENU_PRECISION: return g_settings.precision;
            case MENU_ROT_GAIN: return g_settings.rot_pct - kRotationPctMin;
            case MENU_PREC_GAIN: return g_settings.prec_pct / 5 - 1;
            case MENU_LAYOUT: return g_settings.layout;
            case MENU_SAVER: return g_settings.saver;
            case MENU_SAVER_LED: return g_settings.saver_led;
            case MENU_POWER_ANIM: return g_settings.power_anim;
            case MENU_UI_THEME: return g_settings.ui_theme;
            case MENU_WALLPAPER: return g_settings.wallpaper;
            case MENU_FACTORY_RESET: return g_menu.reset_confirm;
            default: return 0;
        }
    }

    void menu_set(uint8_t item, uint8_t v)
    {
        switch (item) {
            case MENU_SPEED:
                g_sensitivity_mode = v + 1;
                hidController.setOutputGain(output_gain());
                return;
            case MENU_LED_COLOR: g_settings.led_color = v; break;
            case MENU_LED_LEVEL: g_settings.led_level = v; break;
            case MENU_GLOW: g_settings.glow_color = v; break;
            case MENU_SCREEN: g_settings.screen_level = v + 1; break;
            case MENU_SLEEP: {
                g_settings.sleep_index = v;
                // Screensaver must start before sleep: fall back to the longest option below it
                const uint8_t n = saver_option_count(v);
                if (g_settings.saver >= n) {
                    g_settings.saver = n - 1;
                }
                break;
            }
            case MENU_LANGUAGE: g_settings.language = v; break;
            case MENU_MENU_TIMEOUT: g_settings.menu_timeout = v; break;
            case MENU_BOOT_ANIM: g_settings.boot_animation = v; break;
            case MENU_CURVE: g_settings.curve = v; break;
            case MENU_DZ_TRANS: g_settings.dz_trans = v; break;
            case MENU_DZ_ROT: g_settings.dz_rot = v; break;
            case MENU_SMOOTHING: g_settings.smoothing = v; break;
            case MENU_PRECISION: g_settings.precision = v; break;
            case MENU_ROT_GAIN: g_settings.rot_pct = static_cast<uint8_t>(v + kRotationPctMin); break;
            case MENU_PREC_GAIN: g_settings.prec_pct = static_cast<uint8_t>((v + 1) * 5); break;
            case MENU_LAYOUT: g_settings.layout = v; break;
            case MENU_SAVER: g_settings.saver = v; break;
            case MENU_SAVER_LED: g_settings.saver_led = v; break;
            case MENU_POWER_ANIM: g_settings.power_anim = v; break;
            case MENU_UI_THEME: g_settings.ui_theme = v; break;  // applied live: the editor shows it
            case MENU_WALLPAPER: g_settings.wallpaper = v; break; // live: the editor's background is the preview
            case MENU_FACTORY_RESET: g_menu.reset_confirm = v; return;
            default: return;
        }
        apply_settings(); // live preview
    }

    const char* menu_value_text(uint8_t item)
    {
        static char kSpeedNames[SENSITIVITY_MODE_COUNT][8];
        for (uint8_t m = 0; m < SENSITIVITY_MODE_COUNT; ++m) {
            sensitivity_percent_text(m + 1, kSpeedNames[m], sizeof(kSpeedNames[m]));
        }
        const uint8_t l = lang();
        switch (item) {
            case MENU_SPEED: return kSpeedNames[g_sensitivity_mode - 1];
            case MENU_LED_COLOR: return kColors[g_settings.led_color].name[l];
            case MENU_LED_LEVEL: return g_settings.led_level ? kLevelNames[g_settings.led_level] : kOffName[l];
            case MENU_GLOW: return g_settings.glow_color ? kColors[g_settings.glow_color - 1].name[l] : kOffName[l];
            case MENU_SCREEN: return kScreenLevelNames[g_settings.screen_level];
            case MENU_SLEEP: {
                static char buf[12];
                const uint8_t c = g_settings.sleep_index;
                if (c >= kSleepNever) {
                    return l == LANG_UK ? "Ніколи" : "Never";
                }
                if (c == 0) {
                    return l == LANG_UK ? "30 с" : "30 s";
                }
                snprintf(buf, sizeof(buf), l == LANG_UK ? "%u хв" : "%u min", c);
                return buf;
            }
            case MENU_LANGUAGE: return kLanguageNames[g_settings.language];
            case MENU_MENU_TIMEOUT: return kMenuTimeoutNames[l][g_settings.menu_timeout];
            case MENU_BOOT_ANIM: return g_settings.boot_animation ? kOnName[l] : kOffName[l];
            case MENU_CURVE: {
                static const char* const kNames[kLangCount][kCurveCount] = {{"Лінійна", "Слабка", "Середня", "Сильна"}, {"Linear", "Mild", "Medium", "Strong"}};
                return kNames[l][g_settings.curve];
            }
            case MENU_ROT_GAIN: {
                static char pct[8];
                snprintf(pct, sizeof(pct), "%u%%", g_settings.rot_pct);
                return pct;
            }
            case MENU_LAYOUT: {
                static const char* const kNames[kLangCount][OledDisplay::LAYOUT_COUNT] = {{"Смуги", "Куб", "Джойстик", "Мінімум", "Графік", "Горизонт", "Радар", "Стрілки", "Еквалайзер"}, {"Bars", "Cube", "Joystick", "Minimal", "Graph", "Horizon", "Radar", "Gauges", "Equalizer"}};
                return kNames[l][g_settings.layout];
            }
            case MENU_SAVER_THEME: return kMenuLabels[l][MENU_THEME_CUBE + g_settings.saver_theme];
            case MENU_THEME_CUBE:
            case MENU_THEME_STARS:
            case MENU_THEME_RAIN:
            case MENU_THEME_LIFE:
            case MENU_THEME_LISSAJOUS:
            case MENU_THEME_TEXT:
            case MENU_THEME_MATRIX:
            case MENU_THEME_SNOW:
            case MENU_THEME_EYES:
            case MENU_THEME_TESSERACT: return ""; // the selected one gets a check mark (MENU_ROW_CHECKED)
            case MENU_SAVER_TEXT: return g_settings.saver_text;
            case MENU_SAVER_MENU: return menu_value_text(MENU_SAVER); // shows the delay
            case MENU_POWER_ANIM: return kPowerAnimNames[l][g_settings.power_anim < 2 ? g_settings.power_anim : 0];
            case MENU_UI_THEME: return kUiThemeNames[l][g_settings.ui_theme ? 1 : 0];
            case MENU_WALLPAPER: return kWallpaperNames[l][g_settings.wallpaper < kWallpaperCount ? g_settings.wallpaper : 0];
            case MENU_SAVER_LED: {
                static const char* const kNames[kLangCount][3] = {{"Увімкн.", "Дихання", "Вимкн."}, {"On", "Breathing", "Off"}};
                return kNames[l][g_settings.saver_led];
            }
            case MENU_SAVER: {
                static char buf[12];
                if (g_settings.saver == 0) {
                    return kOffName[l];
                }
                snprintf(buf, sizeof(buf), l == LANG_UK ? "%u хв" : "%u min", g_settings.saver);
                return buf;
            }
            case MENU_PREC_GAIN: {
                static char pct[8];
                snprintf(pct, sizeof(pct), "%u%%", g_settings.prec_pct);
                return pct;
            }
            case MENU_DZ_TRANS: return kDeadzoneTransNames[g_settings.dz_trans];
            case MENU_DZ_ROT: return kDeadzoneRotNames[g_settings.dz_rot];
            case MENU_SMOOTHING: {
                static const char* const kNames[kLangCount][kSmoothingCount] = {{"Плавно", "Норма", "Швидко"}, {"Smooth", "Normal", "Fast"}};
                return kNames[l][g_settings.smoothing];
            }
            case MENU_PRECISION: {
                static const char* const kNames[kLangCount][3] = {{"Вимк.", "Ліва", "Права"}, {"Off", "Left", "Right"}};
                return kNames[l][g_settings.precision];
            }
            case MENU_FACTORY_RESET: {
                if (!g_menu.editing) {
                    return "";
                }
                static const char* const kNames[kLangCount][2] = {{"Ні", "Так"}, {"No", "Yes"}};
                return kNames[l][g_menu.reset_confirm];
            }
            case MENU_LEDS:
            case MENU_REBOOT:
            case MENU_DISPLAY:
            case MENU_RESPONSE:
            case MENU_DIAG:
            case MENU_INFO: return ">";
            default: return "";
        }
    }

    // Knob -> -1 / 0 / +1 steps with auto repeat while held.
    // value: signed deflection along the active gesture (positive = next / down).
    uint8_t g_menu_tmp_count = 0; // out-parameter sink for page_items() in expressions

    int8_t menu_read_knob(float value, float threshold, uint32_t now, bool accelerate = false)
    {
        const float a = fabsf(value);
        if (a < MENU_NAV_RELEASE) {
            g_menu.armed = true;
            g_menu.nav_dir = 0;
            return 0;
        }
        if (!g_menu.armed || a < threshold) {
            return 0;
        }
        const int8_t dir = value > 0.0f ? 1 : -1;
        if (dir != g_menu.nav_dir) {
            g_menu.nav_dir = dir;
            g_menu.nav_repeats = 0;
            g_menu.nav_next_ms = now + MENU_NAV_REPEAT_DELAY_MS;
            return dir;
        }
        if (static_cast<int32_t>(now - g_menu.nav_next_ms) >= 0) {
            // Long ranges: repeats speed up the longer the knob is held
            uint32_t rate = MENU_NAV_REPEAT_MS;
            if (accelerate) {
                rate = g_menu.nav_repeats >= 20 ? 25 : (g_menu.nav_repeats >= 6 ? 70 : MENU_NAV_REPEAT_MS);
            }
            if (g_menu.nav_repeats < 255) {
                ++g_menu.nav_repeats;
            }
            g_menu.nav_next_ms = now + rate;
            return dir;
        }
        return 0;
    }

    // ---- Screensaver text editor ----
    // Characters: space, Latin, Ukrainian (no ґ: missing from the fonts), digits, basic signs
    constexpr uint8_t kTextMaxLen = 12;
    const char kCharsetUtf8[] =
      " ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz"
      "АБВГДЕЄЖЗИІЇЙКЛМНОПРСТУФХЦЧШЩЬЮЯабвгдеєжзиіїйклмнопрстуфхцчшщьюя"
      "0123456789.,!?-+:;/()*#@&'\"_=%";
    char g_charset[200][3]; // one UTF-8 character each
    uint8_t g_charset_len = 0;

    void charset_init()
    {
        if (g_charset_len) {
            return;
        }
        const char* p = kCharsetUtf8;
        while (*p && g_charset_len < 200) {
            const uint8_t n = (static_cast<uint8_t>(*p) & 0xE0) == 0xC0 ? 2 : 1;
            memcpy(g_charset[g_charset_len], p, n);
            g_charset[g_charset_len][n] = 0;
            ++g_charset_len;
            p += n;
        }
    }

    void text_edit_begin()
    {
        charset_init();
        g_menu.text_len = 0;
        const char* p = g_settings.saver_text;
        while (*p && g_menu.text_len < kTextMaxLen) {
            const uint8_t n = (static_cast<uint8_t>(*p) & 0xE0) == 0xC0 ? 2 : 1;
            for (uint8_t i = 0; i < g_charset_len; ++i) {
                if (strncmp(g_charset[i], p, n) == 0 && g_charset[i][n] == 0) {
                    g_menu.text_chars[g_menu.text_len++] = i;
                    break;
                }
            }
            p += n;
        }
        g_menu.text_pos = g_menu.text_len < kTextMaxLen ? g_menu.text_len : kTextMaxLen - 1;
        g_menu.text_edit = true;
        g_menu.armed = false;
    }

    void text_edit_draw()
    {
#ifdef HOME_DISPLAY
        const char* chars[kTextMaxLen];
        for (uint8_t i = 0; i < g_menu.text_len; ++i) {
            chars[i] = g_charset[g_menu.text_chars[i]];
        }
        HOME_DISPLAY.drawTextEditor(kMenuLabels[lang()][MENU_SAVER_TEXT], chars, g_menu.text_len, kTextMaxLen, g_menu.text_pos, kEditHint[lang()]);
#endif
    }

    // Saves the edited text (trailing spaces dropped; empty = "MK2")
    void text_edit_save()
    {
        char out[sizeof(g_settings.saver_text)] = {0};
        size_t n = 0;
        uint8_t len = g_menu.text_len;
        while (len > 0 && g_menu.text_chars[len - 1] == 0) {
            --len;
        }
        for (uint8_t i = 0; i < len; ++i) {
            const char* c = g_charset[g_menu.text_chars[i]];
            const size_t cl = strlen(c);
            if (n + cl >= sizeof(out)) {
                break;
            }
            memcpy(out + n, c, cl);
            n += cl;
        }
        snprintf(g_settings.saver_text, sizeof(g_settings.saver_text), "%s", n ? out : "MK2");
        save_settings();
        apply_settings();
    }

    // Items that can't be changed right now (shown grayed out)
    bool menu_item_disabled(uint8_t item)
    {
        if (item == MENU_SAVER || item == MENU_SAVER_MENU) {
            return saver_max_minutes(g_settings.sleep_index) == 0;
        }
        if (item == MENU_SAVER_THEME || (item >= MENU_THEME_CUBE && item <= MENU_THEME_TESSERACT) || item == MENU_SAVER_TEXT || item == MENU_SAVER_LED) {
            return saver_max_minutes(g_settings.sleep_index) == 0 || g_settings.saver == 0; // no screensaver
        }
        return false;
    }

    // One-line help per menu item (scrolls in the menu header)
    const char* menu_help(uint8_t item)
    {
        const bool uk = lang() == LANG_UK;
        switch (item) {
            case MENU_SPEED: return uk ? "Загальна швидкість усіх осей" : "Overall speed of all axes";
            case MENU_LED_COLOR: return uk ? "Колір підсвітки у спокої" : "LED color at rest";
            case MENU_LED_LEVEL: return uk ? "Яскравість світлодіодів" : "LED brightness";
            case MENU_GLOW: return uk ? "Колір світіння під час руху ручки" : "LED glow color while moving";
            case MENU_SCREEN: return uk ? "Яскравість екрана" : "Screen brightness";
            case MENU_SLEEP: return uk ? "Сон, якщо мишу не чіпати" : "Sleep when not touched";
            case MENU_LANGUAGE: return uk ? "Мова меню" : "Menu language";
            case MENU_CALIBRATE: return uk ? "Нове калібрування нуля: відпустіть ручку" : "New rest calibration: hands off the knob";
            case MENU_MENU_TIMEOUT: return uk ? "Закривати меню без дій" : "Close the menu when idle";
            case MENU_BOOT_ANIM: return uk ? "Анімація при увімкненні" : "Animation at power-up";
            case MENU_LEDS: return uk ? "Колір і яскравість підсвітки" : "LED color and brightness";
            case MENU_REBOOT: return uk ? "Перезапуск, прошивка, скидання" : "Restart, flashing, factory reset";
            case MENU_RESTART: return uk ? "Перезапустити мишу" : "Restart the mouse";
            case MENU_BOOTLOADER: return uk ? "USB-диск для нової прошивки (.uf2)" : "USB drive for new firmware (.uf2)";
            case MENU_INFO: return uk ? "Версія, температура, наробіток" : "Version, temperature, usage";
            case MENU_RESPONSE: return uk ? "Крива, обертання, мертві зони, точний режим" : "Curve, rotation, deadzones, precision";
            case MENU_CURVE: return uk ? "Сильніша = точніші малі рухи" : "Stronger = finer small movements";
            case MENU_ROT_GAIN: return uk ? "Швидкість нахилу і повороту відносно зсуву" : "Tilt and twist speed vs. push";
            case MENU_DZ_TRANS: return uk ? "Малі зсуви ручки ігноруються" : "Small pushes below this are ignored";
            case MENU_DZ_ROT: return uk ? "Малі нахили ігноруються" : "Small tilts below this are ignored";
            case MENU_SMOOTHING: return uk ? "Плавно: менше тремтіння, але повільніший відгук" : "Smooth: less jitter, a little more lag";
            case MENU_PRECISION: return uk ? "Подвійний клік цією кнопкою вмикає точний режим" : "Double-click this button for precision mode";
            case MENU_PREC_GAIN: return uk ? "Швидкість у точному режимі" : "Speed in precision mode";
            case MENU_DIAG: return uk ? "Сенсори, шум, центр, частота" : "Sensors, noise, center, rate";
            case MENU_FACTORY_RESET: return uk ? "Скинути налаштування і калібрування" : "Reset settings and calibration";
            case MENU_DISPLAY: return uk ? "Яскравість, вигляд, зберігач, сон, автозакриття" : "Brightness, view, screensaver, sleep, menu timeout";
            case MENU_LAYOUT: return uk ? "Смуги, куб, радар...; утримайте ліву: перегляд" : "Bars, cube, radar...; hold left: preview";
            case MENU_SAVER: return uk ? "Через скільки без дій; утримайте ліву: перегляд" : "After how long idle; hold left: preview";
            case MENU_SAVER_LED: return uk ? "Світлодіоди під час заставки: світять, дихають або гаснуть" : "LEDs during the screensaver: on, breathing or off";
            case MENU_POWER_ANIM: return uk ? "Як екран засинає і прокидається: діафрагма або старий телевізор" : "How the screen sleeps and wakes: iris or an old CRT TV";
            case MENU_UI_THEME: return uk ? "Темне або світле оформлення екрана і меню" : "Dark or light look of the screen and menus";
            case MENU_WALLPAPER: return uk ? "Фон головного екрана і меню; у редакторі видно одразу" : "Home screen and menu background, shown live in the editor";
            case MENU_SAVER_MENU: return uk ? "Затримка і тема зберігача екрана" : "Screensaver delay and theme";
            case MENU_SAVER_THEME: return uk ? "Що показує зберігач: куб, зорі, сніг, матриця..." : "What the screensaver shows: cube, stars, snow, matrix...";
            case MENU_SAVER_TEXT: return uk ? "Текст для теми Напис" : "Text for the Text theme";
            default: return "";
        }
    }

    void menu_draw()
    {
#ifdef HOME_DISPLAY
        const uint8_t l = lang();
        uint8_t count = 0;
        const uint8_t* items = page_items(g_menu.page, count);
        const uint8_t item = items[g_menu.cursor];
        if (g_menu.editing) {
            HOME_DISPLAY.drawEditor(kMenuLabels[l][item], menu_value_text(item), kEditHint[l], item == MENU_SPEED ? g_sensitivity_mode : 0, menu_get(item), menu_option_count(item));
        }
        else {
            const char* labels[MENU_COUNT];
            const char* values[MENU_COUNT];
            const char* helps[MENU_COUNT];
            uint8_t flags[MENU_COUNT];
            for (uint8_t i = 0; i < count; ++i) {
                labels[i] = kMenuLabels[l][items[i]];
                values[i] = menu_value_text(items[i]);
                helps[i] = menu_help(items[i]);
                flags[i] = (menu_item_disabled(items[i]) ? OledDisplay::MENU_ROW_DISABLED : 0) | ((items[i] == MENU_SAVER_TEXT || items[i] == MENU_THEME_CUBE) ? OledDisplay::MENU_ROW_DIVIDER : 0);
                switch (items[i]) { // rows that open a submenu or a screen
                    case MENU_LEDS:
                    case MENU_REBOOT:
                    case MENU_DISPLAY:
                    case MENU_RESPONSE:
                    case MENU_DIAG:
                    case MENU_INFO:
                    case MENU_SAVER_MENU: flags[i] |= OledDisplay::MENU_ROW_SUBMENU; break;
                    default: break;
                }
                if (items[i] >= MENU_THEME_CUBE && items[i] <= MENU_THEME_TESSERACT && items[i] - MENU_THEME_CUBE == g_settings.saver_theme) {
                    flags[i] |= OledDisplay::MENU_ROW_CHECKED; // selected theme
                }
            }
            HOME_DISPLAY.drawMenu(kPageTitle[l][g_menu.page], labels, values, count, g_menu.cursor, helps, flags);
        }
#endif
    }

    void menu_update(uint32_t now)
    {
        if (!is_running_state(stateMachine.get_state())) {
            if (g_menu.editing) {
                menu_restore_saved();
            }
            g_menu.open = false;
#ifdef HOME_DISPLAY
            HOME_DISPLAY.release();
#endif
            return;
        }

        // Menu clicks act on release, so pressing both buttons (long press =
        // calibrate) never triggers select/back first.
        const bool left = buttonController.isLeftHeld();
        const bool right = buttonController.isRightHeld();
        if (left && right) {
            g_menu.gesture_both = true;
        }
        const bool left_click = !left && g_menu.prev_left && !right && !g_menu.gesture_both;
        const bool right_click = !right && g_menu.prev_right && !left && !g_menu.gesture_both;
        if (!left && !right) {
            g_menu.gesture_both = false;
        }
        g_menu.prev_left = left;
        g_menu.prev_right = right;
        g_hid_buttons = 0;

        if (g_menu.game) {
            // Game: knob + buttons go to the game; no menu timeout while playing
            g_menu.last_input_ms = now;
            games::Input in;
            in.x = MENU_EDIT_SIGN * latest_estimated_state[0];
            in.y = MENU_NAV_SIGN * latest_estimated_state[1];
            in.twist = latest_estimated_state[5];
            in.left = left;
            in.right = right;
            in.left_down = left && !g_menu.game_prev_left;
            in.right_down = right && !g_menu.game_prev_right;
            g_menu.game_prev_left = left;
            g_menu.game_prev_right = right;
            if (!games::update(now, in)) {
                // Back to the Info screen it was started from; the press that left
                // the game is not a menu click
                g_menu.game = false;
                g_menu.gesture_both = true;
                g_menu.armed = false;
                g_menu.info = true;
                g_menu.info_drawn_ms = now;
                info_draw();
            }
            return;
        }

        // Long press requested a calibration: wait until both buttons are released
        if (g_menu.calibrate_wait_release) {
            g_menu.last_input_ms = now;
            if (!left && !right) {
                g_menu.calibrate_wait_release = false;
                g_menu.calibrate_at_ms = now + 3000;
                if (g_menu.calibrate_at_ms == 0) {
                    g_menu.calibrate_at_ms = 1;
                }
            }
            else {
#ifdef HOME_DISPLAY
                HOME_DISPLAY.drawCalibration(0, 0, true);
#endif
                return;
            }
        }

        // Calibration countdown: hands off the knob, then start
        if (g_menu.calibrate_at_ms) {
            if (right_click) {
                g_menu.calibrate_at_ms = 0;
                g_menu.dirty = true;
            }
            else if (static_cast<int32_t>(now - g_menu.calibrate_at_ms) >= 0) {
                menu_close();
                for (int i = 0; i < 12; ++i) {
                    latest_estimated_state[i] = 0.0f;
                }
                stateMachine.enter_CALIBRATE_COLLECT();
                return;
            }
            else {
                // Hands-off countdown, shown as stage 1 of the calibration screen
                const uint32_t remaining = g_menu.calibrate_at_ms - now;
                g_menu.dirty = false;
#ifdef HOME_DISPLAY
                HOME_DISPLAY.drawCalibration(0, static_cast<uint8_t>(100u - remaining * 100u / 3000u), true);
#endif
                (void)remaining;
                return;
            }
        }

        if (g_menu.info) {
            // Info screen: forward/backward push scrolls, either button goes back
            const int8_t scroll = menu_read_knob(-MENU_NAV_SIGN * latest_estimated_state[1], MENU_NAV_THRESHOLD, now);
            // Easter egg: holding the left button alone for a second starts the game
            if (left && !right && !g_menu.gesture_both) {
                if (g_menu.info_left_since_ms == 0) {
                    g_menu.info_left_since_ms = now ? now : 1;
                }
                g_menu.last_input_ms = now;
                if (now - g_menu.info_left_since_ms >= 1000) {
                    g_menu.info_left_since_ms = 0;
#ifdef HOME_DISPLAY
                    if (U8G2* gfx = HOME_DISPLAY.beginCustom()) {
                        g_menu.info = false;
                        g_menu.game = true;
                        g_menu.game_prev_left = left; // the held press is not a game action
                        g_menu.game_prev_right = right;
                        g_menu.gesture_both = true;   // and its release is not a menu click
                        games::start(games::GAME_MAZE, lang(), now, gfx);
                    }
#endif
                    return;
                }
            }
            else {
                g_menu.info_left_since_ms = 0;
            }
            if (scroll || left_click || right_click) {
                g_menu.last_input_ms = now;
            }
            else if (kMenuTimeoutMs[g_settings.menu_timeout] != 0 && now - g_menu.last_input_ms > kMenuTimeoutMs[g_settings.menu_timeout]) {
                menu_close();
                return;
            }
            if (left_click || right_click) {
                // Back to the settings list; the click is consumed here so it
                // doesn't also close the menu
                g_menu.info = false;
                g_menu.armed = false;
                g_menu.dirty = false;
                menu_draw();
                return;
            }
            else {
                const int max_scroll = kInfoLines > kInfoRows ? kInfoLines - kInfoRows : 0;
                int s = g_menu.info_scroll + scroll;
                s = s < 0 ? 0 : (s > max_scroll ? max_scroll : s);
                if (scroll || now - g_menu.info_drawn_ms >= 1000) { // live values: redraw every second
                    g_menu.info_scroll = static_cast<uint8_t>(s);
                    g_menu.info_drawn_ms = now;
                    info_draw();
                }
                return;
            }
        }

        if (g_menu.preview) {
            // Any button press or a clear knob push ends the preview
            g_menu.last_input_ms = now;
            bool moved = false;
            for (int i = 0; i < 6; ++i) {
                moved = moved || fabsf(latest_estimated_state[i]) > 0.35f;
            }
            const bool pressed = (left && !g_menu.preview_prev_left) || (right && !g_menu.preview_prev_right);
            g_menu.preview_prev_left = left;
            g_menu.preview_prev_right = right;
            if (g_menu.preview_home) {
                moved = false; // the home view follows the knob: only a button ends it
            }
            if (pressed || (moved && now - g_menu.preview_start_ms > 500)) {
#ifdef HOME_DISPLAY
                if (g_menu.preview_home) {
                    HOME_DISPLAY.endHomePreview();
                }
                else {
                    HOME_DISPLAY.endSaverPreview();
                }
#endif
                g_menu.preview_home = false;
                g_menu.preview = false;
                g_menu.gesture_both = true; // this press is not a menu click
                g_menu.armed = false;
                menu_draw();
                return;
            }
#ifdef HOME_DISPLAY
            if (!g_menu.preview_home) {
                HOME_DISPLAY.saverPreviewFrame(now);
            }
#endif
            return;
        }

        if (g_menu.text_edit) {
            // Left/right push (round LCD: twist, clockwise = right): move the cursor;
            // forward/backward push: change the character
#if ROUND_LCD_ENABLED
            const float x = MENU_TWIST_SIGN * latest_estimated_state[5];
            const float x_threshold = MENU_TWIST_THRESHOLD;
#else
            const float x = MENU_EDIT_SIGN * latest_estimated_state[0];
            const float x_threshold = MENU_EDIT_THRESHOLD;
#endif
            const float y = -MENU_NAV_SIGN * latest_estimated_state[1]; // positive = backward
            const bool horizontal = fabsf(x) >= fabsf(y);
            const int8_t step = horizontal ? menu_read_knob(x, x_threshold, now) : menu_read_knob(y, MENU_NAV_THRESHOLD, now, true);
            if (step || left_click || right_click) {
                g_menu.last_input_ms = now;
            }
            if (left_click || right_click) {
                if (left_click) {
                    text_edit_save();
                }
                g_menu.text_edit = false;
                g_menu.armed = false;
                menu_draw();
                return;
            }
            if (step && horizontal) {
                const int pos = g_menu.text_pos + step;
                const int max_pos = g_menu.text_len < kTextMaxLen ? g_menu.text_len : kTextMaxLen - 1;
                if (pos >= 0 && pos <= max_pos) {
                    g_menu.text_pos = static_cast<uint8_t>(pos);
                }
            }
            else if (step) {
                if (g_menu.text_pos == g_menu.text_len && g_menu.text_len < kTextMaxLen) {
                    g_menu.text_chars[g_menu.text_len++] = 0; // new character starts at space
                }
                uint8_t& c = g_menu.text_chars[g_menu.text_pos];
                c = static_cast<uint8_t>((c + g_charset_len - step) % g_charset_len); // forward = next
            }
            if (step) {
                text_edit_draw();
            }
            return;
        }

        if (g_menu.center) {
            // Real center window: either button goes back, refreshes live (the knob may be moved
            // to watch the live dot; it is not a menu input here)
            g_menu.last_input_ms = now; // stays open while being watched
            if (left_click || right_click) {
                g_menu.center = false; // back to the diagnostics list
                g_menu.diag_drawn_ms = now;
                diag_draw();
                return;
            }
            if (now - g_menu.center_drawn_ms >= 30) { // ~30 fps (a full frame takes ~23 ms at 400 kHz, ~10 ms at 1 MHz)
                g_menu.center_drawn_ms = now;
                center_draw();
            }
            return;
        }

        if (g_menu.diag) {
            // Diagnostics: forward/backward push scrolls, either button goes back, values refresh live
            const int8_t scroll = menu_read_knob(-MENU_NAV_SIGN * latest_estimated_state[1], MENU_NAV_THRESHOLD, now);
            g_menu.last_input_ms = now; // stays open while being watched
            if (left_click) {
                // first row "Center >": the real rest center window
                g_menu.center = true;
                g_menu.center_drawn_ms = now;
                center_draw();
                return;
            }
            if (right_click) {
                g_menu.diag = false;
                g_menu.armed = false;
                g_menu.dirty = false;
                menu_draw();
                return;
            }
            const int max_scroll = kDiagLines > kInfoRows ? kDiagLines - kInfoRows : 0;
            int s = g_menu.diag_scroll + scroll;
            s = s < 0 ? 0 : (s > max_scroll ? max_scroll : s);
            if (scroll || now - g_menu.diag_drawn_ms >= 250) {
                g_menu.diag_scroll = static_cast<uint8_t>(s);
                g_menu.diag_drawn_ms = now;
                diag_draw();
            }
            return;
        }

        // Holding left alone for a second previews: in the screensaver submenu the theme of the
        // row (theme rows) or the selected theme (other rows); on the home view row or in its
        // editor the home view (the edited value)
        uint8_t lp_count = 0;
        const uint8_t lp_item = page_items(g_menu.page, lp_count)[g_menu.cursor];
        const bool lp_saver = !g_menu.editing && g_menu.page == PAGE_SAVER;
        const bool lp_home = lp_item == MENU_LAYOUT;
        if ((lp_saver || lp_home) && left && !right && !g_menu.gesture_both) {
            if (g_menu.list_left_since_ms == 0) {
                g_menu.list_left_since_ms = now ? now : 1;
            }
            g_menu.last_input_ms = now;
            if (now - g_menu.list_left_since_ms >= 1000) {
                g_menu.list_left_since_ms = 0;
#ifdef HOME_DISPLAY
                if (lp_home) {
                    HOME_DISPLAY.startHomePreview(g_settings.layout);
                }
                else {
                    const uint8_t theme = lp_item >= MENU_THEME_CUBE && lp_item <= MENU_THEME_TESSERACT ? lp_item - MENU_THEME_CUBE : g_settings.saver_theme;
                    HOME_DISPLAY.startSaverPreview(theme);
                }
#endif
                g_menu.preview = true;
                g_menu.preview_home = lp_home;
                g_menu.preview_prev_left = left; // the held press does not end the preview
                g_menu.preview_prev_right = right;
                g_menu.preview_start_ms = now;
                g_menu.gesture_both = true; // and its release is not a click on the row
                return;
            }
        }
        else {
            g_menu.list_left_since_ms = 0;
        }

        // List: forward/backward push (forward = up). Editor: left/right push (right = next value);
        // on the round LCD a twist instead (clockwise = next value, like the editor's range arc).
#if ROUND_LCD_ENABLED
        const float edit_input = MENU_TWIST_SIGN * latest_estimated_state[5];
        const float edit_threshold = MENU_TWIST_THRESHOLD;
#else
        const float edit_input = MENU_EDIT_SIGN * latest_estimated_state[0];
        const float edit_threshold = MENU_EDIT_THRESHOLD;
#endif
        const int8_t step = g_menu.editing
                                ? menu_read_knob(edit_input, edit_threshold, now, menu_option_count(page_items(g_menu.page, g_menu_tmp_count)[g_menu.cursor]) > 20)
                                : menu_read_knob(-MENU_NAV_SIGN * latest_estimated_state[1], MENU_NAV_THRESHOLD, now);
        if (step || left_click || right_click) {
            g_menu.last_input_ms = now;
            g_menu.dirty = true;
        }
        else if (kMenuTimeoutMs[g_settings.menu_timeout] != 0 && now - g_menu.last_input_ms > kMenuTimeoutMs[g_settings.menu_timeout]) {
            if (g_menu.editing) {
                menu_restore_saved();
            }
            menu_close();
            return;
        }

        uint8_t page_count = 0;
        const uint8_t* page = page_items(g_menu.page, page_count);
        const uint8_t item = page[g_menu.cursor];

        if (g_menu.editing) {
            const uint8_t n = menu_option_count(item);
            if (step) {
                // Stops at the first / last value (no wrap-around)
                const int cur = menu_get(item);
                const int next = cur + step;
                if (next >= 0 && next < n) {
                    menu_set(item, static_cast<uint8_t>(next));
                }
            }
            if (left_click) {
                g_menu.editing = false;
                g_menu.armed = false; // switch gesture: wait for the knob to center
                if (item == MENU_FACTORY_RESET) {
                    if (g_menu.reset_confirm) {
                        factory_reset(); // reboots
                    }
                }
                else if (item == MENU_SPEED) {
                    save_sensitivity_mode();
                }
                else {
                    save_settings();
                }
            }
            else if (right_click) {
                g_menu.editing = false;
                g_menu.armed = false;
                menu_restore_saved();
            }
        }
        else {
            if (step) {
                g_menu.cursor = static_cast<uint8_t>((g_menu.cursor + page_count + step) % page_count);
            }
            if (right_click && g_menu.page != PAGE_MAIN) {
                // Back to the parent page, on the item that opened this one
                const uint8_t from = g_menu.page;
                g_menu.page = page_parent(from);
                g_menu.cursor = g_menu.back_cursor[from];
            }
            else if (right_click) {
                menu_close();
                return;
            }
            else if (left_click && menu_item_disabled(item)) {
                // grayed out: nothing to edit
            }
            else if (left_click) {
                if (item == MENU_DIAG) {
                    g_menu.diag = true;
                    g_menu.diag_scroll = 0;
                    g_menu.diag_drawn_ms = now;
                    g_menu.armed = false;
                    diag_draw();
                    return;
                }
                if (item == MENU_INFO) {
                    g_menu.info = true;
                    g_menu.info_scroll = 0;
                    g_menu.info_drawn_ms = now;
                    g_menu.armed = false;
                    info_draw();
                    return;
                }
                if (item == MENU_SAVER_THEME || item == MENU_SAVER_MENU) {
                    const uint8_t to = item == MENU_SAVER_THEME ? PAGE_THEMES : PAGE_SAVER;
                    g_menu.back_cursor[to] = g_menu.cursor;
                    g_menu.page = to;
                    g_menu.cursor = to == PAGE_THEMES ? g_settings.saver_theme : 0;
                }
                else if (item >= MENU_THEME_CUBE && item <= MENU_THEME_TESSERACT) {
                    g_settings.saver_theme = item - MENU_THEME_CUBE;
                    save_settings();
                    apply_settings();
                }
                else if (item == MENU_SAVER_TEXT) {
                    text_edit_begin();
                    text_edit_draw();
                    return;
                }
                else if (item == MENU_LEDS || item == MENU_REBOOT || item == MENU_RESPONSE || item == MENU_DISPLAY) {
                    uint8_t to = PAGE_DISPLAY;
                    switch (item) {
                        case MENU_LEDS: to = PAGE_LEDS; break;
                        case MENU_REBOOT: to = PAGE_REBOOT; break;
                        case MENU_RESPONSE: to = PAGE_RESPONSE; break;
                        default: break;
                    }
                    g_menu.back_cursor[to] = g_menu.cursor;
                    g_menu.page = to;
                    g_menu.cursor = 0;
                }
                else if (item == MENU_RESTART || item == MENU_BOOTLOADER) {
                    menu_reboot(item == MENU_BOOTLOADER);
                }
                else if (item == MENU_CALIBRATE) {
                    g_menu.calibrate_at_ms = now + 3000;
                    g_menu.dirty = true;
                    return;
                }
                else {
                    g_menu.editing = true;
                    g_menu.armed = false; // switch gesture: wait for the knob to center
                    g_menu.saved_settings = g_settings;
                    g_menu.saved_mode = g_sensitivity_mode;
                    g_menu.reset_confirm = 0; // factory reset always starts at "No"
                }
            }
        }

        if (g_menu.dirty) {
            g_menu.dirty = false;
            menu_draw();
        }
    }
}




void setup()
{
    PowerManager::begin();

    Serial.begin(115200);

    // Initialize HID controller for USB communication
    hidController.begin();

    // Initialize the hall sensor controller
    hallController.begin();

    // Initialize the LED controller
    ledController.begin();

    // Initialize the button controller
    buttonController.begin();

    // Initialize the state machine
    stateMachine.enter_BOOT();

    // Settings from the old, smaller filesystem (once, after the layout change)
    fs_migration::run();

    // Initialize filesystem and load calibration data if available
    if (!Calibration::initialize_filesystem()) {
        ledController.queue_blinking_animation(LED_CALIBRATION_FAILURE_COLOR, 200, 200, 1); // blink MAGENTA one time to indicate filesystem initialization failure
    }
    else {
        load_sensitivity_mode();
        load_settings();
        usage::load();
        calinfo::load();
        // An update the OTA loader has already installed: free the image and drop its
        // instruction file (the new firmware is running, so both are done)
        if (LittleFS.exists("firmware.bin")) {
            LittleFS.remove("firmware.bin");
        }
        if (LittleFS.exists("otacommand.bin")) {
            LittleFS.remove("otacommand.bin");
        }
#ifdef HOME_DISPLAY
        games::begin();
#endif
    }
    hidController.setOutputGain(output_gain());

    apply_settings();
#ifdef HOME_DISPLAY
    HOME_DISPLAY.begin();
    if (g_settings.boot_animation) {
        HOME_DISPLAY.startBootAnimation();
    }
#endif
    wdt::g_caused_reboot = watchdog_enable_caused_reboot();
    if (wdt::g_caused_reboot) {
        Serial.println("Restarted by the watchdog");
    }
    wdt::start(); // after setup: formatting the filesystem on first boot may take seconds
}

void loop()
{
    serial_update::poll(); // firmware update over the serial port (blocks while it runs)
    const uint32_t now = millis();
    wdt::feed(now);
    float rawSensorData[9];
    uint8_t sensor_status;

    StateMachine::State current_state = stateMachine.get_state();
    if (menu_is_open() || (!is_running_state(current_state) && current_state != StateMachine::State::SLEEP)) {
        g_sleep_timer_restart_ms = now; // paused: counts from the beginning once back to normal
    }

    // Update the display before the state handlers run, so entering SLEEP sends the
    // display-off command while the clocks are still at full speed.
#ifdef HOME_DISPLAY
    {
        OledDisplay::Status oled_status = OledDisplay::Status::STARTING;
        switch (current_state) {
            case StateMachine::State::RUNNING:
            case StateMachine::State::RUNNING_WITHOUT_CALIBRATION: oled_status = OledDisplay::Status::RUNNING; break;
            case StateMachine::State::CALIBRATE_COLLECT:
            case StateMachine::State::CALIBRATE_COMPUTE: oled_status = OledDisplay::Status::CALIBRATING; break;
            case StateMachine::State::SENSOR_ERROR:
            case StateMachine::State::SENSOR_RECONNECT: oled_status = OledDisplay::Status::SENSOR_ERROR; break;
            case StateMachine::State::SLEEP: oled_status = OledDisplay::Status::SLEEP; break;
            default: break;
        }
        // A fault still being recovered from: keep showing what was there before
        const bool recovering = g_sensor_fault_since_ms != 0 && !g_sensor_fault_shown;
        if (recovering) {
            oled_status = g_sensor_fault_from_sleep ? OledDisplay::Status::SLEEP : OledDisplay::Status::RUNNING;
        }
        HOME_DISPLAY.setRecovering(recovering); // blinking dot top right (screen on only)
        // Host asleep (USB suspended): screen off as well
        if (TinyUSBDevice.suspended()) {
            oled_status = OledDisplay::Status::SLEEP;
        }
        // Calibration progress screen (stage list + progress bar)
        if (current_state == StateMachine::State::CALIBRATE_COLLECT) {
            const uint32_t since = now - stateMachine.get_last_state_change_time_ms();
            if (since < CALIBRATION_SETTLE_DELAY_MS) {
                HOME_DISPLAY.drawCalibration(0, static_cast<uint8_t>(since * 100 / CALIBRATION_SETTLE_DELAY_MS), false);
            }
            else {
                HOME_DISPLAY.drawCalibration(1, static_cast<uint8_t>(Calibration::get_sample_count() * 100u / CALIBRATION_SAMPLE_COUNT), false);
            }
        }
        else if (current_state == StateMachine::State::CALIBRATE_COMPUTE) {
            HOME_DISPLAY.drawCalibration(2, 100, false); // drawn before the (blocking) fit runs below
        }

        // Calibration outcome: success / failure screen for a few seconds
        static uint32_t shown_cal_result_seq = 0;
        if (stateMachine.get_calibration_result_seq() != shown_cal_result_seq) {
            shown_cal_result_seq = stateMachine.get_calibration_result_seq();
            if (stateMachine.get_last_calibration_result() == StateMachine::CalibrationResult::SUCCESS || stateMachine.get_last_calibration_result() == StateMachine::CalibrationResult::SUCCESS_NOT_SAVED) {
                calinfo::record(Calibration::get_last_fit_rms(), Calibration::get_last_fit_field());
            }
            OledDisplay::CalResult r = OledDisplay::CalResult::SUCCESS;
            switch (stateMachine.get_last_calibration_result()) {
                case StateMachine::CalibrationResult::SUCCESS_NOT_SAVED: r = OledDisplay::CalResult::SUCCESS_NOT_SAVED; break;
                case StateMachine::CalibrationResult::FAILED_KEPT_PREVIOUS: r = OledDisplay::CalResult::FAILED_KEPT_PREVIOUS; break;
                case StateMachine::CalibrationResult::FAILED_NO_CALIBRATION: r = OledDisplay::CalResult::FAILED_NO_CALIBRATION; break;
                case StateMachine::CalibrationResult::TIMEOUT: r = OledDisplay::CalResult::TIMEOUT; break;
                default: break;
            }
            HOME_DISPLAY.showCalibrationResult(r);
        }

        {
            // Axis bars, same signs as the HID report (y, z, ry, rz flipped)
            const float* e = latest_estimated_state;
            const float axes[6] = {e[0], -e[1], -e[2], e[3], -e[4], -e[5]};
            HOME_DISPLAY.setAxes(axes);
        }
        HOME_DISPLAY.setPrecision(g_precision_on, g_precision_factor);
        g_dbg_oled_status = static_cast<int>(oled_status);
        HOME_DISPLAY.update(oled_status, g_sensitivity_mode, sensitivity_gain(g_sensitivity_mode));
    }
#endif


    switch (current_state) {
        case StateMachine::State::BOOT: {
            // Give some time for the system to stabilize, then transition to CHECK_SENSORS

            // Read raw sensor data from the hall sensors, do nothing with it just yet
            sensor_status = hallController.read(rawSensorData);

            stateMachine.handle_BOOT(now);
            break;
        }

        case StateMachine::State::CHECK_SENSORS: {
            // Check if the hall sensors are delivering valid data
            sensor_status = hallController.read(rawSensorData);
#if DEBUG_MAIN_SERIAL
            Helpers::print_raw_sensor_data(rawSensorData);
#endif

            if (sensor_status == HALL_STATUS_OK && g_sensor_fault_since_ms != 0) {
                // Recovered from a fault during operation
                const bool back_to_sleep = g_sensor_fault_from_sleep;
                end_sensor_fault();
                if (back_to_sleep) {
                    stateMachine.enter_SLEEP(); // nobody touched the mouse: don't wake it up
                }
                else {
                    enter_running_state(); // quietly, without the "sensors OK" blink
                }
                break;
            }
            stateMachine.handle_CHECK_SENSORS(sensor_status == HALL_STATUS_OK);
            break;
        }

        case StateMachine::State::SENSOR_ERROR: {
            update_sensor_fault(now);
            // Failed to get hall sensor values, reattempt CHECK_SENSORS repeatedly after a delay.
            // An error from SLEEP leaves the low sleep clocks on: restore them first, else the
            // re-init sets the I2C divider for 48 MHz and it is wrong once RUNNING restores them.
            PowerManager::exitSleep();
            CoreMailbox::setCore1Sleeping(false);
            if (now - stateMachine.get_last_state_change_time_ms() > SENSOR_RECONNECT_DELAY_MS) {
                stateMachine.enter_SENSOR_RECONNECT();
            }
            break;
        }

        case StateMachine::State::SENSOR_RECONNECT: {
            // Reattempt to reconnect to hall sensors
            hallController.begin(); // Reinitialize the hall sensor controller
            stateMachine.enter_CHECK_SENSORS();
            break;
        }

        case StateMachine::State::CALIBRATION_FROM_FILE: {
            // Attempt to load calibration data from file
            stateMachine.handle_CALIBRATION_FROM_FILE();
            break;
        }

        case StateMachine::State::CALIBRATE_COLLECT: {
            // Collect raw sensor data for calibration

            // Handle completeness and timeout checks for calibration collection
            if (stateMachine.handle_CALIBRATE_COLLECT_partial(now)) {
                break;
            }

            // Let the knob spring back after the buttons were released before sampling
            if (now - stateMachine.get_last_state_change_time_ms() < CALIBRATION_SETTLE_DELAY_MS) {
                break;
            }

            // Read raw sensor data from the hall sensors and add it to the calibration samples
            if (now - stateMachine.get_last_calibration_sample_time_ms() >= CALIBRATION_SAMPLE_DELAY_MS) {
                sensor_status = hallController.read(rawSensorData);
                if (sensor_status == HALL_STATUS_OK) {
                    Calibration::add_sample(rawSensorData);
                    stateMachine.set_last_calibration_sample_time_ms(now);
                }
            }
            break;
        }

        case StateMachine::State::CALIBRATE_COMPUTE: {
            wdt::pause(); // the fit blocks the loop
            stateMachine.handle_CALIBRATE_COMPUTE();
            wdt::start();
            break;
        }

        case StateMachine::State::RUNNING_WITHOUT_CALIBRATION:
        case StateMachine::State::RUNNING: {
            // RUNNING state: Normal operation
            // Check for Core 1 response and update the latest estimated state
            // read raw sensor data, send to Core 1 for processing

            // Ensure modules and Core 1 are in the correct state
            PowerManager::exitSleep();
            hallController.enterFastMode();
            CoreMailbox::setCore1Sleeping(false);

            static uint32_t last_filtered_seq = 0;
            CoreMailbox::FilteredData local_filtered = {};

            if (CoreMailbox::consumeFiltered(last_filtered_seq, local_filtered)) {

                stateMachine.set_last_filtered_data_received_time_ms(now);
                diag::on_filtered(now);

#if defined(ENABLE_PERFORMANCE_PROFILING) && (PERFORMANCE_PROFILING_LEVEL == 1)
                lite_profiler_on_new_filtered_value(now);
#endif

                for (int index = 0; index < 12; ++index) {
                    latest_estimated_state[index] = local_filtered.state[index];
                }

                // Print roundtrip time between consecutive readings->filtering->return
                // Implies frequency of HID updates must be less than this
                float dt_ms = local_filtered.dt * 1e3;
                MAIN_TIMING_LOG_PRINT("Filter DT: ");
                MAIN_TIMING_LOG_PRINT(dt_ms);
                MAIN_TIMING_LOG_PRINTLN(" ms");

#if DEBUG_POSE_SERIAL
                {
                    static uint32_t last_pose_print_ms = 0;
                    if (now - last_pose_print_ms >= 100) {
                        last_pose_print_ms = now;
                        const float r2d = 180.0f / 3.14159265f;
                        // POSE,ms,raw x y z [um],raw rx ry rz [mdeg],corr x y z [um],corr rx ry rz [mdeg],out x..rz [x1000]
                        Serial.printf("POSE,%lu,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld\n",
                                      (unsigned long)now,
                                      lroundf(g_dbg_raw_pose[0] * 1000.0f), lroundf(g_dbg_raw_pose[1] * 1000.0f), lroundf(g_dbg_raw_pose[2] * 1000.0f),
                                      lroundf(g_dbg_raw_pose[3] * r2d * 1000.0f), lroundf(g_dbg_raw_pose[4] * r2d * 1000.0f), lroundf(g_dbg_raw_pose[5] * r2d * 1000.0f),
                                      lroundf(g_dbg_corrected_pose[0] * 1000.0f), lroundf(g_dbg_corrected_pose[1] * 1000.0f), lroundf(g_dbg_corrected_pose[2] * 1000.0f),
                                      lroundf(g_dbg_corrected_pose[3] * r2d * 1000.0f), lroundf(g_dbg_corrected_pose[4] * r2d * 1000.0f), lroundf(g_dbg_corrected_pose[5] * r2d * 1000.0f),
                                      lroundf(latest_estimated_state[0] * 1000.0f), lroundf(latest_estimated_state[1] * 1000.0f), lroundf(latest_estimated_state[2] * 1000.0f),
                                      lroundf(latest_estimated_state[3] * 1000.0f), lroundf(latest_estimated_state[4] * 1000.0f), lroundf(latest_estimated_state[5] * 1000.0f));
                    }
                }
#endif
#if DEBUG_MAIN_SERIAL
                // Print the latest estimated state for debugging
                Helpers::print_estimated_state(latest_estimated_state);
                // Condensed print for debugging
                // Helpers::print_condensed_estimated_state(latest_estimated_state);
#endif
            }

            PERFORMANCE_BEGIN(0, PerformanceProfiler::Section::CORE0_SENSOR_READ);
            sensor_status = hallController.read(rawSensorData);
            PERFORMANCE_END(0, PerformanceProfiler::Section::CORE0_SENSOR_READ);
#if DEBUG_MAIN_SERIAL
            Helpers::print_raw_sensor_data(rawSensorData);
#endif

            if (sensor_status == HALL_STATUS_OK) {
                diag::on_raw(rawSensorData);
                PERFORMANCE_BEGIN(0, PerformanceProfiler::Section::CORE0_HANDOVER);
                CoreMailbox::publishRaw(rawSensorData, micros());
                PERFORMANCE_END(0, PerformanceProfiler::Section::CORE0_HANDOVER);
            }

            const bool wake_grace_active = sleepController.wakeGraceActive(now);
            // Right after wake core 1 is still leaving its 100 ms sleep poll and the
            // sensors restart in fast mode, so the first filtered sample can take
            // longer than the normal timeout; use the sleep timeout during the grace.
            // The same applies to the first second after (re)entering RUNNING, e.g. after a
            // sensor reconnect, while the filter restarts.
            const bool start_grace_active = now - stateMachine.get_last_state_change_time_ms() < SLEEP_WAKE_GRACE_MS;
            const uint32_t read_error_timeout_ms = (wake_grace_active || start_grace_active) ? SLEEP_SENSOR_ERROR_TIMEOUT_MS : RUNNING_STATE_READ_ERROR_TIMEOUT_MS;
            if (now - stateMachine.get_last_filtered_data_received_time_ms() > read_error_timeout_ms) {
                begin_sensor_fault(now, false);
                stateMachine.enter_SENSOR_ERROR();
                break;
            }

            // Inactivity counts from the latest of: the last HID report, the end of the
            // menu / calibration, wake-up, and local knob/button activity
            const uint32_t since_report_ms = now - hidController.get_last_report_time_ms();
            const uint32_t since_busy_ms = now - g_sleep_timer_restart_ms;
            const uint32_t idle_ms = since_report_ms < since_busy_ms ? since_report_ms : since_busy_ms;
#ifdef HOME_DISPLAY
            // lets the stars screensaver speed up to light speed just before sleep
            if (wake_grace_active || menu_is_open() || RUNNING_STATE_INACTIVITY_TIMEOUT_MS == 0xFFFFFFFFu) {
                HOME_DISPLAY.setSleepIn(0xFFFFFFFFu);
            }
            else {
                HOME_DISPLAY.setSleepIn(idle_ms < RUNNING_STATE_INACTIVITY_TIMEOUT_MS ? RUNNING_STATE_INACTIVITY_TIMEOUT_MS - idle_ms : 0);
            }
#endif
            if (!wake_grace_active && !menu_is_open() && idle_ms > RUNNING_STATE_INACTIVITY_TIMEOUT_MS) {
                // Transition to SLEEP on inactivity.
                // We can infer inactivity by checking time last HID report was sent
                // as we only send HID on changes in axes or buttons.
                stateMachine.enter_SLEEP();
            }
            else {
                enter_running_state();
            }
            break;
        }

        case StateMachine::State::SLEEP: {
            CoreMailbox::setCore1Sleeping(true);
            // Only the knob or a button wakes the mouse, never a HID report or the USB host
            const bool button_active = g_hid_buttons != 0 || buttonController.isLeftHeld() || buttonController.isRightHeld();
            const SleepController::Result sleep_result = sleepController.update(now, button_active, hallController, ledController,
#ifdef HOME_DISPLAY
                                                                                 HOME_DISPLAY.sleepAnimationActive()
#else
                                                                                 false
#endif
            );

            if (sleep_result == SleepController::Result::SENSOR_TIMEOUT) {
                begin_sensor_fault(now, true);
                stateMachine.enter_SENSOR_ERROR();
                break;
            }

            if (sleep_result == SleepController::Result::WAKE_REQUESTED) {
                CoreMailbox::setCore1Sleeping(false);
                for (int i = 0; i < 12; i++) {
                    latest_estimated_state[i] = 0.0;
                }
                // Keep the current button bits; sending 0 here would make a button
                // press that woke the device arrive at the host as press/release/press.
                hidController.sendReport(latest_estimated_state, g_hid_buttons, true);
                // Restart the inactivity timer: without a USB host no report is sent,
                // so the last-report time alone would put it straight back to sleep
                g_sleep_timer_restart_ms = now;

                enter_running_state();
                g_show_mode_pending = true;
            }
            break;
        }

        default: {
            // Serial.println("Unknown state. Should not happen.");
            break;
        }
    }

    // Outside of the running states no fresh pose is produced. Never keep
    // reporting a stale non-zero pose, otherwise the host keeps moving the view
    // (e.g. sensor error or calibration started while the knob was deflected).
    if (!is_running_state(stateMachine.get_state())) {
        for (int i = 0; i < 12; ++i) {
            latest_estimated_state[i] = 0.0f;
        }
    }

    // Safe to access latest_estimated_state here for any other processing or output
    // For example, you could use it to update a display, send over serial, etc

    // Show the current sensitivity mode once normal operation (re)starts
    if (g_show_mode_pending && is_running_state(stateMachine.get_state())) {
        g_show_mode_pending = false;
        show_sensitivity_mode();
    }

    // Updates
    buttonController.update(); // Do first, so we can react to button presses immediately

    // Handle combo button states first
    ButtonController::ComboState combo_state = buttonController.getComboState();
    if (combo_state == ButtonController::ComboState::LONG_PRESSED) {
        // Release both buttons on the host and swallow the rest of the combo
        g_hid_buttons = 0;
        g_suppress_buttons_until_release = true;

        // Long press opens the settings menu (calibration is an item there).
        // Without an OLED it starts a recalibration instead: armed now, started on
        // release, so the knob is not pressed while calibration samples are collected.
        // Only from normal operation; in error/boot states the sensors are not
        // delivering usable data.
        if (menu_is_open()) {
            menu_request_calibration();
        }
        else if (is_running_state(stateMachine.get_state())) {
#ifdef HOME_DISPLAY
            if (HOME_DISPLAY.present()) {
                menu_open(now);
            }
            else
#endif
            {
                g_calibration_armed = true;
                // Single blue blink: "release both buttons to calibrate"
                ledController.queue_blinking_animation(LED_CALIBRATION_COLOR, 200, 200, 1);
            }
        }
    }

    // Holding both buttons for BOOTLOADER_HOLD_MS reboots into the USB bootloader
    const bool both_buttons_held = buttonController.isLeftHeld() && buttonController.isRightHeld();
    if (both_buttons_held) {
        if (g_both_buttons_held_since_ms == 0) {
            g_both_buttons_held_since_ms = now == 0 ? 1 : now;
        }
        else if (now - g_both_buttons_held_since_ms >= BOOTLOADER_HOLD_MS) {
            ledController.off();
            rp2040.rebootToBootloader(); // does not return
        }
    }
    else {
        g_both_buttons_held_since_ms = 0;
    }

    if (g_suppress_buttons_until_release && !buttonController.isLeftHeld() && !buttonController.isRightHeld()) {
        g_suppress_buttons_until_release = false;

        if (g_calibration_armed) {
            g_calibration_armed = false;
            if (is_running_state(stateMachine.get_state())) {
                for (int i = 0; i < 12; ++i) {
                    latest_estimated_state[i] = 0.0f;
                }
                stateMachine.enter_CALIBRATE_COLLECT();
            }
        }
    }

    // Per-button events are only consumed here to reset their state; host
    // reporting works on the debounced held states with chord detection below.
    (void)buttonController.getLeftButtonState();
    (void)buttonController.getRightButtonState();
    if (menu_is_open()) {
        menu_update(now);
        g_chord = ChordState();
        g_chord.prev_left = buttonController.isLeftHeld();
        g_chord.prev_right = buttonController.isRightHeld();
    }
    else {
        const bool left = buttonController.isLeftHeld();
        const bool right = buttonController.isRightHeld();
        const bool left_down_edge = left && !g_chord.prev_left;
        const bool right_down_edge = right && !g_chord.prev_right;
        const uint16_t held_mask = (left ? 0x0001 : 0) | (right ? 0x0002 : 0);

        // Finish a quick tap: release it once the press had time to reach the host
        if (g_chord.tap_release_mask && now >= g_chord.tap_release_at_ms) {
            g_hid_buttons &= ~(g_chord.tap_release_mask & ~held_mask);
            g_chord.tap_release_mask = 0;
        }

        if (g_chord.chord) {
            if (!left && !right) {
                // Chord released
                g_chord.chord = false;
                const bool was_click = !g_calibration_armed && !g_suppress_buttons_until_release && (now - g_chord.chord_start_ms) <= BUTTON_CHORD_CLICK_MAX_MS;
                if (was_click && is_running_state(stateMachine.get_state())) {
                    cycle_sensitivity_mode();
                }
            }
        }
        else {
            // New press while nothing is reported or pending: hold it back
            if ((left_down_edge || right_down_edge) && g_hid_buttons == 0 && !g_chord.pending && !g_suppress_buttons_until_release) {
                g_chord.pending = true;
                g_chord.pending_mask = held_mask;
                g_chord.pending_since_ms = now;
            }
            else if (g_chord.pending) {
                g_chord.pending_mask |= held_mask;
            }

            if (g_chord.pending) {
                if (left && right) {
                    // Both buttons inside the window: chord, nothing goes to the host
                    g_chord.pending = false;
                    g_chord.chord = true;
                    g_chord.chord_start_ms = g_chord.pending_since_ms;
                }
                else if (now - g_chord.pending_since_ms >= BUTTON_CHORD_WINDOW_MS || held_mask == 0) {
                    // Window over (or already released): report the press normally
                    g_chord.pending = false;
                    g_hid_buttons |= g_chord.pending_mask;
                    const uint16_t released = g_chord.pending_mask & ~held_mask;
                    if (released) {
                        g_chord.tap_release_mask |= released;
                        g_chord.tap_release_at_ms = now + 30;
                    }
                }
            }
            else if (!g_suppress_buttons_until_release) {
                // A button is already reported: follow presses/releases directly
                if (g_hid_buttons) {
                    g_hid_buttons |= held_mask;
                }
                g_hid_buttons &= (held_mask | g_chord.tap_release_mask);
            }
            else {
                g_hid_buttons &= held_mask;
            }
        }

        g_chord.prev_left = left;
        g_chord.prev_right = right;
    }

    // Precision mode: a double click on the chosen button toggles it. That button
    // doesn't reach the host directly; a single click is passed on as a short tap
    // once the double-click window has passed (holding it is not forwarded).
    {
        static bool s_prev = false;
        static bool s_other = false; // the other button / a chord was involved: not a click
        static bool s_click_pending = false;
        static uint32_t s_press_ms = 0;
        static uint32_t s_click_ms = 0;
        static uint32_t s_tap_until_ms = 0;
        const uint8_t p = g_settings.precision;
        if (p == 0) {
            g_precision_on = false;
            s_click_pending = false;
            s_prev = false;
        }
        else {
            const uint16_t bit = p == 1 ? 0x0001 : 0x0002;
            const bool lh = buttonController.isLeftHeld();
            const bool rh = buttonController.isRightHeld();
            const bool held = p == 1 ? lh : rh;
            const bool other = p == 1 ? rh : lh;
            g_hid_buttons &= static_cast<uint16_t>(~bit);
            if (menu_is_open()) {
                s_click_pending = false;
                s_tap_until_ms = now;
                s_prev = held;
                s_other = true;
            }
            else {
                if (held && !s_prev) {
                    s_press_ms = now;
                    s_other = other || g_chord.chord;
                }
                if (held && (other || g_chord.chord)) {
                    s_other = true;
                }
                if (!held && s_prev && !s_other && now - s_press_ms <= PRECISION_CLICK_MAX_MS) {
                    if (s_click_pending && now - s_click_ms <= PRECISION_DOUBLE_CLICK_MS) {
                        g_precision_on = !g_precision_on;
                        s_click_pending = false;
#ifdef HOME_DISPLAY
                        const bool uk = lang() == LANG_UK;
                        HOME_DISPLAY.toast(g_precision_on ? (uk ? "Точний режим: увімк." : "Precision on") : (uk ? "Точний режим: вимк." : "Precision off"));
#endif
                    }
                    else {
                        s_click_pending = true;
                        s_click_ms = now;
                    }
                }
                if (s_click_pending && now - s_click_ms > PRECISION_DOUBLE_CLICK_MS) {
                    // Single click: forward it to the host as a short tap
                    s_click_pending = false;
                    s_tap_until_ms = now + 40;
                }
                if (static_cast<int32_t>(s_tap_until_ms - now) > 0) {
                    g_hid_buttons |= bit;
                }
                s_prev = held;
            }
        }
        const float factor = g_precision_on ? g_settings.prec_pct * 0.01f : 1.0f;
        if (factor != g_precision_factor) {
            g_precision_factor = factor;
            hidController.setOutputGain(output_gain());
        }
    }
#if HID_HOST_COMMANDS_ENABLED
    // Commands from 3DxWare
    {
        // LED report (ID 4). 3DxWare repeats it (e.g. on every application switch) and blinks the
        // LED by toggling it fast while its "Calibrate" runs. So a new state is only applied (and
        // toasted) once it has been steady for kLedSettleMs, and a burst of toggles starts the
        // device's own calibration instead.
        constexpr uint32_t kLedSettleMs = 800;
        constexpr uint32_t kLedBurstWindowMs = 2500;
        constexpr uint8_t kLedBurstFlips = 4;
        static bool s_led_req = true;
        static uint32_t s_led_req_ms = 0;
        static uint32_t s_led_burst_ms = 0;
        static uint8_t s_led_flips = 0;
        static uint32_t s_host_cal_ms = 0;
        bool leds_on = true;
        if (hidController.consumeLedCommand(leds_on)) {
            if (leds_on != s_led_req) {
                if (now - s_led_burst_ms > kLedBurstWindowMs) {
                    s_led_burst_ms = now;
                    s_led_flips = 0;
                }
                if (s_led_flips < 255) {
                    ++s_led_flips;
                }
                if (s_led_flips == kLedBurstFlips && !menu_is_open() && is_running_state(stateMachine.get_state()) &&
                    (s_host_cal_ms == 0 || now - s_host_cal_ms > 20000)) { // one calibration per click
                    s_host_cal_ms = now ? now : 1;
                    for (int i = 0; i < 12; ++i) {
                        latest_estimated_state[i] = 0.0f;
                    }
                    stateMachine.enter_CALIBRATE_COLLECT();
                }
                s_led_req = leds_on;
            }
            s_led_req_ms = now;
        }
        const bool blinking = s_led_flips >= 2 && now - s_led_burst_ms <= kLedBurstWindowMs;
        // act only on a real change: re-applying the settings re-sets the running light and
        // flashed through the screensaver
        if (s_led_req != g_host_leds_on && !blinking && now - s_led_req_ms >= kLedSettleMs) {
#ifdef HOME_DISPLAY
            const bool uk = lang() == LANG_UK;
            HOME_DISPLAY.toast(s_led_req ? (uk ? "3DxWare: LED увімк." : "3DxWare: LEDs on") : (uk ? "3DxWare: LED вимк." : "3DxWare: LEDs off"));
#endif
            g_host_leds_on = s_led_req;
            apply_settings();
        }
        uint8_t cmd_id = 0;
        uint8_t cmd_type = 0;
        uint8_t cmd_len = 0;
        uint8_t cmd_data[8] = {0};
        if (hidController.consumeHostCommand(cmd_id, cmd_type, cmd_data, cmd_len)) {
#if DEBUG_HID_COMMANDS_SERIAL
            Serial.printf("HIDSET id=%u type=%u len=%u data=", cmd_id, cmd_type, cmd_len);
            for (uint8_t i = 0; i < cmd_len; ++i) {
                Serial.printf("%02X ", cmd_data[i]);
            }
            Serial.println();
#endif
        }
#if DEBUG_HID_COMMANDS_SERIAL
        if (hidController.consumeHostGet(cmd_id, cmd_type)) {
            Serial.printf("HIDGET id=%u type=%u\n", cmd_id, cmd_type);
        }
#endif
    }
#endif

    if (menu_is_open()) {
        static float zero_state[12] = {0.0f};
        hidController.sendReport(zero_state, 0, false);
    }
    else {
        hidController.sendReport(latest_estimated_state, g_hid_buttons, false);
    }

    // Usage time: knob deflected (the deadzone output is exactly zero at rest);
    // knob use for navigating the settings menu does not count
    {
        bool moving = false;
        if (is_running_state(stateMachine.get_state()) && !menu_is_open()) {
            for (int i = 0; i < 6; ++i) {
                if (latest_estimated_state[i] != 0.0f) {
                    moving = true;
                    break;
                }
            }
        }
        usage::update(now, moving);
#ifdef HOME_DISPLAY
        // Once after power-up: remind to calibrate when there is no calibration or its
        // fit was rated poor (limits from a measured normal calibration, see calinfo::rating)
        static bool s_cal_reminder_done = false;
        if (!s_cal_reminder_done && is_running_state(stateMachine.get_state())) {
            s_cal_reminder_done = true;
            if (!stateMachine.has_calibration() || (calinfo::g_valid && calinfo::rating() == 2)) {
                HOME_DISPLAY.toast(lang() == LANG_UK ? "Відкалібруйте мишу" : "Please calibrate", 3000);
            }
        }
#endif
        // Sleep timer restarts only on physical interaction: knob or buttons
        // (physical state, so chords count too). USB host commands are ignored.
        if (moving || buttonController.isLeftHeld() || buttonController.isRightHeld()) {
            g_sleep_timer_restart_ms = now;
        }
#ifdef HOME_DISPLAY
        if (moving || menu_is_open() || buttonController.isLeftHeld() || buttonController.isRightHeld()) {
            HOME_DISPLAY.noteActivity(now); // keeps the home screen from dimming
        }
#endif
    }

    // LED controller update (screensaver: LEDs on / breathing / off, menu setting)
#ifdef HOME_DISPLAY
    ledController.set_saver_led(HOME_DISPLAY.screensaverActive() ? g_settings.saver_led : static_cast<uint8_t>(LEDController::SAVER_LED_NORMAL));
#endif
    ledController.update(latest_estimated_state[0], latest_estimated_state[1], latest_estimated_state[2], latest_estimated_state[3], latest_estimated_state[4], latest_estimated_state[5]);

#if defined(ENABLE_PERFORMANCE_PROFILING) && (PERFORMANCE_PROFILING_LEVEL >= 2)
    PerformanceProfiler::print_if_due(0, now, PERFORMANCE_PRINT_INTERVAL_MS);
#endif

    // Delay next iteration if sleeping
    if (PowerManager::sleepActive()) {
        delay(sleepController.pollIntervalMs());
    }
}

void setup1()
{
    const float initial_state[6] = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f}; // Initial pose: x, y, z, rx, ry, rz
    ekf.init(initial_state, EKF_PROCESS_NOISE_STD, EKF_SENSOR_NOISE_STD);
}

void loop1()
{
    if (CoreMailbox::core1Sleeping()) {
        delay(SLEEP_SAMPLE_INTERVAL_MS);
        return;
    }

    static uint32_t last_time_us = 0;
    static uint32_t last_raw_seq = 0;
    static bool is_first_run = true;

    // Re-initialize the EKF on request (new calibration) or if it diverged;
    // without this a broken filter state could only be cleared by a reboot.
    if (CoreMailbox::consumeFilterResetRequest() || !ekf.is_healthy()) {
        const float initial_state[6] = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
        ekf.init(initial_state, EKF_PROCESS_NOISE_STD, EKF_SENSOR_NOISE_STD);
        RestOffset::reset();
        is_first_run = true;
    }
    CoreMailbox::RawSensorData local_sample = {};

    if (!CoreMailbox::consumeRaw(last_raw_seq, local_sample)) {
        CoreMailbox::waitForWork(); // sleep until Core 0 publishes the next sample (was a busy loop)
        return;
    }

    // On first run, we don't have a previous timestamp to calculate dt,
    // but we still can add data to the EKF and establish a baseline.
    if (is_first_run) {
        // Store timestamp of first data
        last_time_us = local_sample.timestamp_us;
        is_first_run = false;

        // Update EKF with the first set of raw sensor data to establish a baseline
        float local_raw[9];
        for (int i = 0; i < 9; ++i) {
            local_raw[i] = local_sample.values[i];
        }
        ekf.update(local_raw, dipoleModel);

        float estimated_state_first[12];
        float deadzone_normalized_state_first[12];
        ekf.get_state(estimated_state_first);
        RestOffset::apply(estimated_state_first, 0.0f);
        Normalization::apply_normalization_deadzone_isolation(estimated_state_first, deadzone_normalized_state_first);
        CoreMailbox::publishFiltered(deadzone_normalized_state_first, 0.0f);
        return;
    }

    // Calculate dt based on the timestamp of the latest raw sensor data
    float dt = (local_sample.timestamp_us - last_time_us) * 1e-6f; // Convert microseconds to seconds
    last_time_us = local_sample.timestamp_us;

    // Guard against massive timing spikes or clock hiccups
    if (dt <= 0.0f || dt > 0.1f) {
        dt = 0.001f; // Fallback to a default 1ms step if timing fails
    }

    // Local copy to isolate processing memory
    PERFORMANCE_BEGIN(1, PerformanceProfiler::Section::CORE1_TOTAL);

    float local_raw[9];
    for (int i = 0; i < 9; ++i) {
        local_raw[i] = local_sample.values[i];
    }

    // Step the Kalman Filter math engine forward
    PERFORMANCE_BEGIN(1, PerformanceProfiler::Section::CORE1_PREDICT);
    ekf.predict(dt);
    PERFORMANCE_END(1, PerformanceProfiler::Section::CORE1_PREDICT);

    PERFORMANCE_BEGIN(1, PerformanceProfiler::Section::CORE1_UPDATE);
    ekf.update(local_raw, dipoleModel);
    PERFORMANCE_END(1, PerformanceProfiler::Section::CORE1_UPDATE);

    // Extract the filtered pose from the EKF state vector
    float estimated_state[12];
    ekf.get_state(estimated_state);

    for (int i = 0; i < 6; ++i) {
        g_dbg_raw_pose[i] = estimated_state[i]; // also used by the Diagnostics > Center window
    }

    // Remove the residual rest pose (calibration fit error, temperature drift)
    RestOffset::apply(estimated_state, dt);

#if DEBUG_POSE_SERIAL
    for (int i = 0; i < 6; ++i) {
        g_dbg_corrected_pose[i] = estimated_state[i];
    }
#endif

    // Apply normalization, deadzone, and curved isolation
    // This
    // - normalizes trans and rot to [-1, 1] and applies same factor to velocities
    // - applies deadzone to trans vector magnitude and rot vector magnitude
    // - applies curved isolation over all 6 DoF combined (power law + renormalization) and applies same factor to velocities
    float deadzone_normalized_state[12];
    PERFORMANCE_BEGIN(1, PerformanceProfiler::Section::CORE1_NORMALIZATION);
    Normalization::apply_normalization_deadzone_isolation(estimated_state, deadzone_normalized_state);
    PERFORMANCE_END(1, PerformanceProfiler::Section::CORE1_NORMALIZATION);

    CoreMailbox::publishFiltered(deadzone_normalized_state, dt);

    PERFORMANCE_END(1, PerformanceProfiler::Section::CORE1_TOTAL);

#if defined(ENABLE_PERFORMANCE_PROFILING) && (PERFORMANCE_PROFILING_LEVEL >= 2)
    PerformanceProfiler::print_if_due(1, millis(), PERFORMANCE_PRINT_INTERVAL_MS);
#endif
}