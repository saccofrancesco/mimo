// SPDX-License-Identifier: AGPL-3.0-or-later

#include "quickdrawGame.h"

#include "deviceServices.h"
#include "mimo.h"

#include <M5Unified.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {
// Round timing is in milliseconds; the HUD redraws at 20 fps independently
// of MimoFace's animation rate.
constexpr uint32_t kHudFrameIntervalMs = 50;
constexpr uint32_t kRoundResultDurationMs = 1000;
constexpr uint32_t kReactionWindowMs = 1300;
constexpr uint8_t kWinsNeeded = 3;
constexpr uint8_t kRingDotCount = 24;
constexpr uint16_t kMutedColor = 0x3186;
constexpr uint16_t kWaitingColor = 0xFFE0;
constexpr uint16_t kDrawColor = 0x07E0;
constexpr uint16_t kLossColor = 0xF800;

bool deadlineReached(uint32_t now, uint32_t deadline) {
    return deadline != 0 && static_cast<int32_t>(now - deadline) >= 0;
}
} // namespace

uint32_t QuickdrawGame::nextRandom() {
    // Xorshift generates cue times without allocating or reseeding each round.
    randomState_ ^= randomState_ << 13;
    randomState_ ^= randomState_ >> 17;
    randomState_ ^= randomState_ << 5;
    return randomState_;
}

void QuickdrawGame::beginRound(uint32_t nowMs) {
    // The green cue comes after an unpredictable delay. From round two onward,
    // Mimo may change expression earlier as a feint, without a green cue.
    ++roundNumber_;
    phase_ = Phase::Waiting;
    falseStart_ = false;
    playerWonRound_ = false;
    playerReactionMs_ = 0;
    cueStartedMs_ = 0;
    const uint32_t cueDelayMs = 2200 + nextRandom() % 2200;
    cueDeadlineMs_ = nowMs + cueDelayMs;
    feintWillHappen_ = roundNumber_ > 1 && (nextRandom() % 2 == 0);
    feintPlayed_ = false;
    feintDeadlineMs_ = nowMs + 600 + nextRandom() % 1100;
    // Mimo becomes slightly quicker as the match progresses.
    const uint16_t difficultyRamp =
        std::min<uint16_t>(60, (roundNumber_ - 1) * 15);
    mimoReactionMs_ =
        static_cast<uint16_t>(350 - difficultyRamp + nextRandom() % 140);
    face_.show(ExpressionId::Listening, nowMs, false, 170);
}

void QuickdrawGame::start(uint32_t nowMs) {
    // Button timing contributes entropy, so repeated matches need not use the
    // same cue and feint sequence after each boot.
    playerScore_ = 0;
    mimoScore_ = 0;
    roundNumber_ = 0;
    playerWonMatch_ = false;
    randomState_ = micros() ^ nowMs ^ 0xA5C31E27u;
    if (randomState_ == 0)
        randomState_ = 1;
    beginRound(nowMs);
    lastUiFrameMs_ = 0;
}

void QuickdrawGame::finishRound(bool playerWon, bool falseStart,
                                uint32_t nowMs) {
    // A false start or missed reaction awards the point to Mimo. The face and
    // haptic response show the outcome before the next round starts.
    phase_ = Phase::RoundResult;
    falseStart_ = falseStart;
    playerWonRound_ = playerWon;
    resultEndsAtMs_ = nowMs + kRoundResultDurationMs;

    if (playerWon) {
        ++playerScore_;
        face_.show(ExpressionId::Surprised, nowMs, false, 100);
        device_.vibrate(185, 65);
    } else {
        ++mimoScore_;
        face_.show(falseStart ? ExpressionId::Angry : ExpressionId::Happy,
                   nowMs, false, 100);
        device_.vibrate(falseStart ? 145 : 120, falseStart ? 80 : 55);
    }
}

void QuickdrawGame::update(uint32_t nowMs) {
    // Advance exactly one state per loop: waiting, cue, result, then next round
    // or match end. The cue timestamp starts when it is actually shown.
    if (phase_ == Phase::Waiting) {
        if (deadlineReached(nowMs, cueDeadlineMs_)) {
            phase_ = Phase::Draw;
            cueStartedMs_ = nowMs;
            face_.show(ExpressionId::Surprised, nowMs, false, 75);
            device_.vibrate(150, 35);
        } else if (feintWillHappen_ && !feintPlayed_ &&
                   deadlineReached(nowMs, feintDeadlineMs_)) {
            feintPlayed_ = true;
            face_.show(ExpressionId::Confused, nowMs, false, 100);
        }
    } else if (phase_ == Phase::Draw &&
               nowMs - cueStartedMs_ >= kReactionWindowMs) {
        finishRound(false, false, nowMs);
    } else if (phase_ == Phase::RoundResult &&
               deadlineReached(nowMs, resultEndsAtMs_)) {
        if (playerScore_ >= kWinsNeeded ||
            mimoScore_ >= kWinsNeeded) {
            phase_ = Phase::MatchOver;
            playerWonMatch_ = playerScore_ >= kWinsNeeded;
            face_.show(playerWonMatch_ ? ExpressionId::Sad
                                       : ExpressionId::Excited,
                       nowMs, false, 180);
        } else {
            beginRound(nowMs);
        }
    }
}

void QuickdrawGame::handleActionButton(uint32_t nowMs, bool wasPressed,
                                       bool wasClicked) {
    if (phase_ == Phase::MatchOver) {
        if (wasClicked) {
            face_.invalidate();
            start(nowMs);
        }
        return;
    }

    // Press-down gives an accurate reaction time without release latency.
    if (!wasPressed)
        return;

    if (phase_ == Phase::Waiting) {
        finishRound(false, true, nowMs);
    } else if (phase_ == Phase::Draw) {
        playerReactionMs_ = static_cast<uint16_t>(nowMs - cueStartedMs_);
        finishRound(playerReactionMs_ <= mimoReactionMs_, false, nowMs);
    }
}

void QuickdrawGame::drawOverlay(uint32_t nowMs) {
    // Text sits above and below Mimo; the ring stays outside the eye redraws.
    const int centerX = M5.Display.width() / 2;
    const int centerY = M5.Display.height() / 2;
    uint16_t statusColor = kWaitingColor;
    const char *statusText = "WAIT FOR IT";
    const char *instructionText = "ONLY GREEN IS GO";
    char reactionTimeText[24];

    if (phase_ == Phase::Draw) {
        statusColor = kDrawColor;
        statusText = "DRAW!";
        instructionText = "PRESS A NOW";
    } else if (phase_ == Phase::RoundResult) {
        statusColor = playerWonRound_ ? kDrawColor : kLossColor;
        statusText = falseStart_
                       ? "FALSE START"
                       : playerWonRound_ ? "YOU GOT ME!" : "I GOT YOU!";
        if (falseStart_) {
            instructionText = "WAIT FOR THE FLASH";
        } else if (playerWonRound_) {
            snprintf(reactionTimeText, sizeof(reactionTimeText), "%u MS",
                     static_cast<unsigned>(playerReactionMs_));
            instructionText = reactionTimeText;
        } else {
            instructionText = "MIMO WAS QUICKER";
        }
    } else if (phase_ == Phase::MatchOver) {
        statusColor = playerWonMatch_ ? kDrawColor : kLossColor;
        statusText = playerWonMatch_ ? "YOU BEAT MIMO" : "MIMO WINS";
        instructionText = "A AGAIN   B MENU";
    }

    M5.Display.startWrite();
    // Clear only the changing labels, preserving Mimo's center pixels.
    M5.Display.fillRect(centerX - 166, centerY - 212, 332, 84, TFT_BLACK);
    M5.Display.fillRect(centerX - 166, centerY + 149, 332, 48, TFT_BLACK);
    M5.Display.drawCircle(centerX, centerY, 202, kMutedColor);

    // A single yellow dot moves while waiting; all dots turn green on DRAW.
    const uint8_t activeRingDot =
        static_cast<uint8_t>((nowMs / 110) % kRingDotCount);
    for (uint8_t index = 0; index < kRingDotCount; ++index) {
        const float angle = -1.57079632679f +
                            6.28318530718f * index / kRingDotCount;
        const int x = centerX + lroundf(cosf(angle) * 211.0f);
        const int y = centerY + lroundf(sinf(angle) * 211.0f);
        uint16_t ringDotColor = kMutedColor;
        if (phase_ == Phase::Waiting) {
            if (index == activeRingDot)
                ringDotColor = kWaitingColor;
        } else {
            ringDotColor = statusColor;
        }
        M5.Display.fillCircle(x, y, 3, ringDotColor);
    }

    M5.Display.setTextDatum(middle_center);
    M5.Display.setFont(&fonts::Font2);
    M5.Display.setTextColor(statusColor, TFT_BLACK);
    M5.Display.drawString(statusText, centerX, centerY - 178);
    M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
    M5.Display.drawString(instructionText, centerX, centerY - 148);

    char scoreText[24];
    snprintf(scoreText, sizeof(scoreText), "YOU %u : %u MIMO",
             static_cast<unsigned>(playerScore_),
             static_cast<unsigned>(mimoScore_));
    M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
    M5.Display.drawString(scoreText, centerX, centerY + 171);
    M5.Display.endWrite();
}

void QuickdrawGame::renderIfDue(uint32_t nowMs) {
    // Rendering is throttled; update() still checks buttons and deadlines on
    // every pass through loop().
    if (lastUiFrameMs_ != 0 &&
        nowMs - lastUiFrameMs_ < kHudFrameIntervalMs)
        return;
    lastUiFrameMs_ = nowMs;
    drawOverlay(nowMs);
}
