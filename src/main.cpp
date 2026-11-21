#include <Arduino.h>
#include <M5Unified.h>

void setup() {
    auto config = M5.config();
    config.serial_baudrate = 115200;
    M5.begin(config);
    M5.Display.fillScreen(TFT_BLACK);

    // Scale the eye dimensions and spacing with the display resolution
    const int cx = M5.Display.width() / 2;
    const int cy = M5.Display.height() / 2;
    const int eyeWidth = M5.Display.width() * 0.155f;
    const int eyeHeight = M5.Display.height() * 0.36f;
    const int eyeOffset = M5.Display.width() * 0.225f;
    const int radius = eyeWidth / 2;

    // Mirror each rounded eye around the horizontal center of the screen
    M5.Display.fillRoundRect(
        cx - eyeOffset - eyeWidth / 2,
        cy - eyeHeight / 2,
        eyeWidth, eyeHeight, radius, TFT_WHITE);
    M5.Display.fillRoundRect(
        cx + eyeOffset - eyeWidth / 2,
        cy - eyeHeight / 2,
        eyeWidth, eyeHeight, radius, TFT_WHITE);
}

void loop() {
    // Refresh M5Stack state on each pass, then yield briefly before the next update
    M5.update();
    delay(1);
}
