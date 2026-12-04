#include "round_gfx.h"
#include "round_fonts.h"

#if ROUND_LCD_ENABLED

#include <Arduino_GFX.h>
#include <math.h>

namespace rgfx {
    // Palette: dark theme values (constant-initialized, so usable from any static init)
    uint16_t kBlack = rgb(0, 0, 0);
    uint16_t kWhite = rgb(235, 238, 245);
    uint16_t kGray = rgb(140, 145, 160);
    uint16_t kDarkGray = rgb(70, 74, 86);
    uint16_t kTrack = rgb(28, 30, 38);
    uint16_t kTick = rgb(90, 95, 110);
    uint16_t kAccent = rgb(0, 190, 230);
    uint16_t kAccentDim = rgb(0, 45, 58);
    uint16_t kAmber = rgb(255, 170, 0);
    uint16_t kGood = rgb(60, 210, 100);
    uint16_t kBad = rgb(235, 60, 60);
    uint16_t kBadDim = rgb(60, 14, 14);
    uint16_t kPanel = rgb(26, 30, 42);
    uint16_t kAxisColor[3] = {rgb(240, 80, 80), rgb(80, 215, 100), rgb(80, 150, 255)};
    uint16_t kAxisTrack[3] = {rgb(52, 20, 20), rgb(18, 46, 22), rgb(18, 32, 58)};

    namespace {
        float g_clip_r = 1000.0f;

        struct Palette {
            uint16_t black, white, gray, dark_gray, track, tick, accent, accent_dim, amber, good, bad, bad_dim, panel;
            uint16_t axis[3], axis_track[3];
        };
        constexpr Palette kDarkPal = {rgb(0, 0, 0), rgb(235, 238, 245), rgb(140, 145, 160), rgb(70, 74, 86), rgb(28, 30, 38),
                                      rgb(90, 95, 110), rgb(0, 190, 230), rgb(0, 45, 58), rgb(255, 170, 0), rgb(60, 210, 100),
                                      rgb(235, 60, 60), rgb(60, 14, 14), rgb(26, 30, 42),
                                      {rgb(240, 80, 80), rgb(80, 215, 100), rgb(80, 150, 255)},
                                      {rgb(52, 20, 20), rgb(18, 46, 22), rgb(18, 32, 58)}};
        constexpr Palette kLightPal = {rgb(236, 239, 244), rgb(22, 25, 34), rgb(84, 90, 106), rgb(160, 166, 180), rgb(208, 213, 223),
                                       rgb(130, 136, 152), rgb(0, 128, 180), rgb(176, 214, 230), rgb(205, 115, 0), rgb(20, 150, 65),
                                       rgb(205, 35, 35), rgb(244, 205, 205), rgb(252, 253, 255),
                                       {rgb(210, 50, 50), rgb(30, 155, 60), rgb(40, 100, 220)},
                                       {rgb(242, 208, 208), rgb(204, 234, 210), rgb(206, 220, 245)}};

        // Wallpaper: 61 x 61 RGB888 grid, one sample every 4 px (x = 4 i), already darkened /
        // lightened for the theme; bands are filled from it bilinearly with a 4x4 ordered dither
        constexpr int kWpN = 61;
        uint8_t g_wp[kWpN * kWpN * 3];
        bool g_wp_on = false;
        bool g_plain = false;
        uint8_t g_theme = 0, g_wallpaper = 0;
        uint16_t g_style_bg = 0; // kBlack of the user's style
        constexpr uint8_t kBayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};

        void apply_palette(const Palette& p, uint16_t bg)
        {
            kBlack = bg;
            kWhite = p.white;
            kGray = p.gray;
            kDarkGray = p.dark_gray;
            kTrack = p.track;
            kTick = p.tick;
            kAccent = p.accent;
            kAccentDim = p.accent_dim;
            kAmber = p.amber;
            kGood = p.good;
            kBad = p.bad;
            kBadDim = p.bad_dim;
            kPanel = p.panel;
            for (int i = 0; i < 3; ++i) {
                kAxisColor[i] = p.axis[i];
                kAxisTrack[i] = p.axis_track[i];
            }
        }

        // One background row from the wallpaper grid
        void __not_in_flash_func(wallpaper_row)(int y, uint16_t* out)
        {
            const int j = y >> 2, fy = y & 3;
            const uint8_t* a = g_wp + j * kWpN * 3;
            const uint8_t* b = a + kWpN * 3;
            uint16_t col[kWpN * 3]; // vertically interpolated, x4
            for (int k = 0; k < kWpN * 3; ++k) col[k] = static_cast<uint16_t>(a[k] * (4 - fy) + b[k] * fy);
            const uint8_t* bay = kBayer[y & 3];
            for (int x = 0; x < kW; ++x) {
                const int i = (x >> 2) * 3, fx = x & 3;
                const uint16_t* c0 = col + i;
                const int r = c0[0] * (4 - fx) + c0[3] * fx; // x16
                const int g = c0[1] * (4 - fx) + c0[4] * fx;
                const int bl = c0[2] * (4 - fx) + c0[5] * fx;
                const int d = bay[x & 3];
                int r5 = (r + d * 8) >> 7, g6 = (g + d * 4) >> 6, b5 = (bl + d * 8) >> 7;
                if (r5 > 31) r5 = 31;
                if (g6 > 63) g6 = 63;
                if (b5 > 31) b5 = 31;
                out[x] = static_cast<uint16_t>((r5 << 11) | (g6 << 5) | b5);
            }
        }

        // Arduino_GFX target covering the whole screen that keeps only the current band
        class BandCanvas : public Arduino_GFX {
        public:
            BandCanvas() : Arduino_GFX(kW, kH) {}
            bool begin(int32_t) override { return true; }
            void setBand(uint16_t* buf, int y0)
            {
                m_buf = buf;
                m_y0 = y0;
                m_y1 = y0 + kBandH;
            }
            void setMeasure(bool on) { m_measure = on; }
            int y0() const { return m_y0; }
            int y1() const { return m_y1; }
            uint16_t* row(int y) { return m_buf + (y - m_y0) * kW; }

            void writePixelPreclipped(int16_t x, int16_t y, uint16_t c) override { put(x, y, c); }
            void writeFastHLine(int16_t x, int16_t y, int16_t w, uint16_t c) override { fill(x, y, w, 1, c); }
            void writeFastVLine(int16_t x, int16_t y, int16_t h, uint16_t c) override { fill(x, y, 1, h, c); }
            void writeFillRectPreclipped(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t c) override { fill(x, y, w, h, c); }

            inline bool visible(int x, int y) const
            {
                if (m_measure || y < m_y0 || y >= m_y1 || x < 0 || x >= kW) return false;
                if (g_clip_r < 200.0f) {
                    const float dx = x + 0.5f - kCx, dy = y + 0.5f - kCy;
                    if (dx * dx + dy * dy > g_clip_r * g_clip_r) return false;
                }
                return true;
            }
            inline void put(int x, int y, uint16_t c)
            {
                if (visible(x, y)) m_buf[(y - m_y0) * kW + x] = c;
            }
            void __not_in_flash_func(fill)(int x, int y, int w, int h, uint16_t c)
            {
                if (m_measure || w <= 0 || h <= 0) return;
                const int ya = max(y, m_y0), yb = min(y + h, m_y1);
                for (int yy = ya; yy < yb; ++yy) {
                    int x0 = max(x, 0), x1 = min(x + w, kW);
                    if (g_clip_r < 200.0f) {
                        const float dy = yy + 0.5f - kCy;
                        const float h2 = g_clip_r * g_clip_r - dy * dy;
                        if (h2 <= 0.0f) continue;
                        const float hh = sqrtf(h2);
                        x0 = max(x0, static_cast<int>(ceilf(kCx - hh - 0.5f)));
                        x1 = min(x1, static_cast<int>(floorf(kCx + hh - 0.5f)) + 1);
                    }
                    uint16_t* p = m_buf + (yy - m_y0) * kW;
                    for (int xx = x0; xx < x1; ++xx) p[xx] = c;
                }
            }

        private:
            uint16_t* m_buf = nullptr;
            int m_y0 = 0, m_y1 = kBandH;
            bool m_measure = false;
        };

        BandCanvas g_cv;
        bool g_cv_init = false;

        inline float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
    } // namespace

    void begin_band(uint16_t* buf, int band)
    {
        if (!g_cv_init) {
            g_cv_init = true;
            g_cv.setTextWrap(false);
            g_cv.setUTF8Print(true);
        }
        g_cv.setBand(buf, band * kBandH);
        if (g_wp_on && !g_plain) {
            for (int r = 0; r < kBandH; ++r) wallpaper_row(band * kBandH + r, buf + r * kW);
        }
        else {
            for (int i = 0; i < kW * kBandH; ++i) buf[i] = kBlack;
        }
    }

    void set_style(uint8_t theme, uint8_t wallpaper)
    {
        theme = theme ? 1 : 0;
        if (wallpaper >= kWallpaperCount) wallpaper = 0;
        g_theme = theme;
        g_wallpaper = wallpaper;
        const Palette& p = theme ? kLightPal : kDarkPal;
        g_style_bg = p.black;
        g_wp_on = wallpaper != 0;
        if (g_wp_on) {
            float sr = 0.0f, sg = 0.0f, sb = 0.0f;
            int n = 0;
            for (int j = 0; j < kWpN; ++j) {
                for (int i = 0; i < kWpN; ++i) {
                    float r, g, b;
                    wallpaper_color(wallpaper, (i * 4 - 120) / 120.0f, (j * 4 - 120) / 120.0f, r, g, b);
                    if (theme) { // light: pale, so dark text stays readable
                        r = 0.62f + 0.38f * r;
                        g = 0.62f + 0.38f * g;
                        b = 0.62f + 0.38f * b;
                    }
                    else { // dark: dimmed, so light text stays readable
                        r *= 0.42f;
                        g *= 0.42f;
                        b *= 0.42f;
                    }
                    uint8_t* o = g_wp + (j * kWpN + i) * 3;
                    o[0] = static_cast<uint8_t>(r * 255.0f + 0.5f);
                    o[1] = static_cast<uint8_t>(g * 255.0f + 0.5f);
                    o[2] = static_cast<uint8_t>(b * 255.0f + 0.5f);
                    const int dx = i * 4 - 120, dy = j * 4 - 120;
                    if (dx * dx + dy * dy < 112 * 112) {
                        sr += r;
                        sg += g;
                        sb += b;
                        ++n;
                    }
                }
            }
            g_style_bg = rgb(static_cast<uint8_t>(sr / n * 255.0f), static_cast<uint8_t>(sg / n * 255.0f), static_cast<uint8_t>(sb / n * 255.0f));
        }
        if (!g_plain) apply_palette(p, g_style_bg);
    }

    void set_plain(bool plain)
    {
        if (plain == g_plain) return;
        g_plain = plain;
        if (plain) apply_palette(kDarkPal, kDarkPal.black);
        else apply_palette(g_theme ? kLightPal : kDarkPal, g_style_bg);
    }

    bool wallpaper_shown() { return g_wp_on && !g_plain; }

    void __not_in_flash_func(fill_pill)(float x0, float x1, float cy, float r, uint16_t c, float alpha)
    {
        const int ys = max(g_cv.y0(), static_cast<int>(floorf(cy - r - 1.0f)));
        const int ye = min(g_cv.y1() - 1, static_cast<int>(ceilf(cy + r + 1.0f)));
        const int xs = max(0, static_cast<int>(floorf(x0 - r - 1.0f)));
        const int xe = min(kW - 1, static_cast<int>(ceilf(x1 + r + 1.0f)));
        const uint32_t full = static_cast<uint32_t>(clamp01(alpha) * 32.0f + 0.5f);
        for (int y = ys; y <= ye; ++y) {
            const float dy = y + 0.5f - cy;
            for (int x = xs; x <= xe; ++x) {
                const float px_ = x + 0.5f;
                const float dx = px_ < x0 ? x0 - px_ : (px_ > x1 ? px_ - x1 : 0.0f);
                const float cov = clamp01(r - sqrtf(dx * dx + dy * dy) + 0.5f);
                if (cov <= 0.0f || !g_cv.visible(x, y)) continue;
                uint16_t* p = g_cv.row(y) + x;
                const uint32_t a = cov >= 0.985f ? full : static_cast<uint32_t>(cov * full + 0.5f);
                *p = blend(*p, c, a);
            }
        }
    }

    namespace {
        // Wallpaper color at any point (bilinear on the grid, no dither), 0..255 floats
        void wp_sample(float x, float y, float& r, float& g, float& b)
        {
            float gx = x * 0.25f, gy = y * 0.25f;
            gx = gx < 0.0f ? 0.0f : (gx > kWpN - 1.001f ? kWpN - 1.001f : gx);
            gy = gy < 0.0f ? 0.0f : (gy > kWpN - 1.001f ? kWpN - 1.001f : gy);
            const int i = static_cast<int>(gx), j = static_cast<int>(gy);
            const float fx = gx - i, fy = gy - j;
            const uint8_t* a = g_wp + (j * kWpN + i) * 3;
            const uint8_t* c = a + kWpN * 3;
            float o[3];
            for (int k = 0; k < 3; ++k) {
                const float top = a[k] + (a[k + 3] - a[k]) * fx;
                const float bot = c[k] + (c[k + 3] - c[k]) * fx;
                o[k] = top + (bot - top) * fy;
            }
            r = o[0];
            g = o[1];
            b = o[2];
        }

        // Cached glass boxes (each built for one style + geometry)
        struct GlassCache {
            uint16_t* buf;
            int max_w, max_h;
            int x, y, w, h;
            uint32_t sig;
        };
        uint16_t g_glass_pill_buf[200 * 50];   // menu pill
        uint16_t g_glass_badge_buf[170 * 170]; // toast badge
        GlassCache g_glass_cache[2] = {{g_glass_pill_buf, 200, 50, 0, 0, 0, 0, 0}, {g_glass_badge_buf, 170, 170, 0, 0, 0, 0, 0}};

        void glass_build(GlassCache& gc, float x0, float x1, float cy, float r)
        {
            uint16_t* const g_glass = gc.buf;
            const int g_glass_x = gc.x, g_glass_y = gc.y, g_glass_w = gc.w, g_glass_h = gc.h;
            const bool light = g_theme != 0;
            float tr, tg, tb; // tint
            if (light) { tr = 255.0f; tg = 255.0f; tb = 255.0f; }
            else { tr = 70.0f; tg = 80.0f; tb = 105.0f; }
            const float lx = -0.45f, ly = -0.89f; // light from the top left
            uint16_t bg[kW];
            for (int yy = 0; yy < g_glass_h; ++yy) {
                const int y = g_glass_y + yy;
                wallpaper_row(y, bg);
                const float dy = y + 0.5f - cy;
                for (int xx = 0; xx < g_glass_w; ++xx) {
                    const int x = g_glass_x + xx;
                    uint16_t& out = g_glass[yy * g_glass_w + xx];
                    out = bg[x];
                    const float pxf = x + 0.5f;
                    const float qx = pxf < x0 ? x0 : (pxf > x1 ? x1 : pxf);
                    const float dx = pxf - qx;
                    const float dist = sqrtf(dx * dx + dy * dy);
                    const float cov = clamp01(r - dist + 0.5f);
                    if (cov <= 0.0f) continue;
                    const float din = r - dist; // depth inside the edge
                    float nx = 0.0f, ny = dy >= 0.0f ? 1.0f : -1.0f;
                    if (dist > 0.001f) {
                        nx = dx / dist;
                        ny = dy / dist;
                    }
                    // lens: near the rim the background is pulled in from further inside
                    const float lens = r > 40.0f ? 16.0f : 10.0f; // wider rim on the big badge
                    const float e = clamp01(1.0f - din / lens);
                    const float bend = e * e * lens * 1.1f;
                    const float sx = pxf - nx * bend, sy = y + 0.5f - ny * bend;
                    // frosted: blur of the bent background (5 taps, 5 px apart)
                    float r0 = 0, g0 = 0, b0 = 0;
                    static const float kTap[5][2] = {{0, 0}, {5, 0}, {-5, 0}, {0, 5}, {0, -5}};
                    for (int t = 0; t < 5; ++t) {
                        float rr, gg, bb;
                        wp_sample(sx + kTap[t][0], sy + kTap[t][1], rr, gg, bb);
                        r0 += rr;
                        g0 += gg;
                        b0 += bb;
                    }
                    r0 *= 0.2f;
                    g0 *= 0.2f;
                    b0 *= 0.2f;
                    // tint + a little lift so the glass reads as a body
                    const float tk = light ? 0.42f : 0.30f;
                    float fr = r0 + (tr - r0) * tk, fg = g0 + (tg - g0) * tk, fb = b0 + (tb - b0) * tk;
                    const float gloss = clamp01(-dy / r) * (light ? 10.0f : 14.0f); // upper half a bit brighter
                    fr += gloss;
                    fg += gloss;
                    fb += gloss;
                    // specular rim: bright where the edge faces the light, softer glow on the opposite side
                    const float facing = nx * lx + ny * ly;
                    const float rim = clamp01(1.0f - din / 2.2f);
                    const float spec = rim * (facing > 0.0f ? facing * facing : 0.0f) * 190.0f;
                    const float inner = clamp01(1.0f - din / 4.5f) * (facing < 0.0f ? -facing : 0.0f);
                    fr += spec + inner * (light ? -30.0f : 55.0f);
                    fg += spec + inner * (light ? -28.0f : 60.0f);
                    fb += spec + inner * (light ? -22.0f : 70.0f);
                    // over the background with the AA edge, ordered dither to RGB565
                    const float br = ((bg[x] >> 11) & 31) * (255.0f / 31.0f), bgc = ((bg[x] >> 5) & 63) * (255.0f / 63.0f), bb = (bg[x] & 31) * (255.0f / 31.0f);
                    fr = br + (fr - br) * cov;
                    fg = bgc + (fg - bgc) * cov;
                    fb = bb + (fb - bb) * cov;
                    const float d = (kBayer[y & 3][x & 3] + 0.5f) / 16.0f;
                    int r5 = static_cast<int>(fr * (31.0f / 255.0f) + d), g6 = static_cast<int>(fg * (63.0f / 255.0f) + d), b5 = static_cast<int>(fb * (31.0f / 255.0f) + d);
                    r5 = r5 < 0 ? 0 : (r5 > 31 ? 31 : r5);
                    g6 = g6 < 0 ? 0 : (g6 > 63 ? 63 : g6);
                    b5 = b5 < 0 ? 0 : (b5 > 31 ? 31 : b5);
                    out = static_cast<uint16_t>((r5 << 11) | (g6 << 5) | b5);
                }
            }
        }
    } // namespace

    bool glass_pill(float x0, float x1, float cy, float r, uint16_t solid, int slot, int dy)
    {
        if (!(g_wp_on && !g_plain)) {
            fill_pill(x0, x1, cy + dy, r, solid, 1.0f);
            return false;
        }
        GlassCache& gc = g_glass_cache[slot ? 1 : 0];
        const int bx = max(0, static_cast<int>(floorf(x0 - r - 1.0f)));
        const int by = max(0, static_cast<int>(floorf(cy - r - 1.0f)));
        const int bw = min(kW, static_cast<int>(ceilf(x1 + r + 1.0f))) - bx;
        const int bh = min(kH, static_cast<int>(ceilf(cy + r + 1.0f))) - by;
        if (bw <= 0 || bh <= 0 || bw > gc.max_w || bh > gc.max_h) {
            fill_pill(x0, x1, cy + dy, r, solid, 0.62f);
            return false;
        }
        uint32_t sig = style_sig() ^ static_cast<uint32_t>(x0 * 7 + x1 * 131 + cy * 1031 + r * 8191);
        sig |= 1u;
        if (sig != gc.sig) {
            gc.x = bx;
            gc.y = by;
            gc.w = bw;
            gc.h = bh;
            glass_build(gc, x0, x1, cy, r);
            gc.sig = sig;
        }
        const int ys = max(g_cv.y0(), gc.y + dy), ye = min(g_cv.y1(), gc.y + dy + gc.h);
        const bool clip = g_clip_r < 200.0f;
        for (int y = ys; y < ye; ++y) {
            const uint16_t* src = gc.buf + (y - dy - gc.y) * gc.w;
            uint16_t* dst = g_cv.row(y) + gc.x;
            // the box corners outside the shape are plain background: copy only the shape's span
            const float ry = y - dy + 0.5f - cy;
            const float h2 = (r + 1.0f) * (r + 1.0f) - ry * ry;
            if (h2 <= 0.0f) continue;
            const float hw = sqrtf(h2);
            const int i0 = max(0, static_cast<int>(floorf(x0 - hw)) - gc.x);
            const int i1 = min(gc.w, static_cast<int>(ceilf(x1 + hw)) - gc.x + 1);
            for (int i = i0; i < i1; ++i) {
                if (!clip || g_cv.visible(gc.x + i, y)) dst[i] = src[i];
            }
        }
        return true;
    }

    uint32_t style_sig() { return 0x9E3779B1u * (1u + g_theme + 2u * g_wallpaper); }

    void background_row(int y, uint16_t* out)
    {
        if (g_wp_on && !g_plain) {
            wallpaper_row(y, out);
            return;
        }
        for (int x = 0; x < kW; ++x) out[x] = kBlack;
    }

    void fill_background()
    {
        uint16_t tmp[kW];
        for (int y = g_cv.y0(); y < g_cv.y1(); ++y) {
            uint16_t* row = g_cv.row(y);
            int x0 = 0, x1 = kW;
            if (g_clip_r < 200.0f) {
                const float dy = y + 0.5f - kCy;
                const float h2 = g_clip_r * g_clip_r - dy * dy;
                if (h2 <= 0.0f) continue;
                const float h = sqrtf(h2);
                x0 = static_cast<int>(ceilf(kCx - h - 0.5f));
                x1 = static_cast<int>(floorf(kCx + h - 0.5f)) + 1;
                if (x0 < 0) x0 = 0;
                if (x1 > kW) x1 = kW;
            }
            if (g_wp_on && !g_plain) {
                wallpaper_row(y, tmp);
                for (int x = x0; x < x1; ++x) row[x] = tmp[x];
            }
            else {
                for (int x = x0; x < x1; ++x) row[x] = kBlack;
            }
        }
    }

    int band_y0() { return g_cv.y0(); }
    int band_y1() { return g_cv.y1(); }
    void set_clip_radius(float r) { g_clip_r = r; }
    float clip_radius() { return g_clip_r; }
    Arduino_GFX& gfx() { return g_cv; }
    uint16_t* band_buffer() { return g_cv.row(g_cv.y0()); }

    uint16_t __not_in_flash_func(blend)(uint16_t bg, uint16_t fg, uint32_t a)
    {
        if (a >= 32) return fg;
        const uint32_t b = (bg | (static_cast<uint32_t>(bg) << 16)) & 0x07E0F81Fu;
        const uint32_t f = (fg | (static_cast<uint32_t>(fg) << 16)) & 0x07E0F81Fu;
        const uint32_t r = ((f * a + b * (32 - a)) >> 5) & 0x07E0F81Fu;
        return static_cast<uint16_t>(r | (r >> 16));
    }

    uint16_t mix(uint16_t a, uint16_t b, float t) { return blend(a, b, static_cast<uint32_t>(clamp01(t) * 32.0f + 0.5f)); }
    uint16_t scale(uint16_t c, float k) { return blend(kBlack, c, static_cast<uint32_t>(clamp01(k) * 32.0f + 0.5f)); }

    void pixel(int x, int y, uint16_t c) { g_cv.put(x, y, c); }

    void __not_in_flash_func(plot)(int x, int y, uint16_t c, float cov)
    {
        if (cov <= 0.0f || !g_cv.visible(x, y)) return;
        uint16_t* p = g_cv.row(y) + x;
        *p = cov >= 0.985f ? c : blend(*p, c, static_cast<uint32_t>(cov * 32.0f + 0.5f));
    }

    void fill_rect(int x, int y, int w, int h, uint16_t c) { g_cv.fill(x, y, w, h, c); }

    float angle_deg(float dx, float dy)
    {
        const float x = -dy, y = dx;
        const float ax = fabsf(x), ay = fabsf(y);
        const float mn = ax < ay ? ax : ay, mx = ax < ay ? ay : ax;
        const float a = mn / (mx + 1e-9f);
        const float s = a * a;
        float r = ((-0.0464964749f * s + 0.15931422f) * s - 0.327622764f) * s * a + a;
        if (ay > ax) r = 1.57079637f - r;
        if (x < 0) r = 3.14159274f - r;
        if (y < 0) r = -r;
        const float deg = r * 57.2957795f;
        return deg < 0 ? deg + 360.0f : deg;
    }

    float px(float cx, float r, float deg) { return cx + r * sinf(deg * 0.01745329f); }
    float py(float cy, float r, float deg) { return cy - r * cosf(deg * 0.01745329f); }

    uint32_t g_prof_us[3];
    static void __not_in_flash_func(ring_impl)(float cx, float cy, float r_in, float r_out, float a0, float a1, uint16_t color)
    {
        const float len = a1 - a0;
        if (len <= 0.0f || r_out <= 0.0f) return;
        const bool full = len >= 359.9f;
        a0 = fmodf(a0, 360.0f);
        if (a0 < 0) a0 += 360.0f;
        const float ro = r_out + 1.0f;
        int ys = max(g_cv.y0(), static_cast<int>(floorf(cy - ro)));
        int ye = min(g_cv.y1() - 1, static_cast<int>(ceilf(cy + ro)));
        // Partial rings: only scan the bounding box of the arc (end points at both radii plus
        // the 0/90/180/270 degree extremes it passes), not the whole circle
        int bx0 = 0, bx1 = kW - 1;
        if (!full) {
            float lo_x = 1e9f, hi_x = -1e9f, lo_y = 1e9f, hi_y = -1e9f;
            auto add = [&](float r, float deg) {
                const float x = px(cx, r, deg), y = py(cy, r, deg);
                lo_x = fminf(lo_x, x);
                hi_x = fmaxf(hi_x, x);
                lo_y = fminf(lo_y, y);
                hi_y = fmaxf(hi_y, y);
            };
            const float rin = r_in > 0.0f ? r_in : 0.0f;
            add(rin, a0);
            add(rin, a0 + len);
            add(r_out, a0);
            add(r_out, a0 + len);
            for (float q = ceilf(a0 / 90.0f) * 90.0f; q <= a0 + len; q += 90.0f) add(r_out, q);
            bx0 = max(0, static_cast<int>(floorf(lo_x - 1.5f)));
            bx1 = min(kW - 1, static_cast<int>(ceilf(hi_x + 1.5f)));
            ys = max(ys, static_cast<int>(floorf(lo_y - 1.5f)));
            ye = min(ye, static_cast<int>(ceilf(hi_y + 1.5f)));
        }
        const float ri = r_in - 1.0f;
        const float so = r_out - 0.5f, si = r_in + 0.5f; // solid (coverage 1) radii
        const float ro2 = (r_out + 0.5f) * (r_out + 0.5f);
        const float ri2 = r_in > 0.5f ? (r_in - 0.5f) * (r_in - 0.5f) : -1.0f;
        const float u0x = sinf(a0 * 0.01745329f), u0y = -cosf(a0 * 0.01745329f);
        const float u1x = sinf((a0 + len) * 0.01745329f), u1y = -cosf((a0 + len) * 0.01745329f);
        const bool wide = len > 180.0f;
        for (int y = ys; y <= ye; ++y) {
            const float dy = y + 0.5f - cy;
            const float dy2 = dy * dy;
            const float h2 = ro * ro - dy * dy;
            if (h2 <= 0.0f) continue;
            const float h = sqrtf(h2);
            const int xs = max(bx0, static_cast<int>(floorf(cx - h)));
            const int xe = min(bx1, static_cast<int>(ceilf(cx + h)));
            int hs = 1, he = 0; // inside the hole: skipped
            if (ri > 0.0f && fabsf(dy) < ri) {
                const float hi = sqrtf(ri * ri - dy * dy);
                hs = static_cast<int>(ceilf(cx - hi));
                he = static_cast<int>(floorf(cx + hi)) - 1;
            }
            // Radially solid spans of the row (coverage 1 between r_in + 0.5 and r_out - 0.5)
            int fs = 1, fe = 0; // left of the hole (or the whole chord)
            int gs = 1, ge = 0; // right of the hole
            if (fabsf(dy) < so) {
                const float ho = sqrtf(so * so - dy2);
                if (r_in > 0.0f && fabsf(dy) < si) {
                    const float hin = sqrtf(si * si - dy2);
                    fs = static_cast<int>(ceilf(cx - ho - 0.5f));
                    fe = static_cast<int>(floorf(cx - hin - 0.5f));
                    gs = static_cast<int>(ceilf(cx + hin - 0.5f));
                    ge = static_cast<int>(floorf(cx + ho - 0.5f));
                }
                else {
                    fs = static_cast<int>(ceilf(cx - ho - 0.5f));
                    fe = static_cast<int>(floorf(cx + ho - 0.5f));
                }
            }
            if (full) {
                // the solid part is filled without per-pixel math
                if (fe >= fs) g_cv.fill(fs, y, fe - fs + 1, 1, color);
                if (ge >= gs) g_cv.fill(gs, y, ge - gs + 1, 1, color);
            }
            // Partial rings: the two radial edges are lines through the center, so the signed
            // distance to each is linear in x: e(x) = B + K * x. Pixels with e >= 0.5 to the
            // inside of both (narrow arc) / of one (arc > 180 deg) are angularly solid.
            const float B0 = u0x * dy - u0y * (0.5f - cx), K0 = -u0y;
            const float B1 = u1y * (0.5f - cx) - u1x * dy, K1 = u1y;
            int l0 = 1, h0 = 0, l1 = 1, h1 = 0;
            if (!full) {
                auto solid = [](float B, float K, int& lo, int& hi) {
                    constexpr int kBig = 100000;
                    if (K > 1e-6f) {
                        lo = static_cast<int>(ceilf((0.5f - B) / K));
                        hi = kBig;
                    }
                    else if (K < -1e-6f) {
                        lo = -kBig;
                        hi = static_cast<int>(floorf((0.5f - B) / K));
                    }
                    else if (B >= 0.5f) {
                        lo = -kBig;
                        hi = kBig;
                    }
                };
                solid(B0, K0, l0, h0);
                solid(B1, K1, l1, h1);
            }
            uint16_t* row = g_cv.row(y);
            const bool clip = g_clip_r < 200.0f;
            for (int x = xs; x <= xe; ++x) {
                if (x >= hs && x <= he) { x = he; continue; }
                const bool rsolid = (x >= fs && x <= fe) || (x >= gs && x <= ge);
                if (full && rsolid) {
                    x = x <= fe ? fe : ge;
                    continue;
                }
                if (rsolid) {
                    const bool in0 = x >= l0 && x <= h0, in1 = x >= l1 && x <= h1;
                    if (wide ? (in0 || in1) : (in0 && in1)) {
                        if (!clip || g_cv.visible(x, y)) row[x] = color;
                        continue;
                    }
                }
                float cov = 1.0f;
                if (!full) {
                    const float e0 = B0 + K0 * x, e1 = B1 + K1 * x;
                    const float c0 = clamp01(e0 + 0.5f), c1 = clamp01(e1 + 0.5f);
                    cov = wide ? fmaxf(c0, c1) : c0 * c1;
                    if (cov <= 0.0f) continue;
                }
                const float dx = x + 0.5f - cx;
                const float d2 = dx * dx + dy2;
                if (d2 >= ro2) continue;
                if (r_in > 0.0f && d2 <= ri2) continue;
                if (!rsolid) {
                    const float d = sqrtf(d2);
                    float cr = clamp01(r_out - d + 0.5f);
                    if (r_in > 0.0f) cr *= clamp01(d - r_in + 0.5f);
                    cov *= cr;
                    if (cov <= 0.0f) continue;
                }
                if (clip && !g_cv.visible(x, y)) continue;
                uint16_t* q = row + x;
                *q = cov >= 0.985f ? color : blend(*q, color, static_cast<uint32_t>(cov * 32.0f + 0.5f));
            }
        }
    }

    void ring(float cx, float cy, float r_in, float r_out, float a0, float a1, uint16_t c)
    {
        const uint32_t t = time_us_32();
        ring_impl(cx, cy, r_in, r_out, a0, a1, c);
        g_prof_us[0] += time_us_32() - t;
    }
    void disc(float cx, float cy, float r, uint16_t c) { ring(cx, cy, 0.0f, r, 0.0f, 360.0f, c); }
    void fill_disc(float cx, float cy, float r, uint16_t c) { ring(cx, cy, 0.0f, r, 0.0f, 360.0f, c); }
    void circle(float cx, float cy, float r, float width, uint16_t c) { ring(cx, cy, r - width * 0.5f, r + width * 0.5f, 0.0f, 360.0f, c); }

    void arc_round(float cx, float cy, float r_in, float r_out, float a0, float a1, uint16_t color)
    {
        if (a1 <= a0) return;
        const float rm = (r_in + r_out) * 0.5f, rc = (r_out - r_in) * 0.5f;
        const float cap_deg = rc / rm * 57.2957795f;
        float b0 = a0 + cap_deg, b1 = a1 - cap_deg;
        if (b1 < b0) b0 = b1 = (a0 + a1) * 0.5f;
        if (b1 > b0) ring(cx, cy, r_in, r_out, b0, b1, color);
        disc(px(cx, rm, b0), py(cy, rm, b0), rc, color);
        if (b1 > b0) disc(px(cx, rm, b1), py(cy, rm, b1), rc, color);
    }

    static void __not_in_flash_func(capsule_impl)(float x0, float y0, float x1, float y1, float r, uint16_t color)
    {
        const int ys = max(g_cv.y0(), static_cast<int>(floorf(fminf(y0, y1) - r - 1)));
        const int ye = min(g_cv.y1() - 1, static_cast<int>(ceilf(fmaxf(y0, y1) + r + 1)));
        if (ys > ye) return;
        const int xs = max(0, static_cast<int>(floorf(fminf(x0, x1) - r - 1)));
        const int xe = min(kW - 1, static_cast<int>(ceilf(fmaxf(x0, x1) + r + 1)));
        const float vx = x1 - x0, vy = y1 - y0, l2 = vx * vx + vy * vy + 1e-6f;
        for (int y = ys; y <= ye; ++y) {
            for (int x = xs; x <= xe; ++x) {
                const float qx = x + 0.5f - x0, qy = y + 0.5f - y0;
                const float t = clamp01((qx * vx + qy * vy) / l2);
                const float ex = qx - t * vx, ey = qy - t * vy;
                const float d2 = ex * ex + ey * ey;
                if (d2 > (r + 0.5f) * (r + 0.5f)) continue;
                plot(x, y, color, clamp01(r - sqrtf(d2) + 0.5f));
            }
        }
    }

    namespace {
        const AaFont* aa_font(const uint8_t* font)
        {
            for (int i = 0; i < kAaFontCount; ++i)
                if (kAaFonts[i].u8g2 == font) return &kAaFonts[i];
            return nullptr;
        }

        // Next code point of a UTF-8 string (invalid bytes are returned as-is)
        uint32_t next_cp(const char*& s)
        {
            const uint8_t c = static_cast<uint8_t>(*s++);
            if (c < 0x80) return c;
            int extra = c >= 0xF0 ? 3 : (c >= 0xE0 ? 2 : (c >= 0xC0 ? 1 : 0));
            uint32_t cp = c & (0x3F >> extra);
            while (extra-- > 0 && (static_cast<uint8_t>(*s) & 0xC0) == 0x80) cp = (cp << 6) | (static_cast<uint8_t>(*s++) & 0x3F);
            return cp;
        }

        const AaGlyph* aa_glyph(const AaFont& f, uint32_t cp)
        {
            int lo = 0, hi = f.count - 1;
            while (lo <= hi) {
                const int mid = (lo + hi) >> 1;
                const uint32_t m = f.glyphs[mid].cp;
                if (m == cp) return &f.glyphs[mid];
                if (m < cp) lo = mid + 1;
                else hi = mid - 1;
            }
            return nullptr;
        }

        int aa_advance(const AaFont& f, const AaGlyph* g) { return g ? g->adv : (f.ascent + 2) / 3; }

        void __not_in_flash_func(aa_glyph_draw)(const AaFont& f, const AaGlyph& g, int x, int base, uint16_t c)
        {
            if (!g.w) return;
            const int gx = x + g.x, gy = base + g.y;
            const int ya = max(gy, g_cv.y0()), yb = min(gy + static_cast<int>(g.h), g_cv.y1());
            const uint8_t* bits = f.bits + g.offset;
            for (int y = ya; y < yb; ++y) {
                uint32_t k = static_cast<uint32_t>(y - gy) * g.w;
                uint16_t* row = g_cv.row(y);
                for (int i = 0; i < g.w; ++i, ++k) {
                    const uint8_t byte = bits[k >> 1];
                    const uint32_t a = (k & 1) ? (byte & 0x0F) : (byte >> 4);
                    if (!a) continue;
                    const int px = gx + i;
                    if (!g_cv.visible(px, y)) continue;
                    row[px] = a == 15 ? c : blend(row[px], c, (a * 32 + 7) / 15);
                }
            }
        }
    } // namespace

    int text_width(const uint8_t* font, const char* s)
    {
        if (const AaFont* f = aa_font(font)) {
            int w = 0;
            while (*s) w += aa_advance(*f, aa_glyph(*f, next_cp(s)));
            return w;
        }
        g_cv.setFont(font);
        g_cv.setMeasure(true);
        g_cv.setCursor(0, 120);
        g_cv.print(s);
        g_cv.setMeasure(false);
        return g_cv.getCursorX();
    }

    static void text_impl(const uint8_t* font, const char* s, int x, int base, uint16_t c, int height)
    {
        if (const AaFont* f = aa_font(font)) {
            if (base - f->ascent >= g_cv.y1() || base + f->descent < g_cv.y0()) return;
            while (*s) {
                const AaGlyph* g = aa_glyph(*f, next_cp(s));
                if (g) aa_glyph_draw(*f, *g, x, base, c);
                x += aa_advance(*f, g);
            }
            return;
        }
        if (base - height > g_cv.y1() || base + 12 < g_cv.y0()) return;
        g_cv.setFont(font);
        g_cv.setTextColor(c);
        g_cv.setCursor(x, base);
        g_cv.print(s);
    }

    void text_c(const uint8_t* font, const char* s, int cx, int base, uint16_t c, int height)
    {
        if (base - 64 > g_cv.y1() || base + 16 < g_cv.y0()) return;
        const int w = text_width(font, s);
        text(font, s, cx - w / 2, base, c, height);
    }

    void capsule(float x0, float y0, float x1, float y1, float r, uint16_t c)
    {
        const uint32_t t = time_us_32();
        capsule_impl(x0, y0, x1, y1, r, c);
        g_prof_us[1] += time_us_32() - t;
    }
    void text(const uint8_t* font, const char* s, int x, int base, uint16_t c, int height)
    {
        const uint32_t t = time_us_32();
        text_impl(font, s, x, base, c, height);
        g_prof_us[2] += time_us_32() - t;
    }

    float chord_half(float y, float r)
    {
        const float dy = y - kCy;
        const float h2 = r * r - dy * dy;
        return h2 > 0.0f ? sqrtf(h2) : 0.0f;
    }
} // namespace rgfx

#endif
