// SPDX-License-Identifier: MIT

#pragma once

#include <algorithm>
#include <stdint.h>

namespace mimoMath {

// Deadlines are always active here and must be less than half a counter cycle
// away. Callers track inactive schedules separately.
inline bool deadlineReached(uint32_t now, uint32_t deadline) {
    return static_cast<int32_t>(now - deadline) >= 0;
}

inline float mix(float from, float to, float amount) {
    return from + (to - from) * amount;
}

inline float clampSigned(float value) {
    return std::max(-1.0f, std::min(1.0f, value));
}

inline void updateSpringAxis(float target, float stiffness, float damping,
                             float elapsedSeconds, float &value,
                             float &velocity) {
    velocity += ((target - value) * stiffness - velocity * damping) *
                elapsedSeconds;
    value += velocity * elapsedSeconds;
}

} // namespace mimoMath
