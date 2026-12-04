#include "hid_controller.h"

namespace {
    // Report layout mimics the emulated 3Dconnexion model (see SPACEMOUSE_MODEL in config.h).
    // 3DxWare parses these reports by byte position, so sizes and IDs must match.
    //
    // SpaceMouse Compact (split axis reports):
    //   ID 1: X, Y, Z    as int16 LE in [-AXIS_LIMIT, AXIS_LIMIT]  (6 bytes)
    //   ID 2: Rx, Ry, Rz as int16 LE in [-AXIS_LIMIT, AXIS_LIMIT]  (6 bytes)
    //   ID 3: 2 button bits + 14 padding bits                      (2 bytes)
    //
    // SpaceMouse Pro Wireless (cabled):
    //   ID 1: X, Y, Z, Rx, Ry, Rz as int16 LE                      (12 bytes)
    //   ID 3: 32 button bits                                       (4 bytes)
    const uint8_t hid_report_descriptor[] = {
      HID_USAGE_PAGE(HID_USAGE_PAGE_DESKTOP),             // USAGE_PAGE (Generic Desktop)
      HID_USAGE(HID_USAGE_DESKTOP_MULTI_AXIS_CONTROLLER), // USAGE (Multi-axis Controller)
      HID_COLLECTION(HID_COLLECTION_APPLICATION),         // COLLECTION (Application)

#if SPACEMOUSE_SPLIT_AXIS_REPORTS
      HID_COLLECTION(HID_COLLECTION_PHYSICAL),           // COLLECTION (Physical)
      HID_REPORT_ID(0x01)                                // REPORT_ID (1) - translation
      HID_LOGICAL_MIN_N(-AXIS_LIMIT, 2),                 // LOGICAL_MINIMUM
      HID_LOGICAL_MAX_N(AXIS_LIMIT, 2),                  // LOGICAL_MAXIMUM
      HID_USAGE(HID_USAGE_DESKTOP_X),                    // USAGE (X)
      HID_USAGE(HID_USAGE_DESKTOP_Y),                    // USAGE (Y)
      HID_USAGE(HID_USAGE_DESKTOP_Z),                    // USAGE (Z)
      HID_REPORT_SIZE(16),                               // REPORT_SIZE (16)
      HID_REPORT_COUNT(3),                               // REPORT_COUNT (3)
      HID_INPUT(HID_DATA | HID_VARIABLE | HID_ABSOLUTE), // INPUT (Data,Var,Abs)
      HID_COLLECTION_END,                                // END_COLLECTION

      HID_COLLECTION(HID_COLLECTION_PHYSICAL),           // COLLECTION (Physical)
      HID_REPORT_ID(0x02)                                // REPORT_ID (2) - rotation
      HID_LOGICAL_MIN_N(-AXIS_LIMIT, 2),                 // LOGICAL_MINIMUM
      HID_LOGICAL_MAX_N(AXIS_LIMIT, 2),                  // LOGICAL_MAXIMUM
      HID_USAGE(HID_USAGE_DESKTOP_RX),                   // USAGE (Rx)
      HID_USAGE(HID_USAGE_DESKTOP_RY),                   // USAGE (Ry)
      HID_USAGE(HID_USAGE_DESKTOP_RZ),                   // USAGE (Rz)
      HID_REPORT_SIZE(16),                               // REPORT_SIZE (16)
      HID_REPORT_COUNT(3),                               // REPORT_COUNT (3)
      HID_INPUT(HID_DATA | HID_VARIABLE | HID_ABSOLUTE), // INPUT (Data,Var,Abs)
      HID_COLLECTION_END,                                // END_COLLECTION
#else
      HID_COLLECTION(HID_COLLECTION_PHYSICAL),           // COLLECTION (Physical)
      HID_REPORT_ID(0x01)                                // REPORT_ID (1)
      HID_LOGICAL_MIN_N(-AXIS_LIMIT, 2),                 // LOGICAL_MINIMUM
      HID_LOGICAL_MAX_N(AXIS_LIMIT, 2),                  // LOGICAL_MAXIMUM
      HID_USAGE(HID_USAGE_DESKTOP_X),                    // USAGE (X)
      HID_USAGE(HID_USAGE_DESKTOP_Y),                    // USAGE (Y)
      HID_USAGE(HID_USAGE_DESKTOP_Z),                    // USAGE (Z)
      HID_USAGE(HID_USAGE_DESKTOP_RX),                   // USAGE (Rx)
      HID_USAGE(HID_USAGE_DESKTOP_RY),                   // USAGE (Ry)
      HID_USAGE(HID_USAGE_DESKTOP_RZ),                   // USAGE (Rz)
      HID_REPORT_SIZE(16),                               // REPORT_SIZE (16)
      HID_REPORT_COUNT(6),                               // REPORT_COUNT (6)
      HID_INPUT(HID_DATA | HID_VARIABLE | HID_ABSOLUTE), // INPUT (Data,Var,Abs)
      HID_COLLECTION_END,                                // END_COLLECTION
#endif

      HID_COLLECTION(HID_COLLECTION_PHYSICAL),           // COLLECTION (Physical)
      HID_REPORT_ID(0x03)                                // REPORT_ID (3)
      HID_USAGE_PAGE(HID_USAGE_PAGE_BUTTON),             // USAGE_PAGE (Button)
      HID_USAGE_MIN(1),                                  // USAGE_MINIMUM (Button 1)
#if SPACEMOUSE_BUTTON_REPORT_BITS == 16
      HID_USAGE_MAX(2),                                   // USAGE_MAXIMUM (Button 2)
      HID_LOGICAL_MIN(0),                                 // LOGICAL_MINIMUM (0)
      HID_LOGICAL_MAX(1),                                 // LOGICAL_MAXIMUM (1)
      HID_REPORT_SIZE(1),                                 // REPORT_SIZE (1)
      HID_REPORT_COUNT(2),                                // REPORT_COUNT (2)
      HID_INPUT(HID_DATA | HID_VARIABLE | HID_ABSOLUTE),  // INPUT (Data,Var,Abs)
      HID_REPORT_COUNT(14),                               // REPORT_COUNT (14) padding
      HID_INPUT(HID_CONSTANT | HID_ARRAY | HID_ABSOLUTE), // INPUT (Const,Array,Abs)
#else
      HID_USAGE_MAX(32),                                 // USAGE_MAXIMUM (Button 32)
      HID_LOGICAL_MIN(0),                                // LOGICAL_MINIMUM (0)
      HID_LOGICAL_MAX(1),                                // LOGICAL_MAXIMUM (1)
      HID_REPORT_SIZE(1),                                // REPORT_SIZE (1)
      HID_REPORT_COUNT(32),                              // REPORT_COUNT (32)
      HID_INPUT(HID_DATA | HID_VARIABLE | HID_ABSOLUTE), // INPUT (Data,Var,Abs)
#endif
      HID_COLLECTION_END, // END_COLLECTION

#if HID_HOST_COMMANDS_ENABLED
      // ID 4: LED output report sent by 3DxWare ("LEDs Active"), 1 bit + 7 padding
      HID_COLLECTION(HID_COLLECTION_PHYSICAL),            // COLLECTION (Physical)
      HID_REPORT_ID(0x04)                                 // REPORT_ID (4)
      HID_USAGE_PAGE(HID_USAGE_PAGE_LED),                 // USAGE_PAGE (LEDs)
      HID_USAGE(0x4B),                                    // USAGE (Generic Indicator)
      HID_LOGICAL_MIN(0),                                 // LOGICAL_MINIMUM (0)
      HID_LOGICAL_MAX(1),                                 // LOGICAL_MAXIMUM (1)
      HID_REPORT_SIZE(1),                                 // REPORT_SIZE (1)
      HID_REPORT_COUNT(1),                                // REPORT_COUNT (1)
      HID_OUTPUT(HID_DATA | HID_VARIABLE | HID_ABSOLUTE), // OUTPUT (Data,Var,Abs)
      HID_REPORT_COUNT(7),                                // REPORT_COUNT (7) padding
      HID_OUTPUT(HID_CONSTANT),                           // OUTPUT (Const)
      HID_COLLECTION_END,                                 // END_COLLECTION

      // IDs 5..19: vendor feature reports used by 3DxWare for device commands
      // (e.g. "Calibrate"). Same layout as on 3Dconnexion devices: ID 5 is
      // 1 byte, the rest 7 bytes.
      HID_USAGE_PAGE_N(0xFF00, 2),             // USAGE_PAGE (Vendor Defined 0xFF00)
      HID_USAGE(0x01),                         // USAGE (0x01)
      HID_COLLECTION(HID_COLLECTION_LOGICAL),  // COLLECTION (Logical)
      HID_LOGICAL_MIN(0x80),                   // LOGICAL_MINIMUM (-128)
      HID_LOGICAL_MAX(0x7F),                   // LOGICAL_MAXIMUM (127)
      HID_REPORT_SIZE(8),                      // REPORT_SIZE (8)
      HID_USAGE(0x3A), HID_REPORT_ID(0x05) HID_REPORT_COUNT(1), HID_FEATURE(HID_DATA | HID_VARIABLE | HID_ABSOLUTE),
      HID_USAGE(0x20), HID_REPORT_ID(0x06) HID_REPORT_COUNT(7), HID_FEATURE(HID_DATA | HID_VARIABLE | HID_ABSOLUTE),
      HID_USAGE(0x21), HID_REPORT_ID(0x07) HID_REPORT_COUNT(7), HID_FEATURE(HID_DATA | HID_VARIABLE | HID_ABSOLUTE),
      HID_USAGE(0x22), HID_REPORT_ID(0x08) HID_REPORT_COUNT(7), HID_FEATURE(HID_DATA | HID_VARIABLE | HID_ABSOLUTE),
      HID_USAGE(0x23), HID_REPORT_ID(0x09) HID_REPORT_COUNT(7), HID_FEATURE(HID_DATA | HID_VARIABLE | HID_ABSOLUTE),
      HID_USAGE(0x24), HID_REPORT_ID(0x0A) HID_REPORT_COUNT(7), HID_FEATURE(HID_DATA | HID_VARIABLE | HID_ABSOLUTE),
      HID_USAGE(0x25), HID_REPORT_ID(0x0B) HID_REPORT_COUNT(7), HID_FEATURE(HID_DATA | HID_VARIABLE | HID_ABSOLUTE),
      HID_USAGE(0x26), HID_REPORT_ID(0x0C) HID_REPORT_COUNT(7), HID_FEATURE(HID_DATA | HID_VARIABLE | HID_ABSOLUTE),
      HID_USAGE(0x27), HID_REPORT_ID(0x0D) HID_REPORT_COUNT(7), HID_FEATURE(HID_DATA | HID_VARIABLE | HID_ABSOLUTE),
      HID_USAGE(0x28), HID_REPORT_ID(0x0E) HID_REPORT_COUNT(7), HID_FEATURE(HID_DATA | HID_VARIABLE | HID_ABSOLUTE),
      HID_USAGE(0x29), HID_REPORT_ID(0x0F) HID_REPORT_COUNT(7), HID_FEATURE(HID_DATA | HID_VARIABLE | HID_ABSOLUTE),
      HID_USAGE(0x2A), HID_REPORT_ID(0x10) HID_REPORT_COUNT(7), HID_FEATURE(HID_DATA | HID_VARIABLE | HID_ABSOLUTE),
      HID_USAGE(0x2B), HID_REPORT_ID(0x11) HID_REPORT_COUNT(7), HID_FEATURE(HID_DATA | HID_VARIABLE | HID_ABSOLUTE),
      HID_USAGE(0x2C), HID_REPORT_ID(0x12) HID_REPORT_COUNT(7), HID_FEATURE(HID_DATA | HID_VARIABLE | HID_ABSOLUTE),
      HID_USAGE(0x2D), HID_REPORT_ID(0x13) HID_REPORT_COUNT(7), HID_FEATURE(HID_DATA | HID_VARIABLE | HID_ABSOLUTE),
      HID_COLLECTION_END,                      // END_COLLECTION
#endif

      HID_COLLECTION_END, // END_COLLECTION
    };

#if HID_HOST_COMMANDS_ENABLED
    // Filled from the USB callbacks, consumed by the main loop.
    volatile bool s_led_pending = false;
    volatile bool s_led_on = true;
    volatile bool s_cmd_pending = false;
    volatile uint8_t s_cmd_id = 0;
    volatile uint8_t s_cmd_type = 0;
    volatile uint8_t s_cmd_len = 0;
    volatile uint8_t s_cmd_buf[8] = {0};
    volatile uint8_t s_feature_store[0x14][8] = {{0}}; // last value written per feature ID, echoed on GET
    volatile bool s_get_pending = false;
    volatile uint8_t s_get_id = 0;
    volatile uint8_t s_get_type = 0;

    // Ring of the last host transfers for #HOSTLOG (what 3DxWare sends, e.g. for "Calibrate")
    struct HostLogEntry {
        uint32_t ms;
        uint8_t get; // 0 = SET, 1 = GET
        uint8_t id, type, len;
        uint8_t data[8];
    };
    constexpr uint8_t kHostLogSize = 48;
    HostLogEntry s_host_log[kHostLogSize];
    volatile uint32_t s_host_log_n = 0; // entries written in total

    void host_log(bool get, uint8_t id, uint8_t type, uint8_t const* data, uint16_t len)
    {
        HostLogEntry& e = s_host_log[s_host_log_n % kHostLogSize];
        e.ms = millis();
        e.get = get ? 1 : 0;
        e.id = id;
        e.type = type;
        e.len = static_cast<uint8_t>(len > 8 ? 8 : len);
        for (uint8_t i = 0; i < 8; ++i) {
            e.data[i] = data && i < e.len ? data[i] : 0;
        }
        s_host_log_n = s_host_log_n + 1;
    }

    void on_set_report(uint8_t report_id, hid_report_type_t report_type, uint8_t const* buffer, uint16_t bufsize)
    {
        host_log(false, report_id, static_cast<uint8_t>(report_type), buffer, bufsize);
        // Log the raw transfer as received (ID as passed by TinyUSB + raw bytes)
        s_cmd_id = report_id;
        s_cmd_type = static_cast<uint8_t>(report_type);
        s_cmd_len = bufsize > 8 ? 8 : bufsize;
        for (uint16_t i = 0; i < s_cmd_len; ++i) {
            s_cmd_buf[i] = buffer[i];
        }
        s_cmd_pending = true;

        // Reports arriving on the OUT endpoint come with report_id = 0 and the
        // ID as the first byte; control SET_REPORTs may also repeat it.
        if (report_id == 0 && bufsize > 0) {
            report_id = buffer[0];
            buffer++;
            bufsize--;
        }
        else if (bufsize > 1 && buffer[0] == report_id) {
            buffer++;
            bufsize--;
        }
        if (report_id == 0x04 && bufsize >= 1) {
            s_led_on = (buffer[0] & 0x01) != 0;
            s_led_pending = true;
        }
        if (report_id < 0x14) {
            for (uint16_t i = 0; i < 8; ++i) {
                s_feature_store[report_id][i] = i < bufsize ? buffer[i] : 0;
            }
        }
    }

    uint16_t on_get_report(uint8_t report_id, hid_report_type_t report_type, uint8_t* buffer, uint16_t reqlen)
    {
        host_log(true, report_id, static_cast<uint8_t>(report_type), nullptr, reqlen);
        s_get_id = report_id;
        s_get_type = static_cast<uint8_t>(report_type);
        s_get_pending = true;
        const uint16_t len = report_id == 0x05 ? 1 : 7;
        const uint16_t n = reqlen < len ? reqlen : len;
        for (uint16_t i = 0; i < n; ++i) {
            buffer[i] = report_id < 0x14 ? s_feature_store[report_id][i] : 0;
        }
        return n;
    }
#endif

    static_assert(SPACEMOUSE_BUTTON_REPORT_BITS == 16 || SPACEMOUSE_BUTTON_REPORT_BITS == 32, "Unsupported button report size");
    constexpr uint16_t BUTTON_REPORT_BYTES = SPACEMOUSE_BUTTON_REPORT_BITS / 8;

    // Poll every 1 ms so each new pose from Core 1 (~2 ms on RP2350, ~6-7 ms on
    // RP2040) reaches the host right away, and with split reports the rotation
    // half follows the translation half immediately.
    constexpr uint8_t HID_POLL_INTERVAL_MS = 1;
}

bool HIDController::begin()
{
    if (!TinyUSBDevice.isInitialized()) {
        if (!TinyUSBDevice.begin(0)) {
            return false; // Failed to initialize TinyUSBDevice
        }
    }

    // Impersonate a 3Dconnexion device so 3DxWare binds to it.
    // Must be set before the host reads the device descriptor; the forced
    // re-enumeration below guarantees the host sees these values.
    TinyUSBDevice.setID(SPACEMOUSE_USB_VID, SPACEMOUSE_USB_PID);
    TinyUSBDevice.setManufacturerDescriptor(SPACEMOUSE_USB_MANUFACTURER);
    TinyUSBDevice.setProductDescriptor(SPACEMOUSE_USB_PRODUCT);

    // Initialize the HID device with the report descriptor
    m_hid.setReportDescriptor(hid_report_descriptor, sizeof(hid_report_descriptor));
    m_hid.setPollInterval(HID_POLL_INTERVAL_MS);
#if HID_HOST_COMMANDS_ENABLED
    m_hid.setReportCallback(on_get_report, on_set_report);
#endif
    m_hid.begin();

    // The core starts USB before setup(), so the host may already have read (or be
    // reading) the default Raspberry Pi descriptors. Always re-enumerate so the
    // new VID/PID and the HID interface are picked up.
    // Stay detached long enough for a clean disconnect: hubs debounce connection changes
    // for ~100 ms, and a 10 ms glitch reset the device in the middle of the host's
    // enumeration – some external hubs then failed the port ("Device Descriptor Request
    // Failed", code 43) until the PC was rebooted.
    TinyUSBDevice.detach();
    delay(500);
    TinyUSBDevice.attach();

    m_report_axes.x = 0;
    m_report_axes.y = 0;
    m_report_axes.z = 0;
    m_report_axes.rz = 0;
    m_report_axes.rx = 0;
    m_report_axes.ry = 0;

    m_report_buttons.bits = 0;

    return true;
}

void HIDController::task()
{
    TinyUSBDevice.task();
}

void HIDController::setOutputGain(float gain)
{
    m_output_gain = gain > 0.0f ? gain : 1.0f;
}

bool HIDController::consumeLedCommand(bool& leds_on)
{
#if HID_HOST_COMMANDS_ENABLED
    if (!s_led_pending) {
        return false;
    }
    s_led_pending = false;
    leds_on = s_led_on;
    return true;
#else
    (void)leds_on;
    return false;
#endif
}

void HIDController::printHostLog(Print& out)
{
#if HID_HOST_COMMANDS_ENABLED
    const uint32_t n = s_host_log_n;
    const uint32_t first = n > kHostLogSize ? n - kHostLogSize : 0;
    out.printf("#HOSTLOG %lu transfers, now=%lu ms\r\n", static_cast<unsigned long>(n), static_cast<unsigned long>(millis()));
    for (uint32_t k = first; k < n; ++k) {
        const HostLogEntry& e = s_host_log[k % kHostLogSize];
        out.printf("%8lu %s id=%u type=%u len=%u", static_cast<unsigned long>(e.ms), e.get ? "GET" : "SET", e.id, e.type, e.len);
        if (!e.get) {
            out.print(" data=");
            for (uint8_t i = 0; i < e.len; ++i) {
                out.printf("%02X ", e.data[i]);
            }
        }
        out.print("\r\n");
    }
#else
    out.print("#HOSTLOG host commands disabled\r\n");
#endif
}

bool HIDController::consumeHostGet(uint8_t& report_id, uint8_t& report_type)
{
#if HID_HOST_COMMANDS_ENABLED
    if (!s_get_pending) {
        return false;
    }
    s_get_pending = false;
    report_id = s_get_id;
    report_type = s_get_type;
    return true;
#else
    (void)report_id;
    (void)report_type;
    return false;
#endif
}

bool HIDController::consumeHostCommand(uint8_t& report_id, uint8_t& report_type, uint8_t data[8], uint8_t& len)
{
#if HID_HOST_COMMANDS_ENABLED
    if (!s_cmd_pending) {
        return false;
    }
    s_cmd_pending = false;
    report_id = s_cmd_id;
    report_type = s_cmd_type;
    len = s_cmd_len;
    for (uint8_t i = 0; i < 8; ++i) {
        data[i] = s_cmd_buf[i];
    }
    return true;
#else
    (void)report_id;
    (void)report_type;
    (void)data;
    (void)len;
    return false;
#endif
}

void HIDController::sendReport(float filtered_state[12], uint16_t buttons, bool forceUpdate)
{
    // Send HID report
    task(); // Ensure TinyUSBDevice task is called to handle USB events

    // Remember a forced update until it actually went out (the endpoint may be busy now)
    if (forceUpdate) {
        m_force_update_pending = true;
    }

    // Skip sending if not mounted
    if (!TinyUSBDevice.mounted()) {
        return;
    }

    // Remote wakeup
    if (TinyUSBDevice.suspended() && buttons) {
        // Wake up host if we are in suspend mode
        // and REMOTE_WAKEUP feature is enabled by host
        TinyUSBDevice.remoteWakeup();
    }

    // The interrupt endpoint holds one report at a time, so at most one report
    // is sent per call; anything else waits for the next call.
    if (!m_hid.ready()) {
        return; // HID device not ready to send report
    }

    const uint32_t now = millis();

#if SPACEMOUSE_SPLIT_AXIS_REPORTS
    // 1. Complete a split pose update: rotation half of the last translation report
    if (m_rotation_pending) {
        const int16_t rotation[3] = {m_report_axes.rx, m_report_axes.ry, m_report_axes.rz};
        if (m_hid.sendReport(0x02, rotation, sizeof(rotation))) {
            m_rotation_pending = false;
            m_last_sent_time_ms = now;
        }
        task();
        return;
    }
#endif

    // 2. Button report only sent when changed
    ReportButtons new_buttons = makeReportButtons(buttons);
    if (buttonsChanged(new_buttons)) {
        if (m_hid.sendReport(0x03, &new_buttons.bits, BUTTON_REPORT_BYTES)) {
            m_report_buttons = new_buttons;
            m_last_sent_time_ms = now; // Update the timestamp of the last sent report
        }
        task();
        return;
    }

    // 3. Axes: sent as soon as Core 1 delivers a changed pose (no fixed
    //    interval; the 1 ms poll interval lets every new pose go out right away)
    ReportAxes new_axes = makeReportAxes(filtered_state);
    if (!axesChanged(new_axes, now) && !m_force_update_pending) {
        return;
    }

#if SPACEMOUSE_SPLIT_AXIS_REPORTS
    const int16_t translation[3] = {new_axes.x, new_axes.y, new_axes.z};
    const bool sent = m_hid.sendReport(0x01, translation, sizeof(translation));
#else
    const bool sent = m_hid.sendReport(0x01, &new_axes, sizeof(new_axes));
#endif
    task();

    if (sent) {
        m_report_axes = new_axes;
        m_force_update_pending = false;
#if SPACEMOUSE_SPLIT_AXIS_REPORTS
        m_rotation_pending = true; // rotation half goes out on the next call
#endif
        m_last_sent_time_ms = now; // Update the timestamp of the last sent report
    }
}

uint32_t HIDController::get_last_report_time_ms()
{
    return m_last_sent_time_ms;
}

HIDController::ReportAxes HIDController::makeReportAxes(float filtered_state[12])
{
    // Seems like some software prefers
    // y-axis points towards the user
    // z-axis points downwards
    // Scale by the sensitivity gain and clamp to the declared logical range.
    // Rotation also gets the menu "Rotation" gain on top of the speed mode, so it
    // raises the rotation top speed in the slower modes too (clamped at full scale).
    auto axis = [this](float value, float sign, float extra = 1.0f) -> int16_t {
        float v = value * m_output_gain * extra * sign * static_cast<float>(AXIS_LIMIT);
        const float lim = static_cast<float>(AXIS_LIMIT);
        if (v > lim) v = lim;
        if (v < -lim) v = -lim;
        return static_cast<int16_t>(v);
    };
    ReportAxes report_axes;
    report_axes.x = axis(filtered_state[0], 1.0f);
    report_axes.y = axis(filtered_state[1], -1.0f);
    report_axes.z = axis(filtered_state[2], -1.0f);
    const float rot = ROTATION_GAIN;
    report_axes.rx = axis(filtered_state[3], 1.0f, rot);
    report_axes.ry = axis(filtered_state[4], -1.0f, rot);
    report_axes.rz = axis(filtered_state[5], -1.0f, rot);
    return report_axes;
}

HIDController::ReportButtons HIDController::makeReportButtons(uint16_t buttons)
{
    ReportButtons report_buttons;
    // Bit 0 / bit 1 are the two buttons of the emulated device
    // (Compact: left / right, Pro: "Menu" / "Fit"); both are re-assignable in 3DxWare.
    report_buttons.bits = static_cast<uint32_t>(buttons & 0x0003);
    return report_buttons;
}

bool HIDController::axesChanged(const ReportAxes& new_axes, const uint32_t now)
{
    if (new_axes.x != m_report_axes.x ||   //
        new_axes.y != m_report_axes.y ||   //
        new_axes.z != m_report_axes.z ||   //
        new_axes.rx != m_report_axes.rx || //
        new_axes.ry != m_report_axes.ry || //
        new_axes.rz != m_report_axes.rz) {
        return true;
    }
    else if (now - m_last_sent_time_ms > 50 && (new_axes.x != 0 ||  //
                                                new_axes.y != 0 ||  //
                                                new_axes.z != 0 ||  //
                                                new_axes.rx != 0 || //
                                                new_axes.ry != 0 || //
                                                new_axes.rz != 0)) {
        return true;
    }
    return false;
}

bool HIDController::buttonsChanged(const ReportButtons& new_buttons)
{
    return new_buttons.bits != m_report_buttons.bits;
}
