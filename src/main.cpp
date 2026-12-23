// SPDX-License-Identifier: MIT

#include <Arduino.h>
#include <M5Unified.h>

#include "deviceServices.h"
#include "mimo.h"
#include "mimoInteractions.h"

namespace {
MimoFace mimoFace;
DeviceServices device;
MimoInteractions interactions(mimoFace, device);
} // namespace

void setup() {
    // M5Unified must be ready before configuring its display, touch, and I2C.
    auto config = M5.config();
    config.serial_baudrate = 115200;
    M5.begin(config);
    // Eye buffers contain native RGB565 words. pushImage() defaults to
    // interpreting 16-bit source data as byte-swapped RGB565, which turns
    // the local palette's yellow and violet into red/orange on the panel.
    M5.Display.setSwapBytes(true);

    // Mimo hangs with the USB connector and lanyard hole at the top.
    // M5GFX applies this rotation to touch coordinates as well as drawing.
    M5.Display.setRotation(2);
    M5.Touch.setHoldThresh(650);
    M5.Touch.setFlickThresh(10);
    device.begin();

    if (!mimoFace.begin()) {
        M5.Display.fillScreen(TFT_BLACK);
        M5.Display.setTextColor(TFT_RED, TFT_BLACK);
        M5.Display.setTextDatum(middle_center);
        M5.Display.drawString("Display unavailable", M5.Display.width() / 2,
                              M5.Display.height() / 2);
    }
}

void loop() {
    M5.update();
    const uint32_t nowMs = millis();
    device.update(nowMs);
    interactions.update(nowMs);
    mimoFace.update(nowMs);

    // Let other FreeRTOS tasks run without adding a full tick to each frame.
    delay(0);
}
