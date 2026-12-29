// Host-side tests of the motion engine: dipole model, EKF, normalization.
// Run: pio test -e native   (also runs in GitHub Actions on every push)
#include <unity.h>

#include "config.h"
#include "dipole_model.h"
#include "extended_kalman_filter.h"
#include "normalization.h"
#include "wake_detector.h"

// Runtime settings normally defined in main.cpp (config.h macros point to them)
uint8_t g_rt_led_brightness = LED_BRIGHTNESS_DEFAULT;
uint32_t g_rt_led_running_color = LED_RUNNING_COLOR_DEFAULT;
bool g_rt_glow_enabled = true;
uint32_t g_rt_glow_color = LED_INPUT_GLOW_COLOR_DEFAULT;
uint32_t g_rt_inactivity_timeout_ms = RUNNING_STATE_INACTIVITY_TIMEOUT_MS_DEFAULT;
float g_rt_deadzone_translation = DEADZONE_TRANSLATION_THRESHOLD_DEFAULT;
float g_rt_deadzone_rotation = DEADZONE_ROTATION_THRESHOLD_DEFAULT;
float g_rt_response_power = RESPONSE_CURVE_POWER_DEFAULT;
float g_rt_ekf_process_noise = EKF_PROCESS_NOISE_STD_DEFAULT;
float g_rt_rotation_gain = ROTATION_GAIN_DEFAULT;

void setUp() {}
void tearDown() {}

static bool all_finite(const float* v, int n)
{
    for (int i = 0; i < n; ++i) {
        if (!std::isfinite(v[i])) {
            return false;
        }
    }
    return true;
}

// The model gives finite, non-zero fields at rest and reacts to every axis
static void test_dipole_rest_and_sensitivity()
{
    DipoleModel model;
    float rest[9];
    model.get_expected_readings(0, 0, 0, 0, 0, 0, rest);
    TEST_ASSERT_TRUE(all_finite(rest, 9));
    float mag = 0;
    for (float v : rest) {
        mag += v * v;
    }
    TEST_ASSERT_TRUE(mag > 1.0f);

    const float step[6] = {0.5f, 0.5f, 0.5f, 0.02f, 0.02f, 0.02f}; // mm / rad
    for (int axis = 0; axis < 6; ++axis) {
        float p[6] = {0, 0, 0, 0, 0, 0};
        p[axis] = step[axis];
        float moved[9];
        model.get_expected_readings(p[0], p[1], p[2], p[3], p[4], p[5], moved);
        float diff = 0;
        for (int i = 0; i < 9; ++i) {
            diff += std::fabs(moved[i] - rest[i]);
        }
        TEST_ASSERT_TRUE_MESSAGE(diff > 0.01f, "an axis does not change the sensor readings");
    }
}

// Analytic translation Jacobian used by the EKF matches a central difference
static void test_dipole_translation_jacobian()
{
    DipoleModel model;
    const float pose[6] = {0.3f, -0.2f, 0.4f, 0.01f, -0.02f, 0.015f};
    float base[9];
    float J[9][3];
    model.get_expected_readings_with_translation_jacobian(pose[0], pose[1], pose[2], pose[3], pose[4], pose[5], base, J);
    const float h = 1e-3f;
    for (int a = 0; a < 3; ++a) {
        float plus[6], minus[6];
        for (int k = 0; k < 6; ++k) {
            plus[k] = minus[k] = pose[k];
        }
        plus[a] += h;
        minus[a] -= h;
        float bp[9], bm[9];
        model.get_expected_readings(plus[0], plus[1], plus[2], plus[3], plus[4], plus[5], bp);
        model.get_expected_readings(minus[0], minus[1], minus[2], minus[3], minus[4], minus[5], bm);
        for (int i = 0; i < 9; ++i) {
            const float numeric = (bp[i] - bm[i]) / (2 * h);
            const float tol = 0.02f * std::fabs(numeric) + 0.05f;
            TEST_ASSERT_FLOAT_WITHIN(tol, numeric, J[i][a]);
        }
    }
}

// Fed with the model's own readings for a fixed pose, the EKF settles on that pose
static void test_ekf_converges_to_static_pose()
{
    DipoleModel model;
    ExtendedKalmanFilter ekf;
    const float zero[6] = {0, 0, 0, 0, 0, 0};
    ekf.init(zero, EKF_PROCESS_NOISE_STD_DEFAULT, EKF_SENSOR_NOISE_STD);

    const float pose[6] = {0.4f, -0.3f, 0.2f, 0.02f, -0.015f, 0.025f};
    float readings[9];
    model.get_expected_readings(pose[0], pose[1], pose[2], pose[3], pose[4], pose[5], readings);

    for (int n = 0; n < 3000; ++n) { // 3 s at 1 kHz
        float r[9];
        memcpy(r, readings, sizeof(r));
        ekf.predict(0.001f);
        ekf.update(r, model);
    }
    TEST_ASSERT_TRUE(ekf.is_healthy());
    float state[12];
    ekf.get_state(state);
    TEST_ASSERT_TRUE(all_finite(state, 12));
    for (int i = 0; i < 3; ++i) {
        TEST_ASSERT_FLOAT_WITHIN(0.02f, pose[i], state[i]); // mm
    }
    for (int i = 3; i < 6; ++i) {
        TEST_ASSERT_FLOAT_WITHIN(0.002f, pose[i], state[i]); // rad
    }
    for (int i = 6; i < 12; ++i) {
        TEST_ASSERT_FLOAT_WITHIN(0.05f, 0.0f, state[i]); // velocities settle
    }
}

// Corrupt (non-finite) readings are rejected without poisoning the filter
static void test_ekf_rejects_nan_readings()
{
    DipoleModel model;
    ExtendedKalmanFilter ekf;
    const float zero[6] = {0, 0, 0, 0, 0, 0};
    ekf.init(zero, EKF_PROCESS_NOISE_STD_DEFAULT, EKF_SENSOR_NOISE_STD);
    float bad[9] = {NAN, 1, 2, 3, 4, 5, 6, 7, 8};
    for (int n = 0; n < 10; ++n) {
        ekf.predict(0.001f);
        ekf.update(bad, model);
    }
    TEST_ASSERT_TRUE(ekf.is_healthy());
    float state[12];
    ekf.get_state(state);
    TEST_ASSERT_TRUE(all_finite(state, 12));
}

// Rest gives zero output, small motion stays in the deadzone, output stays in [-1, 1]
static void test_normalization_deadzone_and_range()
{
    float in[12] = {0};
    float out[12];
    Normalization::apply_normalization_deadzone_isolation(in, out);
    for (int i = 0; i < 6; ++i) {
        TEST_ASSERT_EQUAL_FLOAT(0.0f, out[i]);
    }

    float tiny[12] = {0.001f, 0, 0, 0, 0.0001f, 0, 0, 0, 0, 0, 0, 0};
    Normalization::apply_normalization_deadzone_isolation(tiny, out);
    for (int i = 0; i < 6; ++i) {
        TEST_ASSERT_EQUAL_FLOAT(0.0f, out[i]);
    }

    float big[12] = {5.0f, -5.0f, 5.0f, 1.0f, -1.0f, 1.0f, 0, 0, 0, 0, 0, 0};
    Normalization::apply_normalization_deadzone_isolation(big, out);
    TEST_ASSERT_TRUE(all_finite(out, 12));
    for (int i = 0; i < 6; ++i) {
        TEST_ASSERT_TRUE(out[i] >= -1.0001f && out[i] <= 1.0001f);
    }

    // A clear push along +x gives a positive x output and dominates the other axes
    float push[12] = {NORMALIZATION_X_MAX * 0.8f, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    Normalization::apply_normalization_deadzone_isolation(push, out);
    TEST_ASSERT_TRUE(out[0] > 0.3f);
    for (int i = 1; i < 6; ++i) {
        TEST_ASSERT_FLOAT_WITHIN(1e-4f, 0.0f, out[i]);
    }
}

static bool feed(WakeDetector& d, int axis, float value, int count)
{
    bool wake = false;
    for (int n = 0; n < count; ++n) {
        float s[9] = {10, -20, 30, 10, -20, 30, 10, -20, 30};
        s[axis] += value;
        wake = d.add(s) || wake;
    }
    return wake;
}

// Corrupted samples (also a corrupted first one) don't wake the mouse, a held push does
static void test_wake_detector()
{
    WakeDetector d(5.0f, 0.02f, 3);
    TEST_ASSERT_FALSE(feed(d, 0, 0, 10));
    for (int n = 0; n < 9; ++n) {
        TEST_ASSERT_FALSE(feed(d, n, 200.0f, 2)); // two bad samples in a row
        TEST_ASSERT_TRUE(d.confirming());
        TEST_ASSERT_FALSE(feed(d, n, 0, 5));
        TEST_ASSERT_FALSE(d.confirming());
    }
    TEST_ASSERT_EQUAL_UINT32(9, d.rejected());
    for (int n = 0; n < 9; ++n) {
        TEST_ASSERT_FALSE(feed(d, n, -200.0f, 1)); // different axis every time
    }
    TEST_ASSERT_FALSE(feed(d, 0, 0, 5));
    TEST_ASSERT_FALSE(feed(d, 4, 4.0f, 1)); // below the threshold
    TEST_ASSERT_TRUE(feed(d, 4, -8.0f, 3)); // real motion: third sample

    d.reset();
    TEST_ASSERT_FALSE(feed(d, 2, 300.0f, 1)); // corrupted baseline sample
    TEST_ASSERT_FALSE(feed(d, 2, 0, 50));
    TEST_ASSERT_TRUE(feed(d, 2, 8.0f, 3));
}

int main()
{
    UNITY_BEGIN();
    RUN_TEST(test_dipole_rest_and_sensitivity);
    RUN_TEST(test_dipole_translation_jacobian);
    RUN_TEST(test_ekf_converges_to_static_pose);
    RUN_TEST(test_ekf_rejects_nan_readings);
    RUN_TEST(test_normalization_deadzone_and_range);
    RUN_TEST(test_wake_detector);
    return UNITY_END();
}
