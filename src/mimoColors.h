// SPDX-License-Identifier: MIT
#pragma once

#include <stdint.h>

// A private root-level mimo.local.h can set profile colors. The local header is
// deliberately ignored by Git so each machine can build its own identity.
#if __has_include("../mimo.local.h")
#include "../mimo.local.h"
#endif

#ifndef MIMO_EYE_COLOR
#define MIMO_EYE_COLOR 0xFFFF
#endif
#ifndef MIMO_PUPIL_COLOR
#define MIMO_PUPIL_COLOR 0x0000
#endif

namespace mimoColors {
constexpr uint16_t kEye = MIMO_EYE_COLOR;
constexpr uint16_t kPupil = MIMO_PUPIL_COLOR;
}
