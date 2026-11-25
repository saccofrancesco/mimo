// SPDX-License-Identifier: AGPL-3.0-or-later

#include "gameMenu.h"

#include <M5Unified.h>

#include <cstdio>

namespace {
// Adding a game here supplies its menu text; main.cpp routes its GameId.
constexpr uint16_t kSelectedColor = 0x07FF;
constexpr uint16_t kMutedColor = 0x3186;

struct GameOption {
    GameId id;
    const char *title;
    const char *subtitle;
};
constexpr GameOption kGames[] = {
    {GameId::Quickdraw, "QUICKDRAW", "YOU VS MIMO"},
};
constexpr size_t kGameCount = sizeof(kGames) / sizeof(kGames[0]);
} // namespace

GameId GameMenu::selectedGame() const { return kGames[selectedIndex_].id; }

void GameMenu::draw() const {
    const GameOption &selected = kGames[selectedIndex_];
    // A centered target uses the round display without placing text near edges.
    M5.Display.startWrite();
    M5.Display.fillScreen(TFT_BLACK);

    const int centerX = M5.Display.width() / 2;
    const int centerY = M5.Display.height() / 2;
    const int iconY = centerY - 48;
    M5.Display.drawCircle(centerX, centerY, 224, kMutedColor);
    M5.Display.drawCircle(centerX, iconY, 76, kSelectedColor);
    M5.Display.drawCircle(centerX, iconY, 48, kMutedColor);
    M5.Display.drawCircle(centerX, iconY, 20, kSelectedColor);
    M5.Display.drawCircle(centerX, iconY, 6, TFT_WHITE);
    M5.Display.drawLine(centerX - 92, iconY, centerX - 62, iconY,
                        kSelectedColor);
    M5.Display.drawLine(centerX + 62, iconY, centerX + 92, iconY,
                        kSelectedColor);
    M5.Display.drawLine(centerX, iconY - 92, centerX, iconY - 62,
                        kSelectedColor);
    M5.Display.drawLine(centerX, iconY + 62, centerX, iconY + 92,
                        kSelectedColor);

    M5.Display.setTextDatum(middle_center);
    M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
    M5.Display.setFont(&fonts::Font4);
    M5.Display.drawString(selected.title, centerX, centerY + 58);
    M5.Display.setFont(&fonts::Font2);
    M5.Display.setTextColor(kSelectedColor, TFT_BLACK);
    M5.Display.drawString(selected.subtitle, centerX, centerY + 91);
    // The page indicator derives from the catalog, even with one entry.
    char positionText[16];
    snprintf(positionText, sizeof(positionText), "%u / %u",
             static_cast<unsigned>(selectedIndex_ + 1),
             static_cast<unsigned>(kGameCount));
    M5.Display.setTextColor(kMutedColor, TFT_BLACK);
    M5.Display.drawString(positionText, centerX, centerY + 126);
    M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
    M5.Display.drawString("A  PLAY", centerX, centerY + 166);
    M5.Display.setTextColor(kMutedColor, TFT_BLACK);
    M5.Display.drawString("B  BACK", centerX, centerY + 197);
    M5.Display.endWrite();
}

