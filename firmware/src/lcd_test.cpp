#include "lcd_test.h"

#if defined(BOARD_RP2350)

#include <initializer_list>

#include "hardware/gpio.h"
#include "hardware/spi.h"

namespace {
    constexpr uint8_t kSck = 10;  // D17
    constexpr uint8_t kMosi = 11; // D15
    constexpr uint8_t kCs = 9;    // D18
    constexpr uint8_t kDc = 12;   // D16
    constexpr uint8_t kRst = 16;  // D14
    constexpr uint8_t kBl = 17;   // D13
    constexpr int kSize = 240;

    // RGB565, sent big-endian
    constexpr uint16_t kBlack = 0x0000, kWhite = 0xFFFF, kRed = 0xF800, kGreen = 0x07E0,
                       kBlue = 0x001F, kNavy = 0x000F, kYellow = 0xFFE0;

    void cmd(uint8_t c, const uint8_t* data = nullptr, size_t len = 0)
    {
        gpio_put(kCs, 0);
        gpio_put(kDc, 0);
        spi_write_blocking(spi1, &c, 1);
        if (len) {
            gpio_put(kDc, 1);
            spi_write_blocking(spi1, data, len);
        }
        gpio_put(kCs, 1);
    }

    // Init sequence from Waveshare's LCD_1in28 example: {cmd, n, data...}, 0xFF n=0xFF ends
    const uint8_t kInit[] = {
        0xEF, 0, 0xEB, 1, 0x14, 0xFE, 0, 0xEF, 0, 0xEB, 1, 0x14,
        0x84, 1, 0x40, 0x85, 1, 0xFF, 0x86, 1, 0xFF, 0x87, 1, 0xFF, 0x88, 1, 0x0A,
        0x89, 1, 0x21, 0x8A, 1, 0x00, 0x8B, 1, 0x80, 0x8C, 1, 0x01, 0x8D, 1, 0x01,
        0x8E, 1, 0xFF, 0x8F, 1, 0xFF, 0xB6, 2, 0x00, 0x20,
        0x36, 1, 0x08, // MADCTL: BGR, no rotation
        0x3A, 1, 0x05, // 16 bit/pixel
        0x90, 4, 0x08, 0x08, 0x08, 0x08, 0xBD, 1, 0x06, 0xBC, 1, 0x00,
        0xFF, 3, 0x60, 0x01, 0x04, 0xC3, 1, 0x13, 0xC4, 1, 0x13, 0xC9, 1, 0x22,
        0xBE, 1, 0x11, 0xE1, 2, 0x10, 0x0E, 0xDF, 3, 0x21, 0x0C, 0x02,
        0xF0, 6, 0x45, 0x09, 0x08, 0x08, 0x26, 0x2A, 0xF1, 6, 0x43, 0x70, 0x72, 0x36, 0x37, 0x6F,
        0xF2, 6, 0x45, 0x09, 0x08, 0x08, 0x26, 0x2A, 0xF3, 6, 0x43, 0x70, 0x72, 0x36, 0x37, 0x6F,
        0xED, 2, 0x1B, 0x0B, 0xAE, 1, 0x77, 0xCD, 1, 0x63,
        0x70, 9, 0x07, 0x07, 0x04, 0x0E, 0x0F, 0x09, 0x07, 0x08, 0x03, 0xE8, 1, 0x34,
        0x62, 12, 0x18, 0x0D, 0x71, 0xED, 0x70, 0x70, 0x18, 0x0F, 0x71, 0xEF, 0x70, 0x70,
        0x63, 12, 0x18, 0x11, 0x71, 0xF1, 0x70, 0x70, 0x18, 0x13, 0x71, 0xF3, 0x70, 0x70,
        0x64, 7, 0x28, 0x29, 0xF1, 0x01, 0xF1, 0x00, 0x07,
        0x66, 10, 0x3C, 0x00, 0xCD, 0x67, 0x45, 0x45, 0x10, 0x00, 0x00, 0x00,
        0x67, 10, 0x00, 0x3C, 0x00, 0x00, 0x00, 0x01, 0x54, 0x10, 0x32, 0x98,
        0x74, 7, 0x10, 0x85, 0x80, 0x00, 0x00, 0x4E, 0x00, 0x98, 2, 0x3E, 0x07,
        0x35, 0, // tearing effect line on
        0x21, 0, // display inversion on (this panel needs it for correct colors)
        0xFF, 0xFF,
    };

    void init_panel()
    {
        spi_init(spi1, 40 * 1000 * 1000);
        spi_set_format(spi1, 8, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
        gpio_set_function(kSck, GPIO_FUNC_SPI);
        gpio_set_function(kMosi, GPIO_FUNC_SPI);
        for (uint8_t pin : {kCs, kDc, kRst, kBl}) {
            gpio_init(pin);
            gpio_set_dir(pin, GPIO_OUT);
            gpio_put(pin, 1);
        }
        gpio_put(kBl, 0);
        gpio_put(kRst, 0);
        delay(20);
        gpio_put(kRst, 1);
        delay(120);

        const uint8_t* p = kInit;
        while (!(p[0] == 0xFF && p[1] == 0xFF)) {
            cmd(p[0], p + 2, p[1]);
            p += 2 + p[1];
        }
        cmd(0x11); // sleep out
        delay(120);
        cmd(0x29); // display on
        delay(20);
    }

    void begin_frame()
    {
        const uint8_t win[4] = {0, 0, 0, kSize - 1};
        cmd(0x2A, win, 4); // columns 0..239
        cmd(0x2B, win, 4); // rows 0..239
        uint8_t c = 0x2C;  // memory write, pixels follow
        gpio_put(kCs, 0);
        gpio_put(kDc, 0);
        spi_write_blocking(spi1, &c, 1);
        gpio_put(kDc, 1);
    }

    void end_frame() { gpio_put(kCs, 1); }

    void fill(uint16_t color)
    {
        uint8_t line[kSize * 2];
        for (int x = 0; x < kSize; ++x) {
            line[2 * x] = color >> 8;
            line[2 * x + 1] = color & 0xFF;
        }
        begin_frame();
        for (int y = 0; y < kSize; ++y) {
            spi_write_blocking(spi1, line, sizeof(line));
        }
        end_frame();
    }

    // Orientation pattern: navy background, white ring at the visible edge, white arrow
    // pointing to image row 0 ("top"), red bar on the image's left side, green dot at
    // the right, yellow crosshair at the center.
    uint16_t pattern(int x, int y)
    {
        const int dx = x - 120, dy = y - 120;
        const int r2 = dx * dx + dy * dy;
        if (r2 >= 112 * 112 && r2 <= 117 * 117) return kWhite;
        // arrow: triangle tip at y 14, base y 60, then a shaft down to y 100
        if (y >= 14 && y <= 60 && abs(dx) <= (y - 14) * 3 / 4) return kWhite;
        if (y > 60 && y <= 100 && abs(dx) <= 8) return kWhite;
        if (x >= 14 && x <= 34 && abs(dy) <= 40) return kRed;
        if ((x - 210) * (x - 210) + dy * dy <= 12 * 12) return kGreen;
        if ((abs(dx) <= 1 && abs(dy) <= 20) || (abs(dy) <= 1 && abs(dx) <= 20)) return kYellow;
        if (r2 > 117 * 117) return kBlack;
        return kNavy;
    }

    void draw_pattern()
    {
        uint8_t line[kSize * 2];
        begin_frame();
        for (int y = 0; y < kSize; ++y) {
            for (int x = 0; x < kSize; ++x) {
                const uint16_t c = pattern(x, y);
                line[2 * x] = c >> 8;
                line[2 * x + 1] = c & 0xFF;
            }
            spi_write_blocking(spi1, line, sizeof(line));
        }
        end_frame();
    }
} // namespace

namespace lcd_test {
    bool run(bool colorCycle)
    {
        init_panel();
        fill(kBlack);
        gpio_put(kBl, 1);
        if (colorCycle) {
            for (uint16_t c : {kRed, kGreen, kBlue, kWhite}) {
                fill(c);
                delay(500);
            }
        }
        draw_pattern();
        return true;
    }
} // namespace lcd_test

#else

namespace lcd_test {
    bool run(bool) { return false; }
} // namespace lcd_test

#endif
