// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <Arduino.h>

class DeviceServices;
class MimoFace;
enum class ExpressionId : uint8_t;

// Converts home-screen buttons, touch, motion, and power changes into face
// expressions. Games receive their own input through main.cpp.
class MimoInteractions {
  public:
    MimoInteractions(MimoFace &face, DeviceServices &device)
        : face_(face), device_(device) {}

    // Call only while the home Mimo screen owns input.
    void update(uint32_t nowMs, bool buttonAClicked);
    void resetForExit();

  private:
    enum class GestureAxis : uint8_t { None, Horizontal, Vertical };

    void resetShakeSequence();
    void handleChargingState(uint32_t nowMs);
    bool updateBatteryEstimate(uint32_t nowMs);
    void triggerExpression(ExpressionId expression, uint32_t nowMs,
                           uint16_t firstTransitionMs = 0);
    void handleTouch(uint32_t nowMs);
    void handleImu(uint32_t nowMs);
    void handleSerialCommands(uint32_t nowMs);

    MimoFace &face_;
    DeviceServices &device_;
    // Poll and debounce power independently from the avatar's frame rate.
    uint32_t lastPowerStatusPollMs_ = 0;
    uint32_t lastBatterySampleMs_ = 0;
    uint32_t batteryAdjustmentStartedMs_ = 0;
    uint32_t powerDisconnectedAtMs_ = 0;
    int16_t sampledBatteryLevel_ = -1;
    int16_t batteryEstimate_ = -1;
    bool powerStateInitialized_ = false;
    bool externalPowerConnected_ = false;
    bool externalPowerCandidate_ = false;
    bool batterySampleInitialized_ = false;
    bool batteryAdjustmentActive_ = false;
    bool waitingForPostChargeSettle_ = false;
    uint8_t powerCandidateSamples_ = 0;

    // The IMU needs a neutral pose and recent samples for tilt and shake.
    uint32_t lastImuInteractionMs_ = 0;
    uint32_t shakeQuietStartedMs_ = 0;
    uint16_t imuCalibrationCount_ = 0;
    float filteredAccelX_ = 0.0f;
    float filteredAccelY_ = 0.0f;
    float neutralAccelX_ = 0.0f;
    float neutralAccelY_ = 0.0f;
    float previousAccelX_ = 0.0f;
    float previousAccelY_ = 0.0f;
    float previousAccelZ_ = 0.0f;
    float shakeEnergy_ = 0.0f;
    bool shakeReactionActive_ = false;
    uint8_t shakeSwingCount_ = 0;
    int8_t previousShakeDirection_ = 0;
    uint32_t shakeSequenceStartedMs_ = 0;
    uint32_t lastStrongShakeMs_ = 0;

    // Serial expression commands have a bounded input buffer.
    String serialCommand_;

    // Touch gestures lock to one axis until the finger is released.
    GestureAxis gestureAxis_ = GestureAxis::None;
    bool gestureCommitted_ = false;
};
