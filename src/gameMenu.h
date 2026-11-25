// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <stdint.h>

enum class GameId : uint8_t { Quickdraw };

// Owns the selected catalog entry and the full-screen selection drawing.
class GameMenu {
  public:
    GameId selectedGame() const;
    void draw() const;

  private:
    uint8_t selectedIndex_ = 0;
};
