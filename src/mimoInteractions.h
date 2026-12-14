// SPDX-License-Identifier: MIT

#pragma once

#include <Arduino.h>

class DeviceServices;
class MimoFace;
enum class ExpressionId : uint8_t;

// Translates home-screen input and power changes into Mimo behavior.
class MimoInteractions {
  public:
    MimoInteractions(MimoFace &face, DeviceServices &device)
        : face_(face), device_(device) {}

    // Call only while the home Mimo screen owns input.
    void update(uint32_t nowMs);

  private:
    enum class Gesture : uint8_t { None, Horizontal, Vertical, Peek };

    void resetShakeSequence();
    void handleChargingState(uint32_t nowMs);
    void triggerExpression(ExpressionId expression, uint32_t nowMs,
                           uint16_t firstTransitionMs = 0);
    void handleTouch(uint32_t nowMs);
    void handleImu(uint32_t nowMs);
    void handleSerialCommands(uint32_t nowMs);

    MimoFace &face_;
    DeviceServices &device_;
    // Poll and debounce power independently from the avatar's frame rate.
    uint32_t lastPowerStatusPollMs_ = 0;
    bool externalPowerConnected_ = false;
    bool externalPowerCandidate_ = false;
    uint8_t powerCandidateSamples_ = 0;

    // The IMU needs a neutral pose and recent samples for tilt and shake.
    uint32_t lastImuInteractionMs_ = 0;
    uint32_t shakeQuietStartedMs_ = 0;
    bool shakeQuietActive_ = false;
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

    // Keep an unfinished command across updates without growing the heap.
    static constexpr uint8_t kSerialCommandCapacity = 32;
    char serialCommand_[kSerialCommandCapacity + 1] = {};
    uint8_t serialCommandLength_ = 0;
    bool discardingSerialLine_ = false;

    // Touch gestures keep ownership until the finger is released.
    Gesture gesture_ = Gesture::None;
    bool gestureCommitted_ = false;
    // Sample a short window so release direction follows the latest movement.
    uint32_t touchSampleMs_ = 0;
    int16_t touchSampleX_ = 0;
    int16_t touchSampleY_ = 0;
    float touchVelocityX_ = 0.0f;
    float touchVelocityY_ = 0.0f;
};
