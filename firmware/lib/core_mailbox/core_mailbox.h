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

    void publishFiltered(const float (&state)[12], float dt);
    bool consumeFiltered(uint32_t& last_sequence, FilteredData& data);

} // namespace CoreMailbox