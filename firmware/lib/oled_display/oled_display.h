#pragma once

#include <Arduino.h>

class U8G2;

// Small status display: 128x64 I2C OLED (SSD1306 or SH1106) on its own
// I2C0 bus, separate from the hall sensor bus. Redraws only when the shown
// content changes, so the I2C transfer never runs in the steady state.
// All text is UTF-8 (Latin + Cyrillic fonts).
class OledDisplay {
public:
    enum class Status : uint8_t {
        STARTING,
        RUNNING,
        CALIBRATING,
        SENSOR_ERROR,
        SLEEP,
    };

    enum Language : uint8_t {
        LANG_UK = 0,
        LANG_EN = 1,
    };

    void begin();
    // Cheap to call every loop; only talks to the display on changes.
    void update(Status status, uint8_t mode, float gain);
    // Live axis bars on the status screen: tx, ty, tz, rx, ry, rz in -1..1
    // (same signs as the HID report). Only changed bar rows are re-sent.
    void setAxes(const float axes[6]);
    bool present() const { return m_present; }
    uint8_t address() const { return m_address; }
    // Before begin(): sets the initial value; after: applies immediately.
    void setContrast(uint8_t contrast);
    void setLanguage(uint8_t language);
    // Precision mode indicator on the home screen: the speed % is shown inverted and
    // multiplied by `factor`
    void setPrecision(bool on, float factor);
    // Sensors are being restarted quietly: small blinking dot in the top right corner
    void setRecovering(bool on);
    // Home screen layout: speed column on the left plus axis bars / 3D cube / joystick view,
    // or a minimal screen with just the speed
    enum Layout : uint8_t {
        LAYOUT_BARS,
        LAYOUT_CUBE,
        LAYOUT_JOYSTICK,
        LAYOUT_MINIMAL,
        LAYOUT_GRAPH,     // scrolling history of push / tilt strength
        LAYOUT_HORIZON,   // attitude indicator
        LAYOUT_RADAR,     // push dot, tilt cross, twist needle
        LAYOUT_GAUGES,    // two dial gauges: push / tilt strength
        LAYOUT_EQUALIZER, // six vertical bars with peak hold
        LAYOUT_COUNT,
    };
    void setLayout(uint8_t layout);
    // Moving animation on the home screen after `timeout_ms` without input (0 = off:
    // the screen only dims after OLED_DIM_AFTER_MS)
    void setScreensaver(uint32_t timeout_ms);
    // Time left until the device goes to sleep (0xFFFFFFFF = not counting down). The stars
    // screensaver accelerates to light speed during the last SAVER_HYPER_MS.
    void setSleepIn(uint32_t ms_left);
    enum SaverTheme : uint8_t { SAVER_CUBE, SAVER_STARS, SAVER_RAIN, SAVER_LIFE, SAVER_LISSAJOUS, SAVER_TEXT, SAVER_MATRIX, SAVER_SNOW, SAVER_EYES, SAVER_TESSERACT, SAVER_THEME_COUNT };
    void setScreensaverTheme(uint8_t theme);
    // Screensaver preview from the menu: full screen, normal brightness, until endSaverPreview()
    void startSaverPreview(uint8_t theme);
    void saverPreviewFrame(uint32_t now); // call every loop while previewing
    void endSaverPreview();
    // Home view preview from the menu: the normal home screen with live axes in `layout`
    // (update() draws it); the next menu draw takes the screen back
    void startHomePreview(uint8_t layout);
    void endHomePreview();
    // Short message box over the home screen (ignored while a menu screen is shown)
    void toast(const char* text, uint32_t duration_ms = 1500);

    // Settings menu / message screens. While one is shown, update() leaves the
    // screen alone (except for turning it off in SLEEP) until release() is called.
    // helps: optional one-line help per item; shown as a scrolling line in the header
    // after the cursor rested on the item for a moment (the header also shows "n/count").
    // flags: optional per-item MENU_ROW_* bits (grayed out, divider line above the row)
    // MENU_ROW_SUBMENU: the row opens a submenu / screen (the round display draws an arrow
    // instead of the ">" value; the OLED keeps showing the value)
    enum : uint8_t { MENU_ROW_DISABLED = 1, MENU_ROW_DIVIDER = 2, MENU_ROW_SUBMENU = 4, MENU_ROW_CHECKED = 8 };
    void drawMenu(const char* title, const char* const* labels, const char* const* values, uint8_t count, uint8_t cursor, const char* const* helps = nullptr, const uint8_t* flags = nullptr);
    // Text editor: `chars` are UTF-8 characters (len of them), cursor 0..len (len = append slot)
    void drawTextEditor(const char* title, const char* const* chars, uint8_t len, uint8_t max_len, uint8_t cursor, const char* hint);
    // Text shown by the "Text" screensaver theme (UTF-8, Latin + Cyrillic)
    void setScreensaverText(const char* text);
    // Value editor: item name on top, the value large in the middle, a hint below.
    // speed_mode 1..SENSITIVITY_MODE_COUNT also shows the speed step bars (0 = none), which animate on change.
    // The value itself is drawn directly (no animation).
    // index / count: position of the value; the arrows hide at the first / last value and a
    // thin line under the header shows how far through the range it is
    void drawEditor(const char* label, const char* value, const char* hint, uint8_t speed_mode = 0, uint8_t index = 0, uint8_t count = 0);
    // Read-only list (label left, value right) starting at line `first`, with a scroll bar.
    // small_values: values in a narrow ASCII font (diagnostics with several numbers per line)
    // highlight: index of a row drawn as selected (inverted stripe), -1 = none
    void drawInfo(const char* title, const char* const* labels, const char* const* values, uint8_t count, uint8_t first, bool small_values = false, int8_t highlight = -1);
    // Diagnostics "Center": real rest center (+) and live position (dot) relative to the calibrated
    // center (crosshair), top view x/y plot + z bar, values in um; unit = "мкм" / "um"
    void drawCenter(const char* title, const float rest_um[3], const float live_um[3], const char* unit);
    // Knob / buttons touched: keeps the home screen from dimming (burn-in protection)
    void noteActivity(uint32_t now) { m_activity_ms = now; }
    void drawMessage(const char* line1, const char* line2);
    // Full-screen custom drawing (games): takes the screen like a menu screen and
    // returns the U8g2 object (draw + sendBuffer yourself). nullptr without a display.
    U8G2* beginCustom();
    void release();

    // Interactive calibration screen: stage 0 = hands off / settle, 1 = collecting
    // samples, 2 = computing; percent = progress of the current stage. Redraws only
    // when stage, percent (5 % steps) or the cancel hint change.
    void drawCalibration(uint8_t stage, uint8_t percent, bool cancel_hint);

    enum class CalResult : uint8_t {
        SUCCESS,
        SUCCESS_NOT_SAVED,
        FAILED_KEPT_PREVIOUS,
        FAILED_NO_CALIBRATION,
        TIMEOUT,
    };
    // Result screen, shown for a few seconds, then the status screen returns.
    void showCalibrationResult(CalResult result);

    // Power-up animation (rotating wireframe cube + title), about 3 s, then the
    // status screen fades in. Runs from update(); call once after begin().
    void startBootAnimation();
    bool bootAnimationActive() const { return m_anim_active; }
    // True while the switch-off animation before sleep is still running.
    bool sleepAnimationActive() const { return m_crt_active; }
    bool screensaverActive() const { return m_saver_active || m_preview_active; }
    bool wakeAnimationActive() const { return m_crt_on_active; }

private:
    void draw(Status status, uint8_t mode, float gain, bool send = true);
    void drawBootFrame(uint32_t t_ms);
    void drawAxisRow(uint8_t axis);
    bool updateAxisRows(uint32_t now);
    void drawSpeedBars(uint8_t mode, uint32_t now);
    bool updateModeAnim(uint8_t mode, uint32_t now);
    // Menu / editor animations, advanced from update() while the overlay is shown
    void tickOverlay(uint32_t now);
    void renderMenuFrame(uint32_t now);
    void renderEditor(uint32_t now);
    void composeSlide(int offset); // m_crt_snapshot (sheet) over m_slide_bg, sheet top at `offset`

    enum OverlayKind : uint8_t { OVERLAY_NONE, OVERLAY_LIST, OVERLAY_EDITOR, OVERLAY_INFO, OVERLAY_OTHER, OVERLAY_GAME, OVERLAY_TEXT };
    uint8_t m_overlay_kind = OVERLAY_NONE;
    // Burn-in protection: home screen offset (cycles every OLED_BURNIN_SHIFT_MS) and dimming
    // Home screen views
    void drawHome(uint8_t mode, float gain);
    void drawRightView();
    bool updateRightView(uint32_t now);
    bool rightViewAnimating() const; // graph / peaks still moving with the knob at rest
    static constexpr int kHistoryLen = 88;
    uint8_t m_hist_t[kHistoryLen] = {0}; // push strength history (0..255)
    uint8_t m_hist_r[kHistoryLen] = {0}; // tilt strength history
    uint8_t m_hist_pos = 0;
    float m_peaks[6] = {0};
    void drawToast();
    void drawSaverFrame(uint32_t now);
    uint8_t m_layout = LAYOUT_BARS;
    float m_axes_f[6] = {0};       // latest axes (-1..1)
    float m_view_drawn[6] = {0};   // axes of the last rendered cube / joystick frame
    int8_t m_view_page = -1;       // page being streamed (-1 = idle)
    uint32_t m_view_frame_ms = 0;
    uint32_t m_view_page_ms = 0;
    uint32_t m_saver_timeout_ms = 60000; // 0 = off
    uint8_t m_saver_theme = SAVER_CUBE;
    bool m_preview_active = false;
    bool m_home_preview = false;
    uint8_t m_home_preview_saved_layout = LAYOUT_BARS;
    uint8_t m_preview_saved_theme = SAVER_CUBE; // the selected theme, restored after the preview
    char m_saver_text[33] = "MK2";
    bool m_saver_init = false; // theme state needs (re)initializing
    uint16_t m_saver_frames = 0;
    bool m_saver_active = false;
    uint32_t m_saver_frame_ms = 0;
    float m_saver_x = 64, m_saver_y = 32, m_saver_vx = 0.55f, m_saver_vy = 0.35f;
    bool m_toast_pending = false;
    bool m_toast_active = false;
    uint32_t m_toast_ms = 0;
    uint32_t m_toast_until_ms = 0;
    char m_toast_text[48] = {0};
    bool m_recovering = false;
    bool recoveryDotVisible(uint32_t now) const;
    void drawRecoveryDot(bool visible);
    void tickRecoveryDot(uint32_t now);
    bool m_precision = false;
    float m_precision_factor = 1.0f;
    int8_t m_sx = 0;
    int8_t m_sy = 0;
    uint8_t m_shift_index = 0;
    uint32_t m_shift_ms = 0;
    bool m_dimmed = false;
    uint32_t m_activity_ms = 0;
    uint32_t m_overlay_frame_ms = 0;
    // Settings sheet slides up from the bottom on open and back down on close
    bool m_slide_in_active = false;
    bool m_slide_out_pending = false;
    bool m_slide_out_active = false;
    uint32_t m_slide_start_ms = 0;
    uint32_t m_slide_frame_ms = 0;
    uint8_t m_slide_bg[128 * 64 / 8] = {0}; // screen under the sheet

    int8_t m_axis_px[6] = {0};       // wanted bar length (pixels, signed)
    int8_t m_axis_drawn[6] = {0};    // bar length currently on the screen
    uint8_t m_axis_next = 0;         // round-robin row to check next
    uint32_t m_axis_last_ms = 0;
    // Speed step bars animate from the previous mode to the new one
    bool m_bar_anim_active = false;
    uint8_t m_bar_from = 0;
    uint32_t m_bar_anim_start_ms = 0;
    uint32_t m_bar_last_frame_ms = 0;

    uint32_t m_overlay_until_ms = 0; // timed overlay (calibration result); 0 = none
    int16_t m_cal_stage = -1;        // last drawn calibration screen state
    int16_t m_cal_percent = -1;
    bool m_cal_cancel = false;

    bool m_anim_active = false;
    uint32_t m_anim_start_ms = 0;
    uint32_t m_anim_last_frame_ms = 0;
    bool m_fade_in_active = false;
    uint32_t m_fade_in_start_ms = 0;

    // SLEEP: CRT "switch off" animation (image collapses to a line, then a dot), then power save
    void drawCrtOffFrame(uint32_t t_ms);
    bool m_crt_active = false;
    bool m_crt_on_active = false; // wake: the switch-off animation played in reverse
    uint32_t m_crt_start_ms = 0;
    uint32_t m_crt_last_frame_ms = 0;
    uint8_t m_crt_snapshot[128 * 64 / 8] = {0}; // screen content when the animation started

    bool m_present = false;
    bool m_drawn = false;
    bool m_power_save = false;
    bool m_overlay = false;
    uint8_t m_contrast = 128;
    uint8_t m_language = LANG_UK;
    uint8_t m_address = 0;
    Status m_status = Status::STARTING;
    uint8_t m_mode = 0;
};
