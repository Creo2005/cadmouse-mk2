#pragma once

#include <Arduino.h>

// Removes the residual rest pose from the EKF estimate.
//
// Even after a successful calibration the dipole fit is not exact, so the EKF
// settles at a small non-zero pose with the knob untouched. Sensor and magnet
// temperature drift add to that over time. If the residual leaves the deadzone
// the host sees a slow, constant motion.
//
// The tracker
// - captures the rest pose right after every filter reset (new calibration,
//   boot, recovery) once the filter has converged and the pose is stable, and
// - afterwards slowly follows the rest pose while the corrected pose stays
//   inside the deadzone, so slow drift never accumulates past it.
namespace RestOffset {
    // Start a new capture window; call whenever the EKF is re-initialized.
    void reset();

    // Subtract the tracked rest offset from the pose (state[0..5]) in place and
    // update the tracker. Velocities (state[6..11]) are left unchanged.
    void apply(float state[12], float dt);

    // Current rest offset (pose units: mm, rad); for the diagnostics screen
    void get(float offset[6]);
}
