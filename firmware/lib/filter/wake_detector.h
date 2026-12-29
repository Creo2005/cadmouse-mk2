#pragma once

#include <math.h>
#include <stdint.h>

// Decides from the 9 sleep-mode sensor values whether the knob was really moved.
// A single corrupted sample (the sensors only have a 1-bit parity check) must not wake the
// mouse: the same axis has to be off its baseline in `confirm_samples` samples in a row.
class WakeDetector {
public:
    WakeDetector(float threshold, float baseline_alpha, uint8_t confirm_samples)
    : m_threshold(threshold)
    , m_alpha(baseline_alpha)
    , m_confirm(confirm_samples)
    {
    }

    // New sleep: the baseline is taken again
    void reset()
    {
        m_settled = 0;
        m_over_count = 0;
        m_over_mask = 0;
    }

    // Feeds one valid sample; true = confirmed motion
    bool add(const float sample[9])
    {
        uint16_t mask = 0;
        float peak = 0.0f;
        int peak_axis = 0;
        if (m_settled > 0) {
            for (int i = 0; i < 9; ++i) {
                const float d = fabsf(sample[i] - m_baseline[i]);
                if (d >= m_threshold) {
                    mask |= static_cast<uint16_t>(1u << i);
                }
                if (d > peak) {
                    peak = d;
                    peak_axis = i;
                }
            }
        }

        // The baseline itself needs agreeing samples, else a corrupted first one would
        // make every following good sample look like motion
        if (m_settled < m_confirm) {
            if (m_settled == 0 || mask != 0) {
                for (int i = 0; i < 9; ++i) {
                    m_baseline[i] = sample[i];
                }
                m_settled = 1;
            }
            else {
                ++m_settled;
            }
            return false;
        }

        if (mask != 0) {
            m_last_delta = peak;
            m_last_axis = static_cast<uint8_t>(peak_axis);
            const uint16_t common = m_over_count > 0 ? static_cast<uint16_t>(m_over_mask & mask) : mask;
            if (common == 0) {
                ++m_rejected; // another axis than before: two unrelated glitches
                m_over_mask = mask;
                m_over_count = 1;
            }
            else {
                m_over_mask = common;
                ++m_over_count;
            }
            return m_over_count >= m_confirm;
        }

        if (m_over_count > 0) {
            ++m_rejected;
            m_over_count = 0;
            m_over_mask = 0;
        }
        for (int i = 0; i < 9; ++i) {
            m_baseline[i] += m_alpha * (sample[i] - m_baseline[i]);
        }
        return false;
    }

    bool confirming() const { return m_over_count > 0; } // motion seen, waiting for more samples
    uint32_t rejected() const { return m_rejected; }     // glitches ignored since power-up
    float lastDelta() const { return m_last_delta; }     // largest deviation of the last sample over the threshold
    uint8_t lastAxis() const { return m_last_axis; }     // its axis, 0..8 = s1x s1y s1z s2x ...

private:
    float m_threshold;
    float m_alpha;
    uint8_t m_confirm;
    uint8_t m_settled{0};
    uint8_t m_over_count{0};
    uint16_t m_over_mask{0};
    uint32_t m_rejected{0};
    float m_last_delta{0.0f};
    uint8_t m_last_axis{0};
    float m_baseline[9]{};
};
