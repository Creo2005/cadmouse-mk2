#pragma once

#include <Arduino.h>

#include "config.h"
#include "wake_detector.h"

class HallSensorController;
class LEDController;

class SleepController {
public:
    enum class Result {
        WAITING,
        WAKE_REQUESTED,
        SENSOR_TIMEOUT,
    };

    // button_active: a physical button is pressed. HID reports must not count: one still
    // pending (e.g. sent when the USB host resumes) would wake the mouse by itself.
    // hold_awake: keep full clocks (e.g. the display's switch-off animation is still running)
    Result update(uint32_t now_ms, bool button_active, HallSensorController& hall_controller, LEDController& led_controller, bool hold_awake = false);
    bool wakeGraceActive(uint32_t now_ms) const;
    uint32_t pollIntervalMs() const; // shorter while a possible motion is being confirmed

    // Diagnostics (#STATE)
    uint32_t wakeCount() const { return m_wake_count; }
    bool lastWakeByMotion() const { return m_last_wake_by_motion; } // false = button
    const WakeDetector& detector() const { return m_detector; }

private:
    bool m_session_initialized{false};
    uint32_t m_last_sensor_success_time_ms{0};
    uint32_t m_last_wake_time_ms{0};
    uint32_t m_wake_count{0};
    bool m_last_wake_by_motion{false};
    WakeDetector m_detector{SLEEP_WAKE_THRESHOLD, SLEEP_BASELINE_ALPHA, SLEEP_WAKE_CONFIRM_SAMPLES};

    void resetSession();
};