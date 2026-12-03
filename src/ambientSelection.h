// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>

// Draw without replacement. Excluding the last action also works across
// refills and after a manual expression changes which action must be skipped.
template <uint8_t Count> class AmbientSelection {
    static_assert(Count > 1 && Count <= 16, "Bag must fit in a 16-bit mask");
  public:
    template <typename Random> uint8_t next(uint8_t excluded, Random random) {
        const uint16_t excludedBit = excluded < Count ? (1u << excluded) : 0;
        uint16_t eligible = remaining_ & ~excludedBit;
        if (!eligible) {
            remaining_ = (1u << Count) - 1;
            eligible = remaining_ & ~excludedBit;
        }
        uint8_t count = 0;
        for (uint8_t i = 0; i < Count; ++i)
            if (eligible & (1u << i)) ++count;
        uint8_t rank = random(count);
        for (uint8_t i = 0; i < Count; ++i) {
            if (!(eligible & (1u << i))) continue;
            if (rank-- == 0) {
                remaining_ &= ~(1u << i);
                return i;
            }
        }
        return 0; // Random must return an index below count.
    }
  private:
    uint16_t remaining_ = 0;
};
