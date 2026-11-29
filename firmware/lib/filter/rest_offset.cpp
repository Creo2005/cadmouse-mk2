#include "config.h"

#include "rest_offset.h"

#include <cmath>

namespace {
    constexpr float kDegToRad = 3.14159265f / 180.0f;

    float s_offset[6] = {0.0f};

    // Capture window state
    bool s_capturing = true;
    float s_settle_time_s = 0.0f;
    uint16_t s_capture_count = 0;
    double s_capture_sum[6] = {0.0};
    double s_capture_sq_sum[6] = {0.0};

    // Normalized value of one pose axis, using the same sign-dependent limits as
    // the output normalization so thresholds are in "effort" units.
    float normalize_axis(int axis, float value)
    {
        static const float max_limits[6] = {
          NORMALIZATION_X_MAX,
          NORMALIZATION_Y_MAX,
          NORMALIZATION_Z_MAX,
          NORMALIZATION_RX_MAX * kDegToRad,
          NORMALIZATION_RY_MAX * kDegToRad,
          NORMALIZATION_RZ_MAX * kDegToRad,
        };
        static const float min_limits[6] = {
          NORMALIZATION_X_MIN,
          NORMALIZATION_Y_MIN,
          NORMALIZATION_Z_MIN,
          NORMALIZATION_RX_MIN * kDegToRad,
          NORMALIZATION_RY_MIN * kDegToRad,
          NORMALIZATION_RZ_MIN * kDegToRad,
        };
        return value / (value < 0.0f ? min_limits[axis] : max_limits[axis]);
    }

    // Normalized translation and rotation magnitudes of a pose
    void normalized_magnitudes(const float pose[6], float& translation, float& rotation)
    {
        float t = 0.0f;
        float r = 0.0f;
        for (int i = 0; i < 3; ++i) {
            const float nt = normalize_axis(i, pose[i]);
            const float nr = normalize_axis(i + 3, pose[i + 3]);
            t += nt * nt;
            r += nr * nr;
        }
        translation = sqrtf(t);
        rotation = sqrtf(r);
    }

    void restart_capture_samples()
    {
        s_capture_count = 0;
        for (int i = 0; i < 6; ++i) {
            s_capture_sum[i] = 0.0;
            s_capture_sq_sum[i] = 0.0;
        }
    }

    void update_capture(const float pose[6], float dt)
    {
        // Let the freshly initialized EKF converge before sampling
        if (s_settle_time_s < REST_OFFSET_CAPTURE_SETTLE_S) {
            s_settle_time_s += dt;
            return;
        }

        // Reject a capture that is clearly not a rest pose (knob held at boot)
        float translation;
        float rotation;
        normalized_magnitudes(pose, translation, rotation);
        if (translation > REST_OFFSET_CAPTURE_MAX || rotation > REST_OFFSET_CAPTURE_MAX) {
            restart_capture_samples();
            return;
        }

        for (int i = 0; i < 6; ++i) {
            s_capture_sum[i] += pose[i];
            s_capture_sq_sum[i] += static_cast<double>(pose[i]) * pose[i];
        }
        s_capture_count++;

        if (s_capture_count < REST_OFFSET_CAPTURE_SAMPLES) {
            return;
        }

        // Accept only a stable window; otherwise keep sampling
        float mean[6];
        bool stable = true;
        for (int i = 0; i < 6; ++i) {
            const double m = s_capture_sum[i] / s_capture_count;
            double variance = s_capture_sq_sum[i] / s_capture_count - m * m;
            if (variance < 0.0) {
                variance = 0.0;
            }
            mean[i] = static_cast<float>(m);
            const float std_normalized = fabsf(normalize_axis(i, static_cast<float>(sqrt(variance))));
            if (!(std_normalized <= REST_OFFSET_CAPTURE_MAX_STD)) {
                stable = false;
            }
        }

        if (!stable) {
            restart_capture_samples();
            return;
        }

        for (int i = 0; i < 6; ++i) {
            s_offset[i] = mean[i];
        }
        s_capturing = false;
    }

    void update_tracking(const float corrected_pose[6], const float raw_pose[6], float dt)
    {
        float translation;
        float rotation;
        normalized_magnitudes(corrected_pose, translation, rotation);

        // Follow the rest pose while the knob is at rest. Inside the deadzone the
        // output is zero anyway, so track at the normal rate. Slightly outside it
        // (up to REST_OFFSET_TRACKING_WINDOW x deadzone) track more slowly, so an
        // offset that already leaked out (mechanical hysteresis after a push,
        // temperature) is pulled back instead of drifting forever.
        // Translation and rotation track separately.
        auto rate_for = [dt](float magnitude, float deadzone) -> float {
            float tau;
            if (magnitude < deadzone) {
                tau = REST_OFFSET_TRACKING_TAU_S;
            }
            else if (magnitude < deadzone * REST_OFFSET_TRACKING_WINDOW) {
                tau = REST_OFFSET_TRACKING_OUTER_TAU_S;
            }
            else {
                return 0.0f;
            }
            const float alpha = dt / tau;
            return alpha > 1.0f ? 1.0f : alpha;
        };

        const float alpha_translation = rate_for(translation, DEADZONE_TRANSLATION_THRESHOLD);
        const float alpha_rotation = rate_for(rotation, DEADZONE_ROTATION_THRESHOLD);

        for (int i = 0; i < 3; ++i) {
            s_offset[i] += alpha_translation * (raw_pose[i] - s_offset[i]);
            s_offset[i + 3] += alpha_rotation * (raw_pose[i + 3] - s_offset[i + 3]);
        }
    }
}

void RestOffset::reset()
{
    // The old offset belonged to the previous model/filter state, so clear it
    // and capture a new one.
    for (int i = 0; i < 6; ++i) {
        s_offset[i] = 0.0f;
    }
    s_capturing = true;
    s_settle_time_s = 0.0f;
    restart_capture_samples();
}

void RestOffset::get(float offset[6])
{
    for (int i = 0; i < 6; ++i) {
        offset[i] = s_offset[i];
    }
}

void RestOffset::apply(float state[12], float dt)
{
#if REST_OFFSET_ENABLED
    if (!(dt > 0.0f)) {
        dt = 0.0f;
    }

    float raw_pose[6];
    for (int i = 0; i < 6; ++i) {
        raw_pose[i] = state[i];
        if (!std::isfinite(raw_pose[i])) {
            return;
        }
    }

    if (s_capturing) {
        update_capture(raw_pose, dt);
    }

    float corrected[6];
    for (int i = 0; i < 6; ++i) {
        corrected[i] = raw_pose[i] - s_offset[i];
    }

    if (!s_capturing) {
        update_tracking(corrected, raw_pose, dt);
    }

    for (int i = 0; i < 6; ++i) {
        state[i] = raw_pose[i] - s_offset[i];
    }
#else
    (void)state;
    (void)dt;
#endif
}
