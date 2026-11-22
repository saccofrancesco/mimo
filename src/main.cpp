#include <Arduino.h>
#include <M5IOE1.h>
#include <M5Unified.h>
#include <math.h>
#include <mimo.h>
#include <stdio.h>
#include <string.h>

// Keep one face instance so its pose can be reused by the application
MimoFace mimoFace;

namespace {

enum class GestureAxis : uint8_t { None, Horizontal, Vertical };

constexpr int kGestureDirectionLockPx = 12;
constexpr int kGestureCommitPx = 52;
constexpr uint8_t kIoeAddress = 0x4F;
constexpr uint8_t kVibrationPwmRegister = 0x1B;
constexpr uint32_t kImuUpdateIntervalMs = 20;
constexpr uint16_t kImuCalibrationSamples = 30;
constexpr float kGyroLeadReferenceDps = 180.0f;
constexpr uint32_t kShakeQuietDurationMs = 650;
constexpr uint32_t kShakeSequenceTimeoutMs = 1500;
constexpr uint32_t kShakeMaximumSwingGapMs = 480;
constexpr uint32_t kShakeMinimumSwingGapMs = 90;
constexpr uint32_t kDiagnosticRefreshIntervalMs = 120;
constexpr uint32_t kDiagnosticToggleHoldMs = 1000;
constexpr float kStrongShakeAxisDelta = 0.32f;
constexpr float kStrongShakeJerk = 0.50f;
constexpr uint8_t kRequiredShakeSwings = 4;

GestureAxis gestureAxis = GestureAxis::None;
int touchStartX = 0;
int touchStartY = 0;
bool gestureCommitted = false;
M5IOE1 ioe;
bool vibrationReady = false;
uint32_t vibrationStopsAtMs = 0;
uint32_t lastImuUpdateMs = 0;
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
uint8_t shakeSwingCount = 0;
int8_t previousShakeDirection = 0;
uint32_t shakeSequenceStartedMs = 0;
uint32_t lastStrongShakeMs = 0;
uint32_t shakeQuietStartedMs = 0;
bool diagnosticMode = false;
bool diagnosticToggleLatched = false;
bool diagnosticComboToggled = false;
uint32_t diagnosticComboStartedMs = 0;
uint32_t lastDiagnosticRefreshMs = 0;
bool diagnosticImuAvailable = false;
float diagnosticAccelX = 0.0f;
float diagnosticAccelY = 0.0f;
float diagnosticAccelZ = 0.0f;
float diagnosticGyroX = 0.0f;
float diagnosticGyroY = 0.0f;
float diagnosticGyroZ = 0.0f;
int diagnosticTouchX = 0;
int diagnosticTouchY = 0;
bool diagnosticTouchPressed = false;
char diagnosticLastEvent[40] = "Waiting for input";

void startVibration(uint8_t strength, uint16_t durationMs);

void setDiagnosticEvent(const char *event) {
    snprintf(diagnosticLastEvent, sizeof(diagnosticLastEvent), "%s", event);
}

void drawDiagnosticLine(uint8_t row, const char *text) {
    constexpr int kLeftMargin = 6;
    constexpr int kTopMargin = 5;
    constexpr int kLineHeight = 10;
    const int y = kTopMargin + row * kLineHeight;
    M5.Display.fillRect(kLeftMargin, y, M5.Display.width() - 2 * kLeftMargin,
                        kLineHeight, TFT_BLACK);
    M5.Display.drawString(text, kLeftMargin, y);
}

void refreshDiagnosticScreen(uint32_t nowMs, bool forceRefresh = false) {
    if (!forceRefresh &&
        nowMs - lastDiagnosticRefreshMs < kDiagnosticRefreshIntervalMs) {
        return;
    }
    lastDiagnosticRefreshMs = nowMs;

    diagnosticImuAvailable = M5.Imu.update();
    if (diagnosticImuAvailable) {
        const auto imu = M5.Imu.getImuData();
        diagnosticAccelX = imu.accel.x;
        diagnosticAccelY = imu.accel.y;
        diagnosticAccelZ = imu.accel.z;
        diagnosticGyroX = imu.gyro.x;
        diagnosticGyroY = imu.gyro.y;
        diagnosticGyroZ = imu.gyro.z;
    }

    const bool touchAvailable = M5.Touch.isEnabled();
    if (touchAvailable) {
        const auto touch = M5.Touch.getDetail(0);
        diagnosticTouchX = touch.x;
        diagnosticTouchY = touch.y;
        diagnosticTouchPressed = touch.isPressed();
        if (touch.wasPressed()) {
            snprintf(diagnosticLastEvent, sizeof(diagnosticLastEvent),
                     "Touch down %d,%d", touch.x, touch.y);
        } else if (touch.wasReleased()) {
            setDiagnosticEvent("Touch released");
        }
    } else {
        diagnosticTouchPressed = false;
    }

    M5.Display.setFont(&fonts::Font0);
    M5.Display.setTextDatum(textdatum_t::top_left);
    M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);

    char line[48];
    drawDiagnosticLine(0, "MIMO HARDWARE DIAGNOSTICS");
    drawDiagnosticLine(1, "Hold A+B for 1s to exit");
    snprintf(line, sizeof(line), "DISPLAY %d x %d", M5.Display.width(),
             M5.Display.height());
    drawDiagnosticLine(2, line);
    snprintf(line, sizeof(line), "TOUCH %s", touchAvailable ? "ready" : "off");
    drawDiagnosticLine(3, line);
    snprintf(line, sizeof(line), "TOUCH %s at %d,%d",
             diagnosticTouchPressed ? "down" : "up", diagnosticTouchX,
             diagnosticTouchY);
    drawDiagnosticLine(4, line);
    drawDiagnosticLine(5,
                       diagnosticImuAvailable ? "IMU ready" : "IMU no sample");
    snprintf(line, sizeof(line), "ACCEL X%+.2f Y%+.2f Z%+.2f", diagnosticAccelX,
             diagnosticAccelY, diagnosticAccelZ);
    drawDiagnosticLine(6, line);
    snprintf(line, sizeof(line), "GYRO  X%+.1f Y%+.1f Z%+.1f", diagnosticGyroX,
             diagnosticGyroY, diagnosticGyroZ);
    drawDiagnosticLine(7, line);
    drawDiagnosticLine(8, vibrationReady ? "VIBRATION ready" : "VIBRATION off");
    drawDiagnosticLine(9, "A: vibration pulse    B: refresh");
    snprintf(line, sizeof(line), "LAST %s", diagnosticLastEvent);
    drawDiagnosticLine(10, line);
}

// Consume A+B while the diagnostic screen is entered or exited
bool updateDiagnosticMode(uint32_t nowMs) {
    const bool bothButtonsPressed = M5.BtnA.isPressed() && M5.BtnB.isPressed();
    if (bothButtonsPressed) {
        if (diagnosticComboStartedMs == 0) {
            diagnosticComboStartedMs = nowMs;
            diagnosticToggleLatched = true;
        }
        if (!diagnosticComboToggled &&
            nowMs - diagnosticComboStartedMs >= kDiagnosticToggleHoldMs) {
            diagnosticMode = !diagnosticMode;
            diagnosticComboToggled = true;
            diagnosticComboStartedMs = 0;
            if (diagnosticMode) {
                M5.Display.fillScreen(TFT_BLACK);
                setDiagnosticEvent("Diagnostics opened");
                refreshDiagnosticScreen(nowMs, true);
            } else {
                mimoFace.redraw();
            }
            return true;
        }
        return true;
    }

    if (diagnosticToggleLatched) {
        diagnosticComboStartedMs = 0;
        if (!M5.BtnA.isPressed() && !M5.BtnB.isPressed()) {
            diagnosticToggleLatched = false;
            diagnosticComboToggled = false;
        }
        return true;
    }
    diagnosticComboStartedMs = 0;
    return false;
}

void handleDiagnosticMode(uint32_t nowMs) {
    if (M5.BtnA.wasClicked()) {
        startVibration(180, 90);
        setDiagnosticEvent("Button A vibration pulse");
        refreshDiagnosticScreen(nowMs, true);
    }
    if (M5.BtnB.wasClicked()) {
        setDiagnosticEvent("Button B refresh");
        refreshDiagnosticScreen(nowMs, true);
    }
    refreshDiagnosticScreen(nowMs);
}

void resetShakeSequence() {
    shakeSwingCount = 0;
    previousShakeDirection = 0;
    shakeSequenceStartedMs = 0;
    lastStrongShakeMs = 0;
}

void interruptShakeReaction() {
    shakeReactionActive = false;
    shakeQuietStartedMs = 0;
    resetShakeSequence();
}

bool isExpressionCommand(char command) {
    switch (command) {
    case 'i':
    case 'I':
    case 'h':
    case 'H':
    case 's':
    case 'S':
    case 'e':
    case 'E':
    case 'c':
    case 'C':
    case 'u':
    case 'U':
    case 'a':
    case 'A':
    case 'd':
    case 'D':
    case 'w':
    case 'W':
    case 'z':
    case 'Z':
    case 'l':
    case 'L':
    case 't':
    case 'T':
        return true;
    default:
        return false;
    }
}

void startVibration(uint8_t strength = 150, uint16_t durationMs = 45) {
    if (!vibrationReady)
        return;
    const uint16_t duty = static_cast<uint16_t>(strength) * 4095 / 255;
    if (ioe.setPwmDuty12bit(M5IOE1_PWM_CH1, duty, false, true) == M5IOE1_OK) {
        vibrationStopsAtMs = millis() + durationMs;
    }
}

void updateVibration(uint32_t nowMs) {
    if (vibrationReady && vibrationStopsAtMs != 0 &&
        static_cast<int32_t>(nowMs - vibrationStopsAtMs) >= 0) {
        ioe.setPwmDuty12bit(M5IOE1_PWM_CH1, 0, false, true);
        vibrationStopsAtMs = 0;
    }
}

void setupVibration() {
    vibrationReady =
        ioe.begin(&M5.In_I2C, kIoeAddress, M5IOE1_I2C_FREQ_100K) == M5IOE1_OK;
    if (vibrationReady) {
        vibrationReady =
            ioe.setPwmFrequency(200) == M5IOE1_OK &&
            ioe.setPwmDuty12bit(M5IOE1_PWM_CH1, 0, false, true) == M5IOE1_OK;
    }
}

void handleImu(uint32_t nowMs) {
    if (nowMs - lastImuUpdateMs < kImuUpdateIntervalMs)
        return;
    lastImuUpdateMs = nowMs;
    if (!M5.Imu.update())
        return;

    const auto imu = M5.Imu.getImuData();
    // Map both sensor vectors into screen coordinates before using them.
    const float screenX = imu.accel.y;
    const float screenY = imu.accel.x;
    const float screenZ = imu.accel.z;
    const float screenGyroX = imu.gyro.y;
    const float screenGyroY = imu.gyro.x;
    if (imuCalibrationCount == 0) {
        filteredAccelX = screenX;
        filteredAccelY = screenY;
        previousAccelX = screenX;
        previousAccelY = screenY;
        previousAccelZ = screenZ;
    } else {
        filteredAccelX += (screenX - filteredAccelX) * 0.32f;
        filteredAccelY += (screenY - filteredAccelY) * 0.32f;
    }

    const float deltaX = screenX - previousAccelX;
    const float deltaY = screenY - previousAccelY;
    const float deltaZ = screenZ - previousAccelZ;
    previousAccelX = screenX;
    previousAccelY = screenY;
    previousAccelZ = screenZ;
    const float jerk = fabsf(deltaX) + fabsf(deltaY) + fabsf(deltaZ);
    shakeEnergy = shakeEnergy * 0.72f + jerk * 0.28f;

    if (imuCalibrationCount < kImuCalibrationSamples) {
        const float sampleCount = static_cast<float>(imuCalibrationCount + 1);
        neutralAccelX += (screenX - neutralAccelX) / sampleCount;
        neutralAccelY += (screenY - neutralAccelY) / sampleCount;
        ++imuCalibrationCount;
        if (imuCalibrationCount == kImuCalibrationSamples) {
            Serial.println("Mimo IMU ready");
        }
        return;
    }

    mimoFace.setTiltTarget(-(filteredAccelX - neutralAccelX) / 0.28f,
                           -(filteredAccelY - neutralAccelY) / 0.28f,
                           -screenGyroY / kGyroLeadReferenceDps,
                           screenGyroX / kGyroLeadReferenceDps);

    // Convert the high-pass acceleration into a short, damped face recoil.
    const float shakeIntensity =
        shakeEnergy > 0.055f ? (shakeEnergy - 0.055f) / 0.48f : 0.0f;
    float shakeX = -deltaX / 0.28f;
    float shakeY = -deltaY / 0.28f;
    if (shakeX < -1.0f)
        shakeX = -1.0f;
    if (shakeX > 1.0f)
        shakeX = 1.0f;
    if (shakeY < -1.0f)
        shakeY = -1.0f;
    if (shakeY > 1.0f)
        shakeY = 1.0f;
    mimoFace.setShakeTarget(shakeX, shakeY, shakeIntensity);

    // Keep dizzy active during movement, then resume the base after a quiet
    // interval. New user-selected expressions can interrupt this reaction.
    if (shakeReactionActive) {
        if (shakeIntensity > 0.10f) {
            shakeQuietStartedMs = 0;
        } else if (shakeQuietStartedMs == 0) {
            shakeQuietStartedMs = nowMs;
        } else if (nowMs - shakeQuietStartedMs >= kShakeQuietDurationMs) {
            shakeReactionActive = false;
            shakeQuietStartedMs = 0;
            resetShakeSequence();
            mimoFace.resumeBaseExpression(nowMs);
            Serial.println("IMU settled; resumed base expression");
        }
        return;
    }

    if (shakeSwingCount > 0 &&
        (nowMs - shakeSequenceStartedMs > kShakeSequenceTimeoutMs ||
         nowMs - lastStrongShakeMs > kShakeMaximumSwingGapMs)) {
        resetShakeSequence();
    }

    // Require alternating strong X-axis swings; one isolated bump is ignored.
    const bool strongSwing =
        jerk >= kStrongShakeJerk && fabsf(deltaX) >= kStrongShakeAxisDelta;
    if (shakeSwingCount == 0) {
        if (strongSwing) {
            shakeSwingCount = 1;
            previousShakeDirection = deltaX >= 0.0f ? 1 : -1;
            shakeSequenceStartedMs = nowMs;
            lastStrongShakeMs = nowMs;
        }
        return;
    }

    const int8_t direction = deltaX >= 0.0f ? 1 : -1;
    const uint32_t swingGapMs = nowMs - lastStrongShakeMs;
    if (strongSwing && direction != previousShakeDirection &&
        swingGapMs >= kShakeMinimumSwingGapMs &&
        swingGapMs <= kShakeMaximumSwingGapMs) {
        ++shakeSwingCount;
        previousShakeDirection = direction;
        lastStrongShakeMs = nowMs;
        Serial.printf("IMU shake swing %u/%u, gap=%lums\n",
                      static_cast<unsigned>(shakeSwingCount),
                      static_cast<unsigned>(kRequiredShakeSwings),
                      static_cast<unsigned long>(swingGapMs));
    }

    if (shakeSwingCount >= kRequiredShakeSwings) {
        shakeReactionActive = true;
        shakeQuietStartedMs = 0;
        resetShakeSequence();
        mimoFace.showDizzyLoop(nowMs);
        startVibration(190, 80);
        Serial.println("IMU repeated horizontal shake; dizzy loop started");
    }
}

void handleTouch(uint32_t nowMs) {
    if (!M5.Touch.isEnabled()) {
        mimoFace.releaseTouch();
        return;
    }

    const auto touch = M5.Touch.getDetail(0);
    if (touch.wasPressed()) {
        gestureAxis = GestureAxis::None;
        gestureCommitted = false;
        touchStartX = touch.x;
        touchStartY = touch.y;
    }

    if (touch.isPressed()) {
        const int deltaX = touch.x - touchStartX;
        const int deltaY = touch.y - touchStartY;

        if (touch.wasHold() && !gestureCommitted) {
            gestureCommitted = true;
            gestureAxis = GestureAxis::None;
            mimoFace.releaseTouch();
            interruptShakeReaction();
            mimoFace.showAngry(nowMs);
            startVibration();
            return;
        }

        if (gestureAxis == GestureAxis::None &&
            (abs(deltaX) >= kGestureDirectionLockPx ||
             abs(deltaY) >= kGestureDirectionLockPx)) {
            gestureAxis = abs(deltaX) >= abs(deltaY) ? GestureAxis::Horizontal
                                                     : GestureAxis::Vertical;
        }

        if (gestureAxis == GestureAxis::None) {
            mimoFace.setTouchTarget(touch.x, touch.y);
        } else {
            mimoFace.releaseTouch();
            if (!gestureCommitted && gestureAxis == GestureAxis::Horizontal &&
                abs(deltaX) >= kGestureCommitPx) {
                interruptShakeReaction();
                deltaX < 0 ? mimoFace.showNext(nowMs)
                           : mimoFace.showPrevious(nowMs);
                gestureCommitted = true;
                startVibration(125, 35);
            } else if (!gestureCommitted &&
                       gestureAxis == GestureAxis::Vertical &&
                       abs(deltaY) >= kGestureCommitPx) {
                interruptShakeReaction();
                deltaY > 0 ? mimoFace.showSleepy(nowMs)
                           : mimoFace.showSurprised(nowMs);
                gestureCommitted = true;
                startVibration(125, 35);
            }
        }
    }

    if (touch.wasReleased()) {
        mimoFace.releaseTouch();
        if (!gestureCommitted && gestureAxis == GestureAxis::None &&
            touch.wasClicked()) {
            interruptShakeReaction();
            if (touch.getClickCount() >= 2) {
                mimoFace.showSurprised(nowMs);
            } else {
                mimoFace.showHappy(nowMs);
            }
            startVibration();
        }
        gestureAxis = GestureAxis::None;
        gestureCommitted = false;
    }
}

} // namespace

// Arduino calls setup once to initialize the board and draw the initial face
void setup() {
    // Initialize the display before asking MimoFace to render on it
    auto config = M5.config();
    config.serial_baudrate = 115200;
    M5.begin(config);
    M5.Touch.setHoldThresh(650);
    M5.Touch.setFlickThresh(kGestureDirectionLockPx);
    setupVibration();
    Serial.begin(115200);
    Serial.println("Mimo started");
    mimoFace.begin();
}

// Arduino calls loop continuously to update the board and face animation
void loop() {
    M5.update();
    const uint32_t nowMs = millis();
    updateVibration(nowMs);
    const bool diagnosticToggleHandled = updateDiagnosticMode(nowMs);
    if (diagnosticMode) {
        if (diagnosticToggleHandled) {
            refreshDiagnosticScreen(nowMs);
        } else {
            handleDiagnosticMode(nowMs);
        }
        delay(1);
        return;
    }
    if (diagnosticToggleHandled) {
        delay(1);
        return;
    }
    if (M5.BtnA.wasClicked()) {
        interruptShakeReaction();
        mimoFace.showPrevious(nowMs);
        startVibration(125, 35);
    }
    if (M5.BtnB.wasClicked()) {
        interruptShakeReaction();
        mimoFace.showNext(nowMs);
        startVibration(125, 35);
    }
    handleTouch(nowMs);
    handleImu(nowMs);
    // Ignore line endings and route one-letter commands to expressions
    while (Serial.available() > 0) {
        const char command = static_cast<char>(Serial.read());
        if (command == '\r' || command == '\n') {
            continue;
        }
        Serial.printf("[Mimo] received: %c\n", command);
        if (isExpressionCommand(command)) {
            interruptShakeReaction();
        }
        if (command == 'i' || command == 'I') {
            mimoFace.showIdle(nowMs);
        } else if (command == 'h' || command == 'H') {
            mimoFace.showHappy(nowMs);
        } else if (command == 's' || command == 'S') {
            mimoFace.showSurprised(nowMs);
        } else if (command == 'e' || command == 'E') {
            mimoFace.showExcited(nowMs);
        } else if (command == 'c' || command == 'C') {
            mimoFace.showCurious(nowMs);
        } else if (command == 'u' || command == 'U') {
            mimoFace.showConfused(nowMs);
        } else if (command == 'a' || command == 'A') {
            mimoFace.showAngry(nowMs);
        } else if (command == 'd' || command == 'D') {
            mimoFace.showSad(nowMs);
        } else if (command == 'w' || command == 'W') {
            mimoFace.showSleepy(nowMs);
        } else if (command == 'z' || command == 'Z') {
            mimoFace.showDizzy(nowMs);
        } else if (command == 'l' || command == 'L') {
            mimoFace.showListening(nowMs);
        } else if (command == 't' || command == 'T') {
            mimoFace.showThinking(nowMs);
        }
    }
    mimoFace.update(nowMs);
    delay(1);
}
