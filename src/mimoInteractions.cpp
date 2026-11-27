// SPDX-License-Identifier: AGPL-3.0-or-later

#include "mimoInteractions.h"

#include "deviceServices.h"
#include "mimo.h"

#include <M5Unified.h>

#include <algorithm>
#include <cmath>

namespace {
// Power, gesture, and shake thresholds are local to Mimo's home interactions.
constexpr uint32_t kImuInteractionIntervalMs = 20;
constexpr uint32_t kPowerStatusPollIntervalMs = 250;
constexpr uint32_t kBatterySampleIntervalMs = 2000;
constexpr uint32_t kChargingEstimateStepIntervalMs = 90000;
constexpr uint32_t kDischargingEstimateStepIntervalMs = 30000;
constexpr uint32_t kPostChargeSettleIntervalMs = 10000;
constexpr uint32_t kShakeReleaseDelayMs = 650;
constexpr uint32_t kShakeSequenceTimeoutMs = 1500;
constexpr uint32_t kShakeMaximumSwingGapMs = 480;
constexpr uint32_t kShakeMinimumSwingGapMs = 90;
constexpr float kStrongShakeAxisDelta = 0.32f;
constexpr float kStrongShakeJerk = 0.50f;
constexpr uint8_t kRequiredShakeSwings = 4;
constexpr uint8_t kPowerStateDebounceSamples = 3;
constexpr uint16_t kImuCalibrationSamples = 30;
constexpr int16_t kExternalPowerMinimumMv = 4000;
constexpr int16_t kGestureDirectionLockPx = 12;
constexpr int16_t kGestureCommitPx = 52;
constexpr uint16_t kSwipeTransitionMs = 160;
} // namespace

void MimoInteractions::resetShakeSequence() {
    shakeSwingCount_ = 0;
    previousShakeDirection_ = 0;
    shakeSequenceStartedMs_ = 0;
    lastStrongShakeMs_ = 0;
}

void MimoInteractions::resetForExit() {
    // Discard an unfinished shake or swipe before the menu takes over input.
    shakeReactionActive_ = false;
    shakeQuietStartedMs_ = 0;
    resetShakeSequence();
    gestureAxis_ = GestureAxis::None;
    gestureCommitted_ = false;
}

void MimoInteractions::update(uint32_t nowMs, bool buttonAClicked) {
    // Charging, battery display, touch, IMU, and serial commands run only on
    // Mimo's home screen; the app coordinator pauses them during transitions.
    handleChargingState(nowMs);
    if (updateBatteryEstimate(nowMs)) {
        // Battery estimates are shared by the button pill and charge indicator.
        face_.setCharging(externalPowerConnected_, batteryEstimate_, nowMs);
    }
    if (buttonAClicked) {
        face_.showBattery(batteryEstimate_, nowMs);
        device_.vibrate(110, 30);
    }
    handleTouch(nowMs);
    handleImu(nowMs);
    handleSerialCommands(nowMs);
}

void MimoInteractions::handleChargingState(uint32_t nowMs) {
    if (nowMs - lastPowerStatusPollMs_ < kPowerStatusPollIntervalMs)
        return;
    lastPowerStatusPollMs_ = nowMs;

    const int16_t vbusMillivolts = M5.Power.getVBUSVoltage();
    if (vbusMillivolts < 0)
        return;
    const bool connected = vbusMillivolts >= kExternalPowerMinimumMv;
    // Require consecutive matching samples before changing the face status.
    if (powerCandidateSamples_ == 0 || connected != externalPowerCandidate_) {
        externalPowerCandidate_ = connected;
        powerCandidateSamples_ = 1;
        return;
    }
    if (powerCandidateSamples_ < kPowerStateDebounceSamples)
        ++powerCandidateSamples_;
    if (powerCandidateSamples_ < kPowerStateDebounceSamples)
        return;

    if (!powerStateInitialized_) {
        powerStateInitialized_ = true;
        externalPowerConnected_ = connected;
        face_.setCharging(externalPowerConnected_, batteryEstimate_, nowMs);
        return;
    }

    if (connected != externalPowerConnected_) {
        externalPowerConnected_ = connected;
        batteryAdjustmentActive_ = false;
        if (externalPowerConnected_) {
            waitingForPostChargeSettle_ = false;
        } else {
            // Battery voltage can take a moment to settle after USB is removed.
            waitingForPostChargeSettle_ = true;
            powerDisconnectedAtMs_ = nowMs;
        }
        face_.setCharging(externalPowerConnected_, batteryEstimate_, nowMs);
    }
}

bool MimoInteractions::updateBatteryEstimate(uint32_t nowMs) {
    // Sample the PMIC at a steady rate; its percentage is derived from voltage.
    if (batterySampleInitialized_ &&
        nowMs - lastBatterySampleMs_ < kBatterySampleIntervalMs) {
        return false;
    }
    batterySampleInitialized_ = true;
    lastBatterySampleMs_ = nowMs;

    const int32_t measuredLevel = M5.Power.getBatteryLevel();
    if (measuredLevel < 0 || measuredLevel > 100)
        return false;
    sampledBatteryLevel_ = static_cast<int16_t>(measuredLevel);

    // At startup, use the first valid sample as the initial reference point.
    if (batteryEstimate_ < 0) {
        if (sampledBatteryLevel_ < 0)
            return false;
        batteryEstimate_ = sampledBatteryLevel_;
        batteryAdjustmentActive_ = false;
        return true;
    }
    if (sampledBatteryLevel_ < 0)
        return false;

    if (waitingForPostChargeSettle_) {
        if (nowMs - powerDisconnectedAtMs_ < kPostChargeSettleIntervalMs)
            return false;
        waitingForPostChargeSettle_ = false;
    }

    if (sampledBatteryLevel_ == batteryEstimate_) {
        batteryAdjustmentActive_ = false;
        return false;
    }

    // Charging voltage can jump as soon as external power is connected.
    // Cap all changes while connected, and ease unplugged readings after their
    // settling period so neither condition causes a sudden displayed jump.
    if (!batteryAdjustmentActive_) {
        batteryAdjustmentActive_ = true;
        batteryAdjustmentStartedMs_ = nowMs;
        return false;
    }
    const uint32_t adjustmentIntervalMs =
        externalPowerConnected_ ? kChargingEstimateStepIntervalMs
                                : kDischargingEstimateStepIntervalMs;
    if (nowMs - batteryAdjustmentStartedMs_ < adjustmentIntervalMs)
        return false;

    batteryEstimate_ += sampledBatteryLevel_ > batteryEstimate_ ? 1 : -1;
    batteryAdjustmentStartedMs_ = nowMs;
    if (sampledBatteryLevel_ == batteryEstimate_)
        batteryAdjustmentActive_ = false;
    return true;
}

void MimoInteractions::triggerExpression(ExpressionId expression,
                                         uint32_t nowMs,
                                         uint16_t firstTransitionMs) {
    face_.show(expression, nowMs, true, firstTransitionMs);
    device_.vibrate();
}

void MimoInteractions::handleTouch(uint32_t nowMs) {
    if (!M5.Touch.isEnabled())
        return;
    const auto touch = M5.Touch.getDetail(0);

    if (touch.wasPressed()) {
        gestureAxis_ = GestureAxis::None;
        gestureCommitted_ = false;
    }

    if (touch.wasHold() && gestureAxis_ == GestureAxis::None &&
        !gestureCommitted_) {
        gestureCommitted_ = true;
        face_.releaseTouch();
        triggerExpression(ExpressionId::Angry, nowMs);
        return;
    }

    if (touch.isPressed()) {
        const bool moving = touch.isFlicking() || touch.isDragging();
        const int deltaX = moving ? touch.distanceX() : 0;
        const int deltaY = moving ? touch.distanceY() : 0;

        // Lock to the dominant direction so diagonal movement cannot switch
        // between expression browsing and the vertical reactions mid-swipe.
        if (gestureAxis_ == GestureAxis::None &&
            std::max(abs(deltaX), abs(deltaY)) >= kGestureDirectionLockPx) {
            gestureAxis_ = abs(deltaX) >= abs(deltaY) ? GestureAxis::Horizontal
                                                     : GestureAxis::Vertical;
        }

        if (gestureAxis_ == GestureAxis::Horizontal) {
            face_.releaseTouch();
            const int8_t direction = deltaX > 0 ? -1 : 1;
            face_.setSwipeOffset(deltaX, 0.0f,
                                 gestureCommitted_ ? 0 : direction);
            if (!gestureCommitted_ && abs(deltaX) >= kGestureCommitPx) {
                face_.commitSwipe(direction, nowMs, kSwipeTransitionMs);
                gestureCommitted_ = true;
                device_.vibrate(125, 35);
            }
            return;
        }

        if (gestureAxis_ == GestureAxis::Vertical) {
            face_.releaseTouch();
            face_.setSwipeOffset(0.0f, deltaY, 0);
            if (!gestureCommitted_ && abs(deltaY) >= kGestureCommitPx) {
                triggerExpression(deltaY > 0 ? ExpressionId::Sleepy
                                             : ExpressionId::Surprised,
                                  nowMs, kSwipeTransitionMs);
                gestureCommitted_ = true;
            }
            return;
        }

        if (!gestureCommitted_)
            face_.setTouchTarget(touch.x, touch.y);
    }

    if (touch.wasReleased()) {
        // A completed gesture consumes the release, so it cannot also tap.
        const bool consumed =
            gestureCommitted_ || gestureAxis_ != GestureAxis::None;
        face_.releaseTouch();
        face_.releaseSwipe();
        gestureAxis_ = GestureAxis::None;
        gestureCommitted_ = false;
        if (consumed)
            return;
    }

    if (gestureCommitted_) {
        return;
    }

    if (touch.wasClicked()) {
        triggerExpression(touch.getClickCount() >= 2 ? ExpressionId::Surprised
                                                    : ExpressionId::Happy,
                          nowMs);
    }
}

void MimoInteractions::handleImu(uint32_t nowMs) {
    if (nowMs - lastImuInteractionMs_ < kImuInteractionIntervalMs)
        return;
    lastImuInteractionMs_ = nowMs;
    if (!M5.Imu.update())
        return;

    const auto imu = M5.Imu.getImuData();
    // The official StopWatch demo swaps the BMI270 sensor's raw X/Y values to
    // obtain screen coordinates. Keep all avatar interaction in that same
    // coordinate system: X is screen-left/right and Y is screen-up/down.
    const float screenAccelX = imu.accel.y;
    const float screenAccelY = imu.accel.x;
    const float screenAccelZ = imu.accel.z;
    const float screenGyroX = imu.gyro.y;
    const float screenGyroY = imu.gyro.x;
    constexpr float kFilterAmount = 0.32f;
    if (imuCalibrationCount_ == 0) {
        filteredAccelX_ = screenAccelX;
        filteredAccelY_ = screenAccelY;
        previousAccelX_ = screenAccelX;
        previousAccelY_ = screenAccelY;
        previousAccelZ_ = screenAccelZ;
    } else {
        filteredAccelX_ += (screenAccelX - filteredAccelX_) * kFilterAmount;
        filteredAccelY_ += (screenAccelY - filteredAccelY_) * kFilterAmount;
    }

    // The first samples establish a neutral orientation before gaze follows
    // motion. Shake detection also waits for this calibration.
    if (imuCalibrationCount_ < kImuCalibrationSamples) {
        neutralAccelX_ += screenAccelX / kImuCalibrationSamples;
        neutralAccelY_ += screenAccelY / kImuCalibrationSamples;
        ++imuCalibrationCount_;
    } else {
        // Roughly 0.28 g of tilt reaches full gaze travel. Neutral adaptation
        // is deliberately very slow so eyes keep looking in the chosen
        // direction while the user holds the device at an angle. Gyroscope
        // feed-forward makes the eyes lead during rotation; gravity keeps the
        // final direction.
        neutralAccelX_ += (filteredAccelX_ - neutralAccelX_) * 0.00015f;
        neutralAccelY_ += (filteredAccelY_ - neutralAccelY_) * 0.00015f;
        face_.setTiltTarget(-(filteredAccelX_ - neutralAccelX_) / 0.28f,
                            -(filteredAccelY_ - neutralAccelY_) / 0.28f,
                            -screenGyroY / 180.0f, screenGyroX / 180.0f);
    }

    const float deltaX = screenAccelX - previousAccelX_;
    const float deltaY = screenAccelY - previousAccelY_;
    const float deltaZ = screenAccelZ - previousAccelZ_;
    const float jerk = fabsf(deltaX) + fabsf(deltaY) + fabsf(deltaZ);
    previousAccelX_ = screenAccelX;
    previousAccelY_ = screenAccelY;
    previousAccelZ_ = screenAccelZ;
    shakeEnergy_ = shakeEnergy_ * 0.72f + jerk * 0.28f;

    if (imuCalibrationCount_ < kImuCalibrationSamples)
        return;

    const float shakeIntensity =
        std::max(0.0f, std::min(1.0f, (shakeEnergy_ - 0.055f) / 0.48f));
    const float shakeDirectionX =
        std::max(-1.0f, std::min(1.0f, -deltaX / 0.28f));
    const float shakeDirectionY =
        std::max(-1.0f, std::min(1.0f, -deltaY / 0.28f));
    face_.setShakeTarget(shakeDirectionX, shakeDirectionY, shakeIntensity);

    // Alternating strong X swings within a short window trigger Dizzy once.
    if (!shakeReactionActive_) {
        if (shakeSwingCount_ > 0 &&
            (nowMs - shakeSequenceStartedMs_ > kShakeSequenceTimeoutMs ||
             nowMs - lastStrongShakeMs_ > kShakeMaximumSwingGapMs)) {
            resetShakeSequence();
        }

        if (shakeSwingCount_ == 0 && jerk >= kStrongShakeJerk) {
            if (fabsf(deltaX) >= kStrongShakeAxisDelta) {
                shakeSwingCount_ = 1;
                previousShakeDirection_ = deltaX >= 0.0f ? 1 : -1;
                shakeSequenceStartedMs_ = nowMs;
                lastStrongShakeMs_ = nowMs;
            }
        } else if (shakeSwingCount_ > 0) {
            const int8_t direction = deltaX >= 0.0f ? 1 : -1;
            const uint32_t swingGapMs = nowMs - lastStrongShakeMs_;
            const bool strongEnough = jerk >= kStrongShakeJerk &&
                                      fabsf(deltaX) >= kStrongShakeAxisDelta;
            if (strongEnough && direction != previousShakeDirection_ &&
                swingGapMs >= kShakeMinimumSwingGapMs &&
                swingGapMs <= kShakeMaximumSwingGapMs) {
                ++shakeSwingCount_;
                previousShakeDirection_ = direction;
                lastStrongShakeMs_ = nowMs;
            }
        }

        if (shakeSwingCount_ >= kRequiredShakeSwings) {
            shakeReactionActive_ = true;
            shakeQuietStartedMs_ = 0;
            resetShakeSequence();
            face_.play(ExpressionId::Dizzy, nowMs,
                       MimoFace::PlaybackMode::Loop, false, 150);
            device_.vibrate(190, 80);
        }
        return;
    }

    if (shakeIntensity > 0.10f) {
        shakeQuietStartedMs_ = 0;
        return;
    }

    if (shakeQuietStartedMs_ == 0) {
        shakeQuietStartedMs_ = nowMs;
    } else if (nowMs - shakeQuietStartedMs_ >= kShakeReleaseDelayMs) {
        shakeReactionActive_ = false;
        shakeQuietStartedMs_ = 0;
        resetShakeSequence();
        if (face_.activeExpression() == ExpressionId::Dizzy) {
            face_.show(face_.baseExpression(), nowMs, false, 260);
        }
    }
}

void MimoInteractions::handleSerialCommands(uint32_t nowMs) {
    // A newline ends one expression command; cap the buffer to bound memory.
    while (Serial.available() > 0) {
        const char character = static_cast<char>(Serial.read());
        if (character == '\n' || character == '\r') {
            if (serialCommand_.length() == 0)
                continue;
            if (face_.showFromCommand(serialCommand_, nowMs)) {
                device_.vibrate();
            }
            serialCommand_ = "";
        } else if (serialCommand_.length() < 32) {
            serialCommand_ += character;
        }
    }
}

