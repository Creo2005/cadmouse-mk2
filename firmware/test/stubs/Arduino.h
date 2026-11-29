// Minimal Arduino.h for the host-side unit tests (pio test -e native).
// Only what the filter code (dipole model, EKF, normalization, rest offset) needs.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

struct NativeSerialStub {
    template<typename... T> void print(T...) {}
    template<typename... T> void println(T...) {}
    template<typename... T> void printf(T...) {}
};
inline NativeSerialStub Serial;

inline uint32_t millis() { return 0; }
inline uint32_t micros() { return 0; }
