#include <mimo.h>
#include <M5Unified.h>

void MimoFace::begin() {
    // Derive the face geometry from the current display size so it scales across devices
    const int screenWidth = M5.Display.width();
    const int screenHeight = M5.Display.height();
    const int centerX = screenWidth / 2;
    const int centerY = screenHeight / 2;
    const int eyeWidth = static_cast<int>(screenWidth * 0.155f);
    const int eyeHeight = static_cast<int>(screenHeight * 0.36f);
    const int eyeOffset = static_cast<int>(screenWidth * 0.225f);
    const int radius = eyeWidth / 2;

    // Clear the display, then place equal rounded eyes symmetrically around its center
    M5.Display.fillScreen(TFT_BLACK);
    M5.Display.fillRoundRect(
        centerX - eyeOffset - eyeWidth / 2,
        centerY - eyeHeight / 2,
        eyeWidth, eyeHeight, radius, TFT_WHITE);
    M5.Display.fillRoundRect(
        centerX + eyeOffset - eyeWidth / 2,
        centerY - eyeHeight / 2,
        eyeWidth, eyeHeight, radius, TFT_WHITE);
}
