#include <Arduino.h>
#include <M5Unified.h>
#include <mimo.h>

// Keep one face instance so its pose can be reused by the application.
MimoFace mimoFace;

// Arduino calls setup once to initialize the board and draw the initial face.
void setup() {
    // Initialize the display before asking MimoFace to render on it.
    auto config = M5.config();
    config.serial_baudrate = 115200;
    M5.begin(config);
    Serial.begin(115200);
    Serial.println("Mimo started");
    mimoFace.begin();
}

// Arduino calls loop continuously to update the board and face animation.
void loop() {
    M5.update();
    mimoFace.update(millis());
    delay(1);
}
