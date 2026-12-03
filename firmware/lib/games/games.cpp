#include "games.h"

#include <LittleFS.h>
#include <U8g2lib.h>
#include <math.h>

namespace games {
    namespace {
        U8G2* g = nullptr;
        uint8_t g_lang = 0;
        uint8_t g_id = 0;

        enum Phase : uint8_t {
            READY,   // title + controls, left = start
            PLAYING,
            PAUSED,
            OVER,
        };
        Phase g_phase = READY;
        uint32_t g_score = 0;
        uint32_t g_best[GAME_COUNT] = {0};
        bool g_new_best = false;
        uint32_t g_over_ms = 0;
        uint32_t g_next_frame_ms = 0;
        bool g_left_latch = false; // left press seen since the last game frame
        uint32_t g_seq = 0;        // games::seq()

        constexpr uint32_t kFrameMs = 33; // ~30 fps (a full frame is ~25 ms of I2C)
        const uint8_t* const kFontText = u8g2_font_6x12_t_cyrillic;
        const uint8_t* const kFontTitle = u8g2_font_7x13_t_cyrillic;
        const uint8_t* const kFontHud = u8g2_font_5x7_tr;
        const uint8_t* const kFontTiny = u8g2_font_4x6_tr;
        constexpr const char* kScoreFile = "/doom.bin"; // uint32 best score of the maze shooter
        // Older multi-game files; the maze shooter was slot 1 in both
        constexpr const char* kOldScoreFiles[] = {"/scores.bin", "/games.bin"};

        bool uk()
        {
            return g_lang == 0;
        }

        void save_best()
        {
            File f = LittleFS.open(kScoreFile, "w");
            if (f) {
                f.write(reinterpret_cast<const uint8_t*>(g_best), sizeof(g_best));
                f.close();
            }
        }

        void load_best()
        {
            File f = LittleFS.open(kScoreFile, "r");
            if (f) {
                f.read(reinterpret_cast<uint8_t*>(g_best), sizeof(g_best));
                f.close();
                return;
            }
            // One-time migration: keep the maze shooter's score (slot 1), drop the old files
            static_assert(GAME_COUNT == 1, "update the score migration");
            bool migrated = false;
            for (const char* name : kOldScoreFiles) {
                File old = LittleFS.open(name, "r");
                if (!old) {
                    continue;
                }
                uint32_t v[6] = {0};
                old.read(reinterpret_cast<uint8_t*>(v), sizeof(v)); // may be shorter: rest stays 0
                old.close();
                if (!migrated && v[1] > g_best[GAME_MAZE]) {
                    g_best[GAME_MAZE] = v[1];
                }
                migrated = true;
                LittleFS.remove(name);
            }
            if (migrated) {
                save_best();
            }
        }

        void game_over(uint32_t now)
        {
            g_phase = OVER;
            g_over_ms = now;
            g_new_best = g_score > g_best[g_id];
            if (g_new_best) {
                g_best[g_id] = g_score;
                save_best();
            }
        }

        // Knob -> -1 / 0 / +1 steps with auto repeat while held
        struct Repeat {
            int8_t dir = 0;
            uint32_t next_ms = 0;
        };

        int8_t knob_step(Repeat& r, float v, uint32_t now, float threshold, uint32_t delay_ms, uint32_t rate_ms)
        {
            const int8_t d = v > threshold ? 1 : (v < -threshold ? -1 : 0);
            if (d == 0) {
                r.dir = 0;
                return 0;
            }
            if (d != r.dir) {
                r.dir = d;
                r.next_ms = now + delay_ms;
                return d;
            }
            if (static_cast<int32_t>(now - r.next_ms) >= 0) {
                r.next_ms = now + rate_ms;
                return d;
            }
            return 0;
        }

        // Edge on a knob direction (push past `on`, re-armed below `off`)
        struct Edge {
            bool armed = true;
        };

        bool knob_edge(Edge& e, float v, float on = 0.6f, float off = 0.3f)
        {
            if (v < off) {
                e.armed = true;
                return false;
            }
            if (e.armed && v > on) {
                e.armed = false;
                return true;
            }
            return false;
        }

        float clampf(float v, float lo, float hi)
        {
            return v < lo ? lo : (v > hi ? hi : v);
        }

        void draw_number(int x, int y, uint32_t v, bool right_align = false)
        {
            char buf[12];
            snprintf(buf, sizeof(buf), "%lu", static_cast<unsigned long>(v));
            g->drawStr(right_align ? x - g->getStrWidth(buf) : x, y, buf);
        }

        void centered(const char* text, int baseline)
        {
            g->drawUTF8((128 - g->getUTF8Width(text)) / 2, baseline, text);
        }

        // Framed box in the middle of the screen, cleared inside
        void dialog(int w, int h)
        {
            const int x = (128 - w) / 2;
            const int y = (64 - h) / 2;
            g->setDrawColor(0);
            g->drawBox(x - 1, y - 1, w + 2, h + 2);
            g->setDrawColor(1);
            g->drawFrame(x, y, w, h);
        }

        // ================= Maze (3D raycaster) =================
        namespace maze {
            constexpr int MW = 16, MH = 16;
            const char* const kMap[MH] = {
                "################",
                "#......#.......#",
                "#.##...#..###..#",
                "#.#....#....#..#",
                "#.#..###....#..#",
                "#..............#",
                "####..#..#######",
                "#.....#........#",
                "#.##..#..##.##.#",
                "#..#.....#...#.#",
                "#..####..#.#.#.#",
                "#........#.#...#",
                "###.###..#.###.#",
                "#.....#........#",
                "#.....#..#.....#",
                "################",
            };
            constexpr int VH = 56;          // view height (HUD below)
            constexpr float kFov = 1.05f;   // ~60 degrees
            constexpr int kMaxEnemies = 8;
            struct Enemy {
                float x, y;
                int8_t hp;
                bool alive;
                uint8_t hurt; // frames of hit flash
                uint32_t next_attack_ms;
                uint8_t gib;    // burst frames after death (color renderer only)
                bool corpse;    // died in this wave
                float stride;   // distance walked (walk animation)
                uint8_t attack; // claw swing frames
            };
            Enemy en[kMaxEnemies];
            // Health packs: lie on random floor cells, +25 health when walked over (not at 100)
            constexpr int kMaxPacks = 3;
            constexpr int kPackHeal = 25;
            struct Pack {
                float x, y;
                bool active;
            };
            Pack packs[kMaxPacks];
            int32_t pack_wait_ms; // until the next pack drops; counts only while playing (not paused)
            uint8_t heal_flash;
            float pxp, pyp, ang;
            int health;
            uint8_t level;
            uint8_t flash;      // muzzle flash frames
            uint8_t hurt_flash; // player hit frames
            uint32_t next_shot_ms;
            float walk; // distance walked (weapon bob in the color renderer)
            float zbuf[128];

            bool wall(float x, float y)
            {
                const int ix = static_cast<int>(x), iy = static_cast<int>(y);
                if (ix < 0 || iy < 0 || ix >= MW || iy >= MH) {
                    return true;
                }
                return kMap[iy][ix] == '#';
            }

            bool line_of_sight(float x0, float y0, float x1, float y1)
            {
                const float dx = x1 - x0, dy = y1 - y0;
                const float d = sqrtf(dx * dx + dy * dy);
                const int n = static_cast<int>(d / 0.2f);
                for (int i = 1; i < n; ++i) {
                    const float t = static_cast<float>(i) / n;
                    if (wall(x0 + dx * t, y0 + dy * t)) {
                        return false;
                    }
                }
                return true;
            }

            void spawn_wave()
            {
                const int count = 3 + level < kMaxEnemies ? 3 + level : kMaxEnemies;
                for (int i = 0; i < kMaxEnemies; ++i) {
                    en[i].alive = false;
                    en[i].gib = 0;
                    en[i].corpse = false;
                }
                for (int i = 0; i < count; ++i) {
                    for (int tries = 0; tries < 200; ++tries) {
                        const int cx = static_cast<int>(random(1, MW - 1));
                        const int cy = static_cast<int>(random(1, MH - 1));
                        if (kMap[cy][cx] == '#') {
                            continue;
                        }
                        const float ex = cx + 0.5f, ey = cy + 0.5f;
                        if ((ex - pxp) * (ex - pxp) + (ey - pyp) * (ey - pyp) < 36.0f) {
                            continue;
                        }
                        en[i] = {ex, ey, 2, true, 0, 0, 0, false, 0.0f, 0};
                        break;
                    }
                }
            }

            // Drops a health pack on a random free floor cell away from the player
            void spawn_pack()
            {
                int slot = -1;
                for (int i = 0; i < kMaxPacks; ++i) {
                    if (!packs[i].active) {
                        slot = i;
                        break;
                    }
                }
                if (slot < 0) {
                    return;
                }
                for (int tries = 0; tries < 200; ++tries) {
                    const int cx = static_cast<int>(random(1, MW - 1));
                    const int cy = static_cast<int>(random(1, MH - 1));
                    if (kMap[cy][cx] == '#') {
                        continue;
                    }
                    const float x = cx + 0.3f + random(40) / 100.0f, y = cy + 0.3f + random(40) / 100.0f;
                    if ((x - pxp) * (x - pxp) + (y - pyp) * (y - pyp) < 9.0f) {
                        continue;
                    }
                    bool taken = false;
                    for (const Pack& p : packs) {
                        taken |= p.active && static_cast<int>(p.x) == cx && static_cast<int>(p.y) == cy;
                    }
                    if (taken) {
                        continue;
                    }
                    packs[slot] = {x, y, true};
                    return;
                }
            }

            void schedule_pack()
            {
                pack_wait_ms = 15000 + static_cast<int32_t>(random(15000)); // another one every 15..30 s of play
            }

            void reset(uint32_t now)
            {
                (void)now;
                for (float& z : zbuf) {
                    z = 100.0f;
                }
                pxp = 1.5f;
                pyp = 1.5f;
                ang = 0.0f;
                health = 100;
                level = 0;
                flash = hurt_flash = 0;
                next_shot_ms = 0;
                walk = 0.0f;
                heal_flash = 0;
                for (Pack& p : packs) {
                    p.active = false;
                }
                spawn_wave();
                spawn_pack();
                schedule_pack();
            }

            void try_move(float& x, float& y, float dx, float dy, float r)
            {
                if (!wall(x + dx + (dx > 0 ? r : -r), y)) {
                    x += dx;
                }
                if (!wall(x, y + dy + (dy > 0 ? r : -r))) {
                    y += dy;
                }
            }

            void step(uint32_t now, const Input& in, bool left_pressed)
            {
                const float turn = fabsf(in.x) > 0.12f ? in.x : 0.0f;
                ang += turn * 0.09f;
                const float mv = fabsf(in.y) > 0.12f ? in.y * 0.085f : 0.0f;
                {
                    const float ox = pxp, oy = pyp;
                    try_move(pxp, pyp, cosf(ang) * mv, sinf(ang) * mv, 0.2f);
                    walk += sqrtf((pxp - ox) * (pxp - ox) + (pyp - oy) * (pyp - oy));
                }

                if (flash) {
                    --flash;
                }
                if (hurt_flash) {
                    --hurt_flash;
                }
                if (heal_flash) {
                    --heal_flash;
                }

                // Health packs: picked up when walked over, unless health is full
                for (Pack& p : packs) {
                    if (!p.active || health >= 100) {
                        continue;
                    }
                    if ((p.x - pxp) * (p.x - pxp) + (p.y - pyp) * (p.y - pyp) < 0.45f * 0.45f) {
                        p.active = false;
                        health = health + kPackHeal > 100 ? 100 : health + kPackHeal;
                        heal_flash = 5;
                    }
                }
                pack_wait_ms -= static_cast<int32_t>(kFrameMs); // one game step
                if (pack_wait_ms <= 0) {
                    spawn_pack();
                    schedule_pack();
                }

                // Shoot: the nearest enemy under the crosshair, in front of the wall
                if (left_pressed && static_cast<int32_t>(now - next_shot_ms) >= 0) {
                    next_shot_ms = now + 280;
                    flash = 3;
                    int hit = -1;
                    float best = zbuf[64];
                    for (int i = 0; i < kMaxEnemies; ++i) {
                        if (!en[i].alive) {
                            continue;
                        }
                        const float dx = en[i].x - pxp, dy = en[i].y - pyp;
                        const float d = sqrtf(dx * dx + dy * dy);
                        float diff = atan2f(dy, dx) - ang;
                        while (diff > PI) {
                            diff -= 2 * PI;
                        }
                        while (diff < -PI) {
                            diff += 2 * PI;
                        }
                        if (fabsf(diff) < atanf(0.3f / d) && d < best) {
                            best = d;
                            hit = i;
                        }
                    }
                    if (hit >= 0) {
                        en[hit].hurt = 4;
                        if (--en[hit].hp <= 0) {
                            en[hit].alive = false;
                            en[hit].gib = 10;
                            en[hit].corpse = true;
                            g_score += 50 * (level + 1);
                        }
                    }
                }

                // Enemies: chase when they see the player, bite when close
                bool any = false;
                for (int i = 0; i < kMaxEnemies; ++i) {
                    Enemy& e = en[i];
                    if (!e.alive) {
                        if (e.gib) {
                            --e.gib;
                        }
                        continue;
                    }
                    any = true;
                    if (e.hurt) {
                        --e.hurt;
                    }
                    if (e.attack) {
                        --e.attack;
                    }
                    const float dx = pxp - e.x, dy = pyp - e.y;
                    const float d = sqrtf(dx * dx + dy * dy);
                    if (d < 0.75f) {
                        if (static_cast<int32_t>(now - e.next_attack_ms) >= 0) {
                            e.next_attack_ms = now + 800;
                            e.attack = 8;
                            health -= 8 + level;
                            hurt_flash = 2;
                        }
                    }
                    else if (d < 9.0f && e.hurt == 0 && line_of_sight(e.x, e.y, pxp, pyp)) {
                        // staggers while hit, then rushes the last few steps
                        float sp = 0.03f + 0.004f * level;
                        if (d < 2.5f) {
                            sp *= 1.6f;
                        }
                        const float ox = e.x, oy = e.y;
                        try_move(e.x, e.y, dx / d * sp, dy / d * sp, 0.25f);
                        e.stride += sqrtf((e.x - ox) * (e.x - ox) + (e.y - oy) * (e.y - oy));
                    }
                }
                if (health <= 0) {
                    health = 0;
                    game_over(now);
                    return;
                }
                if (!any) {
                    ++level;
                    health = health + 25 > 100 ? 100 : health + 25;
                    spawn_wave();
                }
            }

            bool shade(int lvl, int x, int y)
            {
                switch (lvl) {
                    case 0: return true;
                    case 1: return ((x + y) & 1) == 0;
                    case 2: return (x & 1) == 0 && (y & 1) == 0;
                    default: return (x & 3) == 0 && (y & 1) == 0;
                }
            }

            void draw()
            {
                // Sparse floor dots
                for (int y = VH / 2 + 4; y < VH; y += 3) {
                    for (int x = (y * 3) % 7; x < 128; x += 7) {
                        g->drawPixel(x, y);
                    }
                }
                // Walls
                for (int col = 0; col < 128; ++col) {
                    const float ra = ang + (col / 128.0f - 0.5f) * kFov;
                    const float rdx = cosf(ra), rdy = sinf(ra);
                    int mx = static_cast<int>(pxp), my = static_cast<int>(pyp);
                    const float ddx = fabsf(1.0f / (rdx == 0 ? 1e-6f : rdx));
                    const float ddy = fabsf(1.0f / (rdy == 0 ? 1e-6f : rdy));
                    int sx, sy;
                    float sdx, sdy;
                    if (rdx < 0) {
                        sx = -1;
                        sdx = (pxp - mx) * ddx;
                    }
                    else {
                        sx = 1;
                        sdx = (mx + 1.0f - pxp) * ddx;
                    }
                    if (rdy < 0) {
                        sy = -1;
                        sdy = (pyp - my) * ddy;
                    }
                    else {
                        sy = 1;
                        sdy = (my + 1.0f - pyp) * ddy;
                    }
                    int side = 0;
                    for (int n = 0; n < 64; ++n) {
                        if (sdx < sdy) {
                            sdx += ddx;
                            mx += sx;
                            side = 0;
                        }
                        else {
                            sdy += ddy;
                            my += sy;
                            side = 1;
                        }
                        if (mx < 0 || my < 0 || mx >= MW || my >= MH || kMap[my][mx] == '#') {
                            break;
                        }
                    }
                    float dist = side == 0 ? sdx - ddx : sdy - ddy;
                    dist *= cosf(ra - ang); // no fish-eye
                    if (dist < 0.05f) {
                        dist = 0.05f;
                    }
                    zbuf[col] = dist;
                    int h = static_cast<int>(VH / dist);
                    if (h > VH) {
                        h = VH;
                    }
                    const int top = (VH - h) / 2;
                    int lvl = side + (dist > 3.5f ? 1 : 0) + (dist > 7.0f ? 1 : 0);
                    for (int y = top; y < top + h; ++y) {
                        if (y == top || y == top + h - 1 || shade(lvl, col, y)) {
                            g->drawPixel(col, y);
                        }
                    }
                }
                // Health packs: small boxes with a cross on the floor, drawn in distance order
                // together with the enemies so a nearer enemy covers them
                auto draw_pack = [&](const Pack& p) {
                    const float dx = p.x - pxp, dy = p.y - pyp;
                    const float d = sqrtf(dx * dx + dy * dy);
                    float diff = atan2f(dy, dx) - ang;
                    while (diff > PI) {
                        diff -= 2 * PI;
                    }
                    while (diff < -PI) {
                        diff += 2 * PI;
                    }
                    if (fabsf(diff) > kFov * 0.5f || d < 0.2f) {
                        return;
                    }
                    const float pd = d * cosf(diff);
                    const int sxc = static_cast<int>((diff / kFov + 0.5f) * 128.0f);
                    if (sxc < 0 || sxc >= 128 || zbuf[sxc] < pd) {
                        return;
                    }
                    int s = static_cast<int>(VH * 0.16f / pd);
                    s = s < 2 ? 2 : (s > 12 ? 12 : s);
                    const int floor_y = VH / 2 + static_cast<int>(VH * 0.5f / pd);
                    const int top = (floor_y < VH ? floor_y : VH - 1) - s;
                    g->setDrawColor(0);
                    g->drawBox(sxc - s, top, 2 * s + 1, s + 1);
                    g->setDrawColor(1);
                    g->drawFrame(sxc - s, top, 2 * s + 1, s + 1);
                    if (s >= 3) {
                        g->drawHLine(sxc - s / 2, top + s / 2, s + 1);
                        g->drawVLine(sxc, top + 1, s - 1);
                    }
                };
                bool pack_drawn[kMaxPacks];
                for (int i = 0; i < kMaxPacks; ++i) {
                    pack_drawn[i] = !packs[i].active;
                }
                auto draw_packs_beyond = [&](float d2) { // every pack farther away than d2 (squared)
                    for (int i = 0; i < kMaxPacks; ++i) {
                        const float dx = packs[i].x - pxp, dy = packs[i].y - pyp;
                        if (!pack_drawn[i] && dx * dx + dy * dy >= d2) {
                            pack_drawn[i] = true;
                            draw_pack(packs[i]);
                        }
                    }
                };
                // Enemies (round blobs with an eye on the OLED), far to near, hidden behind walls
                int order[kMaxEnemies];
                float dists[kMaxEnemies];
                int n = 0;
                for (int i = 0; i < kMaxEnemies; ++i) {
                    if (en[i].alive) {
                        const float dx = en[i].x - pxp, dy = en[i].y - pyp;
                        dists[i] = dx * dx + dy * dy;
                        order[n++] = i;
                    }
                }
                for (int a = 0; a < n; ++a) {
                    for (int b = a + 1; b < n; ++b) {
                        if (dists[order[b]] > dists[order[a]]) {
                            const int t = order[a];
                            order[a] = order[b];
                            order[b] = t;
                        }
                    }
                }
                for (int k = 0; k < n; ++k) {
                    draw_packs_beyond(dists[order[k]]);
                    const Enemy& e = en[order[k]];
                    const float dx = e.x - pxp, dy = e.y - pyp;
                    const float d = sqrtf(dx * dx + dy * dy);
                    float diff = atan2f(dy, dx) - ang;
                    while (diff > PI) {
                        diff -= 2 * PI;
                    }
                    while (diff < -PI) {
                        diff += 2 * PI;
                    }
                    if (fabsf(diff) > kFov * 0.5f + 0.3f || d < 0.2f) {
                        continue;
                    }
                    const float pd = d * cosf(diff);
                    const int sxc = static_cast<int>((diff / kFov + 0.5f) * 128.0f);
                    int r = static_cast<int>(VH * 0.28f / pd);
                    if (r < 1) {
                        r = 1;
                    }
                    if (r > 26) {
                        r = 26;
                    }
                    const int cy = VH / 2 + static_cast<int>(VH * 0.12f / pd);
                    const bool outline = e.hurt & 1;
                    for (int ox = -r; ox <= r; ++ox) {
                        const int col = sxc + ox;
                        if (col < 0 || col >= 128 || zbuf[col] < pd) {
                            continue;
                        }
                        const int span = static_cast<int>(sqrtf(static_cast<float>(r * r - ox * ox)));
                        g->setDrawColor(0);
                        g->drawVLine(col, cy - span, 2 * span + 1);
                        g->setDrawColor(1);
                        if (outline) {
                            g->drawPixel(col, cy - span);
                            g->drawPixel(col, cy + span);
                        }
                        else {
                            g->drawVLine(col, cy - span, 2 * span + 1);
                        }
                    }
                    // Eye: dark hole with a lit pupil
                    const int er = r / 3;
                    if (er >= 1 && sxc >= 0 && sxc < 128 && zbuf[sxc] >= pd && !outline) {
                        g->setDrawColor(0);
                        g->drawDisc(sxc, cy - r / 4, er);
                        g->setDrawColor(1);
                        g->drawPixel(sxc, cy - r / 4);
                    }
                }
                draw_packs_beyond(0.0f); // the nearest ones
                // Crosshair
                g->setDrawColor(2);
                g->drawHLine(60, VH / 2, 3);
                g->drawHLine(66, VH / 2, 3);
                g->drawVLine(64, VH / 2 - 4, 3);
                g->drawVLine(64, VH / 2 + 2, 3);
                g->setDrawColor(1);
                // Weapon
                g->setDrawColor(0);
                g->drawBox(56, 44, 17, 12);
                g->setDrawColor(1);
                g->drawBox(62, 45, 5, 11);
                g->drawFrame(57, 50, 15, 6);
                if (flash) {
                    g->drawLine(64, 36, 64, 42);
                    g->drawLine(60, 38, 68, 42);
                    g->drawLine(68, 38, 60, 42);
                }
                if (hurt_flash) {
                    g->setDrawColor(2);
                    g->drawBox(0, 0, 128, VH);
                    g->setDrawColor(1);
                }
                // HUD
                g->setDrawColor(0);
                g->drawBox(0, VH, 128, 64 - VH);
                g->setDrawColor(1);
                g->drawHLine(0, VH, 128);
                g->setFont(kFontTiny);
                g->drawStr(0, 63, "HP");
                g->drawFrame(10, 58, 42, 6);
                g->drawBox(11, 59, health * 40 / 100, 4);
                char buf[16];
                snprintf(buf, sizeof(buf), "L%u", level + 1);
                g->drawStr(58, 63, buf);
                draw_number(127, 63, g_score, true);
            }
        } // namespace maze

        // ================= Dispatch =================
        const char* const kNames[2][GAME_COUNT] = {
            {"Doom"}, // names are not translated
            {"Doom"},
        };
        const char* const kHelp[2][GAME_COUNT][3] = {
            {
                {"Вперед/назад: хід", "Вліво/вправо: огляд", "Ліва: постріл"},
            },
            {
                {"Fwd/back: walk", "Left/right: turn", "L btn: shoot"},
            },
        };

        void reset_game(uint32_t now)
        {
            g_score = 0;
            g_new_best = false;
            maze::reset(now);
        }

        void step_game(uint32_t now, const Input& in, bool left_pressed)
        {
            maze::step(now, in, left_pressed);
        }

        void draw_game(uint32_t now)
        {
            (void)now;
            g->setDrawColor(1);
            g->setFontMode(1);
            maze::draw();
        }

        void draw_ready()
        {
            ++g_seq;
            g->clearBuffer();
            g->setDrawColor(1);
            g->setFontMode(1);
            g->setFont(kFontTitle);
            centered(kNames[g_lang][g_id], 11);
            g->drawHLine(0, 14, 128);
            g->setFont(kFontText);
            for (int i = 0; i < 3; ++i) {
                g->drawUTF8(0, 26 + i * 11, kHelp[g_lang][g_id][i]);
            }
            g->drawHLine(0, 53, 128);
            char buf[40];
            if (g_best[g_id]) {
                snprintf(buf, sizeof(buf), uk() ? "Л:старт П:вихід %lu" : "L:start R:exit %lu", static_cast<unsigned long>(g_best[g_id]));
            }
            else {
                snprintf(buf, sizeof(buf), "%s", uk() ? "Л: старт  П: вихід" : "L: start  R: exit");
            }
            centered(buf, 63);
            g->sendBuffer();
        }

        void draw_pause(uint32_t now)
        {
            ++g_seq;
            g->clearBuffer();
            draw_game(now);
            dialog(112, 30);
            g->setFont(kFontText);
            centered(uk() ? "Пауза" : "Paused", 30);
            centered(uk() ? "Л: далі  П: вихід" : "L: resume  R: exit", 43);
            g->sendBuffer();
        }

        void draw_over_dialog()
        {
            dialog(116, 50);
            g->setFont(kFontText);
            centered(uk() ? "Гру закінчено" : "Game over", 18);
            char buf[40];
            snprintf(buf, sizeof(buf), uk() ? "Рахунок: %lu" : "Score: %lu", static_cast<unsigned long>(g_score));
            centered(buf, 30);
            if (g_new_best) {
                snprintf(buf, sizeof(buf), "%s", uk() ? "Новий рекорд!" : "New record!");
            }
            else {
                snprintf(buf, sizeof(buf), uk() ? "Рекорд: %lu" : "Best: %lu", static_cast<unsigned long>(g_best[g_id]));
            }
            centered(buf, 41);
            centered(uk() ? "Л: знову  П: вихід" : "L: again  R: exit", 53);
        }
    } // namespace

    void begin()
    {
        load_best();
    }

    uint32_t best(uint8_t id)
    {
        return id < GAME_COUNT ? g_best[id] : 0;
    }

    uint32_t seq()
    {
        return g_seq;
    }

    void view(View& v)
    {
        static_assert(View::kMaxEnemies == maze::kMaxEnemies, "enemy count");
        switch (g_phase) {
            case READY: v.phase = View::READY; break;
            case PLAYING: v.phase = View::PLAYING; break;
            case PAUSED: v.phase = View::PAUSED; break;
            default: v.phase = View::OVER; break;
        }
        v.lang = g_lang;
        v.px = maze::pxp;
        v.py = maze::pyp;
        v.ang = maze::ang;
        v.fov = maze::kFov;
        v.walk = maze::walk;
        v.health = maze::health;
        v.level = maze::level;
        v.score = g_score;
        v.best = g_best[g_id];
        v.new_best = g_new_best;
        v.flash = maze::flash;
        v.hurt_flash = maze::hurt_flash;
        v.heal_flash = maze::heal_flash;
        for (int i = 0; i < View::kMaxEnemies; ++i) {
            const maze::Enemy& e = maze::en[i];
            v.en[i] = {e.x, e.y, e.alive, e.hurt, e.gib, e.corpse, e.stride, e.attack};
        }
        static_assert(View::kMaxPacks == maze::kMaxPacks, "pack count");
        for (int i = 0; i < View::kMaxPacks; ++i) {
            v.packs[i] = {maze::packs[i].x, maze::packs[i].y, maze::packs[i].active};
        }
        v.map = maze::kMap;
        v.map_w = maze::MW;
        v.map_h = maze::MH;
    }

    void start(uint8_t id, uint8_t lang, uint32_t now, U8G2* gfx)
    {
        g = gfx;
        g_id = id < GAME_COUNT ? id : 0;
        g_lang = lang ? 1 : 0;
        g_phase = READY;
        g_left_latch = false;
        randomSeed(rp2040.hwrand32()); // hardware random generator (true RNG on the RP2350)
        reset_game(now);
        if (g) {
            draw_ready();
        }
    }

    bool update(uint32_t now, const Input& in)
    {
        if (!g) {
            return false;
        }
        if (in.right_down) {
            if (g_phase == PLAYING) {
                g_phase = PAUSED;
                draw_pause(now);
                return true;
            }
            return false; // ready / paused / game over: leave the game
        }
        switch (g_phase) {
            case READY:
                if (in.left_down) {
                    g_phase = PLAYING;
                    g_next_frame_ms = now;
                    g_left_latch = false; // the start press is not a game action
                }
                return true;
            case PAUSED:
                if (in.left_down) {
                    g_phase = PLAYING;
                    g_next_frame_ms = now;
                }
                return true;
            case OVER:
                if (in.left_down && now - g_over_ms > 600) {
                    reset_game(now);
                    g_phase = PLAYING;
                    g_next_frame_ms = now;
                    g_left_latch = false;
                }
                return true;
            default:
                break;
        }

        // PLAYING: fixed ~30 fps steps; button presses are latched between frames
        if (in.left_down) {
            g_left_latch = true;
        }
        if (static_cast<int32_t>(now - g_next_frame_ms) < 0) {
            return true;
        }
        g_next_frame_ms += kFrameMs;
        if (static_cast<int32_t>(now - g_next_frame_ms) > 0) {
            g_next_frame_ms = now + kFrameMs; // fell behind: don't try to catch up
        }
        const bool left_pressed = g_left_latch;
        g_left_latch = false;
        step_game(now, in, left_pressed);
        ++g_seq;

        g->clearBuffer();
        draw_game(now);
        if (g_phase == OVER) {
            draw_over_dialog();
        }
        g->sendBuffer();
        return true;
    }
} // namespace games
