#include "round_saver.h"

#if ROUND_LCD_ENABLED

// Screensaver themes for the round 240x240 LCD: color ports of the OLED themes in
// oled_display.cpp (drawSaverFrame), laid out for the circle. See round_gfx.h, FRAME MODEL:
// step() advances the state once per frame (all randomness lives there), render() draws the
// whole scene for the current band and only reads state.

#include <Arduino_GFX.h>
#include <math.h>
#include <string.h>

#include "oled_display.h"
#include "round_gfx.h"

namespace round_saver {
    namespace {
        using rgfx::rgb;

        constexpr float kPi = 3.14159265f;
        constexpr float kRad = 117.0f; // content radius
        constexpr float kFrameMs = 33.3f;

        // ------------------------------------------------------------------ common helpers

        uint32_t g_rng = 0x9E3779B9u;
        inline uint32_t rnd()
        {
            uint32_t x = g_rng;
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            g_rng = x;
            return x;
        }
        inline float frand(float lo, float hi) { return lo + (hi - lo) * static_cast<float>(rnd() >> 8) * (1.0f / 16777216.0f); }
        inline int irand(int n) { return static_cast<int>(rnd() % static_cast<uint32_t>(n)); }
        inline float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
        inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

        // Half height of the circle at column x (center 120)
        inline float circ_half(float x, float r = kRad)
        {
            const float dx = x - rgfx::kCx;
            const float h2 = r * r - dx * dx;
            return h2 > 0.0f ? sqrtf(h2) : 0.0f;
        }

        // Pixel clipped to the band and the content circle
        inline void cpix(int x, int y, uint16_t c)
        {
            if (y < rgfx::band_y0() || y >= rgfx::band_y1() || x < 0 || x >= rgfx::kW) return;
            const float dx = x + 0.5f - rgfx::kCx, dy = y + 0.5f - rgfx::kCy;
            if (dx * dx + dy * dy > kRad * kRad) return;
            rgfx::pixel(x, y, c);
        }

        inline void cblock(int x, int y, int s, uint16_t c)
        {
            for (int j = 0; j < s; ++j) {
                for (int i = 0; i < s; ++i) cpix(x + i, y + j, c);
            }
        }

        uint16_t hsv(float h, float s, float v)
        {
            h = fmodf(h, 360.0f);
            if (h < 0.0f) h += 360.0f;
            const float c = v * s;
            const float hp = h / 60.0f;
            const float x = c * (1.0f - fabsf(fmodf(hp, 2.0f) - 1.0f));
            float r = 0, g = 0, b = 0;
            if (hp < 1) { r = c; g = x; }
            else if (hp < 2) { r = x; g = c; }
            else if (hp < 3) { g = c; b = x; }
            else if (hp < 4) { g = x; b = c; }
            else if (hp < 5) { r = x; b = c; }
            else { r = c; b = x; }
            const float m = v - c;
            return rgb(static_cast<uint8_t>((r + m) * 255.0f), static_cast<uint8_t>((g + m) * 255.0f),
                       static_cast<uint8_t>((b + m) * 255.0f));
        }

        // Anti-aliased thick line (round ends) that only visits the pixels near the line in each
        // row: rgfx::capsule scans the whole bounding box, which is slow for long diagonals.
        void __not_in_flash_func(aline)(float x0, float y0, float x1, float y1, float r, uint16_t color)
        {
            const int ys = max(rgfx::band_y0(), static_cast<int>(floorf(fminf(y0, y1) - r - 1.0f)));
            const int ye = min(rgfx::band_y1() - 1, static_cast<int>(ceilf(fmaxf(y0, y1) + r + 1.0f)));
            if (ys > ye) return;
            const int bxs = max(0, static_cast<int>(floorf(fminf(x0, x1) - r - 1.0f)));
            const int bxe = min(rgfx::kW - 1, static_cast<int>(ceilf(fmaxf(x0, x1) + r + 1.0f)));
            if (bxs > bxe) return;
            const float vx = x1 - x0, vy = y1 - y0;
            const float l2 = vx * vx + vy * vy + 1e-6f;
            const float len = sqrtf(l2);
            const bool steep = fabsf(vy) > 0.02f * len;
            const float inv_vy = steep ? 1.0f / vy : 0.0f;
            const float hw = steep ? (r + 0.5f) * len / fabsf(vy) : 0.0f;
            const float rr = (r + 0.5f) * (r + 0.5f);
            for (int y = ys; y <= ye; ++y) {
                const float yc = y + 0.5f;
                int xs = bxs, xe = bxe;
                if (steep) {
                    const float xc = x0 + (yc - y0) * vx * inv_vy;
                    xs = max(xs, static_cast<int>(floorf(xc - hw - 0.5f)));
                    xe = min(xe, static_cast<int>(ceilf(xc + hw - 0.5f)));
                }
                const float qy = yc - y0;
                for (int x = xs; x <= xe; ++x) {
                    const float qx = x + 0.5f - x0;
                    const float t = clamp01((qx * vx + qy * vy) / l2);
                    const float ex = qx - t * vx, ey = qy - t * vy;
                    const float d2 = ex * ex + ey * ey;
                    if (d2 > rr) continue;
                    rgfx::plot(x, y, color, clamp01(r - sqrtf(d2) + 0.5f));
                }
            }
        }

        // Clips a segment to the circle of radius r around the screen center (false = outside)
        bool clip_seg(float& x0, float& y0, float& x1, float& y1, float r)
        {
            const float dx = x1 - x0, dy = y1 - y0;
            const float fx = x0 - rgfx::kCx, fy = y0 - rgfx::kCy;
            const float a = dx * dx + dy * dy;
            if (a < 1e-6f) return fx * fx + fy * fy <= r * r;
            const float b = 2.0f * (fx * dx + fy * dy);
            const float c = fx * fx + fy * fy - r * r;
            const float disc = b * b - 4.0f * a * c;
            if (disc <= 0.0f) return false;
            const float s = sqrtf(disc);
            const float ta = fmaxf(0.0f, (-b - s) / (2.0f * a));
            const float tb = fminf(1.0f, (-b + s) / (2.0f * a));
            if (ta >= tb) return false;
            const float ox = x0, oy = y0;
            x0 = ox + dx * ta;
            y0 = oy + dy * ta;
            x1 = ox + dx * tb;
            y1 = oy + dy * tb;
            return true;
        }

        // Only one theme runs at a time: the big per-theme arrays share this pool
        constexpr size_t kPoolSize = 8 * 1024; // life (7.4 KB) is the largest
        alignas(8) uint8_t g_pool[kPoolSize];
        template <typename T>
        T& pool()
        {
            static_assert(sizeof(T) <= kPoolSize, "saver pool too small");
            return *reinterpret_cast<T*>(g_pool);
        }

        uint8_t g_theme = 0xFF; // theme the state was initialized for
        uint32_t g_last_ms = 0;
        float g_f = 1.0f;       // frame time in units of 33 ms (step only)

        // ------------------------------------------------------------------ cube
        // Two nested wireframe cubes (outer one with a color cycle, inner amber one
        // counter-rotating) in the middle, drifting slightly; depth-shaded edges, glowing front.

        const int8_t kCubeV[8][3] = {{-1, -1, -1}, {1, -1, -1}, {1, 1, -1}, {-1, 1, -1}, {-1, -1, 1}, {1, -1, 1}, {1, 1, 1}, {-1, 1, 1}};
        const uint8_t kCubeE[12][2] = {{0, 1}, {1, 2}, {2, 3}, {3, 0}, {4, 5}, {5, 6}, {6, 7}, {7, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};

        struct CubeProj {
            float x[8], y[8], z[8];
            uint8_t order[12]; // edges far -> near
            float ez[12];      // edge depth (-1.7 near .. 1.7 far)
        };
        CubeProj g_cube_out, g_cube_in;
        float g_cube_hue = 0.0f;

        void cube_project(CubeProj& p, float cx, float cy, float s, float ax, float ay, float az)
        {
            const float sa = sinf(ax), ca = cosf(ax), sb = sinf(ay), cb = cosf(ay), sc = sinf(az), cc = cosf(az);
            for (int i = 0; i < 8; ++i) {
                float x = kCubeV[i][0], y = kCubeV[i][1], z = kCubeV[i][2];
                float t = y * ca - z * sa;
                z = y * sa + z * ca;
                y = t;
                t = x * cb + z * sb;
                z = -x * sb + z * cb;
                x = t;
                t = x * cc - y * sc;
                y = x * sc + y * cc;
                x = t;
                const float k = 340.0f / (340.0f + z * s);
                p.x[i] = cx + x * s * k;
                p.y[i] = cy + y * s * k;
                p.z[i] = z;
            }
            for (int e = 0; e < 12; ++e) {
                p.ez[e] = (p.z[kCubeE[e][0]] + p.z[kCubeE[e][1]]) * 0.5f;
                p.order[e] = static_cast<uint8_t>(e);
            }
            for (int i = 1; i < 12; ++i) { // insertion sort, far (large z) first
                const uint8_t v = p.order[i];
                int j = i - 1;
                while (j >= 0 && p.ez[p.order[j]] < p.ez[v]) {
                    p.order[j + 1] = p.order[j];
                    --j;
                }
                p.order[j + 1] = v;
            }
        }

        void cube_step(uint32_t now)
        {
            const float t = now * 0.001f;
            const float cx = 120.0f + 8.0f * sinf(t * 0.31f);
            const float cy = 120.0f + 8.0f * sinf(t * 0.23f + 1.0f);
            const float s = 56.0f + 3.0f * sinf(t * 0.8f);
            cube_project(g_cube_out, cx, cy, s, t * 0.7f, t * 0.45f + 0.4f, t * 0.2f);
            cube_project(g_cube_in, cx, cy, s * 0.48f, -t * 1.1f, -t * 0.8f, t * 0.3f);
            g_cube_hue = fmodf(t * 9.0f + 190.0f, 360.0f);
        }

        inline float cube_front(float z) { return clamp01((1.75f - z) / 3.5f); } // 0 far .. 1 near

        void cube_render()
        {
            const CubeProj& o = g_cube_out;
            const CubeProj& in = g_cube_in;
            const uint16_t base = hsv(g_cube_hue, 0.7f, 1.0f);
            const uint16_t inner = hsv(g_cube_hue + 170.0f, 0.75f, 1.0f);
            // Outer back edges
            for (int i = 0; i < 12; ++i) {
                const int e = o.order[i];
                if (o.ez[e] <= 0.0f) continue;
                const float f = cube_front(o.ez[e]);
                aline(o.x[kCubeE[e][0]], o.y[kCubeE[e][0]], o.x[kCubeE[e][1]], o.y[kCubeE[e][1]], 0.6f + 0.7f * f,
                      rgfx::scale(base, 0.2f + 0.6f * f));
            }
            // Inner cube
            for (int i = 0; i < 12; ++i) {
                const int e = in.order[i];
                const float f = cube_front(in.ez[e]);
                aline(in.x[kCubeE[e][0]], in.y[kCubeE[e][0]], in.x[kCubeE[e][1]], in.y[kCubeE[e][1]], 0.55f + 0.5f * f,
                      rgfx::scale(inner, 0.3f + 0.7f * f));
            }
            for (int v = 0; v < 8; ++v) {
                const float f = cube_front(in.z[v] * 2.0f);
                if (!rgfx::band_hits(static_cast<int>(in.y[v]) - 3, static_cast<int>(in.y[v]) + 3)) continue;
                rgfx::disc(in.x[v], in.y[v], 1.0f + 0.8f * f, rgfx::scale(inner, 0.4f + 0.6f * f));
            }
            // Outer front edges: glow first, then the lines
            const uint16_t glow = rgfx::scale(base, 0.16f);
            for (int i = 0; i < 12; ++i) {
                const int e = o.order[i];
                if (o.ez[e] > 0.0f) continue;
                aline(o.x[kCubeE[e][0]], o.y[kCubeE[e][0]], o.x[kCubeE[e][1]], o.y[kCubeE[e][1]], 3.0f, glow);
            }
            for (int i = 0; i < 12; ++i) {
                const int e = o.order[i];
                if (o.ez[e] > 0.0f) continue;
                const float f = cube_front(o.ez[e]);
                aline(o.x[kCubeE[e][0]], o.y[kCubeE[e][0]], o.x[kCubeE[e][1]], o.y[kCubeE[e][1]], 0.9f + 0.7f * f,
                      rgfx::scale(base, 0.55f + 0.45f * f));
            }
            const uint16_t vcol = rgfx::mix(base, rgfx::kWhite, 0.55f);
            for (int v = 0; v < 8; ++v) {
                if (!rgfx::band_hits(static_cast<int>(o.y[v]) - 5, static_cast<int>(o.y[v]) + 5)) continue;
                const float f = cube_front(o.z[v] * 1.7f);
                rgfx::disc(o.x[v], o.y[v], 1.4f + 1.8f * f, rgfx::scale(vcol, 0.3f + 0.7f * f));
            }
        }

        // ------------------------------------------------------------------ stars (warp)
        // Stars fly out radially from the center; streak length follows the (slowly pulsing)
        // speed, brightness and size grow as they come closer. Warm white with a few tints.

        constexpr int kStars = 150;
        constexpr float kStarF = 100.0f;
        struct Star {
            float x, y, z;
            uint8_t tint;
        };
        struct StarsMem {
            Star stars[kStars];
        };
        Star (&g_stars)[kStars] = pool<StarsMem>().stars;
        float g_warp = 0.01f;
        float g_hyper = 0.0f; // set_hyper(): jump to light speed before sleep
        const uint16_t kStarTint[4] = {rgb(255, 236, 205), rgb(255, 250, 242), rgb(200, 215, 255), rgb(255, 212, 150)};

        void star_reset(Star& s, bool far_away)
        {
            const float a = frand(0.0f, 2.0f * kPi);
            const float r = frand(0.06f, 1.1f);
            s.x = r * cosf(a);
            s.y = r * sinf(a);
            s.z = far_away ? frand(0.85f, 1.0f) : frand(0.08f, 1.0f);
            const int k = irand(10);
            s.tint = static_cast<uint8_t>(k < 4 ? 0 : (k < 7 ? 1 : (k < 9 ? 2 : 3)));
        }

        void stars_reset()
        {
            for (int i = 0; i < kStars; ++i) star_reset(g_stars[i], false);
        }

        void stars_step(uint32_t now)
        {
            const float cruise = 0.0095f + 0.0055f * sinf(now * 0.00021f);
            g_warp = cruise + (0.16f - cruise) * powf(g_hyper, 2.2f); // accelerates, fastest at the end
            for (int i = 0; i < kStars; ++i) {
                Star& s = g_stars[i];
                s.z -= g_warp * g_f;
                if (s.z < 0.03f) {
                    star_reset(s, true);
                    continue;
                }
                const float sx = s.x / s.z * kStarF, sy = s.y / s.z * kStarF;
                if (sx * sx + sy * sy > 116.0f * 116.0f) star_reset(s, true);
            }
        }

        void stars_render()
        {
            for (int i = 0; i < kStars; ++i) {
                const Star& s = g_stars[i];
                const float hx = rgfx::kCx + s.x / s.z * kStarF, hy = rgfx::kCy + s.y / s.z * kStarF;
                const float zt = s.z + g_warp * 7.0f;
                const float tx = rgfx::kCx + s.x / zt * kStarF, ty = rgfx::kCy + s.y / zt * kStarF;
                if (!rgfx::band_hits(static_cast<int>(fminf(hy, ty)) - 4, static_cast<int>(fmaxf(hy, ty)) + 4)) continue;
                float v = clamp01((1.05f - s.z) * 1.15f);
                v = 0.12f + 0.88f * v * v;
                v += (1.0f - v) * g_hyper * 0.7f; // streaks brighten toward light speed
                const uint16_t c = rgfx::scale(kStarTint[s.tint], v);
                if (s.z > 0.75f && g_hyper < 0.1f) {
                    cpix(static_cast<int>(hx), static_cast<int>(hy), c);
                    continue;
                }
                const float w = 0.45f + 0.6f * (1.0f - s.z);
                const float mx = (hx + tx) * 0.5f, my = (hy + ty) * 0.5f;
                aline(tx, ty, mx, my, w * 0.8f, rgfx::scale(c, 0.4f)); // tail fades toward the center
                aline(mx, my, hx, hy, w, c);
                if (s.z < 0.35f) rgfx::disc(hx, hy, 0.8f + (0.35f - s.z) * 5.0f, c);
            }
        }

        // ------------------------------------------------------------------ rain
        // Blue streaks in three depth layers with a slowly changing wind, splashing (ripple +
        // droplets) on the circle's bottom edge; a random lightning bolt (jagged, branching,
        // glowing) with a sky flash every 8-25 s.

        constexpr int kDrops = 80;
        constexpr int kSplashes = 24;
        struct Drop {
            float x, y, v, len, b;
        };
        struct Splash {
            float x, y, b;
            uint32_t t0;
            bool on;
        };
        struct RainMem {
            Drop drops[kDrops];
            Splash splash[kSplashes];
        };
        Drop (&g_drops)[kDrops] = pool<RainMem>().drops;
        Splash (&g_splash)[kSplashes] = pool<RainMem>().splash;
        float g_wind = 0.12f;
        uint32_t g_flash_t0 = 0, g_flash_next = 0;
        bool g_flash_on = false;
        constexpr uint32_t kSplashMs = 420;

        // Lightning bolt: path 0 = main stroke from the top edge, 1..2 = branches
        constexpr int kBoltPaths = 3, kBoltPts = 14;
        float g_bolt_x[kBoltPaths][kBoltPts], g_bolt_y[kBoltPaths][kBoltPts];
        uint8_t g_bolt_n[kBoltPaths];

        void bolt_make()
        {
            const float x0 = frand(55.0f, 185.0f);
            const float y0 = rgfx::kCy - circ_half(x0) - 2.0f;
            const float y1 = frand(150.0f, 215.0f);
            constexpr int n = kBoltPts;
            const float dy = (y1 - y0) / (n - 1);
            const float drift = frand(-2.5f, 2.5f);
            float x = x0;
            for (int i = 0; i < n; ++i) {
                g_bolt_x[0][i] = x;
                g_bolt_y[0][i] = y0 + i * dy + (i ? frand(-dy * 0.3f, dy * 0.3f) : 0.0f);
                x += drift + frand(-10.0f, 10.0f);
            }
            g_bolt_n[0] = n;
            for (int b = 1; b < kBoltPaths; ++b) {
                g_bolt_n[b] = 0;
                if (b == 2 && irand(2)) continue; // sometimes only one branch
                const int at = 2 + irand(n / 2);
                const float side = irand(2) ? 1.0f : -1.0f;
                const int m = 4 + irand(4);
                float bx = g_bolt_x[0][at], by = g_bolt_y[0][at];
                for (int i = 0; i < m; ++i) {
                    g_bolt_x[b][i] = bx;
                    g_bolt_y[b][i] = by;
                    bx += side * frand(3.0f, 11.0f);
                    by += dy * frand(0.4f, 0.9f);
                }
                g_bolt_n[b] = static_cast<uint8_t>(m);
            }
        }

        void drop_reset(Drop& d, bool top)
        {
            d.x = frand(4.0f, 236.0f);
            const float h = circ_half(d.x);
            const float l = frand(0.0f, 1.0f);
            d.v = 4.0f + 6.0f * l;
            d.len = 8.0f + 16.0f * l;
            d.b = 0.3f + 0.7f * l;
            d.y = top ? rgfx::kCy - h - frand(0.0f, 70.0f) : frand(rgfx::kCy - h, rgfx::kCy + h);
        }

        void rain_reset(uint32_t now)
        {
            for (int i = 0; i < kDrops; ++i) drop_reset(g_drops[i], false);
            for (int i = 0; i < kSplashes; ++i) g_splash[i].on = false;
            g_flash_on = false;
            g_flash_next = now + 4000 + irand(8000);
        }

        float flash_level(uint32_t now)
        {
            if (!g_flash_on) return 0.0f;
            const uint32_t t = now - g_flash_t0;
            if (t < 60) return 1.0f;
            if (t < 130) return 0.15f;
            if (t < 200) return 0.75f;
            if (t < 520) return 0.75f * (1.0f - (t - 200) / 320.0f);
            return 0.0f;
        }

        void rain_step(uint32_t now)
        {
            g_wind = 0.10f + 0.09f * sinf(now * 0.00007f);
            for (int i = 0; i < kDrops; ++i) {
                Drop& d = g_drops[i];
                d.y += d.v * g_f;
                d.x += d.v * g_f * g_wind;
                if (d.x > 238.0f) {
                    drop_reset(d, true);
                    continue;
                }
                const float bottom = rgfx::kCy + circ_half(d.x, 116.0f);
                if (d.y >= bottom) {
                    if (d.b > 0.45f) { // nearer drops splash
                        for (int k = 0; k < kSplashes; ++k) {
                            Splash& s = g_splash[k];
                            if (s.on) continue;
                            s.on = true;
                            s.x = d.x;
                            s.y = bottom;
                            s.b = d.b;
                            s.t0 = now;
                            break;
                        }
                    }
                    drop_reset(d, true);
                }
            }
            for (int k = 0; k < kSplashes; ++k) {
                if (g_splash[k].on && now - g_splash[k].t0 >= kSplashMs) g_splash[k].on = false;
            }
            if (g_flash_on && now - g_flash_t0 > 600) g_flash_on = false;
            if (!g_flash_on && static_cast<int32_t>(now - g_flash_next) >= 0) {
                g_flash_on = true;
                g_flash_t0 = now;
                g_flash_next = now + 8000 + irand(17000);
                bolt_make();
            }
        }

        void rain_render(uint32_t now)
        {
            const float fl = flash_level(now);
            if (fl > 0.01f) {
                const uint16_t sky = rgfx::scale(rgb(70, 90, 150), fl * 0.55f);
                for (int y = rgfx::band_y0(); y < rgfx::band_y1(); ++y) {
                    const float h = rgfx::chord_half(y + 0.5f, kRad);
                    if (h <= 0.0f) continue;
                    const int x0 = static_cast<int>(rgfx::kCx - h + 0.5f);
                    rgfx::fill_rect(x0, y, static_cast<int>(2.0f * h), 1, sky);
                }
            }
            if (fl > 0.01f) {
                // the bolt: wide dim glow under a bright core, branches thinner
                const uint16_t glow = rgfx::scale(rgb(140, 160, 255), fl * 0.4f);
                const uint16_t core = rgfx::scale(rgb(235, 240, 255), fl);
                for (int b = 0; b < kBoltPaths; ++b) {
                    for (int i = 0; i + 1 < g_bolt_n[b]; ++i) {
                        float x0 = g_bolt_x[b][i], y0 = g_bolt_y[b][i], x1 = g_bolt_x[b][i + 1], y1 = g_bolt_y[b][i + 1];
                        if (!rgfx::band_hits(static_cast<int>(fminf(y0, y1)) - 5, static_cast<int>(fmaxf(y0, y1)) + 5)) continue;
                        if (!clip_seg(x0, y0, x1, y1, kRad)) continue;
                        aline(x0, y0, x1, y1, b ? 2.0f : 3.2f, glow);
                        aline(x0, y0, x1, y1, b ? 0.55f : 0.95f, core);
                    }
                }
            }
            const uint16_t col = rgb(125, 175, 255);
            for (int i = 0; i < kDrops; ++i) {
                const Drop& d = g_drops[i];
                float x1 = d.x, y1 = d.y;
                float x0 = d.x - g_wind * d.len, y0 = d.y - d.len;
                if (!rgfx::band_hits(static_cast<int>(y0) - 2, static_cast<int>(y1) + 2)) continue;
                if (!clip_seg(x0, y0, x1, y1, kRad)) continue;
                aline(x0, y0, x1, y1, 0.35f + 0.45f * d.b, rgfx::scale(col, d.b));
            }
            const uint16_t sc = rgb(170, 205, 255);
            for (int k = 0; k < kSplashes; ++k) {
                const Splash& s = g_splash[k];
                if (!s.on) continue;
                if (!rgfx::band_hits(static_cast<int>(s.y) - 10, static_cast<int>(s.y) + 6)) continue;
                const float a = clamp01((now - s.t0) / static_cast<float>(kSplashMs));
                const uint16_t c = rgfx::scale(sc, (1.0f - a) * s.b);
                // Ripple: a flat ellipse growing outward
                const float rx = 2.0f + a * 11.0f, ry = rx * 0.3f;
                for (int j = 0; j < 20; ++j) {
                    const float ang = j * (2.0f * kPi / 20.0f);
                    cpix(static_cast<int>(s.x + rx * cosf(ang)), static_cast<int>(s.y + ry * sinf(ang)), c);
                }
                // Droplets thrown up and out
                const float up = sinf(a * kPi) * 8.0f;
                cpix(static_cast<int>(s.x - a * 9.0f), static_cast<int>(s.y - up), c);
                cpix(static_cast<int>(s.x + a * 9.0f), static_cast<int>(s.y - up), c);
                cpix(static_cast<int>(s.x + a * 3.0f), static_cast<int>(s.y - up * 1.4f), c);
            }
        }

        // ------------------------------------------------------------------ life
        // Conway's Life on a 60x60 grid with a 4 px pitch, masked to the circle (no wrap-around).
        // Cells are anti-aliased dots that grow when born and shrink when they die (eased over
        // about one generation), so the colony moves smoothly. Newborn cells glow white-cyan,
        // aging ones shift through cyan, green and violet (tinted by the distance from the
        // center); dying cells cool down to dark blue embers. Empty places show a faint dot
        // grid like a petri dish. Reseeds when the colony stalls or dies out.

        constexpr int kLifeN = 60, kLifePitch = 4;
        struct LifeMem {
            uint8_t cells[kLifeN * kLifeN]; // 0 = dead, 1.. = alive, age = v - 1
            uint8_t fade[kLifeN * kLifeN];  // drawn size 0..255, eased toward alive / dead
            uint8_t row_a[kLifeN], row_b[kLifeN];
            uint8_t lo[kLifeN];             // first column inside the circle per row (>= kLifeN/2: none)
        };
        LifeMem& g_lm = pool<LifeMem>();
        uint16_t g_life_pop = 0, g_life_same = 0;
        uint32_t g_life_gen_ms = 0, g_life_fade_ms = 0;
        constexpr uint32_t kLifeGenMs = 150;
        constexpr float kLifeFadeMs = 170.0f;

        inline bool life_inside(int gx, int gy) { return gx >= g_lm.lo[gy] && gx < kLifeN - g_lm.lo[gy]; }

        void life_seed()
        {
            for (int gy = 0; gy < kLifeN; ++gy) {
                for (int gx = 0; gx < kLifeN; ++gx) {
                    uint8_t& v = g_lm.cells[gy * kLifeN + gx];
                    v = life_inside(gx, gy) && irand(100) < 28 ? 1 : 0; // the old colony shrinks away
                }
            }
            g_life_same = 0;
            g_life_pop = 0;
        }

        void life_reset(uint32_t now)
        {
            for (int gy = 0; gy < kLifeN; ++gy) {
                const float dy = gy * kLifePitch + 2.0f - rgfx::kCy;
                const float h2 = 112.0f * 112.0f - dy * dy;
                int lo = kLifeN / 2;
                if (h2 > 0.0f) {
                    const float h = sqrtf(h2);
                    lo = static_cast<int>(ceilf((rgfx::kCx - h - 2.0f) / kLifePitch));
                    if (lo < 0) lo = 0;
                }
                g_lm.lo[gy] = static_cast<uint8_t>(lo);
            }
            memset(g_lm.cells, 0, sizeof(g_lm.cells));
            memset(g_lm.fade, 0, sizeof(g_lm.fade));
            life_seed();
            g_life_gen_ms = now;
            g_life_fade_ms = now;
        }

        void life_generation()
        {
            // in place: the unmodified rows above / at the current row are kept in two row buffers
            uint8_t* above = g_lm.row_a;
            uint8_t* here = g_lm.row_b;
            memset(above, 0, kLifeN);
            uint16_t pop = 0;
            for (int gy = 0; gy < kLifeN; ++gy) {
                uint8_t* const row = g_lm.cells + gy * kLifeN;
                memcpy(here, row, kLifeN);
                const uint8_t* below = gy + 1 < kLifeN ? row + kLifeN : nullptr;
                for (int gx = 0; gx < kLifeN; ++gx) {
                    int n = 0;
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int x = gx + dx;
                        if (x < 0 || x >= kLifeN) continue;
                        n += above[x] != 0;
                        if (dx) n += here[x] != 0;
                        if (below) n += below[x] != 0;
                    }
                    const uint8_t v = here[gx];
                    const bool next = life_inside(gx, gy) && (v ? (n == 2 || n == 3) : n == 3);
                    row[gx] = next ? (v ? (v < 255 ? v + 1 : 255) : 1) : 0;
                    pop += next;
                }
                uint8_t* t = above;
                above = here;
                here = t;
            }
            const int diff = pop > g_life_pop ? pop - g_life_pop : g_life_pop - pop;
            g_life_same = diff <= 3 ? g_life_same + 1 : 0;
            g_life_pop = pop;
            if (pop < 60 || g_life_same > 70) life_seed();
        }

        void life_step(uint32_t now)
        {
            if (now - g_life_gen_ms > 1000) g_life_gen_ms = now - kLifeGenMs; // after a pause
            if (now - g_life_gen_ms >= kLifeGenMs) {
                g_life_gen_ms += kLifeGenMs;
                life_generation();
            }
            // dots grow / shrink toward their state
            uint32_t dt = now - g_life_fade_ms;
            g_life_fade_ms = now;
            if (dt > 100) dt = 100;
            const int d = static_cast<int>(dt * 255.0f / kLifeFadeMs + 0.5f);
            for (int i = 0; i < kLifeN * kLifeN; ++i) {
                const int f = g_lm.fade[i];
                if (g_lm.cells[i]) g_lm.fade[i] = static_cast<uint8_t>(f + d > 255 ? 255 : f + d);
                else if (f) g_lm.fade[i] = static_cast<uint8_t>(f - d < 0 ? 0 : f - d);
            }
        }

        uint16_t life_color(uint8_t v, int gx, int gy)
        {
            if (!v) return rgb(45, 70, 200); // dying: cools to a blue ember while it shrinks
            const int age = v - 1;
            const float ddx = gx - kLifeN * 0.5f, ddy = gy - kLifeN * 0.5f;
            const float tint = sqrtf(ddx * ddx + ddy * ddy) * 0.9f; // 0..27 deg toward the rim
            if (age == 0) return rgb(225, 255, 255);
            const float a = age > 50 ? 50.0f : static_cast<float>(age);
            const float sat = age < 4 ? 0.25f + age * 0.15f : 0.8f;
            return hsv(175.0f + tint + a * 2.2f, sat, 1.0f - a * 0.005f);
        }

        void life_render()
        {
            const int gy0 = max(0, (rgfx::band_y0() - 6) / kLifePitch);
            const int gy1 = min(kLifeN - 1, (rgfx::band_y1() + 5) / kLifePitch);
            const uint16_t grid = rgb(16, 22, 38);
            // pass 1: petri-dish grid + glow of young cells
            for (int gy = gy0; gy <= gy1; ++gy) {
                const int lo = g_lm.lo[gy];
                const float cy = gy * kLifePitch + 2.0f;
                for (int gx = lo; gx < kLifeN - lo; ++gx) {
                    const int i = gy * kLifeN + gx;
                    const float cx = gx * kLifePitch + 2.0f;
                    const uint8_t f = g_lm.fade[i];
                    if (!f) {
                        cpix(gx * kLifePitch + 2, gy * kLifePitch + 2, grid);
                        continue;
                    }
                    const uint8_t v = g_lm.cells[i];
                    if (v && v <= 5) {
                        const float k = f * (1.0f / 255.0f) * (1.0f - (v - 1) * 0.2f);
                        rgfx::disc(cx, cy, 3.6f, rgfx::scale(life_color(v, gx, gy), 0.22f * k));
                    }
                }
            }
            // pass 2: the cells, size and brightness by the eased fade
            for (int gy = gy0; gy <= gy1; ++gy) {
                const int lo = g_lm.lo[gy];
                const float cy = gy * kLifePitch + 2.0f;
                for (int gx = lo; gx < kLifeN - lo; ++gx) {
                    const int i = gy * kLifeN + gx;
                    const uint8_t f = g_lm.fade[i];
                    if (!f) continue;
                    float t = f * (1.0f / 255.0f);
                    t = t * t * (3.0f - 2.0f * t);
                    const uint8_t v = g_lm.cells[i];
                    const float r = 0.6f + 1.45f * t;
                    const uint16_t c = rgfx::scale(life_color(v, gx, gy), v ? 0.35f + 0.65f * t : 0.75f * t);
                    rgfx::disc(gx * kLifePitch + 2.0f, cy, r, c);
                }
            }
        }

        // ------------------------------------------------------------------ lissajous
        // A rainbow Lissajous curve (3 : 2..3, ratio drifting, phase turning) mapped from the
        // square onto the disc so it fills the circle, slowly rotating, with a dim echo of where
        // it was a quarter second ago.

        constexpr int kLisN = 300;
        struct LisMem {
            float x[2][kLisN + 1], y[2][kLisN + 1];
            uint16_t c[2][kLisN + 1];
        };
        float (&g_lis_x)[2][kLisN + 1] = pool<LisMem>().x;
        float (&g_lis_y)[2][kLisN + 1] = pool<LisMem>().y;
        uint16_t (&g_lis_c)[2][kLisN + 1] = pool<LisMem>().c;

        void lis_compute(int idx, float ts, float bright)
        {
            const float a = 3.0f;
            const float b = 2.0f + 0.5f * (1.0f + sinf(ts * 0.07f));
            const float ph = ts * 0.6f;
            const float rot = ts * 0.12f;
            const float cr = cosf(rot), sr = sinf(rot);
            const float hue0 = ts * 25.0f;
            for (int i = 0; i <= kLisN; ++i) {
                const float t = i * (4.0f * kPi / kLisN);
                const float u = sinf(a * t + ph), v = sinf(b * t);
                const float X = u * sqrtf(1.0f - v * v * 0.5f), Y = v * sqrtf(1.0f - u * u * 0.5f); // square -> disc
                g_lis_x[idx][i] = rgfx::kCx + 108.0f * (X * cr - Y * sr);
                g_lis_y[idx][i] = rgfx::kCy + 108.0f * (X * sr + Y * cr);
                g_lis_c[idx][i] = hsv(hue0 + i * (360.0f / kLisN), 0.8f, bright);
            }
        }

        void lis_step(uint32_t now)
        {
            const float ts = now * 0.001f;
            lis_compute(0, ts - 0.25f, 0.28f);
            lis_compute(1, ts, 1.0f);
        }

        void lis_render()
        {
            const int y0 = rgfx::band_y0() - 3, y1 = rgfx::band_y1() + 3;
            for (int idx = 0; idx < 2; ++idx) {
                const float r = idx ? 1.1f : 0.7f;
                for (int i = 0; i < kLisN; ++i) {
                    const float ya = g_lis_y[idx][i], yb = g_lis_y[idx][i + 1];
                    if (fmaxf(ya, yb) < y0 || fminf(ya, yb) >= y1) continue;
                    aline(g_lis_x[idx][i], ya, g_lis_x[idx][i + 1], yb, r, g_lis_c[idx][i]);
                }
            }
        }

        // ------------------------------------------------------------------ text
        // The user's text in a big font bouncing off the round edge, color cycling, with a
        // fading motion trail.

        constexpr int kTrail = 6;
        struct TextState {
            float x, y, vx, vy; // box center, velocity (px per frame)
            float hue;
            float tx[kTrail], ty[kTrail];
            uint8_t head, count, frame;
            char cached[48];
            const uint8_t* font;
            int w, asc, desc;
        };
        TextState g_tx;
        constexpr float kTextSpeed = 1.4f;

        const char* text_or_default(const char* text) { return text && *text ? text : "MK2"; }

        void text_update_font(const char* s)
        {
            strncpy(g_tx.cached, s, sizeof(g_tx.cached) - 1);
            g_tx.cached[sizeof(g_tx.cached) - 1] = 0;
            g_tx.font = u8g2_font_inr24_t_cyrillic;
            g_tx.w = rgfx::text_width(g_tx.font, s);
            g_tx.asc = 26;
            g_tx.desc = 7;
            if (g_tx.w > 190) {
                g_tx.font = u8g2_font_10x20_t_cyrillic;
                g_tx.w = rgfx::text_width(g_tx.font, s);
                g_tx.asc = 15;
                g_tx.desc = 4;
            }
        }

        void text_reset(const char* text)
        {
            text_update_font(text_or_default(text));
            g_tx.x = rgfx::kCx;
            g_tx.y = rgfx::kCy;
            const float a = frand(0.0f, 2.0f * kPi);
            g_tx.vx = kTextSpeed * cosf(a);
            g_tx.vy = kTextSpeed * sinf(a);
            g_tx.hue = frand(0.0f, 360.0f);
            g_tx.head = 0;
            g_tx.count = 0;
            g_tx.frame = 0;
        }

        void text_step(const char* text)
        {
            const char* s = text_or_default(text);
            if (strncmp(s, g_tx.cached, sizeof(g_tx.cached) - 1) != 0) text_update_font(s);
            if (++g_tx.frame >= 2) { // trail sample every 2 frames
                g_tx.frame = 0;
                g_tx.tx[g_tx.head] = g_tx.x;
                g_tx.ty[g_tx.head] = g_tx.y;
                g_tx.head = static_cast<uint8_t>((g_tx.head + 1) % kTrail);
                if (g_tx.count < kTrail) ++g_tx.count;
            }
            g_tx.x += g_tx.vx * g_f;
            g_tx.y += g_tx.vy * g_f;
            g_tx.hue = fmodf(g_tx.hue + 0.7f * g_f, 360.0f);
            // Bounce the text box off the circle: reflect at the corner that sticks out the most
            const float hw = g_tx.w * 0.5f, hh = (g_tx.asc + g_tx.desc) * 0.5f;
            const float lim = 114.0f;
            for (int iter = 0; iter < 2; ++iter) {
                float best = 0.0f, nx = 0.0f, ny = 0.0f;
                for (int k = 0; k < 4; ++k) {
                    const float cx = g_tx.x + ((k & 1) ? hw : -hw) - rgfx::kCx;
                    const float cy = g_tx.y + ((k & 2) ? hh : -hh) - rgfx::kCy;
                    const float d = sqrtf(cx * cx + cy * cy);
                    if (d > best) {
                        best = d;
                        nx = cx / (d + 1e-6f);
                        ny = cy / (d + 1e-6f);
                    }
                }
                if (best <= lim) break;
                const float dot = g_tx.vx * nx + g_tx.vy * ny;
                if (dot > 0.0f) {
                    g_tx.vx -= 2.0f * dot * nx;
                    g_tx.vy -= 2.0f * dot * ny;
                    // a small random turn so the path never settles into a loop
                    const float a = atan2f(g_tx.vy, g_tx.vx) + frand(-0.2f, 0.2f);
                    g_tx.vx = kTextSpeed * cosf(a);
                    g_tx.vy = kTextSpeed * sinf(a);
                }
                const float push = fminf(best - lim, 6.0f);
                g_tx.x -= push * nx;
                g_tx.y -= push * ny;
            }
            // A box that can't fit (shouldn't happen) is kept centered
            if (hw > lim) g_tx.x = rgfx::kCx;
        }

        void text_render(const char* text)
        {
            const char* s = text_or_default(text);
            const int h = g_tx.asc + 2;
            const float base_off = (g_tx.asc - g_tx.desc) * 0.5f;
            // Trail: oldest (dimmest) first
            for (int i = 0; i < g_tx.count; ++i) {
                const int age = g_tx.count - i; // count .. 1
                const int idx = (g_tx.head + kTrail - age) % kTrail;
                const float k = 1.0f - age / static_cast<float>(kTrail + 1);
                const uint16_t c = hsv(g_tx.hue - age * 14.0f, 0.85f, 0.45f * k * k);
                rgfx::text(g_tx.font, s, static_cast<int>(g_tx.tx[idx] - g_tx.w * 0.5f),
                           static_cast<int>(g_tx.ty[idx] + base_off), c, h);
            }
            rgfx::text(g_tx.font, s, static_cast<int>(g_tx.x - g_tx.w * 0.5f), static_cast<int>(g_tx.y + base_off),
                       hsv(g_tx.hue, 0.5f, 1.0f), h);
        }

        // ------------------------------------------------------------------ matrix
        // Falling streams of mirrored katakana / digits / letters (U8g2 b10 Japanese font),
        // 24 columns of 10x12 px cells clipped to the circle, scrolling pixel by pixel; the head
        // is bold and near-white, the trail fades from bright to dark green. Characters keep
        // changing. Glyphs are decoded once into 1-bit masks so they can be mirrored and colored.

        constexpr int kMxCols = 24, kMxMaxTail = 22;
        constexpr int kMxCellW = 10, kMxCellH = 12;
        constexpr int kMxKana = 0x30F3 - 0x30A2 + 1; // ア..ン
        constexpr char kMxSigns[] = "<>*:=+-\"|";
        constexpr int kMxSignCount = sizeof(kMxSigns) - 1;
        constexpr int kMxGlyphs = kMxKana + 10 + 26 + kMxSignCount;
        struct MatrixMem {
            uint16_t glyph[kMxGlyphs][kMxCellH];
            uint8_t chr[kMxCols][kMxMaxTail]; // [0] = head
            float head[kMxCols];               // y of the head cell's bottom edge
            float speed[kMxCols];
            uint8_t tail[kMxCols];
            uint8_t bright[kMxCols]; // 0..32 per-stream depth
        };
        uint16_t (&g_mx_glyph)[kMxGlyphs][kMxCellH] = pool<MatrixMem>().glyph;
        uint8_t (&g_mx_char)[kMxCols][kMxMaxTail] = pool<MatrixMem>().chr;
        float (&g_mx_head)[kMxCols] = pool<MatrixMem>().head;
        float (&g_mx_speed)[kMxCols] = pool<MatrixMem>().speed;
        uint8_t (&g_mx_tail)[kMxCols] = pool<MatrixMem>().tail;
        uint8_t (&g_mx_bright)[kMxCols] = pool<MatrixMem>().bright;

        // Arduino_GFX target that records the glyph's pixels into a 16x16 bit mask
        class GlyphCapture : public Arduino_GFX {
        public:
            GlyphCapture() : Arduino_GFX(16, 16) {}
            bool begin(int32_t) override { return true; }
            void writePixelPreclipped(int16_t x, int16_t y, uint16_t) override { set(x, y); }
            void writeFastHLine(int16_t x, int16_t y, int16_t w, uint16_t) override
            {
                for (int i = 0; i < w; ++i) set(x + i, y);
            }
            void writeFastVLine(int16_t x, int16_t y, int16_t h, uint16_t) override
            {
                for (int i = 0; i < h; ++i) set(x, y + i);
            }
            void writeFillRectPreclipped(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t) override
            {
                for (int j = 0; j < h; ++j) {
                    for (int i = 0; i < w; ++i) set(x + i, y + j);
                }
            }
            uint16_t rows[16];

        private:
            void set(int x, int y)
            {
                if (x >= 0 && x < 16 && y >= 0 && y < 16) rows[y] = static_cast<uint16_t>(rows[y] | (1u << x));
            }
        };

        uint32_t mx_codepoint(int i)
        {
            if (i < kMxKana) return 0x30A2 + i;
            i -= kMxKana;
            if (i < 10) return '0' + i;
            i -= 10;
            if (i < 26) return 'A' + i;
            i -= 26;
            return static_cast<uint8_t>(kMxSigns[i]);
        }

        // Decoded on every matrix start (~127 glyphs): the cache shares the pool with other themes
        void mx_capture_glyphs()
        {
            static GlyphCapture cap;
            cap.setFont(u8g2_font_b10_t_japanese1);
            cap.setUTF8Print(true);
            cap.setTextWrap(false);
            cap.setTextColor(0xFFFF);
            for (int g = 0; g < kMxGlyphs; ++g) {
                const uint32_t cp = mx_codepoint(g);
                char s[4] = {0, 0, 0, 0};
                if (cp < 0x80) {
                    s[0] = static_cast<char>(cp);
                }
                else { // 3-byte UTF-8 (all katakana are in 0x0800..0xFFFF)
                    s[0] = static_cast<char>(0xE0 | (cp >> 12));
                    s[1] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                    s[2] = static_cast<char>(0x80 | (cp & 0x3F));
                }
                memset(cap.rows, 0, sizeof(cap.rows));
                cap.setCursor(0, 10); // baseline: glyphs span rows 2..11
                cap.print(s);
                for (int r = 0; r < kMxCellH; ++r) g_mx_glyph[g][r] = static_cast<uint16_t>(cap.rows[r] & 0x3FF);
            }
        }

        uint8_t mx_random_char()
        {
            const int r = irand(100);
            if (r < 10) return static_cast<uint8_t>(kMxKana + irand(10));
            if (r < 25) return static_cast<uint8_t>(kMxKana + 10 + irand(26));
            if (r < 30) return static_cast<uint8_t>(kMxKana + 36 + irand(kMxSignCount));
            return static_cast<uint8_t>(irand(kMxKana));
        }

        void mx_column_reset(int c, bool anywhere)
        {
            const float xc = c * kMxCellW + kMxCellW * 0.5f;
            const float top = rgfx::kCy - circ_half(xc);
            g_mx_tail[c] = static_cast<uint8_t>(7 + irand(kMxMaxTail - 7 + 1));
            g_mx_head[c] = anywhere ? frand(top, 240.0f + g_mx_tail[c] * kMxCellH * 0.5f) : top - frand(0.0f, 90.0f);
            g_mx_speed[c] = frand(1.2f, 3.2f);
            g_mx_bright[c] = static_cast<uint8_t>(18 + irand(15));
            for (int k = 0; k < kMxMaxTail; ++k) g_mx_char[c][k] = mx_random_char();
        }

        void mx_reset()
        {
            mx_capture_glyphs();
            for (int c = 0; c < kMxCols; ++c) mx_column_reset(c, true);
        }

        void mx_step()
        {
            const uint32_t change = static_cast<uint32_t>(30.0f * g_f); // per mille per cell
            for (int c = 0; c < kMxCols; ++c) {
                g_mx_head[c] += g_mx_speed[c] * g_f;
                const float bottom = rgfx::kCy + circ_half(c * kMxCellW + kMxCellW * 0.5f);
                if (g_mx_head[c] - g_mx_tail[c] * kMxCellH > bottom) {
                    mx_column_reset(c, false);
                    continue;
                }
                for (int k = 0; k < g_mx_tail[c]; ++k) {
                    if (rnd() % 1000 < change) g_mx_char[c][k] = mx_random_char();
                }
            }
        }

        void mx_render()
        {
            const int by0 = rgfx::band_y0(), by1 = rgfx::band_y1();
            const uint16_t head_col = rgb(225, 255, 230);
            const uint16_t near_col = rgb(140, 255, 160);
            const uint16_t bright = rgb(40, 225, 85), dark = rgb(0, 34, 10);
            for (int c = 0; c < kMxCols; ++c) {
                const int x0 = c * kMxCellW;
                const int head = static_cast<int>(g_mx_head[c]);
                const int tail = g_mx_tail[c];
                for (int k = 0; k < tail; ++k) {
                    const int top = head - (k + 1) * kMxCellH;
                    if (top >= by1 || top + kMxCellH <= by0) continue;
                    uint16_t col;
                    if (k == 0) col = head_col;
                    else if (k == 1) col = near_col;
                    else {
                        const float t = 1.0f - static_cast<float>(k) / tail;
                        col = rgfx::mix(dark, bright, t * (0.35f + 0.65f * t));
                    }
                    if (k > 0) col = rgfx::blend(rgfx::kBlack, col, g_mx_bright[c]);
                    const uint16_t* g = g_mx_glyph[g_mx_char[c][k]];
                    const int r0 = max(0, by0 - top), r1 = min(kMxCellH, by1 - top);
                    for (int r = r0; r < r1; ++r) {
                        uint32_t bits = g[r];
                        if (k == 0) bits |= bits << 1; // head: bold
                        while (bits) {
                            const int b = __builtin_ctz(bits);
                            bits &= bits - 1;
                            cpix(x0 + kMxCellW - 1 - b, top + r, col); // mirrored like in the film
                        }
                    }
                }
            }
        }

        // ------------------------------------------------------------------ snow
        // A small fir in the middle (six drooping branch tiers with needle texture and lighting,
        // snow on the branch tips, twinkling light garland, a few baubles, five-pointed star), falling snow in depth layers piling up on
        // a snowbank that follows the circle's bottom, twinkling sky stars, and Santa's sleigh
        // with two reindeer (Rudolph in front) crossing the sky behind the tree every 15-45 s.

        constexpr int kFlakes = 110;
        constexpr int kSnowBase = 14; // flakes spawned mid-screen stay this far above the bottom
        constexpr int kGroundY = 221; // flat snowfield top (the tree trunk stands on it)
        constexpr int kSkyStars = 28;
        struct Flake {
            float x, y, v, ph, size;
        };
        struct SnowMem {
            Flake flakes[kFlakes];
            uint8_t h[rgfx::kW];
            uint8_t cb[rgfx::kW]; // circle bottom per column
            uint8_t sky[kSkyStars][2];
        };
        Flake (&g_flakes)[kFlakes] = pool<SnowMem>().flakes;
        uint8_t (&g_snow_h)[rgfx::kW] = pool<SnowMem>().h;
        uint8_t (&g_snow_cb)[rgfx::kW] = pool<SnowMem>().cb;
        uint8_t (&g_sky)[kSkyStars][2] = pool<SnowMem>().sky;
        uint16_t g_snow_frames = 0;
        bool g_santa_on = false;
        float g_santa_x = 0, g_santa_y = 0;
        int8_t g_santa_dir = 1;
        uint32_t g_santa_next_ms = 0;

        // Tree geometry (center x 120): a fir of 6 drooping branch tiers, top (0) to bottom (5).
        // Tier k spans tier_top(k)..tier_bottom(k) and is kTierW0 + k * kTierWStep wide at the
        // bottom; each tier starts under the one above, so the silhouette gets its notches.
        constexpr float kTreeCx = 120.0f;
        constexpr int kTiers = 6;
        constexpr float kTierBottom0 = 157.0f, kTierPitch = 11.0f; // bottom edge of tier 0, spacing
        constexpr float kTierH0 = 13.0f, kTierHStep = 2.2f;        // tier heights
        constexpr float kTierW0 = 9.0f, kTierWStep = 4.4f;         // half widths at the bottom
        constexpr float kStarY = 139.0f;
        constexpr int kTrunkTop = 208, kTrunkBottom = 226;
        // Cached tree body (tree_render): x 85..154, y 142..225
        constexpr int kTreeCacheX = 85, kTreeCacheY = 142, kTreeCacheW = 70, kTreeCacheH = kTrunkBottom - kTreeCacheY;
        inline float tier_bottom(int k) { return kTierBottom0 + k * kTierPitch; }
        inline float tier_h(int k) { return kTierH0 + k * kTierHStep; }
        inline float tier_top(int k) { return tier_bottom(k) - tier_h(k); }
        inline float tier_w(int k) { return kTierW0 + k * kTierWStep; }
        // Half width of tier k at row center yc (before the jagged branch tips)
        inline float tier_half(int k, float yc)
        {
            const float f = (yc - tier_top(k)) / tier_h(k);
            if (f <= 0.0f) return 0.0f;
            const float start = k == 0 ? 0.0f : 0.3f; // lower tiers come out from under the one above
            return tier_w(k) * (start + (1.0f - start) * powf(f > 1.0f ? 1.0f : f, 0.85f));
        }
        // Bottom edge of tier k: the outer branch tips droop a little
        inline float tier_edge(int k, float dx)
        {
            const float u = fabsf(dx) / tier_w(k);
            return tier_bottom(k) + 3.0f * u * u;
        }
        inline uint32_t tree_hash(int x, int y)
        {
            uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u;
            h = (h ^ (h >> 13)) * 1274126177u;
            return h ^ (h >> 16);
        }

        inline int snow_ground(int x) { return kGroundY - g_snow_h[x]; }

        void flake_reset(Flake& f, bool top)
        {
            f.x = frand(4.0f, 236.0f);
            const float h = circ_half(f.x, 118.0f);
            f.size = frand(0.0f, 1.0f);
            f.v = 0.4f + 0.9f * f.size;
            f.ph = frand(0.0f, 2.0f * kPi);
            f.y = top ? rgfx::kCy - h - frand(0.0f, 15.0f) : frand(rgfx::kCy - h, rgfx::kCy + h - kSnowBase);
        }

        void snow_reset(uint32_t now)
        {
            for (int x = 0; x < rgfx::kW; ++x) {
                g_snow_cb[x] = static_cast<uint8_t>(rgfx::kCy + circ_half(x + 0.5f, 118.0f));
                g_snow_h[x] = 0;
            }
            for (int i = 0; i < kFlakes; ++i) flake_reset(g_flakes[i], false);
            for (int i = 0; i < kSkyStars; ++i) {
                float x, y;
                do {
                    x = frand(10.0f, 230.0f);
                    y = frand(8.0f, 160.0f);
                } while ((x - 120.0f) * (x - 120.0f) + (y - 120.0f) * (y - 120.0f) > 110.0f * 110.0f ||
                         (x >= kTreeCacheX - 1 && x < kTreeCacheX + kTreeCacheW + 1 && y >= kTreeCacheY - 1));
                g_sky[i][0] = static_cast<uint8_t>(x);
                g_sky[i][1] = static_cast<uint8_t>(y);
            }
            g_snow_frames = 0;
            g_santa_on = false;
            g_santa_next_ms = now + 3000 + irand(9000);
        }

        void santa_build(uint32_t now);

        void snow_step(uint32_t now)
        {
            ++g_snow_frames;
            for (int i = 0; i < kFlakes; ++i) {
                Flake& f = g_flakes[i];
                f.y += f.v * g_f;
                f.ph += 0.05f * g_f;
                const int col = static_cast<int>(clampf(f.x + sinf(f.ph) * (1.5f + 3.0f * f.size), 2.0f, 237.0f));
                if (f.y >= snow_ground(col)) {
                    // Lands: the pile grows and spreads a little to the neighbors
                    if (g_snow_h[col] < 6) ++g_snow_h[col]; // a thin fresh layer, the ground stays flat
                    if (g_snow_h[col - 1] + 1 < g_snow_h[col]) ++g_snow_h[col - 1];
                    if (g_snow_h[col + 1] + 1 < g_snow_h[col]) ++g_snow_h[col + 1];
                    flake_reset(f, true);
                }
            }
            // When the bank gets high it melts back down slowly
            int total = 0;
            for (int x = 0; x < rgfx::kW; ++x) total += g_snow_h[x];
            if (total > rgfx::kW * 3 && (g_snow_frames & 15) == 0) {
                for (int x = 0; x < rgfx::kW; ++x) {
                    if (g_snow_h[x]) --g_snow_h[x];
                }
            }
            // Santa
            if (!g_santa_on) {
                if (static_cast<int32_t>(now - g_santa_next_ms) >= 0) {
                    g_santa_on = true;
                    g_santa_dir = (rnd() & 1) ? 1 : -1;
                    g_santa_y = frand(28.0f, 95.0f);
                    const float h = rgfx::chord_half(g_santa_y, 118.0f);
                    g_santa_x = g_santa_dir > 0 ? rgfx::kCx - h - 60.0f : rgfx::kCx + h + 60.0f;
                }
            }
            else {
                g_santa_x += g_santa_dir * 1.1f * g_f;
                const float h = rgfx::chord_half(g_santa_y, 118.0f);
                if ((g_santa_dir > 0 && g_santa_x > rgfx::kCx + h + 8.0f) || (g_santa_dir < 0 && g_santa_x < rgfx::kCx - h - 8.0f)) {
                    g_santa_on = false;
                    g_santa_next_ms = now + 15000 + irand(30000);
                }
            }
            if (g_santa_on) santa_build(now);
        }

        // Sleigh with Santa + 2 galloping reindeer (Rudolph in front), drawn with anti-aliased
        // capsules into a small sprite (local coordinates facing +x, 1 unit = 1 px, sprite y =
        // local y + kSantaOy). snow_step() rebuilds it once per frame (gallop phase), the band
        // render only blends it in, mirrored when flying to the left.
        constexpr int kSantaW = 58, kSantaH = 20, kSantaOy = 6;
        uint16_t g_santa_c[kSantaW * kSantaH];
        uint8_t g_santa_a[kSantaW * kSantaH]; // coverage 0..255

        inline void sp_plot(int x, int y, uint16_t c, float cov)
        {
            if (cov <= 0.0f || x < 0 || x >= kSantaW || y < 0 || y >= kSantaH) return;
            if (cov > 1.0f) cov = 1.0f;
            const int i = y * kSantaW + x;
            const uint32_t a = g_santa_a[i];
            g_santa_c[i] = a ? rgfx::blend(g_santa_c[i], c, static_cast<uint32_t>(cov * 32.0f + 0.5f)) : c;
            g_santa_a[i] = static_cast<uint8_t>(a + (255u - a) * cov + 0.5f);
        }

        // Capsule from (x0, y0) to (x1, y1), radius r0 -> r1
        void sp_cap(float x0, float y0, float x1, float y1, float r0, uint16_t c, float r1 = -1.0f)
        {
            if (r1 < 0.0f) r1 = r0;
            y0 += kSantaOy;
            y1 += kSantaOy;
            const float rm = max(r0, r1);
            const float vx = x1 - x0, vy = y1 - y0, l2 = vx * vx + vy * vy + 1e-6f;
            const int ys = static_cast<int>(floorf(min(y0, y1) - rm - 1.0f)), ye = static_cast<int>(ceilf(max(y0, y1) + rm + 1.0f));
            const int xs = static_cast<int>(floorf(min(x0, x1) - rm - 1.0f)), xe = static_cast<int>(ceilf(max(x0, x1) + rm + 1.0f));
            for (int y = ys; y < ye; ++y) {
                for (int x = xs; x < xe; ++x) {
                    const float qx = x + 0.5f - x0, qy = y + 0.5f - y0;
                    const float t = clampf((qx * vx + qy * vy) / l2, 0.0f, 1.0f);
                    const float ex = qx - t * vx, ey = qy - t * vy;
                    const float cov = r0 + (r1 - r0) * t - sqrtf(ex * ex + ey * ey) + 0.5f;
                    if (cov > 0.0f) sp_plot(x, y, c, cov);
                }
            }
        }
        inline void sp_disc(float x, float y, float r, uint16_t c) { sp_cap(x, y, x, y, r, c); }

        const uint16_t kSantaRed = rgb(190, 25, 30), kSantaRedD = rgb(120, 12, 18), kSantaRedL = rgb(235, 70, 65);
        const uint16_t kSantaGold = rgb(230, 180, 60), kSantaGoldD = rgb(160, 115, 35), kSantaWhite = rgb(240, 240, 240);
        const uint16_t kDeer = rgb(140, 90, 50), kDeerD = rgb(85, 52, 28), kDeerBelly = rgb(205, 168, 120);
        const uint16_t kAntler = rgb(215, 190, 140), kRein = rgb(200, 160, 90);

        // Two-segment leg from the hip, swung by `a` (radians, 0 = straight down) and bent at the knee
        void deer_leg(float hx, float hy, float a, float bend, uint16_t c)
        {
            const float kx = hx + 3.0f * sinf(a), ky = hy + 3.0f * cosf(a);
            const float fx = kx + 3.2f * sinf(a + bend), fy = ky + 3.2f * cosf(a + bend);
            sp_cap(hx, hy, kx, ky, 1.0f, c, 0.65f);
            sp_cap(kx, ky, fx, fy, 0.6f, c, 0.45f);
            sp_disc(fx, fy, 0.55f, kDeerD); // hoof
        }

        void reindeer(float bx, float p, bool rudolph)
        {
            // Gallop: front and hind pair half a cycle apart, the far leg of each pair a bit
            // ahead; a leg swinging forward bends at the knee (front backward, hind forward)
            float la[4], lb[4], lh[4];
            for (int i = 0; i < 4; ++i) {
                const bool front = i < 2, near = i & 1;
                const float ph = 2.0f * kPi * (p + (front ? 0.0f : 0.5f) + (near ? 0.0f : 0.12f));
                const float lift = max(0.0f, cosf(ph));
                la[i] = 0.5585f * sinf(ph); // 32 deg
                lb[i] = front ? -1.2217f * lift : 0.96f * lift;
                lh[i] = front ? bx + 8.5f : bx + 2.0f;
            }
            for (int i = 0; i < 4; i += 2) deer_leg(lh[i], 6.2f, la[i], lb[i], kDeerD); // far legs
            sp_disc(bx + 0.2f, 3.9f, 0.9f, kSantaWhite);                                 // tail
            sp_cap(bx + 1.5f, 4.8f, bx + 8.0f, 4.6f, 2.3f, kDeer, 2.5f);                  // body
            sp_cap(bx + 3.0f, 6.3f, bx + 8.0f, 6.2f, 0.8f, kDeerBelly);                   // light belly
            sp_cap(bx + 8.8f, 3.6f, bx + 11.2f, 0.4f, 1.5f, kDeer, 1.1f);                 // neck
            sp_cap(bx + 11.2f, 0.2f, bx + 13.9f, 1.3f, 1.25f, kDeer, 0.75f);              // head, muzzle
            sp_disc(bx + 10.6f, -0.7f, 0.55f, kDeerD);                                    // ear
            sp_cap(bx + 11.0f, -0.6f, bx + 9.6f, -4.4f, 0.4f, kAntler, 0.3f);             // antler
            sp_cap(bx + 10.4f, -2.4f, bx + 11.9f, -3.9f, 0.35f, kAntler, 0.28f);
            sp_cap(bx + 10.0f, -3.4f, bx + 8.6f, -4.6f, 0.33f, kAntler, 0.25f);
            sp_plot(static_cast<int>(bx + 12.3f), kSantaOy - 1, rgb(20, 10, 5), 0.9f);  // eye
            sp_cap(bx + 7.6f, 2.6f, bx + 8.2f, 6.8f, 0.55f, kSantaRedD);                  // harness
            sp_disc(bx + 8.3f, 7.0f, 0.5f, kSantaGold);                                   // bell
            if (rudolph) sp_disc(bx + 14.1f, 1.4f, 0.75f, rgb(255, 40, 40));
            else sp_disc(bx + 14.1f, 1.4f, 0.5f, rgb(40, 25, 15));
            for (int i = 1; i < 4; i += 2) deer_leg(lh[i], 6.2f, la[i], lb[i], kDeer); // near legs
        }

        void santa_build(uint32_t now)
        {
            memset(g_santa_a, 0, sizeof(g_santa_a));
            const float p = (now % 600u) / 600.0f; // gallop cycle 0.6 s
            sp_cap(12.6f, 1.6f, 31.0f, 3.0f, 0.32f, kRein); // reins behind everything
            sp_cap(31.0f, 3.0f, 47.0f, 3.0f, 0.32f, kRein);
            sp_disc(4.2f, 1.2f, 2.6f, rgb(125, 82, 45));                // sack
            sp_cap(3.0f, -0.6f, 4.6f, -1.5f, 0.6f, kSantaGoldD);         // its tie
            sp_disc(8.6f, 2.8f, 2.9f, kSantaRed);                       // Santa: torso
            sp_cap(9.0f, 2.0f, 12.2f, 1.6f, 0.9f, kSantaRed);           // arm holding the reins
            sp_disc(12.6f, 1.6f, 0.75f, rgb(40, 30, 25));               // mitten
            sp_disc(9.8f, -1.0f, 1.55f, rgb(240, 190, 160));            // face
            sp_disc(10.3f, 0.5f, 1.6f, kSantaWhite);                    // beard
            sp_cap(9.2f, -2.4f, 6.6f, -4.6f, 1.2f, kSantaRed, 0.45f);   // hat
            sp_disc(6.4f, -4.7f, 0.8f, kSantaWhite);                    // pompom
            sp_cap(8.2f, -2.3f, 11.0f, -2.1f, 0.65f, kSantaWhite);      // brim
            sp_plot(10, kSantaOy - 1, rgb(40, 20, 20), 0.8f);           // eye
            sp_cap(1.8f, 1.2f, 1.8f, 7.0f, 1.6f, kSantaRed);            // sleigh: raised back
            sp_cap(3.0f, 6.0f, 14.5f, 6.0f, 2.4f, kSantaRed);           // body
            sp_cap(14.5f, 6.0f, 17.8f, 3.2f, 1.6f, kSantaRed, 1.1f);    // front curl
            sp_disc(18.0f, 2.9f, 1.0f, kSantaRedL);
            sp_cap(2.5f, 4.1f, 14.0f, 4.1f, 0.45f, kSantaGold);         // gold trim
            sp_cap(3.0f, 7.6f, 14.0f, 7.6f, 0.7f, kSantaRedD);          // shaded bottom
            sp_cap(5.0f, 8.2f, 5.4f, 10.6f, 0.45f, kSantaGoldD);        // struts
            sp_cap(12.5f, 8.2f, 12.1f, 10.6f, 0.45f, kSantaGoldD);
            sp_cap(0.6f, 10.8f, 17.0f, 10.8f, 0.55f, kSantaGold);       // runner
            sp_cap(17.0f, 10.8f, 19.6f, 8.9f, 0.55f, kSantaGold, 0.45f);
            sp_disc(19.8f, 8.6f, 0.6f, kSantaGold);
            reindeer(23.0f, p + 0.15f, false);
            reindeer(39.0f, p, true);
        }

        void santa_render(uint32_t now)
        {
            if (!g_santa_on) return;
            const float bob = sinf(now * 0.004f) * 1.2f;
            const int sx = static_cast<int>(g_santa_x), sy = static_cast<int>(g_santa_y + bob) - kSantaOy;
            if (!rgfx::band_hits(sy, sy + kSantaH)) return;
            const int y0 = max(sy, rgfx::band_y0()), y1 = min(sy + kSantaH, rgfx::band_y1());
            for (int y = y0; y < y1; ++y) {
                const int row = (y - sy) * kSantaW;
                for (int lx = 0; lx < kSantaW; ++lx) {
                    const uint32_t a = g_santa_a[row + lx];
                    if (!a) continue;
                    const int x = g_santa_dir > 0 ? sx + lx : sx - lx - 1;
                    const float dx = x + 0.5f - rgfx::kCx, dy = y + 0.5f - rgfx::kCy;
                    if (dx * dx + dy * dy > kRad * kRad) continue;
                    rgfx::plot(x, y, g_santa_c[row + lx], a * (1.0f / 255.0f));
                }
            }
        }

        // The tree body (trunk, tiers, snow, baubles) never changes: it is drawn once per band
        // over black into g_tree_cache and then copied. Only the lights and the star are drawn
        // per frame. No sky star lies inside this rectangle (snow_reset), so the cached pixels
        // are exactly what a full redraw would give.
        uint16_t g_tree_cache[kTreeCacheW * kTreeCacheH];
        uint8_t g_tree_cache_ok = 0; // bit n = band n cached

        void tree_static_render()
        {
            const int by0 = rgfx::band_y0(), by1 = rgfx::band_y1();
            const int cx = static_cast<int>(kTreeCx);
            // Trunk: bark with a lit left side (its foot is hidden by the snowbank)
            for (int y = max(kTrunkTop, by0); y < min(kTrunkBottom, by1); ++y) {
                for (int x = cx - 3; x <= cx + 3; ++x) {
                    const float k = 0.75f - 0.07f * (x - cx) + ((tree_hash(x, y >> 1) & 15) - 7) * 0.012f;
                    rgfx::pixel(x, y, rgfx::scale(rgb(120, 76, 40), k));
                }
            }
            // Branch tiers, bottom first so each one overlaps the tier below.
            // Per pixel: light from the upper left, shadow under the tier above, a darker
            // inside, and needle texture (diagonal streaks pointing down and out + noise).
            const uint16_t deep = rgb(4, 30, 16), fir = rgb(22, 96, 50), tip = rgb(70, 150, 80);
            for (int k = kTiers - 1; k >= 0; --k) {
                const int y0 = max(by0, static_cast<int>(tier_top(k)));
                const int y1 = min(by1, static_cast<int>(tier_bottom(k) + 4.0f));
                for (int y = y0; y < y1; ++y) {
                    const float yc = y + 0.5f;
                    const float t = (yc - tier_top(k)) / tier_h(k);
                    float half = tier_half(k, yc);
                    // jagged edge: a branch tip every 3.5 px, pointing down and out
                    const float saw = (yc - tier_top(k)) / 3.5f;
                    half *= 0.9f + 0.1f * (saw - floorf(saw));
                    if (half <= 0.2f) continue;
                    const int xs = static_cast<int>(floorf(kTreeCx - half - 1.0f)), xe = static_cast<int>(ceilf(kTreeCx + half + 1.0f));
                    for (int x = xs; x <= xe; ++x) {
                        const float dx = x + 0.5f - kTreeCx;
                        const float side = clampf(half - fabsf(dx) + 0.5f, 0.0f, 1.0f);
                        const float bottom = clampf(tier_edge(k, dx) - yc + 0.5f, 0.0f, 1.0f);
                        const float cov = side * bottom;
                        if (cov <= 0.0f) continue;
                        const float u = fabsf(dx) / (half + 0.5f); // 0 center .. 1 edge
                        float light = 0.55f + 0.35f * (-dx / (half + 2.0f)) + 0.25f * u - 0.25f * t * (1.0f - u);
                        if (k > 0) { // shadow right under the tier above
                            const float below = yc - tier_edge(k - 1, dx);
                            if (below < 4.0f) light -= 0.35f * (1.0f - clampf(below / 4.0f, 0.0f, 1.0f));
                        }
                        const float streak = sinf((fabsf(dx) * 1.3f - yc * 1.9f));
                        light += 0.10f * streak + ((tree_hash(x, y) & 31) - 15) * 0.008f;
                        light = clampf(light, 0.0f, 1.2f);
                        const uint16_t c = light < 0.6f ? rgfx::mix(deep, fir, light / 0.6f) : rgfx::mix(fir, tip, (light - 0.6f) / 0.6f);
                        rgfx::plot(x, y, c, cov);
                    }
                }
                // Snow lying on the outer branches of this tier
                const float sy = tier_bottom(k) - 2.0f;
                if (rgfx::band_hits(static_cast<int>(sy) - 4, static_cast<int>(sy) + 4)) {
                    const uint16_t snow = rgb(226, 234, 250), snow_dim = rgb(170, 186, 214);
                    const float w = tier_w(k);
                    const float spots[3] = {0.88f, 0.62f, 0.36f};
                    for (int j = 0; j < 3; ++j) {
                        if (k < 2 && j == 2) continue;
                        const float d = w * spots[j];
                        const float r = 1.3f + ((k * 7 + j * 3) % 4) * 0.25f;
                        const float yy = sy + 3.0f * (d / w) * (d / w) - 1.0f;
                        rgfx::disc(kTreeCx - d, yy, r, snow);
                        rgfx::disc(kTreeCx + d, yy, r, snow_dim); // shaded side
                    }
                }
            }
            // A few baubles with a highlight
            static const int16_t kBalls[][2] = {{-5, 163}, {6, 172}, {-12, 184}, {10, 186}, {-3, 194}, {-18, 205}, {15, 203}, {3, 209}};
            static const uint16_t kBallCol[4] = {rgb(205, 30, 40), rgb(225, 170, 40), rgb(40, 90, 200), rgb(190, 195, 210)};
            for (unsigned i = 0; i < sizeof(kBalls) / sizeof(kBalls[0]); ++i) {
                const float bx = kTreeCx + kBalls[i][0], by = kBalls[i][1];
                if (!rgfx::band_hits(static_cast<int>(by) - 3, static_cast<int>(by) + 4)) continue;
                const uint16_t c = kBallCol[i % 4];
                rgfx::disc(bx, by, 2.2f, rgfx::scale(c, 0.6f));
                rgfx::disc(bx - 0.4f, by - 0.4f, 1.5f, c);
                rgfx::plot(static_cast<int>(bx) - 1, static_cast<int>(by) - 1, rgb(255, 255, 255), 0.85f);
            }
        }

        // One garland light: a soft halo (r 2.3) and a bright core (r 0.95)
        inline void tree_light(float lx, float ly, uint16_t c, float tw)
        {
            const uint16_t halo = rgfx::scale(c, 0.22f * tw), core = rgfx::scale(c, 0.45f + 0.55f * tw);
            const int y0 = max(rgfx::band_y0(), static_cast<int>(floorf(ly - 3.0f)));
            const int y1 = min(rgfx::band_y1() - 1, static_cast<int>(ceilf(ly + 3.0f)));
            const int x0 = static_cast<int>(floorf(lx - 3.0f)), x1 = static_cast<int>(ceilf(lx + 3.0f));
            for (int y = y0; y <= y1; ++y) {
                const float dy = y + 0.5f - ly;
                for (int x = x0; x <= x1; ++x) {
                    const float ddx = x + 0.5f - lx;
                    const float d = sqrtf(ddx * ddx + dy * dy);
                    if (d >= 2.8f) continue;
                    rgfx::plot(x, y, halo, 2.8f - d);
                    if (d < 1.45f) rgfx::plot(x, y, core, 1.45f - d);
                }
            }
        }

        void tree_render(uint32_t now)
        {
            const int by0 = rgfx::band_y0(), by1 = rgfx::band_y1();
            if (by1 <= static_cast<int>(kStarY) - 12 || by0 > kTrunkBottom) return;
            const int cx = static_cast<int>(kTreeCx);
            const int band = by0 / rgfx::kBandH;
            const int ry0 = max(by0, kTreeCacheY), ry1 = min(by1, kTreeCacheY + kTreeCacheH);
            if (ry0 < ry1) {
                if (g_tree_cache_ok & (1u << band)) {
                    for (int y = ry0; y < ry1; ++y) {
                        const uint16_t* src = g_tree_cache + (y - kTreeCacheY) * kTreeCacheW;
                        uint16_t* dst = rgfx::band_buffer() + (y - by0) * rgfx::kW + kTreeCacheX;
                        for (int x = 0; x < kTreeCacheW; ++x) {
                            if (src[x]) dst[x] = src[x];
                        }
                    }
                }
                else {
                    tree_static_render();
                    if (rgfx::clip_radius() >= 200.0f) { // never cache a frame clipped by an iris
                        for (int y = ry0; y < ry1; ++y)
                            memcpy(g_tree_cache + (y - kTreeCacheY) * kTreeCacheW, rgfx::band_buffer() + (y - by0) * rgfx::kW + kTreeCacheX, kTreeCacheW * 2);
                        g_tree_cache_ok |= 1u << band;
                    }
                }
            }
            // Light garland: a sagging string over each tier, small twinkling warm lights
            static const uint16_t kLightCol[5] = {rgb(255, 205, 110), rgb(255, 90, 70), rgb(110, 180, 255), rgb(140, 255, 150), rgb(255, 140, 220)};
            int n = 0;
            for (int k = 0; k < kTiers; ++k) {
                const float yl = tier_top(k) + 0.78f * tier_h(k);
                const float span = tier_half(k, yl) * 0.78f;
                if (!rgfx::band_hits(static_cast<int>(yl) - 4, static_cast<int>(yl + 2.0f) + 4)) {
                    n += static_cast<int>(2.0f * span / 5.5f) + 1;
                    continue;
                }
                for (float dx = -span; dx <= span + 0.01f; dx += 5.5f, ++n) {
                    const float q = span > 0.1f ? dx / span : 0.0f;
                    const float ly = yl + 2.0f * (1.0f - q * q);
                    const float tw = 0.55f + 0.45f * sinf(now * (0.0021f + (n % 7) * 0.00037f) + n * 2.3f);
                    tree_light(kTreeCx + dx, ly, kLightCol[n % 5], tw);
                }
            }
            // Five-pointed star on top with a soft, slowly pulsing glow
            if (rgfx::band_hits(static_cast<int>(kStarY) - 12, static_cast<int>(kStarY) + 12)) {
                const uint16_t gold = rgb(255, 210, 70);
                const float glow = 0.16f + 0.08f * sinf(now * 0.003f);
                rgfx::disc(kTreeCx, kStarY, 9.0f, rgfx::scale(gold, glow));
                float ox[5], oy[5], ix[5], iy[5];
                for (int i = 0; i < 5; ++i) {
                    const float ao = (-90.0f + 72.0f * i) * 0.01745329f, ai = (-54.0f + 72.0f * i) * 0.01745329f;
                    ox[i] = kTreeCx + 6.5f * cosf(ao);
                    oy[i] = kStarY + 6.5f * sinf(ao);
                    ix[i] = kTreeCx + 2.7f * cosf(ai);
                    iy[i] = kStarY + 2.7f * sinf(ai);
                }
                for (int i = 0; i < 5; ++i) {
                    const int j = (i + 4) % 5; // inner point before this tip
                    aline(ox[i], oy[i], ix[i], iy[i], 0.5f, gold);
                    aline(ox[i], oy[i], ix[j], iy[j], 0.5f, gold);
                    Arduino_GFX& g = rgfx::gfx();
                    g.fillTriangle(static_cast<int16_t>(lroundf(ox[i])), static_cast<int16_t>(lroundf(oy[i])), static_cast<int16_t>(lroundf(ix[i])), static_cast<int16_t>(lroundf(iy[i])),
                                   static_cast<int16_t>(lroundf(ix[j])), static_cast<int16_t>(lroundf(iy[j])), gold);
                    g.fillTriangle(static_cast<int16_t>(cx), static_cast<int16_t>(lroundf(kStarY)), static_cast<int16_t>(lroundf(ix[i])), static_cast<int16_t>(lroundf(iy[i])),
                                   static_cast<int16_t>(lroundf(ix[j])), static_cast<int16_t>(lroundf(iy[j])), gold);
                }
                rgfx::disc(kTreeCx - 0.5f, kStarY - 0.5f, 1.6f, rgb(255, 248, 200));
            }
        }

        void snow_render(uint32_t now)
        {
            // Sky stars, twinkling
            for (int i = 0; i < kSkyStars; ++i) {
                const int y = g_sky[i][1];
                if (y < rgfx::band_y0() || y >= rgfx::band_y1()) continue;
                const float v = 0.25f + 0.2f * sinf(now * 0.002f + i * 1.7f);
                cpix(g_sky[i][0], y, rgfx::scale(rgb(200, 210, 255), v));
            }
            santa_render(now); // far away: behind the tree and the snow
            tree_render(now);
            // Flakes
            const uint16_t white = rgb(240, 245, 255);
            for (int i = 0; i < kFlakes; ++i) {
                const Flake& f = g_flakes[i];
                const int yi = static_cast<int>(f.y);
                if (yi < rgfx::band_y0() - 3 || yi > rgfx::band_y1() + 2) continue;
                const float x = f.x + sinf(f.ph) * (1.5f + 3.0f * f.size);
                if (f.size < 0.45f) {
                    cpix(static_cast<int>(x), yi, rgfx::scale(white, 0.45f + f.size));
                }
                else if (f.size < 0.8f) {
                    cblock(static_cast<int>(x), yi, 2, rgfx::scale(white, 0.75f));
                }
                else if (rgfx::chord_half(f.y, kRad) > fabsf(x - rgfx::kCx)) {
                    rgfx::disc(x, f.y, 1.6f, white);
                }
            }
            // Snowbank: crust, then bluish snow down to the circle's edge
            const int by0 = rgfx::band_y0(), by1 = rgfx::band_y1();
            const uint16_t crust = rgb(242, 246, 255), mid = rgb(200, 212, 238), deep = rgb(150, 168, 210);
            const bool direct = rgfx::clip_radius() >= 200.0f; // no iris: write the band buffer directly
            uint16_t* const buf = rgfx::band_buffer();
            for (int x = 2; x < rgfx::kW - 2; ++x) {
                const int top = snow_ground(x);
                const int bottom = g_snow_cb[x];
                if (top >= by1 || bottom < by0) continue;
                if (direct) {
                    const int ye = min(by1, bottom + 1);
                    for (int y = max(by0, top); y < ye; ++y)
                        buf[(y - by0) * rgfx::kW + x] = y < top + 2 ? crust : (y < top + 7 ? mid : deep);
                    continue;
                }
                rgfx::fill_rect(x, top, 1, 2, crust);
                rgfx::fill_rect(x, top + 2, 1, 5, mid);
                if (bottom > top + 7) rgfx::fill_rect(x, top + 7, 1, bottom - top - 6, deep);
            }
        }

        // ------------------------------------------------------------------ eyes
        // Two big rounded "desk buddy" eyes side by side in the round face, easing between 7
        // expressions every 1.5-5 s with random glances, blinking every 2.5-6.5 s. The color
        // follows the mood (cyan, warm, blue, red, ...), with a soft highlight.

        struct EyeShape {
            float w, h;  // eye size (OLED units, scaled by kEyeScale)
            float slant; // top lid slant: > 0 angry (inner corner lower), < 0 sad
            float happy; // 0..1: bottom carved away in an arc (smiling eyes)
            float lid_l; // 0..1: upper lid closed, left eye
            float lid_r; // 0..1: upper lid closed, right eye
            float ox, oy; // gaze offset
            float r, g, b; // color 0..255
        };
        const EyeShape kExpressions[] = {
            {30, 34, 0, 0, 0, 0, 0, 0, 70, 205, 255},          // neutral
            {30, 32, 0, 0.55f, 0, 0, 0, -2, 120, 235, 200},    // happy
            {28, 30, -9, 0, 0.1f, 0.1f, 0, 4, 70, 110, 255},   // sad
            {30, 28, 11, 0, 0.05f, 0.05f, 0, 0, 255, 70, 55},  // angry
            {34, 40, 0, 0, 0, 0, 0, -2, 140, 230, 255},        // surprised
            {30, 34, 0, 0, 0.55f, 0.55f, 0, 3, 60, 140, 200},  // sleepy
            {30, 34, 0, 0, 0.05f, 0.5f, 6, 0, 185, 140, 255},  // suspicious (one eye squints)
        };
        constexpr int kExpressionCount = sizeof(kExpressions) / sizeof(kExpressions[0]);
        constexpr float kEyeScale = 2.1f;
        constexpr float kEyeY = 112.0f, kEyeLX = 78.0f, kEyeRX = 162.0f;
        EyeShape g_eye_cur = kExpressions[0];
        EyeShape g_eye_target = kExpressions[0];
        uint32_t g_eye_next_change_ms = 0, g_eye_next_blink_ms = 0, g_eye_blink_start_ms = 0;
        bool g_eye_blinking = false;

        void eyes_reset(uint32_t now)
        {
            g_eye_cur = kExpressions[0];
            g_eye_target = kExpressions[0];
            g_eye_next_change_ms = now + 1500;
            g_eye_next_blink_ms = now + 2500 + irand(4000);
            g_eye_blinking = false;
        }

        void eyes_step(uint32_t now)
        {
            if (static_cast<int32_t>(now - g_eye_next_change_ms) >= 0) {
                g_eye_target = kExpressions[irand(kExpressionCount)];
                if (irand(3) > 0) { // look somewhere
                    g_eye_target.ox += frand(-12.0f, 12.0f);
                    g_eye_target.oy += frand(-6.0f, 6.0f);
                }
                g_eye_next_change_ms = now + 1500 + irand(3500);
            }
            if (static_cast<int32_t>(now - g_eye_next_blink_ms) >= 0) {
                g_eye_blink_start_ms = now;
                g_eye_blinking = true;
                g_eye_next_blink_ms = now + 2500 + irand(4000);
            }
            if (g_eye_blinking && now - g_eye_blink_start_ms >= 180) g_eye_blinking = false;
            // Ease toward the target (the OLED eased 25 % per ~60 ms frame)
            const float k = 1.0f - powf(0.75f, g_f * (kFrameMs / 60.0f));
            float* cur = &g_eye_cur.w;
            const float* tgt = &g_eye_target.w;
            for (int i = 0; i < 11; ++i) cur[i] += (tgt[i] - cur[i]) * k;
        }

        void eye_render(float cx, float cy, const EyeShape& e, float lid, bool left, float blink, uint16_t base)
        {
            const float S = kEyeScale;
            const float hw = e.w * S * 0.5f;
            float hh = e.h * S * blink * 0.5f;
            if (hh < 2.0f) hh = 2.0f;
            const float ex = cx + e.ox * S, ey = cy + e.oy * S;
            const float r = fminf(14.0f, fminf(hh, hw));
            const float top = ey - hh;
            const float ylid = top + lid * 2.0f * hh;
            // Slanted lid line from (high_x, ylid) down to (low_x, ylid + s)
            const float s = fabsf(e.slant) * S * blink;
            const bool slanted = s > 0.3f;
            float m = 0.0f, high_x = 0.0f, invn = 1.0f;
            if (slanted) {
                const float inner = left ? ex + hw : ex - hw;
                const float outer = left ? ex - hw : ex + hw;
                const float low_x = e.slant > 0 ? inner : outer;
                high_x = e.slant > 0 ? outer : inner;
                m = s / (low_x - high_x);
                invn = 1.0f / sqrtf(1.0f + m * m);
            }
            // Smiling eyes: an ellipse below carves the bottom away
            const bool happy = e.happy > 0.02f;
            const float ecy = ey + hh + 2.0f * S;
            const float erx = hw + 4.0f * S, ery = fmaxf(1.0f, e.happy * 2.0f * hh * 1.3f);
            // Highlight
            const float hx = ex - hw * 0.4f, hy = top + hh * 0.45f, hr = hw * 0.2f;
            const uint16_t hl = rgfx::mix(base, rgfx::kWhite, 0.5f);

            const int ys = max(rgfx::band_y0(), static_cast<int>(floorf(fmaxf(top, ylid) - 1.0f)));
            const int ye = min(rgfx::band_y1() - 1, static_cast<int>(ceilf(ey + hh + 1.0f)));
            const int xs = max(0, static_cast<int>(floorf(ex - hw - 1.0f)));
            const int xe = min(rgfx::kW - 1, static_cast<int>(ceilf(ex + hw + 1.0f)));
            for (int y = ys; y <= ye; ++y) {
                const float yc = y + 0.5f;
                const float dyv = fabsf(yc - ey);
                const float rowcov = fminf(clamp01(hh - dyv + 0.5f), clamp01(yc - ylid + 0.5f));
                if (rowcov <= 0.0f) continue;
                const float dyc = dyv - (hh - r); // > 0 in the corner rows
                const uint16_t rc = rgfx::scale(base, 1.0f - 0.32f * clamp01((yc - top) / (2.0f * hh)));
                const float dye = yc - ecy;
                const bool row_e = happy && fabsf(dye) < ery + 1.0f;
                if (rowcov >= 1.0f && dyc <= 0.0f && !row_e && (!slanted || y > ylid + s + 1.0f)) {
                    // Plain row: solid span, AA only at the two ends, highlight on top
                    const int fx0 = static_cast<int>(ceilf(ex - hw)), fx1 = static_cast<int>(floorf(ex + hw)) - 1;
                    rgfx::fill_rect(fx0, y, fx1 - fx0 + 1, 1, rc);
                    rgfx::plot(fx0 - 1, y, rc, clamp01(hw - fabsf(fx0 - 0.5f - ex) + 0.5f));
                    rgfx::plot(fx1 + 1, y, rc, clamp01(hw - fabsf(fx1 + 1.5f - ex) + 0.5f));
                    const float hdy = yc - hy;
                    if (hdy * hdy < hr * hr) {
                        const float hs = sqrtf(hr * hr - hdy * hdy);
                        const int h0 = static_cast<int>(ceilf(hx - hs - 0.5f)), h1 = static_cast<int>(floorf(hx + hs - 0.5f));
                        if (h1 >= h0) rgfx::fill_rect(h0, y, h1 - h0 + 1, 1, hl);
                    }
                    continue;
                }
                for (int x = xs; x <= xe; ++x) {
                    const float xc = x + 0.5f;
                    const float dx = fabsf(xc - ex);
                    float cov;
                    if (dyc > 0.0f && dx > hw - r) {
                        const float qx = dx - (hw - r);
                        cov = clamp01(r - sqrtf(qx * qx + dyc * dyc) + 0.5f);
                    }
                    else {
                        cov = fminf(clamp01(hw - dx + 0.5f), rowcov);
                    }
                    if (cov <= 0.0f) continue;
                    cov = fminf(cov, clamp01(yc - ylid + 0.5f));
                    if (slanted) cov *= clamp01((yc - (ylid + m * (xc - high_x))) * invn + 0.5f);
                    if (cov <= 0.0f) continue;
                    if (row_e) {
                        const float ddx = xc - ex;
                        const float nx = ddx / erx, ny = dye / ery;
                        const float f = nx * nx + ny * ny - 1.0f;
                        if (f < 2.0f) {
                            const float gx = ddx / (erx * erx), gy = dye / (ery * ery);
                            const float d = f / (2.0f * sqrtf(gx * gx + gy * gy) + 1e-6f);
                            cov *= clamp01(d + 0.5f);
                            if (cov <= 0.0f) continue;
                        }
                    }
                    const float hdx = xc - hx, hdy = yc - hy;
                    const uint16_t c = hdx * hdx + hdy * hdy < hr * hr ? hl : rc;
                    rgfx::plot(x, y, c, cov);
                }
            }
        }

        void eyes_render(uint32_t now)
        {
            float blink = 1.0f;
            if (g_eye_blinking) {
                const uint32_t bt = now - g_eye_blink_start_ms;
                if (bt < 180) {
                    blink = fabsf(1.0f - 2.0f * (bt / 180.0f));
                    if (blink < 0.06f) blink = 0.06f;
                }
            }
            const EyeShape& e = g_eye_cur;
            const uint16_t base = rgb(static_cast<uint8_t>(clampf(e.r, 0, 255)), static_cast<uint8_t>(clampf(e.g, 0, 255)),
                                      static_cast<uint8_t>(clampf(e.b, 0, 255)));
            eye_render(kEyeLX, kEyeY, e, e.lid_l, true, blink, base);
            eye_render(kEyeRX, kEyeY, e, e.lid_r, false, blink, base);
        }

        // ---- Tesseract: a 4D hypercube turning in the XW and ZW planes (plus a slow 3D tilt),
        // projected 4D -> 3D -> 2D. Edge hue follows w (inner cube <-> outer cube), brightness and
        // width follow depth; front edges get a soft glow, vertices are dots.
        struct TessProj {
            float x[16], y[16], z[16], w[16];
            float ez[32];
            uint8_t order[32]; // edges far -> near
            uint16_t col[32];
            float width[32];
            uint16_t vcol[16];
            float vr[16];
        };
        TessProj g_tess;
        uint8_t g_tess_e[32][2];
        bool g_tess_e_ok = false;

        void tess_step(uint32_t now)
        {
            if (!g_tess_e_ok) {
                int n = 0;
                for (int a = 0; a < 16; ++a) {
                    for (int bit = 1; bit < 16; bit <<= 1) {
                        if (a & bit) continue;
                        g_tess_e[n][0] = static_cast<uint8_t>(a);
                        g_tess_e[n][1] = static_cast<uint8_t>(a | bit);
                        ++n;
                    }
                }
                g_tess_e_ok = true;
            }
            TessProj& p = g_tess;
            const float t = now * 0.001f;
            const float c1 = cosf(t * 0.55f), s1 = sinf(t * 0.55f);        // XW
            const float c2 = cosf(t * 0.37f), s2 = sinf(t * 0.37f);        // ZW
            const float c3 = cosf(t * 0.23f + 0.5f), s3 = sinf(t * 0.23f + 0.5f); // YZ
            const float c4 = cosf(t * 0.13f), s4 = sinf(t * 0.13f);        // XY
            const float cx = 120.0f + 5.0f * sinf(t * 0.31f);
            const float cy = 120.0f + 5.0f * sinf(t * 0.23f + 1.0f);
            constexpr float kS = 36.0f, kD4 = 3.5f;
            for (int v = 0; v < 16; ++v) {
                float x = (v & 1) ? 1.0f : -1.0f, y = (v & 2) ? 1.0f : -1.0f;
                float z = (v & 4) ? 1.0f : -1.0f, w = (v & 8) ? 1.0f : -1.0f;
                float q = x * c1 - w * s1;
                w = x * s1 + w * c1;
                x = q;
                q = z * c2 - w * s2;
                w = z * s2 + w * c2;
                z = q;
                q = y * c3 - z * s3;
                z = y * s3 + z * c3;
                y = q;
                q = x * c4 - y * s4;
                y = x * s4 + y * c4;
                x = q;
                const float k4 = kD4 / (kD4 - w);
                x *= k4;
                y *= k4;
                z *= k4;
                const float k = 340.0f / (340.0f + z * kS);
                p.x[v] = cx + x * kS * k;
                p.y[v] = cy + y * kS * k;
                p.z[v] = z;
                p.w[v] = w;
            }
            const float hue = fmodf(t * 8.0f + 200.0f, 360.0f);
            for (int e = 0; e < 32; ++e) {
                const int a = g_tess_e[e][0], b = g_tess_e[e][1];
                p.ez[e] = (p.z[a] + p.z[b]) * 0.5f;
                p.order[e] = static_cast<uint8_t>(e);
                const float wn = clamp01(((p.w[a] + p.w[b]) * 0.5f + 1.8f) / 3.6f); // 0 inner .. 1 outer
                const float f = clamp01((2.6f - p.ez[e]) / 5.2f);                   // 0 far .. 1 near
                p.col[e] = hsv(hue + 150.0f * wn, 0.72f, 0.25f + 0.75f * f);
                p.width[e] = 0.55f + 0.85f * f;
            }
            for (int v = 0; v < 16; ++v) {
                const float wn = clamp01((p.w[v] + 1.8f) / 3.6f);
                const float f = clamp01((2.6f - p.z[v]) / 5.2f);
                p.vcol[v] = hsv(hue + 150.0f * wn, 0.35f, 0.4f + 0.6f * f);
                p.vr[v] = 0.9f + 1.6f * f;
            }
            for (int i = 1; i < 32; ++i) { // insertion sort, far (large z) first
                const uint8_t v = p.order[i];
                int j = i - 1;
                while (j >= 0 && p.ez[p.order[j]] < p.ez[v]) {
                    p.order[j + 1] = p.order[j];
                    --j;
                }
                p.order[j + 1] = v;
            }
        }

        void tess_render()
        {
            const TessProj& p = g_tess;
            for (int i = 0; i < 32; ++i) { // back edges
                const int e = p.order[i];
                if (p.ez[e] <= 0.0f) continue;
                const int a = g_tess_e[e][0], b = g_tess_e[e][1];
                aline(p.x[a], p.y[a], p.x[b], p.y[b], p.width[e], p.col[e]);
            }
            for (int i = 0; i < 32; ++i) { // glow under the front edges
                const int e = p.order[i];
                if (p.ez[e] > 0.0f) continue;
                const int a = g_tess_e[e][0], b = g_tess_e[e][1];
                aline(p.x[a], p.y[a], p.x[b], p.y[b], 3.2f, rgfx::scale(p.col[e], 0.18f));
            }
            for (int i = 0; i < 32; ++i) { // front edges
                const int e = p.order[i];
                if (p.ez[e] > 0.0f) continue;
                const int a = g_tess_e[e][0], b = g_tess_e[e][1];
                aline(p.x[a], p.y[a], p.x[b], p.y[b], p.width[e], p.col[e]);
            }
            for (int v = 0; v < 16; ++v) {
                if (!rgfx::band_hits(static_cast<int>(p.y[v]) - 4, static_cast<int>(p.y[v]) + 4)) continue;
                rgfx::disc(p.x[v], p.y[v], p.vr[v], p.vcol[v]);
            }
        }

        uint8_t norm_theme(uint8_t theme) { return theme >= OledDisplay::SAVER_THEME_COUNT ? static_cast<uint8_t>(OledDisplay::SAVER_CUBE) : theme; }
    } // namespace

    void reset(uint8_t theme, uint32_t now)
    {
        theme = norm_theme(theme);
        g_rng ^= rp2040.hwrand32() ^ now;
        if (!g_rng) g_rng = 0x9E3779B9u;
        g_theme = theme;
        g_last_ms = now;
        g_f = 1.0f;
        switch (theme) {
            case OledDisplay::SAVER_STARS: stars_reset(); break;
            case OledDisplay::SAVER_RAIN: rain_reset(now); break;
            case OledDisplay::SAVER_LIFE: life_reset(now); break;
            case OledDisplay::SAVER_LISSAJOUS: lis_step(now); break;
            case OledDisplay::SAVER_TEXT: text_reset(nullptr); break;
            case OledDisplay::SAVER_MATRIX: mx_reset(); break;
            case OledDisplay::SAVER_SNOW: snow_reset(now); break;
            case OledDisplay::SAVER_EYES: eyes_reset(now); break;
            case OledDisplay::SAVER_TESSERACT: tess_step(now); break;
            default: cube_step(now); break;
        }
    }

    void set_hyper(float k) { g_hyper = clamp01(k); }

    void step(uint8_t theme, uint32_t now, const char* text)
    {
        theme = norm_theme(theme);
        if (theme != g_theme) {
            reset(theme, now);
            if (theme == OledDisplay::SAVER_TEXT) text_reset(text);
        }
        const uint32_t dt = now - g_last_ms;
        g_last_ms = now;
        g_f = clampf(dt / kFrameMs, 0.0f, 3.0f);
        switch (theme) {
            case OledDisplay::SAVER_STARS: stars_step(now); break;
            case OledDisplay::SAVER_RAIN: rain_step(now); break;
            case OledDisplay::SAVER_LIFE: life_step(now); break;
            case OledDisplay::SAVER_LISSAJOUS: lis_step(now); break;
            case OledDisplay::SAVER_TEXT: text_step(text); break;
            case OledDisplay::SAVER_MATRIX: mx_step(); break;
            case OledDisplay::SAVER_SNOW: snow_step(now); break;
            case OledDisplay::SAVER_EYES: eyes_step(now); break;
            case OledDisplay::SAVER_TESSERACT: tess_step(now); break;
            default: cube_step(now); break;
        }
    }

    void render(uint8_t theme, uint32_t now, const char* text)
    {
        theme = norm_theme(theme);
        if (theme != g_theme) return; // not initialized yet (step() comes first)
        switch (theme) {
            case OledDisplay::SAVER_STARS: stars_render(); break;
            case OledDisplay::SAVER_RAIN: rain_render(now); break;
            case OledDisplay::SAVER_LIFE: life_render(); break;
            case OledDisplay::SAVER_LISSAJOUS: lis_render(); break;
            case OledDisplay::SAVER_TEXT: text_render(text); break;
            case OledDisplay::SAVER_MATRIX: mx_render(); break;
            case OledDisplay::SAVER_SNOW: snow_render(now); break;
            case OledDisplay::SAVER_EYES: eyes_render(now); break;
            case OledDisplay::SAVER_TESSERACT: tess_render(); break;
            default: cube_render(); break;
        }
    }
} // namespace round_saver

#endif
