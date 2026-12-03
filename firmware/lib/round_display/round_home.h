#pragma once

// Home screen views of the round LCD (one per OledDisplay::Layout value), drawn with round_gfx.
// See the FRAME MODEL notes in round_gfx.h: step() once per frame, render() once per band.

#include "config.h"

#if ROUND_LCD_ENABLED

#include <Arduino.h>

namespace round_home {
    struct Input {
        float axes[6];      // tx, ty, tz, rx, ry, rz in -1..1, same signs as the HID report
        uint8_t mode;       // speed mode 1..SENSITIVITY_MODE_COUNT
        uint8_t prev_mode;  // mode before the last change (for a change animation)
        uint32_t mode_ms;   // millis() of the last mode change (0 = none since start)
        uint16_t pct;       // effective speed in % (already includes precision)
        bool precision;     // precision mode on: show the speed in kAmber
        bool dot;           // sensors recovering: draw a small blinking-phase dot (already timed)
        uint8_t lang;       // 0 = Ukrainian, 1 = English
    };

    // Layout switched (also called once at start): reset history / animation state.
    void reset(uint8_t layout, uint32_t now);
    // Once per frame before the bands are rendered. Returns true while the view still moves
    // with the knob at rest (history scrolling, peaks falling, change animation), so the
    // display keeps sending frames (max ROUND_LCD_MAX_FPS).
    bool step(uint8_t layout, const Input& in, uint32_t now);
    // Layers: views with a static layer (tracks, ticks, labels, speed) draw it once into the
    // display's frame cache; each frame then only draws the moving parts on top of a copy.
    // LAYER_ALL draws everything (views without a split, transitions, iris).
    enum Layer : uint8_t { LAYER_ALL, LAYER_STATIC, LAYER_DYNAMIC };
    // Identifies the static layer's look (layout, speed, level animation, precision, language);
    // 0 = this layout has no static layer, always draw LAYER_ALL.
    uint32_t static_sig(uint8_t layout, const Input& in, uint32_t now);
    // Draw the view (called once per band, must not change state). Everything of LAYER_DYNAMIC
    // is drawn on top of LAYER_STATIC, so parts the moving ones may cover are redrawn there.
    void render(uint8_t layout, const Input& in, uint32_t now, Layer layer = LAYER_ALL);
} // namespace round_home

#endif
