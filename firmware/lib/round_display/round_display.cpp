#include "round_display.h"

#include "config.h"

#if ROUND_LCD_ENABLED

#include <Arduino_GFX.h>
#include <initializer_list>
#include <math.h>
#include <string.h>

#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/pwm.h"
#include "hardware/spi.h"

#include "games.h"
#include "round_doom.h"
#include "round_gfx.h"
#include "round_home.h"
#include "round_saver.h"

U8G2* round_game_u8g2(); // round_game_buffer.cpp (the game's 1-bit picture, not shown here)

using namespace rgfx;

namespace {
    constexpr uint8_t kPinSck = 10;  // D17
    constexpr uint8_t kPinMosi = 11; // D15
    constexpr uint8_t kPinCs = 9;    // D18
    constexpr uint8_t kPinDc = 12;   // D16
    constexpr uint8_t kPinRst = 16;  // D14
    constexpr uint8_t kPinBl = 17;   // D13 (PWM slice 0 B)
    constexpr uint16_t kPwmWrap = 1023;

    constexpr uint32_t kTransMs = 230;     // menu iris open / close
    constexpr uint32_t kSweepMs = 300;     // horizontal slide between menu screens
    constexpr uint32_t kArrowFadeMs = 220; // editor twist arrow fading out / in at the range ends
    constexpr float kCheckDrawMs = 260.0f;  // list check mark drawn / erased along its path
    constexpr uint32_t kCalMarkDelayMs = 120, kCalMarkMs = 420; // calibration result check / cross
    constexpr float kArcEaseMs = 70.0f;    // editor range arc: time constant of its glide to a new value
    constexpr uint32_t kMenuMoveMs = 140;  // list wheel scroll
    constexpr uint32_t kHelpDelayMs = 1200;
    constexpr uint32_t kToastInMs = 420, kToastOutMs = 300; // toast slides up from below / back down
    constexpr float kToastTension = 2.0f;                    // overshoot of the slide (Android's default)
    constexpr float kToastTravel = 150.0f;                   // px below the rest position = off screen

    // Overshoot interpolator: 0 -> past 1 -> settles at 1 (t = 0..1)
    float overshoot(float t)
    {
        t -= 1.0f;
        return t * t * ((kToastTension + 1.0f) * t + kToastTension) + 1.0f;
    }
    constexpr uint32_t kBootMs = 3300;
    constexpr int kMaxItems = 16;
    constexpr int kMaxInfo = 24;

    // ------------------------------------------------------------------ panel / SPI / DMA

    // Init sequence from Waveshare's LCD_1in28 example: {cmd, n, data...}, ends with 0xFF 0xFF
    const uint8_t kInit[] = {
        0xEF, 0, 0xEB, 1, 0x14, 0xFE, 0, 0xEF, 0, 0xEB, 1, 0x14,
        0x84, 1, 0x40, 0x85, 1, 0xFF, 0x86, 1, 0xFF, 0x87, 1, 0xFF, 0x88, 1, 0x0A,
        0x89, 1, 0x21, 0x8A, 1, 0x00, 0x8B, 1, 0x80, 0x8C, 1, 0x01, 0x8D, 1, 0x01,
        0x8E, 1, 0xFF, 0x8F, 1, 0xFF, 0xB6, 2, 0x00, 0x20,
        0x36, 1, 0x08, // MADCTL: BGR, no rotation (image top = opposite the flex tab, verified)
        0x3A, 1, 0x05, // 16 bit/pixel
        0x90, 4, 0x08, 0x08, 0x08, 0x08, 0xBD, 1, 0x06, 0xBC, 1, 0x00,
        0xFF, 3, 0x60, 0x01, 0x04, 0xC3, 1, 0x13, 0xC4, 1, 0x13, 0xC9, 1, 0x22,
        0xBE, 1, 0x11, 0xE1, 2, 0x10, 0x0E, 0xDF, 3, 0x21, 0x0C, 0x02,
        0xF0, 6, 0x45, 0x09, 0x08, 0x08, 0x26, 0x2A, 0xF1, 6, 0x43, 0x70, 0x72, 0x36, 0x37, 0x6F,
        0xF2, 6, 0x45, 0x09, 0x08, 0x08, 0x26, 0x2A, 0xF3, 6, 0x43, 0x70, 0x72, 0x36, 0x37, 0x6F,
        0xED, 2, 0x1B, 0x0B, 0xAE, 1, 0x77, 0xCD, 1, 0x63,
        0x70, 9, 0x07, 0x07, 0x04, 0x0E, 0x0F, 0x09, 0x07, 0x08, 0x03, 0xE8, 1, 0x34,
        0x62, 12, 0x18, 0x0D, 0x71, 0xED, 0x70, 0x70, 0x18, 0x0F, 0x71, 0xEF, 0x70, 0x70,
        0x63, 12, 0x18, 0x11, 0x71, 0xF1, 0x70, 0x70, 0x18, 0x13, 0x71, 0xF3, 0x70, 0x70,
        0x64, 7, 0x28, 0x29, 0xF1, 0x01, 0xF1, 0x00, 0x07,
        0x66, 10, 0x3C, 0x00, 0xCD, 0x67, 0x45, 0x45, 0x10, 0x00, 0x00, 0x00,
        0x67, 10, 0x00, 0x3C, 0x00, 0x00, 0x00, 0x01, 0x54, 0x10, 0x32, 0x98,
        0x74, 7, 0x10, 0x85, 0x80, 0x00, 0x00, 0x4E, 0x00, 0x98, 2, 0x3E, 0x07,
        0x35, 0, // tearing effect line on
        0x21, 0, // display inversion on (this panel needs it for correct colors)
        0xFF, 0xFF,
    };

    int g_dma = -1;
    dma_channel_config g_dma_cfg;
    bool g_tx_open = false;
    uint16_t g_buf[2][kW * kBandH] __attribute__((aligned(4)));
    // Buffers: one may be in flight (DMA), the next band renders into the other one. A band
    // whose pixels equal what the panel already shows (hash) is not sent again.
    int8_t g_tx_buf = -1;    // buffer the DMA reads (-1 = none)
    int8_t g_ready_buf = -1; // buffer of the rendered band waiting for the DMA
    uint32_t g_band_hash[6];
    // Static layer of the home view (tracks, ticks, labels, speed), whole screen, per band
    // tagged with the round_home::static_sig() it was drawn for
    uint16_t g_static[kW * kH] __attribute__((aligned(4)));
    uint32_t g_static_sig[6] = {0};
    bool g_band_known[6] = {false};

    uint32_t __not_in_flash_func(band_hash)(const uint16_t* b)
    {
        const uint32_t* w = reinterpret_cast<const uint32_t*>(b);
        uint32_t h1 = 2166136261u, h2 = 0x9E3779B9u;
        for (int i = 0; i < kW * kBandH / 2; i += 2) {
            h1 = (h1 ^ w[i]) * 16777619u;
            h2 = (h2 ^ w[i + 1]) * 0x85EBCA6Bu;
        }
        return h1 ^ (h2 * 31u + (h2 >> 15));
    }
    void forget_bands()
    {
        for (bool& k : g_band_known) k = false;
    }

    // Statistics for #STATE (1 s windows)
    struct {
        uint32_t win_ms, frames, sent, skipped, render_sum, render_n, render_max, frame_sum;
        uint32_t frame_start_us;
        uint16_t fps, sent_s, skipped_s, render_avg, render_max_s, frame_avg;
    } g_st = {};

    void lcd_cmd(uint8_t c, const uint8_t* data = nullptr, size_t len = 0)
    {
        gpio_put(kPinCs, 0);
        gpio_put(kPinDc, 0);
        spi_write_blocking(spi1, &c, 1);
        if (len) {
            gpio_put(kPinDc, 1);
            spi_write_blocking(spi1, data, len);
        }
        gpio_put(kPinCs, 1);
    }

    bool tx_idle() { return !g_tx_open || (!dma_channel_is_busy(g_dma) && !spi_is_busy(spi1)); }

    void tx_end() // close a finished band transfer: CS up, back to 8-bit commands
    {
        if (!g_tx_open) return;
        gpio_put(kPinCs, 1);
        spi_set_format(spi1, 8, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
        while (spi_is_readable(spi1)) {
            (void)spi_get_hw(spi1)->dr; // the DMA transfer left the RX FIFO full
        }
        spi_get_hw(spi1)->icr = SPI_SSPICR_RORIC_BITS;
        g_tx_open = false;
        g_tx_buf = -1;
    }

    void tx_wait()
    {
        while (!tx_idle()) tight_loop_contents();
        tx_end();
    }

    void tx_start(int band, int buf) // band from g_buf[buf] by DMA, 16-bit SPI words
    {
        const uint16_t y0 = band * kBandH, y1 = y0 + kBandH - 1;
        const uint8_t cols[4] = {0, 0, 0, kW - 1};
        const uint8_t rows[4] = {static_cast<uint8_t>(y0 >> 8), static_cast<uint8_t>(y0 & 0xFF), static_cast<uint8_t>(y1 >> 8), static_cast<uint8_t>(y1 & 0xFF)};
        lcd_cmd(0x2A, cols, 4);
        lcd_cmd(0x2B, rows, 4);
        const uint8_t ramwr = 0x2C;
        gpio_put(kPinCs, 0);
        gpio_put(kPinDc, 0);
        spi_write_blocking(spi1, &ramwr, 1);
        gpio_put(kPinDc, 1);
        spi_set_format(spi1, 16, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
        g_tx_open = true;
        g_tx_buf = static_cast<int8_t>(buf);
        dma_channel_configure(g_dma, &g_dma_cfg, &spi_get_hw(spi1)->dr, g_buf[buf], kW * kBandH, true);
    }

    void set_backlight(float level) // 0..255, gamma 2
    {
        const float v = level < 0 ? 0 : (level > 255 ? 1.0f : level / 255.0f);
        pwm_set_gpio_level(kPinBl, static_cast<uint16_t>(v * v * kPwmWrap + 0.5f));
    }

    // ------------------------------------------------------------------ content of the views

    struct ListData {
        char title[48];
        uint8_t count = 0;
        uint8_t cursor = 0;
        char labels[kMaxItems][48];
        char values[kMaxItems][32];
        char helps[kMaxItems][112];
        uint8_t flags[kMaxItems];
        float pos_from = 0;
        uint32_t move_ms = 0;
        uint32_t cursor_ms = 0;
        bool valid = false;
    } g_list;

    struct EditorData {
        char label[48];
        char value[48];
        char hint[72];
        uint8_t speed, index, count;
    } g_ed;
    inline float editor_arc_target() { return g_ed.count > 1 ? static_cast<float>(g_ed.index) / (g_ed.count - 1) : 0.0f; }

    struct TextData {
        char title[48];
        char chars[16][5];
        uint8_t len, max_len, cursor;
        char hint[72];
    } g_txt;

    struct InfoData {
        char title[48];
        char labels[kMaxInfo][40];
        char values[kMaxInfo][40];
        uint8_t count, first;
        bool small;
        int8_t highlight;
    } g_info;

    struct CenterData {
        char title[40];
        char unit[12];
        float rest[3], live[3];
    } g_center;

    struct MessageData {
        char l1[48];
        char l2[48];
    } g_msg;

    struct CalData {
        uint8_t stage, percent;
        bool cancel;
        uint8_t result;
    } g_cal;

    round_home::Input g_home_in;

    void copy_text(char* dst, size_t size, const char* src)
    {
        if (!src) src = "";
        strncpy(dst, src, size - 1);
        dst[size - 1] = 0;
    }

    uint32_t fnv(const void* data, size_t len, uint32_t h = 2166136261u)
    {
        const uint8_t* p = static_cast<const uint8_t*>(data);
        for (size_t i = 0; i < len; ++i) {
            h = (h ^ p[i]) * 16777619u;
        }
        return h;
    }

    inline float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
    inline float ease_out(float t) { t = clamp01(t); const float u = 1.0f - t; return 1.0f - u * u * u; }
    inline float ease_in(float t) { t = clamp01(t); return t * t * t; }
    inline float ease_in_out(float t) { t = clamp01(t); return t * t * (3.0f - 2.0f * t); }

    float list_pos(uint32_t now)
    {
        const float e = ease_out(static_cast<float>(now - g_list.move_ms) / kMenuMoveMs);
        return g_list.pos_from + (g_list.cursor - g_list.pos_from) * e;
    }

    // ------------------------------------------------------------------ drawing helpers

    // Word-wrapped, centered text fitted to the circle; returns the number of lines drawn
    // dy: drawn that much lower but wrapped as at `base` (a sliding text keeps its line breaks)
    int wrap_c(const uint8_t* font, const char* s, int base, int line_h, int max_lines, uint16_t c, float margin = 10.0f, int dy = 0)
    {
        char line[120];
        const char* p = s;
        int n = 0;
        while (*p && n < max_lines) {
            const float maxw = 2.0f * (chord_half(base + n * line_h - 5) - margin);
            const char* end = p;
            const char* q = p;
            bool any = false;
            while (true) {
                const char* we = q;
                while (*we && *we != ' ') ++we;
                const size_t len = static_cast<size_t>(we - p);
                if (len >= sizeof(line)) break;
                memcpy(line, p, len);
                line[len] = 0;
                if (any && text_width(font, line) > maxw) break;
                end = we; // a single word that is too long is taken anyway
                any = true;
                if (!*we) break;
                q = we + 1;
            }
            if (end == p) break;
            const size_t len = static_cast<size_t>(end - p);
            memcpy(line, p, len);
            line[len] = 0;
            text_c(font, line, 120, base + n * line_h + dy, c, 20);
            ++n;
            p = end;
            while (*p == ' ') ++p;
        }
        return n;
    }

    uint32_t home_sig(uint8_t status, uint8_t mode, uint8_t layout, uint8_t lang, bool precision, bool rec, bool dot, bool toast, const char* toast_text, uint16_t pct)
    {
        const uint8_t s[8] = {status, mode, layout, lang, precision, rec, dot, toast};
        uint32_t h = fnv(s, sizeof(s));
        h = fnv(&pct, sizeof(pct), h);
        if (toast) h = fnv(toast_text, strlen(toast_text), h);
        return h;
    }

    bool g_help_drawn = false; // the list's help text was in the last frame

    void chevron(float cx, float cy, int dir, float size, uint16_t c) // dir: 0 left, 1 right, 2 up, 3 down
    {
        const float s = size;
        switch (dir) {
            case 0: capsule(cx + s * 0.5f, cy - s, cx - s * 0.5f, cy, 1.6f, c); capsule(cx - s * 0.5f, cy, cx + s * 0.5f, cy + s, 1.6f, c); break;
            case 1: capsule(cx - s * 0.5f, cy - s, cx + s * 0.5f, cy, 1.6f, c); capsule(cx + s * 0.5f, cy, cx - s * 0.5f, cy + s, 1.6f, c); break;
            case 2: capsule(cx - s, cy + s * 0.5f, cx, cy - s * 0.5f, 1.6f, c); capsule(cx, cy - s * 0.5f, cx + s, cy + s * 0.5f, 1.6f, c); break;
            default: capsule(cx - s, cy - s * 0.5f, cx, cy + s * 0.5f, 1.6f, c); capsule(cx, cy + s * 0.5f, cx + s, cy - s * 0.5f, 1.6f, c); break;
        }
    }

    // Curved arrow on a circle around the center showing a knob twist: cw = clockwise on the
    // right side (next value), otherwise counterclockwise on the left side (previous value).
    // Both run from the upper end down to an arrowhead at the lower end.
    void twist_arrow(bool cw, uint16_t c)
    {
        constexpr float kR = 93.0f, kHalf = 1.5f, kHead = 8.0f;
        const float a_head = cw ? 99.0f : 261.0f;        // tip of the arrowhead
        const float a_tail = cw ? 81.0f : 279.0f;
        const float a_stop = cw ? a_head - 4.0f : a_head + 4.0f; // the line ends inside the head
        if (cw) arc_round(kCx, kCy, kR - kHalf, kR + kHalf, a_tail, a_stop, c);
        else arc_round(kCx, kCy, kR - kHalf, kR + kHalf, a_stop, a_tail, c);
        const float ar = a_head * 0.01745329f;
        const float tx = kCx + kR * sinf(ar), ty = kCy - kR * cosf(ar);
        // direction of travel at the tip (tangent; counterclockwise = reversed)
        float dx = cosf(ar), dy = sinf(ar);
        if (!cw) {
            dx = -dx;
            dy = -dy;
        }
        constexpr float kSpread = 0.62f; // ~35 deg
        const float cs = cosf(kSpread), sn = sinf(kSpread);
        const float bx = -dx, by = -dy; // pointing back along the arc
        capsule(tx, ty, tx + kHead * (bx * cs - by * sn), ty + kHead * (bx * sn + by * cs), kHalf, c);
        capsule(tx, ty, tx + kHead * (bx * cs + by * sn), ty + kHead * (-bx * sn + by * cs), kHalf, c);
    }

    // "->" arrow on rows that open a submenu
    // Check mark: the selected option of a list (e.g. the screensaver theme)
    // Two-stroke path a -> b -> e with round caps, drawn up to p = 0..1 of its length
    void path2(float ax, float ay, float bx, float by, float ex, float ey, float r, uint16_t c, float p)
    {
        const float l1 = sqrtf((bx - ax) * (bx - ax) + (by - ay) * (by - ay));
        const float l2 = sqrtf((ex - bx) * (ex - bx) + (ey - by) * (ey - by));
        const float s = p * (l1 + l2);
        if (s < 0.25f) return;
        if (s <= l1) {
            const float k = s / l1;
            capsule(ax, ay, ax + (bx - ax) * k, ay + (by - ay) * k, r, c);
            return;
        }
        capsule(ax, ay, bx, by, r, c);
        const float k = (s - l1) / l2;
        capsule(bx, by, bx + (ex - bx) * k, by + (ey - by) * k, r, c);
    }

    // Straight stroke drawn up to p = 0..1
    void stroke(float ax, float ay, float bx, float by, float r, uint16_t c, float p)
    {
        if (p <= 0.02f) return;
        p = p > 1.0f ? 1.0f : p;
        capsule(ax, ay, ax + (bx - ax) * p, ay + (by - ay) * p, r, c);
    }

    // p = 0..1: how much of the path (short stroke, then the long one) is drawn
    void check_mark(float cx, float cy, uint16_t c, float p = 1.0f)
    {
        path2(cx - 6.5f, cy + 0.5f, cx - 2.0f, cy + 5.0f, cx + 6.5f, cy - 5.0f, 1.3f, c, p);
    }

    void submenu_arrow(float cx, float cy, uint16_t c)
    {
        capsule(cx - 7.0f, cy, cx + 5.0f, cy, 1.2f, c);
        capsule(cx + 5.5f, cy, cx + 0.5f, cy - 5.0f, 1.2f, c);
        capsule(cx + 5.5f, cy, cx + 0.5f, cy + 5.0f, 1.2f, c);
    }

    // Speed level 1..4 as round-capped arc segments below the center (level 1 at the lower left)
    void speed_steps(uint8_t mode, uint16_t on, float r_in = 62.0f, float r_out = 70.0f)
    {
        for (int k = 0; k < SENSITIVITY_MODE_COUNT; ++k) {
            const float c = 150.0f + (SENSITIVITY_MODE_COUNT - 1 - k) * 20.0f;
            arc_round(kCx, kCy, r_in, r_out, c - 8, c + 8, k < mode ? on : kAccentDim);
        }
    }

    // Big number + small "%" centered on 120
    void percent_c(const uint8_t* big, const char* num, int base, uint16_t c)
    {
        const int wn = text_width(big, num);
        const int wp = text_width(u8g2_font_logisoso20_tr, "%");
        const int x0 = 120 - (wn + 3 + wp) / 2;
        text(big, num, x0, base, c, 60);
        text(u8g2_font_logisoso20_tr, "%", x0 + wn + 3, base, c, 22);
    }

    // Vertical scroll position as a small arc on the right rim (60..120 deg)
    void scroll_arc(float pos, float max_pos)
    {
        if (max_pos <= 0.0f) return;
        ring(kCx, kCy, 109, 112, 60, 120, kTrack);
        const float a = 60.0f + 60.0f * clamp01(pos / max_pos);
        arc_round(kCx, kCy, 107.5f, 113.5f, a - 4, a + 4, kAccent);
    }

    bool is_ascii(const char* s)
    {
        for (; *s; ++s) {
            if (static_cast<uint8_t>(*s) >= 0x80) return false;
        }
        return true;
    }

    // Wireframe cube rotated by (a, b), half size h, centered (cx, cy) (boot animation)
    void draw_cube(float cx, float cy, float h, float a, float b, uint16_t c, float w)
    {
        static const int8_t v[8][3] = {{-1, -1, -1}, {1, -1, -1}, {1, 1, -1}, {-1, 1, -1}, {-1, -1, 1}, {1, -1, 1}, {1, 1, 1}, {-1, 1, 1}};
        static const uint8_t e[12][2] = {{0, 1}, {1, 2}, {2, 3}, {3, 0}, {4, 5}, {5, 6}, {6, 7}, {7, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
        float sx[8], sy[8];
        const float ca = cosf(a), sa = sinf(a), cb = cosf(b), sb = sinf(b);
        for (int i = 0; i < 8; ++i) {
            const float x = v[i][0], y = v[i][1], z = v[i][2];
            const float x1 = x * ca - z * sa, z1 = x * sa + z * ca;
            const float y1 = y * cb - z1 * sb, z2 = y * sb + z1 * cb;
            const float p = 3.2f / (3.2f + z2 * 0.6f);
            sx[i] = cx + x1 * h * p;
            sy[i] = cy + y1 * h * p;
        }
        if (!band_hits(static_cast<int>(cy - h * 2), static_cast<int>(cy + h * 2))) return;
        for (auto& ed : e) {
            capsule(sx[ed[0]], sy[ed[0]], sx[ed[1]], sy[ed[1]], w, c);
        }
    }
} // namespace

// =============================================================================
// Setup / settings

void RoundDisplay::begin()
{
    spi_init(spi1, ROUND_LCD_SPI_HZ);
    spi_set_format(spi1, 8, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
    gpio_set_function(kPinSck, GPIO_FUNC_SPI);
    gpio_set_function(kPinMosi, GPIO_FUNC_SPI);
    for (uint8_t pin : {kPinCs, kPinDc, kPinRst}) {
        gpio_init(pin);
        gpio_set_dir(pin, GPIO_OUT);
        gpio_put(pin, 1);
    }
    // Backlight PWM ~24 kHz
    gpio_set_function(kPinBl, GPIO_FUNC_PWM);
    const uint slice = pwm_gpio_to_slice_num(kPinBl);
    pwm_set_wrap(slice, kPwmWrap);
    pwm_set_clkdiv(slice, 6.0f);
    pwm_set_gpio_level(kPinBl, 0);
    pwm_set_enabled(slice, true);

    gpio_put(kPinRst, 0);
    delay(20);
    gpio_put(kPinRst, 1);
    delay(120);
    const uint8_t* p = kInit;
    while (!(p[0] == 0xFF && p[1] == 0xFF)) {
        lcd_cmd(p[0], p + 2, p[1]);
        p += 2 + p[1];
    }
    lcd_cmd(0x11); // sleep out
    delay(120);
    lcd_cmd(0x29); // display on

    g_dma = dma_claim_unused_channel(true);
    g_dma_cfg = dma_channel_get_default_config(g_dma);
    channel_config_set_transfer_data_size(&g_dma_cfg, DMA_SIZE_16);
    channel_config_set_dreq(&g_dma_cfg, spi_get_dreq(spi1, true));
    channel_config_set_read_increment(&g_dma_cfg, true);
    channel_config_set_write_increment(&g_dma_cfg, false);

    m_present = true;
    const uint32_t now = millis();
    m_activity_ms = now;
    round_home::reset(m_layout, now);
    flushNow(); // start-up screen before the backlight comes on
    fadeBacklight(m_brightness, 400, now);
    m_bl_target = m_brightness;
}

void RoundDisplay::setContrast(uint8_t level)
{
    m_brightness = level ? level : 1;
}

void RoundDisplay::setStyle(uint8_t theme, uint8_t wallpaper)
{
    if (theme == m_theme && wallpaper == m_wallpaper) return;
    m_theme = theme;
    m_wallpaper = wallpaper;
    rgfx::set_style(theme, wallpaper); // home static layer: its signature includes the style
    m_dirty = true;
}

void RoundDisplay::setLanguage(uint8_t language)
{
    if (language != m_language) {
        m_language = language;
        m_dirty = true;
    }
}

void RoundDisplay::setAxes(const float axes[6])
{
    for (int i = 0; i < 6; ++i) m_axes[i] = axes[i];
}

void RoundDisplay::setPrecision(bool on, float factor)
{
    m_precision = on;
    m_precision_factor = factor;
}

void RoundDisplay::setLayout(uint8_t layout)
{
    if (layout >= OledDisplay::LAYOUT_COUNT) layout = OledDisplay::LAYOUT_BARS;
    if (layout != m_layout) {
        m_layout = layout;
        round_home::reset(layout, millis());
        m_dirty = true;
    }
}

void RoundDisplay::setScreensaverTheme(uint8_t theme)
{
    if (theme >= OledDisplay::SAVER_THEME_COUNT) theme = OledDisplay::SAVER_CUBE;
    if (m_view == VIEW_SAVER_PREVIEW) {
        m_saved_theme = theme;
        return;
    }
    if (theme != m_saver_theme) {
        m_saver_theme = theme;
        if (m_saver_active) round_saver::reset(theme, millis());
    }
}

void RoundDisplay::setScreensaverText(const char* text)
{
    snprintf(m_saver_text, sizeof(m_saver_text), "%s", text && text[0] ? text : "MK2");
}

void RoundDisplay::toast(const char* text, uint32_t duration_ms)
{
    if (!m_present) return;
    const uint32_t now = millis();
    // A toast that is fully up just changes its text; otherwise it slides in from the bottom
    float level;
    const bool up = toastLevel(now, level) && now - m_toast_start_ms >= kToastInMs &&
                    static_cast<int32_t>(m_toast_until_ms - now) > 0;
    if (!up) m_toast_start_ms = now;
    copy_text(m_toast_text, sizeof(m_toast_text), text);
    m_toast_until_ms = now + duration_ms;
}

// Slide position of the toast: 1 = at rest, 0 = off screen below (overshoots past 1 on the way in,
// lifts a little before dropping on the way out). False when no toast is on screen.
bool RoundDisplay::toastLevel(uint32_t now, float& level) const
{
    const int32_t left = static_cast<int32_t>(m_toast_until_ms - now);
    if (left <= -static_cast<int32_t>(kToastOutMs)) {
        level = 0.0f;
        return false;
    }
    if (left <= 0) {
        // exit = the entry curve played backwards (anticipate)
        level = overshoot(1.0f - static_cast<float>(-left) / kToastOutMs);
        return true;
    }
    const uint32_t in = now - m_toast_start_ms;
    level = in >= kToastInMs ? 1.0f : overshoot(static_cast<float>(in) / kToastInMs);
    return true;
}

// The toast is sliding (frames needed even when nothing else on the home screen changes)
bool RoundDisplay::toastMoving(uint32_t now) const
{
    float level;
    if (!toastLevel(now, level)) return false;
    return now - m_toast_start_ms < kToastInMs + 40 || static_cast<int32_t>(m_toast_until_ms - now) <= 0;
}

// =============================================================================
// Overlays

bool RoundDisplay::isMenuView(uint8_t v) const
{
    return v == VIEW_LIST || v == VIEW_EDITOR || v == VIEW_TEXT || v == VIEW_INFO || v == VIEW_CENTER || v == VIEW_GAME || v == VIEW_SAVER_PREVIEW;
}

bool RoundDisplay::isSweepView(uint8_t v)
{
    return v == VIEW_LIST || v == VIEW_EDITOR || v == VIEW_TEXT || v == VIEW_INFO || v == VIEW_CENTER;
}

// Called by the draw* functions before enterOverlay(): starts the slide when the menu moves to
// another screen. Deeper (new screen) = from the right, back to a visited one = from the left.
void RoundDisplay::noteScreen(View v, const char* title)
{
    const uint32_t key = fnv(title, strlen(title), 2166136261u ^ (static_cast<uint32_t>(v) * 16777619u));
    if (!m_overlay || !isSweepView(m_view) || m_stack_n == 0) {
        // menu just opened (or came back from the game / a preview / a message): no sweep
        m_stack[0] = key;
        m_stack_n = 1;
        m_capture_mask = 0;
        m_sweep = false;
        return;
    }
    if (key == m_stack[m_stack_n - 1]) return;
    int found = -1;
    for (int i = 0; i < m_stack_n; ++i) {
        if (m_stack[i] == key) found = i;
    }
    int8_t dir;
    if (found >= 0) {
        m_stack_n = static_cast<uint8_t>(found + 1);
        dir = -1;
    }
    else {
        if (m_stack_n < 8) ++m_stack_n;
        m_stack[m_stack_n - 1] = key;
        dir = 1;
    }
    // Only with a complete picture of the old screen and no other animation running
    if (m_capture_mask == (1u << kBands) - 1 && m_trans == TRANS_NONE && !m_sleeping) {
        m_sweep = true;
        m_sweep_dir = dir;
        m_sweep_ms = millis();
        m_dirty = true;
    }
    m_capture_mask = 0;
}

void RoundDisplay::enterOverlay(View v)
{
    if (!m_overlay && isMenuView(v)) {
        // Opening the settings: the menu irises open over the home screen
        m_trans = TRANS_OPEN;
        m_trans_view = v;
        m_trans_ms = millis();
    }
    else if (m_trans == TRANS_OPEN) {
        m_trans_view = v;
    }
    if (m_view != v) m_dirty = true;
    m_overlay = true;
    m_view = v;
    if (v != VIEW_CAL_RESULT) m_overlay_until_ms = 0;
}

void RoundDisplay::release()
{
    if (m_overlay && isMenuView(m_view) && m_present && !m_sleeping) {
        m_trans = TRANS_CLOSE;
        m_trans_view = m_view;
        m_trans_ms = millis();
    }
    m_overlay = false;
    m_view = VIEW_HOME;
    m_overlay_until_ms = 0;
    m_dirty = true;
}

void RoundDisplay::drawMenu(const char* title, const char* const* labels, const char* const* values, uint8_t count, uint8_t cursor, const char* const* helps, const uint8_t* flags)
{
    if (!m_present) return;
    const uint32_t now = millis();
    if (count > kMaxItems) count = kMaxItems;
    if (cursor >= count) cursor = count ? count - 1 : 0;
    const bool same_page = g_list.valid && m_view == VIEW_LIST && g_list.count == count && strcmp(g_list.title, title) == 0;
    const uint32_t before = fnv(&g_list, sizeof(g_list));
    if (same_page && cursor != g_list.cursor) {
        g_list.pos_from = list_pos(now); // continue from where the wheel is drawn now
        g_list.move_ms = now;
        g_list.cursor_ms = now;
    }
    else if (!same_page) {
        g_list.pos_from = cursor;
        g_list.move_ms = 0;
        g_list.cursor_ms = now;
    }
    g_list.cursor = cursor;
    g_list.count = count;
    copy_text(g_list.title, sizeof(g_list.title), title);
    for (uint8_t i = 0; i < count; ++i) {
        copy_text(g_list.labels[i], sizeof(g_list.labels[i]), labels[i]);
        copy_text(g_list.values[i], sizeof(g_list.values[i]), values ? values[i] : "");
        copy_text(g_list.helps[i], sizeof(g_list.helps[i]), helps ? helps[i] : "");
        g_list.flags[i] = flags ? flags[i] : 0;
    }
    g_list.valid = true;
    if (fnv(&g_list, sizeof(g_list)) != before) m_dirty = true;
    noteScreen(VIEW_LIST, title);
    enterOverlay(VIEW_LIST);
}

void RoundDisplay::drawEditor(const char* label, const char* value, const char* hint, uint8_t speed_mode, uint8_t index, uint8_t count)
{
    if (!m_present) return;
    const uint32_t before = fnv(&g_ed, sizeof(g_ed));
    copy_text(g_ed.label, sizeof(g_ed.label), label);
    copy_text(g_ed.value, sizeof(g_ed.value), value);
    copy_text(g_ed.hint, sizeof(g_ed.hint), hint);
    g_ed.speed = speed_mode;
    g_ed.index = index;
    g_ed.count = count;
    if (fnv(&g_ed, sizeof(g_ed)) != before) m_dirty = true;
    noteScreen(VIEW_EDITOR, label);
    enterOverlay(VIEW_EDITOR);
}

void RoundDisplay::drawTextEditor(const char* title, const char* const* chars, uint8_t len, uint8_t max_len, uint8_t cursor, const char* hint)
{
    if (!m_present) return;
    const uint32_t before = fnv(&g_txt, sizeof(g_txt));
    memset(&g_txt, 0, sizeof(g_txt));
    copy_text(g_txt.title, sizeof(g_txt.title), title);
    if (len > 16) len = 16;
    for (uint8_t i = 0; i < len; ++i) copy_text(g_txt.chars[i], sizeof(g_txt.chars[i]), chars[i]);
    g_txt.len = len;
    g_txt.max_len = max_len;
    g_txt.cursor = cursor;
    copy_text(g_txt.hint, sizeof(g_txt.hint), hint);
    if (fnv(&g_txt, sizeof(g_txt)) != before) m_dirty = true;
    noteScreen(VIEW_TEXT, title);
    enterOverlay(VIEW_TEXT);
}

void RoundDisplay::drawInfo(const char* title, const char* const* labels, const char* const* values, uint8_t count, uint8_t first, bool small_values, int8_t highlight)
{
    if (!m_present) return;
    const uint32_t before = fnv(&g_info, sizeof(g_info));
    memset(&g_info, 0, sizeof(g_info));
    if (count > kMaxInfo) count = kMaxInfo;
    copy_text(g_info.title, sizeof(g_info.title), title);
    for (uint8_t i = 0; i < count; ++i) {
        copy_text(g_info.labels[i], sizeof(g_info.labels[i]), labels[i]);
        copy_text(g_info.values[i], sizeof(g_info.values[i]), values[i]);
    }
    g_info.count = count;
    g_info.first = first;
    g_info.small = small_values;
    g_info.highlight = highlight;
    if (fnv(&g_info, sizeof(g_info)) != before) m_dirty = true;
    noteScreen(VIEW_INFO, title);
    enterOverlay(VIEW_INFO);
}

void RoundDisplay::drawCenter(const char* title, const float rest_um[3], const float live_um[3], const char* unit)
{
    if (!m_present) return;
    const uint32_t before = fnv(&g_center, sizeof(g_center));
    memset(&g_center, 0, sizeof(g_center));
    copy_text(g_center.title, sizeof(g_center.title), title);
    copy_text(g_center.unit, sizeof(g_center.unit), unit);
    for (int i = 0; i < 3; ++i) {
        g_center.rest[i] = rest_um[i];
        g_center.live[i] = live_um[i];
    }
    if (fnv(&g_center, sizeof(g_center)) != before) m_dirty = true;
    noteScreen(VIEW_CENTER, title);
    enterOverlay(VIEW_CENTER);
}

void RoundDisplay::drawMessage(const char* line1, const char* line2)
{
    if (!m_present) return;
    copy_text(g_msg.l1, sizeof(g_msg.l1), line1);
    copy_text(g_msg.l2, sizeof(g_msg.l2), line2);
    m_trans = TRANS_NONE;
    m_overlay = true;
    m_view = VIEW_MESSAGE;
    m_overlay_until_ms = 0;
    // The caller blocks (firmware update, reboot): show it now
    if (!m_sleeping) {
        if (m_bl_now < m_brightness * 0.5f) {
            m_bl_dur_ms = 0;
            m_bl_now = m_brightness;
            set_backlight(m_bl_now);
        }
        flushNow();
    }
}

U8G2* RoundDisplay::beginCustom()
{
    if (!m_present) return nullptr;
    U8G2* g = round_game_u8g2();
    g->clearBuffer();
    m_game_crc = ~games::seq(); // first frame drawn even before the game's next step
    enterOverlay(VIEW_GAME);
    return g;
}

void RoundDisplay::drawCalibration(uint8_t stage, uint8_t percent, bool cancel_hint)
{
    if (!m_present) return;
    m_cal_seen_ms = millis();
    const CalData before = g_cal;
    g_cal.stage = stage;
    g_cal.percent = percent > 100 ? 100 : percent;
    g_cal.cancel = cancel_hint;
    if (memcmp(&before, &g_cal, sizeof(g_cal)) != 0) m_dirty = true;
    m_trans = TRANS_NONE;
    enterOverlay(VIEW_CAL);
    if (stage == 2 && before.stage != 2 && !m_sleeping) {
        flushNow(); // the fit blocks the loop for a while: put "computing" up completely now
    }
}

void RoundDisplay::showCalibrationResult(CalResult result)
{
    if (!m_present) return;
    g_cal.result = static_cast<uint8_t>(result);
    m_cal_result_ms = millis();
    m_trans = TRANS_NONE;
    enterOverlay(VIEW_CAL_RESULT);
    m_overlay_until_ms = millis() + 4000;
    m_dirty = true;
}

void RoundDisplay::startSaverPreview(uint8_t theme)
{
    if (!m_present) return;
    if (m_view != VIEW_SAVER_PREVIEW) m_saved_theme = m_saver_theme;
    m_saver_theme = theme < OledDisplay::SAVER_THEME_COUNT ? theme : 0;
    round_saver::reset(m_saver_theme, millis());
    enterOverlay(VIEW_SAVER_PREVIEW);
}

void RoundDisplay::endSaverPreview()
{
    if (m_view == VIEW_SAVER_PREVIEW) {
        m_saver_theme = m_saved_theme;
        m_dirty = true;
    }
}

void RoundDisplay::startHomePreview(uint8_t layout)
{
    if (!m_present) return;
    if (!m_home_preview) m_saved_layout = m_layout;
    m_home_preview = true;
    setLayout(layout);
    release(); // the menu irises shut over the live home screen
}

void RoundDisplay::endHomePreview()
{
    if (m_home_preview) {
        m_home_preview = false;
        setLayout(m_saved_layout);
    }
}

void RoundDisplay::startBootAnimation()
{
    if (!m_present) return;
    m_boot_active = true;
    m_boot_ms = millis();
    m_dirty = true;
}

// =============================================================================
// Backlight

void RoundDisplay::fadeBacklight(float to, uint32_t duration_ms, uint32_t now)
{
    m_bl_from = m_bl_now;
    m_bl_to = to;
    m_bl_start_ms = now;
    m_bl_dur_ms = duration_ms ? duration_ms : 1;
}

void RoundDisplay::tickBacklight(uint32_t now)
{
    if (m_bl_dur_ms == 0) return;
    float t = static_cast<float>(now - m_bl_start_ms) / m_bl_dur_ms;
    if (t >= 1.0f) {
        t = 1.0f;
        m_bl_dur_ms = 0;
    }
    const float e = t * t * (3.0f - 2.0f * t);
    m_bl_now = m_bl_from + (m_bl_to - m_bl_from) * e;
    set_backlight(m_bl_now);
}

float RoundDisplay::targetBrightness() const
{
    if (m_view == VIEW_SAVER_PREVIEW) return m_brightness;
    if (m_saver_active) return fmaxf(ROUND_LCD_DIM_BRIGHTNESS, m_brightness * 0.35f);
    const bool idle_dim = !m_overlay && !m_home_preview && m_saver_timeout_ms == 0 && m_status == Status::RUNNING && millis() - m_activity_ms >= OLED_DIM_AFTER_MS;
    return idle_dim ? ROUND_LCD_DIM_BRIGHTNESS : m_brightness;
}

// =============================================================================
// Main loop

void RoundDisplay::update(Status status, uint8_t mode, float gain)
{
    if (!m_present) return;
    const uint32_t now = millis();
    tickBacklight(now);
    if (mode != m_mode) {
        m_prev_mode = m_mode;
        m_mode = mode;
        m_mode_ms = now;
    }
    m_status = status;
    m_gain = gain;

    // ---- sleep: the picture irises shut while the backlight fades, then the panel sleeps
    if (status == Status::SLEEP) {
        if (!m_sleeping && !m_sleep_closing) {
            m_crt = m_power_anim == 1;
            if (m_crt) captureCrt(now); // the picture that collapses
            m_sleep_closing = true;
            m_wake_opening = false;
            m_iris_ms = now;
            if (!m_crt) fadeBacklight(0, POWER_TRANSITION_MS, now); // CRT: the light goes with the dot
            m_bl_target = 0;
        }
        if (m_sleep_closing) {
            if (now - m_iris_ms >= POWER_TRANSITION_MS && m_next_band < 0) {
                tx_wait();
                if (m_crt) {
                    m_bl_dur_ms = 0;
                    m_bl_now = 0;
                    set_backlight(0);
                    m_crt = false;
                }
                lcd_cmd(0x28); // display off
                lcd_cmd(0x10); // sleep in
                m_sleeping = true;
                m_sleep_closing = false;
            }
            else if (m_next_band < 0 && now - m_frame_ms >= 1000u / ROUND_LCD_MAX_FPS) {
                startFrame(now);
            }
        }
        pump();
        return;
    }
    if (m_sleeping) {
        lcd_cmd(0x11); // sleep out
        delay(6);
        forget_bands();
        lcd_cmd(0x29);
        m_sleeping = false;
        m_wake_opening = true;
        m_iris_ms = now;
        m_activity_ms = now;
        m_saver_active = false;
        m_bl_target = targetBrightness();
        fadeBacklight(m_bl_target, POWER_TRANSITION_MS, now);
        m_dirty = true;
        if (m_power_anim == 1) {
            // CRT: a dot lights up and opens into the picture; the backlight is on at once
            m_wake_opening = false;
            captureCrt(now);
            m_wake_opening = true;
            m_crt = true;
            fadeBacklight(m_bl_target, 1, now);
        }
    }
    else if (m_sleep_closing) {
        m_sleep_closing = false;
        m_wake_opening = true;
        if (m_crt) {
            // reverse from where the collapse got to
            const uint32_t done = now - m_iris_ms < POWER_TRANSITION_MS ? now - m_iris_ms : POWER_TRANSITION_MS;
            m_iris_ms = now - (POWER_TRANSITION_MS - done);
        }
        else {
            m_iris_ms = now;
        }
        m_activity_ms = now;
        m_bl_target = targetBrightness();
        fadeBacklight(m_bl_target, 300, now);
    }

    // ---- timed overlays / finished animations
    if (m_overlay && m_overlay_until_ms && static_cast<int32_t>(now - m_overlay_until_ms) >= 0) release();
    if (m_overlay && m_view == VIEW_CAL && now - m_cal_seen_ms > 500) release();
    if (m_trans != TRANS_NONE && now - m_trans_ms >= kTransMs) {
        m_trans = TRANS_NONE;
        m_dirty = true;
    }
    if (m_sweep && (now - m_sweep_ms >= kSweepMs || !m_overlay || !isSweepView(m_view))) {
        m_sweep = false;
        m_dirty = true;
    }
    if (m_wake_opening && now - m_iris_ms >= POWER_TRANSITION_MS) {
        m_wake_opening = false;
        m_crt = false;
        m_dirty = true;
    }
    if (m_boot_active && now - m_boot_ms >= kBootMs) {
        m_boot_active = false;
        m_wake_opening = true; // the home screen irises open
        m_iris_ms = now;
        m_dirty = true;
    }

    // ---- screensaver: after its timeout without input on the home screen
    const bool saver = !m_overlay && !m_home_preview && !m_boot_active && status == Status::RUNNING && m_saver_timeout_ms && now - m_activity_ms >= m_saver_timeout_ms;
    if (saver != m_saver_active) {
        m_saver_active = saver;
        if (saver) round_saver::reset(m_saver_theme, now);
        m_dirty = true;
    }

    // ---- backlight level (dim / saver / normal)
    if (!m_wake_opening || m_bl_dur_ms == 0) {
        const float t = targetBrightness();
        if (fabsf(t - m_bl_target) > 0.5f) {
            fadeBacklight(t, t < m_bl_target ? 1200 : 250, now);
            m_bl_target = t;
        }
    }

    if (m_next_band < 0 && now - m_frame_ms >= 1000u / ROUND_LCD_MAX_FPS && needsFrame(now)) {
        startFrame(now);
    }
    pump();
}

bool RoundDisplay::homeChanged(uint32_t now)
{
    for (int i = 0; i < 6; ++i) {
        if (fabsf(m_axes[i] - m_drawn_axes[i]) > 0.004f) return true;
    }
    const uint16_t pct = static_cast<uint16_t>(lroundf(m_gain * (m_precision ? m_precision_factor : 1.0f) / SENSITIVITY_PERCENT_REF * 100.0f));
    float level;
    const bool toast = toastLevel(now, level);
    return home_sig(static_cast<uint8_t>(m_status), m_mode, m_layout, m_language, m_precision, m_recovering, m_recovering && (now / 400) % 2 == 0, toast, m_toast_text, pct) != m_home_sig;
}

bool RoundDisplay::needsFrame(uint32_t now)
{
    if (m_dirty) return true;
    if (static_cast<int32_t>(m_bench_until_ms - now) > 0) return true; // #LCDBENCH
    if (m_boot_active || m_wake_opening || m_trans != TRANS_NONE || m_sweep) return true;
    if (m_view == VIEW_EDITOR || m_view == VIEW_TEXT) {
        float tg[2];
        arrowTargets(m_view, tg);
        if (m_arrow_view != m_view || fabsf(m_arrow[0] - tg[0]) > 0.001f || fabsf(m_arrow[1] - tg[1]) > 0.001f) return true;
        if (m_view == VIEW_EDITOR && fabsf(m_arc_t - editor_arc_target()) > 0.0005f) return true;
    }
    if (m_saver_active || m_view == VIEW_SAVER_PREVIEW) return true;
    if (m_view == VIEW_LIST && (m_chk_t < 1.0f || m_chk_old >= 0)) return true; // check mark drawing
    if (m_view == VIEW_CAL_RESULT && now - m_cal_result_ms < kCalMarkDelayMs + kCalMarkMs + 40) return true;
    switch (m_view) {
        case VIEW_LIST: {
            if (now - g_list.move_ms < kMenuMoveMs + 40) return true;
            // help text appears once the cursor rested on an item
            const bool help = g_list.helps[g_list.cursor][0] && now - g_list.cursor_ms >= kHelpDelayMs;
            return help != g_help_drawn;
        }
        case VIEW_GAME: return games::seq() != m_game_crc;
        case VIEW_CAL: return g_cal.stage == 2;
        case VIEW_HOME:
            if (m_status == Status::STARTING || m_status == Status::SENSOR_ERROR) return true; // spinner
            return homeChanged(now) || m_fhome_anim || toastMoving(now);
        default: return false;
    }
}

void RoundDisplay::startFrame(uint32_t now)
{
    if (now - g_st.win_ms >= 1000) {
        const uint32_t span = now - g_st.win_ms;
        g_st.fps = static_cast<uint16_t>(g_st.frames * 1000u / (span ? span : 1));
        g_st.sent_s = static_cast<uint16_t>(g_st.sent);
        g_st.skipped_s = static_cast<uint16_t>(g_st.skipped);
        g_st.render_avg = static_cast<uint16_t>(g_st.render_n ? g_st.render_sum / g_st.render_n : 0);
        g_st.render_max_s = static_cast<uint16_t>(g_st.render_max);
        g_st.frame_avg = static_cast<uint16_t>(g_st.frames ? g_st.frame_sum / g_st.frames : 0);
        g_st.win_ms = now;
        g_st.frames = g_st.sent = g_st.skipped = g_st.render_sum = g_st.render_n = g_st.render_max = g_st.frame_sum = 0;
    }
    ++g_st.frames;
    g_st.frame_start_us = time_us_32();
    m_fnow = now;
    m_fview = m_view;
    m_ftrans = m_trans;
    m_dirty = false;
    m_frame_ms = now;
    // Iris (sleep / wake): radius of the visible disc
    m_fclip = 1000.0f;
    m_fcrt = -1.0f;
    if (m_crt && (m_sleep_closing || m_wake_opening)) {
        const float t = clamp01(static_cast<float>(now - m_iris_ms) / POWER_TRANSITION_MS);
        m_fcrt = m_sleep_closing ? t : 1.0f - t;
    }
    else if (m_sleep_closing) m_fclip = 124.0f * (1.0f - ease_in(static_cast<float>(now - m_iris_ms) / POWER_TRANSITION_MS));
    else if (m_wake_opening) m_fclip = 124.0f * ease_out(static_cast<float>(now - m_iris_ms) / POWER_TRANSITION_MS);
    // Menu open / close iris
    if (m_ftrans != TRANS_NONE) {
        const float t = static_cast<float>(now - m_trans_ms) / kTransMs;
        m_ftrans_r = m_ftrans == TRANS_OPEN ? 124.0f * ease_out(t) : 124.0f * (1.0f - ease_in(t));
    }
    m_flist_pos = list_pos(now);
    if (m_fview == VIEW_EDITOR || m_fview == VIEW_TEXT) {
        float tg[2];
        arrowTargets(m_fview, tg);
        if (m_arrow_view != m_fview) {
            m_arrow[0] = tg[0]; // just opened: no fade
            m_arrow[1] = tg[1];
            m_arrow_view = m_fview;
            m_arc_t = editor_arc_target();
        }
        else {
            // time since the previous frame, capped: no frames are drawn while nothing changes
            const uint32_t dt = now - m_arrow_ms < 34u ? now - m_arrow_ms : 34u;
            const float d = static_cast<float>(dt) / kArrowFadeMs;
            for (int i = 0; i < 2; ++i) {
                if (m_arrow[i] < tg[i]) m_arrow[i] = fminf(tg[i], m_arrow[i] + d);
                else m_arrow[i] = fmaxf(tg[i], m_arrow[i] - d);
            }
            // range arc glides toward the value (exponential ease-out, snaps when close)
            const float at = editor_arc_target();
            m_arc_t += (at - m_arc_t) * (1.0f - expf(-static_cast<float>(dt) / kArcEaseMs));
            if (fabsf(at - m_arc_t) < 0.0005f) m_arc_t = at;
        }
    }
    else {
        m_arrow_view = 0xFF;
    }
    if (m_fview == VIEW_LIST) {
        int8_t row = -1;
        for (int i = 0; i < g_list.count; ++i) {
            if (g_list.flags[i] & OledDisplay::MENU_ROW_CHECKED) row = static_cast<int8_t>(i);
        }
        const uint32_t sig = fnv(g_list.title, strlen(g_list.title), 2166136261u ^ g_list.count) | 1u;
        if (sig != m_chk_sig) { // another screen: the mark is just there
            m_chk_sig = sig;
            m_chk_row = row;
            m_chk_t = 1.0f;
            m_chk_old = -1;
        }
        else {
            if (row != m_chk_row) {
                m_chk_old = m_chk_row; // erases backwards from where it is
                m_chk_old_t = m_chk_row >= 0 ? m_chk_t : 0.0f;
                m_chk_row = row;
                m_chk_t = 0.0f;
            }
            const float d = static_cast<float>(now - m_arrow_ms < 34 ? now - m_arrow_ms : 34) / kCheckDrawMs;
            m_chk_t = fminf(1.0f, m_chk_t + d);
            m_chk_old_t -= d;
            if (m_chk_old_t <= 0.0f) m_chk_old = -1;
        }
    }
    else {
        m_chk_sig = 0;
    }
    m_arrow_ms = now;
    m_fsweep = m_sweep && m_ftrans == TRANS_NONE && isSweepView(m_fview) ? clamp01(static_cast<float>(now - m_sweep_ms) / kSweepMs) : -1.0f;
    m_fsaver = m_saver_active && !m_overlay && !m_boot_active;
    if (m_fsaver || m_fview == VIEW_SAVER_PREVIEW) {
        // stars: jump to light speed over the last SAVER_HYPER_MS before sleep (never in the preview)
        float hyper = 0.0f;
        if (m_sleep_counting && m_fview != VIEW_SAVER_PREVIEW) {
            const int32_t left = static_cast<int32_t>(m_sleep_at_ms - now);
            hyper = left <= 0 ? 1.0f : 1.0f - static_cast<float>(left) / SAVER_HYPER_MS;
        }
        round_saver::set_hyper(hyper);
        round_saver::step(m_saver_theme, now, m_saver_text);
    }
    if (m_fview == VIEW_GAME || (m_ftrans != TRANS_NONE && m_trans_view == VIEW_GAME)) {
        m_game_crc = games::seq();
        round_doom::begin_frame(now);
    }
    // Home view input (also needed under the menu iris)
    const bool bench = static_cast<int32_t>(m_bench_until_ms - now) > 0;
    for (int i = 0; i < 6; ++i) {
        g_home_in.axes[i] = bench ? 0.7f * sinf(now * 0.004f + i) : m_axes[i];
        m_drawn_axes[i] = m_axes[i];
    }
    g_home_in.mode = m_mode;
    g_home_in.prev_mode = m_prev_mode;
    g_home_in.mode_ms = m_mode_ms;
    g_home_in.precision = m_precision;
    g_home_in.pct = static_cast<uint16_t>(lroundf(m_gain * (m_precision ? m_precision_factor : 1.0f) / SENSITIVITY_PERCENT_REF * 100.0f));
    g_home_in.dot = m_recovering && (now / 400) % 2 == 0;
    g_home_in.lang = m_language;
    const bool home_visible = (m_fview == VIEW_HOME || m_ftrans != TRANS_NONE) && !m_fsaver;
    if (home_visible && m_status == Status::RUNNING) {
        m_fhome_anim = round_home::step(m_layout, g_home_in, now);
    }
    else {
        m_fhome_anim = false;
    }
    // Static layer cache: plain home screen only (no iris, no menu transition on top)
    m_ftoast_on = toastLevel(now, m_ftoast);
    m_fstatic_sig = 0;
    if (m_fview == VIEW_HOME && !m_fsaver && m_ftrans == TRANS_NONE && m_fclip >= 200.0f && m_status == Status::RUNNING) {
        // 0 (no static layer: cube, graph, horizon, equalizer) must stay 0, else the whole first
        // frame would be frozen into the cache and the moving parts drawn over it twice
        const uint32_t s = round_home::static_sig(m_layout, g_home_in, now);
        if (s) m_fstatic_sig = (s ^ rgfx::style_sig()) | 1u;
    }
    m_home_sig = home_sig(static_cast<uint8_t>(m_status), m_mode, m_layout, m_language, m_precision, m_recovering, g_home_in.dot,
                          m_ftoast_on, m_toast_text, g_home_in.pct);
    g_help_drawn = m_fview == VIEW_LIST && g_list.helps[g_list.cursor][0] && now - g_list.cursor_ms >= kHelpDelayMs;
    m_next_band = 0;
    m_ready_band = -1;
}

void RoundDisplay::flushNow()
{
    while (m_next_band >= 0) pump();
    startFrame(millis());
    while (m_next_band >= 0) pump();
}

void RoundDisplay::pump()
{
    if (m_next_band < 0) return;
    // Render the next band; when it turns out unchanged (nothing to send) and that was quick,
    // go on with the following one in the same call (keeps the main loop short otherwise)
    const uint32_t call_t0 = time_us_32();
    while (m_ready_band < 0 && m_next_band < kBands && time_us_32() - call_t0 < 700) {
        const uint32_t t0 = time_us_32();
        const int band = m_next_band;
        const int buf = g_tx_buf == 0 ? 1 : 0;
        renderBand(band, buf);
        const uint32_t h = band_hash(g_buf[buf]);
        const uint32_t dt = time_us_32() - t0;
        g_st.render_sum += dt;
        ++g_st.render_n;
        if (dt > g_st.render_max) g_st.render_max = dt;
        ++m_next_band;
        if (g_band_known[band] && g_band_hash[band] == h) {
            ++g_st.skipped; // the panel already shows exactly this
        }
        else {
            g_band_hash[band] = h;
            g_band_known[band] = true;
            m_ready_band = static_cast<int8_t>(band);
            g_ready_buf = static_cast<int8_t>(buf);
        }
    }
    if (!tx_idle()) return;
    tx_end();
    if (m_ready_band >= 0) {
        tx_start(m_ready_band, g_ready_buf);
        ++g_st.sent;
        m_ready_band = -1;
        return;
    }
    if (m_next_band >= kBands) {
        m_next_band = -1;
        g_st.frame_sum += time_us_32() - g_st.frame_start_us;
    }
}

void RoundDisplay::bench(uint32_t ms)
{
    // Redraw the current screen continuously (axes wobbling on the home screen) so #STATE shows
    // the real frame rate of the pipeline
    m_bench_until_ms = millis() + ms;
    forget_bands();
}

void RoundDisplay::profile()
{
    // Finish the frame in progress, then render every home view / screensaver off-screen
    while (m_next_band >= 0) pump();
    tx_wait();
    const uint8_t layout = m_layout, view = m_view, theme = m_saver_theme;
    const bool overlay = m_overlay, saver = m_saver_active, boot = m_boot_active;
    float axes[6];
    memcpy(axes, m_axes, sizeof(axes));
    m_view = VIEW_HOME;
    m_overlay = false;
    m_boot_active = false;
    const uint32_t now = millis();
    for (int kind = 0; kind < 2; ++kind) {
        for (uint8_t i = 0; i < (kind == 0 ? OledDisplay::LAYOUT_COUNT : OledDisplay::SAVER_THEME_COUNT); ++i) {
            m_saver_active = kind == 1;
            if (kind == 0) {
                m_layout = i;
                round_home::reset(i, now);
            }
            else {
                m_saver_theme = i;
                round_saver::reset(i, now);
            }
            uint32_t sum = 0, worst = 0, n = 0, bw[kBands] = {0};
            rgfx::g_prof_us[0] = rgfx::g_prof_us[1] = rgfx::g_prof_us[2] = 0;
            for (int f = 0; f < 4; ++f) {
                const float t = f * 0.7f;
                for (int a = 0; a < 6; ++a) m_axes[a] = 0.6f * sinf(t + a);
                startFrame(now + f * 33);
                for (int b = 0; b < kBands; ++b) {
                    const uint32_t t0 = time_us_32();
                    renderBand(b, 0);
                    const uint32_t dt = time_us_32() - t0;
                    sum += dt;
                    ++n;
                    if (dt > worst) worst = dt;
                    if (dt > bw[b]) bw[b] = dt;
                }
            }
            // Static layer cache check: the cached picture must equal a full redraw
            uint32_t diff = 0, diff_max = 0;
            if (kind == 0 && m_fstatic_sig) {
                const uint32_t sig = m_fstatic_sig;
                for (int b = 0; b < kBands; ++b) {
                    m_fstatic_sig = 0;
                    renderBand(b, 0);
                    m_fstatic_sig = sig;
                    renderBand(b, 1);
                    for (int k = 0; k < kW * kBandH; ++k) {
                        const uint16_t p = g_buf[0][k], q = g_buf[1][k];
                        if (p == q) continue;
                        ++diff;
                        // largest channel difference in 8-bit steps
                        const int dr = abs((p >> 11) - (q >> 11)) * 8, dg = abs(((p >> 5) & 63) - ((q >> 5) & 63)) * 4, db = abs((p & 31) - (q & 31)) * 8;
                        diff_max = max(diff_max, static_cast<uint32_t>(max(dr, max(dg, db))));
                    }
                }
            }
            Serial.printf("#PROF %s %u band_avg=%luus band_max=%luus frame=%luus ring=%lu line=%lu text=%lu cached=%d diff=%lu diff_max=%lu\r\n", kind ? "saver" : "home", i,
                          static_cast<unsigned long>(sum / n), static_cast<unsigned long>(worst), static_cast<unsigned long>(sum / 4),
                          static_cast<unsigned long>(rgfx::g_prof_us[0] / 4), static_cast<unsigned long>(rgfx::g_prof_us[1] / 4), static_cast<unsigned long>(rgfx::g_prof_us[2] / 4),
                          m_fstatic_sig ? 1 : 0, static_cast<unsigned long>(diff), static_cast<unsigned long>(diff_max));
            Serial.printf("#PROF   bands_max=%lu %lu %lu %lu %lu %lu\r\n", static_cast<unsigned long>(bw[0]), static_cast<unsigned long>(bw[1]), static_cast<unsigned long>(bw[2]),
                          static_cast<unsigned long>(bw[3]), static_cast<unsigned long>(bw[4]), static_cast<unsigned long>(bw[5]));
        }
    }
    // The menu wheel (only when the menu has been opened since boot)
    if (g_list.valid) {
        m_saver_active = false;
        m_layout = layout;
        m_view = VIEW_LIST;
        uint32_t sum = 0, worst = 0;
        startFrame(now);
        for (int b = 0; b < kBands; ++b) {
            const uint32_t t0 = time_us_32();
            renderBand(b, 0);
            const uint32_t dt = time_us_32() - t0;
            sum += dt;
            if (dt > worst) worst = dt;
        }
        Serial.printf("#PROF menu band_avg=%luus band_max=%luus frame=%luus\r\n", static_cast<unsigned long>(sum / kBands),
                      static_cast<unsigned long>(worst), static_cast<unsigned long>(sum));
    }
    // Hidden game (only when it isn't running: starting it resets the game)
    if (view != VIEW_GAME) {
        games::start(games::GAME_MAZE, m_language, now, round_game_u8g2());
        for (int ph = 0; ph < 2; ++ph) {
            const uint32_t t0 = time_us_32();
            round_doom::begin_frame(now, ph == 0 ? games::View::READY : games::View::PLAYING);
            const uint32_t cast = time_us_32() - t0;
            uint32_t sum = 0, worst = 0;
            for (int b = 0; b < kBands; ++b) {
                begin_band(g_buf[0], b);
                const uint32_t t1 = time_us_32();
                round_doom::render();
                const uint32_t dt = time_us_32() - t1;
                sum += dt;
                if (dt > worst) worst = dt;
            }
            Serial.printf("#PROF game %s cast=%luus band_avg=%luus band_max=%luus frame=%luus\r\n", ph ? "playing" : "ready", static_cast<unsigned long>(cast),
                          static_cast<unsigned long>(sum / kBands), static_cast<unsigned long>(worst), static_cast<unsigned long>(sum + cast));
        }
    }
    m_next_band = -1;
    m_ready_band = -1;
    memcpy(m_axes, axes, sizeof(axes));
    m_layout = layout;
    m_view = view;
    m_overlay = overlay;
    m_saver_active = saver;
    m_boot_active = boot;
    m_saver_theme = theme;
    round_home::reset(m_layout, millis());
    round_saver::reset(m_saver_theme, millis());
    forget_bands();
    m_dirty = true;
}

void RoundDisplay::stats(char* out, size_t size) const
{
    const bool stale = millis() - g_st.win_ms > 2000;
    snprintf(out, size, "#LCD fps=%u bands_sent=%u bands_skipped=%u render_avg=%uus render_max=%uus frame_avg=%uus sys=%luMHz peri=%luMHz spi=%luHz view=%u layout=%u saver=%u",
             stale ? 0u : g_st.fps, stale ? 0u : g_st.sent_s, stale ? 0u : g_st.skipped_s, g_st.render_avg, g_st.render_max_s, g_st.frame_avg,
             static_cast<unsigned long>(frequency_count_khz(CLOCKS_FC0_SRC_VALUE_CLK_SYS) / 1000),
             static_cast<unsigned long>(frequency_count_khz(CLOCKS_FC0_SRC_VALUE_CLK_PERI) / 1000),
             static_cast<unsigned long>(spi_get_baudrate(spi1)), m_view, m_layout, m_saver_active ? 1u : 0u);
}

// =============================================================================
// Rendering (per band; everything uses the frame's snapshot m_f*)

void RoundDisplay::renderBand(int band, int buf)
{
    // Screensavers, the game and the boot animation keep their own dark look; everything else
    // uses the theme + wallpaper (begin_band paints the background)
    const bool plain = m_boot_active || m_fsaver ||
                       (m_ftrans == TRANS_NONE && (m_fview == VIEW_GAME || m_fview == VIEW_SAVER_PREVIEW));
    set_plain(plain);
    begin_band(g_buf[buf], band);
    if (m_fcrt >= 0.0f) {
        composeCrt(band, buf);
        return;
    }
    if (m_boot_active) {
        renderBoot();
        return;
    }
    const bool iris = m_fclip < 200.0f;
    if (iris) set_clip_radius(m_fclip);
    if (m_ftrans != TRANS_NONE) {
        // Home below, the menu view inside a growing / shrinking circle
        renderBase();
        const float r = m_ftrans_r;
        set_clip_radius(iris ? fminf(r, m_fclip) : r);
        fill_background(); // inside the circle
        renderView(m_trans_view);
        set_clip_radius(iris ? m_fclip : 1000.0f);
        if (r > 2.0f && r < 120.0f) circle(kCx, kCy, r, 2.0f, kAccent);
    }
    else {
        renderView(m_fview);
        if (!iris && isSweepView(m_fview)) {
            uint16_t* const cache = g_static + band * kW * kBandH;
            if (m_fsweep >= 0.0f) {
                composeSweep(band, buf);
            }
            else {
                // keep the last full menu frame as the "old screen" of the next sweep
                memcpy(cache, g_buf[buf], sizeof(uint16_t) * kW * kBandH);
                g_static_sig[band] = 0; // the home view's static layer has to be redrawn
                m_capture_mask |= static_cast<uint8_t>(1u << band);
            }
        }
    }
    set_clip_radius(1000.0f);
    if (iris && m_fclip > 2.0f && m_fclip < 120.0f) circle(kCx, kCy, m_fclip, 2.0f, scale(kAccent, 0.8f));
}

// CRT effect: renders the current screen once, completely, into g_static (the picture the
// effect collapses / opens). g_static is also the home static-layer cache and the menu slide's
// old screen, so both are invalidated.
void RoundDisplay::captureCrt(uint32_t now)
{
    while (m_next_band >= 0) pump();
    tx_wait();
    const bool crt = m_crt;
    m_crt = false; // render the screen itself, not the effect
    startFrame(now);
    m_fstatic_sig = 0; // full redraw: the cache is overwritten below
    m_fsweep = -1.0f;
    for (int b = 0; b < kBands; ++b) {
        renderBand(b, 0);
        memcpy(g_static + b * kW * kBandH, g_buf[0], sizeof(uint16_t) * kW * kBandH);
    }
    for (int b = 0; b < kBands; ++b) g_static_sig[b] = 0;
    m_capture_mask = 0;
    m_sweep = false;
    m_next_band = -1;
    m_ready_band = -1;
    m_crt = crt;
}

// Old CRT TV switching off (m_fcrt 0 -> 1; switching on runs it backwards): the picture
// squashes vertically into a glowing horizontal line, the line shrinks into a dot in the
// center, the dot fades. The band starts black (begin_band).
void RoundDisplay::composeCrt(int band, int buf)
{
    constexpr uint16_t kPhosphor = rgb(225, 238, 255);
    const float p = m_fcrt;
    uint16_t* const nb = g_buf[buf];
    const int y0 = band * kBandH;
    if (p < 0.5f) {
        const float q = p / 0.5f;
        const float h = fmaxf(3.0f, 240.0f * (1.0f - q * q));            // picture height
        const uint32_t glow = static_cast<uint32_t>(q * q * 0.85f * 32.0f); // raster brightens as it squashes
        for (int r = 0; r < kBandH; ++r) {
            const float dy = y0 + r + 0.5f - kCy;
            if (fabsf(dy) > h * 0.5f) continue;
            int sy = static_cast<int>(kCy + dy * 240.0f / h);
            sy = sy < 0 ? 0 : (sy > kH - 1 ? kH - 1 : sy);
            const uint16_t* src = g_static + sy * kW;
            uint16_t* dst = nb + r * kW;
            if (glow == 0) memcpy(dst, src, sizeof(uint16_t) * kW);
            else for (int x = 0; x < kW; ++x) dst[x] = blend(src[x], kPhosphor, glow);
        }
        return;
    }
    if (y0 > kCy + 24 || y0 + kBandH < kCy - 24) return;
    if (p < 0.8f) {
        // glowing line, shrinking toward the center
        const float q = (p - 0.5f) / 0.3f;
        const float hw = fmaxf(2.0f, 120.0f * (1.0f - q * q * (3.0f - 2.0f * q)));
        const float bright = 1.0f - 0.25f * q;
        for (int r = 0; r < kBandH; ++r) {
            const float dy = fabsf(y0 + r + 0.5f - kCy);
            const float vy = dy < 1.5f ? 1.0f : expf(-(dy - 1.5f) / 2.2f);
            if (vy < 0.02f) continue;
            uint16_t* dst = nb + r * kW;
            for (int x = 0; x < kW; ++x) {
                const float dx = fabsf(x + 0.5f - kCx);
                const float vx = dx < hw ? 1.0f : expf(-(dx - hw) / 3.0f);
                const float v = vx * vy * bright;
                if (v < 0.02f) continue;
                dst[x] = blend(0, kPhosphor, static_cast<uint32_t>(fminf(v, 1.0f) * 32.0f));
            }
        }
        return;
    }
    // bright dot fading out
    const float q = (p - 0.8f) / 0.2f;
    const float k = (1.0f - q) * (1.0f - q);
    const float rd = 1.5f + 2.5f * (1.0f - q);
    for (int r = 0; r < kBandH; ++r) {
        const float dy = y0 + r + 0.5f - kCy;
        if (fabsf(dy) > 20.0f) continue;
        uint16_t* dst = nb + r * kW;
        for (int x = 100; x < 140; ++x) {
            const float dx = x + 0.5f - kCx;
            const float d = sqrtf(dx * dx + dy * dy);
            const float v = (d < rd ? 1.0f : expf(-(d - rd) / 3.5f)) * k;
            if (v < 0.02f) continue;
            dst[x] = blend(0, kPhosphor, static_cast<uint32_t>(fminf(v, 1.0f) * 32.0f));
        }
    }
}

// Target brightness of the editor's twist arrows: 0 = faded (first / last value), 1 = lit
void RoundDisplay::arrowTargets(uint8_t view, float out[2]) const
{
    out[0] = out[1] = 1.0f;
    if (view == VIEW_EDITOR) {
        const EditorData& e = g_ed;
        if (e.count > 1) {
            out[0] = e.index > 0 ? 1.0f : 0.0f;
            out[1] = e.index + 1 < e.count ? 1.0f : 0.0f;
        }
    }
    else if (view == VIEW_TEXT) {
        const TextData& t = g_txt;
        const int last = t.len < t.max_len ? t.len : t.max_len - 1;
        out[0] = t.cursor > 0 ? 1.0f : 0.0f;
        out[1] = t.cursor < last ? 1.0f : 0.0f;
    }
}

// Horizontal slide between menu screens: deeper = the new screen (just rendered into the
// band) pushes in from the right and the old one (g_static) leaves to the left; back = the
// other way. Accelerate-decelerate timing like Android's AccelerateDecelerateInterpolator.
void RoundDisplay::composeSweep(int band, int buf)
{
    const float t = m_fsweep;
    const float e = 0.5f - 0.5f * cosf(t * 3.14159265f);
    const int off = static_cast<int>(e * kW + 0.5f);
    if (off >= kW) return; // new screen only
    uint16_t* const nb = g_buf[buf];
    const uint16_t* const ob = g_static + band * kW * kBandH;
    uint16_t tmp[kW];
    const int keep = kW - off; // visible width of the old screen
    for (int r = 0; r < kBandH; ++r) {
        uint16_t* const nrow = nb + r * kW;
        const uint16_t* const orow = ob + r * kW;
        memcpy(tmp, nrow, sizeof(tmp));
        if (m_sweep_dir > 0) {
            memcpy(nrow, orow + off, sizeof(uint16_t) * keep);  // old moves left
            memcpy(nrow + keep, tmp, sizeof(uint16_t) * off);   // new follows from the right
        }
        else {
            memcpy(nrow, tmp + keep, sizeof(uint16_t) * off);   // new comes from the left
            memcpy(nrow + off, orow, sizeof(uint16_t) * keep);  // old moves right
        }
    }
}

void RoundDisplay::renderView(uint8_t view)
{
    switch (view) {
        case VIEW_LIST: renderList(); break;
        case VIEW_EDITOR: renderEditor(); break;
        case VIEW_TEXT: renderText(); break;
        case VIEW_INFO: renderInfo(); break;
        case VIEW_CENTER: renderCenter(); break;
        case VIEW_MESSAGE: renderMessage(); break;
        case VIEW_CAL: renderCal(); break;
        case VIEW_CAL_RESULT: renderCalResult(); break;
        case VIEW_GAME: renderGame(); break;
        case VIEW_SAVER_PREVIEW: round_saver::render(m_saver_theme, m_fnow, m_saver_text); break;
        default: renderBase(); break;
    }
}

// Home view: the static layer comes from g_static (drawn once per look), only the moving
// parts are drawn each frame. The band is still black here (nothing drawn before).
void RoundDisplay::renderHome()
{
    if (m_fstatic_sig == 0) {
        round_home::render(m_layout, g_home_in, m_fnow);
        return;
    }
    const int band = band_y0() / kBandH;
    uint16_t* cached = g_static + band * kW * kBandH;
    if (g_static_sig[band] != m_fstatic_sig) {
        round_home::render(m_layout, g_home_in, m_fnow, round_home::LAYER_STATIC);
        memcpy(cached, band_buffer(), kW * kBandH * sizeof(uint16_t));
        g_static_sig[band] = m_fstatic_sig;
    }
    else {
        memcpy(band_buffer(), cached, kW * kBandH * sizeof(uint16_t));
    }
    round_home::render(m_layout, g_home_in, m_fnow, round_home::LAYER_DYNAMIC);
}

// Home screen / status screens (start-up, sensor error) / screensaver
void RoundDisplay::renderBase()
{
    if (m_fsaver) {
        round_saver::render(m_saver_theme, m_fnow, m_saver_text);
        return;
    }
    const uint8_t L = m_language;
    const uint16_t spin = static_cast<uint16_t>((m_fnow * 36 / 100) % 360);
    switch (m_status) {
        case Status::RUNNING:
        case Status::SLEEP:
            renderHome();
            renderToast();
            break;
        case Status::SENSOR_ERROR:
            ring(kCx, kCy, 104, 116, 0, 360, kBadDim);
            arc_round(kCx, kCy, 104, 116, spin, spin + 80.0f, kBad);
            text_c(u8g2_font_10x20_t_cyrillic, tr(L, "Помилка", "Sensor"), 120, 116, kWhite, 18);
            text_c(u8g2_font_10x20_t_cyrillic, tr(L, "датчиків", "error"), 120, 140, kWhite, 18);
            break;
        case Status::CALIBRATING:
            renderCal();
            break;
        default:
            ring(kCx, kCy, 104, 116, 0, 360, kTrack);
            arc_round(kCx, kCy, 104, 116, spin, spin + 80.0f, kAccent);
            text_c(u8g2_font_10x20_t_cyrillic, "CAD Mouse", 120, 116, kWhite, 18);
            text_c(u8g2_font_9x15_t_cyrillic, FIRMWARE_VERSION, 120, 140, kGray, 14);
            break;
    }
}

void RoundDisplay::renderToast()
{
    if (!m_ftoast_on) return;
    // The home screen fades behind it (the background / wallpaper stays), so nothing peeks out;
    // the fade follows the slide
    const uint32_t fade = static_cast<uint32_t>(lroundf(28.0f * fminf(1.0f, fmaxf(0.0f, m_ftoast))));
    if (fade) {
        uint16_t* const buf = band_buffer();
        uint16_t bg[kW];
        for (int y = band_y0(); y < band_y1(); ++y) {
            background_row(y, bg);
            uint16_t* row = buf + (y - band_y0()) * kW;
            for (int x = 0; x < kW; ++x) row[x] = blend(row[x], bg[x], fade);
        }
    }
    // slides up from below the screen with an overshoot (m_ftoast, set in startFrame)
    const int dy = static_cast<int>(lroundf((1.0f - m_ftoast) * kToastTravel));
    if (!band_hits(80 + dy, 160 + dy)) return;
    // Pill over the center sized to the text (one line, or two in a taller pill): liquid glass over
    // a wallpaper (cache slot 1, box <= 170 px wide), else solid with an accent rim
    const uint8_t* const font = u8g2_font_9x15_t_cyrillic;
    const int w = text_width(font, m_toast_text);
    const bool two = w > 146;
    const float r = two ? 30.0f : 24.0f;
    // Straight half-length in 12 px steps, so similar texts (e.g. "... on" / "... off") share one
    // cached glass box instead of rebuilding it; 59 keeps the box (2 hw + 2 r + 2) within 170 px
    const float hw = two ? 54.0f : fminf(59.0f, ceilf(fmaxf(0.0f, w * 0.5f - 8.0f) / 12.0f) * 12.0f);
    // the glass is built at the rest position and moved as it is (no rebuild per frame)
    if (!wallpaper_shown()) fill_pill(kCx - hw, kCx + hw, kCy + dy, r + 2.0f, kAccent, 1.0f);
    glass_pill(kCx - hw, kCx + hw, kCy, r, kPanel, 1, dy);
    if (!two) text_c(font, m_toast_text, 120, 126 + dy, kWhite, 14);
    else wrap_c(font, m_toast_text, 117, 18, 2, kWhite, 46, dy);
}

// Settings list as a wheel: the selected row sits in a fixed pill in the middle, the
// neighbours fade towards the top and bottom; value under the label inside the pill.
// How much of row's check mark is drawn (eased): drawing in, erasing, or steady
float RoundDisplay::checkLevel(int row, bool checked) const
{
    float t = -1.0f;
    if (row == m_chk_row) t = m_chk_t;
    else if (row == m_chk_old) t = m_chk_old_t;
    if (t < 0.0f) return checked ? 1.0f : 0.0f;
    return ease_in_out(t);
}

void RoundDisplay::renderList()
{
    const ListData& d = g_list;
    const float pos = m_flist_pos;
    constexpr float kPitch = 38.0f;
    const bool help = d.helps[d.cursor][0] && m_fnow - d.cursor_ms >= kHelpDelayMs;

    // Selection pill (rounded ends)
    if (band_hits(96, 144)) {
        // liquid glass over a wallpaper (cached, see rgfx::glass_pill), solid on a plain background
        glass_pill(54.0f, 186.0f, 120.0f, 22.0f, kPanel);
    }

    for (int i = 0; i < d.count; ++i) {
        const float dd = i - pos;
        const float ad = fabsf(dd);
        if (ad > 2.2f) continue;
        if (help && dd > 0.5f) continue; // the help text takes the lower part
        const float y = 120.0f + dd * kPitch;
        if (!band_hits(static_cast<int>(y - 30), static_cast<int>(y + 30))) continue;
        const bool disabled = d.flags[i] & OledDisplay::MENU_ROW_DISABLED;
        const float a = clamp01(1.0f - ad * 0.42f);
        const uint16_t base = disabled ? kDarkGray : (ad < 0.5f ? kWhite : kGray);
        const uint16_t col = scale(base, ad < 0.5f ? 1.0f : a);
        const float near = clamp01(1.0f - ad * 2.0f); // 1 = in the pill
        // Submenu rows: arrow in the right end of the row instead of a ">" value; a long label
        // moves left so it stays clear of the arrow
        const bool submenu = d.flags[i] & OledDisplay::MENU_ROW_SUBMENU;
        const char* value = submenu && strcmp(d.values[i], ">") == 0 ? "" : d.values[i];
        const float chk = checkLevel(i, d.flags[i] & OledDisplay::MENU_ROW_CHECKED);
        int lx = 120;
        if (submenu || chk > 0.0f) {
            const int right = 120 + (text_width(u8g2_font_9x15_t_cyrillic, d.labels[i]) + 1) / 2;
            if (right > 177) lx -= right - 177;
            const uint16_t ic = scale(disabled ? kDarkGray : kAccent, ad < 0.5f ? 1.0f : a * 0.8f);
            if (submenu) submenu_arrow(191.0f, y, ic);
            else check_mark(184.5f, y, ic, chk); // same margin to the pill's top, bottom and right end
        }
        if (value[0] && near > 0.0f) {
            text_c(u8g2_font_9x15_t_cyrillic, d.labels[i], lx, static_cast<int>(lroundf(y - 2.0f * near + 5.0f * (1.0f - near))), col, 14);
            text_c(u8g2_font_7x13_t_cyrillic, value, lx, static_cast<int>(lroundf(y + 15.0f)), scale(disabled ? kDarkGray : kAccent, near), 12);
        }
        else {
            text_c(u8g2_font_9x15_t_cyrillic, d.labels[i], lx, static_cast<int>(lroundf(y + 5.0f)), col, 14);
        }
        if ((d.flags[i] & OledDisplay::MENU_ROW_DIVIDER) && i > 0) {
            const float yd = y - kPitch * 0.5f;
            for (int k = -2; k <= 2; ++k) disc(120.0f + k * 7.0f, yd, 1.2f, scale(kDarkGray, a));
        }
    }

    // Title on top of everything: rows scrolled up into the title area are cleared above
    // kTitleClear and fade out over the kTitleFade rows below it
    constexpr int kTitleClear = 50, kTitleFade = 8;
    if (band_y0() < kTitleClear + kTitleFade) {
        uint16_t* const buf = band_buffer();
        const int y1 = min(band_y1(), kTitleClear + kTitleFade);
        for (int y = band_y0(); y < y1; ++y) {
            uint16_t* row = buf + (y - band_y0()) * kW;
            if (y < kTitleClear) {
                background_row(y, row);
                continue;
            }
            uint16_t bg[kW];
            background_row(y, bg);
            const uint32_t k = static_cast<uint32_t>((y - kTitleClear + 1) * 32 / (kTitleFade + 1));
            for (int x = 0; x < kW; ++x) row[x] = blend(bg[x], row[x], k);
        }
        text_c(u8g2_font_9x15_t_cyrillic, d.title, 120, 42, kAccent, 14);
    }

    if (help) {
        wrap_c(u8g2_font_7x13_t_cyrillic, d.helps[d.cursor], 166, 16, 3, kGray, 12);
    }
    if (d.count > 1) scroll_arc(pos, d.count - 1);
}

void RoundDisplay::renderEditor()
{
    const EditorData& e = g_ed;
    text_c(u8g2_font_9x15_t_cyrillic, e.label, 120, 60, kGray, 14);

    // Position in the range: 270 deg arc through the top with a knob at the value
    const bool known = e.count > 1;
    if (known) {
        const float t = m_arc_t; // eased toward e.index / (count - 1) in startFrame
        arc_round(kCx, kCy, 106, 114, -135, 135, kTrack);
        if (t > 0.0f) arc_round(kCx, kCy, 106, 114, -135, -135 + 270.0f * t, kAccent);
        const float a = -135 + 270.0f * t;
        disc(px(kCx, 110, a), py(kCy, 110, a), 7.0f, kWhite);
    }
    // Twist the knob to change the value: counterclockwise = previous, clockwise = next
    // At the first / last value that direction's arrow fades out (eased in startFrame)
    twist_arrow(false, blend(kAccentDim, kAccent, static_cast<uint32_t>(ease_in_out(m_arrow[0]) * 32.0f + 0.5f)));
    twist_arrow(true, blend(kAccentDim, kAccent, static_cast<uint32_t>(ease_in_out(m_arrow[1]) * 32.0f + 0.5f)));

    const int vb = e.speed ? 132 : 138;
    if (is_ascii(e.value) && text_width(u8g2_font_logisoso32_tr, e.value) <= 150) {
        text_c(u8g2_font_logisoso32_tr, e.value, 120, vb, kWhite, 34);
    }
    else if (text_width(u8g2_font_10x20_t_cyrillic, e.value) <= 150) {
        text_c(u8g2_font_10x20_t_cyrillic, e.value, 120, vb - 6, kWhite, 18);
    }
    else {
        text_c(u8g2_font_9x15_t_cyrillic, e.value, 120, vb - 8, kWhite, 14);
    }
    if (e.speed) {
        speed_steps(e.speed, kAccent);
        wrap_c(u8g2_font_7x13_t_cyrillic, e.hint, 206, 14, 1, kGray, 6);
    }
    else {
        wrap_c(u8g2_font_7x13_t_cyrillic, e.hint, 180, 15, 2, kGray, 10);
    }
}

void RoundDisplay::renderText()
{
    const TextData& t = g_txt;
    text_c(u8g2_font_9x15_t_cyrillic, t.title, 120, 60, kGray, 14);
    constexpr int kCell = 13;
    const int cells = t.len < t.max_len ? t.len + 1 : t.len;
    const int x0 = 120 - cells * kCell / 2;
    for (uint8_t i = 0; i < t.len; ++i) {
        const int w = text_width(u8g2_font_10x20_t_cyrillic, t.chars[i]);
        text(u8g2_font_10x20_t_cyrillic, t.chars[i], x0 + i * kCell + (kCell - w) / 2, 130, i == t.cursor ? kWhite : kGray, 18);
    }
    const float cx = x0 + t.cursor * kCell + kCell * 0.5f;
    capsule(cx - 4.5f, 137, cx + 4.5f, 137, 1.3f, kAccent);
    chevron(cx, 100, 2, 5, kAccent);
    chevron(cx, 150, 3, 5, kAccent);
    // Twist the knob to move the cursor (counterclockwise = left, clockwise = right)
    const int last = t.len < t.max_len ? t.len : t.max_len - 1;
    (void)last;
    twist_arrow(false, blend(kAccentDim, kAccent, static_cast<uint32_t>(ease_in_out(m_arrow[0]) * 32.0f + 0.5f))); // faded at the first / last position
    twist_arrow(true, blend(kAccentDim, kAccent, static_cast<uint32_t>(ease_in_out(m_arrow[1]) * 32.0f + 0.5f)));
    char counter[12];
    snprintf(counter, sizeof(counter), "%u/%u", t.len, t.max_len);
    text_c(u8g2_font_7x13_t_cyrillic, counter, 120, 174, kDarkGray, 12);
    wrap_c(u8g2_font_7x13_t_cyrillic, t.hint, 194, 15, 2, kGray, 10);
}

// Read-only list: 4 entries, label (small, gray) over value (white), centered
void RoundDisplay::renderInfo()
{
    const InfoData& d = g_info;
    text_c(u8g2_font_9x15_t_cyrillic, d.title, 120, 40, kAccent, 14);
    for (uint8_t row = 0; row < 4 && d.first + row < d.count; ++row) {
        const uint8_t i = d.first + row;
        const int y = 66 + row * 38;
        if (!band_hits(y - 16, y + 24)) continue;
        if (i == d.highlight) {
            const float hw = chord_half(y + 4) - 30.0f;
            fill_rect(static_cast<int>(120 - hw), y - 14, static_cast<int>(hw * 2), 34, kPanel);
            fill_disc(120 - hw, y + 3, 17, kPanel);
            fill_disc(120 + hw, y + 3, 17, kPanel);
        }
        text_c(u8g2_font_7x13_t_cyrillic, d.labels[i], 120, y, i == d.highlight ? kAccent : kGray, 12);
        text_c(d.small ? u8g2_font_7x13_t_cyrillic : u8g2_font_9x15_t_cyrillic, d.values[i], 120, y + 16, kWhite, 14);
    }
    if (d.count > 4) scroll_arc(d.first, d.count - 4);
}

// Diagnostics "Center": round top-view plot (crosshair = calibrated center, amber + = real
// rest center, cyan dot = live pose), Z on an arc at the right rim, values below.
void RoundDisplay::renderCenter()
{
    const CenterData& c = g_center;
    float m = 0.0f;
    for (int i = 0; i < 3; ++i) m = fmaxf(m, fmaxf(fabsf(c.rest[i]), fabsf(c.live[i])));
    static const int kSteps[] = {100, 200, 500, 1000, 2000, 5000};
    int sc = kSteps[5];
    for (int s : kSteps) {
        if (m * 1.1f <= s) {
            sc = s;
            break;
        }
    }
    char buf[48];
    snprintf(buf, sizeof(buf), "%s, %s", c.title, c.unit);
    text_c(u8g2_font_9x15_t_cyrillic, buf, 120, 38, kAccent, 14);
    snprintf(buf, sizeof(buf), "\xC2\xB1%d", sc);
    text_c(u8g2_font_7x13_t_cyrillic, buf, 120, 54, kGray, 12);

    constexpr float pcx = 120.0f, pcy = 116.0f, R = 54.0f;
    if (band_hits(static_cast<int>(pcy - R - 2), static_cast<int>(pcy + R + 2))) {
        circle(pcx, pcy, R, 1.5f, kDarkGray);
        circle(pcx, pcy, R * 0.5f, 1.0f, kTrack);
        line(pcx - R + 2, pcy, pcx + R - 2, pcy, kTrack);
        line(pcx, pcy - R + 2, pcx, pcy + R - 2, kTrack);
        auto map = [&](float x, float y, float& ox, float& oy) {
            float u = x / sc * (R - 4), v = y / sc * (R - 4);
            const float l = sqrtf(u * u + v * v);
            if (l > R - 4) {
                u *= (R - 4) / l;
                v *= (R - 4) / l;
            }
            ox = pcx + u;
            oy = pcy - v;
        };
        float rx, ry, lx, ly;
        map(c.rest[0], c.rest[1], rx, ry);
        map(c.live[0], c.live[1], lx, ly);
        capsule(rx - 5, ry, rx + 5, ry, 1.1f, kAmber);
        capsule(rx, ry - 5, rx, ry + 5, 1.1f, kAmber);
        disc(lx, ly, 3.2f, kAccent);
    }
    // Z: arc on the right rim, zero at 90 deg, +z towards the top
    auto zang = [&](float z) {
        float k = z / sc;
        k = k < -1 ? -1 : (k > 1 ? 1 : k);
        return 90.0f - k * 38.0f;
    };
    ring(kCx, kCy, 104, 110, 50, 130, kTrack);
    ring(kCx, kCy, 101, 113, 89.3f, 90.7f, kTick);
    const float az = zang(c.rest[2]);
    ring(kCx, kCy, 100, 114, az - 1.2f, az + 1.2f, kAmber);
    const float al = zang(c.live[2]);
    disc(px(kCx, 107, al), py(kCy, 107, al), 3.2f, kAccent);

    const float d = sqrtf(c.rest[0] * c.rest[0] + c.rest[1] * c.rest[1] + c.rest[2] * c.rest[2]);
    snprintf(buf, sizeof(buf), "X %ld  Y %ld", lroundf(c.rest[0]), lroundf(c.rest[1]));
    text_c(u8g2_font_7x13_t_cyrillic, buf, 120, 190, kWhite, 12);
    snprintf(buf, sizeof(buf), "Z %ld  |d| %ld", lroundf(c.rest[2]), lroundf(d));
    text_c(u8g2_font_7x13_t_cyrillic, buf, 120, 206, kWhite, 12);
}

void RoundDisplay::renderMessage()
{
    circle(kCx, kCy, 112, 2.0f, kAccentDim);
    text_c(u8g2_font_10x20_t_cyrillic, g_msg.l1, 120, 118, kWhite, 18);
    text_c(u8g2_font_9x15_t_cyrillic, g_msg.l2, 120, 144, kAccent, 14);
}

void RoundDisplay::renderCal()
{
    const uint8_t L = m_language;
    char num[12];
    text_c(u8g2_font_9x15_t_cyrillic, tr(L, "КАЛІБРУВАННЯ", "CALIBRATION"), 120, 80, kGray, 14);
    if (g_cal.stage == 2) {
        const uint16_t spin = static_cast<uint16_t>((m_fnow * 36 / 100) % 360);
        ring(kCx, kCy, 104, 116, 0, 360, kTrack);
        arc_round(kCx, kCy, 104, 116, spin, spin + 80.0f, kAccent);
        text_c(u8g2_font_10x20_t_cyrillic, tr(L, "Обчислення", "Computing"), 120, 130, kWhite, 18);
        return;
    }
    const uint16_t col = g_cal.stage == 0 ? kAmber : kAccent;
    ring(kCx, kCy, 104, 116, 0, 360, kTrack);
    if (g_cal.percent > 0) arc_round(kCx, kCy, 104, 116, 0, g_cal.percent * 3.6f, col);
    if (g_cal.stage == 0) {
        text_c(u8g2_font_10x20_t_cyrillic, tr(L, "Не торкайтесь", "Hands off"), 120, 126, kAmber, 18);
        text_c(u8g2_font_9x15_t_cyrillic, tr(L, "ручки", "the knob"), 120, 148, kGray, 14);
    }
    else {
        snprintf(num, sizeof(num), "%u", static_cast<unsigned>(g_cal.percent));
        percent_c(u8g2_font_logisoso32_tn, num, 134, kWhite);
        text_c(u8g2_font_9x15_t_cyrillic, tr(L, "Збір даних", "Collecting"), 120, 160, kGray, 14);
    }
    if (g_cal.cancel) {
        text_c(u8g2_font_7x13_t_cyrillic, tr(L, "права кнопка – відміна", "right button: cancel"), 120, 186, kDarkGray, 12);
    }
}

void RoundDisplay::renderCalResult()
{
    const uint8_t L = m_language;
    const CalResult r = static_cast<CalResult>(g_cal.result);
    const bool ok = r == CalResult::SUCCESS || r == CalResult::SUCCESS_NOT_SAVED;
    const uint16_t col = r == CalResult::SUCCESS ? kGood : (ok ? kAmber : kBad);
    ring(kCx, kCy, 104, 116, 0, 360, col);
    // the mark draws along its path (cross: one stroke after the other)
    const float p = ease_in_out(static_cast<float>(static_cast<int32_t>(m_fnow - m_cal_result_ms - kCalMarkDelayMs)) / kCalMarkMs);
    if (ok) {
        path2(100, 96, 113, 109, 140, 80, 4.5f, col, p);
    }
    else {
        stroke(104, 78, 136, 110, 4.5f, col, p * 2.0f);
        stroke(136, 78, 104, 110, 4.5f, col, p * 2.0f - 1.0f);
    }
    const char* l1 = "";
    const char* l2 = "";
    switch (r) {
        case CalResult::SUCCESS: l1 = tr(L, "Готово", "Done"); l2 = tr(L, "Калібровано", "Calibrated"); break;
        case CalResult::SUCCESS_NOT_SAVED: l1 = tr(L, "Готово", "Done"); l2 = tr(L, "не збережено", "not saved"); break;
        case CalResult::FAILED_KEPT_PREVIOUS: l1 = tr(L, "Помилка", "Failed"); l2 = tr(L, "діє попереднє", "previous kept"); break;
        case CalResult::FAILED_NO_CALIBRATION: l1 = tr(L, "Помилка", "Failed"); l2 = tr(L, "немає калібрування", "no calibration"); break;
        case CalResult::TIMEOUT: l1 = tr(L, "Тайм-аут", "Timeout"); l2 = tr(L, "немає даних", "no sensor data"); break;
    }
    text_c(u8g2_font_10x20_t_cyrillic, l1, 120, 146, kWhite, 18);
    text_c(u8g2_font_9x15_t_cyrillic, l2, 120, 168, kGray, 14);
}

// Hidden game: drawn in color by round_doom (textured raycaster) from the game's state
void RoundDisplay::renderGame()
{
    round_doom::render();
}

// Power-up: X/Y/Z colored rings sweep in, a cube-in-cube spins in the middle, the title
// fades in and the version types out; the screen then irises shut and the home screen opens.
void RoundDisplay::renderBoot()
{
    const float t = static_cast<float>(m_fnow - m_boot_ms);
    const float close = clamp01((t - (kBootMs - 350.0f)) / 350.0f);
    if (close > 0.0f) set_clip_radius(124.0f * (1.0f - ease_in(close)));
    for (int k = 0; k < 3; ++k) {
        const float p = ease_out((t - k * 160.0f) / 750.0f);
        if (p <= 0.0f) continue;
        const float r = 113.0f - k * 9.0f;
        const float a0 = -90.0f + k * 40.0f;
        // arc_round insets its rounded caps by the cap radius at both ends: sweep 2 cap radii
        // further so the finished ring closes without a pinch where the caps meet
        const float span = 360.0f + 2.0f * 2.5f / r * 57.2957795f;
        arc_round(kCx, kCy, r - 2.5f, r + 2.5f, a0, a0 + span * p, kAxisColor[k]);
    }
    const float grow = ease_out(t / 600.0f);
    const float ang = t * 0.0016f;
    draw_cube(kCx, 100, 30.0f * grow, ang, ang * 0.7f + 0.4f, kWhite, 1.0f);
    draw_cube(kCx, 100, 14.0f * grow, -ang * 1.3f, ang * 0.9f, kAccent, 0.9f);
    const float title = clamp01((t - 900.0f) / 600.0f);
    if (title > 0.0f) text_c(u8g2_font_10x20_t_cyrillic, "CAD Mouse", 120, 162, scale(kWhite, title), 18);
    const float typ = clamp01((t - 1500.0f) / 900.0f);
    if (typ > 0.0f) {
        char v[32];
        copy_text(v, sizeof(v), FIRMWARE_VERSION);
        const size_t n = static_cast<size_t>(strlen(v) * typ + 0.5f);
        v[n < sizeof(v) ? n : sizeof(v) - 1] = 0;
        text_c(u8g2_font_7x13_t_cyrillic, v, 120, 184, kGray, 12);
    }
    set_clip_radius(1000.0f);
}

#else // !ROUND_LCD_ENABLED: stubs, the library is only used by the round LCD build

void RoundDisplay::begin() {}
void RoundDisplay::update(Status, uint8_t, float) {}
void RoundDisplay::stats(char* out, size_t size) const { if (size) out[0] = 0; }
void RoundDisplay::profile() {}
void RoundDisplay::bench(uint32_t) {}
void RoundDisplay::setAxes(const float*) {}
void RoundDisplay::setContrast(uint8_t) {}
void RoundDisplay::setLanguage(uint8_t) {}
void RoundDisplay::setStyle(uint8_t, uint8_t) {}
void RoundDisplay::setPrecision(bool, float) {}
void RoundDisplay::setLayout(uint8_t) {}
void RoundDisplay::setScreensaverTheme(uint8_t) {}
void RoundDisplay::setScreensaverText(const char*) {}
void RoundDisplay::startSaverPreview(uint8_t) {}
void RoundDisplay::endSaverPreview() {}
void RoundDisplay::startHomePreview(uint8_t) {}
void RoundDisplay::endHomePreview() {}
void RoundDisplay::toast(const char*, uint32_t) {}
void RoundDisplay::drawMenu(const char*, const char* const*, const char* const*, uint8_t, uint8_t, const char* const*, const uint8_t*) {}
void RoundDisplay::drawTextEditor(const char*, const char* const*, uint8_t, uint8_t, uint8_t, const char*) {}
void RoundDisplay::drawEditor(const char*, const char*, const char*, uint8_t, uint8_t, uint8_t) {}
void RoundDisplay::drawInfo(const char*, const char* const*, const char* const*, uint8_t, uint8_t, bool, int8_t) {}
void RoundDisplay::drawCenter(const char*, const float*, const float*, const char*) {}
void RoundDisplay::drawMessage(const char*, const char*) {}
U8G2* RoundDisplay::beginCustom() { return nullptr; }
void RoundDisplay::release() {}
void RoundDisplay::drawCalibration(uint8_t, uint8_t, bool) {}
void RoundDisplay::showCalibrationResult(CalResult) {}
void RoundDisplay::startBootAnimation() {}

#endif
