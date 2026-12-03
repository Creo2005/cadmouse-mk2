#include "round_home.h"

#if ROUND_LCD_ENABLED

#include <Arduino_GFX.h>
#include <math.h>
#include <stdio.h>

#include "oled_display.h"
#include "round_gfx.h"

// Home screen views of the round LCD. Every view is concentric / radial (the panel is round),
// shows the speed in % (amber in precision mode) and the speed level as the 4-step arc.
// Common places:
//  * footer: speed % at baseline 198 (logisoso20), level arcs r 92..100 at the bottom
//    (CUBE, JOYSTICK, HORIZON, RADAR)
//  * center: speed % at baseline 136 (logisoso32), level arcs r 40..46 below it
//    (GRAPH, GAUGES, EQUALIZER)
//  * recovering dot: (120, 12) with a black halo (BARS keeps its own spot under the label)

namespace round_home {
    namespace {
        using namespace rgfx;

        const uint16_t& kPush = kAccent;               // push (translation) strength (follows the theme)
        constexpr uint16_t kTilt = rgb(225, 100, 235);  // tilt (rotation) strength
        constexpr uint16_t kYellow = rgb(255, 215, 60); // horizon aircraft symbol
        constexpr uint32_t kModeAnimMs = 300;           // level arc fill after a mode change

        inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
        inline float clamp1(float v) { return clampf(v, -1.0f, 1.0f); }
        inline float mag3(const float* v)
        {
            const float m = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            return m > 1.0f ? 1.0f : m;
        }
        inline uint16_t speed_color(const Input& in) { return in.precision ? kAmber : kWhite; }
        inline uint16_t level_color(const Input& in) { return in.precision ? kAmber : kAccent; }

        // Layer being drawn (see round_home.h): S() = static parts, D() = moving parts
        Layer g_layer = LAYER_ALL;
        inline bool S() { return g_layer != LAYER_DYNAMIC; }
        inline bool D() { return g_layer != LAYER_STATIC; }

        // ---------------------------------------------------------------- primitives

        // AA thick line (round ends). Like rgfx::capsule, but each row only scans the x range
        // the segment can reach there, so long diagonal lines stay cheap.
        void __not_in_flash_func(aline)(float x0, float y0, float x1, float y1, float r, uint16_t c)
        {
            const float m = r + 1.0f;
            const int ys = max(band_y0(), static_cast<int>(floorf(fminf(y0, y1) - m)));
            const int ye = min(band_y1() - 1, static_cast<int>(ceilf(fmaxf(y0, y1) + m)));
            if (ys > ye) return;
            const float vx = x1 - x0, vy = y1 - y0, l2 = vx * vx + vy * vy + 1e-6f;
            const float rr = (r + 0.5f) * (r + 0.5f);
            for (int y = ys; y <= ye; ++y) {
                const float yc = y + 0.5f;
                float lo, hi;
                if (fabsf(vy) < 1e-3f) {
                    lo = fminf(x0, x1);
                    hi = fmaxf(x0, x1);
                }
                else {
                    float ta = (yc - m - y0) / vy, tb = (yc + m - y0) / vy;
                    if (ta > tb) {
                        const float t = ta;
                        ta = tb;
                        tb = t;
                    }
                    ta = clampf(ta, 0.0f, 1.0f);
                    tb = clampf(tb, 0.0f, 1.0f);
                    lo = x0 + vx * ta;
                    hi = x0 + vx * tb;
                    if (lo > hi) {
                        const float t = lo;
                        lo = hi;
                        hi = t;
                    }
                }
                const int xs = max(0, static_cast<int>(floorf(lo - m)));
                const int xe = min(kW - 1, static_cast<int>(ceilf(hi + m)));
                const float qy = yc - y0;
                for (int x = xs; x <= xe; ++x) {
                    const float qx = x + 0.5f - x0;
                    const float t = clampf((qx * vx + qy * vy) / l2, 0.0f, 1.0f);
                    const float ex = qx - t * vx, ey = qy - t * vy;
                    const float d2 = ex * ex + ey * ey;
                    if (d2 > rr) continue;
                    plot(x, y, c, clampf(r - sqrtf(d2) + 0.5f, 0.0f, 1.0f));
                }
            }
        }

        // Radial line from r0 to r1 at `deg` around the screen center
        void spoke(float r0, float r1, float deg, float w, uint16_t c)
        {
            aline(px(kCx, r0, deg), py(kCy, r0, deg), px(kCx, r1, deg), py(kCy, r1, deg), w, c);
        }

        // Can the arc r_in..r_out, a0..a1 around (cx, cy) touch the current band?
        bool arc_hits(float cy, float r_in, float r_out, float a0, float a1, float margin)
        {
            if (a1 - a0 >= 360.0f) return band_hits(static_cast<int>(cy - r_out - margin), static_cast<int>(cy + r_out + margin) + 1);
            float ymin = 1e9f, ymax = -1e9f;
            const float as[2] = {a0, a1};
            const float rs[2] = {r_in, r_out};
            for (float a : as) {
                for (float r : rs) {
                    const float y = py(cy, r, a);
                    ymin = fminf(ymin, y);
                    ymax = fmaxf(ymax, y);
                }
            }
            // top (0 deg) / bottom (180 deg) inside the span: the extreme is on the outer radius
            const float b0 = fmodf(fmodf(a0, 360.0f) + 360.0f, 360.0f);
            const float len = a1 - a0;
            if (b0 + len >= 360.0f) ymin = cy - r_out;
            const float rel180 = fmodf(180.0f - b0 + 360.0f, 360.0f);
            if (rel180 <= len) ymax = cy + r_out;
            return band_hits(static_cast<int>(floorf(ymin - margin)), static_cast<int>(ceilf(ymax + margin)) + 1);
        }

        void ring_c(float cx, float cy, float r_in, float r_out, float a0, float a1, uint16_t c)
        {
            if (a1 <= a0) return;
            if (arc_hits(cy, r_in, r_out, a0, a1, 1.5f)) ring(cx, cy, r_in, r_out, a0, a1, c);
        }

        void arc_c(float cx, float cy, float r_in, float r_out, float a0, float a1, uint16_t c)
        {
            if (a1 <= a0) return;
            if (arc_hits(cy, r_in, r_out, a0, a1, (r_out - r_in) * 0.5f + 1.5f)) arc_round(cx, cy, r_in, r_out, a0, a1, c);
        }

        void circle_c(float cx, float cy, float r, float w, uint16_t c)
        {
            if (band_hits(static_cast<int>(cy - r - w - 1), static_cast<int>(cy + r + w + 2))) circle(cx, cy, r, w, c);
        }

        void disc_c(float cx, float cy, float r, uint16_t c)
        {
            if (band_hits(static_cast<int>(cy - r - 1), static_cast<int>(cy + r + 2))) disc(cx, cy, r, c);
        }

        // ---------------------------------------------------------------- shared parts

        // Speed level shown by the step arcs (fractional during the mode change animation)
        float shown_level(const Input& in, uint32_t now)
        {
            if (in.mode_ms != 0) {
                const uint32_t dt = now - in.mode_ms;
                if (dt < kModeAnimMs) {
                    float t = static_cast<float>(dt) / kModeAnimMs;
                    t = 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t); // ease out
                    return in.prev_mode + (static_cast<float>(in.mode) - in.prev_mode) * t;
                }
            }
            return in.mode;
        }

        // SENSITIVITY_MODE_COUNT round-capped arcs centered on the bottom (180 deg), level 1 at
        // the lower left. A partly reached level fills from its lower-level end.
        void level_arcs(const Input& in, uint32_t now, float r_in, float r_out, float pitch, float half)
        {
            const float L = shown_level(in, now);
            const uint16_t lit = level_color(in);
            for (int k = 0; k < SENSITIVITY_MODE_COUNT; ++k) {
                const float c = 180.0f + ((SENSITIVITY_MODE_COUNT - 1) * 0.5f - k) * pitch;
                const float a0 = c - half, a1 = c + half;
                const float f = clampf(L - k, 0.0f, 1.0f);
                if (f >= 0.999f) {
                    arc_c(kCx, kCy, r_in, r_out, a0, a1, lit);
                    continue;
                }
                arc_c(kCx, kCy, r_in, r_out, a0, a1, kAccentDim);
                if (f > 0.02f) arc_c(kCx, kCy, r_in, r_out, a1 - (a1 - a0) * f, a1, lit);
            }
        }

        // "<pct>%" centered on cx; number and "%" in their own fonts, same baseline
        void speed_text(const Input& in, int cx, int base, const uint8_t* num_font, int num_h, const uint8_t* pct_font, int gap)
        {
            if (!band_hits(base - num_h - 2, base + 4)) return;
            char num[8];
            snprintf(num, sizeof(num), "%u", static_cast<unsigned>(in.pct));
            const int wn = text_width(num_font, num);
            const int wp = text_width(pct_font, "%");
            const int x0 = cx - (wn + gap + wp) / 2;
            const uint16_t c = speed_color(in);
            text(num_font, num, x0, base, c, num_h);
            text(pct_font, "%", x0 + wn + gap, base, c, num_h);
        }

        void footer(const Input& in, uint32_t now)
        {
            speed_text(in, 120, 198, u8g2_font_logisoso20_tr, 22, u8g2_font_logisoso20_tr, 1);
            level_arcs(in, now, 92.0f, 100.0f, 13.0f, 5.0f);
        }

        void center_speed(const Input& in, uint32_t now)
        {
            speed_text(in, 120, 136, u8g2_font_logisoso32_tn, 34, u8g2_font_logisoso20_tr, 3);
            level_arcs(in, now, 40.0f, 46.0f, 16.0f, 6.0f);
        }

        void recovering_dot(const Input& in, float x, float y)
        {
            if (!in.dot || !D()) return;
            disc_c(x, y, 5.0f, kBlack);
            disc_c(x, y, 3.0f, kAmber);
        }

        // ---------------------------------------------------------------- BARS
        // Six rim gauges: X/Y/Z on the top half, Rx/Ry/Rz mirrored on the bottom half
        constexpr float kSegCenter[6] = {300, 0, 60, 240, 180, 120};
        constexpr float kSegHalf = 25.0f;
        constexpr float kRimIn = 104.0f, kRimOut = 116.0f;
        const char* const kAxisLabel[6] = {"X", "Y", "Z", "Rx", "Ry", "Rz"};

        void render_bars(const Input& in, uint32_t now)
        {
            for (int i = 0; i < 6; ++i) {
                const float c = kSegCenter[i];
                const float v = clamp1(in.axes[i]);
                const bool lit = fabsf(v) > 0.01f;
                if (S()) ring_c(kCx, kCy, kRimIn, kRimOut, c - kSegHalf, c + kSegHalf, kAxisTrack[i % 3]);
                if (D() && lit) {
                    const float e = c + v * kSegHalf;
                    ring_c(kCx, kCy, kRimIn, kRimOut, fminf(c, e), fmaxf(c, e), kAxisColor[i % 3]);
                }
                if (D()) ring_c(kCx, kCy, kRimIn - 3, kRimOut + 3, c - 0.7f, c + 0.7f, kTick); // over the value
                if (S()) text_c(u8g2_font_9x15_t_cyrillic, kAxisLabel[i], static_cast<int>(px(kCx, 91, c)), static_cast<int>(py(kCy, 91, c)) + 5, kAxisColor[i % 3], 14);
            }
            if (S()) {
                text_c(u8g2_font_9x15_t_cyrillic, in.precision ? tr(in.lang, "ТОЧНИЙ", "PRECISION") : tr(in.lang, "ШВИДКІСТЬ", "SPEED"), 120, 80, in.precision ? kAmber : kGray, 14);
                speed_text(in, 120, 142, u8g2_font_logisoso42_tn, 44, u8g2_font_logisoso20_tr, 3);
                level_arcs(in, now, 62.0f, 70.0f, 20.0f, 8.0f);
            }
            if (in.dot && D()) disc_c(kCx, 91, 3, kAmber);
        }

        // ---------------------------------------------------------------- MINIMAL
        void render_minimal(const Input& in, uint32_t now)
        {
            if (S()) {
                circle_c(kCx, kCy, 109.0f, 2.0f, kTrack);
                text_c(u8g2_font_9x15_t_cyrillic, in.precision ? tr(in.lang, "ТОЧНИЙ", "PRECISION") : tr(in.lang, "ШВИДКІСТЬ", "SPEED"), 120, 74, in.precision ? kAmber : kGray, 14);
                speed_text(in, 120, 152, u8g2_font_logisoso58_tn, 60, u8g2_font_logisoso32_tr, 4);
                level_arcs(in, now, 88.0f, 99.0f, 23.0f, 9.5f);
            }
            recovering_dot(in, kCx, 12.0f);
        }

        // ---------------------------------------------------------------- CUBE
        // Wireframe cube with shaded visible faces, rotated by rx/ry/rz and moved by tx/ty/tz.
        // HID: tx right, ty toward the user, tz down. Cube space: x right, y up, z toward the
        // viewer, so x = X (red), y = Z (blue), z = Y (green).
        void render_cube(const Input& in, uint32_t now)
        {
            constexpr float kS = 28.0f, kT = 22.0f, kF = 260.0f, kCam = 0.38f;
            constexpr float cx = 120.0f, cy = 102.0f;
            constexpr uint8_t kAxisOfBit[3] = {0, 2, 1}; // cube axis -> HID axis color
            circle_c(kCx, kCy, 108.0f, 1.5f, kTrack);
            footer(in, now);

            const float* a = in.axes;
            const float tx = clamp1(a[0]) * kT, ty = -clamp1(a[2]) * kT, tz = clamp1(a[1]) * kT;
            const float ax = clamp1(a[3]) * 0.6f, az = clamp1(a[4]) * 0.6f, ay = -clamp1(a[5]) * 0.6f;
            const float cxr = cosf(ax), sxr = sinf(ax), cyr = cosf(ay), syr = sinf(ay), czr = cosf(az), szr = sinf(az);
            const float cc = cosf(kCam), cs = sinf(kCam);
            float vx[8], vy[8], vz[8], sx[8], sy[8];
            for (int i = 0; i < 8; ++i) {
                const float x = (i & 1) ? kS : -kS, y = (i & 2) ? kS : -kS, z = (i & 4) ? kS : -kS;
                const float x1 = x * czr - y * szr, y1 = x * szr + y * czr, z1 = z;
                const float y2 = y1 * cxr - z1 * sxr, z2 = y1 * sxr + z1 * cxr, x2 = x1;
                const float x3 = x2 * cyr + z2 * syr + tx, z3 = -x2 * syr + z2 * cyr + tz, y3 = y2 + ty;
                vx[i] = x3;
                vy[i] = y3 * cc - z3 * cs;
                vz[i] = y3 * cs + z3 * cc;
                const float k = kF / (kF - vz[i]);
                sx[i] = cx + vx[i] * k;
                sy[i] = cy - vy[i] * k;
            }
            // Cube center in camera space
            const float ccx = tx, ccy = ty * cc - tz * cs, ccz = ty * cs + tz * cc;
            // Faces: id = bit * 2 + side
            bool vis[6];
            for (int b = 0; b < 3; ++b) {
                const int p = (b + 1) % 3, q = (b + 2) % 3;
                for (int side = 0; side < 2; ++side) {
                    const int base = side << b;
                    const int idx[4] = {base, base | (1 << p), base | (1 << p) | (1 << q), base | (1 << q)};
                    float fx = 0, fy = 0, fz = 0;
                    for (int n : idx) {
                        fx += vx[n];
                        fy += vy[n];
                        fz += vz[n];
                    }
                    fx *= 0.25f;
                    fy *= 0.25f;
                    fz *= 0.25f;
                    const float nx = fx - ccx, ny = fy - ccy, nz = fz - ccz; // outward normal (len kS)
                    const float ex = -fx, ey = -fy, ez = kF - fz;          // toward the eye
                    const float d = nx * ex + ny * ey + nz * ez;
                    vis[b * 2 + side] = d > 0.0f;
                    if (d <= 0.0f) continue;
                    const float el = sqrtf(ex * ex + ey * ey + ez * ez) + 1e-6f;
                    const float facing = d / (kS * el); // 0..1
                    const uint16_t col = scale(kAxisColor[kAxisOfBit[b]], 0.12f + 0.2f * facing);
                    const int ymin = static_cast<int>(fminf(fminf(sy[idx[0]], sy[idx[1]]), fminf(sy[idx[2]], sy[idx[3]])));
                    const int ymax = static_cast<int>(fmaxf(fmaxf(sy[idx[0]], sy[idx[1]]), fmaxf(sy[idx[2]], sy[idx[3]]))) + 1;
                    if (!band_hits(ymin, ymax)) continue;
                    int16_t qx[4], qy[4];
                    for (int n = 0; n < 4; ++n) {
                        qx[n] = static_cast<int16_t>(lroundf(sx[idx[n]]));
                        qy[n] = static_cast<int16_t>(lroundf(sy[idx[n]]));
                    }
                    gfx().fillTriangle(qx[0], qy[0], qx[1], qy[1], qx[2], qy[2], col);
                    gfx().fillTriangle(qx[0], qy[0], qx[2], qy[2], qx[3], qy[3], col);
                }
            }
            // Edges of the visible faces, colored by their direction
            for (int i = 0; i < 8; ++i) {
                for (int b = 0; b < 3; ++b) {
                    if (i & (1 << b)) continue;
                    const int j = i | (1 << b);
                    const int p = (b + 1) % 3, q = (b + 2) % 3;
                    const bool show = vis[p * 2 + ((i >> p) & 1)] || vis[q * 2 + ((i >> q) & 1)];
                    if (!show) continue;
                    aline(sx[i], sy[i], sx[j], sy[j], 1.1f, kAxisColor[kAxisOfBit[b]]);
                }
            }
            recovering_dot(in, kCx, 12.0f);
        }

        // ---------------------------------------------------------------- JOYSTICK
        // Round X/Y pad with a dot in the center, Z as two arcs on the side rims, three
        // rotation dials above the pad.
        void render_joystick(const Input& in, uint32_t now)
        {
            constexpr float kPadR = 52.0f;
            const float* a = in.axes;
            // Pad
            if (S() && band_hits(120 - 54, 120 + 54)) {
                disc(kCx, kCy, kPadR, mix(kBlack, kTrack, 0.5f)); // follows the theme
                circle(kCx, kCy, kPadR / 2, 1.0f, kTrack);
                aline(kCx - kPadR + 4, kCy, kCx + kPadR - 4, kCy, 0.5f, kDarkGray);
                aline(kCx, kCy - kPadR + 4, kCx, kCy + kPadR - 4, 0.5f, kDarkGray);
                circle(kCx, kCy, kPadR, 1.5f, kTick);
            }
            // Z on both side rims: down (tz > 0) fills downward
            const float z = clamp1(a[2]) * 40.0f;
            const bool zlit = fabsf(z) > 0.4f;
            if (S()) {
                ring_c(kCx, kCy, 104, 112, 50, 130, kAxisTrack[2]);
                ring_c(kCx, kCy, 104, 112, 230, 310, kAxisTrack[2]);
            }
            if (D() && zlit) {
                ring_c(kCx, kCy, 104, 112, fminf(90, 90 + z), fmaxf(90, 90 + z), kAxisColor[2]);
                ring_c(kCx, kCy, 104, 112, fminf(270, 270 - z), fmaxf(270, 270 - z), kAxisColor[2]);
            }
            if (D()) { // ticks over the value
                ring_c(kCx, kCy, 101, 115, 89.3f, 90.7f, kTick);
                ring_c(kCx, kCy, 101, 115, 269.3f, 270.7f, kTick);
            }
            if (S()) {
                text_c(u8g2_font_9x15_t_cyrillic, "Z", 210, 125, kAxisColor[2], 14);
                text_c(u8g2_font_9x15_t_cyrillic, "Z", 31, 125, kAxisColor[2], 14);
            }
            // Rotation dials: Rx left, Ry top, Rz right; needle +-135 deg
            static const float kDialX[3] = {72, 120, 168}, kDialY[3] = {58, 46, 58};
            for (int i = 0; i < 3; ++i) {
                const float dx = kDialX[i], dy = kDialY[i];
                if (!band_hits(static_cast<int>(dy) - 17, static_cast<int>(dy) + 17)) continue;
                const float ang = clamp1(a[3 + i]) * 135.0f;
                if (S()) ring(dx, dy, 12, 15, 0, 360, kAxisTrack[i]);
                if (!D()) continue;
                if (fabsf(ang) > 1.0f) ring(dx, dy, 12, 15, fminf(0, ang), fmaxf(0, ang), kAxisColor[i]);
                aline(dx, dy - 15, dx, dy - 11, 0.6f, kTick);
                aline(dx, dy, px(dx, 10, ang), py(dy, 10, ang), 1.0f, kAxisColor[i]);
                disc(dx, dy, 2.2f, kWhite);
            }
            // X/Y dot, kept inside the pad
            float jx = clamp1(a[0]), jy = clamp1(a[1]);
            const float m = sqrtf(jx * jx + jy * jy);
            if (m > 1.0f) {
                jx /= m;
                jy /= m;
            }
            const float dotx = kCx + jx * (kPadR - 7), doty = kCy + jy * (kPadR - 7);
            if (D()) {
                if (m > 0.02f) aline(kCx, kCy, dotx, doty, 1.0f, scale(kAccent, 0.5f));
                disc_c(dotx, doty, 6.0f, kAccent);
            }
            if (S()) footer(in, now);
            recovering_dot(in, kCx, 12.0f);
        }

        // ---------------------------------------------------------------- GRAPH
        // 3.5 s history of push / tilt strength written around the circle by a rotating cursor
        // (like an oscilloscope in roll mode): angle = time, radius = strength.
        constexpr int kHistN = 140;
        constexpr uint32_t kBinMs = 25; // 140 x 25 ms = 3.5 s per turn
        constexpr int kHistGap = 4;     // erased bins ahead of the cursor
        constexpr float kHistBase = 64.0f, kHistScale = 40.0f;
        uint8_t g_hist_t[kHistN], g_hist_r[kHistN];
        uint32_t g_hist_abs = 0; // absolute bin number of the cursor
        bool g_hist_active = false;

        inline int hist_cur() { return static_cast<int>(g_hist_abs % kHistN); }

        bool step_graph(const Input& in, uint32_t now)
        {
            const uint32_t abs_now = now / kBinMs;
            const uint8_t t = static_cast<uint8_t>(lroundf(mag3(&in.axes[0]) * 255.0f));
            const uint8_t r = static_cast<uint8_t>(lroundf(mag3(&in.axes[3]) * 255.0f));
            const uint32_t n = abs_now - g_hist_abs;
            if (n >= static_cast<uint32_t>(kHistN)) {
                for (int i = 0; i < kHistN; ++i) g_hist_t[i] = g_hist_r[i] = 0;
            }
            else {
                for (uint32_t k = 1; k < n; ++k) { // bins skipped between frames: current value
                    const int i = static_cast<int>((g_hist_abs + k) % kHistN);
                    g_hist_t[i] = t;
                    g_hist_r[i] = r;
                }
            }
            g_hist_abs = abs_now;
            g_hist_t[hist_cur()] = t;
            g_hist_r[hist_cur()] = r;
            bool any = false;
            const int cur = hist_cur();
            for (int age = 0; age < kHistN - kHistGap && !any; ++age) {
                const int i = (cur - age + kHistN) % kHistN;
                any = g_hist_t[i] || g_hist_r[i];
            }
            g_hist_active = any;
            return any;
        }

        void render_graph(const Input& in, uint32_t now)
        {
            circle_c(kCx, kCy, kHistBase, 1.0f, mix(kTrack, kTick, 0.3f));
            circle_c(kCx, kCy, kHistBase + kHistScale * 0.5f, 1.0f, kTrack);
            circle_c(kCx, kCy, kHistBase + kHistScale, 1.0f, kTrack);
            const int cur = hist_cur();
            constexpr float kStep = 360.0f / kHistN;
            const uint16_t spoke_c = mix(kAccentDim, kAccent, 0.15f);
            // Push as a radial histogram, then both traces
            for (int age = 0; age < kHistN - kHistGap; ++age) {
                const int i = (cur - age + kHistN) % kHistN;
                if (g_hist_t[i] > 3) spoke(kHistBase, kHistBase + g_hist_t[i] * (kHistScale / 255.0f), i * kStep, 1.2f, spoke_c);
            }
            for (int pass = 0; pass < 2; ++pass) {
                const uint8_t* h = pass == 0 ? g_hist_r : g_hist_t;
                const uint16_t c = pass == 0 ? kTilt : kPush;
                const float w = pass == 0 ? 0.9f : 1.1f;
                for (int age = 1; age < kHistN - kHistGap; ++age) {
                    const int i = (cur - age + kHistN) % kHistN, j = (i + 1) % kHistN;
                    if (h[i] == 0 && h[j] == 0) continue; // flat baseline: the circle shows it
                    const float ri = kHistBase + h[i] * (kHistScale / 255.0f);
                    const float rj = kHistBase + h[j] * (kHistScale / 255.0f);
                    aline(px(kCx, ri, i * kStep), py(kCy, ri, i * kStep), px(kCx, rj, j * kStep), py(kCy, rj, j * kStep), w, c);
                }
            }
            if (g_hist_active) spoke(kHistBase - 4, kHistBase + kHistScale + 4, (cur + 1) * kStep, 0.6f, kDarkGray);
            // Center: legend, speed, level
            if (band_hits(76, 94)) {
                const char* lp = tr(in.lang, "ЗСУВ", "PUSH");
                const char* lt = tr(in.lang, "НАХИЛ", "TILT");
                const int wp = text_width(u8g2_font_7x13_t_cyrillic, lp);
                const int wt = text_width(u8g2_font_7x13_t_cyrillic, lt);
                const int x0 = 120 - (wp + 10 + wt) / 2;
                text(u8g2_font_7x13_t_cyrillic, lp, x0, 92, kPush, 12);
                text(u8g2_font_7x13_t_cyrillic, lt, x0 + wp + 10, 92, kTilt, 12);
            }
            center_speed(in, now);
            recovering_dot(in, kCx, 12.0f);
        }

        // ---------------------------------------------------------------- HORIZON
        // Attitude indicator: sky / ground split by the horizon (pitch = forward/back tilt,
        // roll = sideways tilt), roll scale at the top, twist as an arc in the bezel.
        void render_horizon(const Input& in, uint32_t now)
        {
            constexpr float kR = 106.0f;
            const uint16_t kSky = rgb(18, 62, 120), kGround = rgb(92, 54, 22), kBezel = rgb(16, 18, 24);
            const float* a = in.axes;
            const float roll = clamp1(a[4]) * 0.8f;
            const float pitch = clamp1(a[3]) * 55.0f;
            const float cr = cosf(roll), sr = sinf(roll);
            // Sky / ground / bezel spans, row by row
            for (int y = band_y0(); y < band_y1(); ++y) {
                const float dy = y + 0.5f - kCy;
                if (fabsf(dy) >= kR) {
                    fill_rect(0, y, kW, 1, kBezel);
                    continue;
                }
                const float h = sqrtf(kR * kR - dy * dy);
                const int xa = static_cast<int>(ceilf(kCx - h - 0.5f));
                const int xb = static_cast<int>(floorf(kCx + h - 0.5f)) + 1;
                fill_rect(0, y, xa, 1, kBezel);
                fill_rect(xb, y, kW - xb, 1, kBezel);
                // ground where -sr * dx + cr * dy > pitch
                if (fabsf(sr) < 1e-4f) {
                    fill_rect(xa, y, xb - xa, 1, cr * dy > pitch ? kGround : kSky);
                    continue;
                }
                const float dxb = (cr * dy - pitch) / sr;
                int xs = static_cast<int>(ceilf(dxb + kCx - 0.5f));
                xs = xs < xa ? xa : (xs > xb ? xb : xs);
                if (sr > 0.0f) {
                    fill_rect(xa, y, xs - xa, 1, kGround);
                    fill_rect(xs, y, xb - xs, 1, kSky);
                }
                else {
                    fill_rect(xa, y, xs - xa, 1, kSky);
                    fill_rect(xs, y, xb - xs, 1, kGround);
                }
            }
            // Pitch ladder and horizon line (rotated frame: lx along, ly across, ground at ly > pitch)
            auto rot_line = [&](float lx0, float lx1, float ly, float w, uint16_t c) {
                aline(kCx + lx0 * cr - ly * sr, kCy + lx0 * sr + ly * cr, kCx + lx1 * cr - ly * sr, kCy + lx1 * sr + ly * cr, w, c);
            };
            static const float kLadder[4] = {-50, -25, 25, 50};
            for (float off : kLadder) {
                const float ly = pitch + off;
                if (fabsf(ly) > 80.0f) continue;
                const float hw = fabsf(off) > 30.0f ? 22.0f : 14.0f;
                rot_line(-hw, hw, ly, 0.6f, rgb(205, 210, 220));
            }
            if (fabsf(pitch) < kR - 2) {
                const float half = sqrtf((kR - 1) * (kR - 1) - pitch * pitch);
                rot_line(-half, half, pitch, 1.0f, kWhite);
            }
            circle_c(kCx, kCy, kR, 2.0f, kTick); // AA rim over the jagged span ends
            // Roll scale (fixed) and roll pointer (turns with the horizon)
            if (band_hits(0, 60)) {
                static const int8_t kRollTicks[11] = {-60, -45, -30, -20, -10, 0, 10, 20, 30, 45, 60};
                for (int8_t t : kRollTicks) {
                    const bool major = t == 0 || t == 30 || t == -30 || t == 60 || t == -60;
                    spoke(major ? 89.0f : 94.0f, 102.0f, t, major ? 0.9f : 0.6f, kWhite);
                }
                const float rd = roll * 57.2958f;
                gfx().fillTriangle(static_cast<int16_t>(lroundf(px(kCx, 87, rd))), static_cast<int16_t>(lroundf(py(kCy, 87, rd))),
                                   static_cast<int16_t>(lroundf(px(kCx, 78, rd - 4.5f))), static_cast<int16_t>(lroundf(py(kCy, 78, rd - 4.5f))),
                                   static_cast<int16_t>(lroundf(px(kCx, 78, rd + 4.5f))), static_cast<int16_t>(lroundf(py(kCy, 78, rd + 4.5f))), kYellow);
            }
            // Twist in the bezel
            const float hd = clamp1(a[5]) * 120.0f;
            if (fabsf(hd) > 0.5f) ring_c(kCx, kCy, 109, 114, fminf(0, hd), fmaxf(0, hd), kAccent);
            ring_c(kCx, kCy, 107, 116, -0.8f, 0.8f, kGray);
            // Fixed aircraft symbol
            if (band_hits(114, 132)) {
                aline(kCx - 54, kCy, kCx - 22, kCy, 2.0f, kBlack);
                aline(kCx + 22, kCy, kCx + 54, kCy, 2.0f, kBlack);
                aline(kCx - 54, kCy, kCx - 22, kCy, 1.5f, kYellow);
                aline(kCx + 22, kCy, kCx + 54, kCy, 1.5f, kYellow);
                aline(kCx - 15, kCy, kCx, kCy + 9, 1.6f, kYellow);
                aline(kCx, kCy + 9, kCx + 15, kCy, 1.6f, kYellow);
                disc(kCx, kCy, 2.5f, kYellow);
            }
            footer(in, now);
            recovering_dot(in, kCx, 12.0f);
        }

        // ---------------------------------------------------------------- RADAR
        // Radar disc: push = cyan dot (filled when pushed down, a ring when pulled up),
        // tilt = magenta cross, twist = blue needle.
        void render_radar(const Input& in, uint32_t now)
        {
            constexpr float kRange = 84.0f;
            const float* a = in.axes;
            const uint16_t grid = mix(kAccentDim, kAccent, 0.15f), grid_dim = kAccentDim; // follow the theme
            if (S()) {
                fill_disc(kCx, kCy, 112.0f, mix(kBlack, kAccentDim, 0.3f));
                aline(kCx - 110, kCy, kCx + 110, kCy, 0.5f, grid_dim);
                aline(kCx, kCy - 110, kCx, kCy + 110, 0.5f, grid_dim);
                circle_c(kCx, kCy, 42.0f, 1.0f, grid);
                circle_c(kCx, kCy, kRange, 1.0f, grid);
                circle_c(kCx, kCy, 112.0f, 2.0f, mix(kAccentDim, kAccent, 0.45f));
                for (int d = 0; d < 360; d += 30) spoke(104.0f, 111.0f, static_cast<float>(d), 0.6f, grid);
                footer(in, now);
            }
            if (!D()) return;
            // Twist needle
            const float tw = clamp1(a[5]) * 135.0f;
            spoke(6.0f, 100.0f, tw, 1.1f, kAxisColor[2]);
            disc_c(px(kCx, 100, tw), py(kCy, 100, tw), 3.0f, kAxisColor[2]);
            // Tilt cross
            // (diagonals are kept on the full-scale ring, else they would leave the screen)
            auto in_disc = [](float& u, float& v) {
                const float m = sqrtf(u * u + v * v);
                if (m > 1.0f) {
                    u /= m;
                    v /= m;
                }
            };
            float tu = clamp1(a[4]), tv = -clamp1(a[3]);
            in_disc(tu, tv);
            const float rx = kCx + tu * kRange, ry = kCy + tv * kRange;
            aline(rx - 6, ry - 6, rx + 6, ry + 6, 1.3f, kTilt);
            aline(rx - 6, ry + 6, rx + 6, ry - 6, 1.3f, kTilt);
            // Push dot
            float pu = clamp1(a[0]), pv = clamp1(a[1]);
            in_disc(pu, pv);
            const float dx = kCx + pu * kRange, dy = kCy + pv * kRange;
            const float pr = 5.0f + fabsf(clamp1(a[2])) * 6.0f;
            if (a[2] >= 0.0f) disc_c(dx, dy, pr, kPush);
            else circle_c(dx, dy, pr - 1.0f, 2.0f, kPush);
            disc_c(kCx, kCy, 2.0f, grid);
            recovering_dot(in, kCx, 12.0f);
        }

        // ---------------------------------------------------------------- GAUGES
        // Two half-ring dials: push strength over the top, tilt strength under the bottom,
        // both starting at 9 o'clock; values as text inside, speed in the center.
        void gauge(float v, bool top, uint16_t c)
        {
            constexpr float kIn = 90.0f, kOut = 102.0f;
            const float start = 270.0f, span = 176.0f; // 2 deg gap at 3 and 9 o'clock
            // angle of a value: top: 272 -> 448 clockwise; bottom: 268 -> 92 counter-clockwise
            auto ang = [&](float t) { return top ? start + 2.0f + t * span : start - 2.0f - t * span; };
            if (S()) {
                if (top) ring_c(kCx, kCy, kIn, kOut, ang(0), ang(1), kTrack);
                else ring_c(kCx, kCy, kIn, kOut, ang(1), ang(0), kTrack);
                for (int k = 0; k <= 10; ++k) {
                    const bool major = k % 5 == 0;
                    spoke(major ? 81.0f : 84.0f, 87.0f, ang(k * 0.1f), major ? 0.8f : 0.55f, major ? kGray : kTick);
                }
            }
            if (!D()) return;
            if (v > 0.005f) {
                if (top) ring_c(kCx, kCy, kIn, kOut, ang(0), ang(v), c);
                else ring_c(kCx, kCy, kIn, kOut, ang(v), ang(0), c);
            }
            const float pa = ang(v);
            disc_c(px(kCx, (kIn + kOut) * 0.5f, pa), py(kCy, (kIn + kOut) * 0.5f, pa), 7.0f, kBlack);
            disc_c(px(kCx, (kIn + kOut) * 0.5f, pa), py(kCy, (kIn + kOut) * 0.5f, pa), 5.0f, kWhite);
        }

        void render_gauges(const Input& in, uint32_t now)
        {
            const float push = mag3(&in.axes[0]), tilt = mag3(&in.axes[3]);
            gauge(push, true, kPush);
            gauge(tilt, false, kTilt);
            if (S()) center_speed(in, now);
            recovering_dot(in, kCx, 12.0f);
            if (!D()) return;
            char buf[24];
            snprintf(buf, sizeof(buf), "%s %d%%", tr(in.lang, "ЗСУВ", "PUSH"), static_cast<int>(lroundf(push * 100)));
            text_c(u8g2_font_9x15_t_cyrillic, buf, 120, 76, kPush, 14);
            snprintf(buf, sizeof(buf), "%s %d%%", tr(in.lang, "НАХИЛ", "TILT"), static_cast<int>(lroundf(tilt * 100)));
            text_c(u8g2_font_9x15_t_cyrillic, buf, 120, 188, kTilt, 14);
        }

        // ---------------------------------------------------------------- EQUALIZER
        // Six radial LED bars (sunburst, same angles as the BARS rim gauges: X/Y/Z on top,
        // Rx/Ry/Rz below), peak LED falls back slowly.
        constexpr int kLeds = 9;
        constexpr float kLed0 = 54.0f, kLedPitch = 6.4f;
        constexpr uint32_t kPeakHoldMs = 350;
        constexpr float kPeakFallPerMs = 0.0008f; // full scale in ~1.25 s
        float g_peak[6];
        uint32_t g_peak_hold[6];
        uint32_t g_peak_ms = 0;

        bool step_equalizer(const Input& in, uint32_t now)
        {
            uint32_t dt = now - g_peak_ms;
            if (dt > 200) dt = 200;
            g_peak_ms = now;
            bool falling = false;
            for (int i = 0; i < 6; ++i) {
                const float v = fabsf(clamp1(in.axes[i]));
                if (v >= g_peak[i]) {
                    g_peak[i] = v;
                    g_peak_hold[i] = now + kPeakHoldMs;
                }
                else if (static_cast<int32_t>(now - g_peak_hold[i]) >= 0) {
                    g_peak[i] = fmaxf(v, g_peak[i] - dt * kPeakFallPerMs);
                }
                if (g_peak[i] > v + 0.001f) falling = true;
            }
            return falling;
        }

        void render_equalizer(const Input& in, uint32_t now)
        {
            for (int i = 0; i < 6; ++i) {
                const float th = kSegCenter[i];
                const float s = sinf(th * 0.01745329f), c = cosf(th * 0.01745329f);
                const float v = fabsf(clamp1(in.axes[i]));
                const int lit = static_cast<int>(lroundf(v * kLeds));
                const int peak = static_cast<int>(lroundf(g_peak[i] * kLeds)) - 1;
                const uint16_t on = kAxisColor[i % 3];
                const uint16_t pk = mix(on, kWhite, 0.6f);
                for (int j = 0; j < kLeds; ++j) {
                    const float r = kLed0 + j * kLedPitch;
                    const float hw = 5.0f + j * 0.45f; // wider toward the rim
                    const float mx = kCx + r * s, my = kCy - r * c;
                    // tangent = (c, s)
                    const uint16_t col = j == peak && peak >= lit - 1 ? pk : (j < lit ? on : kAxisTrack[i % 3]);
                    aline(mx - c * hw, my - s * hw, mx + c * hw, my + s * hw, 2.3f, col);
                }
            }
            center_speed(in, now);
            recovering_dot(in, kCx, 12.0f);
        }

        bool g_was_animating = false;
    } // namespace

    void reset(uint8_t layout, uint32_t now)
    {
        (void)layout;
        for (int i = 0; i < kHistN; ++i) g_hist_t[i] = g_hist_r[i] = 0;
        g_hist_abs = now / kBinMs;
        g_hist_active = false;
        for (int i = 0; i < 6; ++i) {
            g_peak[i] = 0.0f;
            g_peak_hold[i] = now;
        }
        g_peak_ms = now;
        g_was_animating = false;
    }

    bool step(uint8_t layout, const Input& in, uint32_t now)
    {
        bool anim = in.mode_ms != 0 && now - in.mode_ms < kModeAnimMs;
        switch (layout) {
            case OledDisplay::LAYOUT_GRAPH: anim |= step_graph(in, now); break;
            case OledDisplay::LAYOUT_EQUALIZER: anim |= step_equalizer(in, now); break;
            default: break;
        }
        // One more frame after an animation ends, so its final state is drawn
        const bool ret = anim || g_was_animating;
        g_was_animating = anim;
        return ret;
    }

    uint32_t static_sig(uint8_t layout, const Input& in, uint32_t now)
    {
        switch (layout) {
            case OledDisplay::LAYOUT_BARS:
            case OledDisplay::LAYOUT_MINIMAL:
            case OledDisplay::LAYOUT_JOYSTICK:
            case OledDisplay::LAYOUT_RADAR:
            case OledDisplay::LAYOUT_GAUGES: break;
            default: return 0;
        }
        // Everything the static parts depend on (the level arcs move during a mode change)
        const uint32_t level = static_cast<uint32_t>(lroundf(shown_level(in, now) * 1000.0f));
        uint32_t h = 2166136261u;
        const uint32_t parts[6] = {layout, in.mode, level, in.pct, in.precision ? 1u : 0u, in.lang};
        for (uint32_t part : parts) h = (h ^ part) * 16777619u;
        return h | 1u;
    }

    void render(uint8_t layout, const Input& in, uint32_t now, Layer layer)
    {
        g_layer = static_sig(layout, in, now) ? layer : LAYER_ALL;
        switch (layout) {
            case OledDisplay::LAYOUT_CUBE: render_cube(in, now); break;
            case OledDisplay::LAYOUT_JOYSTICK: render_joystick(in, now); break;
            case OledDisplay::LAYOUT_MINIMAL: render_minimal(in, now); break;
            case OledDisplay::LAYOUT_GRAPH: render_graph(in, now); break;
            case OledDisplay::LAYOUT_HORIZON: render_horizon(in, now); break;
            case OledDisplay::LAYOUT_RADAR: render_radar(in, now); break;
            case OledDisplay::LAYOUT_GAUGES: render_gauges(in, now); break;
            case OledDisplay::LAYOUT_EQUALIZER: render_equalizer(in, now); break;
            default: render_bars(in, now); break;
        }
    }
} // namespace round_home

#endif
