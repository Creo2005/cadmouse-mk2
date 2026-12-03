#include "round_doom.h"

#if ROUND_LCD_ENABLED

#include <math.h>

#include "games.h"
#include "round_gfx.h"

using namespace rgfx;

namespace round_doom {
    namespace {
        // ------------------------------------------------------------------ textures
        // 64x64 palette-indexed (32 entries) textures. Each has a light table lut[s][i]: palette
        // entry i at brightness s / 24 (s = 0..31, 24 = full, above = overbright), so a lit
        // texel is two table reads.
        constexpr int kT = 64;
        constexpr int kShades = 32;
        enum Tex : uint8_t { TEX_BRICK, TEX_STONE, TEX_FLOOR, TEX_CEIL, TEX_WALLS, TEX_GHOUL = TEX_WALLS, TEX_MEDKIT, TEX_COUNT };
        uint8_t g_tex[TEX_WALLS][kT * kT]; // walls / floor / ceiling (64x64)
        uint16_t g_lut[TEX_COUNT][kShades][32];
        bool g_tex_ready = false;

        // Ghoul frames (64 x 96, 0 = empty). Palette entries 28..30 are the glowing eyes: the same
        // at every light level, so they shine out of the dark
        constexpr int kGW = 64, kGH = 96;
        enum GFrame : uint8_t { GF_STAND, GF_WALK, GF_ATTACK, GF_PAIN, GF_COUNT };
        uint8_t g_ghoul[GF_COUNT][kGW * kGH];
        float g_eye_x[GF_COUNT], g_eye_y[GF_COUNT]; // head center per frame (texels); eyes at +-3.6, -1.5
        // Medkit (32 x 32, 0 = empty)
        constexpr int kMW = 32, kMH = 32;
        uint8_t g_medkit[kMW * kMH];

        struct Rgb {
            float r, g, b;
        };
        Rgb lerp(Rgb a, Rgb b, float t) { return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t}; }

        inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

        uint32_t hash3(int x, int y, uint32_t s)
        {
            uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u + s * 2246822519u;
            h = (h ^ (h >> 13)) * 1274126177u;
            return h ^ (h >> 16);
        }
        inline float hashf(int x, int y, uint32_t s) { return (hash3(x, y, s) & 0xFFFF) / 65535.0f; }

        // Tileable value noise over the 64x64 texture, lattice `cell` texels
        float vnoise(float x, float y, int cell, uint32_t s)
        {
            const int n = kT / cell;
            const float fx = x / cell, fy = y / cell;
            const int x0 = static_cast<int>(floorf(fx)), y0 = static_cast<int>(floorf(fy));
            float tx = fx - x0, ty = fy - y0;
            tx = tx * tx * (3 - 2 * tx);
            ty = ty * ty * (3 - 2 * ty);
            auto at = [&](int i, int j) { return hashf(((i % n) + n) % n, ((j % n) + n) % n, s); };
            const float a = at(x0, y0), b = at(x0 + 1, y0), c = at(x0, y0 + 1), d = at(x0 + 1, y0 + 1);
            return (a + (b - a) * tx) + ((c + (d - c) * tx) - (a + (b - a) * tx)) * ty;
        }
        float fbm(float x, float y, uint32_t s) { return 0.55f * vnoise(x, y, 16, s) + 0.3f * vnoise(x, y, 8, s + 1) + 0.15f * vnoise(x, y, 4, s + 2); }

        inline uint8_t ramp(float t, int lo, int hi) { return static_cast<uint8_t>(lo + clampf(t, 0.0f, 1.0f) * (hi - lo) + 0.5f); }

        void make_lut(int tex, const Rgb pal[32])
        {
            for (int s = 0; s < kShades; ++s) {
                const float k = s / 24.0f;
                for (int i = 0; i < 32; ++i) {
                    g_lut[tex][s][i] = rgb(static_cast<uint8_t>(clampf(pal[i].r * k, 0, 255)), static_cast<uint8_t>(clampf(pal[i].g * k, 0, 255)),
                                           static_cast<uint8_t>(clampf(pal[i].b * k, 0, 255)));
                }
            }
        }

        // ---- ghoul: a gaunt hunched figure built from tapered capsules, lit per texel
        struct V2 {
            float x, y;
        };
        struct Pose {
            V2 head;
            float mouth; // 0 = closed .. 1 = jaw wide open
            V2 sh[2], el[2], ha[2], hip[2], kn[2], ft[2];
        };
        // [0] = the figure's right side = image left
        const Pose kPoses[GF_COUNT] = {
            // stand: hunched, long arms hanging forward
            {{32, 15}, 0.45f, {{19, 35}, {45, 35}}, {{15, 50}, {49, 50}}, {{13, 65}, {51, 65}},
             {{27, 60}, {37, 60}}, {{25, 76}, {39, 76}}, {{26, 92}, {38, 92}}},
            // walk: one leg forward, the other lifted behind; arms swing the other way
            {{32, 16}, 0.5f, {{19, 35}, {45, 35}}, {{17, 51}, {47, 49}}, {{18, 66}, {45, 63}},
             {{27, 60}, {37, 60}}, {{23, 75}, {41, 76}}, {{21, 92}, {43, 88}}},
            // attack: claws raised, jaw wide
            {{32, 17}, 1.0f, {{19, 35}, {45, 35}}, {{10, 26}, {54, 26}}, {{9, 9}, {55, 9}},
             {{27, 60}, {37, 60}}, {{23, 76}, {41, 76}}, {{20, 92}, {44, 92}}},
            // pain: head thrown aside, arms flung out
            {{36, 14}, 0.85f, {{19, 35}, {45, 35}}, {{9, 42}, {55, 45}}, {{3, 33}, {60, 57}},
             {{27, 60}, {37, 60}}, {{26, 76}, {39, 76}}, {{24, 92}, {42, 92}}},
        };

        enum Mat : uint8_t { M_SKIN, M_HEAD, M_CHEST, M_CLAW };
        struct Part {
            V2 a, b;
            float ra, rb, z;
            uint8_t mat;
        };

        int build_parts(const Pose& p, Part* out)
        {
            int n = 0;
            auto add = [&](V2 a, V2 b, float ra, float rb, float z, uint8_t m) { out[n++] = {a, b, ra, rb, z, m}; };
            add({p.head.x, p.head.y + 8}, {32, 32}, 4.0f, 4.5f, 0, M_SKIN);         // neck
            add({32, 34}, {32, 46}, 12.0f, 9.5f, 0, M_CHEST);                       // chest
            add({32, 46}, {32, 56}, 8.0f, 6.5f, 0, M_SKIN);                         // belly
            add({27, 59}, {37, 59}, 6.0f, 6.0f, -1, M_SKIN);                         // pelvis
            add({p.head.x, p.head.y - 3}, {p.head.x, p.head.y + 2}, 8.5f, 8.0f, 2, M_HEAD); // skull
            add({p.head.x, p.head.y + 4}, {p.head.x, p.head.y + 8 + 4 * p.mouth}, 6.0f, 4.5f, 2, M_HEAD); // jaw
            for (int s = 0; s < 2; ++s) {
                add(p.hip[s], p.kn[s], 5.0f, 3.8f, 0, M_SKIN);
                add(p.kn[s], p.ft[s], 3.6f, 2.3f, 0.5f, M_SKIN);
                add(p.ft[s], {p.ft[s].x + (s ? 4.0f : -4.0f), p.ft[s].y + 2.0f}, 2.4f, 1.6f, 1, M_SKIN);
                add(p.sh[s], p.el[s], 4.8f, 3.3f, 3, M_SKIN);
                add(p.el[s], p.ha[s], 3.2f, 2.3f, 3.5f, M_SKIN);
                // three long claws fanned out along the forearm
                float dx = p.ha[s].x - p.el[s].x, dy = p.ha[s].y - p.el[s].y;
                const float l = sqrtf(dx * dx + dy * dy);
                dx /= l;
                dy /= l;
                add(p.ha[s], p.ha[s], 2.8f, 2.8f, 4, M_SKIN);
                for (int k = -1; k <= 1; ++k) {
                    const float a = k * 0.42f, c = cosf(a), sn = sinf(a);
                    const float ux = dx * c - dy * sn, uy = dx * sn + dy * c;
                    add({p.ha[s].x + ux * 1.5f, p.ha[s].y + uy * 1.5f}, {p.ha[s].x + ux * 8.5f, p.ha[s].y + uy * 8.5f}, 1.2f, 0.35f, 4.5f, M_CLAW);
                }
            }
            return n;
        }

        // Palette entries: 1..15 skin, 16..23 bone / teeth, 24 mouth, 25..27 blood, 28..30 eye glow, 31 dark
        void make_ghoul()
        {
            Rgb pal[32];
            pal[0] = {0, 0, 0};
            for (int i = 1; i < 16; ++i) {
                const float t = (i - 1) / 14.0f;
                pal[i] = t < 0.55f ? lerp({10, 6, 6}, {84, 54, 46}, t / 0.55f) : lerp({84, 54, 46}, {178, 146, 124}, (t - 0.55f) / 0.45f);
            }
            for (int i = 16; i < 24; ++i) pal[i] = lerp({48, 40, 28}, {232, 222, 190}, (i - 16) / 7.0f);
            pal[24] = {26, 0, 2};
            pal[25] = {52, 0, 0};
            pal[26] = {104, 4, 6};
            pal[27] = {152, 14, 12};
            pal[28] = {150, 20, 0};
            pal[29] = {255, 90, 10};
            pal[30] = {255, 236, 150};
            pal[31] = {6, 4, 4};
            make_lut(TEX_GHOUL, pal);
            for (int s = 0; s < kShades; ++s) { // the eyes glow at any distance
                for (int i = 28; i <= 30; ++i) g_lut[TEX_GHOUL][s][i] = rgb(static_cast<uint8_t>(pal[i].r), static_cast<uint8_t>(pal[i].g), static_cast<uint8_t>(pal[i].b));
            }
            const float lx = -0.45f, ly = -0.55f, lz = 0.70f;
            Part parts[40];
            for (int f = 0; f < GF_COUNT; ++f) {
                const Pose& p = kPoses[f];
                g_eye_x[f] = p.head.x;
                g_eye_y[f] = p.head.y;
                const int n = build_parts(p, parts);
                uint8_t* const out = g_ghoul[f];
                for (int y = 0; y < kGH; ++y) {
                    for (int x = 0; x < kGW; ++x) {
                        const float px = x + 0.5f, py = y + 0.5f;
                        float best = -1e9f, nx = 0, ny = 0, nz = 1;
                        int mat = -1;
                        for (int k = 0; k < n; ++k) {
                            const Part& q = parts[k];
                            const float vx = q.b.x - q.a.x, vy = q.b.y - q.a.y;
                            const float vv = vx * vx + vy * vy;
                            float t = vv > 0.0f ? ((px - q.a.x) * vx + (py - q.a.y) * vy) / vv : 0.0f;
                            t = clampf(t, 0.0f, 1.0f);
                            const float cx = q.a.x + vx * t, cy = q.a.y + vy * t;
                            const float r = q.ra + (q.rb - q.ra) * t;
                            const float ddx = px - cx, ddy = py - cy;
                            const float d2 = ddx * ddx + ddy * ddy;
                            if (d2 >= r * r) continue;
                            const float zz = sqrtf(r * r - d2);
                            if (zz + q.z > best) {
                                best = zz + q.z;
                                nx = ddx / r;
                                ny = ddy / r;
                                nz = zz / r;
                                mat = q.mat;
                            }
                        }
                        uint8_t v = 0;
                        if (mat >= 0) {
                            const float lam = clampf(nx * lx + ny * ly + nz * lz, 0.0f, 1.0f);
                            const float n1 = fbm(x, y * 0.67f, 81); // same skin on every frame
                            float lum = 0.04f + 0.82f * lam + 0.3f * (n1 - 0.5f);
                            if (mat == M_CLAW) {
                                v = ramp(0.15f + 0.75f * lam, 16, 21); // tips get blood below
                            }
                            else {
                                v = ramp(lum, 1, 15);
                                if (n1 > 0.6f) v = static_cast<uint8_t>(v > 3 ? v - 2 : 1); // rotting blotches
                            }
                            if (mat == M_CHEST) {
                                // ribs showing through the skin
                                const float dxc = px - 32.0f;
                                const float rib = fmodf(py - 36.0f + 0.045f * dxc * dxc + 40.0f, 3.6f);
                                if (fabsf(dxc) > 2.2f && fabsf(dxc) < 10.0f && py < 48.0f) {
                                    if (rib < 1.2f) v = ramp(0.2f + 0.7f * lam, 16, 20);
                                    else if (rib > 2.6f) v = 2;
                                }
                                else if (fabsf(dxc) <= 1.0f && py < 46.0f) v = ramp(0.3f + 0.6f * lam, 16, 19); // sternum
                            }
                            if (mat == M_HEAD) {
                                const float hx = px - p.head.x, hy = py - p.head.y;
                                // brow ridge
                                if (hy > -5.0f && hy < -3.2f && fabsf(hx) < 7.0f) v = static_cast<uint8_t>(v > 5 ? v - 4 : 1);
                                // eye sockets slanting down toward the nose (angry), glowing eyes
                                for (int e = -1; e <= 1; e += 2) {
                                    const float ex = hx - e * 3.6f;
                                    const float ey = hy + 1.5f + 0.4f * ex * e;
                                    const float q = (ex * ex) / (2.9f * 2.9f) + (ey * ey) / (2.1f * 2.1f);
                                    if (q < 1.0f) v = 31;
                                    const float g2 = ex * ex + (hy + 1.3f) * (hy + 1.3f);
                                    if (g2 < 1.0f) v = 30;
                                    else if (g2 < 2.0f) v = 29;
                                    else if (q < 1.0f && g2 < 3.2f) v = 28;
                                }
                                // nostrils
                                if ((fabsf(hx) - 1.1f) * (fabsf(hx) - 1.1f) + (hy - 3.0f) * (hy - 3.0f) < 0.5f) v = 31;
                                // mouth with jagged teeth
                                const float mcy = 7.0f + 2.5f * p.mouth, mrx = 5.0f + 1.5f * p.mouth, mry = 1.6f + 3.4f * p.mouth;
                                const float mx = hx / mrx, my = (hy - mcy) / mry;
                                if (mx * mx + my * my < 1.0f) {
                                    v = 24;
                                    const float tooth = 1.0f - fabsf(fmodf(hx + 20.0f, 2.0f) - 1.0f); // 0..1 saw
                                    const float span = sqrtf(1.0f - mx * mx) * mry;
                                    const float top = mcy - span, bot = mcy + span;
                                    if (hy - top < 2.6f * tooth) v = ramp(0.35f + 0.6f * (1.0f - (hy - top) / 2.6f), 17, 23);
                                    if (bot - hy < 2.0f * tooth) v = ramp(0.3f + 0.5f * (1.0f - (bot - hy) / 2.0f), 16, 21);
                                }
                            }
                            // blood drooling from the mouth over the chin and chest
                            {
                                const float hx = px - p.head.x;
                                const float mouth_bot = p.head.y + 7.0f + 2.5f * p.mouth + 1.6f + 3.4f * p.mouth;
                                static const float kDrip[4][2] = {{-2.4f, 9}, {-0.6f, 14}, {1.6f, 7}, {3.2f, 11}};
                                for (const auto& dr : kDrip) {
                                    const float w = 0.55f + 0.25f * sinf(py * 0.7f + dr[0]);
                                    if (mat != M_CLAW && v != 24 && v < 28 && fabsf(hx - dr[0]) < w && py > mouth_bot - 2.0f && py < mouth_bot + dr[1])
                                        v = static_cast<uint8_t>(lam > 0.5f ? 27 : 26);
                                }
                            }
                        }
                        out[y * kGW + x] = v;
                    }
                }
                // dark silhouette edge + bloody claw tips
                for (int y = 0; y < kGH; ++y) {
                    for (int x = 0; x < kGW; ++x) {
                        uint8_t& v = out[y * kGW + x];
                        if (!v || v >= 28) continue;
                        const bool edge = x == 0 || y == 0 || x == kGW - 1 || y == kGH - 1 || !out[y * kGW + x - 1] || !out[y * kGW + x + 1] ||
                                          !out[(y - 1) * kGW + x] || !out[(y + 1) * kGW + x];
                        if (edge) v = v >= 16 && v < 24 ? 16 : (v < 16 ? (v > 3 ? v - 3 : 1) : v);
                    }
                }
                for (int s = 0; s < 2; ++s) {
                    float dx = p.ha[s].x - p.el[s].x, dy = p.ha[s].y - p.el[s].y;
                    const float l = sqrtf(dx * dx + dy * dy);
                    dx /= l;
                    dy /= l;
                    for (int k = -1; k <= 1; ++k) {
                        const float a = k * 0.42f, c = cosf(a), sn = sinf(a);
                        const float ux = dx * c - dy * sn, uy = dx * sn + dy * c;
                        for (float t = 6.0f; t <= 8.6f; t += 0.5f) {
                            const int x = static_cast<int>(p.ha[s].x + ux * t), y = static_cast<int>(p.ha[s].y + uy * t);
                            if (x >= 0 && y >= 0 && x < kGW && y < kGH && out[y * kGW + x]) out[y * kGW + x] = 26;
                        }
                    }
                }
            }
        }

        // ---- medkit: white case with a red cross, handle on top
        void make_medkit()
        {
            Rgb pal[32];
            pal[0] = {0, 0, 0};
            for (int i = 1; i < 16; ++i) pal[i] = lerp({34, 34, 38}, {248, 248, 242}, (i - 1) / 14.0f);
            for (int i = 16; i < 24; ++i) pal[i] = lerp({80, 0, 0}, {245, 44, 34}, (i - 16) / 7.0f);
            for (int i = 24; i < 31; ++i) pal[i] = pal[15];
            pal[31] = {10, 10, 12};
            make_lut(TEX_MEDKIT, pal);
            for (int y = 0; y < kMH; ++y) {
                for (int x = 0; x < kMW; ++x) {
                    uint8_t v = 0;
                    const float n = hashf(x, y, 91);
                    if (y >= 3 && y <= 6 && x >= 11 && x <= 20 && !(y >= 5 && x >= 13 && x <= 18)) v = y == 3 ? 6 : 4; // handle
                    if (y >= 7 && y <= 11 && x >= 2 && x <= 29) v = ramp(0.86f + 0.1f * n, 1, 15);           // lid (top face)
                    if (y >= 12 && y <= 30 && x >= 2 && x <= 29) {                                          // front face
                        float t = 0.72f - 0.012f * (y - 12) + 0.06f * (n - 0.5f);
                        if (x >= 27) t -= 0.25f; // right side in shade
                        v = ramp(t, 1, 15);
                        const float cx = x - 15.0f, cy = y - 21.0f;
                        const bool bar = (fabsf(cy) <= 2.0f && fabsf(cx) <= 7.0f) || (fabsf(cx) <= 2.0f && fabsf(cy) <= 7.0f);
                        if (bar) v = ramp(0.75f - 0.02f * cy + 0.1f * (n - 0.5f), 16, 23);
                    }
                    if (y == 12 && x >= 2 && x <= 29) v = 7;                         // lid seam
                    if (v && (x == 2 || x == 29 || y == 7 || y == 30)) v = 31;        // outline
                    if (y == 31 && x >= 3 && x <= 28) v = 31;                         // contact shadow
                    g_medkit[y * kMW + x] = v;
                }
            }
        }

        void make_textures()
        {
            Rgb pal[32];
            // Brick: rows of 8, bricks 16 wide, every other row shifted; gray mortar 0..7, brick 8..31
            for (int i = 0; i < 8; ++i) pal[i] = lerp({38, 36, 34}, {125, 118, 108}, i / 7.0f);
            for (int i = 8; i < 32; ++i) {
                const float t = (i - 8) / 23.0f;
                pal[i] = t < 0.5f ? lerp({52, 20, 14}, {140, 58, 38}, t * 2) : lerp({140, 58, 38}, {205, 112, 78}, t * 2 - 1);
            }
            make_lut(TEX_BRICK, pal);
            for (int y = 0; y < kT; ++y) {
                for (int x = 0; x < kT; ++x) {
                    const int row = y / 8, by = y % 8;
                    const int bx = (x + (row & 1) * 8) & (kT - 1);
                    const float n = fbm(x, y, 11);
                    uint8_t v;
                    if (by == 7 || bx % 16 == 15) {
                        v = ramp(0.25f + 0.6f * n, 0, 7);
                    }
                    else {
                        float t = 0.5f + 0.35f * (hashf(bx / 16, row, 3) - 0.5f) + 0.45f * (n - 0.5f) + 0.25f * (hashf(x, y, 5) - 0.5f);
                        if (by == 0) t += 0.12f;      // lit top edge
                        if (by == 6) t -= 0.15f;      // shadow above the mortar
                        if (bx % 16 == 14) t -= 0.08f;
                        v = ramp(t, 8, 31);
                    }
                    g_tex[TEX_BRICK][y * kT + x] = v;
                }
            }
            // Stone blocks 32x16 with bevels: dark joints 0..3, stone 4..31
            for (int i = 0; i < 32; ++i) pal[i] = lerp({18, 20, 24}, {170, 174, 182}, i / 31.0f);
            pal[0] = {10, 11, 13};
            make_lut(TEX_STONE, pal);
            for (int y = 0; y < kT; ++y) {
                for (int x = 0; x < kT; ++x) {
                    const int row = y / 16, by = y % 16;
                    const int bx = (x + (row & 1) * 16) & (kT - 1), cx = bx % 32;
                    const float n = fbm(x, y, 23);
                    uint8_t v;
                    if (by == 15 || cx == 31) {
                        v = ramp(n * 0.5f, 0, 3);
                    }
                    else {
                        float t = 0.42f + 0.18f * (hashf(bx / 32, row, 7) - 0.5f) + 0.5f * (n - 0.5f) + 0.12f * (hashf(x, y, 9) - 0.5f);
                        if (by == 0 || cx == 0) t += 0.2f;
                        if (by == 14 || cx == 30) t -= 0.2f;
                        if (fabsf(vnoise(x, y, 8, 31) - 0.5f) < 0.025f) t -= 0.25f; // hairline cracks
                        v = ramp(t, 4, 31);
                    }
                    g_tex[TEX_STONE][y * kT + x] = v;
                }
            }
            // Floor: worn stone tiles 32x32 with grout
            for (int i = 0; i < 32; ++i) pal[i] = lerp({16, 14, 12}, {128, 114, 96}, i / 31.0f);
            make_lut(TEX_FLOOR, pal);
            for (int y = 0; y < kT; ++y) {
                for (int x = 0; x < kT; ++x) {
                    const int tx = x % 32, ty = y % 32;
                    const float n = fbm(x, y, 41);
                    uint8_t v;
                    if (tx < 1 || ty < 1) {
                        v = ramp(n * 0.6f, 0, 4);
                    }
                    else {
                        float t = 0.45f + 0.15f * (hashf(x / 32, y / 32, 13) - 0.5f) + 0.55f * (n - 0.5f) + 0.15f * (hashf(x, y, 17) - 0.5f);
                        if (tx == 1 || ty == 1) t += 0.12f;
                        if (tx == 31 || ty == 31) t -= 0.12f;
                        v = ramp(t, 5, 31);
                    }
                    g_tex[TEX_FLOOR][y * kT + x] = v;
                }
            }
            // Ceiling: dark panels 32x32, a warm lamp in one panel of four (28..31)
            for (int i = 0; i < 28; ++i) pal[i] = lerp({10, 10, 12}, {84, 84, 92}, i / 27.0f);
            for (int i = 28; i < 32; ++i) pal[i] = lerp({170, 140, 90}, {255, 244, 210}, (i - 28) / 3.0f);
            make_lut(TEX_CEIL, pal);
            for (int y = 0; y < kT; ++y) {
                for (int x = 0; x < kT; ++x) {
                    const int px = x % 32, py = y % 32;
                    const float n = fbm(x, y, 53);
                    uint8_t v;
                    const float lx = px - 15.5f, ly = py - 15.5f;
                    const float lr = sqrtf(lx * lx + ly * ly);
                    if (x < 32 && y < 32 && lr < 6.0f) {
                        v = ramp(1.0f - lr / 6.0f, 28, 31);
                    }
                    else if (px == 0 || py == 0) {
                        v = 1;
                    }
                    else {
                        float t = 0.35f + 0.4f * (n - 0.5f);
                        if (px == 1 || py == 1) t += 0.15f;
                        if (x < 32 && y < 32 && lr < 9.0f) t += 0.35f * (1.0f - (lr - 6.0f) / 3.0f); // lamp rim
                        v = ramp(t, 2, 27);
                    }
                    g_tex[TEX_CEIL][y * kT + x] = v;
                }
            }
            make_ghoul();
            make_medkit();
            g_tex_ready = true;
        }

        // ------------------------------------------------------------------ frame state
        constexpr int kHor = 120; // horizon row
        games::View g_v;
        uint32_t g_now = 0;
        float g_focal = 207.0f; // px per unit at depth 1
        float g_dx, g_dy;       // view direction
        // per column
        float g_rdx[kW], g_rdy[kW], g_zd[kW];
        int16_t g_top[kW], g_bot[kW];
        int32_t g_v0[kW], g_vstep[kW];
        uint8_t g_cshade[kW], g_ctex[kW], g_cu[kW];
        // per row (floor / ceiling)
        float g_rowd[kH];
        uint8_t g_rshade[kH];

        enum SprKind : uint8_t { SPR_GHOUL, SPR_DYING, SPR_PACK };
        struct Spr {
            float depth, sx;
            uint8_t kind, idx, shade;
        };
        Spr g_spr[games::View::kMaxEnemies + games::View::kMaxPacks];
        int g_nspr = 0;

        // Floor y of a point at `depth`, sprite height in px of `h` world units
        inline float floor_y(float depth) { return kHor + g_focal * 0.5f / depth; }

        // Torch-like falloff, darker for walls facing sideways; the muzzle flash lights the scene
        uint8_t shade_at(float d, float side_k)
        {
            float b = 1.18f / (1.0f + 0.2f * d + 0.05f * d * d);
            if (g_v.flash) b += g_v.flash * 0.14f / (1.0f + 0.4f * d);
            const int s = static_cast<int>(b * side_k * 24.0f + 0.5f);
            return static_cast<uint8_t>(s < 0 ? 0 : (s > kShades - 1 ? kShades - 1 : s));
        }

        bool is_wall(int mx, int my)
        {
            if (mx < 0 || my < 0 || mx >= g_v.map_w || my >= g_v.map_h) return true;
            return g_v.map[my][mx] == '#';
        }

        void cast_rays()
        {
            const float half = tanf(g_v.fov * 0.5f);
            g_focal = (kW * 0.5f) / half;
            g_dx = cosf(g_v.ang);
            g_dy = sinf(g_v.ang);
            const float plx = -g_dy, ply = g_dx; // camera plane (unit = focal)
            for (int x = 0; x < kW; ++x) {
                const float cam = (x + 0.5f - kW * 0.5f) / g_focal;
                const float rdx = g_dx + plx * cam, rdy = g_dy + ply * cam;
                g_rdx[x] = rdx;
                g_rdy[x] = rdy;
                int mx = static_cast<int>(g_v.px), my = static_cast<int>(g_v.py);
                const float ddx = fabsf(1.0f / (rdx == 0.0f ? 1e-6f : rdx)), ddy = fabsf(1.0f / (rdy == 0.0f ? 1e-6f : rdy));
                int sx, sy;
                float sdx, sdy;
                if (rdx < 0) { sx = -1; sdx = (g_v.px - mx) * ddx; }
                else { sx = 1; sdx = (mx + 1.0f - g_v.px) * ddx; }
                if (rdy < 0) { sy = -1; sdy = (g_v.py - my) * ddy; }
                else { sy = 1; sdy = (my + 1.0f - g_v.py) * ddy; }
                int side = 0;
                for (int n = 0; n < 64; ++n) {
                    if (sdx < sdy) { sdx += ddx; mx += sx; side = 0; }
                    else { sdy += ddy; my += sy; side = 1; }
                    if (is_wall(mx, my)) break;
                }
                float d = side == 0 ? sdx - ddx : sdy - ddy;
                if (d < 0.02f) d = 0.02f;
                g_zd[x] = d;
                float hit = side == 0 ? g_v.py + d * rdy : g_v.px + d * rdx;
                hit -= floorf(hit);
                int u = static_cast<int>(hit * kT);
                if ((side == 0 && rdx > 0) || (side == 1 && rdy < 0)) u = kT - 1 - u;
                g_cu[x] = static_cast<uint8_t>(u & (kT - 1));
                g_ctex[x] = (hash3(mx, my, 99) % 5 == 0 || mx == 0 || my == 0 || mx == g_v.map_w - 1 || my == g_v.map_h - 1) ? TEX_STONE : TEX_BRICK;
                g_cshade[x] = shade_at(d, side ? 0.72f : 1.0f);
                const float h = g_focal / d;
                const float top = kHor - h * 0.5f;
                g_top[x] = static_cast<int16_t>(clampf(ceilf(top - 0.5f), 0, kH));
                g_bot[x] = static_cast<int16_t>(clampf(ceilf(top + h - 0.5f), 0, kH));
                const float vs = kT / h;
                g_vstep[x] = static_cast<int32_t>(vs * 65536.0f);
                g_v0[x] = static_cast<int32_t>((0.5f - top) * vs * 65536.0f);
            }
            for (int y = 0; y < kH; ++y) {
                const float dy = fabsf(y + 0.5f - kHor);
                const float d = g_focal * 0.5f / (dy < 0.5f ? 0.5f : dy);
                g_rowd[y] = d;
                g_rshade[y] = shade_at(d, y < kHor ? 0.8f : 0.9f);
            }
        }

        bool project(float wx, float wy, float& depth, float& sx)
        {
            const float ex = wx - g_v.px, ey = wy - g_v.py;
            depth = ex * g_dx + ey * g_dy;
            if (depth < 0.15f) return false;
            sx = kW * 0.5f + g_focal * (-ex * g_dy + ey * g_dx) / depth;
            return true;
        }

        void place_sprites()
        {
            g_nspr = 0;
            for (int i = 0; i < games::View::kMaxEnemies; ++i) {
                const games::View::Enemy& e = g_v.en[i];
                if (!e.alive && !e.gib) continue;
                Spr& s = g_spr[g_nspr];
                if (!project(e.x, e.y, s.depth, s.sx)) continue;
                s.kind = e.alive ? SPR_GHOUL : SPR_DYING;
                s.idx = static_cast<uint8_t>(i);
                int sh = shade_at(s.depth, 1.0f);
                if (e.hurt & 1) sh = min(kShades - 1, sh + 8);
                s.shade = static_cast<uint8_t>(sh);
                ++g_nspr;
            }
            for (int i = 0; i < games::View::kMaxPacks; ++i) {
                const games::View::Pack& p = g_v.packs[i];
                if (!p.active) continue;
                Spr& s = g_spr[g_nspr];
                if (!project(p.x, p.y, s.depth, s.sx)) continue;
                s.kind = SPR_PACK;
                s.idx = static_cast<uint8_t>(i);
                s.shade = shade_at(s.depth, 1.0f);
                ++g_nspr;
            }
            // far to near
            for (int a = 1; a < g_nspr; ++a) {
                for (int b = a; b > 0 && g_spr[b].depth > g_spr[b - 1].depth; --b) {
                    const Spr t = g_spr[b];
                    g_spr[b] = g_spr[b - 1];
                    g_spr[b - 1] = t;
                }
            }
        }

        // Ghoul frame + mirror for an enemy, and its on-screen box
        struct GhoulLook {
            uint8_t frame;
            bool mirror;
            float left, top, w, h;
        };

        GhoulLook ghoul_look(const Spr& s)
        {
            const games::View::Enemy& e = g_v.en[s.idx];
            GhoulLook g;
            g.mirror = false;
            float hw = 0.95f; // height in world units (walls are 1)
            float bob = 0.0f, squash = 1.0f;
            if (s.kind == SPR_DYING) {
                g.frame = GF_PAIN;
                const float t = 1.0f - e.gib / 10.0f;
                squash = 1.0f - 0.85f * t * t; // collapses into the floor, keeps its width
            }
            else if (e.hurt) g.frame = GF_PAIN;
            else if (e.attack) {
                g.frame = GF_ATTACK;
                hw *= 1.0f + 0.012f * e.attack; // lunges at the player
            }
            else {
                const int ph = static_cast<int>(e.stride * 2.6f + s.idx) & 3;
                g.frame = (ph & 1) ? GF_STAND : GF_WALK;
                g.mirror = ph == 2;
                bob = (ph & 1) ? 0.0f : 0.018f;
                bob += 0.006f * sinf(g_now * 0.003f + s.idx * 2.1f); // breathing
            }
            g.h = g_focal * hw / s.depth;
            g.w = g.h * kGW / kGH;
            g.h *= squash;
            g.top = floor_y(s.depth) - g.h - g_focal * bob / s.depth;
            g.left = s.sx - g.w * 0.5f;
            return g;
        }

        // ------------------------------------------------------------------ band drawing
        // Floor / ceiling row by row (texel position stepped in 16.16 fixed point), then the
        // wall columns on top
        void __not_in_flash_func(draw_world)(uint16_t* buf, int y0, int y1)
        {
            const float plx = -g_dy, ply = g_dx;
            const float cam0 = (0.5f - kW * 0.5f) / g_focal;
            for (int y = y0; y < y1; ++y) {
                const bool ceil = y < kHor;
                const uint8_t* const t = g_tex[ceil ? TEX_CEIL : TEX_FLOOR];
                const uint16_t* const lut = g_lut[ceil ? TEX_CEIL : TEX_FLOOR][g_rshade[y]];
                const float d = g_rowd[y] * kT * 65536.0f;
                int32_t fx = static_cast<int32_t>(g_v.px * kT * 65536.0f + d * (g_dx + plx * cam0));
                int32_t fy = static_cast<int32_t>(g_v.py * kT * 65536.0f + d * (g_dy + ply * cam0));
                const int32_t sx = static_cast<int32_t>(d * plx / g_focal), sy = static_cast<int32_t>(d * ply / g_focal);
                uint16_t* p = buf + (y - y0) * kW;
                for (int x = 0; x < kW; ++x, fx += sx, fy += sy) {
                    p[x] = lut[t[(((fy >> 16) & (kT - 1)) << 6) | ((fx >> 16) & (kT - 1))]];
                }
            }
            for (int x = 0; x < kW; ++x) {
                const int ya = max(y0, static_cast<int>(g_top[x])), yb = min(y1, static_cast<int>(g_bot[x]));
                if (ya >= yb) continue;
                const uint8_t* col = g_tex[g_ctex[x]] + g_cu[x];
                const uint16_t* lut = g_lut[g_ctex[x]][g_cshade[x]];
                const int32_t vs = g_vstep[x];
                int32_t v = g_v0[x] + ya * vs;
                uint16_t* p = buf + (ya - y0) * kW + x;
                for (int y = ya; y < yb; ++y, p += kW, v += vs) *p = lut[col[((v >> 16) & (kT - 1)) << 6]];
            }
        }

        inline uint16_t darken(uint16_t c, uint32_t keep) { return blend(0, c, keep); } // keep 0..32

        // Shadows under the ghouls, blood pools where they died
        void draw_floor_marks(uint16_t* buf, int y0, int y1)
        {
            for (int i = 0; i < games::View::kMaxEnemies; ++i) {
                const games::View::Enemy& e = g_v.en[i];
                if (!e.alive && !e.corpse) continue;
                float depth, sx;
                if (!project(e.x, e.y, depth, sx)) continue;
                const float fy = floor_y(depth);
                if (e.alive) {
                    const float rx = g_focal * 0.26f / depth, ry = rx * 0.5f / depth + 0.8f;
                    const int ya = max(y0, static_cast<int>(fy - ry)), yb = min(y1, static_cast<int>(fy + ry) + 1);
                    const int xa = max(0, static_cast<int>(sx - rx)), xb = min(kW, static_cast<int>(sx + rx) + 1);
                    for (int y = ya; y < yb; ++y) {
                        const float qy = (y + 0.5f - fy) / ry;
                        for (int x = xa; x < xb; ++x) {
                            if (g_zd[x] < depth) continue;
                            const float qx = (x + 0.5f - sx) / rx;
                            const float q = qx * qx + qy * qy;
                            if (q >= 1.0f) continue;
                            uint16_t& p = buf[(y - y0) * kW + x];
                            p = darken(p, static_cast<uint32_t>(32.0f - 20.0f * (1.0f - q)));
                        }
                    }
                    continue;
                }
                // pool: spreads while the body falls, ragged edge, darkens with distance
                const float grow = e.gib ? 0.35f + 0.65f * (1.0f - e.gib / 10.0f) : 1.0f;
                const float rx = g_focal * 0.36f * grow / depth, ry = rx * 0.5f / depth + 0.6f;
                const int ya = max(y0, static_cast<int>(fy - ry * 1.2f)), yb = min(y1, static_cast<int>(fy + ry * 1.2f) + 1);
                const int xa = max(0, static_cast<int>(sx - rx * 1.2f)), xb = min(kW, static_cast<int>(sx + rx * 1.2f) + 1);
                const uint8_t sh = shade_at(depth, 1.0f);
                const uint16_t dark = g_lut[TEX_GHOUL][sh][25], wet = g_lut[TEX_GHOUL][sh][26];
                // Ragged edge (squared radius) per direction, indexed by the "diamond angle"
                // qy / (|qx| + |qy|) mapped to 0..4 - no trig per pixel (a pool can fill the screen)
                constexpr int kEdgeN = 32;
                float edge2[kEdgeN + 1];
                for (int k = 0; k <= kEdgeN; ++k) {
                    const float da = k * 4.0f / kEdgeN;
                    float vx, vy;
                    if (da < 1.0f) { vx = 1.0f - da; vy = da; }
                    else if (da < 2.0f) { vx = 1.0f - da; vy = 2.0f - da; }
                    else if (da < 3.0f) { vx = da - 3.0f; vy = 2.0f - da; }
                    else { vx = da - 3.0f; vy = da - 4.0f; }
                    const float a = atan2f(vy, vx);
                    const float e = 0.95f + 0.22f * sinf(a * 3.0f + i) + 0.12f * sinf(a * 7.0f + i * 2.0f);
                    edge2[k] = e * e;
                }
                for (int y = ya; y < yb; ++y) {
                    const float qy = (y + 0.5f - fy) / ry;
                    for (int x = xa; x < xb; ++x) {
                        if (g_zd[x] < depth) continue;
                        const float qx = (x + 0.5f - sx) / rx;
                        const float q = qx * qx + qy * qy;
                        if (q >= 1.5f) continue;
                        const float ax = fabsf(qx), ay = fabsf(qy);
                        const float sum = ax + ay;
                        float da = sum > 1e-6f ? ay / sum : 0.0f; // 0..1 in the first quadrant
                        if (qx < 0.0f) da = 2.0f - da;
                        if (qy < 0.0f) da = 4.0f - da;
                        const float fi = da * (kEdgeN / 4.0f);
                        const int k = min(kEdgeN - 1, static_cast<int>(fi));
                        const float e2 = edge2[k] + (edge2[k + 1] - edge2[k]) * (fi - k);
                        const float dq = e2 - q;
                        if (dq <= 0.0f) continue;
                        uint16_t& p = buf[(y - y0) * kW + x];
                        const uint16_t c = q < 0.25f * e2 ? wet : dark;
                        p = blend(p, c, static_cast<uint32_t>(clampf(dq * 4.0f, 0.0f, 0.85f) * 32.0f));
                    }
                }
            }
        }

        void __not_in_flash_func(draw_tex_sprite)(uint16_t* buf, int y0, int y1, const uint8_t* tex, int tw, int th, const uint16_t* lut,
                                                    float left, float top, float w, float h, float depth, bool mirror)
        {
            const int ya = max(y0, static_cast<int>(floorf(top))), yb = min(y1, static_cast<int>(ceilf(top + h)));
            const int xa = max(0, static_cast<int>(floorf(left))), xb = min(kW, static_cast<int>(ceilf(left + w)));
            if (ya >= yb || xa >= xb) return;
            const float sx = tw / w, sy = th / h;
            for (int y = ya; y < yb; ++y) {
                const int ty = static_cast<int>((y + 0.5f - top) * sy);
                if (ty < 0 || ty >= th) continue;
                const uint8_t* trow = tex + ty * tw;
                uint16_t* row = buf + (y - y0) * kW;
                for (int x = xa; x < xb; ++x) {
                    if (g_zd[x] < depth) continue;
                    int tx = static_cast<int>((x + 0.5f - left) * sx);
                    if (tx < 0 || tx >= tw) continue;
                    if (mirror) tx = tw - 1 - tx;
                    const uint8_t i = trow[tx];
                    if (i) row[x] = lut[i];
                }
            }
        }

        // Additive glow (muzzle flash, eyes, medkits)
        void glow(uint16_t* buf, int y0, int y1, float cx, float cy, float r, uint8_t cr, uint8_t cg, uint8_t cb);

        void draw_sprites(uint16_t* buf, int y0, int y1)
        {
            for (int k = 0; k < g_nspr; ++k) {
                const Spr& s = g_spr[k];
                if (s.kind == SPR_PACK) {
                    const float w = g_focal * 0.2f / s.depth, h = w * kMH / kMW;
                    const float fy = floor_y(s.depth);
                    const int cx = static_cast<int>(s.sx);
                    if (cx >= 0 && cx < kW && g_zd[cx] >= s.depth) {
                        const float pulse = 0.55f + 0.45f * sinf(g_now * 0.005f + s.idx * 2.0f);
                        glow(buf, y0, y1, s.sx, fy - h * 0.3f, w * 1.1f, static_cast<uint8_t>(110 * pulse), static_cast<uint8_t>(30 * pulse), static_cast<uint8_t>(26 * pulse));
                    }
                    draw_tex_sprite(buf, y0, y1, g_medkit, kMW, kMH, g_lut[TEX_MEDKIT][s.shade], s.sx - w * 0.5f, fy - h, w, h, s.depth, false);
                    continue;
                }
                const GhoulLook g = ghoul_look(s);
                const uint16_t* lut = g_lut[TEX_GHOUL][s.shade];
                draw_tex_sprite(buf, y0, y1, g_ghoul[g.frame], kGW, kGH, lut, g.left, g.top, g.w, g.h, s.depth, g.mirror);
                if (s.kind == SPR_DYING) {
                    // blood and flesh chunks fly apart and drop
                    const float t = 1.0f - g_v.en[s.idx].gib / 10.0f;
                    const float r = g.w * 0.45f, cyy = g.top + g.h * 0.3f;
                    const int cx = static_cast<int>(s.sx);
                    if (cx < 0 || cx >= kW || g_zd[cx] < s.depth) continue;
                    for (int j = 0; j < 11; ++j) {
                        const float a = j * 0.571f + s.idx;
                        const float sp = 0.6f + 0.4f * ((j * 37 + s.idx * 11) % 10) / 10.0f;
                        const float bx = s.sx + cosf(a) * r * 1.8f * t * sp;
                        const float by = cyy + sinf(a) * r * 1.2f * t * sp + r * 2.2f * t * t;
                        const float br = r * (0.2f - 0.12f * t) * sp;
                        const uint16_t c = lut[j % 3 == 0 ? 8 : (j % 3 == 1 ? 27 : 26)];
                        if (br > 0.4f && band_hits(static_cast<int>(by - br) - 1, static_cast<int>(by + br) + 1)) disc(bx, by, br, c);
                    }
                    continue;
                }
                // eyes glow into the dark around them
                if (g.frame == GF_PAIN) continue;
                const float ex0 = g_eye_x[g.frame], ey = g.top + (g_eye_y[g.frame] - 1.3f) * g.h / kGH;
                const float gr = max(2.5f, g.w * 0.085f);
                for (int e = -1; e <= 1; e += 2) {
                    float tx = ex0 + e * 3.6f;
                    if (g.mirror) tx = kGW - tx;
                    const float ex = g.left + tx * g.w / kGW;
                    const int ix = static_cast<int>(ex);
                    if (ix < 0 || ix >= kW || g_zd[ix] < s.depth) continue;
                    glow(buf, y0, y1, ex, ey, gr, 170, 40, 0);
                }
            }
        }

        // Pistol in a gloved right hand, cut from the user's reference screenshot
        // (tools/gen_round_gun.py -> round_doom_gun.inc, RGB565 + alpha in flash)
#include "round_doom_gun.inc"

        // Weapon bob (walking) and recoil (firing), in screen pixels
        void gun_offset(int& ox, int& oy)
        {
            const float w = g_v.walk * 7.0f;
            ox = static_cast<int>(lroundf(5.0f * sinf(w)));
            oy = static_cast<int>(lroundf(4.0f * fabsf(cosf(w)) + g_v.flash * 4.0f));
        }

        void __not_in_flash_func(draw_weapon)(uint16_t* buf, int y0, int y1)
        {
            int ox, oy;
            gun_offset(ox, oy);
            const int gy0 = kGunY + oy;
            const int ya = max(y0, gy0), yb = min(y1, gy0 + kGunH);
            for (int y = ya; y < yb; ++y) {
                const int si = (y - gy0) * kGunW;
                uint16_t* row = buf + (y - y0) * kW;
                for (int i = 0; i < kGunW; ++i) {
                    const uint32_t a = kGunAlpha[si + i];
                    if (!a) continue;
                    const int x = kGunX + ox + i;
                    if (x < 0 || x >= kW) continue;
                    const uint16_t c = kGunPix[si + i];
                    row[x] = a >= 250 ? c : blend(row[x], c, (a * 32 + 128) >> 8);
                }
            }
        }

        void glow(uint16_t* buf, int y0, int y1, float cx, float cy, float r, uint8_t cr, uint8_t cg, uint8_t cb)
        {
            const int ya = max(y0, static_cast<int>(cy - r)), yb = min(y1, static_cast<int>(cy + r) + 1);
            const int xa = max(0, static_cast<int>(cx - r)), xb = min(kW, static_cast<int>(cx + r) + 1);
            for (int y = ya; y < yb; ++y) {
                for (int x = xa; x < xb; ++x) {
                    const float dx = (x + 0.5f - cx) / r, dy = (y + 0.5f - cy) / r;
                    float f = 1.0f - (dx * dx + dy * dy);
                    if (f <= 0.0f) continue;
                    f *= f;
                    uint16_t& p = buf[(y - y0) * kW + x];
                    const int r5 = min(31, (p >> 11) + static_cast<int>(cr * f) / 8);
                    const int g6 = min(63, ((p >> 5) & 63) + static_cast<int>(cg * f) / 4);
                    const int b5 = min(31, (p & 31) + static_cast<int>(cb * f) / 8);
                    p = static_cast<uint16_t>((r5 << 11) | (g6 << 5) | b5);
                }
            }
        }

        void draw_hud()
        {
            if (g_v.phase == games::View::READY) return;
            // Health: a quarter of the rim centered at the bottom (135..225 deg), filled from the
            // lower left toward the lower right
            const float h = clampf(g_v.health / 100.0f, 0.0f, 1.0f);
            const uint16_t hc = h > 0.5f ? kGood : (h > 0.25f ? kAmber : kBad);
            arc_round(kCx, kCy, 107, 114, 135, 225, rgb(40, 18, 18));
            if (h > 0.0f) arc_round(kCx, kCy, 107, 114, 225 - 90.0f * h, 225, hc);
            if (band_hits(0, 50)) {
                char buf[16];
                snprintf(buf, sizeof(buf), "%lu", static_cast<unsigned long>(g_v.score));
                text_c(u8g2_font_9x15_t_cyrillic, buf, 121, 33, rgb(0, 0, 0), 14);
                text_c(u8g2_font_9x15_t_cyrillic, buf, 120, 32, kWhite, 14);
                snprintf(buf, sizeof(buf), g_v.lang ? "Wave %u" : "Хвиля %u", g_v.level + 1);
                text_c(u8g2_font_7x13_t_cyrillic, buf, 120, 46, rgb(200, 170, 120), 12);
            }
            // Crosshair
            if (band_hits(110, 130)) {
                const uint16_t c = rgb(230, 230, 230);
                for (int k = 4; k <= 7; ++k) {
                    plot(120 + k, 120, c, 0.7f);
                    plot(119 - k, 120, c, 0.7f);
                    plot(120, 120 + k, c, 0.7f);
                    plot(120, 119 - k, c, 0.7f);
                }
            }
        }

        void dim(uint16_t* buf, int rows, uint32_t keep)
        {
            for (int i = 0; i < rows * kW; ++i) buf[i] = darken(buf[i], keep);
        }

        void tint(uint16_t* buf, int rows, uint16_t c, uint32_t a)
        {
            for (int i = 0; i < rows * kW; ++i) buf[i] = blend(buf[i], c, a);
        }

        void draw_overlay()
        {
            const bool uk = g_v.lang == 0;
            char buf[40];
            switch (g_v.phase) {
                case games::View::READY: {
                    text_c(u8g2_font_logisoso32_tr, "DOOM", 122, 92, rgb(60, 0, 0), 34);
                    text_c(u8g2_font_logisoso32_tr, "DOOM", 120, 90, rgb(220, 40, 24), 34);
                    text_c(u8g2_font_7x13_t_cyrillic, uk ? "Вперед/назад: хід" : "Fwd/back: walk", 120, 118, kWhite, 12);
                    text_c(u8g2_font_7x13_t_cyrillic, uk ? "Вліво/вправо: огляд" : "Left/right: turn", 120, 134, kWhite, 12);
                    text_c(u8g2_font_7x13_t_cyrillic, uk ? "Ліва кнопка: постріл" : "Left button: shoot", 120, 150, kWhite, 12);
                    text_c(u8g2_font_9x15_t_cyrillic, uk ? "Л: старт   П: вихід" : "L: start   R: exit", 120, 176, kAccent, 14);
                    if (g_v.best) {
                        snprintf(buf, sizeof(buf), uk ? "Рекорд: %lu" : "Best: %lu", static_cast<unsigned long>(g_v.best));
                        text_c(u8g2_font_7x13_t_cyrillic, buf, 120, 196, kGray, 12);
                    }
                    break;
                }
                case games::View::PAUSED:
                    text_c(u8g2_font_10x20_t_cyrillic, uk ? "Пауза" : "Paused", 120, 118, kWhite, 18);
                    text_c(u8g2_font_9x15_t_cyrillic, uk ? "Л: далі   П: вихід" : "L: resume   R: exit", 120, 144, kAccent, 14);
                    break;
                case games::View::OVER:
                    text_c(u8g2_font_10x20_t_cyrillic, uk ? "Гру закінчено" : "Game over", 120, 98, rgb(235, 60, 50), 18);
                    snprintf(buf, sizeof(buf), uk ? "Рахунок: %lu" : "Score: %lu", static_cast<unsigned long>(g_v.score));
                    text_c(u8g2_font_9x15_t_cyrillic, buf, 120, 124, kWhite, 14);
                    if (g_v.new_best) snprintf(buf, sizeof(buf), "%s", uk ? "Новий рекорд!" : "New record!");
                    else snprintf(buf, sizeof(buf), uk ? "Рекорд: %lu" : "Best: %lu", static_cast<unsigned long>(g_v.best));
                    text_c(u8g2_font_7x13_t_cyrillic, buf, 120, 144, g_v.new_best ? kAmber : kGray, 12);
                    text_c(u8g2_font_9x15_t_cyrillic, uk ? "Л: знову   П: вихід" : "L: again   R: exit", 120, 170, kAccent, 14);
                    break;
                default: break;
            }
        }
    } // namespace

    void begin_frame(uint32_t now, int force_phase)
    {
        if (!g_tex_ready) make_textures();
        games::view(g_v);
        if (force_phase >= 0) g_v.phase = static_cast<uint8_t>(force_phase);
        g_now = now;
        cast_rays();
        place_sprites();
    }

    void render()
    {
        uint16_t* const buf = band_buffer();
        const int y0 = band_y0(), y1 = band_y1();
        draw_world(buf, y0, y1);
        draw_floor_marks(buf, y0, y1);
        draw_sprites(buf, y0, y1);
        if (g_v.phase != games::View::READY) {
            draw_weapon(buf, y0, y1);
            if (g_v.flash) {
                int ox, oy;
                gun_offset(ox, oy);
                const float cx = kGunMuzzleX + ox - 3.0f, cy = kGunMuzzleY + oy - 6.0f;
                glow(buf, y0, y1, cx, cy, 30.0f, 255, 150, 40);
                glow(buf, y0, y1, cx, cy, 10.0f, 255, 255, 200);
            }
        }
        if (g_v.hurt_flash) tint(buf, y1 - y0, rgb(200, 0, 0), 10);
        if (g_v.heal_flash) tint(buf, y1 - y0, rgb(40, 230, 90), 2u * g_v.heal_flash);
        if (g_v.phase != games::View::PLAYING) dim(buf, y1 - y0, g_v.phase == games::View::OVER ? 9 : 11);
        draw_hud();
        draw_overlay();
        // menu / power iris: nothing outside the visible disc
        const float clip = clip_radius();
        if (clip < 200.0f) {
            for (int y = y0; y < y1; ++y) {
                const float dy = y + 0.5f - kCy;
                const float h2 = clip * clip - dy * dy;
                const int hw = h2 > 0.0f ? static_cast<int>(sqrtf(h2)) : -1;
                uint16_t* row = buf + (y - y0) * kW;
                for (int x = 0; x < kW; ++x) {
                    if (hw < 0 || fabsf(x + 0.5f - kCx) > hw) row[x] = 0;
                }
            }
        }
    }
} // namespace round_doom

#endif
