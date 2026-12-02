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
    DismissedMimo,
    ReturningToMimo,
};

MimoFace mimoFace;
DeviceServices device;
MimoInteractions interactions(mimoFace, device);
AppMode appMode = AppMode::Mimo;
uint32_t appModeStartedMs = 0;
ExpressionId expressionBeforeDismissal = ExpressionId::Idle;

bool deadlineReached(uint32_t now, uint32_t deadline) {
    // Signed subtraction keeps deadline checks correct across millis() wrap.
    return deadline != 0 && static_cast<int32_t>(now - deadline) >= 0;
}

void beginMimoExit(uint32_t nowMs) {
    // Keep the visible expression so the next B press can restore it.
    expressionBeforeDismissal = mimoFace.activeExpression();
    interactions.resetForExit();
    appMode = AppMode::LeavingMimo;
    mimoFace.dismiss(nowMs);
    device.vibrate(125, 35);
}

void beginMimoReturn(uint32_t nowMs) {
    // Clear the blank screen before restoring the expression from before exit.
    appMode = AppMode::ReturningToMimo;
    appModeStartedMs = nowMs;
    mimoFace.invalidate();
    mimoFace.show(expressionBeforeDismissal, nowMs, true,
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
    case AppMode::DismissedMimo:
        if (buttonBWasClicked)
            beginMimoReturn(nowMs);
        break;
    case AppMode::LeavingMimo:
    case AppMode::ReturningToMimo:
        break;
    }

    mimoFace.update(nowMs);

    if (appMode == AppMode::LeavingMimo && mimoFace.isDismissed()) {
        appMode = AppMode::DismissedMimo;
    } else if (appMode == AppMode::ReturningToMimo &&
               deadlineReached(nowMs,
                               appModeStartedMs + kReturnToMimoDurationMs)) {
        appMode = AppMode::Mimo;
    }

    // A short yield preserves responsive buttons without slowing face frames.
    delay(1);
}
