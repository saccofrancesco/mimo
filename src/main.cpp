// SPDX-License-Identifier: AGPL-3.0-or-later

#include <Arduino.h>
#include <M5IOE1.h>
#include <M5Unified.h>
#include <M5PM1.h>

#include <mimo.h>

namespace {

constexpr uint8_t kIoeAddress = 0x4F;
constexpr uint8_t kVibrationPwmRegister = 0x1B;
constexpr uint32_t kIoeBusFrequency = M5IOE1_I2C_FREQ_100K;
constexpr uint32_t kDiagnosticRefreshIntervalMs = 100;
constexpr uint32_t kImuInteractionIntervalMs = 20;
constexpr uint32_t kPowerStatusPollIntervalMs = 250;
constexpr uint32_t kChargingLevelRefreshIntervalMs = 15000;
constexpr uint32_t kBrightnessIdleTimeoutMs = 60000;
constexpr uint32_t kBrightnessFadeDurationMs = 3000;
constexpr uint32_t kShakeReleaseDelayMs = 650;
constexpr uint32_t kShakeSequenceTimeoutMs = 1500;
constexpr uint32_t kShakeMaximumSwingGapMs = 480;
constexpr uint32_t kShakeMinimumSwingGapMs = 90;
constexpr float kStrongShakeAxisDelta = 0.32f;
constexpr float kStrongShakeJerk = 0.50f;
constexpr uint8_t kRequiredShakeSwings = 4;
constexpr uint8_t kPowerStateDebounceSamples = 3;
constexpr uint8_t kMaximumDisplayBrightness = 255;
constexpr uint8_t kIdleDisplayBrightness = 112;
constexpr uint16_t kImuCalibrationSamples = 30;
constexpr int16_t kExternalPowerMinimumMv = 4000;
constexpr int16_t kGestureDirectionLockPx = 12;
constexpr int16_t kGestureCommitPx = 52;
constexpr uint16_t kSwipeTransitionMs = 160;

enum class GestureAxis : uint8_t { None, Horizontal, Vertical };

M5IOE1 ioe;
M5PM1 powerManager;
MimoFace mimoFace;
bool vibrationReady = false;
bool diagnosticMode = false;
bool diagnosticToggleLatched = false;
uint32_t vibrationStopsAtMs = 0;
uint32_t lastDiagnosticRefreshMs = 0;
uint32_t lastImuInteractionMs = 0;
uint32_t lastPowerStatusPollMs = 0;
uint32_t lastChargingLevelRefreshMs = 0;
uint32_t lastDisplayActivityMs = 0;
uint32_t lastBrightnessUpdateMs = 0;
uint32_t shakeQuietStartedMs = 0;
uint16_t imuCalibrationCount = 0;
float filteredAccelX = 0.0f;
float filteredAccelY = 0.0f;
float neutralAccelX = 0.0f;
float neutralAccelY = 0.0f;
float previousAccelX = 0.0f;
float previousAccelY = 0.0f;
float previousAccelZ = 0.0f;
float shakeEnergy = 0.0f;
bool shakeReactionActive = false;
bool powerStateInitialized = false;
bool externalPowerConnected = false;
bool externalPowerCandidate = false;
uint8_t powerCandidateSamples = 0;
uint8_t shakeSwingCount = 0;
int8_t previousShakeDirection = 0;
uint32_t shakeSequenceStartedMs = 0;
uint32_t lastStrongShakeMs = 0;
String lastDiagnosticEvent = "Waiting for input";
String serialCommand;
GestureAxis gestureAxis = GestureAxis::None;
bool gestureCommitted = false;
float currentDisplayBrightness = kMaximumDisplayBrightness;
uint8_t appliedDisplayBrightness = kMaximumDisplayBrightness;

bool reached(uint32_t now, uint32_t deadline) {
    return deadline != 0 && static_cast<int32_t>(now - deadline) >= 0;
}

void resetShakeSequence() {
    shakeSwingCount = 0;
    previousShakeDirection = 0;
    shakeSequenceStartedMs = 0;
    lastStrongShakeMs = 0;
}

void setFont() {
    M5.Display.setFont(&fonts::efontCN_16);
    M5.Display.setTextSize(1);
    M5.Display.setTextDatum(top_left);
}

void drawDiagnosticLine(int y, const String &label, const String &value,
                        uint16_t color = TFT_WHITE) {
    M5.Display.fillRect(46, y, 374, 22, TFT_BLACK);
    M5.Display.setTextColor(TFT_DARKGREY, TFT_BLACK);
    M5.Display.drawString(label, 46, y);
    M5.Display.setTextColor(color, TFT_BLACK);
    M5.Display.drawString(value, 156, y);
}

void drawDiagnosticFrame() {
    M5.Display.fillScreen(TFT_BLACK);
    const int cx = M5.Display.width() / 2;
    const int cy = M5.Display.height() / 2;
    M5.Display.drawCircle(cx, cy, min(cx, cy) - 3, TFT_DARKGREY);
    M5.Display.drawCircle(cx, cy, min(cx, cy) - 12, TFT_NAVY);

    setFont();
    M5.Display.setTextDatum(top_center);
    M5.Display.setTextColor(TFT_CYAN, TFT_BLACK);
    M5.Display.drawString("Hardware Check", cx, 45);
    M5.Display.setTextColor(TFT_DARKGREY, TFT_BLACK);
    M5.Display.drawString("Hold B to return", cx, 72);
    M5.Display.setTextDatum(top_left);

    drawDiagnosticLine(112, "Display",
                       String(M5.Display.width()) + " x " +
                           String(M5.Display.height()),
                       TFT_GREEN);
    drawDiagnosticLine(146, "IMU", "initializing...");
    drawDiagnosticLine(180, "Touch",
                       M5.Touch.isEnabled() ? "enabled" : "not detected");
    drawDiagnosticLine(214, "Vibration",
                       vibrationReady ? "ready" : "not detected");
    drawDiagnosticLine(264, "Last event", lastDiagnosticEvent, TFT_YELLOW);

    M5.Display.setTextDatum(top_center);
    M5.Display.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
    M5.Display.drawString("A: vibrate", cx, 340);
    M5.Display.drawString("B: redraw", cx, 370);
    M5.Display.drawString("Touch: show coordinates", cx, 400);
    M5.Display.setTextDatum(top_left);
}

void setDiagnosticEvent(const String &event) {
    lastDiagnosticEvent = event;
    drawDiagnosticLine(264, "Last event", lastDiagnosticEvent, TFT_YELLOW);
    Serial.println(event);
}

void stopVibration() {
    if (!vibrationReady)
        return;
    const uint8_t pwmData[2] = {0, 0x80};
    M5.In_I2C.writeRegister(kIoeAddress, kVibrationPwmRegister, pwmData,
                            sizeof(pwmData), kIoeBusFrequency);
    vibrationStopsAtMs = 0;
}

void setupPowerButton() {
    const m5pm1_err_t initError = powerManager.begin(
        &M5.In_I2C, M5PM1_DEFAULT_ADDR, M5PM1_I2C_FREQ_100K);
    if (initError != M5PM1_OK) {
        Serial.printf("M5PM1 initialization failed: %d\n",
                      static_cast<int>(initError));
        return;
    }

    // Keep the hardware power-on, double-click-off, and download actions, but
    // prevent a short press from resetting the running ESP32.
    const m5pm1_err_t buttonConfigError =
        powerManager.setSingleResetDisable(true);
    if (buttonConfigError != M5PM1_OK) {
        Serial.printf("Power button configuration failed: %d\n",
                      static_cast<int>(buttonConfigError));
        return;
    }
    Serial.println("Power button single-click reset disabled");
}

void updateDisplayBrightness(uint32_t nowMs) {
    const bool touchActive =
        M5.Touch.isEnabled() && M5.Touch.getDetail(0).isPressed();
    if (M5.BtnA.isPressed() || M5.BtnB.isPressed() || touchActive)
        lastDisplayActivityMs = nowMs;

    const uint8_t targetBrightness =
        nowMs - lastDisplayActivityMs >= kBrightnessIdleTimeoutMs
            ? kIdleDisplayBrightness
            : kMaximumDisplayBrightness;
    const uint32_t elapsedMs = nowMs - lastBrightnessUpdateMs;
    lastBrightnessUpdateMs = nowMs;
    if (elapsedMs == 0 || currentDisplayBrightness == targetBrightness)
        return;

    const float brightnessChange =
        static_cast<float>(kMaximumDisplayBrightness - kIdleDisplayBrightness) *
        static_cast<float>(elapsedMs) / kBrightnessFadeDurationMs;
    if (currentDisplayBrightness < targetBrightness) {
        currentDisplayBrightness =
            std::min(static_cast<float>(targetBrightness),
                     currentDisplayBrightness + brightnessChange);
    } else {
        currentDisplayBrightness =
            std::max(static_cast<float>(targetBrightness),
                     currentDisplayBrightness - brightnessChange);
    }

    const uint8_t brightness =
        static_cast<uint8_t>(currentDisplayBrightness);
    if (brightness != appliedDisplayBrightness) {
        M5.Display.setBrightness(brightness);
        appliedDisplayBrightness = brightness;
    }
}

void startVibration(uint8_t strength = 160, uint16_t durationMs = 45) {
    if (!vibrationReady)
        return;
    const uint16_t duty12 = static_cast<uint16_t>(strength) * 0x0FFF / 0xFF;
    const uint8_t pwmData[2] = {
        static_cast<uint8_t>(duty12 & 0xFF),
        static_cast<uint8_t>(0x80 | ((duty12 >> 8) & 0x0F)),
    };
    if (!M5.In_I2C.writeRegister(kIoeAddress, kVibrationPwmRegister, pwmData,
                                 sizeof(pwmData), kIoeBusFrequency)) {
        Serial.println("Vibration PWM write failed");
        return;
    }
    vibrationStopsAtMs = millis() + durationMs;
}

void updateVibration(uint32_t nowMs) {
    if (reached(nowMs, vibrationStopsAtMs))
        stopVibration();
}

void setupVibration() {
    const m5ioe1_err_t error =
        ioe.begin(&M5.In_I2C, kIoeAddress, M5IOE1_I2C_FREQ_100K);
    vibrationReady = error == M5IOE1_OK;
    if (vibrationReady) {
        ioe.setPwmFrequency(200);
        // Configure the PWM pin once through the verified driver. Runtime
        // haptics then need only one two-byte register write instead of a
        // write/readback/ GPIO-mode sequence that can stall an animation frame.
        vibrationReady =
            ioe.setPwmDuty12bit(M5IOE1_PWM_CH1, 0, false, true) == M5IOE1_OK;
    }
}

void handleChargingState(uint32_t nowMs) {
    if (nowMs - lastPowerStatusPollMs < kPowerStatusPollIntervalMs)
        return;
    lastPowerStatusPollMs = nowMs;

    const int16_t vbusMillivolts = M5.Power.getVBUSVoltage();
    if (vbusMillivolts < 0)
        return;
    const bool connected = vbusMillivolts >= kExternalPowerMinimumMv;
    if (powerCandidateSamples == 0 || connected != externalPowerCandidate) {
        externalPowerCandidate = connected;
        powerCandidateSamples = 1;
        return;
    }
    if (powerCandidateSamples < kPowerStateDebounceSamples)
        ++powerCandidateSamples;
    if (powerCandidateSamples < kPowerStateDebounceSamples)
        return;

    if (!powerStateInitialized) {
        powerStateInitialized = true;
        externalPowerConnected = connected;
        lastChargingLevelRefreshMs = nowMs;
        if (externalPowerConnected) {
            const int32_t level = M5.Power.getBatteryLevel();
            mimoFace.setCharging(true, level, nowMs);
            Serial.printf("External power detected: %dmV battery=%ld%%\n",
                          vbusMillivolts, static_cast<long>(level));
        }
        return;
    }

    if (connected != externalPowerConnected) {
        externalPowerConnected = connected;
        const int32_t level = M5.Power.getBatteryLevel();
        mimoFace.setCharging(externalPowerConnected, level, nowMs);
        lastChargingLevelRefreshMs = nowMs;
        Serial.printf("External power %s: %dmV battery=%ld%%\n",
                      externalPowerConnected ? "connected" : "disconnected",
                      vbusMillivolts, static_cast<long>(level));
        return;
    }

    if (externalPowerConnected &&
        nowMs - lastChargingLevelRefreshMs >=
            kChargingLevelRefreshIntervalMs) {
        lastChargingLevelRefreshMs = nowMs;
        mimoFace.setCharging(true, M5.Power.getBatteryLevel(), nowMs);
    }
}

void trigger(ExpressionId expression, uint32_t nowMs,
             uint16_t firstTransitionMs = 0) {
    mimoFace.show(expression, nowMs, true, firstTransitionMs);
    startVibration();
    Serial.printf("Expression: %s\n", mimoFace.activeName());
}

void handleProductTouch(uint32_t nowMs) {
    if (!M5.Touch.isEnabled())
        return;
    const auto touch = M5.Touch.getDetail(0);

    if (touch.wasPressed()) {
        gestureAxis = GestureAxis::None;
        gestureCommitted = false;
    }

    if (touch.wasHold() && gestureAxis == GestureAxis::None &&
        !gestureCommitted) {
        gestureCommitted = true;
        mimoFace.releaseTouch();
        trigger(ExpressionId::Angry, nowMs);
        return;
    }

    if (touch.isPressed()) {
        const bool moving = touch.isFlicking() || touch.isDragging();
        const int deltaX = moving ? touch.distanceX() : 0;
        const int deltaY = moving ? touch.distanceY() : 0;

        if (gestureAxis == GestureAxis::None &&
            std::max(abs(deltaX), abs(deltaY)) >= kGestureDirectionLockPx) {
            gestureAxis = abs(deltaX) >= abs(deltaY) ? GestureAxis::Horizontal
                                                     : GestureAxis::Vertical;
        }

        if (gestureAxis == GestureAxis::Horizontal) {
            mimoFace.releaseTouch();
            const int8_t direction = deltaX > 0 ? -1 : 1;
            mimoFace.setSwipeOffset(deltaX, 0.0f,
                                    gestureCommitted ? 0 : direction);
            if (!gestureCommitted && abs(deltaX) >= kGestureCommitPx) {
                mimoFace.commitSwipe(direction, nowMs, kSwipeTransitionMs);
                gestureCommitted = true;
                startVibration(125, 35);
                Serial.printf("Swipe commit: %s dx=%d\n", mimoFace.activeName(),
                              deltaX);
            }
            return;
        }

        if (gestureAxis == GestureAxis::Vertical) {
            mimoFace.releaseTouch();
            mimoFace.setSwipeOffset(0.0f, deltaY, 0);
            if (!gestureCommitted && abs(deltaY) >= kGestureCommitPx) {
                trigger(deltaY > 0 ? ExpressionId::Sleepy
                                   : ExpressionId::Surprised,
                        nowMs, kSwipeTransitionMs);
                gestureCommitted = true;
                Serial.printf("Vertical swipe commit: %s dy=%d\n",
                              mimoFace.activeName(), deltaY);
            }
            return;
        }

        if (!gestureCommitted)
            mimoFace.setTouchTarget(touch.x, touch.y);
    }

    if (touch.wasReleased()) {
        const bool consumed =
            gestureCommitted || gestureAxis != GestureAxis::None;
        mimoFace.releaseTouch();
        mimoFace.releaseSwipe();
        gestureAxis = GestureAxis::None;
        gestureCommitted = false;
        if (consumed)
            return;
    }

    if (gestureCommitted) {
        return;
    }

    if (touch.wasClicked()) {
        trigger(touch.getClickCount() >= 2 ? ExpressionId::Surprised
                                           : ExpressionId::Happy,
                nowMs);
    }
}

void handleImuInteraction(uint32_t nowMs) {
    if (nowMs - lastImuInteractionMs < kImuInteractionIntervalMs)
        return;
    lastImuInteractionMs = nowMs;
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
    if (imuCalibrationCount == 0) {
        filteredAccelX = screenAccelX;
        filteredAccelY = screenAccelY;
        previousAccelX = screenAccelX;
        previousAccelY = screenAccelY;
        previousAccelZ = screenAccelZ;
    } else {
        filteredAccelX += (screenAccelX - filteredAccelX) * kFilterAmount;
        filteredAccelY += (screenAccelY - filteredAccelY) * kFilterAmount;
    }

    if (imuCalibrationCount < kImuCalibrationSamples) {
        neutralAccelX += screenAccelX / kImuCalibrationSamples;
        neutralAccelY += screenAccelY / kImuCalibrationSamples;
        ++imuCalibrationCount;
        if (imuCalibrationCount == kImuCalibrationSamples) {
            Serial.printf("IMU interaction ready: neutral x=%.2f y=%.2f\n",
                          neutralAccelX, neutralAccelY);
        }
    } else {
        // Roughly 0.28 g of tilt reaches full gaze travel. Neutral adaptation
        // is deliberately very slow so eyes keep looking in the chosen
        // direction while the user holds the device at an angle. Gyroscope
        // feed-forward makes the eyes lead during rotation; gravity keeps the
        // final direction.
        neutralAccelX += (filteredAccelX - neutralAccelX) * 0.00015f;
        neutralAccelY += (filteredAccelY - neutralAccelY) * 0.00015f;
        mimoFace.setTiltTarget(-(filteredAccelX - neutralAccelX) / 0.28f,
                               -(filteredAccelY - neutralAccelY) / 0.28f,
                               -screenGyroY / 180.0f, screenGyroX / 180.0f);
    }

    const float deltaX = screenAccelX - previousAccelX;
    const float deltaY = screenAccelY - previousAccelY;
    const float deltaZ = screenAccelZ - previousAccelZ;
    const float jerk = fabsf(deltaX) + fabsf(deltaY) + fabsf(deltaZ);
    previousAccelX = screenAccelX;
    previousAccelY = screenAccelY;
    previousAccelZ = screenAccelZ;
    shakeEnergy = shakeEnergy * 0.72f + jerk * 0.28f;

    if (imuCalibrationCount < kImuCalibrationSamples)
        return;

    const float shakeIntensity =
        std::max(0.0f, std::min(1.0f, (shakeEnergy - 0.055f) / 0.48f));
    const float shakeDirectionX =
        std::max(-1.0f, std::min(1.0f, -deltaX / 0.28f));
    const float shakeDirectionY =
        std::max(-1.0f, std::min(1.0f, -deltaY / 0.28f));
    mimoFace.setShakeTarget(shakeDirectionX, shakeDirectionY, shakeIntensity);

    if (!shakeReactionActive) {
        if (shakeSwingCount > 0 &&
            (nowMs - shakeSequenceStartedMs > kShakeSequenceTimeoutMs ||
             nowMs - lastStrongShakeMs > kShakeMaximumSwingGapMs)) {
            resetShakeSequence();
        }

        if (shakeSwingCount == 0 && jerk >= kStrongShakeJerk) {
            if (fabsf(deltaX) >= kStrongShakeAxisDelta) {
                shakeSwingCount = 1;
                previousShakeDirection = deltaX >= 0.0f ? 1 : -1;
                shakeSequenceStartedMs = nowMs;
                lastStrongShakeMs = nowMs;
                Serial.printf("IMU horizontal swing 1/%u delta=%.2f\n",
                              kRequiredShakeSwings, deltaX);
            }
        } else if (shakeSwingCount > 0) {
            const int8_t direction = deltaX >= 0.0f ? 1 : -1;
            const uint32_t swingGapMs = nowMs - lastStrongShakeMs;
            const bool strongEnough = jerk >= kStrongShakeJerk &&
                                      fabsf(deltaX) >= kStrongShakeAxisDelta;
            if (strongEnough && direction != previousShakeDirection &&
                swingGapMs >= kShakeMinimumSwingGapMs &&
                swingGapMs <= kShakeMaximumSwingGapMs) {
                ++shakeSwingCount;
                previousShakeDirection = direction;
                lastStrongShakeMs = nowMs;
                Serial.printf(
                    "IMU horizontal swing %u/%u delta=%.2f gap=%lums\n",
                    shakeSwingCount, kRequiredShakeSwings, deltaX,
                    static_cast<unsigned long>(swingGapMs));
            }
        }

        if (shakeSwingCount >= kRequiredShakeSwings) {
            shakeReactionActive = true;
            shakeQuietStartedMs = 0;
            resetShakeSequence();
            mimoFace.play(ExpressionId::Dizzy, nowMs,
                          MimoFace::PlaybackMode::Loop, false, 150);
            startVibration(190, 80);
            Serial.printf(
                "IMU repeated horizontal shake -> DIZZY energy=%.2f\n",
                shakeEnergy);
        }
        return;
    }

    if (shakeIntensity > 0.10f) {
        shakeQuietStartedMs = 0;
        return;
    }

    if (shakeQuietStartedMs == 0) {
        shakeQuietStartedMs = nowMs;
    } else if (nowMs - shakeQuietStartedMs >= kShakeReleaseDelayMs) {
        shakeReactionActive = false;
        shakeQuietStartedMs = 0;
        resetShakeSequence();
        if (mimoFace.activeExpression() == ExpressionId::Dizzy) {
            mimoFace.show(mimoFace.baseExpression(), nowMs, false, 260);
        }
        Serial.println("IMU shake settled -> BASE");
    }
}

void handleSerialCommands(uint32_t nowMs) {
    while (Serial.available() > 0) {
        const char character = static_cast<char>(Serial.read());
        if (character == '\n' || character == '\r') {
            if (serialCommand.length() == 0)
                continue;
            if (mimoFace.showFromCommand(serialCommand, nowMs)) {
                startVibration();
                Serial.printf("Command accepted: %s\n", mimoFace.activeName());
            } else {
                Serial.printf("Unknown command: %s\n", serialCommand.c_str());
            }
            serialCommand = "";
        } else if (serialCommand.length() < 32) {
            serialCommand += character;
        }
    }
}

void refreshDiagnosticSensors() {
    if (M5.Imu.update()) {
        const auto imu = M5.Imu.getImuData();
        char values[64];
        snprintf(values, sizeof(values), "H %.2f  V %.2f  Z %.2f", imu.accel.y,
                 imu.accel.x, imu.accel.z);
        drawDiagnosticLine(146, "IMU", values, TFT_GREEN);
    } else {
        drawDiagnosticLine(146, "IMU", "no data", TFT_RED);
    }

    if (M5.Touch.getCount() > 0) {
        const auto touch = M5.Touch.getDetail(0);
        drawDiagnosticLine(180, "Touch",
                           "x " + String(touch.x) + "  y " + String(touch.y),
                           TFT_GREEN);
    } else {
        drawDiagnosticLine(180, "Touch",
                           M5.Touch.isEnabled() ? "enabled" : "not detected",
                           M5.Touch.isEnabled() ? TFT_GREEN : TFT_RED);
    }
}

void setDiagnosticMode(bool enabled) {
    diagnosticMode = enabled;
    stopVibration();
    if (diagnosticMode) {
        drawDiagnosticFrame();
        Serial.println("Diagnostic mode entered");
    } else {
        mimoFace.invalidate();
        Serial.println("Expression mode entered");
    }
}

void handleDiagnosticInput(uint32_t nowMs) {
    if (M5.BtnA.wasClicked()) {
        setDiagnosticEvent("Button A clicked");
        startVibration(180, 70);
    }
    if (M5.BtnB.wasClicked()) {
        lastDiagnosticEvent = "Button B clicked";
        drawDiagnosticFrame();
        Serial.println(lastDiagnosticEvent);
    }

    const auto touch = M5.Touch.getDetail(0);
    if (touch.wasPressed()) {
        setDiagnosticEvent("Touch " + String(touch.x) + "," + String(touch.y));
    }

    if (nowMs - lastDiagnosticRefreshMs >= kDiagnosticRefreshIntervalMs) {
        lastDiagnosticRefreshMs = nowMs;
        refreshDiagnosticSensors();
    }
}

void handleDiagnosticToggle() {
    const bool diagnosticHeld = M5.BtnB.pressedFor(1000);
    if (diagnosticHeld && !diagnosticToggleLatched) {
        diagnosticToggleLatched = true;
        setDiagnosticMode(!diagnosticMode);
    } else if (!M5.BtnB.isPressed()) {
        diagnosticToggleLatched = false;
    }
}

} // namespace

void setup() {
    auto config = M5.config();
    config.serial_baudrate = 115200;
    M5.begin(config);
    Serial.begin(115200);

    setupPowerButton();
    M5.Display.setRotation(0);
    M5.Display.setBrightness(kMaximumDisplayBrightness);
    M5.Touch.setHoldThresh(650);
    M5.Touch.setFlickThresh(10);
    setupVibration();

    if (!mimoFace.begin()) {
        M5.Display.fillScreen(TFT_BLACK);
        M5.Display.setTextColor(TFT_RED, TFT_BLACK);
        M5.Display.setTextDatum(middle_center);
        M5.Display.drawString("Avatar buffer failed", M5.Display.width() / 2,
                              M5.Display.height() / 2);
        Serial.println("Avatar sprite allocation failed");
    }

    lastDisplayActivityMs = millis();
    lastBrightnessUpdateMs = lastDisplayActivityMs;

    Serial.println("Expression device started");
    Serial.println(
        "Commands: idle listening thinking happy excited curious confused "
        "angry surprised sad sleepy dizzy");
    Serial.println("Playback test: once|loop|pingpong <expression>");
    Serial.println("Button A: battery level");
    Serial.println("Hold Button B for hardware diagnostics");
}

void loop() {
    M5.update();
    const uint32_t nowMs = millis();
    updateDisplayBrightness(nowMs);
    updateVibration(nowMs);
    handleChargingState(nowMs);
    handleDiagnosticToggle();

    if (diagnosticMode) {
        handleDiagnosticInput(nowMs);
    } else {
        if (M5.BtnA.wasClicked()) {
            const int32_t batteryLevel = M5.Power.getBatteryLevel();
            mimoFace.showBattery(batteryLevel, nowMs);
            startVibration(110, 30);
            Serial.printf("Battery level: %ld%%\n",
                          static_cast<long>(batteryLevel));
        }
        handleProductTouch(nowMs);
        handleImuInteraction(nowMs);
        handleSerialCommands(nowMs);
        mimoFace.update(nowMs);
    }

    // A short cooperative yield keeps input responsive without quantizing the
    // 60 fps renderer onto a coarse 5 ms loop cadence.
    delay(1);
}
