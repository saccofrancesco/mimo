// SPDX-License-Identifier: MIT

#include "mimoInteractions.h"

#include "deviceServices.h"
#include "mimo.h"
#include "mimoConfig.h"
#include "mimoMath.h"

#include <M5Unified.h>

#include <algorithm>
#include <cmath>

namespace {
// Power, gesture, and shake thresholds are local to Mimo's home interactions.
constexpr uint32_t kImuInteractionIntervalMs = 20;
constexpr uint32_t kPowerStatusPollIntervalMs = 250;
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
constexpr uint16_t kSwipeTransitionMs = 160;
constexpr uint8_t kSerialBytesPerUpdate = 32;
} // namespace

void MimoInteractions::resetShakeSequence() {
    shakeSwingCount_ = 0;
    swingX_ = swingY_ = 0;
    shakeSequenceStartedMs_ = 0;
    lastStrongShakeMs_ = 0;
}

void MimoInteractions::update(uint32_t nowMs) {
    handleChargingState(nowMs);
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

    if (connected == externalPowerConnected_)
        return;
    externalPowerConnected_ = connected;
    if (connected)
        face_.reactToPowerConnection(nowMs);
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
            if (!gestureCommitted_ &&
                abs(deltaX) >= mimoConfig::kGestureCommitPx) {
                face_.commitSwipe(direction, nowMs, kSwipeTransitionMs);
                gestureCommitted_ = true;
                device_.vibrate(125, 35);
            }
            return;
        }

        if (gestureAxis_ == GestureAxis::Vertical) {
            face_.releaseTouch();
            face_.setSwipeOffset(0.0f, deltaY, 0);
            if (!gestureCommitted_ &&
                abs(deltaY) >= mimoConfig::kGestureCommitPx) {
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
    // The StopWatch demo swaps the BMI270 sensor's raw X/Y values for the
    // display. Negate both axes for the fixed 180-degree port-up rotation so
    // tilts and shakes still follow the direction seen on screen.
    const float screenAccelX = -imu.accel.y;
    const float screenAccelY = -imu.accel.x;
    const float screenAccelZ = imu.accel.z;
    const float screenGyroX = -imu.gyro.y;
    const float screenGyroY = -imu.gyro.x;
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
    const float shakeDirectionX = mimoMath::clampSigned(-deltaX / 0.28f);
    const float shakeDirectionY = mimoMath::clampSigned(-deltaY / 0.28f);
    face_.setShakeTarget(shakeDirectionX, shakeDirectionY, shakeIntensity);

    // Subtract the slow gravity component. The eyes lag behind the case,
    // so acceleration to the right throws them to the left. Limit vector
    // length instead of clipping each axis, preserving diagonal directions.
    const float inertialX = filteredAccelX_ - screenAccelX;
    const float inertialY = filteredAccelY_ - screenAccelY;
    const float magnitude = hypotf(inertialX, inertialY);
    const float gain = std::min(1.15f, 1.35f / std::max(0.01f, magnitude));
    face_.setDizzyDrive(inertialX * gain * shakeIntensity,
                        inertialY * gain * shakeIntensity);

    // Count reversals in screen space, including vertical and diagonal
    // swings. A turn of at least 120 degrees qualifies as a reversal.
    if (!shakeReactionActive_) {
        const uint32_t gap = nowMs - lastStrongShakeMs_;
        if (shakeSwingCount_ > 0 &&
            (nowMs - shakeSequenceStartedMs_ > kShakeSequenceTimeoutMs ||
             gap > kShakeMaximumSwingGapMs)) {
            resetShakeSequence();
        }
        const float length = hypotf(deltaX, deltaY);
        if (jerk >= kStrongShakeJerk && length >= kStrongShakeAxisDelta) {
            const float dx = deltaX / length;
            const float dy = deltaY / length;
            const bool reversed = dx * swingX_ + dy * swingY_ <= -0.5f;
            if (!shakeSwingCount_ ||
                (reversed && gap >= kShakeMinimumSwingGapMs)) {
                if (!shakeSwingCount_)
                    shakeSequenceStartedMs_ = nowMs;
                ++shakeSwingCount_;
                swingX_ = dx;
                swingY_ = dy;
                lastStrongShakeMs_ = nowMs;
            }
        }

        if (shakeSwingCount_ >= kRequiredShakeSwings) {
            shakeReactionActive_ = true;
            shakeQuietActive_ = false;
            resetShakeSequence();
            face_.startShakeReaction(nowMs);
            device_.vibrate(190, 80);
        }
        return;
    }

    if (shakeIntensity > 0.10f) {
        shakeQuietActive_ = false;
        return;
    }

    if (!shakeQuietActive_) {
        shakeQuietStartedMs_ = nowMs;
        shakeQuietActive_ = true;
    } else if (nowMs - shakeQuietStartedMs_ >= kShakeReleaseDelayMs) {
        shakeReactionActive_ = false;
        shakeQuietActive_ = false;
        resetShakeSequence();
        if (face_.activeExpression() == ExpressionId::Dizzy) {
            face_.show(face_.baseExpression(), nowMs, false, 260);
        }
    }
}

void MimoInteractions::handleSerialCommands(uint32_t nowMs) {
    // Leave excess input for the next update so a busy serial client cannot
    // hold up the display. An overlong line is discarded through its ending.
    for (uint8_t consumed = 0;
         consumed < kSerialBytesPerUpdate && Serial.available() > 0;
         ++consumed) {
        const int nextByte = Serial.read();
        if (nextByte < 0)
            break;
        const char character = static_cast<char>(nextByte);
        if (character == '\n' || character == '\r') {
            if (!discardingSerialLine_ && serialCommandLength_ > 0) {
                serialCommand_[serialCommandLength_] = '\0';
                if (face_.showFromCommand(String(serialCommand_), nowMs)) {
                    Serial.printf("Playing: %s\n", serialCommand_);
                    device_.vibrate();
                } else {
                    Serial.printf("Unknown command: %s\n", serialCommand_);
                }
            }
            serialCommandLength_ = 0;
            discardingSerialLine_ = false;
        } else if (character == '\0' ||
                   serialCommandLength_ == kSerialCommandCapacity) {
            serialCommandLength_ = 0;
            discardingSerialLine_ = true;
        } else if (!discardingSerialLine_) {
            serialCommand_[serialCommandLength_++] = character;
        }
    }
}

