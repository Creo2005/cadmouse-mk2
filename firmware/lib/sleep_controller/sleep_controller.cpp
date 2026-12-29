#include "sleep_controller.h"

#include <math.h>

#include "config.h"
#include "hall_controller.h"
#include "led_controller.h"
#include "power_manager.h"

SleepController::Result SleepController::update(uint32_t now_ms, bool button_active, HallSensorController& hall_controller, LEDController& led_controller, bool hold_awake)
{
    hall_controller.enterLowPowerMode();
    if (hall_controller.isInLowPowerMode() && !led_controller.is_fading() && !hold_awake) {
        PowerManager::enterSleep();
    }

    if (!m_session_initialized) {
        m_session_initialized = true;
        m_detector.reset();
        m_last_sensor_success_time_ms = now_ms;
    }

    bool motion_detected = false;
    if (PowerManager::sleepActive() || now_ms - m_last_sensor_success_time_ms >= pollIntervalMs()) {
        float raw_sensor_data[9];
        const uint8_t sensor_status = hall_controller.read(raw_sensor_data);

        if (sensor_status == HALL_STATUS_OK) {
            m_last_sensor_success_time_ms = now_ms;

            motion_detected = m_detector.add(raw_sensor_data);
        }
    }

    if (now_ms - m_last_sensor_success_time_ms > SLEEP_SENSOR_ERROR_TIMEOUT_MS) {
        resetSession();
        return Result::SENSOR_TIMEOUT;
    }

    if (!motion_detected && !button_active) {
        return Result::WAITING;
    }

    ++m_wake_count;
    m_last_wake_by_motion = motion_detected;
    PowerManager::exitSleep();
    hall_controller.enterFastMode();
    m_last_wake_time_ms = now_ms;
    resetSession();
    return Result::WAKE_REQUESTED;
}

bool SleepController::wakeGraceActive(uint32_t now_ms) const
{
    return now_ms - m_last_wake_time_ms <= SLEEP_WAKE_GRACE_MS;
}

void SleepController::resetSession()
{
    m_session_initialized = false;
    m_detector.reset();
}

uint32_t SleepController::pollIntervalMs() const
{
    return m_detector.confirming() ? SLEEP_CONFIRM_INTERVAL_MS : SLEEP_SAMPLE_INTERVAL_MS;
}