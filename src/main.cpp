// SPDX-License-Identifier: AGPL-3.0-or-later

#include <Arduino.h>
#include <M5Unified.h>

#include "deviceServices.h"
#include "gameMenu.h"
#include "mimo.h"
#include "mimoInteractions.h"
#include "quickdrawGame.h"

namespace {
// AppMode decides which feature receives input and who may draw on the screen.
constexpr uint16_t kReturnToMimoDurationMs = 280;

enum class AppMode : uint8_t {
    Mimo,
    LeavingMimo,
    GameSelection,
    ReturningToMimo,
    Quickdraw,
};

MimoFace mimoFace;
DeviceServices device;
MimoInteractions interactions(mimoFace, device);
GameMenu gameMenu;
QuickdrawGame quickdraw(mimoFace, device);
AppMode appMode = AppMode::Mimo;
uint32_t appModeStartedMs = 0;

bool deadlineReached(uint32_t now, uint32_t deadline) {
    // Signed subtraction keeps deadline checks correct across millis() wrap.
    return deadline != 0 && static_cast<int32_t>(now - deadline) >= 0;
}

void enterGameSelection(uint32_t nowMs) {
    // Keep rendering Mimo until the exit expression has finished.
    interactions.resetForExit();
    appMode = AppMode::LeavingMimo;
    appModeStartedMs = nowMs;
    mimoFace.dismiss(nowMs);
    device.vibrate(125, 35);
}

void returnToMimo(uint32_t nowMs) {
    // The menu filled the display, so clear it before revealing Mimo.
    appMode = AppMode::ReturningToMimo;
    appModeStartedMs = nowMs;
    mimoFace.invalidate();
    mimoFace.show(ExpressionId::Idle, nowMs, false,
                  kReturnToMimoDurationMs);
    device.vibrate(125, 35);
}

void launchSelectedGame(uint32_t nowMs) {
    // The fixed catalog has one game today; each future game gets its own case.
    switch (gameMenu.selectedGame()) {
    case GameId::Quickdraw:
        appMode = AppMode::Quickdraw;
        appModeStartedMs = nowMs;
        mimoFace.invalidate();
        quickdraw.start(nowMs);
        device.vibrate(150, 40);
        break;
    }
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
    const bool buttonAWasPressed = M5.BtnA.wasPressed();
    const bool buttonAWasClicked = M5.BtnA.wasClicked();
    device.update(nowMs);

    switch (appMode) {
    case AppMode::Mimo:
        if (buttonBWasClicked)
            enterGameSelection(nowMs);
        else
            interactions.update(nowMs, buttonAWasClicked);
        break;
    case AppMode::GameSelection:
        if (buttonBWasClicked)
            returnToMimo(nowMs);
        else if (buttonAWasClicked)
            launchSelectedGame(nowMs);
        break;
    case AppMode::Quickdraw:
        if (buttonBWasClicked) {
            enterGameSelection(nowMs);
        } else {
            quickdraw.update(nowMs);
            quickdraw.handleActionButton(nowMs, buttonAWasPressed,
                                         buttonAWasClicked);
        }
        break;
    case AppMode::LeavingMimo:
    case AppMode::ReturningToMimo:
        break;
    }

    // The menu owns the display exclusively while the face is hidden.
    if (appMode != AppMode::GameSelection)
        mimoFace.update(nowMs);

    if (appMode == AppMode::LeavingMimo && mimoFace.isDismissed()) {
        // Swap screens only after the last face frame has cleared its pixels.
        appMode = AppMode::GameSelection;
        gameMenu.draw();
    } else if (appMode == AppMode::ReturningToMimo &&
               deadlineReached(nowMs,
                               appModeStartedMs + kReturnToMimoDurationMs)) {
        appMode = AppMode::Mimo;
    } else if (appMode == AppMode::Quickdraw) {
        // Quickdraw's HUD stays in the outer ring, beyond Mimo's eye redraws.
        quickdraw.renderIfDue(nowMs);
    }

    // A short yield preserves responsive buttons without slowing face frames.
    delay(1);
}
