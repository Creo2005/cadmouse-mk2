// Abstract wallpapers for the home screen and menu background of the round LCD.
//
// Procedural, so they cost no flash for pictures: round_gfx evaluates wallpaper_color() on a
// coarse 61 x 61 grid (every 4 px) when the wallpaper or theme changes, and the bands are
// filled from that grid with bilinear interpolation + ordered dithering. The designs are soft
// on purpose (nothing sharper than a few pixels survives the 4 px grid).

#include "round_gfx.h"

#if ROUND_LCD_ENABLED

#include <math.h>

namespace rgfx {
    namespace {
        constexpr float kPi = 3.14159265f;

        struct C3 {
            float r, g, b;
        };
        inline C3 c3(float r, float g, float b) { return {r, g, b}; }
        inline C3 lerp(const C3& a, const C3& b, float t) { return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t}; }
        inline C3 add(const C3& a, const C3& b, float k) { return {a.r + b.r * k, a.g + b.g * k, a.b + b.b * k}; }
        inline float sat(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
        inline float smooth(float e0, float e1, float x)
        {
            const float t = sat((x - e0) / (e1 - e0));
            return t * t * (3.0f - 2.0f * t);
        }
        inline float gauss(float dx, float dy, float s) { return expf(-(dx * dx + dy * dy) / (s * s)); }

        C3 hsv3(float h, float s, float v)
        {
            h = fmodf(h, 360.0f);
            if (h < 0.0f) h += 360.0f;
            const float c = v * s, x = c * (1.0f - fabsf(fmodf(h / 60.0f, 2.0f) - 1.0f)), m = v - c;
            C3 o;
            if (h < 60) o = {c, x, 0};
            else if (h < 120) o = {x, c, 0};
            else if (h < 180) o = {0, c, x};
            else if (h < 240) o = {0, x, c};
            else if (h < 300) o = {x, 0, c};
            else o = {c, 0, x};
            return {o.r + m, o.g + m, o.b + m};
        }

        // u, v: -1..1 across the screen (v down)
        C3 aurora(float u, float v)
        {
            C3 c = lerp(c3(0.01f, 0.03f, 0.10f), c3(0.03f, 0.10f, 0.20f), sat(0.5f + 0.5f * v));
            const float w1 = v + 0.15f - 0.22f * sinf(2.3f * u + 0.7f) - 0.08f * sinf(5.1f * u);
            const float w2 = v - 0.25f - 0.18f * sinf(1.7f * u + 2.4f);
            const float k1 = expf(-w1 * w1 / 0.018f) * (0.6f + 0.4f * sinf(7.0f * u + 1.0f));
            const float k2 = expf(-w2 * w2 / 0.03f) * (0.55f + 0.45f * sinf(5.0f * u + 3.0f));
            c = add(c, c3(0.15f, 0.95f, 0.55f), k1 * 0.9f);
            c = add(c, c3(0.55f, 0.25f, 0.95f), k2 * 0.8f);
            // the curtain fades upward from each band
            const float up1 = w1 < 0.0f ? expf(w1 * 5.0f) * 0.35f : 0.0f;
            c = add(c, c3(0.1f, 0.7f, 0.5f), up1 * (0.5f + 0.5f * sinf(9.0f * u)));
            return c;
        }

        C3 sunset(float u, float v)
        {
            const float t = sat(0.5f + 0.55f * v);
            C3 c = t < 0.5f ? lerp(c3(0.98f, 0.55f, 0.25f), c3(0.88f, 0.22f, 0.42f), t * 2.0f)
                            : lerp(c3(0.88f, 0.22f, 0.42f), c3(0.14f, 0.07f, 0.32f), (t - 0.5f) * 2.0f);
            c = add(c, c3(1.0f, 0.85f, 0.45f), gauss(u, v - 0.1f, 0.32f) * 0.8f);
            // soft cloud streaks
            const float s = sinf(v * 11.0f + 1.5f * sinf(u * 2.0f)) * 0.5f + 0.5f;
            c = add(c, c3(1.0f, 0.6f, 0.55f), s * s * s * 0.15f * (1.0f - t));
            return c;
        }

        C3 ocean(float u, float v)
        {
            C3 c = c3(0.55f, 0.85f, 0.95f);
            const C3 deep = c3(0.02f, 0.10f, 0.30f);
            for (int k = 0; k < 5; ++k) {
                const float y = -0.75f + k * 0.38f + 0.09f * sinf(2.6f * u + k * 1.7f) + 0.04f * sinf(6.0f * u + k);
                // edges and crests stay soft: the 4 px sample grid would turn anything sharper into steps
                const float m = smooth(y - 0.08f, y + 0.08f, v);
                const C3 layer = lerp(c3(0.20f, 0.70f, 0.90f), deep, k / 4.0f);
                // a lighter crest just below each wave edge
                const float below = v > y ? v - y : 0.0f;
                c = lerp(c, add(layer, c3(0.6f, 0.9f, 1.0f), 0.22f * expf(-below * 7.0f)), m);
            }
            return c;
        }

        C3 nebula(float u, float v)
        {
            C3 c = c3(0.03f, 0.02f, 0.08f);
            c = add(c, c3(0.85f, 0.15f, 0.65f), gauss(u + 0.35f, v + 0.25f, 0.55f) * 0.8f);
            c = add(c, c3(0.20f, 0.35f, 0.95f), gauss(u - 0.40f, v - 0.15f, 0.60f) * 0.8f);
            c = add(c, c3(0.10f, 0.85f, 0.90f), gauss(u - 0.10f, v + 0.55f, 0.35f) * 0.6f);
            c = add(c, c3(1.00f, 0.55f, 0.75f), gauss(u + 0.20f, v - 0.55f, 0.30f) * 0.55f);
            c = add(c, c3(0.6f, 0.4f, 1.0f), gauss(u * 1.3f - v * 0.4f, v * 0.8f + u * 0.3f, 0.25f) * 0.5f);
            // dust lanes
            const float d = sinf(u * 4.0f + v * 3.0f + 1.5f * sinf(v * 5.0f)) * 0.5f + 0.5f;
            const float k = 1.0f - 0.35f * d * d;
            return {c.r * k, c.g * k, c.b * k};
        }

        C3 pastel(float u, float v)
        {
            // corner colors swirled around the center
            const float r = sqrtf(u * u + v * v);
            const float a = 1.6f * (1.0f - sat(r)) * (1.0f - sat(r));
            const float su = u * cosf(a) - v * sinf(a), sv = u * sinf(a) + v * cosf(a);
            const float x = sat(0.5f + 0.5f * su), y = sat(0.5f + 0.5f * sv);
            const C3 top = lerp(c3(1.00f, 0.72f, 0.78f), c3(0.70f, 0.80f, 1.00f), x);
            const C3 bot = lerp(c3(0.72f, 1.00f, 0.85f), c3(1.00f, 0.90f, 0.62f), x);
            return lerp(top, bot, y);
        }

        C3 lava(float u, float v)
        {
            static const float kB[6][3] = {{-0.35f, -0.30f, 0.30f}, {0.30f, -0.45f, 0.25f}, {0.40f, 0.20f, 0.33f},
                                           {-0.25f, 0.40f, 0.28f}, {0.05f, 0.05f, 0.22f}, {-0.60f, 0.05f, 0.18f}};
            float f = 0.0f;
            for (int i = 0; i < 6; ++i) {
                const float dx = u - kB[i][0], dy = v - kB[i][1];
                f += kB[i][2] * kB[i][2] / (dx * dx + dy * dy + 0.01f);
            }
            const C3 base = c3(0.12f, 0.01f, 0.03f);
            C3 c = lerp(base, c3(0.85f, 0.12f, 0.05f), smooth(0.5f, 1.0f, f));
            c = lerp(c, c3(1.0f, 0.55f, 0.08f), smooth(1.0f, 1.8f, f));
            c = lerp(c, c3(1.0f, 0.88f, 0.45f), smooth(2.2f, 4.0f, f));
            return c;
        }

        C3 forest(float u, float v)
        {
            const float t = sat(0.5f + 0.35f * (u + v));
            C3 c = lerp(c3(0.05f, 0.30f, 0.22f), c3(0.02f, 0.10f, 0.12f), t);
            static const float kO[7][3] = {{-0.5f, -0.4f, 0.20f}, {0.1f, -0.6f, 0.14f}, {0.5f, -0.2f, 0.18f}, {-0.2f, 0.1f, 0.12f},
                                           {0.35f, 0.45f, 0.16f}, {-0.55f, 0.5f, 0.13f}, {0.0f, 0.75f, 0.10f}};
            for (int i = 0; i < 7; ++i) {
                const float k = gauss(u - kO[i][0], v - kO[i][1], kO[i][2]);
                c = add(c, i & 1 ? c3(0.75f, 0.95f, 0.45f) : c3(0.35f, 0.95f, 0.70f), k * 0.55f);
            }
            return c;
        }

        C3 ripples(float u, float v)
        {
            const float r = sqrtf(u * u + v * v);
            const float w = 0.5f + 0.5f * cosf(r * 15.0f - 0.6f);
            const C3 a = hsv3(205.0f + 70.0f * r, 0.75f, 0.30f);
            const C3 b = hsv3(180.0f + 90.0f * r, 0.55f, 0.95f);
            C3 c = lerp(a, b, w * w);
            // second, offset set of rings for an interference look
            const float r2 = sqrtf((u - 0.45f) * (u - 0.45f) + (v + 0.35f) * (v + 0.35f));
            const float w2 = 0.5f + 0.5f * cosf(r2 * 12.0f);
            return add(c, c3(0.6f, 0.4f, 0.9f), w2 * w2 * 0.18f);
        }

        C3 silk(float u, float v)
        {
            const float s = sinf(2.6f * u + 2.0f * v + 1.6f * sinf(2.2f * v - 0.8f * u));
            const float h = 0.5f + 0.5f * s;
            C3 c = lerp(c3(0.18f, 0.09f, 0.03f), c3(0.85f, 0.60f, 0.25f), h);
            c = add(c, c3(1.0f, 0.92f, 0.70f), powf(h, 8.0f) * 0.5f); // sheen on the folds
            return c;
        }

        C3 prism(float u, float v)
        {
            const float r = sqrtf(u * u + v * v);
            const float a = atan2f(u, -v) * (180.0f / kPi);
            return hsv3(a + 140.0f * r, 0.70f, 0.95f - 0.25f * r);
        }
    } // namespace

    void wallpaper_color(uint8_t id, float u, float v, float& r, float& g, float& b)
    {
        C3 c;
        switch (id) {
            case 1: c = aurora(u, v); break;
            case 2: c = sunset(u, v); break;
            case 3: c = ocean(u, v); break;
            case 4: c = nebula(u, v); break;
            case 5: c = pastel(u, v); break;
            case 6: c = lava(u, v); break;
            case 7: c = forest(u, v); break;
            case 8: c = ripples(u, v); break;
            case 9: c = silk(u, v); break;
            default: c = prism(u, v); break;
        }
        r = sat(c.r);
        g = sat(c.g);
        b = sat(c.b);
    }
} // namespace rgfx

#endif
