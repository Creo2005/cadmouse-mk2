#pragma once

// Anti-aliased fonts of the round LCD (generated: tools/gen_round_fonts.py -> round_fonts.cpp).
// Each one is the smooth twin of a U8g2 font; rgfx::text() looks it up by the U8g2 pointer.

#include "config.h"

#if ROUND_LCD_ENABLED

#include <Arduino.h>

namespace rgfx {
    struct AaGlyph {
        uint16_t cp;     // Unicode code point (sorted ascending)
        uint32_t offset; // into the font's bits (4-bit coverage, high nibble first)
        uint8_t w, h;    // ink box (0 = nothing to draw)
        int8_t x, y;     // ink box offset from the pen position on the baseline (y < 0 = up)
        uint8_t adv;     // advance
    };
    struct AaFont {
        const uint8_t* u8g2; // the U8g2 font this one replaces
        const AaGlyph* glyphs;
        const uint8_t* bits;
        uint16_t count;
        uint8_t ascent, descent; // max ink above / below the baseline
    };
    extern const AaFont kAaFonts[];
    extern const int kAaFontCount;
} // namespace rgfx

#endif
