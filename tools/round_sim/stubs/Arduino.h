// Minimal Arduino / arduino-pico environment for rendering the round LCD screens on the PC
// (tools/round_sim). Only what round_display, round_gfx, round_home, round_saver and the
// Arduino_GFX drawing core need. Time is virtual: the harness sets it with sim_set_millis().
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

typedef unsigned int uint;
typedef bool boolean;
typedef uint8_t byte;

#define PROGMEM
#define PGM_P const char*
#define pgm_read_byte(a) (*(const uint8_t*)(a))
#define pgm_read_word(a) (*(const uint16_t*)(a))
#define pgm_read_dword(a) (*(const uint32_t*)(a))
#define pgm_read_pointer(a) (*(void* const*)(a))
#define __not_in_flash_func(f) f
#define __not_in_flash(s)
#define F(s) s
#ifndef PI
#define PI 3.1415926535897932384626433832795
#endif
#define DEG_TO_RAD 0.017453292519943295769236907684886
#define HIGH 1
#define LOW 0
#define OUTPUT 1
#define INPUT 0

using std::max;
using std::min;
template <typename T, typename A, typename B>
inline T constrain(T v, A lo, B hi) { return v < lo ? lo : (v > hi ? hi : v); }

uint32_t millis();
uint32_t micros();
uint32_t time_us_32();
void sim_set_millis(uint32_t ms);
inline void delay(uint32_t) {}
inline void delayMicroseconds(uint32_t) {}
inline void tight_loop_contents() {}
inline void pinMode(int, int) {}
inline void digitalWrite(int, int) {}

long random(long howbig);
long random(long howsmall, long howbig);
void randomSeed(unsigned long seed);

inline int strcasecmp_sim(const char* a, const char* b)
{
    while (*a && *b) {
        const int ca = (*a >= 'A' && *a <= 'Z') ? *a + 32 : *a, cb = (*b >= 'A' && *b <= 'Z') ? *b + 32 : *b;
        if (ca != cb) return ca - cb;
        ++a;
        ++b;
    }
    return *a - *b;
}

class __FlashStringHelper;
class String {
public:
    String(const char* s = "") : m_s(s ? s : "") {}
    unsigned length() const { return static_cast<unsigned>(strlen(m_s)); }
    const char* c_str() const { return m_s; }

private:
    const char* m_s;
};

class Print {
public:
    virtual ~Print() {}
    virtual size_t write(uint8_t) = 0;
    virtual size_t write(const uint8_t* buf, size_t n)
    {
        size_t k = 0;
        while (n--) k += write(*buf++);
        return k;
    }
    size_t write(const char* s) { return s ? write(reinterpret_cast<const uint8_t*>(s), strlen(s)) : 0; }
    size_t print(const char* s) { return write(s); }
    size_t print(char c) { return write(static_cast<uint8_t>(c)); }
    size_t print(const String& s) { return write(s.c_str()); }
    size_t print(const __FlashStringHelper* s) { return write(reinterpret_cast<const char*>(s)); }
    size_t print(int v) { return printf("%d", v); }
    size_t print(unsigned v) { return printf("%u", v); }
    size_t print(long v) { return printf("%ld", v); }
    size_t print(unsigned long v) { return printf("%lu", v); }
    size_t print(double v, int d = 2) { return printf("%.*f", d, v); }
    size_t println(const char* s = "") { return print(s) + print("\r\n"); }
    size_t printf(const char* fmt, ...)
    {
        char buf[256];
        va_list ap;
        va_start(ap, fmt);
        const int n = vsnprintf(buf, sizeof(buf), fmt, ap);
        va_end(ap);
        return n > 0 ? write(reinterpret_cast<const uint8_t*>(buf), strlen(buf)) : 0;
    }
};

class SimSerial : public Print {
public:
    size_t write(uint8_t c) override { return fputc(c, stderr) == EOF ? 0 : 1; }
    using Print::write;
    operator bool() const { return true; }
    void flush() {}
};
extern SimSerial Serial;

struct SimRp2040 {
    uint32_t hwrand32() { return static_cast<uint32_t>(::random(0x7FFFFFFF)) * 2654435761u; }
    void reboot() {}
};
extern SimRp2040 rp2040;
