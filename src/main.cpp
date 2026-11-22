#include <Arduino.h>
#include <M5IOE1.h>
#include <M5Unified.h>
#include <mimo.h>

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
    const float screenX = imu.accel.y;
    const float screenY = imu.accel.x;
    if (imuCalibrationCount == 0) {
        filteredAccelX = screenX;
        filteredAccelY = screenY;
    } else {
        filteredAccelX += (screenX - filteredAccelX) * 0.32f;
        filteredAccelY += (screenY - filteredAccelY) * 0.32f;
    }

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
                           -(filteredAccelY - neutralAccelY) / 0.28f);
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
                deltaX < 0 ? mimoFace.showNext(nowMs)
                           : mimoFace.showPrevious(nowMs);
                gestureCommitted = true;
                startVibration(125, 35);
            } else if (!gestureCommitted &&
                       gestureAxis == GestureAxis::Vertical &&
                       abs(deltaY) >= kGestureCommitPx) {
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
    if (M5.BtnA.wasClicked()) {
        mimoFace.showPrevious(nowMs);
        startVibration(125, 35);
    }
    if (M5.BtnB.wasClicked()) {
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
