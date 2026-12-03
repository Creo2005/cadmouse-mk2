#include "oled_display.h"

#include "config.h"

#include <U8g2lib.h>
#include <Wire.h>

namespace {
    // The OLED has its own I2C bus on D6/D7 (GPIO0/GPIO1 = I2C0). The Arduino object for
    // I2C0 differs per board: XIAO RP2350 Wire = i2c0 (sensors on Wire1 = i2c1), XIAO RP2040
    // Wire = i2c1 (the sensors' bus!) and Wire1 = i2c0. U8g2's stock HW_I2C driver is
    // hard-wired to Wire, which on the RP2040 re-routed the sensor bus to the OLED pins.
#ifdef BOARD_RP2040
    TwoWire& g_oled_wire = Wire1;
#else
    TwoWire& g_oled_wire = Wire;
#endif

    // U8x8 byte callback like u8x8_byte_arduino_hw_i2c, but on g_oled_wire.
    // The bus itself is started in OledDisplay::begin().
    uint8_t oled_byte_i2c(u8x8_t* u8x8, uint8_t msg, uint8_t arg_int, void* arg_ptr)
    {
        switch (msg) {
            case U8X8_MSG_BYTE_SEND: g_oled_wire.write(static_cast<const uint8_t*>(arg_ptr), arg_int); break;
            case U8X8_MSG_BYTE_INIT:
            case U8X8_MSG_BYTE_SET_DC: break;
            case U8X8_MSG_BYTE_START_TRANSFER:
                if (u8x8->bus_clock == 0) {
                    u8x8->bus_clock = OLED_I2C_CLOCK;
                }
                g_oled_wire.setClock(u8x8->bus_clock);
                g_oled_wire.beginTransmission(u8x8_GetI2CAddress(u8x8) >> 1);
                break;
            case U8X8_MSG_BYTE_END_TRANSFER: g_oled_wire.endTransmission(); break;
            default: return 0;
        }
        return 1;
    }

    class OledU8G2 : public U8G2 {
    public:
        OledU8G2()
        {
#if OLED_CONTROLLER == 2
            u8g2_Setup_sh1106_i2c_128x64_noname_f(&u8g2, U8G2_R0, oled_byte_i2c, u8x8_gpio_and_delay_arduino);
#else
            u8g2_Setup_ssd1306_i2c_128x64_noname_f(&u8g2, U8G2_R0, oled_byte_i2c, u8x8_gpio_and_delay_arduino);
#endif
        }
    };
    OledU8G2 g_u8g2;

    // Fonts with Latin + Cyrillic (incl. Ukrainian і ї є)
    const uint8_t* const kFontSmall = u8g2_font_6x12_t_cyrillic;  // lists, headers
    const uint8_t* const kFontMedium = u8g2_font_7x13_t_cyrillic; // status / messages
    const uint8_t* const kFontLarge = u8g2_font_10x20_t_cyrillic; // edited value

    bool probe(uint8_t address)
    {
        g_oled_wire.beginTransmission(address);
        return g_oled_wire.endTransmission() == 0;
    }

    const char* status_text(OledDisplay::Status status, uint8_t lang)
    {
        const bool uk = lang == OledDisplay::LANG_UK;
        switch (status) {
            case OledDisplay::Status::STARTING: return uk ? "Запуск..." : "Starting...";
            case OledDisplay::Status::CALIBRATING: return uk ? "Калібрування..." : "Calibrating...";
            case OledDisplay::Status::SENSOR_ERROR: return uk ? "Помилка сенсора" : "Sensor error";
            default: return "";
        }
    }

    void draw_centered(const char* text, int baseline)
    {
        g_u8g2.drawUTF8((128 - g_u8g2.getUTF8Width(text)) / 2, baseline, text);
    }

    // ---- Boot animation timeline (ms) ----
    // Two-color modules have a yellow band in rows 0..15; there the animation stays
    // in the lower (white/blue) area, rows 16..63. Single-color: full screen.
#if OLED_TWO_COLOR
    constexpr int kAnimTop = 16;
    constexpr int kTextDy = 0;  // text block layout below is for rows 16..63
#else
    constexpr int kAnimTop = 0;
    constexpr int kTextDy = -8; // text block re-centered on the full screen
#endif
    constexpr int kAnimBottom = 63;
    constexpr float kCubeExtent = 2.06f; // max projected corner offset per unit of cube size
    constexpr uint32_t kAnimFrameMs = 33;      // ~30 fps (one frame = ~25 ms of I2C at 400 kHz, ~10 ms at 1 MHz)
    constexpr uint32_t kZoomEnd = 700;         // cube grows in the center
    constexpr uint32_t kMoveStart = 1300;      // cube moves to the left...
    constexpr uint32_t kMoveEnd = 2000;        // ...and shrinks
    constexpr uint32_t kTitleStart = 1700;     // title wipes in
    constexpr uint32_t kTitleEnd = 2300;
    constexpr uint32_t kLineStart = 2000;      // underline sweeps
    constexpr uint32_t kLineEnd = 2600;
    constexpr uint32_t kSubStart = 2300;       // subtitle types in
    constexpr uint32_t kSubEnd = 2800;
    constexpr uint32_t kFadeOutStart = 3300;   // whole screen fades out
    constexpr uint32_t kAnimTotalMs = 3600;
    constexpr uint32_t kFadeInMs = 400;        // status screen fades in afterwards
    // CRT switch-off before sleep: vertical collapse -> line shrinks -> dot fades
    // Same duration as the LED fade, so both run in parallel; phases keep their proportions
    constexpr uint32_t kCrtTotalMs = POWER_TRANSITION_MS;
    constexpr uint32_t kCrtCollapseMs = kCrtTotalMs * 22 / 90;
    constexpr uint32_t kCrtLineMs = kCrtTotalMs * 48 / 90;
    constexpr uint32_t kCrtDotMs = kCrtTotalMs * 52 / 90;

    float progress(uint32_t t, uint32_t a, uint32_t b)
    {
        if (t <= a) {
            return 0.0f;
        }
        if (t >= b) {
            return 1.0f;
        }
        return static_cast<float>(t - a) / static_cast<float>(b - a);
    }

    float clamp_f(float v, float lo, float hi)
    {
        return v < lo ? lo : (v > hi ? hi : v);
    }

    float ease_out_cubic(float p)
    {
        const float q = 1.0f - p;
        return 1.0f - q * q * q;
    }

    float ease_in_out(float p)
    {
        return p < 0.5f ? 4.0f * p * p * p : 1.0f - powf(-2.0f * p + 2.0f, 3.0f) * 0.5f;
    }

    // Projects the 8 corners of a cube (half size `size`) rotated by (a, b)
    void project_cube(float cx, float cy, float size, float a, float b, int16_t out_x[8], int16_t out_y[8])
    {
        const float ca = cosf(a), sa = sinf(a), cb = cosf(b), sb = sinf(b);
        constexpr float d = 3.2f; // camera distance (in cube units)
        for (uint8_t i = 0; i < 8; ++i) {
            const float x = (i & 1) ? 1.0f : -1.0f;
            const float y = (i & 2) ? 1.0f : -1.0f;
            const float z = (i & 4) ? 1.0f : -1.0f;
            // rotate around Y, then around X
            const float x1 = x * ca + z * sa;
            const float z1 = -x * sa + z * ca;
            const float y2 = y * cb - z1 * sb;
            const float z2 = y * sb + z1 * cb;
            const float k = d / (z2 + d);
            out_x[i] = static_cast<int16_t>(lroundf(cx + x1 * size * k));
            out_y[i] = static_cast<int16_t>(lroundf(cy + y2 * size * k));
        }
    }

    void draw_cube_edges(const int16_t x[8], const int16_t y[8])
    {
        for (uint8_t i = 0; i < 8; ++i) {
            for (uint8_t bit = 1; bit < 8; bit <<= 1) {
                const uint8_t j = i | bit;
                if (j != i) {
                    g_u8g2.drawLine(x[i], y[i], x[j], y[j]);
                }
            }
        }
    }
} // namespace

namespace {
    // ---- Morph: scanline-run interpolation between two images of a screen region ----
    // Every row of the old and the new image is split into runs of lit pixels; runs are
    // paired up (splitting / merging when the counts differ) and their ends interpolated,
    // so one shape flows into the other.
    constexpr int kMorphMaxH = 48;
    constexpr int kMorphMaxRuns = 24;
    struct MorphRuns {
        uint8_t n[kMorphMaxH];
        uint8_t r[kMorphMaxH][kMorphMaxRuns][2]; // first / last x, relative to the region
    };
    struct Morph {
        int x = 0, y = 0, w = 0, h = 0;
        MorphRuns from;
        MorphRuns to;
    };
    Morph g_morph;

    inline bool buf_px(const uint8_t* buf, int x, int y)
    {
        return (buf[(y >> 3) * 128 + x] >> (y & 7)) & 1;
    }

    void morph_capture(MorphRuns& out)
    {
        const uint8_t* buf = g_u8g2.getBufferPtr();
        for (int row = 0; row < g_morph.h; ++row) {
            uint8_t n = 0;
            int x = 0;
            while (x < g_morph.w) {
                if (!buf_px(buf, g_morph.x + x, g_morph.y + row)) {
                    ++x;
                    continue;
                }
                const int s = x;
                while (x < g_morph.w && buf_px(buf, g_morph.x + x, g_morph.y + row)) {
                    ++x;
                }
                if (n < kMorphMaxRuns) {
                    out.r[row][n][0] = static_cast<uint8_t>(s);
                    out.r[row][n][1] = static_cast<uint8_t>(x - 1);
                    ++n;
                }
                else {
                    out.r[row][n - 1][1] = static_cast<uint8_t>(x - 1); // too many: merge into the last
                }
            }
            out.n[row] = n;
        }
    }

    // Region + "from" image = what the buffer holds now
    void morph_begin(int x, int y, int w, int h)
    {
        g_morph.x = x;
        g_morph.y = y;
        g_morph.w = w;
        g_morph.h = h > kMorphMaxH ? kMorphMaxH : h;
        morph_capture(g_morph.from);
    }

    void morph_capture_target()
    {
        morph_capture(g_morph.to);
    }

    // Clears the region and draws the in-between shape (p: 0 = old, 1 = new)
    void morph_draw(float p)
    {
        g_u8g2.setDrawColor(0);
        g_u8g2.drawBox(g_morph.x, g_morph.y, g_morph.w, g_morph.h);
        g_u8g2.setDrawColor(1);
        for (int row = 0; row < g_morph.h; ++row) {
            const int no = g_morph.from.n[row];
            const int nn = g_morph.to.n[row];
            const int m = no > nn ? no : nn;
            for (int k = 0; k < m; ++k) {
                float fs = 0, fe = 0, ts = 0, te = 0;
                if (no) {
                    const int i = k * no / m;
                    fs = g_morph.from.r[row][i][0];
                    fe = g_morph.from.r[row][i][1];
                }
                if (nn) {
                    const int i = k * nn / m;
                    ts = g_morph.to.r[row][i][0];
                    te = g_morph.to.r[row][i][1];
                }
                if (!no) { // appears: grows from its own center
                    fs = (ts + te) * 0.5f + 0.5f;
                    fe = fs - 1.0f;
                }
                if (!nn) { // disappears: shrinks into its center
                    ts = (fs + fe) * 0.5f + 0.5f;
                    te = ts - 1.0f;
                }
                const int s = static_cast<int>(lroundf(fs + (ts - fs) * p));
                const int e = static_cast<int>(lroundf(fe + (te - fe) * p));
                if (e >= s) {
                    g_u8g2.drawHLine(g_morph.x + s, g_morph.y + row, e - s + 1);
                }
            }
        }
    }

    // ---- Speed step bars: bar i filled when i < mode; changed bars fill / empty in turn ----
    constexpr uint32_t kStepBarMs = 136; // one bar filling / emptying
    constexpr uint32_t kStepStaggerMs = 77;

    uint32_t step_bars_duration(uint8_t from, uint8_t to)
    {
        const uint8_t changed = from > to ? from - to : to - from;
        return changed ? (changed - 1) * kStepStaggerMs + kStepBarMs : 0;
    }

    void draw_step_bars(int x0, int bottom, int bw, int pitch, int h0, int hstep, uint8_t from, uint8_t to, uint32_t t)
    {
        for (uint8_t i = 0; i < SENSITIVITY_MODE_COUNT; ++i) {
            const int x = x0 + i * pitch;
            const int h = h0 + i * hstep;
            const bool was_on = i < from;
            const bool on = i < to;
            float fill = on ? 1.0f : 0.0f;
            if (was_on != on) {
                // Rising: left to right; falling: right to left
                const uint8_t order = on ? static_cast<uint8_t>(i - from) : static_cast<uint8_t>(from - 1 - i);
                const uint32_t start = order * kStepStaggerMs;
                const float p = ease_out_cubic(progress(t, start, start + kStepBarMs));
                fill = on ? p : 1.0f - p;
            }
            g_u8g2.drawFrame(x, bottom - h, bw, h);
            const int fh = static_cast<int>(lroundf(fill * h));
            if (fh > 0) {
                g_u8g2.drawBox(x, bottom - fh, bw, fh);
            }
        }
    }

    // Speed level as ">" chevrons, one per mode (filled = active level), same fill animation as
    // the step bars: a chevron fills from the left / empties from the right.
    void chevron_fill(int x, int top, int w, int h, int clip_right)
    {
        const int t = w * 9 / 20; // arm thickness
        const int mid = top + h / 2;
        const int bottom = top + h - 1;
        g_u8g2.setClipWindow(x, top, clip_right, bottom + 1);
        // upper arm (A B C F) and lower arm (F C D E)
        g_u8g2.drawTriangle(x, top, x + t, top, x + w - 1, mid);
        g_u8g2.drawTriangle(x, top, x + w - 1, mid, x + w - 1 - t, mid);
        g_u8g2.drawTriangle(x + w - 1 - t, mid, x + w - 1, mid, x + t, bottom);
        g_u8g2.drawTriangle(x + w - 1 - t, mid, x + t, bottom, x, bottom);
        g_u8g2.setMaxClipWindow();
    }

    void chevron_outline(int x, int top, int w, int h)
    {
        const int t = w * 9 / 20;
        const int mid = top + h / 2;
        const int bottom = top + h - 1;
        g_u8g2.drawLine(x, top, x + t, top);
        g_u8g2.drawLine(x + t, top, x + w - 1, mid);
        g_u8g2.drawLine(x + w - 1, mid, x + t, bottom);
        g_u8g2.drawLine(x + t, bottom, x, bottom);
        g_u8g2.drawLine(x, bottom, x + w - 1 - t, mid);
        g_u8g2.drawLine(x + w - 1 - t, mid, x, top);
    }

    void draw_step_chevrons(int x0, int bottom, int w, int pitch, int h, uint8_t from, uint8_t to, uint32_t t)
    {
        for (uint8_t i = 0; i < SENSITIVITY_MODE_COUNT; ++i) {
            const int x = x0 + i * pitch;
            const bool was_on = i < from;
            const bool on = i < to;
            float fill = on ? 1.0f : 0.0f;
            if (was_on != on) {
                const uint8_t order = on ? static_cast<uint8_t>(i - from) : static_cast<uint8_t>(from - 1 - i);
                const uint32_t start = order * kStepStaggerMs;
                const float p = ease_out_cubic(progress(t, start, start + kStepBarMs));
                fill = on ? p : 1.0f - p;
            }
            chevron_outline(x, bottom - h, w, h);
            const int fw = static_cast<int>(lroundf(fill * w));
            if (fw > 0) {
                chevron_fill(x, bottom - h, w, h, x + fw - 1);
            }
        }
    }

    // ---- Menu / editor views (content kept for animation frames) ----
    // Durations were sped up by 15 % (x0.85) from 130 / 220 / 220 / 300 ms and bars 160 / 90 ms
    constexpr uint32_t kOverlayFrameMs = 16;
    constexpr uint32_t kMenuMoveMs = 110;   // focus stripe / list scroll
    constexpr uint32_t kSlideMs = 187;      // settings sheet in / out
    constexpr uint32_t kDigitMorphMs = 255; // speed mode digit on the home screen
    constexpr uint8_t kMenuRows = 4;
    constexpr uint8_t kMenuRowH = 12;
    constexpr uint8_t kMenuTop = 15;
    constexpr uint8_t kMenuMaxItems = 16;
    constexpr uint32_t kHelpDelayMs = 1200; // cursor rests this long before the help replaces the title
    constexpr uint32_t kHelpStepMs = 45;    // marquee: 1 px per step

    struct MenuView {
        bool valid = false;
        char title[48];
        char labels[kMenuMaxItems][48];
        char values[kMenuMaxItems][32];
        char helps[kMenuMaxItems][112];
        uint8_t flags[kMenuMaxItems]; // OledDisplay::MENU_ROW_*
        uint32_t cursor_ms = 0; // when the cursor arrived on the current item
        bool help_drawn = false;
        uint8_t count = 0;
        uint8_t cursor = 0;
        uint8_t first = 0;
        bool anim = false;
        uint32_t start_ms = 0;
        float stripe_from = 0, stripe_to = 0; // pixels from the list top
        float first_from = 0, first_to = 0;
    };
    MenuView g_list;

    void menu_positions(uint32_t now, float& stripe, float& first)
    {
        if (!g_list.anim) {
            stripe = g_list.stripe_to;
            first = g_list.first_to;
            return;
        }
        const float p = ease_out_cubic(progress(now - g_list.start_ms, 0, kMenuMoveMs));
        stripe = g_list.stripe_from + (g_list.stripe_to - g_list.stripe_from) * p;
        first = g_list.first_from + (g_list.first_to - g_list.first_from) * p;
    }

    struct EditorView {
        bool valid = false;
        char label[48];
        char value[32];
        char hint[48];
        uint8_t speed = 0; // 1..SENSITIVITY_MODE_COUNT = speed step bars shown
        uint8_t speed_from = 0;
        uint8_t index = 0;
        uint8_t count = 0; // 0 = unknown: both arrows, no progress line
        bool anim = false;
        uint32_t start_ms = 0;
    };
    EditorView g_editor;

    void copy_text(char* dst, size_t len, const char* src)
    {
        snprintf(dst, len, "%s", src ? src : "");
    }
} // namespace

void OledDisplay::startBootAnimation()
{
    if (!m_present) {
        return;
    }
    m_anim_active = true;
    m_anim_start_ms = millis();
    m_anim_last_frame_ms = 0;
}

void OledDisplay::drawBootFrame(uint32_t t)
{
    const float ts = static_cast<float>(t) * 0.001f;

    // Cube: zoom in at the center, then glide to the left and shrink
    const float zoom = ease_out_cubic(progress(t, 0, kZoomEnd));
    const float move = ease_in_out(progress(t, kMoveStart, kMoveEnd));
    constexpr float kCy = (kAnimTop + kAnimBottom) / 2.0f;              // 39.5 (two-color) / 31.5
    constexpr float kBigSize = ((kAnimBottom - kAnimTop) / 2.0f - 1.0f) / kCubeExtent; // fills the animation area
    constexpr float kSmallSize = 18.0f / kCubeExtent;                  // fits x 2..38
    const float cx = 64.0f + (20.0f - 64.0f) * move;
    const float cy = kCy;
    const float size = (kBigSize + (kSmallSize - kBigSize) * move) * zoom;

    g_u8g2.clearBuffer();

    if (size > 0.5f) {
        // Outer cube and a counter-rotating inner cube, joined corner to corner
        int16_t ox[8], oy[8], ix[8], iy[8];
        project_cube(cx, cy, size, ts * 1.6f, ts * 1.1f + 0.5f, ox, oy);
        project_cube(cx, cy, size * 0.45f, -ts * 2.2f, -ts * 1.4f, ix, iy);
        draw_cube_edges(ox, oy);
        draw_cube_edges(ix, iy);
        for (uint8_t i = 0; i < 8; ++i) {
            g_u8g2.drawLine(ox[i], oy[i], ix[i], iy[i]);
        }
    }

    // Title wipe from the left edge of the text block
    constexpr int kTextX = 41; // text block: x 41..127
    const float title_p = ease_out_cubic(progress(t, kTitleStart, kTitleEnd));
    if (title_p > 0.0f) {
        g_u8g2.setFont(u8g2_font_helvB12_tr);
        if (g_u8g2.getStrWidth("CAD Mouse") > 127 - kTextX) {
            g_u8g2.setFont(u8g2_font_helvB10_tr);
        }
        const int w = g_u8g2.getStrWidth("CAD Mouse");
        const int x = kTextX + (127 - kTextX - w) / 2;
        g_u8g2.setClipWindow(x, kAnimTop, x + static_cast<int>(w * title_p) + 1, 63);
        g_u8g2.drawStr(x, 36 + kTextDy, "CAD Mouse");
        g_u8g2.setMaxClipWindow();
    }

    // Underline sweeps out from the middle
    const float line_p = ease_out_cubic(progress(t, kLineStart, kLineEnd));
    if (line_p > 0.0f) {
        const int mid = (kTextX + 127) / 2;
        const int half = static_cast<int>((127 - kTextX) / 2 * line_p);
        g_u8g2.drawHLine(mid - half, 41 + kTextDy, half * 2);
    }

    // Subtitle typewriter
    const float sub_p = progress(t, kSubStart, kSubEnd);
    if (sub_p > 0.0f) {
        static const char kSub[] = FIRMWARE_VERSION;
        char buf[sizeof(kSub)];
        const size_t n = static_cast<size_t>((sizeof(kSub) - 1) * sub_p + 0.5f);
        memcpy(buf, kSub, n);
        buf[n] = 0;
        g_u8g2.setFont(kFontSmall);
        const int w = g_u8g2.getStrWidth(kSub);
        const int x = kTextX + (127 - kTextX - w) / 2;
        g_u8g2.drawStr(x, 56 + kTextDy, buf);
        if (sub_p < 1.0f && ((t / 150) & 1) == 0) {
            g_u8g2.drawBox(x + g_u8g2.getStrWidth(buf) + 1, 48 + kTextDy, 5, 9); // cursor
        }
    }

    // Fade the whole screen out at the end
    if (t >= kFadeOutStart) {
        const float f = 1.0f - progress(t, kFadeOutStart, kAnimTotalMs);
        g_u8g2.setContrast(static_cast<uint8_t>(m_contrast * f));
    }

    g_u8g2.sendBuffer();
}

void OledDisplay::begin()
{
    // D6/D7 = GPIO0/GPIO1 = I2C0 SDA/SCL
    g_oled_wire.setSDA(OLED_PIN_SDA);
    g_oled_wire.setSCL(OLED_PIN_SCL);
    g_oled_wire.setTimeout(5);
    g_oled_wire.begin();
    g_oled_wire.setClock(OLED_I2C_CLOCK);

    if (probe(0x3C)) {
        m_address = 0x3C;
    }
    else if (probe(0x3D)) {
        m_address = 0x3D;
    }
    Serial.printf("OLED: %s (0x%02X)\n", m_address ? "found" : "not found", m_address);
    if (!m_address) {
        return;
    }

    g_u8g2.setI2CAddress(m_address << 1);
    g_u8g2.setBusClock(OLED_I2C_CLOCK);
    g_u8g2.begin();
    g_u8g2.enableUTF8Print();
    g_u8g2.setContrast(m_contrast);
    m_present = true;
}

void OledDisplay::setContrast(uint8_t contrast)
{
    m_contrast = contrast;
    if (m_present) {
        g_u8g2.setContrast(m_dimmed ? static_cast<uint8_t>(contrast / OLED_DIM_DIVISOR > 0 ? contrast / OLED_DIM_DIVISOR : 1) : contrast);
    }
}

void OledDisplay::setRecovering(bool on)
{
    if (on != m_recovering) {
        m_recovering = on;
        if (!on) {
            m_drawn = false; // full redraw removes the dot and restores what was under it
        }
    }
}

bool OledDisplay::recoveryDotVisible(uint32_t now) const
{
    return m_recovering && (now / 400u) % 2u == 0u; // blinks at 1.25 Hz
}

// 2x2 dot = the last 4 pixels of the top right corner, no padding
void OledDisplay::drawRecoveryDot(bool visible)
{
    g_u8g2.setDrawColor(visible ? 1 : 0);
    g_u8g2.drawBox(126, 0, 2, 2);
    g_u8g2.setDrawColor(1);
}

// Home screen steady state: update the dot, sending only the 8x8 tile it lives in
void OledDisplay::tickRecoveryDot(uint32_t now)
{
    if (!m_recovering) {
        return;
    }
    uint8_t* tile = g_u8g2.getBufferPtr() + 15 * 8; // page 0, x 120..127
    uint8_t before[8];
    memcpy(before, tile, sizeof(before));
    drawRecoveryDot(recoveryDotVisible(now));
    if (memcmp(before, tile, sizeof(before)) != 0) {
        g_u8g2.updateDisplayArea(15, 0, 1, 1);
    }
}

void OledDisplay::setPrecision(bool on, float factor)
{
    if (!on) {
        factor = 1.0f;
    }
    if (on != m_precision || factor != m_precision_factor) {
        m_precision = on;
        m_precision_factor = factor;
        m_drawn = false; // redraw the home screen with / without the indicator
    }
}

void OledDisplay::setLayout(uint8_t layout)
{
    if (layout >= LAYOUT_COUNT) {
        layout = LAYOUT_BARS;
    }
    if (layout != m_layout) {
        m_layout = layout;
        m_view_page = -1;
        m_drawn = false;
    }
}

void OledDisplay::setScreensaver(uint32_t timeout_ms)
{
    m_saver_timeout_ms = timeout_ms;
}

namespace {
    uint32_t g_sleep_at_ms = 0;
    bool g_sleep_counting = false;

    // 0 = normal .. 1 = light speed: rises over the last SAVER_HYPER_MS before sleep
    float hyper_factor(uint32_t now)
    {
        if (!g_sleep_counting) return 0.0f;
        const int32_t left = static_cast<int32_t>(g_sleep_at_ms - now);
        if (left >= static_cast<int32_t>(SAVER_HYPER_MS)) return 0.0f;
        if (left <= 0) return 1.0f;
        return 1.0f - static_cast<float>(left) / SAVER_HYPER_MS;
    }
} // namespace

void OledDisplay::setSleepIn(uint32_t ms_left)
{
    g_sleep_counting = ms_left != 0xFFFFFFFFu;
    g_sleep_at_ms = millis() + (g_sleep_counting ? ms_left : 0);
}

void OledDisplay::setScreensaverText(const char* text)
{
    snprintf(m_saver_text, sizeof(m_saver_text), "%s", text && text[0] ? text : "MK2");
}

void OledDisplay::drawTextEditor(const char* title, const char* const* chars, uint8_t len, uint8_t max_len, uint8_t cursor, const char* hint)
{
    if (!m_present) {
        return;
    }
    m_overlay = true;
    m_cal_stage = -1;
    m_overlay_kind = OVERLAY_TEXT;
    m_slide_in_active = m_slide_out_pending = m_slide_out_active = false;
    m_bar_anim_active = false;

    g_u8g2.clearBuffer();
    g_u8g2.setDrawColor(1);
    g_u8g2.setFontMode(1);
    g_u8g2.setFont(kFontSmall);
    g_u8g2.drawUTF8(0, 10, title);
    char counter[8];
    snprintf(counter, sizeof(counter), "%u/%u", len, max_len);
    g_u8g2.setFont(u8g2_font_5x7_tr);
    g_u8g2.drawStr(128 - g_u8g2.getStrWidth(counter), 9, counter);
    g_u8g2.drawHLine(0, 13, 128);

    // One 10 px cell per character (10x20 font is monospaced); the row is centered
    constexpr int kCell = 10;
    const int cells = len < max_len ? len + 1 : len; // + the append slot
    const int x0 = (128 - cells * kCell) / 2;
    g_u8g2.setFont(kFontLarge);
    for (uint8_t i = 0; i < len; ++i) {
        g_u8g2.drawUTF8(x0 + i * kCell, 42, chars[i]);
    }
    // Cursor: underline + up/down arrows (forward / backward push changes the character)
    const int cx = x0 + cursor * kCell;
    g_u8g2.drawHLine(cx, 45, kCell - 1);
    g_u8g2.drawHLine(cx, 46, kCell - 1);
    g_u8g2.drawTriangle(cx + 4, 18, cx, 22, cx + 8, 22);
    g_u8g2.drawTriangle(cx + 4, 53, cx, 49, cx + 8, 49);

    g_u8g2.setFont(kFontSmall);
    draw_centered(hint, 63);
    g_u8g2.sendBuffer();
}

void OledDisplay::startSaverPreview(uint8_t theme)
{
    if (!m_present) {
        return;
    }
    m_overlay = true;
    m_cal_stage = -1;
    m_overlay_kind = OVERLAY_GAME; // a menu screen: no slide when the list comes back
    m_slide_in_active = m_slide_out_pending = m_slide_out_active = false;
    if (!m_preview_active) {
        m_preview_saved_theme = m_saver_theme;
    }
    m_preview_active = true;
    m_saver_theme = theme < SAVER_THEME_COUNT ? theme : SAVER_CUBE;
    m_saver_init = false;
    m_saver_frame_ms = 0;
}

void OledDisplay::saverPreviewFrame(uint32_t now)
{
    if (!m_preview_active) {
        return;
    }
    const uint32_t interval = m_saver_theme == SAVER_MATRIX ? 40u : 60u;
    if (m_saver_frame_ms == 0 || now - m_saver_frame_ms >= interval) {
        m_saver_frame_ms = now;
        drawSaverFrame(now);
    }
}

void OledDisplay::endSaverPreview()
{
    if (m_preview_active) {
        m_preview_active = false;
        m_saver_theme = m_preview_saved_theme;
        m_saver_init = false;
    }
}

void OledDisplay::startHomePreview(uint8_t layout)
{
    if (!m_present) {
        return;
    }
    if (!m_home_preview) {
        m_home_preview_saved_layout = m_layout;
    }
    m_home_preview = true;
    setLayout(layout);
    // Give the screen back to update(): it draws the home screen as usual
    m_overlay = false;
    m_overlay_kind = OVERLAY_NONE;
    m_slide_in_active = m_slide_out_pending = m_slide_out_active = false;
    m_drawn = false;
}

void OledDisplay::endHomePreview()
{
    if (m_home_preview) {
        m_home_preview = false;
        setLayout(m_home_preview_saved_layout);
    }
}

void OledDisplay::setScreensaverTheme(uint8_t theme)
{
    if (theme >= SAVER_THEME_COUNT) {
        theme = SAVER_CUBE;
    }
    if (m_preview_active) {
        m_preview_saved_theme = theme;
        return;
    }
    if (theme != m_saver_theme) {
        m_saver_theme = theme;
        m_saver_init = false;
    }
}

void OledDisplay::toast(const char* text, uint32_t duration_ms)
{
    if (!m_present) {
        return;
    }
    snprintf(m_toast_text, sizeof(m_toast_text), "%s", text);
    m_toast_ms = duration_ms;
    m_toast_pending = true;
}

void OledDisplay::setLanguage(uint8_t language)
{
    if (language != m_language) {
        m_language = language;
        m_drawn = false; // redraw the status screen in the new language
    }
}

U8G2* OledDisplay::beginCustom()
{
    if (!m_present) {
        return nullptr;
    }
    m_overlay = true;
    m_cal_stage = -1;
    m_overlay_kind = OVERLAY_GAME;
    m_slide_in_active = m_slide_out_pending = m_slide_out_active = false;
    m_bar_anim_active = false;
    return &g_u8g2;
}

void OledDisplay::release()
{
    const bool was_menu = m_overlay && (m_overlay_kind == OVERLAY_LIST || m_overlay_kind == OVERLAY_EDITOR || m_overlay_kind == OVERLAY_INFO || m_overlay_kind == OVERLAY_GAME || m_overlay_kind == OVERLAY_TEXT);
    if (was_menu && m_present && !m_power_save) {
        // The settings sheet slides down from update() once the screen below is drawn
        memcpy(m_crt_snapshot, g_u8g2.getBufferPtr(), sizeof(m_crt_snapshot));
        m_slide_out_pending = true;
    }
    m_overlay_kind = OVERLAY_NONE;
    m_slide_in_active = false;
    g_list.valid = false;
    g_list.anim = false;
    g_editor.valid = false;
    g_editor.anim = false;
    m_overlay = false;
    m_overlay_until_ms = 0;
    m_cal_stage = -1;
    m_drawn = false; // force the status screen to be redrawn
}

namespace {
    void draw_check(int x, int y) // 7x6 check mark, (x, y) = top left
    {
        g_u8g2.drawLine(x, y + 3, x + 2, y + 5);
        g_u8g2.drawLine(x + 2, y + 5, x + 7, y);
        g_u8g2.drawLine(x, y + 2, x + 2, y + 4);
        g_u8g2.drawLine(x + 2, y + 4, x + 7, y - 1);
    }
} // namespace

void OledDisplay::drawCalibration(uint8_t stage, uint8_t percent, bool cancel_hint)
{
    if (!m_present) {
        return;
    }
    m_overlay_kind = OVERLAY_OTHER;
    m_slide_in_active = m_slide_out_pending = m_slide_out_active = false;
    m_bar_anim_active = false;
    if (percent > 100) {
        percent = 100;
    }
    percent = static_cast<uint8_t>(percent / 5 * 5);
    if (m_overlay && !m_overlay_until_ms && stage == m_cal_stage && percent == m_cal_percent && cancel_hint == m_cal_cancel) {
        return; // nothing changed
    }
    m_overlay = true;
    m_overlay_until_ms = 0;
    m_cal_stage = stage;
    m_cal_percent = percent;
    m_cal_cancel = cancel_hint;

    const bool uk = m_language == LANG_UK;
    static const char* const kStagesUk[3] = {"Відпустіть ручку", "Збір даних", "Обчислення"};
    static const char* const kStagesEn[3] = {"Hands off the knob", "Collecting data", "Computing"};
    const char* const* stages = uk ? kStagesUk : kStagesEn;

    g_u8g2.clearBuffer();
    g_u8g2.setFont(kFontSmall);
    // Header (in the yellow band on two-color modules)
    g_u8g2.drawUTF8(0, 10, uk ? "Калібрування" : "Calibration");
    char step[8];
    snprintf(step, sizeof(step), "%u/3", static_cast<unsigned>(stage + 1));
    g_u8g2.drawUTF8(128 - g_u8g2.getUTF8Width(step), 10, step);
    g_u8g2.drawHLine(0, 13, 128);

    // Stage list: done = check, current = arrow, pending = small circle
    for (uint8_t i = 0; i < 3; ++i) {
        const int y = 16 + i * 12;
        if (i < stage) {
            draw_check(2, y + 3);
        }
        else if (i == stage) {
            g_u8g2.drawTriangle(3, y + 2, 3, y + 10, 8, y + 6);
        }
        else {
            g_u8g2.drawCircle(5, y + 6, 2);
        }
        g_u8g2.drawUTF8(14, y + 10, stages[i]);
        if (i == stage) {
            g_u8g2.drawHLine(14, y + 11, g_u8g2.getUTF8Width(stages[i]));
        }
    }

    if (cancel_hint) {
        g_u8g2.drawBox(0, 52, 128 * percent / 100, 2); // thin countdown bar
        draw_centered(uk ? "Права: скасувати" : "Right: cancel", 63);
    }
    else {
        // Progress bar of the current stage
        g_u8g2.drawFrame(0, 54, 128, 10);
        g_u8g2.drawBox(2, 56, 124 * percent / 100, 6);
    }
    g_u8g2.sendBuffer();
}

void OledDisplay::showCalibrationResult(CalResult result)
{
    if (!m_present) {
        return;
    }
    m_overlay_kind = OVERLAY_OTHER;
    m_slide_in_active = m_slide_out_pending = m_slide_out_active = false;
    m_bar_anim_active = false;
    const bool uk = m_language == LANG_UK;
    const bool ok = result == CalResult::SUCCESS || result == CalResult::SUCCESS_NOT_SAVED;
    const char* title = ok ? (uk ? "Успішно" : "Success") : (uk ? "Помилка" : "Failed");
    const char* l1 = "";
    const char* l2 = "";
    switch (result) {
        case CalResult::SUCCESS:
            l1 = uk ? "Збережено" : "Saved";
            break;
        case CalResult::SUCCESS_NOT_SAVED:
            l1 = uk ? "Не збережено" : "Not saved";
            l2 = uk ? "(до вимкнення)" : "until reboot";
            break;
        case CalResult::FAILED_KEPT_PREVIOUS:
            l1 = uk ? "Попередня" : "Previous one";
            l2 = uk ? "залишилась" : "kept";
            break;
        case CalResult::FAILED_NO_CALIBRATION:
            l1 = uk ? "Немає" : "No calibration";
            l2 = uk ? "калібрування" : "active";
            break;
        case CalResult::TIMEOUT:
            l1 = uk ? "Немає даних" : "No sensor";
            l2 = uk ? "від сенсорів" : "data";
            break;
    }

    m_overlay = true;
    m_cal_stage = -1;
    m_overlay_until_ms = millis() + 4000;
    if (m_overlay_until_ms == 0) {
        m_overlay_until_ms = 1;
    }

    g_u8g2.clearBuffer();
    g_u8g2.setFont(kFontSmall);
    g_u8g2.drawUTF8(0, 10, uk ? "Калібрування" : "Calibration");
    g_u8g2.drawHLine(0, 13, 128);

    // Icon: circle with a check mark or a cross
    constexpr int cx = 18, cy = 40, r = 14;
    g_u8g2.drawCircle(cx, cy, r);
    g_u8g2.drawCircle(cx, cy, r - 1);
    if (ok) {
        for (int d = 0; d < 2; ++d) {
            g_u8g2.drawLine(cx - 7, cy + d, cx - 2, cy + 5 + d);
            g_u8g2.drawLine(cx - 2, cy + 5 + d, cx + 7, cy - 5 + d);
        }
    }
    else {
        for (int d = 0; d < 2; ++d) {
            g_u8g2.drawLine(cx - 6 + d, cy - 6, cx + 6 + d, cy + 6);
            g_u8g2.drawLine(cx + 6 + d, cy - 6, cx - 6 + d, cy + 6);
        }
    }

    g_u8g2.setFont(kFontMedium);
    g_u8g2.drawUTF8(38, 31, title);
    g_u8g2.setFont(kFontSmall);
    g_u8g2.drawUTF8(38, 46, l1);
    g_u8g2.drawUTF8(38, 58, l2);
    g_u8g2.sendBuffer();
}

void OledDisplay::update(Status status, uint8_t mode, float gain)
{
    if (!m_present) {
        return;
    }

    const uint32_t now = millis();
    if (status == Status::SLEEP) {
        // Old CRT TV switching off, then the panel goes into power save
        if (!m_power_save) {
            if (!m_crt_active) {
                m_slide_out_pending = m_slide_out_active = false;
                m_crt_active = true;
                m_crt_start_ms = now;
                m_crt_last_frame_ms = 0;
                memcpy(m_crt_snapshot, g_u8g2.getBufferPtr(), sizeof(m_crt_snapshot));
            }
            const uint32_t t = now - m_crt_start_ms;
            if (t >= kCrtTotalMs) {
                g_u8g2.clearBuffer();
                g_u8g2.sendBuffer();
                g_u8g2.setPowerSave(1);
                m_power_save = true;
                m_crt_active = false;
            }
            else if (m_crt_last_frame_ms == 0 || now - m_crt_last_frame_ms >= kAnimFrameMs) {
                m_crt_last_frame_ms = now;
                drawCrtOffFrame(t);
            }
        }
        m_status = status;
        return;
    }
    if (m_crt_active) {
        // Woken up during the animation: the status screen is redrawn below
        m_crt_active = false;
        m_drawn = false;
    }
    if (m_crt_on_active) {
        // Wake: the switch-off animation in reverse (dot -> line -> picture opens up)
        const uint32_t t = now - m_crt_start_ms;
        if (t >= kCrtTotalMs || status != m_status || mode != m_mode) {
            m_crt_on_active = false;
            m_drawn = false; // final frame = normal status screen below
        }
        else {
            if (now - m_crt_last_frame_ms >= kAnimFrameMs) {
                m_crt_last_frame_ms = now;
                drawCrtOffFrame(kCrtTotalMs - t);
            }
            return;
        }
    }

    if (m_overlay && m_overlay_until_ms && static_cast<int32_t>(now - m_overlay_until_ms) >= 0) {
        release(); // timed overlay over: back to the status screen
    }

    if (m_overlay) {
        if (m_power_save) {
            g_u8g2.setPowerSave(0);
            m_power_save = false;
        }
        if (m_dimmed) {
            m_dimmed = false;
            g_u8g2.setContrast(m_contrast);
        }
        tickOverlay(now);
        return;
    }
    if (m_anim_active) {
        const uint32_t t = now - m_anim_start_ms;
        if (t >= kAnimTotalMs) {
            // Animation over: draw the status screen dark and fade it in
            m_anim_active = false;
            m_drawn = false;
            m_fade_in_active = true;
            m_fade_in_start_ms = now;
            g_u8g2.setContrast(0);
        }
        else {
            if (now - m_anim_last_frame_ms >= kAnimFrameMs) {
                m_anim_last_frame_ms = now;
                drawBootFrame(t);
            }
            return;
        }
    }

    if (m_fade_in_active) {
        const uint32_t t = now - m_fade_in_start_ms;
        if (t >= kFadeInMs) {
            m_fade_in_active = false;
            g_u8g2.setContrast(m_contrast);
        }
        else {
            g_u8g2.setContrast(static_cast<uint8_t>(static_cast<uint32_t>(m_contrast) * t / kFadeInMs));
        }
    }

    // Burn-in protection: dim after a while without input, move the home screen by 1 px now and then
    if (!m_anim_active && !m_fade_in_active && !m_power_save) {
        // With the screensaver on, it starts (dimmed) after its own timeout
        const uint32_t dim_after = m_saver_timeout_ms ? m_saver_timeout_ms : OLED_DIM_AFTER_MS;
        const bool dim = status == Status::RUNNING && now - m_activity_ms >= dim_after;
        if (dim != m_dimmed) {
            m_dimmed = dim;
            setContrast(m_contrast);
            if (!dim && m_saver_active) {
                m_saver_active = false;
                m_drawn = false; // back to the home screen
                g_u8g2.setBusClock(OLED_I2C_CLOCK);
            }
        }
        if (status == Status::RUNNING && !m_crt_on_active && !m_bar_anim_active && !m_slide_out_active && now - m_shift_ms >= OLED_BURNIN_SHIFT_MS) {
            static const int8_t kShiftX[4] = {0, -1, -1, 0};
            static const int8_t kShiftY[4] = {0, 0, 1, 1};
            m_shift_ms = now;
            m_shift_index = static_cast<uint8_t>((m_shift_index + 1) & 3);
            m_sx = kShiftX[m_shift_index];
            m_sy = kShiftY[m_shift_index];
            m_drawn = false; // full redraw at the new position
        }
    }

    // Screensaver: replaces the dimmed home screen until the knob / a button is touched
    if (m_saver_timeout_ms && m_dimmed && status == Status::RUNNING && !m_power_save && !m_slide_out_active && !m_slide_out_pending) {
        if (!m_saver_active) {
            m_saver_active = true;
            m_saver_init = false;
            m_toast_active = m_toast_pending = false;
            m_bar_anim_active = false;
            m_saver_frame_ms = 0;
        }
        if (m_saver_frame_ms == 0 || now - m_saver_frame_ms >= (m_saver_theme == SAVER_MATRIX ? 40u : 60u)) { // Matrix: smoother scrolling
            m_saver_frame_ms = now;
            drawSaverFrame(now);
        }
        m_status = status;
        m_mode = mode;
        m_drawn = false;
        return;
    }
    if (m_saver_active) {
        m_saver_active = false;
        m_drawn = false;
        g_u8g2.setBusClock(OLED_I2C_CLOCK);
    }

    // Message box over the home screen
    if (m_toast_pending && status == Status::RUNNING && !m_power_save && !m_slide_out_active && !m_slide_out_pending && !m_crt_on_active) {
        m_toast_pending = false;
        m_bar_anim_active = false;
        draw(status, mode, gain, false);
        drawToast();
        g_u8g2.sendBuffer();
        m_toast_active = true;
        m_toast_until_ms = now + m_toast_ms;
        m_drawn = true;
        m_status = status;
        m_mode = mode;
        return;
    }
    if (m_toast_active) {
        if (static_cast<int32_t>(now - m_toast_until_ms) >= 0 || status != m_status || mode != m_mode || m_power_save) {
            m_toast_active = false;
            m_drawn = false;
        }
        else {
            return; // keep the box; no partial updates under it
        }
    }

    if (m_drawn && status == m_status && mode == m_mode && !m_power_save) {
        if (status == Status::RUNNING) {
            if (!updateModeAnim(mode, now)) {
                if (m_layout == LAYOUT_BARS) {
                    updateAxisRows(now);
                }
                else if (m_layout != LAYOUT_MINIMAL) {
                    updateRightView(now);
                }
            }
            tickRecoveryDot(now);
        }
        return;
    }

    // Settings closed: the sheet slides down, uncovering the screen below
    if (m_slide_out_pending && !m_power_save) {
        m_slide_out_pending = false;
        draw(status, mode, gain, false);
        memcpy(m_slide_bg, g_u8g2.getBufferPtr(), sizeof(m_slide_bg));
        m_slide_out_active = true;
        m_slide_start_ms = now;
        m_slide_frame_ms = 0;
    }
    if (m_slide_out_active) {
        const uint32_t t = now - m_slide_start_ms;
        if (t < kSlideMs) {
            if (m_slide_frame_ms == 0 || now - m_slide_frame_ms >= kOverlayFrameMs) {
                m_slide_frame_ms = now;
                const float p = progress(t, 0, kSlideMs);
                composeSlide(static_cast<int>(lroundf(64.0f * p * p)));
                g_u8g2.sendBuffer();
            }
            return;
        }
        m_slide_out_active = false; // the normal screen is drawn below
    }

    // Mode changed on the home screen: the digit morphs and the step bars animate
    if (m_drawn && !m_power_save && status == Status::RUNNING && m_status == Status::RUNNING && mode != m_mode && m_layout != LAYOUT_MINIMAL) {
        m_bar_anim_active = true;
        m_bar_from = m_mode;
        m_bar_anim_start_ms = now;
        m_bar_last_frame_ms = now;
        morph_begin(0, m_sy, 36, 41); // digit area, as shown now
        draw(status, mode, gain, false);
        morph_capture_target();
        morph_draw(0.0f);
        g_u8g2.sendBuffer();
        m_status = status;
        m_mode = mode;
        return;
    }
    m_bar_anim_active = false;

    if (m_power_save && m_status == Status::SLEEP && status == Status::RUNNING && !m_anim_active && !m_fade_in_active) {
        // Waking up: render the status screen off-screen as the animation source
        draw(status, mode, gain, false);
        memcpy(m_crt_snapshot, g_u8g2.getBufferPtr(), sizeof(m_crt_snapshot));
        g_u8g2.clearBuffer();
        g_u8g2.sendBuffer();
        g_u8g2.setPowerSave(0);
        m_power_save = false;
        m_crt_on_active = true;
        m_crt_start_ms = now;
        m_crt_last_frame_ms = 0;
        m_status = status;
        m_mode = mode;
        return;
    }

    draw(status, mode, gain);
    if (m_power_save) {
        g_u8g2.setPowerSave(0);
        m_power_save = false;
    }
    m_drawn = true;
    m_status = status;
    m_mode = mode;
}

void OledDisplay::draw(Status status, uint8_t mode, float gain, bool send)
{
    const bool uk = m_language == LANG_UK;
    g_u8g2.clearBuffer();

    if (status == Status::RUNNING) {
        drawHome(mode, gain);
        if (m_recovering) {
            drawRecoveryDot(recoveryDotVisible(millis()));
        }
    }
    else {
        g_u8g2.setFont(kFontMedium);
        draw_centered(status_text(status, m_language), 37 + m_sy);
    }
    (void)uk;

    if (send) {
        g_u8g2.sendBuffer();
    }
}

void OledDisplay::drawHome(uint8_t mode, float gain)
{
    char gain_text[12];
    snprintf(gain_text, sizeof(gain_text), "%ld%%", lroundf(gain * m_precision_factor * 100.0f / SENSITIVITY_PERCENT_REF));
    if (m_layout == LAYOUT_MINIMAL) {
        // Just the speed: big percentage with the 4 step chevrons under it
        g_u8g2.setFontMode(1);
        char num[8];
        snprintf(num, sizeof(num), "%ld", lroundf(gain * m_precision_factor * 100.0f / SENSITIVITY_PERCENT_REF));
        g_u8g2.setFont(u8g2_font_logisoso32_tn);
        const int nw = g_u8g2.getStrWidth(num);
        g_u8g2.setFont(u8g2_font_helvB14_tr);
        const int pw = g_u8g2.getStrWidth("%");
        const int x = (128 - nw - pw - 2) / 2 + m_sx;
        const int y = 38 + m_sy;
        if (m_precision) {
            g_u8g2.drawBox(x - 4, y - 36, nw + pw + 10, 40); // precision: inverted
            g_u8g2.setDrawColor(0);
        }
        g_u8g2.setFont(u8g2_font_logisoso32_tn);
        g_u8g2.drawStr(x, y, num);
        g_u8g2.setFont(u8g2_font_helvB14_tr);
        g_u8g2.drawStr(x + nw + 2, y, "%");
        g_u8g2.setDrawColor(1);
        draw_step_chevrons(34 + m_sx, 63 + m_sy, 12, 16, 13, mode, mode, 0xFFFFFFFFu); // 4 chevrons, x 34..93
        return;
    }
    {
        // Left column (x 0..35): big speed mode number, 4-step speed chevrons, gain
        g_u8g2.setFont(u8g2_font_logisoso38_tn);
        char num[2] = {static_cast<char>('0' + mode), 0};
        g_u8g2.drawStr((36 - g_u8g2.getStrWidth(num)) / 2 + m_sx, 41 + m_sy, num);
        drawSpeedBars(mode, millis());
        g_u8g2.setFont(u8g2_font_5x7_tr);
        g_u8g2.setFontMode(1);
        const int tw = g_u8g2.getStrWidth(gain_text);
        const int tx = (36 - tw) / 2 + m_sx;
        const int ty = 62 + m_sy;
        if (m_precision) {
            // Precision mode: effective speed, inverted
            g_u8g2.drawBox(tx - 2, ty - 7, tw + 4, 9);
            g_u8g2.setDrawColor(0);
            g_u8g2.drawStr(tx, ty, gain_text);
            g_u8g2.setDrawColor(1);
        }
        else {
            g_u8g2.drawStr(tx, ty, gain_text);
        }
        // Right: axis bars (one row per axis) or the cube / joystick view
        if (m_layout == LAYOUT_BARS) {
            for (uint8_t i = 0; i < 6; ++i) {
                drawAxisRow(i);
            }
        }
        else {
            drawRightView();
        }
    }
}

void OledDisplay::drawMenu(const char* title, const char* const* labels, const char* const* values, uint8_t count, uint8_t cursor, const char* const* helps, const uint8_t* flags)
{
    if (!m_present) {
        return;
    }
    const uint32_t now = millis();
    const bool opening = !m_overlay || m_overlay_kind == OVERLAY_NONE || m_overlay_kind == OVERLAY_OTHER;
    m_overlay = true;
    m_cal_stage = -1;
    m_bar_anim_active = false;
    m_slide_out_pending = m_slide_out_active = false;
    if (count > kMenuMaxItems) {
        count = kMenuMaxItems;
    }

    const bool same_page = g_list.valid && g_list.count == count && strcmp(g_list.title, title) == 0;
    if (!same_page || cursor != g_list.cursor) {
        g_list.cursor_ms = now; // help line restarts on every move
        g_list.help_drawn = false;
    }
    uint8_t first = same_page ? g_list.first : 0;
    if (cursor < first) {
        first = cursor;
    }
    if (cursor >= first + kMenuRows) {
        first = cursor - kMenuRows + 1;
    }
    if (same_page && (cursor != g_list.cursor || first != g_list.first)) {
        // Slide the stripe (and scroll the list) from where it is drawn now
        float stripe, top;
        menu_positions(now, stripe, top);
        g_list.stripe_from = stripe;
        g_list.first_from = top;
        g_list.anim = true;
        g_list.start_ms = now;
    }
    else if (!same_page) {
        g_list.anim = false;
    }
    g_list.stripe_to = cursor * kMenuRowH;
    g_list.first_to = first * kMenuRowH;
    g_list.cursor = cursor;
    g_list.first = first;
    g_list.count = count;
    copy_text(g_list.title, sizeof(g_list.title), title);
    for (uint8_t i = 0; i < count; ++i) {
        copy_text(g_list.labels[i], sizeof(g_list.labels[i]), labels[i]);
        copy_text(g_list.values[i], sizeof(g_list.values[i]), values ? values[i] : "");
        copy_text(g_list.helps[i], sizeof(g_list.helps[i]), helps ? helps[i] : "");
        g_list.flags[i] = flags ? flags[i] : 0;
    }
    g_list.valid = true;

    if (opening && !m_power_save) {
        // Settings opened: the sheet slides up over the current screen
        memcpy(m_slide_bg, g_u8g2.getBufferPtr(), sizeof(m_slide_bg));
        m_slide_in_active = true;
        m_slide_start_ms = now;
    }
    m_overlay_kind = OVERLAY_LIST;
    m_overlay_frame_ms = now;
    renderMenuFrame(now);
}

void OledDisplay::renderMenuFrame(uint32_t now)
{
    if (g_list.anim && now - g_list.start_ms >= kMenuMoveMs) {
        g_list.anim = false;
    }
    float stripe, top;
    menu_positions(now, stripe, top);

    g_u8g2.clearBuffer();
    g_u8g2.setFontMode(1);
    g_u8g2.setDrawColor(1);
    // Header: position counter on the right; title on the left, replaced by a
    // scrolling help line once the cursor rested on an item
    char counter[8];
    snprintf(counter, sizeof(counter), "%u/%u", g_list.cursor + 1, g_list.count);
    g_u8g2.setFont(u8g2_font_5x7_tr);
    const int counter_w = g_u8g2.getStrWidth(counter);
    g_u8g2.drawStr(128 - counter_w, 9, counter);
    const int header_w = 128 - counter_w - 4;
    g_u8g2.setFont(kFontSmall);
    const char* help = g_list.helps[g_list.cursor];
    if (help[0] && now - g_list.cursor_ms >= kHelpDelayMs) {
        g_list.help_drawn = true;
        const int w = g_u8g2.getUTF8Width(help);
        int x = 0;
        if (w > header_w) {
            // Marquee: pause at the start, then scroll left and wrap around
            const int span = w + 24;
            const int t = static_cast<int>((now - g_list.cursor_ms - kHelpDelayMs) / kHelpStepMs);
            const int pos = t % (span + 20);
            x = pos < 20 ? 0 : -(pos - 20);
        }
        g_u8g2.setClipWindow(0, 0, header_w, 13);
        g_u8g2.drawUTF8(x, 10, help);
        if (w > header_w) {
            g_u8g2.drawUTF8(x + w + 24, 10, help); // wrap-around copy
        }
        g_u8g2.setMaxClipWindow();
    }
    else {
        g_u8g2.setClipWindow(0, 0, header_w, 13);
        g_u8g2.drawUTF8(0, 10, g_list.title);
        g_u8g2.setMaxClipWindow();
    }
    g_u8g2.drawHLine(0, 13, 128);

    // Rows scroll by pixels; the stripe is drawn in XOR so the text under it inverts
    const int top_px = static_cast<int>(lroundf(top));
    g_u8g2.setClipWindow(0, kMenuTop, 123, 64);
    for (uint8_t i = 0; i < g_list.count; ++i) {
        const int y = kMenuTop + i * kMenuRowH - top_px;
        if (y <= kMenuTop - kMenuRowH || y >= 64) {
            continue;
        }
        g_u8g2.drawUTF8(2, y + 10, g_list.labels[i]);
        if (g_list.values[i][0]) {
            g_u8g2.drawUTF8(120 - g_u8g2.getUTF8Width(g_list.values[i]), y + 10, g_list.values[i]);
        }
        if (g_list.flags[i] & OledDisplay::MENU_ROW_CHECKED) {
            // check mark at the right end of the row (selected option)
            for (int t = 0; t < 2; ++t) {
                g_u8g2.drawLine(112, y + 5 + t, 114, y + 7 + t);
                g_u8g2.drawLine(114, y + 7 + t, 119, y + 2 + t);
            }
        }
        if (g_list.flags[i] & OledDisplay::MENU_ROW_DIVIDER) {
            // Divider: dotted line at the top edge of the row
            for (int xx = 2; xx < 120; xx += 2) {
                g_u8g2.drawPixel(xx, y);
            }
        }
        if (g_list.flags[i] & OledDisplay::MENU_ROW_DISABLED) {
            // Grayed out: every other pixel of the row's text removed
            g_u8g2.setDrawColor(0);
            for (int yy = y; yy < y + kMenuRowH; ++yy) {
                for (int xx = (yy & 1); xx < 122; xx += 2) {
                    g_u8g2.drawPixel(xx, yy);
                }
            }
            g_u8g2.setDrawColor(1);
        }
    }
    g_u8g2.setDrawColor(2);
    g_u8g2.drawBox(0, kMenuTop + static_cast<int>(lroundf(stripe)) - top_px, 122, kMenuRowH);
    g_u8g2.setDrawColor(1);
    g_u8g2.setMaxClipWindow();

    // Scroll bar
    if (g_list.count > kMenuRows) {
        const int track = kMenuRows * kMenuRowH;
        const int bar = track * kMenuRows / g_list.count;
        const float range = static_cast<float>((g_list.count - kMenuRows) * kMenuRowH);
        const int pos = static_cast<int>(lroundf((track - bar) * top / range));
        g_u8g2.drawVLine(126, kMenuTop, track);
        g_u8g2.drawBox(125, kMenuTop + pos, 3, bar);
    }

    if (m_slide_in_active) {
        const uint32_t t = now - m_slide_start_ms;
        if (t >= kSlideMs) {
            m_slide_in_active = false;
        }
        else {
            memcpy(m_crt_snapshot, g_u8g2.getBufferPtr(), sizeof(m_crt_snapshot));
            const float p = ease_out_cubic(progress(t, 0, kSlideMs));
            composeSlide(static_cast<int>(lroundf(64.0f * (1.0f - p))));
        }
    }
    g_u8g2.sendBuffer();
}

void OledDisplay::composeSlide(int offset)
{
    // Sheet (m_crt_snapshot) shifted down by `offset` rows over the background
    uint8_t* buf = g_u8g2.getBufferPtr();
    for (int x = 0; x < 128; ++x) {
        for (int y = 0; y < 64; ++y) {
            const bool on = y >= offset ? buf_px(m_crt_snapshot, x, y - offset) : buf_px(m_slide_bg, x, y);
            uint8_t& b = buf[(y >> 3) * 128 + x];
            const uint8_t bit = static_cast<uint8_t>(1u << (y & 7));
            b = on ? static_cast<uint8_t>(b | bit) : static_cast<uint8_t>(b & ~bit);
        }
    }
    if (offset > 0 && offset < 64) {
        g_u8g2.drawHLine(0, offset - 1, 128); // sheet edge
    }
}

void OledDisplay::tickOverlay(uint32_t now)
{
    if (now - m_overlay_frame_ms < kOverlayFrameMs) {
        return;
    }
    if (m_overlay_kind == OVERLAY_LIST) {
        // Help line: appears after the delay, scrolls when it doesn't fit
        bool help_tick = false;
        if (g_list.valid && g_list.helps[g_list.cursor][0] && now - g_list.cursor_ms >= kHelpDelayMs) {
            if (!g_list.help_drawn) {
                help_tick = true;
            }
            else if (now - m_overlay_frame_ms >= kHelpStepMs) {
                g_u8g2.setFont(u8g2_font_5x7_tr);
                char counter[8];
                snprintf(counter, sizeof(counter), "%u/%u", g_list.cursor + 1, g_list.count);
                const int header_w = 128 - g_u8g2.getStrWidth(counter) - 4;
                g_u8g2.setFont(kFontSmall);
                help_tick = g_u8g2.getUTF8Width(g_list.helps[g_list.cursor]) > header_w;
            }
        }
        if (g_list.anim || m_slide_in_active || help_tick) {
            m_overlay_frame_ms = now;
            renderMenuFrame(now);
        }
    }
    else if (m_overlay_kind == OVERLAY_EDITOR && g_editor.anim) {
        m_overlay_frame_ms = now;
        renderEditor(now);
    }
}

void OledDisplay::drawInfo(const char* title, const char* const* labels, const char* const* values, uint8_t count, uint8_t first, bool small_values, int8_t highlight)
{
    if (!m_present) {
        return;
    }
    m_overlay_kind = OVERLAY_INFO;
    m_slide_in_active = m_slide_out_pending = m_slide_out_active = false;
    m_bar_anim_active = false;
    m_overlay = true;
    m_cal_stage = -1;

    constexpr uint8_t kRows = 4;
    constexpr uint8_t kRowH = 12;
    constexpr uint8_t kTop = 15;

    g_u8g2.clearBuffer();
    g_u8g2.setFont(kFontSmall);
    g_u8g2.setFontMode(1);
    g_u8g2.drawUTF8(0, 10, title);
    g_u8g2.drawHLine(0, 13, 128);
    for (uint8_t row = 0; row < kRows && first + row < count; ++row) {
        const uint8_t i = first + row;
        const int y = kTop + row * kRowH;
        g_u8g2.setFont(kFontSmall);
        g_u8g2.drawUTF8(0, y + 10, labels[i]);
        if (small_values) {
            g_u8g2.setFont(u8g2_font_5x7_tr);
            g_u8g2.drawStr(122 - g_u8g2.getStrWidth(values[i]), y + 9, values[i]);
        }
        else {
            g_u8g2.drawUTF8(122 - g_u8g2.getUTF8Width(values[i]), y + 10, values[i]);
        }
        if (i == highlight) {
            // selected row: inverted stripe, like the menu cursor (XOR over the text)
            g_u8g2.setDrawColor(2);
            g_u8g2.drawBox(0, y, count > kRows ? 124 : 128, kRowH);
            g_u8g2.setDrawColor(1);
        }
    }
    if (count > kRows) {
        const int track = kRows * kRowH;
        const int bar = track * kRows / count;
        const int pos = (track - bar) * first / (count - kRows);
        g_u8g2.drawVLine(126, kTop, track);
        g_u8g2.drawBox(125, kTop + pos, 3, bar);
    }
    g_u8g2.sendBuffer();
}

void OledDisplay::drawCenter(const char* title, const float rest_um[3], const float live_um[3], const char* unit)
{
    if (!m_present) {
        return;
    }
    m_overlay_kind = OVERLAY_INFO;
    m_slide_in_active = m_slide_out_pending = m_slide_out_active = false;
    m_bar_anim_active = false;
    m_overlay = true;
    m_cal_stage = -1;

    // Scale: the smallest step that shows both markers (half width of the plot)
    float m = 0.0f;
    for (int i = 0; i < 3; ++i) {
        m = fmaxf(m, fmaxf(fabsf(rest_um[i]), fabsf(live_um[i])));
    }
    static const int kSteps[] = {100, 200, 500, 1000, 2000, 5000};
    int scale = kSteps[5];
    for (int s : kSteps) {
        if (m * 1.1f <= s) {
            scale = s;
            break;
        }
    }

    g_u8g2.clearBuffer();
    g_u8g2.setFontMode(1);
    g_u8g2.setFont(kFontSmall);
    {
        char t[40];
        snprintf(t, sizeof(t), "%s, %s", title, unit);
        g_u8g2.drawUTF8(0, 10, t);
    }
    char sc[16];
    snprintf(sc, sizeof(sc), "\xC2\xB1%d", scale); // plot half width, same unit as the values
    g_u8g2.setFont(u8g2_font_5x7_tf);
    g_u8g2.drawUTF8(127 - g_u8g2.getUTF8Width(sc), 9, sc);
    g_u8g2.drawHLine(0, 13, 128);

    // Top view x/y: crosshair = calibrated center, "+" = real rest center, dot = live position
    constexpr int kPx = 0, kPy = 15, kSize = 49, kHalf = 24;
    const int cx = kPx + kHalf, cy = kPy + kHalf;
    g_u8g2.drawFrame(kPx, kPy, kSize, kSize);
    for (int i = 1; i < kSize - 1; i += 2) {
        g_u8g2.drawPixel(kPx + i, cy);
        g_u8g2.drawPixel(cx, kPy + i);
    }
    auto map = [&](float v) {
        int p = static_cast<int>(lroundf(v / scale * (kHalf - 2)));
        return p < -(kHalf - 2) ? -(kHalf - 2) : (p > kHalf - 2 ? kHalf - 2 : p);
    };
    const int rx = cx + map(rest_um[0]), ry = cy - map(rest_um[1]);
    g_u8g2.setDrawColor(2); // XOR keeps the markers visible on the crosshair
    g_u8g2.drawHLine(rx - 3, ry, 7);
    g_u8g2.drawVLine(rx, ry - 3, 7);
    g_u8g2.setDrawColor(1);
    const int lx = cx + map(live_um[0]), ly = cy - map(live_um[1]);
    g_u8g2.drawDisc(lx, ly, 1);

    // Z bar (+z up)
    constexpr int kZx = 53, kZw = 7;
    g_u8g2.drawFrame(kZx, kPy, kZw, kSize);
    g_u8g2.drawHLine(kZx - 2, cy, kZw + 4);
    const int rz = cy - map(rest_um[2]);
    g_u8g2.setDrawColor(2);
    g_u8g2.drawHLine(kZx + 1, rz, kZw - 2);
    g_u8g2.setDrawColor(1);
    g_u8g2.drawBox(kZx + 2, cy - map(live_um[2]) - 1, kZw - 4, 3);

    // Real center offsets
    g_u8g2.setFont(kFontSmall);
    const char* const names[4] = {"X", "Y", "Z", "|d|"};
    const float d = sqrtf(rest_um[0] * rest_um[0] + rest_um[1] * rest_um[1] + rest_um[2] * rest_um[2]);
    const float vals[4] = {rest_um[0], rest_um[1], rest_um[2], d};
    for (int i = 0; i < 4; ++i) {
        const int y = kPy + 9 + i * 12;
        char buf[20];
        snprintf(buf, sizeof(buf), "%ld", lroundf(vals[i]));
        g_u8g2.drawUTF8(65, y, names[i]);
        g_u8g2.drawUTF8(127 - g_u8g2.getUTF8Width(buf), y, buf);
    }
    g_u8g2.sendBuffer();
}

void OledDisplay::drawEditor(const char* label, const char* value, const char* hint, uint8_t speed_mode, uint8_t index, uint8_t count)
{
    if (!m_present) {
        return;
    }
    const uint32_t now = millis();
    m_overlay = true;
    m_cal_stage = -1;
    m_bar_anim_active = false;
    m_slide_in_active = m_slide_out_pending = m_slide_out_active = false;

    // The value is drawn directly (no morph: fast scrolling must show every value).
    // Only the speed step bars animate when the speed mode changes.
    const bool same_item = m_overlay_kind == OVERLAY_EDITOR && g_editor.valid && strcmp(g_editor.label, label) == 0;
    const bool changed = same_item && speed_mode != g_editor.speed;
    if (changed) {
        g_editor.speed_from = g_editor.anim ? g_editor.speed_from : g_editor.speed;
        g_editor.anim = true;
        g_editor.start_ms = now;
    }
    else if (!same_item) {
        g_editor.anim = false;
    }
    copy_text(g_editor.label, sizeof(g_editor.label), label);
    copy_text(g_editor.value, sizeof(g_editor.value), value);
    copy_text(g_editor.hint, sizeof(g_editor.hint), hint);
    g_editor.speed = speed_mode;
    g_editor.index = index;
    g_editor.count = count;
    if (!changed) {
        g_editor.speed_from = speed_mode;
    }
    g_editor.valid = true;
    m_overlay_kind = OVERLAY_EDITOR;
    m_overlay_frame_ms = now;
    renderEditor(now);
}

void OledDisplay::renderEditor(uint32_t now)
{
    const uint32_t t = now - g_editor.start_ms;
    if (g_editor.anim && t >= step_bars_duration(g_editor.speed_from, g_editor.speed)) {
        g_editor.anim = false;
    }

    g_u8g2.clearBuffer();
    g_u8g2.setDrawColor(1);
    g_u8g2.setFont(kFontSmall);
    g_u8g2.drawUTF8(0, 10, g_editor.label);
    g_u8g2.drawHLine(0, 13, 128);

    // Left/right arrows: push the knob left/right to change (none at the first / last value)
    const bool known = g_editor.count > 1;
    if (!known || g_editor.index > 0) {
        g_u8g2.drawTriangle(1, 33, 7, 27, 7, 39);
    }
    if (!known || g_editor.index + 1 < g_editor.count) {
        g_u8g2.drawTriangle(126, 33, 120, 27, 120, 39);
    }
    // Position in the range: dotted track with a solid line up to the current value
    if (known) {
        const int end = static_cast<int>(lroundf(127.0f * g_editor.index / (g_editor.count - 1)));
        g_u8g2.drawHLine(0, 15, end + 1);
        for (int x = end + 2; x < 128; x += 2) {
            g_u8g2.drawPixel(x, 15);
        }
    }

    g_u8g2.setFont(kFontLarge);
    if (g_u8g2.getUTF8Width(g_editor.value) > 108) {
        g_u8g2.setFont(kFontMedium);
    }
    draw_centered(g_editor.value, g_editor.speed ? 33 : 40);

    if (g_editor.speed) {
        // Speed step bars, centered under the value (x 39..88, rows 39..50)
        const uint8_t from = g_editor.anim ? g_editor.speed_from : g_editor.speed;
        draw_step_bars(30, 51, 14, 18, 4, 3, from, g_editor.speed, g_editor.anim ? t : 0xFFFFFFFFu); // 4 bars, x 30..97
    }

    g_u8g2.setFont(kFontSmall);
    draw_centered(g_editor.hint, 62);
    g_u8g2.sendBuffer();
}

void OledDisplay::drawMessage(const char* line1, const char* line2)
{
    if (!m_present) {
        return;
    }
    m_overlay_kind = OVERLAY_OTHER;
    m_slide_in_active = m_slide_out_pending = m_slide_out_active = false;
    m_bar_anim_active = false;
    m_overlay = true;
    m_cal_stage = -1;
    g_u8g2.clearBuffer();
    g_u8g2.setFont(kFontMedium);
    draw_centered(line1, 28);
    g_u8g2.setFont(kFontSmall);
    draw_centered(line2, 50);
    g_u8g2.sendBuffer();
}

// ---- Speed step bars + mode digit (status screen, left column) ----
// Digit rows 0..40, bars rows 42..51 of x 0..39 = tiles 0..4 of pages 0..6 (~7 ms of I2C).
namespace {
    constexpr int kStepBottom = 52;   // bars end at row 51
    constexpr int kStepClearTop = 42; // tallest bar starts at row 43; the digit ends at row 40
    constexpr uint32_t kStepFrameMs = 16;
} // namespace

void OledDisplay::drawSpeedBars(uint8_t mode, uint32_t now)
{
    g_u8g2.setDrawColor(0);
    g_u8g2.drawBox(0, kStepClearTop + m_sy, 39, kStepBottom - kStepClearTop); // keeps the digit above
    g_u8g2.setDrawColor(1);
    const uint8_t from = m_bar_anim_active ? m_bar_from : mode;
    draw_step_chevrons(1 + m_sx, kStepBottom + m_sy, 8, 9, 9, from, mode, m_bar_anim_active ? now - m_bar_anim_start_ms : 0xFFFFFFFFu); // 4 chevrons, x 1..36
}

bool OledDisplay::updateModeAnim(uint8_t mode, uint32_t now)
{
    if (!m_bar_anim_active || now - m_bar_last_frame_ms < kStepFrameMs) {
        return false;
    }
    m_bar_last_frame_ms = now;
    const uint32_t t = now - m_bar_anim_start_ms;
    const uint32_t bars = step_bars_duration(m_bar_from, mode);
    const bool done = t >= (bars > kDigitMorphMs ? bars : kDigitMorphMs);
    morph_draw(ease_in_out(progress(t, 0, kDigitMorphMs)));
    if (done) {
        m_bar_anim_active = false; // final frame = plain bars
    }
    drawSpeedBars(mode, now);
    g_u8g2.updateDisplayArea(0, 0, 5, 7);
    return true;
}

// ---- Axis bars (status screen) ----
// Each axis owns a 10-pixel row (rows 2..61, full screen height) right of x = kAxisX;
// a changed bar is sent as the 11-tile strip of the two pages it covers (~5 ms of I2C).
namespace {
    constexpr int kAxisTileX = 5;                      // first tile column of the bar area
    constexpr int kAxisX = kAxisTileX * 8;             // x = 40
    constexpr int kAxisTileW = 16 - kAxisTileX;        // 11 tiles
    constexpr int kAxisBarLeft = kAxisX + 12;          // after the label
    constexpr int kAxisRowH = 10;
    constexpr int kAxisTop = 2;                        // rows 2..61
    constexpr int kAxisBarH = 6;
    constexpr int kAxisBarRight = 127;
    constexpr int kAxisCenter = (kAxisBarLeft + kAxisBarRight + 1) / 2;
    constexpr int kAxisHalf = kAxisBarRight - kAxisCenter; // 37 px for full scale
    constexpr uint32_t kAxisRowIntervalMs = 4;         // at most one strip per 4 ms
    const char* const kAxisLabels[6] = {"X", "Y", "Z", "RX", "RY", "RZ"};
} // namespace

void OledDisplay::setAxes(const float axes[6])
{
    for (uint8_t i = 0; i < 6; ++i) {
        float v = axes[i];
        if (!(v == v)) {
            v = 0.0f; // NaN
        }
        if (v > 1.0f) v = 1.0f;
        if (v < -1.0f) v = -1.0f;
        m_axis_px[i] = static_cast<int8_t>(lroundf(v * kAxisHalf));
        m_axes_f[i] = v;
    }
}

void OledDisplay::drawAxisRow(uint8_t axis)
{
    // m_sx / m_sy: burn-in shift of the whole home screen
    const int top = kAxisTop + m_sy + axis * kAxisRowH;
    const int bar_y = top + (kAxisRowH - kAxisBarH) / 2; // top + 2
    const int x0 = kAxisX + m_sx;
    const int left = kAxisBarLeft + m_sx;
    const int right = kAxisBarRight + m_sx;
    const int center = kAxisCenter + m_sx;
    g_u8g2.setDrawColor(0);
    g_u8g2.drawBox(x0, top, 128 - x0, kAxisRowH);
    g_u8g2.setDrawColor(1);

    g_u8g2.setFont(u8g2_font_5x7_tr);
    g_u8g2.drawStr(x0, top + 8, kAxisLabels[axis]);

    // Track: end ticks, dotted center line, then the bar from the center
    g_u8g2.drawVLine(left, bar_y, kAxisBarH);
    g_u8g2.drawVLine(right, bar_y, kAxisBarH);
    g_u8g2.drawPixel(center, top);
    g_u8g2.drawPixel(center, top + kAxisRowH - 1);
    g_u8g2.drawVLine(center, bar_y, kAxisBarH);
    for (int x = left + 4; x < right; x += 4) {
        g_u8g2.drawPixel(x, bar_y + kAxisBarH / 2);
    }
    const int px = m_axis_px[axis];
    if (px > 0) {
        g_u8g2.drawBox(center, bar_y, px + 1, kAxisBarH);
    }
    else if (px < 0) {
        g_u8g2.drawBox(center + px, bar_y, -px + 1, kAxisBarH);
    }
    m_axis_drawn[axis] = m_axis_px[axis];
}

bool OledDisplay::updateAxisRows(uint32_t now)
{
    if (now - m_axis_last_ms < kAxisRowIntervalMs) {
        return false;
    }
    for (uint8_t n = 0; n < 6; ++n) {
        const uint8_t i = m_axis_next;
        m_axis_next = static_cast<uint8_t>((m_axis_next + 1) % 6);
        if (m_axis_px[i] != m_axis_drawn[i]) {
            drawAxisRow(i);
            // Send the pages this row covers (the rest of those pages in the
            // buffer still holds what is on screen)
            const int top = kAxisTop + m_sy + i * kAxisRowH;
            const int page0 = top / 8;
            const int page1 = (top + kAxisRowH - 1) / 8;
            const int tile_x = m_sx < 0 ? kAxisTileX - 1 : kAxisTileX; // shifted left: x 39 is in tile 4
            g_u8g2.updateDisplayArea(tile_x, page0, 16 - tile_x, page1 - page0 + 1);
            m_axis_last_ms = now;
            return true;
        }
    }
    return false;
}

// ---- Cube / joystick view (right side of the home screen, x 39..127) ----
// A changed view is rendered into the buffer, then sent one 8-px page per call
// (12 tiles = ~2.4 ms of I2C each), so the HID loop is never blocked for long.
namespace {
    constexpr int kViewTileX = 4;             // tiles 4..15 (x 32..127; x 32..38 is the left column, resent as is)
    constexpr uint32_t kViewFrameMs = 40;     // at most 25 frames/s
    constexpr uint32_t kViewPageMs = 3;       // gap between page sends

    // HID axes: tx right, ty toward the user, tz down, rx / ry / rz about those axes.
    // World for drawing: X right, Y up, Z toward the viewer.
    void knob_cube(const float a[6], float cx, float cy)
    {
        const float s = 10.0f;                               // half size
        const float tx = a[0] * 9.0f, ty = -a[2] * 9.0f, tz = a[1] * 9.0f;
        const float ax = a[3] * 0.6f, az = a[4] * 0.6f, ay = -a[5] * 0.6f; // ~35 deg at full scale
        const float cxr = cosf(ax), sxr = sinf(ax), cyr = cosf(ay), syr = sinf(ay), czr = cosf(az), szr = sinf(az);
        const float cam = 0.38f, cc = cosf(cam), cs = sinf(cam); // camera looks from slightly above
        int16_t px[8], py[8];
        for (uint8_t i = 0; i < 8; ++i) {
            float x = (i & 1) ? s : -s;
            float y = (i & 2) ? s : -s;
            float z = (i & 4) ? s : -s;
            // knob rotation: Z, then X, then Y
            float x1 = x * czr - y * szr, y1 = x * szr + y * czr, z1 = z;
            float y2 = y1 * cxr - z1 * sxr, z2 = y1 * sxr + z1 * cxr, x2 = x1;
            float x3 = x2 * cyr + z2 * syr, z3 = -x2 * syr + z2 * cyr, y3 = y2;
            x3 += tx;
            y3 += ty;
            z3 += tz;
            // camera tilt about X, then perspective
            const float yc = y3 * cc - z3 * cs, zc = y3 * cs + z3 * cc;
            const float k = 70.0f / (70.0f - zc);
            px[i] = static_cast<int16_t>(lroundf(cx + x3 * k));
            py[i] = static_cast<int16_t>(lroundf(cy - yc * k));
        }
        for (uint8_t i = 0; i < 8; ++i) {
            for (uint8_t bit = 1; bit < 8; bit <<= 1) {
                const uint8_t j = i | bit;
                if (j != i) {
                    g_u8g2.drawLine(px[i], py[i], px[j], py[j]);
                }
            }
        }
        // Bottom face marked with a cross, so twisting is visible
        g_u8g2.drawLine(px[0], py[0], px[5], py[5]);
        g_u8g2.drawLine(px[1], py[1], px[4], py[4]);
        // Rest position reference: dotted floor line under the cube
        for (int x = static_cast<int>(cx) - 20; x <= static_cast<int>(cx) + 20; x += 3) {
            g_u8g2.drawPixel(x, static_cast<int>(cy) + 22);
        }
    }

    void joystick(const float a[6], int sx, int sy)
    {
        // X/Y square with a dot, Z bar, three rotation dials
        const int x0 = 41 + sx, y0 = 6 + sy, size = 51;
        const int cx = x0 + size / 2, cy = y0 + size / 2;
        g_u8g2.drawFrame(x0, y0, size, size);
        for (int i = 2; i < size - 2; i += 4) {
            g_u8g2.drawPixel(x0 + i, cy);
            g_u8g2.drawPixel(cx, y0 + i);
        }
        const int dx = cx + static_cast<int>(lroundf(a[0] * (size / 2 - 3)));
        const int dy = cy + static_cast<int>(lroundf(a[1] * (size / 2 - 3)));
        g_u8g2.drawLine(cx, cy, dx, dy);
        g_u8g2.drawDisc(dx, dy, 2);

        const int zx = 96 + sx;
        g_u8g2.drawFrame(zx, y0, 7, size);
        g_u8g2.drawHLine(zx - 1, cy, 9);
        const int zl = static_cast<int>(lroundf(a[2] * (size / 2 - 2)));
        if (zl > 0) {
            g_u8g2.drawBox(zx + 2, cy, 3, zl);
        }
        else if (zl < 0) {
            g_u8g2.drawBox(zx + 2, cy + zl, 3, -zl);
        }

        g_u8g2.setFont(u8g2_font_4x6_tr);
        static const char* const kNames[3] = {"X", "Y", "Z"};
        for (int i = 0; i < 3; ++i) {
            const int dcx = 120 + sx, dcy = 13 + i * 19 + sy;
            g_u8g2.drawStr(106 + sx, dcy + 3, kNames[i]);
            g_u8g2.drawCircle(dcx, dcy, 7);
            const float ang = a[3 + i] * 2.36f; // +-135 deg
            g_u8g2.drawLine(dcx, dcy, dcx + static_cast<int>(lroundf(sinf(ang) * 6)), dcy - static_cast<int>(lroundf(cosf(ang) * 6)));
        }
    }
} // namespace

namespace {
    float magnitude3(const float* v)
    {
        const float m = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        return m > 1.0f ? 1.0f : m;
    }

    void history_graph(const uint8_t* t, const uint8_t* r, int len, int pos, int sx, int sy)
    {
        // Oldest sample on the left; push = solid line, tilt = dashed line
        const int x0 = 40 + sx, bottom = 61 + sy, h = 52;
        for (int x = x0; x < x0 + len; x += 4) {
            g_u8g2.drawPixel(x, bottom); // baseline
        }
        g_u8g2.setFont(u8g2_font_4x6_tr);
        g_u8g2.drawStr(x0, 6 + sy, "PUSH");
        g_u8g2.drawStr(x0 + 22, 6 + sy, "- - TILT");
        int prev_t = -1;
        int prev_r = -1;
        for (int i = 0; i < len; ++i) {
            const int k = (pos + i) % len;
            const int yt = bottom - t[k] * h / 255;
            const int yr = bottom - r[k] * h / 255;
            if (prev_t >= 0) {
                g_u8g2.drawLine(x0 + i - 1, prev_t, x0 + i, yt);
            }
            if (prev_r >= 0 && ((i >> 1) & 1) == 0) {
                g_u8g2.drawLine(x0 + i - 1, prev_r, x0 + i, yr); // 2 px on, 2 px off
            }
            prev_t = yt;
            prev_r = yr;
        }
    }

    void horizon(const float a[6], int cx, int cy)
    {
        constexpr int R = 28;
        const float roll = a[4] * 0.8f;        // tilt sideways
        const float pitch = a[3] * 18.0f;      // tilt forward / back, px
        const float cr = cosf(roll), sr = sinf(roll);
        // Ground: dotted area below the rotated horizon line
        for (int y = -R; y <= R; y += 3) {
            for (int x = -R; x <= R; x += 3) {
                if (x * x + y * y > (R - 1) * (R - 1)) {
                    continue;
                }
                const float ly = -x * sr + y * cr; // inverse rotation
                if (ly > pitch) {
                    g_u8g2.drawPixel(cx + x, cy + y);
                }
            }
        }
        // Horizon line, clipped to the dial
        if (fabsf(pitch) < R) {
            const float half = sqrtf(R * R - pitch * pitch);
            const float x1 = -half * cr - pitch * sr, y1 = -half * sr + pitch * cr;
            const float x2 = half * cr - pitch * sr, y2 = half * sr + pitch * cr;
            g_u8g2.drawLine(cx + static_cast<int>(lroundf(x1)), cy + static_cast<int>(lroundf(y1)), cx + static_cast<int>(lroundf(x2)), cy + static_cast<int>(lroundf(y2)));
        }
        g_u8g2.drawCircle(cx, cy, R);
        // Fixed aircraft symbol
        g_u8g2.setDrawColor(0);
        g_u8g2.drawBox(cx - 14, cy - 1, 29, 4);
        g_u8g2.setDrawColor(1);
        g_u8g2.drawHLine(cx - 14, cy, 9);
        g_u8g2.drawHLine(cx + 6, cy, 9);
        g_u8g2.drawLine(cx - 5, cy, cx, cy + 3);
        g_u8g2.drawLine(cx + 5, cy, cx, cy + 3);
        // Heading (twist) marker on the rim
        const float hd = a[5] * 2.0f;
        const int hx = cx + static_cast<int>(lroundf(sinf(hd) * (R + 3)));
        const int hy = cy - static_cast<int>(lroundf(cosf(hd) * (R + 3)));
        g_u8g2.drawDisc(hx, hy, 2);
    }

    void radar(const float a[6], int cx, int cy)
    {
        constexpr int R = 29;
        g_u8g2.drawCircle(cx, cy, R);
        for (int ang = 0; ang < 360; ang += 15) { // dotted inner rings
            const float rad = ang * 0.0174533f;
            g_u8g2.drawPixel(cx + static_cast<int>(lroundf(cosf(rad) * 10)), cy + static_cast<int>(lroundf(sinf(rad) * 10)));
            g_u8g2.drawPixel(cx + static_cast<int>(lroundf(cosf(rad) * 20)), cy + static_cast<int>(lroundf(sinf(rad) * 20)));
        }
        g_u8g2.drawHLine(cx - 2, cy, 5);
        g_u8g2.drawVLine(cx, cy - 2, 5);
        // Twist needle
        const float tw = a[5] * 2.36f;
        g_u8g2.drawLine(cx, cy, cx + static_cast<int>(lroundf(sinf(tw) * R)), cy - static_cast<int>(lroundf(cosf(tw) * R)));
        // Tilt: cross
        const int rx = cx + static_cast<int>(lroundf(a[4] * (R - 4)));
        const int ry = cy - static_cast<int>(lroundf(a[3] * (R - 4)));
        g_u8g2.drawLine(rx - 3, ry - 3, rx + 3, ry + 3);
        g_u8g2.drawLine(rx - 3, ry + 3, rx + 3, ry - 3);
        // Push: dot, bigger when pushed down, ring when pulled up
        const int px = cx + static_cast<int>(lroundf(a[0] * (R - 4)));
        const int py = cy + static_cast<int>(lroundf(a[1] * (R - 4)));
        const int pr = 2 + static_cast<int>(lroundf(fabsf(a[2]) * 3));
        if (a[2] >= 0) {
            g_u8g2.drawDisc(px, py, pr);
        }
        else {
            g_u8g2.drawCircle(px, py, pr);
        }
    }

    void gauge(int cx, int cy, int r, float value, const char* label)
    {
        // Upper half dial, needle from left (0) to right (1)
        for (int k = 0; k <= 6; ++k) {
            const float ang = 3.14159f * (1.0f - k / 6.0f);
            const float c = cosf(ang), s = sinf(ang);
            g_u8g2.drawLine(cx + static_cast<int>(lroundf(c * (r - 3))), cy - static_cast<int>(lroundf(s * (r - 3))), cx + static_cast<int>(lroundf(c * r)), cy - static_cast<int>(lroundf(s * r)));
        }
        for (int deg = 0; deg <= 180; deg += 6) {
            const float ang = deg * 0.0174533f;
            g_u8g2.drawPixel(cx + static_cast<int>(lroundf(cosf(ang) * r)), cy - static_cast<int>(lroundf(sinf(ang) * r)));
        }
        const float ang = 3.14159f * (1.0f - value);
        g_u8g2.drawLine(cx, cy, cx + static_cast<int>(lroundf(cosf(ang) * (r - 4))), cy - static_cast<int>(lroundf(sinf(ang) * (r - 4))));
        g_u8g2.drawDisc(cx, cy, 2);
        g_u8g2.setFont(u8g2_font_4x6_tr);
        g_u8g2.drawStr(cx - g_u8g2.getStrWidth(label) / 2, cy + 9, label);
        char buf[6];
        snprintf(buf, sizeof(buf), "%d", static_cast<int>(lroundf(value * 100)));
        g_u8g2.drawStr(cx - g_u8g2.getStrWidth(buf) / 2, cy + 16, buf);
    }

    void equalizer(const float a[6], const float peaks[6], int sx, int sy)
    {
        static const char* const kNames[6] = {"X", "Y", "Z", "RX", "RY", "RZ"};
        const int bottom = 55 + sy, h = 52;
        g_u8g2.setFont(u8g2_font_4x6_tr);
        for (int i = 0; i < 6; ++i) {
            const int x = 42 + sx + i * 14;
            const int bh = static_cast<int>(lroundf(fabsf(a[i]) * h));
            // segmented bar
            for (int y = 0; y < bh; y += 3) {
                g_u8g2.drawHLine(x, bottom - y - 1, 10);
            }
            const int ph = static_cast<int>(lroundf(peaks[i] * h));
            if (ph > 0) {
                g_u8g2.drawHLine(x, bottom - ph - 1, 10);
                g_u8g2.drawHLine(x, bottom - ph - 2, 10);
            }
            g_u8g2.drawStr(x + 5 - g_u8g2.getStrWidth(kNames[i]) / 2, 63 + sy, kNames[i]);
        }
    }
} // namespace

bool OledDisplay::rightViewAnimating() const
{
    if (m_layout == LAYOUT_GRAPH) {
        for (int i = 0; i < kHistoryLen; ++i) {
            if (m_hist_t[i] || m_hist_r[i]) {
                return true;
            }
        }
    }
    if (m_layout == LAYOUT_EQUALIZER) {
        for (int i = 0; i < 6; ++i) {
            if (m_peaks[i] > 0.002f) {
                return true;
            }
        }
    }
    return false;
}

void OledDisplay::drawRightView()
{
    g_u8g2.setDrawColor(0);
    g_u8g2.drawBox(39, 0, 89, 64);
    g_u8g2.setDrawColor(1);
    switch (m_layout) {
        case LAYOUT_CUBE: knob_cube(m_axes_f, 84.0f + m_sx, 30.0f + m_sy); break;
        case LAYOUT_JOYSTICK: joystick(m_axes_f, m_sx, m_sy); break;
        case LAYOUT_GRAPH: {
            m_hist_t[m_hist_pos] = static_cast<uint8_t>(lroundf(magnitude3(&m_axes_f[0]) * 255));
            m_hist_r[m_hist_pos] = static_cast<uint8_t>(lroundf(magnitude3(&m_axes_f[3]) * 255));
            m_hist_pos = static_cast<uint8_t>((m_hist_pos + 1) % kHistoryLen);
            history_graph(m_hist_t, m_hist_r, kHistoryLen, m_hist_pos, m_sx, m_sy);
            break;
        }
        case LAYOUT_HORIZON: horizon(m_axes_f, 84 + m_sx, 32 + m_sy); break;
        case LAYOUT_RADAR: radar(m_axes_f, 84 + m_sx, 32 + m_sy); break;
        case LAYOUT_GAUGES:
            gauge(61 + m_sx, 34 + m_sy, 20, magnitude3(&m_axes_f[0]), "PUSH");
            gauge(105 + m_sx, 34 + m_sy, 20, magnitude3(&m_axes_f[3]), "TILT");
            break;
        default: {
            for (int i = 0; i < 6; ++i) {
                const float v = fabsf(m_axes_f[i]);
                m_peaks[i] = v > m_peaks[i] ? v : (m_peaks[i] > 0.02f ? m_peaks[i] - 0.02f : 0.0f);
            }
            equalizer(m_axes_f, m_peaks, m_sx, m_sy);
            break;
        }
    }
    for (int i = 0; i < 6; ++i) {
        m_view_drawn[i] = m_axes_f[i];
    }
}

bool OledDisplay::updateRightView(uint32_t now)
{
    if (m_view_page >= 0) {
        if (now - m_view_page_ms < kViewPageMs) {
            return false;
        }
        g_u8g2.updateDisplayArea(kViewTileX, m_view_page, 16 - kViewTileX, 1);
        m_view_page_ms = now;
        if (++m_view_page >= 8) {
            m_view_page = -1;
        }
        return true;
    }
    bool changed = false;
    for (int i = 0; i < 6; ++i) {
        if (fabsf(m_axes_f[i] - m_view_drawn[i]) > 0.004f) {
            changed = true;
        }
    }
    if ((!changed && !rightViewAnimating()) || now - m_view_frame_ms < kViewFrameMs) {
        return false;
    }
    m_view_frame_ms = now;
    drawRightView();
    m_view_page = 0;
    m_view_page_ms = now - kViewPageMs; // first page goes out right away
    return updateRightView(now);
}

void OledDisplay::drawToast()
{
    g_u8g2.setFont(kFontSmall);
    g_u8g2.setFontMode(1);
    const int w = g_u8g2.getUTF8Width(m_toast_text);
    const int bw = w + 12 > 128 ? 128 : w + 12;
    const int x = (128 - bw) / 2;
    g_u8g2.setDrawColor(0);
    g_u8g2.drawBox(x, 22, bw, 20);
    g_u8g2.setDrawColor(1);
    g_u8g2.drawFrame(x, 22, bw, 20);
    g_u8g2.drawFrame(x + 1, 23, bw - 2, 18);
    g_u8g2.drawUTF8((128 - w) / 2, 36, m_toast_text);
}

// ---- Screensaver themes (all full-screen, ~16 fps) ----
namespace {
    // Stars: points flying toward the viewer
    constexpr int kStars = 48;
    float g_star[kStars][3];
    // Rain: falling streaks with a splash at the bottom
    constexpr int kDrops = 28;
    float g_drop[kDrops][3]; // x, y, speed
    // Lightning bolt on the rain screensaver: jagged line from the top (+ one branch)
    constexpr int kBoltPts = 9;
    int8_t g_bolt_x[kBoltPts], g_bolt_y[kBoltPts], g_branch_x[4], g_branch_y[4];
    uint32_t g_bolt_t0 = 0, g_bolt_next = 0;
    // Life: 64 x 32 cells of 2 x 2 px
    constexpr int kLifeW = 64, kLifeH = 32;
    uint8_t g_life[kLifeH][kLifeW];
    uint8_t g_life_next[kLifeH][kLifeW];
    uint16_t g_life_same = 0; // generations without a population change
    uint16_t g_life_pop = 0;

    // Matrix: 16 columns, each a stream of katakana / digits (U8g2 b10 Japanese font,
    // 8 x 10 px cells) that scrolls down pixel by pixel, head first
    constexpr int kMxCols = 16, kMxMaxTail = 16;
    constexpr int kMxCellW = 8, kMxCellH = 10;
    uint16_t g_mx_char[kMxMaxTail][kMxCols]; // per stream: [0] = head, then the trail
    float g_mx_head[kMxCols];  // y of the head cell's bottom edge, px (can be off screen)
    float g_mx_speed[kMxCols]; // px per frame
    uint8_t g_mx_tail[kMxCols]; // characters in the stream
    // Snow: flakes with a sideways sway, piling up on the ground
    constexpr int kFlakes = 40;
    float g_flake[kFlakes][4]; // x, y, speed, sway phase
    uint8_t g_snow_ground[128]; // snow height per column

    // Eyes: two rounded eyes with expressions, blinking and glancing around.
    // Each expression is a set of shape parameters; the drawn eyes ease toward them.
    struct EyeShape {
        float w, h;    // eye size
        float slant;   // top lid slant: > 0 angry (inner corner lower), < 0 sad (outer corner lower)
        float happy;   // 0..1: bottom carved away in an arc (smiling eyes)
        float lid_l;   // 0..1: upper lid closed, left eye
        float lid_r;   // 0..1: upper lid closed, right eye
        float ox, oy;  // gaze offset
    };
    const EyeShape kExpressions[] = {
        {30, 34, 0, 0, 0, 0, 0, 0},       // neutral
        {30, 32, 0, 0.55f, 0, 0, 0, -2},  // happy
        {28, 30, -9, 0, 0.1f, 0.1f, 0, 4}, // sad
        {30, 28, 11, 0, 0.05f, 0.05f, 0, 0}, // angry
        {34, 40, 0, 0, 0, 0, 0, -2},      // surprised
        {30, 34, 0, 0, 0.55f, 0.55f, 0, 3}, // sleepy
        {30, 34, 0, 0, 0.05f, 0.5f, 6, 0}, // suspicious (one eye squints)
    };
    constexpr int kExpressionCount = sizeof(kExpressions) / sizeof(kExpressions[0]);
    EyeShape g_eye_cur = kExpressions[0];
    EyeShape g_eye_target = kExpressions[0];
    uint32_t g_eye_next_change_ms = 0;
    uint32_t g_eye_next_blink_ms = 0;
    uint32_t g_eye_blink_start_ms = 0;

    void eye_draw(int cx, int cy, const EyeShape& e, float lid, bool left, float blink)
    {
        const int w = static_cast<int>(e.w + 0.5f);
        int h = static_cast<int>(e.h * blink + 0.5f);
        if (h < 2) {
            h = 2;
        }
        const int x = cx - w / 2 + static_cast<int>(e.ox);
        const int y = cy - h / 2 + static_cast<int>(e.oy);
        const int r = h >= 12 ? 6 : h / 2;
        g_u8g2.drawRBox(x, y, w, h, r > 0 ? r : 0);
        g_u8g2.setDrawColor(0);
        // Upper lid closed partway
        const int lid_h = static_cast<int>(lid * h + 0.5f);
        if (lid_h > 0) {
            g_u8g2.drawBox(x, y, w, lid_h);
        }
        // Slanted lid: angry / sad
        const int s = static_cast<int>(fabsf(e.slant) * blink + 0.5f);
        if (s > 0) {
            const int inner = left ? x + w : x - 1;
            const int outer = left ? x - 1 : x + w;
            const int low = e.slant > 0 ? inner : outer; // the corner that comes down
            const int high = e.slant > 0 ? outer : inner;
            g_u8g2.drawTriangle(low, y - 1 + lid_h, high, y - 1 + lid_h, low, y + lid_h + s);
            g_u8g2.drawBox(x, y - 1, w, lid_h + 1);
        }
        // Smiling eyes: bottom carved in an arc
        if (e.happy > 0.02f) {
            const int ry = static_cast<int>(e.happy * h * 1.3f + 0.5f);
            g_u8g2.drawFilledEllipse(x + w / 2, y + h + 2, w / 2 + 4, ry);
        }
        g_u8g2.setDrawColor(1);
    }

    // Mirrors one cell of the frame buffer left-right (the film's characters are mirrored)
    void mx_mirror_cell(int x, int top, int w, int h)
    {
        uint8_t* buf = g_u8g2.getBufferPtr();
        for (int y = top; y < top + h && y < 64; ++y) {
            if (y < 0) {
                continue;
            }
            const uint8_t bit = static_cast<uint8_t>(1u << (y & 7));
            uint8_t* row = buf + (y >> 3) * 128;
            for (int i = 0; i < w / 2; ++i) {
                const int a = x + i, b = x + w - 1 - i;
                if (a < 0 || b > 127) {
                    continue;
                }
                const bool pa = row[a] & bit, pb = row[b] & bit;
                row[a] = pb ? static_cast<uint8_t>(row[a] | bit) : static_cast<uint8_t>(row[a] & ~bit);
                row[b] = pa ? static_cast<uint8_t>(row[b] | bit) : static_cast<uint8_t>(row[b] & ~bit);
            }
        }
    }

    // Santa for the snow theme: a tiny sleigh with two galloping reindeer crossing the sky
    // now and then, far in the background (drawn behind the tree and the snow)
    bool g_santa_active = false;
    float g_santa_x = 0, g_santa_y = 0;
    int8_t g_santa_dir = 1; // +1 = flying right
    uint32_t g_santa_next_ms = 0;

    void santa_px(int lx, int ly)
    {
        // local coordinates face +x; mirrored when flying left
        const int x = static_cast<int>(g_santa_x) + (g_santa_dir > 0 ? lx : -lx);
        g_u8g2.drawPixel(x, static_cast<int>(g_santa_y) + ly);
    }

    void draw_santa(uint32_t now)
    {
        if (!g_santa_active) {
            if (static_cast<int32_t>(now - g_santa_next_ms) >= 0) {
                g_santa_active = true;
                g_santa_dir = random(2) ? 1 : -1;
                g_santa_x = g_santa_dir > 0 ? -26.0f : 153.0f;
                g_santa_y = static_cast<float>(random(4, 15));
            }
            return;
        }
        g_santa_x += g_santa_dir * 0.6f;
        const float bob = sinf(now * 0.004f);
        const float base_y = g_santa_y;
        g_santa_y = base_y + bob * 0.6f;
        // Sleigh: raised back, body, curled runner; Santa sits in it
        for (int ly = 0; ly <= 3; ++ly) {
            santa_px(1, ly);
        }
        for (int lx = 2; lx <= 7; ++lx) {
            santa_px(lx, 2);
            santa_px(lx, 3);
        }
        for (int lx = 0; lx <= 8; ++lx) {
            santa_px(lx, 5);
        }
        santa_px(9, 4);
        santa_px(4, 0);
        santa_px(5, 0);
        santa_px(4, 1);
        santa_px(5, 1);
        // Reins to the reindeer
        for (int lx = 8; lx <= 11; lx += 2) {
            santa_px(lx, 1);
        }
        // Two reindeer, legs alternating (gallop)
        const bool step = (now / 150) & 1;
        for (int k = 0; k < 2; ++k) {
            const int bx = 12 + k * 8;
            for (int lx = bx; lx < bx + 4; ++lx) {
                santa_px(lx, 2);
                santa_px(lx, 3);
            }
            santa_px(bx + 4, 1); // neck
            santa_px(bx + 5, 0); // head
            santa_px(bx + 4, -1); // antlers
            santa_px(bx + 6, -1);
            santa_px(step ? bx : bx + 1, 4); // legs
            santa_px(step ? bx + 3 : bx + 2, 4);
        }
        g_santa_y = base_y;
        // Gone past the far edge: wait a random while for the next pass
        if ((g_santa_dir > 0 && g_santa_x > 128.0f + 27.0f) || (g_santa_dir < 0 && g_santa_x < -27.0f)) {
            g_santa_active = false;
            g_santa_next_ms = now + 15000 + random(30000);
        }
    }

    // Christmas tree for the snow theme: three filled tiers, trunk, a twinkling star and
    // ornaments (dark dots) blinking at their own rhythms
    void draw_xmas_tree(int cx, uint32_t now)
    {
        struct Tier {
            int apex, base, half;
        };
        static const Tier kTiers[3] = {{26, 54, 18}, {16, 42, 14}, {9, 30, 10}};
        g_u8g2.drawBox(cx - 2, 54, 5, 9); // trunk
        for (int i = 0; i < 3; ++i) {
            const Tier& t = kTiers[i];
            g_u8g2.drawTriangle(cx, t.apex, cx - t.half, t.base, cx + t.half, t.base);
            if (i > 0) {
                // Dark line under the upper tier's edge, so the tiers stand apart
                g_u8g2.setDrawColor(0);
                g_u8g2.drawHLine(cx - t.half, t.base + 1, 2 * t.half + 1);
                g_u8g2.setDrawColor(1);
            }
        }
        // Ornaments: dark 2 x 2 dots that switch on and off, each with its own period
        static const int8_t kBalls[][2] = {{1, 17}, {-5, 25}, {4, 26}, {-8, 37}, {1, 34}, {8, 38}, {-9, 47}, {6, 46}, {-13, 51}, {-2, 50}, {12, 51}};
        g_u8g2.setDrawColor(0);
        for (unsigned i = 0; i < sizeof(kBalls) / sizeof(kBalls[0]); ++i) {
            const uint32_t period = 380 + i * 97;
            if (((now + i * 211) / period) % 3 != 0) { // on two thirds of the time
                g_u8g2.drawBox(cx + kBalls[i][0], kBalls[i][1], 2, 2);
            }
        }
        g_u8g2.setDrawColor(1);
        // Star on top: alternates between "+" and "x" shapes
        const int sy = 5;
        g_u8g2.drawPixel(cx, sy);
        if ((now / 450) & 1) {
            g_u8g2.drawHLine(cx - 3, sy, 7);
            g_u8g2.drawVLine(cx, sy - 3, 7);
        }
        else {
            g_u8g2.drawLine(cx - 2, sy - 2, cx + 2, sy + 2);
            g_u8g2.drawLine(cx - 2, sy + 2, cx + 2, sy - 2);
            g_u8g2.drawHLine(cx - 1, sy, 3);
            g_u8g2.drawVLine(cx, sy - 1, 3);
        }
    }

    uint16_t mx_random_char()
    {
        const long r = random(100);
        if (r < 10) {
            return static_cast<uint16_t>('0' + random(10));
        }
        if (r < 25) {
            return static_cast<uint16_t>('A' + random(26));
        }
        if (r < 30) {
            static const char kSigns[] = "<>*:=+-\"|";
            return static_cast<uint16_t>(kSigns[random(sizeof(kSigns) - 1)]);
        }
        return static_cast<uint16_t>(0x30A2 + random(0x30F3 - 0x30A2 + 1)); // katakana ア..ン
    }

    void mx_column_reset(int c, bool anywhere)
    {
        g_mx_head[c] = anywhere ? static_cast<float>(random(0, 160)) : static_cast<float>(-random(0, 30));
        g_mx_speed[c] = 0.8f + random(100) * 0.012f; // 0.8..2 px per frame
        g_mx_tail[c] = static_cast<uint8_t>(random(7, kMxMaxTail + 1)); // long streams fill the column
        for (int k = 0; k < kMxMaxTail; ++k) {
            g_mx_char[k][c] = mx_random_char();
        }
    }

    float frand(float lo, float hi)
    {
        return lo + (hi - lo) * static_cast<float>(random(10000)) / 10000.0f;
    }

    void star_reset(int i, bool far_away)
    {
        g_star[i][0] = frand(-1.0f, 1.0f);
        g_star[i][1] = frand(-1.0f, 1.0f);
        g_star[i][2] = far_away ? 1.0f : frand(0.05f, 1.0f);
    }

    void drop_reset(int i, bool top)
    {
        g_drop[i][0] = static_cast<float>(random(128));
        g_drop[i][1] = top ? frand(-20.0f, 0.0f) : frand(0.0f, 63.0f);
        g_drop[i][2] = frand(1.5f, 3.5f);
    }

    void life_seed()
    {
        for (int y = 0; y < kLifeH; ++y) {
            for (int x = 0; x < kLifeW; ++x) {
                g_life[y][x] = random(100) < 30 ? 1 : 0;
            }
        }
        g_life_same = 0;
        g_life_pop = 0;
    }

    void life_step()
    {
        uint16_t pop = 0;
        for (int y = 0; y < kLifeH; ++y) {
            for (int x = 0; x < kLifeW; ++x) {
                int n = 0;
                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        if (dx || dy) {
                            n += g_life[(y + dy + kLifeH) % kLifeH][(x + dx + kLifeW) % kLifeW]; // wraps around
                        }
                    }
                }
                const uint8_t alive = g_life[y][x] ? (n == 2 || n == 3) : (n == 3);
                g_life_next[y][x] = alive;
                pop += alive;
            }
        }
        memcpy(g_life, g_life_next, sizeof(g_life));
        // Stalled (still life / blinkers) or dying out: start a new colony
        g_life_same = (pop == g_life_pop || (pop > g_life_pop ? pop - g_life_pop : g_life_pop - pop) <= 2) ? g_life_same + 1 : 0;
        g_life_pop = pop;
        if (pop < 20 || g_life_same > 60) {
            life_seed();
        }
    }
} // namespace

void OledDisplay::drawSaverFrame(uint32_t now)
{
    const float ts = now * 0.001f;
    if (!m_saver_init) {
        m_saver_init = true;
        randomSeed(rp2040.hwrand32()); // hardware random generator: every screensaver run differs
        m_saver_frames = 0;
        for (int i = 0; i < kStars; ++i) {
            star_reset(i, false);
        }
        for (int i = 0; i < kDrops; ++i) {
            drop_reset(i, false);
        }
        life_seed();
        for (int c = 0; c < kMxCols; ++c) {
            mx_column_reset(c, true);
        }
        for (int i = 0; i < kFlakes; ++i) {
            g_flake[i][0] = frand(0.0f, 127.0f);
            g_flake[i][1] = frand(-64.0f, 63.0f);
            g_flake[i][2] = frand(0.25f, 0.8f);
            g_flake[i][3] = frand(0.0f, 6.28f);
        }
        memset(g_snow_ground, 0, sizeof(g_snow_ground));
        g_santa_active = false;
        g_santa_next_ms = now + 3000 + random(9000);
    }
    ++m_saver_frames;
    g_u8g2.clearBuffer();
    switch (m_saver_theme) {
        case SAVER_STARS: {
            // last seconds before sleep: jump to light speed (streaks toward the center)
            const float hk = hyper_factor(now);
            const float speed = 0.018f + 0.15f * powf(hk, 2.2f);
            for (int i = 0; i < kStars; ++i) {
                float* st = g_star[i];
                st[2] -= speed;
                const int x = 64 + static_cast<int>(st[0] / st[2] * 48.0f);
                const int y = 32 + static_cast<int>(st[1] / st[2] * 26.0f);
                if (st[2] <= 0.02f || x < 0 || x > 127 || y < 0 || y > 63) {
                    star_reset(i, true);
                    continue;
                }
                if (hk > 0.05f) {
                    const float zt = st[2] + speed * 4.0f;
                    g_u8g2.drawLine(64 + static_cast<int>(st[0] / zt * 48.0f), 32 + static_cast<int>(st[1] / zt * 26.0f), x, y);
                }
                g_u8g2.drawPixel(x, y);
                if (st[2] < 0.3f) { // close: bigger
                    g_u8g2.drawPixel(x + 1, y);
                    g_u8g2.drawPixel(x, y + 1);
                    g_u8g2.drawPixel(x + 1, y + 1);
                }
            }
            break;
        }
        case SAVER_RAIN: {
            // random lightning every 8-25 s: on 60 ms, off 70 ms, on again ~300 ms
            if (g_bolt_next == 0 || now - g_bolt_t0 > 60000u) {
                g_bolt_next = now + 4000 + random(8000);
                g_bolt_t0 = now - 1000;
            }
            if (static_cast<int32_t>(now - g_bolt_next) >= 0) {
                g_bolt_t0 = now;
                g_bolt_next = now + 8000 + random(17000);
                int x = 20 + random(88);
                const int y1 = 40 + random(22);
                for (int i = 0; i < kBoltPts; ++i) {
                    g_bolt_x[i] = static_cast<int8_t>(x < 1 ? 1 : (x > 126 ? 126 : x));
                    g_bolt_y[i] = static_cast<int8_t>(i * y1 / (kBoltPts - 1));
                    x += static_cast<int>(random(11)) - 5;
                }
                const int at = 2 + random(3);
                const int side = random(2) ? 1 : -1;
                int bx = g_bolt_x[at], by = g_bolt_y[at];
                for (int i = 0; i < 4; ++i) {
                    g_branch_x[i] = static_cast<int8_t>(bx < 0 ? 0 : (bx > 127 ? 127 : bx));
                    g_branch_y[i] = static_cast<int8_t>(by);
                    bx += side * (2 + static_cast<int>(random(5)));
                    by += 3 + static_cast<int>(random(3));
                }
            }
            const uint32_t bt = now - g_bolt_t0;
            if (bt < 60 || (bt >= 130 && bt < 430)) {
                for (int i = 0; i + 1 < kBoltPts; ++i) {
                    g_u8g2.drawLine(g_bolt_x[i], g_bolt_y[i], g_bolt_x[i + 1], g_bolt_y[i + 1]);
                    g_u8g2.drawLine(g_bolt_x[i] + 1, g_bolt_y[i], g_bolt_x[i + 1] + 1, g_bolt_y[i + 1]);
                }
                for (int i = 0; i + 1 < 4; ++i) {
                    g_u8g2.drawLine(g_branch_x[i], g_branch_y[i], g_branch_x[i + 1], g_branch_y[i + 1]);
                }
            }
            for (int i = 0; i < kDrops; ++i) {
                float* d = g_drop[i];
                d[1] += d[2];
                const int x = static_cast<int>(d[0]);
                const int len = static_cast<int>(d[2] * 2.0f);
                const int y = static_cast<int>(d[1]);
                if (y - len > 63) {
                    drop_reset(i, true);
                    continue;
                }
                if (y >= 61) {
                    // splash
                    g_u8g2.drawPixel(x - 2, 62);
                    g_u8g2.drawPixel(x + 2, 62);
                    g_u8g2.drawPixel(x - 1, 61);
                    g_u8g2.drawPixel(x + 1, 61);
                }
                else {
                    g_u8g2.drawVLine(x, y - len, len);
                }
            }
            break;
        }
        case SAVER_LIFE: {
            if ((m_saver_frames & 1) == 0) {
                life_step(); // ~8 generations per second
            }
            for (int y = 0; y < kLifeH; ++y) {
                for (int x = 0; x < kLifeW; ++x) {
                    if (g_life[y][x]) {
                        g_u8g2.drawBox(x * 2, y * 2, 2, 2);
                    }
                }
            }
            break;
        }
        case SAVER_LISSAJOUS: {
            // Frequency ratio drifts slowly, phase keeps turning
            const float a = 3.0f;
            const float b = 2.0f + 0.5f * (1.0f + sinf(ts * 0.07f));
            const float ph = ts * 0.6f;
            int px = -1, py = -1;
            for (int i = 0; i <= 240; ++i) {
                const float t = i * (2.0f * 3.14159265f / 240.0f) * 2.0f;
                const int x = 64 + static_cast<int>(lroundf(60.0f * sinf(a * t + ph)));
                const int y = 32 + static_cast<int>(lroundf(29.0f * sinf(b * t)));
                if (px >= 0) {
                    g_u8g2.drawLine(px, py, x, y);
                }
                px = x;
                py = y;
            }
            break;
        }
        case SAVER_MATRIX: {
            // Motion is timed by the real frame interval
            static uint32_t s_last_ms = 0;
            const uint32_t dt_ms = s_last_ms && now - s_last_ms < 100 ? now - s_last_ms : 40;
            s_last_ms = now;
            const float adv = dt_ms / 40.0f; // speeds are per 40 ms
            g_u8g2.setFont(u8g2_font_b10_t_japanese1);
            g_u8g2.setFontMode(1);
            for (int c = 0; c < kMxCols; ++c) {
                g_mx_head[c] += g_mx_speed[c] * adv;
                const int head = static_cast<int>(g_mx_head[c]);
                if (head - g_mx_tail[c] * kMxCellH > 64) {
                    mx_column_reset(c, false); // whole stream left the screen
                    continue;
                }
                for (int k = 0; k < g_mx_tail[c]; ++k) {
                    const int top = head - (k + 1) * kMxCellH;
                    if (top >= 64 || top + kMxCellH <= 0) {
                        continue;
                    }
                    if (random(1000) < static_cast<long>(40 * adv)) {
                        g_mx_char[k][c] = mx_random_char(); // characters keep changing (~4 % per 40 ms)
                    }
                    const uint16_t ch = g_mx_char[k][c];
                    const int x = c * kMxCellW, base = top + 9;
                    g_u8g2.drawGlyph(x, base, ch);
                    if (k == 0) {
                        g_u8g2.drawGlyph(x + 1, base, ch); // head: bold = brightest
                    }
                    mx_mirror_cell(x, top, kMxCellW, kMxCellH);
                    // No fading: the 1-bit panel has no per-pixel brightness, and both a
                    // checkerboard and flicker looked like a broken screen
                }
            }
            break;
        }
        case SAVER_SNOW: {
            draw_santa(now);          // far away: behind the tree and the snow
            draw_xmas_tree(100, now); // behind the falling snow; the snowbank covers its foot
            for (int i = 0; i < kFlakes; ++i) {
                float* f = g_flake[i];
                f[1] += f[2];
                f[3] += 0.08f;
                const int x = static_cast<int>(f[0] + sinf(f[3]) * 2.0f) & 127;
                const int y = static_cast<int>(f[1]);
                const int ground = 63 - g_snow_ground[x];
                if (y >= ground) {
                    // Lands: the pile grows (and spreads a little to the neighbors)
                    if (g_snow_ground[x] < 14) {
                        ++g_snow_ground[x];
                    }
                    const int l = (x + 127) & 127, r = (x + 1) & 127;
                    if (g_snow_ground[l] + 1 < g_snow_ground[x]) {
                        ++g_snow_ground[l];
                    }
                    if (g_snow_ground[r] + 1 < g_snow_ground[x]) {
                        ++g_snow_ground[r];
                    }
                    f[0] = frand(0.0f, 127.0f);
                    f[1] = frand(-10.0f, 0.0f);
                    continue;
                }
                if (y >= 0) {
                    g_u8g2.drawPixel(x, y);
                    if (f[2] > 0.6f) { // nearer flakes are bigger
                        g_u8g2.drawPixel(x + 1, y);
                        g_u8g2.drawPixel(x, y + 1);
                        g_u8g2.drawPixel(x + 1, y + 1);
                    }
                }
            }
            // Ground; when the pile gets high it melts back down slowly
            int total = 0;
            for (int x = 0; x < 128; ++x) {
                total += g_snow_ground[x];
                if (g_snow_ground[x]) {
                    g_u8g2.drawVLine(x, 64 - g_snow_ground[x], g_snow_ground[x]);
                }
            }
            if (total > 128 * 10 && (m_saver_frames & 7) == 0) {
                for (int x = 0; x < 128; ++x) {
                    if (g_snow_ground[x]) {
                        --g_snow_ground[x];
                    }
                }
            }
            break;
        }
        case SAVER_EYES: {
            // New expression / gaze every few seconds, blink every few seconds
            if (static_cast<int32_t>(now - g_eye_next_change_ms) >= 0) {
                g_eye_target = kExpressions[random(kExpressionCount)];
                if (random(3) > 0) { // look somewhere
                    g_eye_target.ox += frand(-12.0f, 12.0f);
                    g_eye_target.oy += frand(-6.0f, 6.0f);
                }
                g_eye_next_change_ms = now + 1500 + random(3500);
            }
            if (static_cast<int32_t>(now - g_eye_next_blink_ms) >= 0) {
                g_eye_blink_start_ms = now;
                g_eye_next_blink_ms = now + 2500 + random(4000);
            }
            // Ease toward the target expression
            float* cur = &g_eye_cur.w;
            const float* tgt = &g_eye_target.w;
            for (int i = 0; i < 8; ++i) {
                cur[i] += (tgt[i] - cur[i]) * 0.25f;
            }
            // Blink: close and open over ~180 ms
            float blink = 1.0f;
            const uint32_t bt = now - g_eye_blink_start_ms;
            if (bt < 180) {
                const float p = bt / 180.0f;
                blink = fabsf(1.0f - 2.0f * p);
                blink = blink < 0.06f ? 0.06f : blink;
            }
            eye_draw(38, 32, g_eye_cur, g_eye_cur.lid_l, true, blink);
            eye_draw(90, 32, g_eye_cur, g_eye_cur.lid_r, false, blink);
            break;
        }
        case SAVER_TESSERACT: {
            // 4D hypercube rotating in the XW and ZW planes, projected 4D -> 3D -> 2D
            const float c1 = cosf(ts * 0.55f), s1 = sinf(ts * 0.55f);
            const float c2 = cosf(ts * 0.37f), s2 = sinf(ts * 0.37f);
            const float c3 = cosf(ts * 0.23f + 0.5f), s3 = sinf(ts * 0.23f + 0.5f);
            int16_t px[16], py[16];
            for (int v = 0; v < 16; ++v) {
                float x = (v & 1) ? 1.0f : -1.0f, y = (v & 2) ? 1.0f : -1.0f;
                float z = (v & 4) ? 1.0f : -1.0f, w = (v & 8) ? 1.0f : -1.0f;
                float t = x * c1 - w * s1;
                w = x * s1 + w * c1;
                x = t;
                t = z * c2 - w * s2;
                w = z * s2 + w * c2;
                z = t;
                t = y * c3 - z * s3;
                z = y * s3 + z * c3;
                y = t;
                const float k = 3.5f / (3.5f - w) * 12.5f * (8.0f / (8.0f + z));
                px[v] = static_cast<int16_t>(lroundf(64.0f + x * k));
                py[v] = static_cast<int16_t>(lroundf(32.0f + y * k));
            }
            for (int a = 0; a < 16; ++a) {
                for (int bit = 1; bit < 16; bit <<= 1) {
                    if (a & bit) continue;
                    g_u8g2.drawLine(px[a], py[a], px[a | bit], py[a | bit]);
                }
            }
            break;
        }
        case SAVER_TEXT: {
            g_u8g2.setFont(kFontLarge); // 10x20, Latin + Cyrillic
            g_u8g2.setFontMode(1);
            const char* text = m_saver_text;
            const float w = static_cast<float>(g_u8g2.getUTF8Width(text));
            m_saver_x += m_saver_vx * 1.2f;
            m_saver_y += m_saver_vy * 1.2f;
            if (m_saver_x < 0 || m_saver_x > 127 - w) {
                m_saver_vx = -m_saver_vx;
                m_saver_x = clamp_f(m_saver_x, 0, 127 - w);
            }
            if (m_saver_y < 15 || m_saver_y > 59) { // baseline: 15 px ascent, 4 px descent
                m_saver_vy = -m_saver_vy;
                m_saver_y = clamp_f(m_saver_y, 15, 59);
            }
            g_u8g2.drawUTF8(static_cast<int>(m_saver_x), static_cast<int>(m_saver_y), text);
            break;
        }
        default: {
            // A small rotating cube drifting around and bouncing off the edges
            constexpr float kR = 10.0f;
            m_saver_x += m_saver_vx;
            m_saver_y += m_saver_vy;
            if (m_saver_x < kR || m_saver_x > 127 - kR) {
                m_saver_vx = -m_saver_vx;
                m_saver_x = clamp_f(m_saver_x, kR, 127 - kR);
            }
            if (m_saver_y < kR || m_saver_y > 63 - kR) {
                m_saver_vy = -m_saver_vy;
                m_saver_y = clamp_f(m_saver_y, kR, 63 - kR);
            }
            int16_t x[8], y[8];
            project_cube(m_saver_x, m_saver_y, 5.0f, ts * 0.9f, ts * 0.6f + 0.4f, x, y);
            draw_cube_edges(x, y);
            break;
        }
    }
    g_u8g2.sendBuffer();
}

void OledDisplay::drawCrtOffFrame(uint32_t t)
{
    // Snapshot is in the controller's page layout: byte = page * 128 + x, bit = y % 8
    auto src = [this](int x, int y) -> bool {
        return (m_crt_snapshot[(y >> 3) * 128 + x] >> (y & 7)) & 1;
    };
    g_u8g2.clearBuffer();
    if (t < kCrtCollapseMs) {
        // Picture squashes vertically into the center line and gets brighter
        const float p = progress(t, 0, kCrtCollapseMs);
        const int h = static_cast<int>(lroundf(64.0f * (1.0f - p * p)));
        if (h <= 3) {
            g_u8g2.drawBox(0, 32 - (h + 1) / 2, 128, h < 1 ? 1 : h);
        }
        else {
            const int top = 32 - h / 2;
            for (int y = 0; y < h; ++y) {
                const int sy = y * 64 / h;
                for (int x = 0; x < 128; ++x) {
                    if (src(x, sy)) {
                        g_u8g2.drawPixel(x, top + y);
                    }
                }
            }
            // Bright bands closing in from top and bottom
            g_u8g2.drawHLine(0, top, 128);
            g_u8g2.drawHLine(0, top + h - 1, 128);
        }
    }
    else if (t < kCrtLineMs) {
        // White line shrinks horizontally to the center (2 px thick, then 1)
        const float p = ease_in_out(progress(t, kCrtCollapseMs, kCrtLineMs));
        int w = static_cast<int>(lroundf(128.0f * (1.0f - p)));
        if (w < 3) {
            w = 3;
        }
        g_u8g2.drawHLine(64 - w / 2, 32, w);
        if (p < 0.5f) {
            g_u8g2.drawHLine(64 - w / 2, 31, w);
        }
    }
    else if (t < kCrtDotMs) {
        g_u8g2.drawDisc(64, 32, 2);
    }
    else {
        // Glowing dot slowly dies out
        const float p = progress(t, kCrtDotMs, kCrtTotalMs);
        if (p < 0.45f) {
            g_u8g2.drawDisc(64, 32, 1);
        }
        else if (p < 0.85f) {
            g_u8g2.drawPixel(64, 32);
        }
        else if (((t / kAnimFrameMs) & 1) == 0) {
            g_u8g2.drawPixel(64, 32); // last flicker
        }
    }
    g_u8g2.sendBuffer();
}
