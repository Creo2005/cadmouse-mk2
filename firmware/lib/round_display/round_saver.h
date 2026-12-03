#pragma once

// Screensaver themes of the round LCD (one per OledDisplay::SaverTheme value), drawn with
// round_gfx. See the FRAME MODEL notes in round_gfx.h: step() once per frame, render() per band.

#include "config.h"

#if ROUND_LCD_ENABLED

#include <Arduino.h>

namespace round_saver {
    // Saver started / theme changed: (re)initialize the theme's state
    void reset(uint8_t theme, uint32_t now);
    // Once per frame (the display calls it about every 33 ms while the saver runs).
    // text = the user's text for the Text theme (UTF-8, Latin + Ukrainian, <= 12 chars).
    void step(uint8_t theme, uint32_t now, const char* text);
    // 0 = normal .. 1 = light speed (stars theme; set before step() while sleep is near)
    void set_hyper(float k);
    // Draw the whole frame (called once per band, must not change state)
    void render(uint8_t theme, uint32_t now, const char* text);
} // namespace round_saver

#endif
