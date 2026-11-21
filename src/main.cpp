#include <Arduino.h>
#include <M5Unified.h>

void setup() {
    auto config = M5.config();
    config.serial_baudrate = 115200;
    M5.begin(config);
    Serial.begin(115200);
    Serial.println("StopWatch starter is running");
    M5.Display.fillScreen(TFT_RED);
}

void loop() {
    M5.update();
    delay(1);
}