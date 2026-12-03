// Off-screen 128x64 U8g2 buffer for the hidden game on the round LCD: the game draws into it
// as on the OLED; RoundDisplay scales the buffer into the circle. Kept in its own file because
// U8g2lib.h and Arduino_GFX.h can't share a translation unit.

#include "config.h"

#if ROUND_LCD_ENABLED

#include <U8g2lib.h>

namespace {
    class U8G2_Offscreen : public U8G2 {
    public:
        U8G2_Offscreen() : U8G2()
        {
            // SSD1306 layout (8 pages x 128), no bus: sendBuffer() only keeps the picture here
            u8g2_Setup_ssd1306_128x64_noname_f(&u8g2, U8G2_R0, u8x8_byte_empty, u8x8_dummy_cb);
        }
    };

    U8G2_Offscreen g_game_u8g2;
    bool g_init = false;
} // namespace

U8G2* round_game_u8g2()
{
    if (!g_init) {
        g_init = true;
        g_game_u8g2.initDisplay();
        g_game_u8g2.clearBuffer();
    }
    return &g_game_u8g2;
}

const uint8_t* round_game_buffer() { return g_game_u8g2.getBufferPtr(); }

#endif
