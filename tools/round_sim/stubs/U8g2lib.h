#pragma once
// U8g2 is not built for the PC renderer; Arduino_GFX only needs to see this header to
// enable its own U8g2 font decoder. The game (U8G2 drawing) is not rendered.
#include <Arduino.h>
class U8G2 {
public:
    void clearBuffer() {}
};
