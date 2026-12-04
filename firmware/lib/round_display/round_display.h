#pragma once

#include <Arduino.h>

#include "oled_display.h" // shared Status / CalResult / Layout / SaverTheme enums

class U8G2;

// Waveshare 1.28" round 240x240 color LCD (GC9A01) on SPI1 (pins in config.h).
// Same public API as OledDisplay, so main.cpp drives either one through HOME_DISPLAY.
// Everything is laid out for the circle: arc gauges, rings, wheel-style lists, centered
// text, round badges – no rectangular panels.
//
// Rendering never blocks the main loop for long: a frame is drawn in 6 horizontal bands
// of 240x40 pixels (two band buffers). Each update() call renders at most one band while
// the previous one is streamed to the panel by DMA. Frames are only drawn when something
// changes or animates, at most ROUND_LCD_MAX_FPS per second. Drawing helpers: round_gfx.h,
// home views: round_home.*, screensavers: round_saver.*.
class RoundDisplay {
public:
    using Status = OledDisplay::Status;
    using CalResult = OledDisplay::CalResult;
    enum Language : uint8_t { LANG_UK = 0, LANG_EN = 1 };
    enum : uint8_t { MENU_ROW_DISABLED = OledDisplay::MENU_ROW_DISABLED, MENU_ROW_DIVIDER = OledDisplay::MENU_ROW_DIVIDER, MENU_ROW_SUBMENU = OledDisplay::MENU_ROW_SUBMENU, MENU_ROW_CHECKED = OledDisplay::MENU_ROW_CHECKED };

    void begin();
    void update(Status status, uint8_t mode, float gain); // every loop
    void setAxes(const float axes[6]);
    bool present() const { return m_present; }
    uint8_t address() const { return 0; }
    void setContrast(uint8_t level); // backlight 1..255
    void setLanguage(uint8_t language);
    void setPrecision(bool on, float factor);
    void setRecovering(bool on) { m_recovering = on; }
    void setLayout(uint8_t layout);
    void setScreensaver(uint32_t timeout_ms) { m_saver_timeout_ms = timeout_ms; }
    void setScreensaverTheme(uint8_t theme);
    void setScreensaverText(const char* text);
    void startSaverPreview(uint8_t theme);
    void saverPreviewFrame(uint32_t) {} // frames come from update()
    void endSaverPreview();
    void startHomePreview(uint8_t layout);
    void endHomePreview();
    void toast(const char* text, uint32_t duration_ms = 1500);
    void noteActivity(uint32_t now) { m_activity_ms = now; }

    void drawMenu(const char* title, const char* const* labels, const char* const* values, uint8_t count, uint8_t cursor, const char* const* helps = nullptr, const uint8_t* flags = nullptr);
    void drawTextEditor(const char* title, const char* const* chars, uint8_t len, uint8_t max_len, uint8_t cursor, const char* hint);
    void drawEditor(const char* label, const char* value, const char* hint, uint8_t speed_mode = 0, uint8_t index = 0, uint8_t count = 0);
    void drawInfo(const char* title, const char* const* labels, const char* const* values, uint8_t count, uint8_t first, bool small_values = false, int8_t highlight = -1);
    void drawCenter(const char* title, const float rest_um[3], const float live_um[3], const char* unit);
    // Shown immediately (the caller usually blocks or reboots right after)
    void drawMessage(const char* line1, const char* line2);
    // Hidden game: a 128x64 U8g2 buffer that is scaled into the circle
    U8G2* beginCustom();
    void release();

    void drawCalibration(uint8_t stage, uint8_t percent, bool cancel_hint);
    void showCalibrationResult(CalResult result);

    void startBootAnimation();
    // Sleep / wake effect: 0 = iris, 1 = CRT TV (picture collapses to a line, then a dot)
    void setPowerAnimation(uint8_t mode) { m_power_anim = mode; }
    // Look of the home screen and menus: theme 0 = dark, 1 = light; wallpaper 0 = none,
    // 1..10 = abstract backgrounds (rgfx::kWallpaperCount). Screensavers / game stay dark.
    void setStyle(uint8_t theme, uint8_t wallpaper);
    // Time left until the device goes to sleep (0xFFFFFFFF = not counting down): the stars
    // screensaver accelerates to light speed during the last SAVER_HYPER_MS
    void setSleepIn(uint32_t ms_left)
    {
        m_sleep_counting = ms_left != 0xFFFFFFFFu;
        m_sleep_at_ms = millis() + (m_sleep_counting ? ms_left : 0);
    }
    bool bootAnimationActive() const { return m_boot_active; }
    bool sleepAnimationActive() const { return m_sleep_closing; }
    bool wakeAnimationActive() const { return m_wake_opening; }
    bool screensaverActive() const { return m_saver_active || m_view == VIEW_SAVER_PREVIEW; }
    // "#LCD fps=... render_avg=..." line for the #STATE serial command
    void stats(char* out, size_t size) const;
    // #LCDPROF: render time per band of every home view and screensaver (blocks ~1 s)
    void profile();
    // #LCDBENCH: redraw continuously for `ms` (home axes wobble) to measure the frame rate
    void bench(uint32_t ms);

private:
    enum View : uint8_t {
        VIEW_HOME,
        VIEW_LIST,
        VIEW_EDITOR,
        VIEW_TEXT,
        VIEW_INFO,
        VIEW_CENTER,
        VIEW_MESSAGE,
        VIEW_CAL,
        VIEW_CAL_RESULT,
        VIEW_GAME,
        VIEW_SAVER_PREVIEW,
    };
    enum Trans : uint8_t { TRANS_NONE, TRANS_OPEN, TRANS_CLOSE };

    bool isMenuView(uint8_t v) const;
    static bool isSweepView(uint8_t v);
    void noteScreen(View v, const char* title);
    void composeSweep(int band, int buf);
    void captureCrt(uint32_t now);
    void composeCrt(int band, int buf);
    void arrowTargets(uint8_t view, float out[2]) const;
    void enterOverlay(View v);
    void startFrame(uint32_t now);
    void flushNow();
    void pump();
    void renderBand(int band, int buf);
    void renderView(uint8_t view);
    void renderBase();
    void renderHome();
    void renderToast();
    bool toastLevel(uint32_t now, float& level) const;
    bool toastMoving(uint32_t now) const;
    void renderList();
    void renderEditor();
    void renderText();
    void renderInfo();
    void renderCenter();
    void renderMessage();
    void renderCal();
    void renderCalResult();
    void renderGame();
    void renderBoot();
    bool homeChanged(uint32_t now);
    bool needsFrame(uint32_t now);
    void tickBacklight(uint32_t now);
    void fadeBacklight(float to, uint32_t duration_ms, uint32_t now);
    float targetBrightness() const;

    bool m_present = false;
    bool m_dirty = true;

    // Frame pipeline
    int8_t m_next_band = -1; // -1 = no frame in progress
    int8_t m_ready_band = -1;
    uint32_t m_frame_ms = 0;
    uint32_t m_fnow = 0;        // time the current frame was started (all bands use it)
    uint8_t m_fview = VIEW_HOME; // view of the current frame
    float m_fclip = 1000.0f;     // iris radius of the current frame (>= 200 = none)
    uint8_t m_ftrans = TRANS_NONE;
    float m_ftrans_r = 0.0f;
    float m_flist_pos = 0.0f;
    bool m_fsaver = false;
    bool m_fhome_anim = false;
    uint32_t m_fstatic_sig = 0; // home view's static layer for this frame (0 = draw everything)

    // State from main
    Status m_status = Status::STARTING;
    uint8_t m_mode = 0;
    uint8_t m_prev_mode = 0;
    uint32_t m_mode_ms = 0;
    float m_gain = 1.0f;
    float m_axes[6] = {0};
    bool m_precision = false;
    float m_precision_factor = 1.0f;
    bool m_recovering = false;
    uint8_t m_language = LANG_UK;
    uint32_t m_activity_ms = 0;
    uint8_t m_layout = 0;
    uint8_t m_saved_layout = 0;
    bool m_home_preview = false;

    // Overlay / view
    bool m_overlay = false;
    uint8_t m_view = VIEW_HOME;
    uint8_t m_trans = TRANS_NONE;
    uint8_t m_trans_view = VIEW_HOME; // menu view shown during the open / close iris
    uint32_t m_trans_ms = 0;
    uint32_t m_overlay_until_ms = 0;
    uint32_t m_cal_seen_ms = 0;

    // Home change detection
    float m_drawn_axes[6] = {0};
    uint32_t m_home_sig = 0;

    // Toast
    char m_toast_text[48] = {0};
    uint32_t m_toast_until_ms = 0;
    uint32_t m_toast_start_ms = 0;
    float m_ftoast = 0.0f;    // frame: toast slide position (1 = at rest, 0 = below the screen)
    bool m_ftoast_on = false; // frame: a toast is on screen
    bool m_toast_shown = false;

    // Screensaver
    uint32_t m_saver_timeout_ms = 60000;
    uint8_t m_saver_theme = 0;
    uint8_t m_saved_theme = 0;
    bool m_saver_active = false;
    char m_saver_text[33] = "MK2";

    // Backlight (0..255, gamma in the PWM)
    float m_brightness = 200.0f;
    float m_bl_from = 0, m_bl_to = 0, m_bl_now = 0;
    uint32_t m_bl_start_ms = 0, m_bl_dur_ms = 0;
    float m_bl_target = -1.0f;

    // Power / animations
    bool m_sleeping = false;
    bool m_sleep_closing = false;
    uint8_t m_power_anim = 0; // 0 = iris, 1 = CRT TV
    uint8_t m_theme = 0xFF, m_wallpaper = 0xFF; // setStyle()
    uint32_t m_sleep_at_ms = 0;     // setSleepIn()
    bool m_sleep_counting = false;
    bool m_crt = false;       // the running sleep / wake animation is the CRT one (picture in g_static)
    float m_fcrt = -1.0f;     // CRT progress of the current frame: 0 = full picture .. 1 = off (< 0 = none)
    bool m_wake_opening = false;
    uint32_t m_iris_ms = 0;
    bool m_boot_active = false;
    uint32_t m_boot_ms = 0;
    uint32_t m_game_crc = 0;
    uint32_t m_bench_until_ms = 0;

    // Horizontal slide between menu screens (new screen from the right = deeper, from the
    // left = back). The old screen is the last full menu frame, kept in g_static.
    uint32_t m_stack[8] = {0}; // visited screens (key = view + title), for the direction
    uint8_t m_stack_n = 0;
    bool m_sweep = false;
    int8_t m_sweep_dir = 1;
    uint32_t m_sweep_ms = 0;
    uint8_t m_capture_mask = 0; // bands of the current screen copied to g_static
    float m_fsweep = -1.0f;     // sweep progress of the current frame (< 0 = none)

    // Editor twist arrows (0 = counterclockwise / left, 1 = clockwise / right): brightness
    // 0 (faded, first / last value) .. 1, eased toward the target once per frame
    float m_arrow[2] = {1.0f, 1.0f};
    uint8_t m_arrow_view = 0xFF; // view the levels belong to (another view = snap, no fade)
    uint32_t m_arrow_ms = 0;

    // List check mark drawn along its path: the checked row draws in, the row that lost the
    // mark erases backwards (0..1, advanced once per frame; another screen = snap)
    int8_t m_chk_row = -1, m_chk_old = -1;
    float m_chk_t = 1.0f, m_chk_old_t = 0.0f;
    uint32_t m_chk_sig = 0;
    uint32_t m_cal_result_ms = 0; // showCalibrationResult(): the mark draws along its path from here
    float checkLevel(int row, bool checked) const;
    float m_arc_t = 0.0f; // editor range arc position 0..1 as drawn (eases toward the value)
};
