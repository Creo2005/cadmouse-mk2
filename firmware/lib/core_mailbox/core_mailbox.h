#pragma once

#include <Arduino.h>

namespace CoreMailbox {

    struct RawSensorData {
        float values[9];
        uint32_t timestamp_us;
    };

    struct FilteredData {
        float state[12];
        float dt;
    };

    void setCore1Sleeping(bool sleeping);
    bool core1Sleeping();

    // Core 0 asks Core 1 to re-initialize the EKF (e.g. after a new calibration).
    void requestFilterReset();
    // Core 1: returns true once per request and clears it.
    bool consumeFilterResetRequest();

    void publishRaw(const float (&values)[9], uint32_t timestamp_us);
    bool consumeRaw(uint32_t& last_sequence, RawSensorData& data);

    // Core 0 watchdog check: false once a published raw sample has stayed unprocessed
    // by Core 1 for longer than stall_ms (Core 1 sleeping counts as healthy).
    bool core1Responsive(uint32_t now_ms, uint32_t stall_ms);

    // Core 1: sleep until Core 0 publishes a sample or requests something (or an IRQ)
    void waitForWork();

    void publishFiltered(const float (&state)[12], float dt);
    bool consumeFiltered(uint32_t& last_sequence, FilteredData& data);

} // namespace CoreMailbox