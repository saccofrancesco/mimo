// SPDX-License-Identifier: AGPL-3.0-or-later

#include <Arduino.h>
#include <M5Unified.h>

#include "deviceServices.h"
#include "mimo.h"
#include "mimoInteractions.h"

namespace {
// Pause home-screen input while Mimo exits and returns.
constexpr uint16_t kReturnToMimoDurationMs = 280;

enum class AppMode : uint8_t {
    Mimo,
    LeavingMimo,
    ReturningToMimo,
};

MimoFace mimoFace;
DeviceServices device;
MimoInteractions interactions(mimoFace, device);
AppMode appMode = AppMode::Mimo;
uint32_t appModeStartedMs = 0;

bool deadlineReached(uint32_t now, uint32_t deadline) {
    // Signed subtraction keeps deadline checks correct across millis() wrap.
    return deadline != 0 && static_cast<int32_t>(now - deadline) >= 0;
}

void beginMimoExit(uint32_t nowMs) {
    // Ignore home gestures during the exit animation, then bring Mimo back.
    interactions.resetForExit();
    appMode = AppMode::LeavingMimo;
    mimoFace.dismiss(nowMs);
    device.vibrate(125, 35);
}

void beginMimoReturn(uint32_t nowMs) {
    // Clear the dismissed face before animating the idle expression back in.
    appMode = AppMode::ReturningToMimo;
    appModeStartedMs = nowMs;
    mimoFace.invalidate();
    mimoFace.show(ExpressionId::Idle, nowMs, false,
                  kReturnToMimoDurationMs);
    device.vibrate(125, 35);
}
} // namespace

void setup() {
    // M5Unified must be ready before configuring its display, touch, and I2C.
    auto config = M5.config();
    config.serial_baudrate = 115200;
    M5.begin(config);
    Serial.begin(115200);

    M5.Display.setRotation(0);
    M5.Touch.setHoldThresh(650);
    M5.Touch.setFlickThresh(10);
    device.begin();

    if (!mimoFace.begin()) {
        M5.Display.fillScreen(TFT_BLACK);
        M5.Display.setTextColor(TFT_RED, TFT_BLACK);
        M5.Display.setTextDatum(middle_center);
        M5.Display.drawString("Avatar buffer failed", M5.Display.width() / 2,
                              M5.Display.height() / 2);
    }
}

void loop() {
    M5.update();
    const uint32_t nowMs = millis();
    // Capture edges once, then route them according to the current screen.
    const bool buttonBWasClicked = M5.BtnB.wasClicked();
    const bool buttonAWasClicked = M5.BtnA.wasClicked();
    device.update(nowMs);

    switch (appMode) {
    case AppMode::Mimo:
        if (buttonBWasClicked)
            beginMimoExit(nowMs);
        else
            interactions.update(nowMs, buttonAWasClicked);
        break;
    case AppMode::LeavingMimo:
    case AppMode::ReturningToMimo:
        break;
    }

    mimoFace.update(nowMs);

    if (appMode == AppMode::LeavingMimo && mimoFace.isDismissed()) {
        beginMimoReturn(nowMs);
    } else if (appMode == AppMode::ReturningToMimo &&
               deadlineReached(nowMs,
                               appModeStartedMs + kReturnToMimoDurationMs)) {
        appMode = AppMode::Mimo;
    }

    // A short yield preserves responsive buttons without slowing face frames.
    delay(1);
}
