#include <M5Unified.h>

void draw(LovyanGFX* gfx) {
    int x = rand() % gfx->width();
    int y = rand() % gfx->height();
    int r = (gfx->width() >> 4) + 2;
    uint16_t c = rand();
    gfx->fillRect(x - r, y - r, r * 2, r * 2, c);
}

void setup() {
    auto cfg = M5.config();
    M5.begin(cfg);
    int textSize = M5.Display.height() / 60;
    if (textSize == 0) {
        textSize = 1;
    }
    M5.Display.setTextSize(textSize);
}

void loop() {
    int x = rand() % M5.Display.width();
    int y = rand() % M5.Display.height();
    int r = (M5.Display.width() >> 4) + 2;
    uint16_t c = rand();
    M5.Display.fillCircle(x, y, r, c);
    draw(&M5.Display);
}