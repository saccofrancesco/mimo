// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <stdint.h>

class DeviceServices;
class MimoFace;

// Owns the duel rules, score, Mimo reactions, and the circular HUD.
class QuickdrawGame {
  public:
    QuickdrawGame(MimoFace &face, DeviceServices &device)
        : face_(face), device_(device) {}

    void start(uint32_t nowMs);
    void update(uint32_t nowMs);
    // A press reacts to a cue; a completed click starts a rematch.
    void handleActionButton(uint32_t nowMs, bool wasPressed, bool wasClicked);
    // Draw the HUD after MimoFace updates; it occupies the outer screen ring.
    void renderIfDue(uint32_t nowMs);

  private:
    enum class Phase : uint8_t { Waiting, Draw, RoundResult, MatchOver };

    uint32_t nextRandom();
    void beginRound(uint32_t nowMs);
    void finishRound(bool playerWon, bool falseStart, uint32_t nowMs);
    void drawOverlay(uint32_t nowMs);

    MimoFace &face_;
    DeviceServices &device_;
    Phase phase_ = Phase::Waiting;
    uint32_t cueDeadlineMs_ = 0;
    uint32_t feintDeadlineMs_ = 0;
    uint32_t cueStartedMs_ = 0;
    uint32_t resultEndsAtMs_ = 0;
    uint32_t randomState_ = 1;
    uint32_t lastUiFrameMs_ = 0;
    uint16_t mimoReactionMs_ = 0;
    uint16_t playerReactionMs_ = 0;
    uint8_t playerScore_ = 0;
    uint8_t mimoScore_ = 0;
    uint8_t roundNumber_ = 0;
    bool falseStart_ = false;
    bool feintWillHappen_ = false;
    bool feintPlayed_ = false;
    bool playerWonRound_ = false;
    bool playerWonMatch_ = false;
};
