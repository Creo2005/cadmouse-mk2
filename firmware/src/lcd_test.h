#pragma once

#include <Arduino.h>

// Bring-up test for the Waveshare 1.28" round LCD (GC9A01, 240x240) on SPI1:
// D17 SCK, D15 MOSI, D18 CS, D16 DC, D14 RST, D13 BL. Raw Pico SDK SPI, no library;
// only meant to check the wiring and the image orientation before the real back-end.
namespace lcd_test {
    // Init the panel and draw the orientation pattern. colorCycle = first fill the
    // whole screen red, green, blue, white (~0.5 s each). Returns false on boards
    // without the back pads (RP2040).
    bool run(bool colorCycle);
} // namespace lcd_test
