#include <M5Unified.h>

void setup() {
    M5.begin();
    M5.Display.fillScreen(TFT_BLACK);
    M5.Display.setTextColor(TFT_WHITE);
    M5.Display.setTextSize(2);
    M5.Display.setCursor(135, 230);
    M5.Display.println("Hello, StopWatch!");
}

void loop() {
    M5.update();
}