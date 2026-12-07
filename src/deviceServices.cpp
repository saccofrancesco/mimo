// SPDX-License-Identifier: MIT

#include "deviceServices.h"
#include "mimoMath.h"

#include <algorithm>

namespace {
// The motor uses the IO expander on the internal I2C bus.
constexpr uint8_t kVibrationExpanderAddress = 0x4F;
constexpr uint8_t kVibrationPwmRegister = 0x1B;
constexpr uint32_t kVibrationExpanderBusFrequency = M5IOE1_I2C_FREQ_100K;
constexpr uint32_t kBrightnessIdleTimeoutMs = 60000;
constexpr uint32_t kBrightnessFadeDurationMs = 3000;
constexpr uint8_t kMaximumDisplayBrightness = 255;
constexpr uint8_t kIdleDisplayBrightness = 112;
constexpr uint32_t kVibrationStopRetryMs = 50;
} // namespace

void DeviceServices::begin() {
    // Set up the power key and motor once, then start the inactivity timer.
    setupPowerButton();
    M5.Display.setBrightness(kMaximumDisplayBrightness);
    setupVibration();
    lastDisplayActivityMs_ = millis();
    lastBrightnessUpdateMs_ = lastDisplayActivityMs_;
}

void DeviceServices::update(uint32_t nowMs) {
    updateBrightness(nowMs);
    updateVibration(nowMs);
}

void DeviceServices::stopVibration(uint32_t nowMs) {
    if (!vibrationReady_)
        return;
    const uint8_t pwmData[2] = {0, 0x80};
    if (!M5.In_I2C.writeRegister(kVibrationExpanderAddress,
                                 kVibrationPwmRegister, pwmData,
                                 sizeof(pwmData),
                                 kVibrationExpanderBusFrequency)) {
        // Keep the stop pending, but do not retry an I2C failure every frame.
        nextVibrationStopAttemptMs_ = nowMs + kVibrationStopRetryMs;
        vibrationStopRetryScheduled_ = true;
        return;
    }
    vibrationActive_ = false;
    vibrationStopRetryScheduled_ = false;
}

void DeviceServices::setupPowerButton() {
    M5PM1::setLogLevel(M5PM1_LOG_LEVEL_NONE);
    const m5pm1_err_t initError = powerManager_.begin(
        &M5.In_I2C, M5PM1_DEFAULT_ADDR, M5PM1_I2C_FREQ_100K);
    if (initError != M5PM1_OK)
        return;

    // Keep the hardware power-on, double-click-off, and download actions, but
    // prevent a short press from resetting the running ESP32.
    const m5pm1_err_t buttonConfigError =
        powerManager_.setSingleResetDisable(true);
    if (buttonConfigError != M5PM1_OK)
        return;
}

void DeviceServices::updateBrightness(uint32_t nowMs) {
    // Touch resets the idle timer while the display is active.
    const bool touchActive =
        M5.Touch.isEnabled() && M5.Touch.getDetail(0).isPressed();
    if (touchActive)
        lastDisplayActivityMs_ = nowMs;

    const uint8_t targetBrightness =
        nowMs - lastDisplayActivityMs_ >= kBrightnessIdleTimeoutMs
            ? kIdleDisplayBrightness
            : kMaximumDisplayBrightness;
    const uint32_t elapsedMs = nowMs - lastBrightnessUpdateMs_;
    lastBrightnessUpdateMs_ = nowMs;
    if (elapsedMs == 0 || currentDisplayBrightness_ == targetBrightness)
        return;

    // Fade over several seconds so the idle dimming does not jump suddenly.
    const float brightnessChange =
        static_cast<float>(kMaximumDisplayBrightness - kIdleDisplayBrightness) *
        static_cast<float>(elapsedMs) / kBrightnessFadeDurationMs;
    if (currentDisplayBrightness_ < targetBrightness) {
        currentDisplayBrightness_ =
            std::min(static_cast<float>(targetBrightness),
                     currentDisplayBrightness_ + brightnessChange);
    } else {
        currentDisplayBrightness_ =
            std::max(static_cast<float>(targetBrightness),
                     currentDisplayBrightness_ - brightnessChange);
    }

    const uint8_t brightness =
        static_cast<uint8_t>(currentDisplayBrightness_);
    if (brightness != appliedDisplayBrightness_) {
        M5.Display.setBrightness(brightness);
        appliedDisplayBrightness_ = brightness;
    }
}

void DeviceServices::vibrate(uint8_t strength, uint16_t durationMs) {
    if (!vibrationReady_)
        return;
    // Convert the public 8-bit strength to the expander's 12-bit PWM duty.
    const uint16_t duty12 = static_cast<uint16_t>(strength) * 0x0FFF / 0xFF;
    const uint8_t pwmData[2] = {
        static_cast<uint8_t>(duty12 & 0xFF),
        static_cast<uint8_t>(0x80 | ((duty12 >> 8) & 0x0F)),
    };
    if (!M5.In_I2C.writeRegister(kVibrationExpanderAddress,
                                 kVibrationPwmRegister, pwmData,
                                 sizeof(pwmData),
                                 kVibrationExpanderBusFrequency)) {
        return;
    }
    vibrationStopsAtMs_ = millis() + durationMs;
    vibrationActive_ = true;
    vibrationStopRetryScheduled_ = false;
}

void DeviceServices::updateVibration(uint32_t nowMs) {
    if (vibrationActive_ &&
        mimoMath::deadlineReached(nowMs, vibrationStopsAtMs_) &&
        (!vibrationStopRetryScheduled_ ||
         mimoMath::deadlineReached(nowMs, nextVibrationStopAttemptMs_))) {
        stopVibration(nowMs);
    }
}

void DeviceServices::setupVibration() {
    const m5ioe1_err_t error =
        vibrationExpander_.begin(&M5.In_I2C, kVibrationExpanderAddress,
                                 M5IOE1_I2C_FREQ_100K);
    vibrationReady_ = error == M5IOE1_OK;
    if (vibrationReady_) {
        vibrationReady_ =
            vibrationExpander_.setPwmFrequency(200) == M5IOE1_OK;
    }
    if (vibrationReady_) {
        // Configure the PWM pin once through the verified driver. Runtime
        // haptics then need only one two-byte register write instead of a
        // write/readback/ GPIO-mode sequence that can stall an animation frame.
        vibrationReady_ = vibrationExpander_.setPwmDuty12bit(
                              M5IOE1_PWM_CH1, 0, false, true) == M5IOE1_OK;
    }
}

