#pragma once

// Color renderer of the hidden maze shooter for the round LCD (game logic: lib/games).
// Textured walls / floor / ceiling with distance lighting, procedural ghoul monsters (walk /
// attack / pain frames, glowing eyes, floor shadows, death burst + blood pool), health packs,
// a pistol with bob, recoil and muzzle flash, and a round HUD (health arc on the bottom rim,
// score on top). Ready / pause / game over screens are
// drawn over the dimmed scene.

#include "config.h"

#if ROUND_LCD_ENABLED

#include <Arduino.h>

namespace round_doom {
    // Once per frame (RoundDisplay::startFrame): takes the game snapshot and casts the rays
    // force_phase >= 0 overrides the game's phase (#LCDPROF)
    void begin_frame(uint32_t now, int force_phase = -1);
    // Per band (pure function of the begin_frame() state)
    void render();
} // namespace round_doom

#endif
