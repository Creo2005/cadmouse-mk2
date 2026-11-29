#include <Arduino.h>
#include <Adafruit_TinyUSB.h>

// Upload "touch 1200" (TinyUSB_Port_EnterDFU, wrapped by the linker via -Wl,--wrap):
// the library resets straight into the USB bootloader, which reconnects within a few ms.
// Hubs debounce connection changes for ~100 ms, so the host never saw a disconnect and
// talked to the bootloader as if it were the old device – on the user's external hub the
// port then failed ("Device Descriptor Request Failed", code 43) until the hub was reset.
// Disconnect first and stay off long enough for a clean unplug. Runs in the USB IRQ task.
extern "C" {
#include "pico/bootrom.h"
#include "pico/time.h"
}
extern "C" void __wrap__Z21TinyUSB_Port_EnterDFUv(void)
{
    tud_disconnect();
    busy_wait_ms(300); // 1.5 s was tested: same failure rate on the external hub
    reset_usb_boot(0, 0);
    while (true) {
    }
}
