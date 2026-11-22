#include <Arduino.h>
#include <M5Unified.h>
#include <mimo.h>

// Keep one face instance so its pose can be reused by the application
MimoFace mimoFace;

// Arduino calls setup once to initialize the board and draw the initial face
void setup() {
    // Initialize the display before asking MimoFace to render on it
    auto config = M5.config();
    config.serial_baudrate = 115200;
    M5.begin(config);
    Serial.begin(115200);
    Serial.println("Mimo started");
    mimoFace.begin();
}

// Arduino calls loop continuously to update the board and face animation
void loop() {
    M5.update();
    const uint32_t nowMs = millis();
    // Ignore line endings and route H/I/S/L/T commands to face expressions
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
        } else if (command == 'l' || command == 'L') {
            mimoFace.showListening(nowMs);
        } else if (command == 't' || command == 'T') {
            mimoFace.showThinking(nowMs);
        }
    }
    mimoFace.update(nowMs);
    delay(1);
}
