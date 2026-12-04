#pragma once

// Drawing helpers for the round 240x240 LCD (shared by round_display, round_home, round_saver).
//
// FRAME MODEL – read this before drawing anything:
//  * A frame is rendered in 6 horizontal bands of 240x40 px (rows 0-39, 40-79, ... 200-239).
//    The same render function is called once per band; everything outside the current band is
//    clipped away. So a render function must be a PURE function of state: draw the whole
//    scene in screen coordinates every time, never advance animation state while rendering
//    (do that in a separate step() that runs once per frame).
//  * Rendering must stay cheap: the main loop (USB HID) waits while a band renders. Aim for
//    < 1.5 ms per band (~150 MHz Cortex-M33 with FPU). Skip work that can't touch the band
//    (band_hits()). The AA shapes cost per covered pixel: fine for lines, rims, small discs;
//    for large filled areas use fill_disc()/fill_rect() (solid, cheap span fills).
//  * Coordinates: x right, y down, center (120,120), visible circle radius ~120.
//    Angles in degrees: 0 = up (12 o'clock), increasing clockwise.
//  * Colors are RGB565 (rgb()). The band starts filled with the background: the wallpaper or
//    the theme's solid color kBlack (black in the dark theme). The palette below follows the
//    theme (set_style) - screensavers / game / boot run with set_plain(true) = dark palette on
//    black. scale() fades toward kBlack, i.e. toward the background.
//  * Fonts: pass the U8g2 fonts listed below; text() draws their anti-aliased twins from
//    round_fonts.cpp (tools/gen_round_fonts.py) where one exists. Text position = left end of the baseline. UTF-8,
//    Cyrillic in the *_t_cyrillic fonts (no "ґ"). logisoso*_tn = digits only.

#include "config.h"

#if ROUND_LCD_ENABLED

#include <Arduino.h>

class Arduino_GFX;

extern "C" {
extern const uint8_t u8g2_font_6x12_t_cyrillic[];
extern const uint8_t u8g2_font_7x13_t_cyrillic[];
extern const uint8_t u8g2_font_9x15_t_cyrillic[];
extern const uint8_t u8g2_font_10x20_t_cyrillic[];
extern const uint8_t u8g2_font_inr24_t_cyrillic[];
extern const uint8_t u8g2_font_logisoso20_tr[];
extern const uint8_t u8g2_font_logisoso32_tn[];
extern const uint8_t u8g2_font_logisoso32_tr[];
extern const uint8_t u8g2_font_logisoso42_tn[];
extern const uint8_t u8g2_font_logisoso58_tn[];
extern const uint8_t u8g2_font_b10_t_japanese1[];
}

namespace rgfx {
    constexpr int kW = 240;
    constexpr int kH = 240;
    constexpr int kBandH = 40;
    constexpr int kBands = kH / kBandH;
    constexpr float kCx = 120.0f, kCy = 120.0f;

    constexpr uint16_t rgb(uint8_t r, uint8_t g, uint8_t b)
    {
        return static_cast<uint16_t>(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
    }

    // Palette (CAD convention for axes: X red, Y green, Z blue). Set by set_style() / set_plain():
    // the names are the dark theme's roles - in the light theme kBlack is the light background and
    // kWhite the dark text color.
    extern uint16_t kBlack; // background (solid, or the wallpaper's average color)
    extern uint16_t kWhite; // main text
    extern uint16_t kGray;
    extern uint16_t kDarkGray;
    extern uint16_t kTrack;
    extern uint16_t kTick;
    extern uint16_t kAccent;
    extern uint16_t kAccentDim;
    extern uint16_t kAmber;
    extern uint16_t kGood;
    extern uint16_t kBad;
    extern uint16_t kBadDim;
    extern uint16_t kPanel;
    extern uint16_t kAxisColor[3];
    extern uint16_t kAxisTrack[3];

    // ---- style: theme + wallpaper
    constexpr uint8_t kWallpaperCount = 11; // 0 = none, 1..10 = round_wallpaper.cpp designs
    // theme 0 = dark, 1 = light; rebuilds the wallpaper grid when something changed (~ms)
    void set_style(uint8_t theme, uint8_t wallpaper);
    // true: dark palette on black, no wallpaper (screensavers, game, boot); false: the user's style
    void set_plain(bool plain);
    uint32_t style_sig();                         // changes with the style (static layer caches)
    void fill_background();                       // repaint the band's background (honours the clip)
    void background_row(int y, uint16_t* out);    // background pixels of screen row y (kW)
    bool wallpaper_shown();                       // the background is a wallpaper (not plain / solid)
    // Horizontal pill: centre line x0..x1 at cy, radius r, AA edge, blended over what is there
    // with alpha 0..1 (1 = solid)
    void fill_pill(float x0, float x1, float cy, float r, uint16_t c, float alpha);
    // Liquid-glass pill over the wallpaper (blurred + lens-bent background, tint, specular rim).
    // The whole pill box is built once per style / geometry and then copied, so it must be drawn
    // straight onto the background (nothing under it in the box). Without a wallpaper it draws a
    // solid pill in `solid`.
    // slot: 0 = menu pill (box up to 200 x 50), 1 = round badge (up to 170 x 170); each slot keeps
    // its own cache. A disc is a pill with x0 == x1. Returns true if glass was drawn.
    // dy: drawn that far lower without rebuilding the glass (for sliding it in and out).
    bool glass_pill(float x0, float x1, float cy, float r, uint16_t solid, int slot = 0, int dy = 0);
    // round_wallpaper.cpp: color of design `id` (1..10) at u, v = -1..1 (v down), 0..1 each
    void wallpaper_color(uint8_t id, float u, float v, float& r, float& g, float& b);

    // ---- band / canvas
    void begin_band(uint16_t* buf, int band); // fills the band with the background (round_display only)
    int band_y0();                            // first row of the current band
    int band_y1();                            // one past the last row
    inline bool band_hits(int top, int bottom) { return bottom >= band_y0() && top < band_y1(); }
    // Optional circular clip around the center (everything with r > radius is dropped);
    // r >= 200 = off. Used by the iris open/close animations.
    void set_clip_radius(float r);
    float clip_radius();
    // Arduino_GFX drawing API on the band (fillCircle, drawLine, fillTriangle, setFont, print, ...)
    Arduino_GFX& gfx();
    // Pixels of the current band (kW x kBandH, row 0 = band_y0())
    uint16_t* band_buffer();

    // ---- colors
    uint16_t blend(uint16_t bg, uint16_t fg, uint32_t a); // a = 0..32
    uint16_t mix(uint16_t a, uint16_t b, float t);        // t = 0 -> a, 1 -> b
    uint16_t scale(uint16_t c, float k);                  // brightness 0..1

    // ---- pixels / solid fills (no AA, cheap)
    void pixel(int x, int y, uint16_t c);
    void plot(int x, int y, uint16_t c, float coverage); // blended with what is there
    void fill_rect(int x, int y, int w, int h, uint16_t c);
    void fill_disc(float cx, float cy, float r, uint16_t c); // solid span fill, AA edge

    // ---- anti-aliased shapes
    // Ring segment r_in..r_out from a0 to a1 degrees (a1 > a0; 0 = up, clockwise; a0 may be
    // negative or > 360). r_in = 0 -> disc / pie slice. a1 - a0 >= 360 -> full ring (fast path).
    void ring(float cx, float cy, float r_in, float r_out, float a0, float a1, uint16_t c);
    // Same with round end caps (overall length kept)
    void arc_round(float cx, float cy, float r_in, float r_out, float a0, float a1, uint16_t c);
    void disc(float cx, float cy, float r, uint16_t c);
    void circle(float cx, float cy, float r, float width, uint16_t c); // outline
    // Thick line with round ends; r = half thickness (0.6 ~ a 1 px line)
    void capsule(float x0, float y0, float x1, float y1, float r, uint16_t c);
    inline void line(float x0, float y0, float x1, float y1, uint16_t c) { capsule(x0, y0, x1, y1, 0.6f, c); }
    // Point on a circle around (cx, cy) at `deg` (0 = up, clockwise)
    float px(float cx, float r, float deg);
    float py(float cy, float r, float deg);
    float angle_deg(float dx, float dy); // direction of (dx, dy) in the same convention

    // ---- text (U8g2 fonts, UTF-8)
    int text_width(const uint8_t* font, const char* s);
    // Left end of the baseline at (x, base). `height` = font height above the baseline
    // (used to skip bands the text can't touch).
    void text(const uint8_t* font, const char* s, int x, int base, uint16_t c, int height = 44);
    void text_c(const uint8_t* font, const char* s, int cx, int base, uint16_t c, int height = 44);
    // Half width of the visible circle at row y (for fitting text): sqrt(120^2 - (y-120)^2)
    float chord_half(float y, float r = 118.0f);

    // Time spent in ring / capsule / text since the last reset (#LCDPROF)
    extern uint32_t g_prof_us[3];

    inline const char* tr(uint8_t lang, const char* uk, const char* en) { return lang == 1 ? en : uk; }
} // namespace rgfx

#endif
