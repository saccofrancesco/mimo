#include <Arduino.h>
#include <M5Unified.h>
#include <mimo.h>

// Keep one face instance so its pose can be reused by the application
MimoFace mimoFace;

namespace {

enum class GestureAxis : uint8_t { None, Horizontal, Vertical };

constexpr int kGestureDirectionLockPx = 12;
constexpr int kGestureCommitPx = 52;

GestureAxis gestureAxis = GestureAxis::None;
int touchStartX = 0;
int touchStartY = 0;
bool gestureCommitted = false;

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
            } else if (!gestureCommitted &&
                       gestureAxis == GestureAxis::Vertical &&
                       abs(deltaY) >= kGestureCommitPx) {
                deltaY > 0 ? mimoFace.showSleepy(nowMs)
                           : mimoFace.showSurprised(nowMs);
                gestureCommitted = true;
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
    Serial.begin(115200);
    Serial.println("Mimo started");
    mimoFace.begin();
}

// Arduino calls loop continuously to update the board and face animation
void loop() {
    M5.update();
    const uint32_t nowMs = millis();
    if (M5.BtnA.wasClicked()) {
        mimoFace.showPrevious(nowMs);
    }
    if (M5.BtnB.wasClicked()) {
        mimoFace.showNext(nowMs);
    }
    handleTouch(nowMs);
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
