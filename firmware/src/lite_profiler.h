#pragma once

#include "config.h"

#include <Arduino.h>

#if defined(ENABLE_PERFORMANCE_PROFILING) && (PERFORMANCE_PROFILING_LEVEL == 1)
// Profiling level 1: filtered-sample rate statistics on the serial port
void lite_profiler_on_new_filtered_value(uint32_t now_ms);
#endif
