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
    previousShakeDirection_ = 0;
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
        gesture_ = face_.beginPeek(touch.x, touch.y) ? Gesture::Peek
                                                    : Gesture::None;
        gestureCommitted_ = false;
        touchSampleMs_ = nowMs;
        touchSampleX_ = touch.x;
        touchSampleY_ = touch.y;
        touchVelocityX_ = 0.0f;
        touchVelocityY_ = 0.0f;
    }

    const uint32_t sampleElapsed = nowMs - touchSampleMs_;
    if ((touch.isPressed() && sampleElapsed >= 32) ||
        (touch.wasReleased() && sampleElapsed >= 16 &&
         (touch.x != touchSampleX_ || touch.y != touchSampleY_))) {
        const float seconds = sampleElapsed / 1000.0f;
        touchVelocityX_ = (touch.x - touchSampleX_) / seconds;
        touchVelocityY_ = (touch.y - touchSampleY_) / seconds;
        touchSampleX_ = touch.x;
        touchSampleY_ = touch.y;
        touchSampleMs_ = nowMs;
    }

    if (gesture_ == Gesture::Peek && touch.isPressed()) {
        face_.setTouchTarget(touch.x, touch.y);
        return;
    }

    if (touch.wasHold() && gesture_ == Gesture::None &&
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
        if (gesture_ == Gesture::None &&
            std::max(abs(deltaX), abs(deltaY)) >= kGestureDirectionLockPx) {
            gesture_ = abs(deltaX) >= abs(deltaY) ? Gesture::Horizontal
                                                     : Gesture::Vertical;
        }

        if (gesture_ == Gesture::Horizontal) {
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

        if (gesture_ == Gesture::Vertical) {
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
            gestureCommitted_ ||
            (gesture_ != Gesture::None && gesture_ != Gesture::Peek);
        face_.releaseTouch();
        face_.releaseSwipe();
        const float radius = std::min(M5.Display.width(),
                                      M5.Display.height()) * 0.5f;
        const float speed = hypotf(touchVelocityX_, touchVelocityY_);
        const float travel = hypotf(touch.distanceX(), touch.distanceY());
        const bool search = !gestureCommitted_ && travel >= radius * 0.08f &&
                            speed >= radius * 0.9f && sampleElapsed <= 80;
        if (search) {
            face_.reactToFingerRelease(touch.x, touch.y,
                                       touchVelocityX_ / speed,
                                       touchVelocityY_ / speed, nowMs);
        }
        gesture_ = Gesture::None;
        gestureCommitted_ = false;
        if (consumed || search)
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
            shakeQuietActive_ = false;
            resetShakeSequence();
            face_.play(ExpressionId::Dizzy, nowMs,
                       MimoFace::PlaybackMode::Loop, false, 150);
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
                if (face_.showFromCommand(String(serialCommand_), nowMs))
                    device_.vibrate();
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

