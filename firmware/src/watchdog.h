#pragma once

#include <Arduino.h>

// Hardware watchdog (WATCHDOG_TIMEOUT_MS in config.h, 0 = off). The main loop feeds it
// once per pass, but only while core 1 keeps up with the sensor samples, so a hang on
// either core reboots the mouse. Known long blocking work pauses it.
namespace wdt {
    extern bool g_caused_reboot; // the previous run ended with a watchdog reset (set in setup)

    void start();             // enable / re-enable after pause()
    void pause();             // disable around long blocking work (calibration fit, serial update)
    void feed(uint32_t now);  // call every loop pass
} // namespace wdt
