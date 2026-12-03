// Pico SDK hardware stubs for tools/round_sim. SPI1 + DMA feed a tiny GC9A01 emulator
// (CASET / RASET / RAMWR + 16-bit pixel DMA) that writes into the PC frame buffer, so the
// real RoundDisplay frame pipeline (band hashing, partial updates) is exercised unchanged.
#pragma once

#include <Arduino.h>

struct spi_hw_t {
    volatile uint32_t dr;
    volatile uint32_t icr;
};
struct spi_inst_t {
    spi_hw_t hw;
};
extern spi_inst_t g_sim_spi1;
#define spi1 (&g_sim_spi1)
#define spi0 (&g_sim_spi1)
inline spi_hw_t* spi_get_hw(spi_inst_t* s) { return &s->hw; }
enum { SPI_CPOL_0 = 0, SPI_CPHA_0 = 0, SPI_MSB_FIRST = 1 };
#define SPI_SSPICR_RORIC_BITS 1u
inline uint spi_init(spi_inst_t*, uint baud) { return baud; }
inline void spi_set_format(spi_inst_t*, uint, int, int, int) {}
inline uint spi_get_baudrate(const spi_inst_t*) { return 60000000; }
inline bool spi_is_busy(const spi_inst_t*) { return false; }
inline bool spi_is_readable(const spi_inst_t*) { return false; }
inline uint spi_get_dreq(spi_inst_t*, bool) { return 0; }
int spi_write_blocking(spi_inst_t* s, const uint8_t* src, size_t len); // sim.cpp

enum { GPIO_OUT = 1, GPIO_IN = 0, GPIO_FUNC_SPI = 1, GPIO_FUNC_PWM = 4 };
void gpio_put(uint pin, bool value); // sim.cpp (tracks the D/C line)
inline void gpio_init(uint) {}
inline void gpio_set_dir(uint, bool) {}
inline void gpio_set_function(uint, int) {}

inline uint pwm_gpio_to_slice_num(uint pin) { return (pin >> 1) & 7; }
inline void pwm_set_wrap(uint, uint16_t) {}
inline void pwm_set_clkdiv(uint, float) {}
void pwm_set_gpio_level(uint pin, uint16_t level); // sim.cpp (backlight)
inline void pwm_set_enabled(uint, bool) {}

typedef struct {
    uint32_t ctrl;
} dma_channel_config;
enum { DMA_SIZE_8 = 0, DMA_SIZE_16 = 1, DMA_SIZE_32 = 2 };
inline int dma_claim_unused_channel(bool) { return 0; }
inline dma_channel_config dma_channel_get_default_config(uint) { return {0}; }
inline void channel_config_set_transfer_data_size(dma_channel_config*, int) {}
inline void channel_config_set_dreq(dma_channel_config*, uint) {}
inline void channel_config_set_read_increment(dma_channel_config*, bool) {}
inline void channel_config_set_write_increment(dma_channel_config*, bool) {}
void dma_channel_configure(uint ch, const dma_channel_config* cfg, volatile void* write_addr, const volatile void* read_addr, uint count, bool trigger); // sim.cpp
inline bool dma_channel_is_busy(uint) { return false; }

enum { CLOCKS_FC0_SRC_VALUE_CLK_SYS = 1, CLOCKS_FC0_SRC_VALUE_CLK_PERI = 2 };
inline uint32_t frequency_count_khz(uint src) { return src == CLOCKS_FC0_SRC_VALUE_CLK_SYS ? 240000 : 120000; }
