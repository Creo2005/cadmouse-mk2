#include "watchdog.h"

#include "config.h"
#include "core_mailbox.h"

#include "hardware/watchdog.h"

// Hardware watchdog (WATCHDOG_TIMEOUT_MS): fed once per loop while core 1 keeps up with
// the sensor samples; paused around known long blocking work.
namespace wdt {
    namespace {
        bool g_running = false;
    }
    bool g_caused_reboot = false;

    void start()
    {
#if WATCHDOG_TIMEOUT_MS > 0
        watchdog_enable(WATCHDOG_TIMEOUT_MS, true); // paused while a debugger halts the CPU
        g_running = true;
#endif
    }

    void pause()
    {
        if (g_running) {
            watchdog_disable();
            g_running = false;
        }
    }

    void feed(uint32_t now)
    {
        if (g_running && CoreMailbox::core1Responsive(now, WATCHDOG_CORE1_STALL_MS)) {
            watchdog_update();
        }
    }
} // namespace wdt
