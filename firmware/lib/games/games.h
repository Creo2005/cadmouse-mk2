#pragma once

#include <Arduino.h>

class U8G2;

// Small games for the settings menu, drawn straight to the OLED (128x64).
// Controls: knob push left/right/forward/backward (normalized -1..1), left
// button = action, right button = pause (then right again = exit).
namespace games {
    // Only the 3D maze shooter is left (hidden easter egg: long press left on the Info screen)
    enum Id : uint8_t {
        GAME_MAZE, // 3D maze shooter (raycaster)
        GAME_COUNT,
    };

    struct Input {
        float x = 0;     // push right = +
        float y = 0;     // push forward = +
        float twist = 0; // twist, either direction
        bool left = false;
        bool right = false;
        bool left_down = false;  // pressed since the last call
        bool right_down = false; // pressed since the last call
    };

    // Loads the high scores (LittleFS must be mounted).
    void begin();
    // Shows the game's title / controls screen on `gfx`; lang: 0 = Ukrainian, 1 = English.
    void start(uint8_t id, uint8_t lang, uint32_t now, U8G2* gfx);
    // Call every loop while the game is shown; false once the player left it.
    bool update(uint32_t now, const Input& in);
    uint32_t best(uint8_t id);

    // Read-only snapshot of the maze shooter for a color renderer (round LCD). The game still
    // draws its 1-bit picture into the U8G2 it was started with; a renderer may ignore it.
    struct View {
        enum : uint8_t { READY, PLAYING, PAUSED, OVER };
        static constexpr int kMaxEnemies = 8;
        static constexpr int kMaxPacks = 3;
        struct Enemy {
            float x, y;
            bool alive;
            uint8_t hurt;   // hit flash frames
            uint8_t gib;    // frames left of the burst after it died (10 -> 0)
            bool corpse;    // killed in this wave (a blood pool stays where it fell)
            float stride;   // distance walked (walk cycle)
            uint8_t attack; // frames left of the claw swing (8 -> 0)
        };
        struct Pack {
            float x, y;
            bool active; // a health pack lies here
        };
        uint8_t phase;
        uint8_t lang; // 0 = Ukrainian, 1 = English
        float px, py, ang; // player position (map cells) and heading (radians)
        float fov;         // horizontal field of view (radians)
        float walk;        // distance walked (weapon bob)
        int health;        // 0..100
        uint8_t level;
        uint32_t score, best;
        bool new_best;
        uint8_t flash, hurt_flash; // muzzle flash / player hit frames
        uint8_t heal_flash;        // health pack picked up
        Enemy en[kMaxEnemies];
        Pack packs[kMaxPacks];
        const char* const* map; // rows of '#' (wall) / '.' (floor)
        uint8_t map_w, map_h;
    };
    void view(View& out);
    // Changes whenever the game's picture changes
    uint32_t seq();
} // namespace games
