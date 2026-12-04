// PC renderer for the round LCD screens (README screenshots / GIFs).
//
// Compiles the real firmware drawing code (lib/round_display: RoundDisplay pipeline, rgfx,
// home views, screensavers, fonts) together with Arduino_GFX against small stubs, runs
// scripted scenes on a virtual clock and writes every captured frame of a scene as raw RGB565
// (240x240, little endian) to <out>/<scene>.rgb565. tools/render_round_media.py builds the
// GIFs / PNGs from them. Nothing here is part of the firmware.
//
//   python tools/render_round_media.py      (builds this file with `python -m ziglang c++`)

#include <Arduino.h>

#include <string>
#include <vector>

#include <U8g2lib.h>

#include "games.h"
#include "hardware/sim_hw.h"
#include "round_display.h"

// ---------------------------------------------------------------------------
// Arduino / SDK stubs

namespace {
    uint32_t g_ms = 0;
    uint32_t g_rng = 12345;
} // namespace

uint32_t millis() { return g_ms; }
uint32_t micros() { return g_ms * 1000u; }
uint32_t time_us_32() { return g_ms * 1000u; }
void sim_set_millis(uint32_t ms) { g_ms = ms; }
long random(long howbig)
{
    if (howbig <= 0) return 0;
    g_rng = g_rng * 1103515245u + 12345u;
    return static_cast<long>((g_rng >> 8) % static_cast<uint32_t>(howbig));
}
long random(long lo, long hi) { return hi <= lo ? lo : lo + random(hi - lo); }
void randomSeed(unsigned long seed) { g_rng = static_cast<uint32_t>(seed) | 1u; }
SimSerial Serial;
SimRp2040 rp2040;

// The game logic is not built on the PC: scenes script a games::View snapshot instead and
// round_doom renders it like on the device
namespace {
    games::View g_game;
    uint32_t g_game_seq = 1;
    U8G2 g_game_u8g2;
    const char* const kGameMap[16] = {
        "################", "#......#.......#", "#.##...#..###..#", "#.#....#....#..#", "#.#..###....#..#", "#..............#",
        "####..#..#######", "#.....#........#", "#.##..#..##.##.#", "#..#.....#...#.#", "#..####..#.#.#.#", "#........#.#...#",
        "###.###..#.###.#", "#.....#........#", "#.....#..#.....#", "################",
    };
} // namespace
namespace games {
    void begin() {}
    void start(uint8_t, uint8_t, uint32_t, U8G2*) {}
    bool update(uint32_t, const Input&) { return false; }
    uint32_t best(uint8_t) { return 0; }
    void view(View& out) { out = g_game; }
    uint32_t seq() { return g_game_seq; }
} // namespace games
U8G2* round_game_u8g2() { return &g_game_u8g2; }

// ---------------------------------------------------------------------------
// GC9A01 emulator: CASET / RASET set the window, RAMWR + DMA write the pixels

spi_inst_t g_sim_spi1;
namespace {
    uint16_t g_panel[240 * 240];
    bool g_dc = false;
    uint8_t g_cmd = 0;
    uint8_t g_args[8];
    int g_nargs = 0;
    int g_x0 = 0, g_x1 = 239, g_y0 = 0, g_y1 = 239;
    constexpr uint kPinDc = 12; // round_display.cpp: D16 = GPIO12
} // namespace

void gpio_put(uint pin, bool value)
{
    if (pin == kPinDc) g_dc = value;
}

int spi_write_blocking(spi_inst_t*, const uint8_t* src, size_t len)
{
    for (size_t i = 0; i < len; ++i) {
        if (!g_dc) {
            g_cmd = src[i];
            g_nargs = 0;
            continue;
        }
        if (g_nargs < 8) g_args[g_nargs++] = src[i];
        if (g_nargs == 4 && g_cmd == 0x2A) {
            g_x0 = g_args[0] << 8 | g_args[1];
            g_x1 = g_args[2] << 8 | g_args[3];
        }
        if (g_nargs == 4 && g_cmd == 0x2B) {
            g_y0 = g_args[0] << 8 | g_args[1];
            g_y1 = g_args[2] << 8 | g_args[3];
        }
    }
    return static_cast<int>(len);
}

void dma_channel_configure(uint, const dma_channel_config*, volatile void*, const volatile void* read_addr, uint count, bool)
{
    const uint16_t* src = static_cast<const uint16_t*>(const_cast<const void*>(read_addr));
    const int w = g_x1 - g_x0 + 1;
    for (uint i = 0; i < count; ++i) {
        const int x = g_x0 + static_cast<int>(i) % w, y = g_y0 + static_cast<int>(i) / w;
        if (x >= 0 && x < 240 && y >= 0 && y < 240 && y <= g_y1) g_panel[y * 240 + x] = src[i];
    }
}

void pwm_set_gpio_level(uint, uint16_t) {} // backlight: frames are captured at full brightness

// ---------------------------------------------------------------------------
// Scenes

namespace {
    using Status = RoundDisplay::Status;
    RoundDisplay g_lcd;
    std::string g_out;
    FILE* g_file = nullptr;
    Status g_status = Status::RUNNING;
    uint8_t g_mode = 3;
    float g_gain = 1.0f;
    constexpr uint32_t kCaptureMs = 40; // 25 fps GIFs

    // Scripted knob motion: a push and a tilt on each axis in turn, then a combined wobble
    void knob(uint32_t t, float out[6])
    {
        for (int i = 0; i < 6; ++i) out[i] = 0.0f;
        const float s = t * 0.001f;
        const int seg = static_cast<int>(s / 0.7f) % 9;
        const float p = fmodf(s, 0.7f) / 0.7f;
        const float env = sinf(p * 3.14159265f);
        if (seg < 6) {
            out[seg] = 0.85f * env * ((seg & 1) ? -1.0f : 1.0f);
        }
        else {
            for (int i = 0; i < 6; ++i) out[i] = 0.55f * sinf(s * 2.3f + i * 1.1f);
        }
    }

    bool g_knob = false;

    // Advances the virtual clock in 1 ms steps (the firmware main loop calls update() all the time)
    void run(uint32_t ms)
    {
        const uint32_t end = g_ms + ms;
        while (g_ms < end) {
            if (g_knob) {
                float a[6];
                knob(g_ms, a);
                g_lcd.setAxes(a);
            }
            for (int k = 0; k < 8; ++k) g_lcd.update(g_status, g_mode, g_gain);
            if (g_file && g_ms % kCaptureMs == 0) fwrite(g_panel, sizeof(g_panel), 1, g_file);
            ++g_ms;
        }
    }

    void scene(const char* name)
    {
        if (g_file) fclose(g_file);
        g_file = fopen((g_out + "/" + name + ".rgb565").c_str(), "wb");
        printf("scene %s\n", name);
    }
    void end_scene()
    {
        if (g_file) fclose(g_file);
        g_file = nullptr;
    }

    // ---- menu content (English, as in firmware/src/main.cpp)
    const char* const kMainLabels[] = {"Calibrate", "Speed", "Response", "LEDs", "Display", "Language", "Info", "Diagnostics", "Reboot"};
    const char* const kMainValues[] = {"", "200%", "", "", "", "English", "", "", ""};
    const char* const kMainHelps[] = {
        "Hands off the knob: measures the rest position again",
        "Speed mode 1-4 (click both buttons on the home screen)",
        "Curve, rotation speed, deadzones, smoothing, precision",
        "LED color, brightness and motion glow",
        "Screen brightness, home view, screensaver, sleep",
        "Menu language",
        "Firmware version, chip, uptime, calibration",
        "Sensors, noise, rest center",
        "Restart, USB flashing mode, factory reset",
    };
    const uint8_t kMainFlags[] = {0, 0, 4, 4, 4, 0, 4, 4, 4};
    const char* const kDispLabels[] = {"Screen bright.", "Theme", "Wallpaper", "Home view", "Screensaver", "Sleep after", "Sleep effect", "Menu timeout", "Boot animation"};
    const char* kDispValues[] = {"6", "Dark", "None", "Bars", "", "10 min", "Iris", "30 s", "On"};
    const char* const kDispHelps[] = {
        "Backlight brightness",
        "Dark or light look of the screen and menus",
        "Home screen and menu background, shown live in the editor",
        "What the home screen shows (hold left = preview)",
        "Delay, LEDs and theme of the screensaver",
        "Screen and LEDs go off after this time without use",
        "How the screen sleeps and wakes: iris or an old CRT TV",
        "The menu closes by itself after this time",
        "Animation when the mouse starts",
    };
    const uint8_t kDispFlags[] = {0, 0, 0, 0, 4, 0, 0, 0, 0};
    const char* const kWallpapers[] = {"None", "Aurora", "Sunset", "Ocean", "Nebula", "Pastel", "Lava", "Forest", "Ripples", "Silk", "Prism"};
    const char* const kViews[] = {"Bars", "Cube", "Joystick", "Minimal", "Graph", "Horizon", "Radar", "Gauges", "Equalizer"};
    const char* const kViewFiles[] = {"bars", "cube", "joystick", "minimal", "graph", "horizon", "radar", "gauges", "equalizer"};
    const char* const kSaverFiles[] = {"cube", "stars", "rain", "life", "lissajous", "text", "matrix", "snow", "eyes", "tesseract"};
    const char* kHint = "Left:OK  Right:back"; // kEditHint in main.cpp

    void main_menu(uint8_t cursor) { g_lcd.drawMenu("Settings", kMainLabels, kMainValues, 9, cursor, kMainHelps, kMainFlags); }
    void display_menu(uint8_t cursor) { g_lcd.drawMenu("Display", kDispLabels, kDispValues, 9, cursor, kDispHelps, kDispFlags); }
} // namespace

int main(int argc, char** argv)
{
    g_out = argc > 1 ? argv[1] : ".";
    g_ms = 1000;
    g_lcd.setLanguage(RoundDisplay::LANG_EN);
    g_lcd.setScreensaverText("MK2");
    g_lcd.begin();
    g_lcd.setScreensaver(0);

    // Boot animation
    g_status = Status::STARTING;
    g_lcd.startBootAnimation();
    run(40); // first boot frame on the panel
    scene("boot");
    run(2560);
    g_status = Status::RUNNING;
    run(2400);
    end_scene();

    // Home views with scripted knob motion
    g_knob = true;
    for (uint8_t v = 0; v < 9; ++v) {
        g_lcd.setLayout(v);
        run(300);
        scene((std::string("home_") + kViewFiles[v]).c_str());
        run(6300);
        end_scene();
    }
    g_lcd.setLayout(0);
    run(500);

    // Speed modes (click both buttons)
    scene("speed");
    for (int i = 0; i < 4; ++i) {
        g_mode = static_cast<uint8_t>(1 + (i + 3) % 4);
        g_gain = 0.25f * (1 << (g_mode - 1));
        run(1200);
    }
    end_scene();
    g_mode = 3;
    g_gain = 1.0f;
    run(600);

    // Settings menu: open, scroll, Display submenu, Home view editor, back, close
    g_knob = false;
    float zero[6] = {0};
    g_lcd.setAxes(zero);
    run(400);
    scene("menu");
    run(500);
    main_menu(0);
    run(1700);
    for (uint8_t c = 1; c <= 4; ++c) {
        main_menu(c);
        run(c == 4 ? 1600 : 450);
    }
    display_menu(0);
    run(700);
    display_menu(3);
    run(1500);
    for (uint8_t v = 0; v < 4; ++v) {
        g_lcd.drawEditor("Home view", kViews[v], kHint, 0, v, 9);
        run(v == 0 ? 900 : 500);
    }
    display_menu(3);
    run(900);
    main_menu(4);
    run(900);
    g_lcd.release();
    run(800);
    end_scene();

    // Screensaver text editor (not in the README; for checking the screen)
    scene("text_editor");
    {
        const char* const chars[] = {"M", "K", "2"};
        g_lcd.drawTextEditor("Text", chars, 3, 12, 1, kHint);
        run(800);
        g_lcd.release();
        run(600);
    }
    end_scene();

    // Sleep and wake with the iris (default sleep effect)
    g_lcd.setPowerAnimation(0);
    run(300);
    scene("sleep_iris");
    run(200);
    g_status = Status::SLEEP;
    run(1600);
    g_status = Status::RUNNING;
    run(1600);
    end_scene();

    // Sleep and wake with the CRT TV effect (Display -> Sleep effect)
    g_lcd.setPowerAnimation(1);
    run(300);
    scene("sleep_crt");
    run(200);
    g_status = Status::SLEEP;
    run(1600);
    g_status = Status::RUNNING;
    run(1600);
    end_scene();
    g_lcd.setPowerAnimation(0);

    // Calibration
    scene("calibration");
    for (int i = 0; i <= 30; ++i) {
        g_lcd.drawCalibration(0, static_cast<uint8_t>(i * 100 / 30), true);
        run(100);
    }
    g_status = Status::CALIBRATING;
    for (int i = 0; i <= 40; ++i) {
        g_lcd.drawCalibration(1, static_cast<uint8_t>(i * 100 / 40), false);
        run(50);
    }
    g_lcd.drawCalibration(2, 100, false);
    run(800);
    g_status = Status::RUNNING;
    g_lcd.showCalibrationResult(RoundDisplay::CalResult::SUCCESS);
    run(2500);
    end_scene();
    run(2000);

    // Screensavers (preview mode = full brightness, same drawing as the real screensaver)
    for (uint8_t th = 0; th < OledDisplay::SAVER_THEME_COUNT; ++th) {
        g_lcd.startSaverPreview(th);
        run(th == 3 ? 1500 : 400); // Life: let it grow a little
        scene((std::string("saver_") + kSaverFiles[th]).c_str());
        run(th == 7 ? 8000 : 6000);
        end_scene();
        g_lcd.endSaverPreview();
        run(300);
    }

    // ---- check scenes (not used for the README media)
    // Screensaver list: the selected theme has a check mark
    scene("check_saver_list");
    {
        const char* const labels[] = {"Delay", "LEDs", "Cube", "Stars", "Rain", "Life"};
        const char* const values[] = {"5 min", "Breathing", "", "", "", ""};
        const char* const helps[] = {"", "", "", "", "", ""};
        const uint8_t flags[] = {0, 0, 2, 8, 0, 0};
        g_lcd.drawMenu("Screensaver", labels, values, 6, 3, helps, flags);
        run(900);
        g_lcd.drawMenu("Screensaver", labels, values, 6, 4, helps, flags);
        run(700);
        const uint8_t flags2[] = {0, 0, 2, 0, 8, 0}; // Rain selected: check moves
        g_lcd.drawMenu("Screensaver", labels, values, 6, 4, helps, flags2);
        run(700);
        g_lcd.release();
        run(600);
    }
    end_scene();
    // Stars screensaver jumping to light speed before sleep
    g_lcd.setScreensaverTheme(1);
    g_lcd.setScreensaver(1000);
    run(1600);
    g_lcd.setSleepIn(4000);
    scene("check_stars_sleep");
    run(4000);
    g_status = Status::SLEEP;
    run(1200);
    end_scene();
    g_status = Status::RUNNING;
    g_lcd.setSleepIn(0xFFFFFFFFu);
    g_lcd.setScreensaver(0);
    g_lcd.setScreensaverTheme(0);
    { // a knob touch ends the running screensaver
        float poke[6] = {0.6f, 0, 0, 0, 0, 0};
        g_lcd.setAxes(poke);
        run(60);
        g_lcd.setAxes(zero);
        run(300);
    }
    run(1500);
    // Rain long enough for a lightning bolt
    g_lcd.startSaverPreview(2);
    scene("check_rain");
    run(14000);
    end_scene();
    g_lcd.endSaverPreview();
    g_lcd.release();
    run(400);

    // Wallpapers (README): the home screen on each of the 10, dark and light theme; the
    // wallpaper editor previewing them live
    scene("wallpapers");
    for (uint8_t w = 1; w < 11; ++w) {
        g_lcd.setStyle(0, w);
        run(400);
    }
    end_scene();
    scene("wallpapers_light");
    for (uint8_t w = 1; w < 11; ++w) {
        g_lcd.setStyle(1, w);
        run(400);
    }
    end_scene();
    g_lcd.setStyle(0, 0);
    run(300);
    scene("wallpaper_editor");
    kDispValues[1] = "Dark";
    kDispValues[2] = "None";
    display_menu(2);
    run(1500);
    for (uint8_t w = 0; w < 11; ++w) {
        g_lcd.setStyle(0, w);
        g_lcd.drawEditor("Wallpaper", kWallpapers[w], kHint, 0, w, 11);
        run(w == 0 ? 900 : 650);
    }
    kDispValues[2] = "Prism";
    display_menu(2);
    run(1000);
    g_lcd.release();
    run(1200);
    end_scene();
    // Liquid glass menu pill over several wallpapers, dark and light
    scene("check_glass");
    {
        const uint8_t looks[][2] = {{0, 1}, {0, 3}, {0, 4}, {0, 6}, {0, 9}, {0, 10}, {1, 2}, {1, 4}, {1, 10}};
        display_menu(2);
        for (const auto& lk : looks) {
            g_lcd.setStyle(lk[0], lk[1]);
            run(400);
        }
        g_lcd.release();
        run(600);
        g_lcd.setStyle(0, 0);
    }
    end_scene();
    // Hidden game: monsters walking / attacking / dying, health packs, a blood pool
    scene("check_game");
    {
        games::View& v = g_game;
        v = games::View();
        v.phase = games::View::PLAYING;
        v.lang = 1;
        v.px = 1.5f;
        v.py = 5.5f;
        v.ang = 0.0f;
        v.fov = 1.05f;
        v.health = 64;
        v.level = 2;
        v.score = 750;
        v.map = kGameMap;
        v.map_w = 16;
        v.map_h = 16;
        v.en[0] = {4.2f, 5.25f, true, 0, 0, false, 0.0f, 0};
        v.en[1] = {7.5f, 5.75f, true, 0, 0, false, 0.0f, 0};
        v.en[2] = {12.0f, 5.4f, true, 0, 0, false, 0.0f, 0};
        v.en[3] = {5.6f, 5.85f, false, 0, 0, true, 0.0f, 0};
        v.packs[0] = {3.0f, 5.85f, true};
        v.packs[1] = {9.6f, 5.2f, true};
        g_lcd.beginCustom();
        for (int f = 0; f < 60; ++f) { // walk toward the player
            for (int i = 0; i < 3; ++i) {
                v.en[i].x -= 0.02f;
                v.en[i].stride += 0.02f;
            }
            ++g_game_seq;
            run(40);
        }
        for (int f = 0; f < 12; ++f) { // the near one swings, the player gets hit
            v.en[0].attack = static_cast<uint8_t>(f < 8 ? 8 - f : 0);
            v.hurt_flash = f == 1 || f == 2 ? 2 : 0;
            ++g_game_seq;
            run(40);
        }
        for (int f = 0; f < 16; ++f) { // shot: pain, then the burst and a spreading pool
            v.flash = f < 3 ? static_cast<uint8_t>(3 - f) : 0;
            if (f < 4) v.en[0].hurt = static_cast<uint8_t>(4 - f);
            if (f == 4) {
                v.en[0].alive = false;
                v.en[0].gib = 10;
                v.en[0].corpse = true;
            }
            if (f > 4 && v.en[0].gib) --v.en[0].gib;
            ++g_game_seq;
            run(40);
        }
        for (int f = 0; f < 10; ++f) { // medkit picked up
            if (f == 0) v.packs[0].active = false;
            v.heal_flash = f < 5 ? static_cast<uint8_t>(5 - f) : 0;
            v.health = 89;
            ++g_game_seq;
            run(40);
        }
        g_lcd.release();
        run(600);
    }
    end_scene();
    // Glass toast badge
    scene("check_glass_toast");
    {
        const uint8_t looks[][2] = {{0, 4}, {0, 6}, {0, 10}, {1, 2}, {1, 8}, {0, 0}};
        for (const auto& lk : looks) {
            g_lcd.setStyle(lk[0], lk[1]);
            g_lcd.toast(lk[1] == 10 || lk[1] == 0 ? "3DxWare: LEDs off" : "Please calibrate", 3000);
            run(500);
        }
        g_lcd.setStyle(0, 0);
        run(3000);
    }
    end_scene();
    // Toasts (README): glass pills over four wallpapers, dark and light theme, 600 ms each
    scene("toasts");
    {
        const uint8_t looks[][2] = {{0, 4}, {0, 10}, {1, 5}, {1, 8}};
        const char* const texts[] = {"Precision on", "3DxWare: LEDs on", "Precision off", "Please calibrate"};
        for (int i = 0; i < 4; ++i) {
            g_lcd.setStyle(looks[i][0], looks[i][1]);
            g_lcd.toast(texts[i], 3000);
            run(600);
        }
        g_lcd.setStyle(0, 0);
        run(3000);
    }
    end_scene();
    // Toast sliding in and out (overshoot), over a wallpaper and on plain black
    scene("check_toast_slide");
    {
        g_lcd.setStyle(0, 4);
        g_lcd.toast("Precision on", 1000);
        run(1600);
        g_lcd.setStyle(0, 0);
        g_lcd.toast("3DxWare: LEDs off", 1000);
        run(1600);
    }
    end_scene();
    scene("check_light");
    g_lcd.setStyle(1, 0);
    kDispValues[1] = "Light";
    kDispValues[2] = "None";
    run(500);
    display_menu(1);
    run(900);
    g_lcd.drawEditor("Theme", "Light", kHint, 0, 1, 2);
    run(600);
    g_lcd.release();
    run(700);
    g_lcd.setLayout(6);
    run(500);
    g_lcd.setLayout(7);
    run(500);
    g_lcd.setLayout(0);
    g_lcd.setStyle(1, 5);
    run(500);
    kDispValues[2] = "Pastel";
    display_menu(2);
    run(900);
    g_lcd.release();
    run(600);
    end_scene();
    g_lcd.setStyle(0, 0);
    return 0;
}
