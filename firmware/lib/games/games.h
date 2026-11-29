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
} // namespace games
