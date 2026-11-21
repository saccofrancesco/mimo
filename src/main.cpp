#include <Arduino.h>
#include <M5Unified.h>
#include <mimo.h>

MimoFace mimoFace;

void setup() {
    // Configure and initialize the M5Stack before drawing the face
    auto config = M5.config();
    config.serial_baudrate = 115200;
    M5.begin(config);
    Serial.begin(115200);
    Serial.println("Mimo started");
    mimoFace.begin();
}

void loop() {
    // Refresh M5Stack state on each pass, then yield briefly before the next update
    M5.update();
    delay(1);
}
