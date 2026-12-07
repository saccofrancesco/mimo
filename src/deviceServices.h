// SPDX-License-Identifier: MIT

#pragma once

#include <M5IOE1.h>
#include <M5PM1.h>
#include <M5Unified.h>

// Hardware services used by Mimo's home screen.
class DeviceServices {
  public:
    // Initialize after M5.begin(); update once per loop iteration.
    void begin();
    void update(uint32_t nowMs);
    // Strength is 0..255; the motor stops after durationMs.
    void vibrate(uint8_t strength = 160, uint16_t durationMs = 45);

  private:
    void setupPowerButton();
    void setupVibration();
    void stopVibration(uint32_t nowMs);
    void updateBrightness(uint32_t nowMs);
    void updateVibration(uint32_t nowMs);

    M5IOE1 vibrationExpander_;
    M5PM1 powerManager_;
    bool vibrationReady_ = false;
    bool vibrationActive_ = false;
    uint32_t vibrationStopsAtMs_ = 0;
    bool vibrationStopRetryScheduled_ = false;
    uint32_t nextVibrationStopAttemptMs_ = 0;
    uint32_t lastDisplayActivityMs_ = 0;
    uint32_t lastBrightnessUpdateMs_ = 0;
    float currentDisplayBrightness_ = 255.0f;
    uint8_t appliedDisplayBrightness_ = 255;
};
