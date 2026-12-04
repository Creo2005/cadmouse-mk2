#pragma once

#include "config.h"

#include <Adafruit_TinyUSB.h>
#include <Arduino.h>

class HIDController {
public:
    struct ReportAxes {
        int16_t x;
        int16_t y;
        int16_t z;
        int16_t rx;
        int16_t ry;
        int16_t rz;
    };

    struct ReportButtons {
        uint32_t bits; // button bits; the low SPACEMOUSE_BUTTON_REPORT_BITS are sent as report ID 3
    };

    bool begin();
    void task();
    void sendReport(float filtered_state[12], uint16_t buttons, bool forceUpdate);

    uint32_t get_last_report_time_ms();

    // Output gain applied to all six axes (sensitivity mode); result is clamped to AXIS_LIMIT.
    void setOutputGain(float gain);

    // Commands from 3DxWare (only with HID_HOST_COMMANDS_ENABLED).
    // LED output report (ID 4): true once per change, leds_on = requested state.
    bool consumeLedCommand(bool& leds_on);
    // Last SET_REPORT of any kind (for logging / command mapping).
    bool consumeHostCommand(uint8_t& report_id, uint8_t& report_type, uint8_t data[8], uint8_t& len);
    // Last GET_REPORT request (for logging).
    bool consumeHostGet(uint8_t& report_id, uint8_t& report_type);
    // Last host SET / GET reports with their time (serial #HOSTLOG), oldest first
    void printHostLog(Print& out);

private:
    Adafruit_USBD_HID m_hid;

    uint32_t m_last_sent_time_ms{0}; // Timestamp of the last sent report
    float m_output_gain{1.0f};       // Sensitivity mode gain
    ReportAxes m_report_axes;
    ReportButtons m_report_buttons;
    bool m_force_update_pending{false}; // forced axes update waiting for a free endpoint
    bool m_rotation_pending{false};     // split reports: rotation half (ID 2) still to send

    ReportAxes makeReportAxes(float filtered_state[12]);
    ReportButtons makeReportButtons(uint16_t buttons);

    bool axesChanged(const ReportAxes& new_axes, const uint32_t now);
    bool buttonsChanged(const ReportButtons& new_buttons);
};