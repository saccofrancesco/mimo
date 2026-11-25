// SPDX-License-Identifier: AGPL-3.0-or-later

#include <Arduino.h>
#include <M5IOE1.h>
#include <M5Unified.h>
#include <M5PM1.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include <mimo.h>

namespace {

constexpr uint8_t kIoeAddress = 0x4F;
constexpr uint8_t kVibrationPwmRegister = 0x1B;
constexpr uint32_t kIoeBusFrequency = M5IOE1_I2C_FREQ_100K;
constexpr uint32_t kImuInteractionIntervalMs = 20;
constexpr uint32_t kPowerStatusPollIntervalMs = 250;
constexpr uint32_t kChargingLevelRefreshIntervalMs = 15000;
constexpr uint32_t kBrightnessIdleTimeoutMs = 60000;
constexpr uint32_t kBrightnessFadeDurationMs = 3000;
constexpr uint32_t kShakeReleaseDelayMs = 650;
constexpr uint32_t kShakeSequenceTimeoutMs = 1500;
constexpr uint32_t kShakeMaximumSwingGapMs = 480;
constexpr uint32_t kShakeMinimumSwingGapMs = 90;
constexpr float kStrongShakeAxisDelta = 0.32f;
constexpr float kStrongShakeJerk = 0.50f;
constexpr uint8_t kRequiredShakeSwings = 4;
constexpr uint8_t kPowerStateDebounceSamples = 3;
constexpr uint8_t kMaximumDisplayBrightness = 255;
constexpr uint8_t kIdleDisplayBrightness = 112;
constexpr uint16_t kImuCalibrationSamples = 30;
constexpr int16_t kExternalPowerMinimumMv = 4000;
constexpr int16_t kGestureDirectionLockPx = 12;
constexpr int16_t kGestureCommitPx = 52;
constexpr uint16_t kSwipeTransitionMs = 160;
constexpr uint16_t kGameSelectionReturnMs = 280;
constexpr uint32_t kQuickdrawUiFrameMs = 50;
constexpr uint32_t kQuickdrawResultDurationMs = 1000;
constexpr uint32_t kQuickdrawReactionWindowMs = 1300;
constexpr uint8_t kQuickdrawWinsNeeded = 3;
constexpr uint8_t kQuickdrawRingDotCount = 24;
constexpr uint16_t kUiAccent = 0x07FF;
constexpr uint16_t kUiDim = 0x3186;
constexpr uint16_t kUiWait = 0xFFE0;
constexpr uint16_t kUiGo = 0x07E0;
constexpr uint16_t kUiLose = 0xF800;

enum class GestureAxis : uint8_t { None, Horizontal, Vertical };
enum class AppMode : uint8_t {
    Mimo,
    LeavingMimo,
    GameSelection,
    ReturningToMimo,
    Quickdraw,
};
enum class QuickdrawPhase : uint8_t { Waiting, Draw, RoundResult, MatchOver };

M5IOE1 ioe;
M5PM1 powerManager;
MimoFace mimoFace;
bool vibrationReady = false;
uint32_t vibrationStopsAtMs = 0;
uint32_t lastImuInteractionMs = 0;
uint32_t lastPowerStatusPollMs = 0;
uint32_t lastChargingLevelRefreshMs = 0;
uint32_t lastDisplayActivityMs = 0;
uint32_t lastBrightnessUpdateMs = 0;
uint32_t shakeQuietStartedMs = 0;
uint16_t imuCalibrationCount = 0;
float filteredAccelX = 0.0f;
float filteredAccelY = 0.0f;
float neutralAccelX = 0.0f;
float neutralAccelY = 0.0f;
float previousAccelX = 0.0f;
float previousAccelY = 0.0f;
float previousAccelZ = 0.0f;
float shakeEnergy = 0.0f;
bool shakeReactionActive = false;
bool powerStateInitialized = false;
bool externalPowerConnected = false;
bool externalPowerCandidate = false;
uint8_t powerCandidateSamples = 0;
uint8_t shakeSwingCount = 0;
int8_t previousShakeDirection = 0;
uint32_t shakeSequenceStartedMs = 0;
uint32_t lastStrongShakeMs = 0;
String serialCommand;
GestureAxis gestureAxis = GestureAxis::None;
bool gestureCommitted = false;
float currentDisplayBrightness = kMaximumDisplayBrightness;
uint8_t appliedDisplayBrightness = kMaximumDisplayBrightness;
AppMode appMode = AppMode::Mimo;
QuickdrawPhase quickdrawPhase = QuickdrawPhase::Waiting;
uint32_t appModeStartedMs = 0;
uint32_t quickdrawCueDeadlineMs = 0;
uint32_t quickdrawFeintDeadlineMs = 0;
uint32_t quickdrawCueStartedMs = 0;
uint32_t quickdrawResultEndsAtMs = 0;
uint32_t quickdrawRandomState = 1;
uint32_t lastQuickdrawUiFrameMs = 0;
uint16_t quickdrawMimoReactionMs = 0;
uint16_t quickdrawPlayerReactionMs = 0;
uint8_t quickdrawPlayerScore = 0;
uint8_t quickdrawMimoScore = 0;
uint8_t quickdrawRoundNumber = 0;
bool quickdrawFalseStart = false;
bool quickdrawFeintWillHappen = false;
bool quickdrawFeintPlayed = false;
bool quickdrawPlayerWonRound = false;
bool quickdrawPlayerWonMatch = false;

bool reached(uint32_t now, uint32_t deadline) {
    return deadline != 0 && static_cast<int32_t>(now - deadline) >= 0;
}

void resetShakeSequence() {
    shakeSwingCount = 0;
    previousShakeDirection = 0;
    shakeSequenceStartedMs = 0;
    lastStrongShakeMs = 0;
}

void stopVibration() {
    if (!vibrationReady)
        return;
    const uint8_t pwmData[2] = {0, 0x80};
    M5.In_I2C.writeRegister(kIoeAddress, kVibrationPwmRegister, pwmData,
                            sizeof(pwmData), kIoeBusFrequency);
    vibrationStopsAtMs = 0;
}

void setupPowerButton() {
    M5PM1::setLogLevel(M5PM1_LOG_LEVEL_NONE);
    const m5pm1_err_t initError = powerManager.begin(
        &M5.In_I2C, M5PM1_DEFAULT_ADDR, M5PM1_I2C_FREQ_100K);
    if (initError != M5PM1_OK)
        return;

    // Keep the hardware power-on, double-click-off, and download actions, but
    // prevent a short press from resetting the running ESP32.
    const m5pm1_err_t buttonConfigError =
        powerManager.setSingleResetDisable(true);
    if (buttonConfigError != M5PM1_OK)
        return;
}

void updateDisplayBrightness(uint32_t nowMs) {
    const bool touchActive =
        M5.Touch.isEnabled() && M5.Touch.getDetail(0).isPressed();
    if (M5.BtnA.isPressed() || M5.BtnB.isPressed() || touchActive)
        lastDisplayActivityMs = nowMs;

    const uint8_t targetBrightness =
        nowMs - lastDisplayActivityMs >= kBrightnessIdleTimeoutMs
            ? kIdleDisplayBrightness
            : kMaximumDisplayBrightness;
    const uint32_t elapsedMs = nowMs - lastBrightnessUpdateMs;
    lastBrightnessUpdateMs = nowMs;
    if (elapsedMs == 0 || currentDisplayBrightness == targetBrightness)
        return;

    const float brightnessChange =
        static_cast<float>(kMaximumDisplayBrightness - kIdleDisplayBrightness) *
        static_cast<float>(elapsedMs) / kBrightnessFadeDurationMs;
    if (currentDisplayBrightness < targetBrightness) {
        currentDisplayBrightness =
            std::min(static_cast<float>(targetBrightness),
                     currentDisplayBrightness + brightnessChange);
    } else {
        currentDisplayBrightness =
            std::max(static_cast<float>(targetBrightness),
                     currentDisplayBrightness - brightnessChange);
    }

    const uint8_t brightness =
        static_cast<uint8_t>(currentDisplayBrightness);
    if (brightness != appliedDisplayBrightness) {
        M5.Display.setBrightness(brightness);
        appliedDisplayBrightness = brightness;
    }
}

void startVibration(uint8_t strength = 160, uint16_t durationMs = 45) {
    if (!vibrationReady)
        return;
    const uint16_t duty12 = static_cast<uint16_t>(strength) * 0x0FFF / 0xFF;
    const uint8_t pwmData[2] = {
        static_cast<uint8_t>(duty12 & 0xFF),
        static_cast<uint8_t>(0x80 | ((duty12 >> 8) & 0x0F)),
    };
    if (!M5.In_I2C.writeRegister(kIoeAddress, kVibrationPwmRegister, pwmData,
                                 sizeof(pwmData), kIoeBusFrequency)) {
        return;
    }
    vibrationStopsAtMs = millis() + durationMs;
}

void updateVibration(uint32_t nowMs) {
    if (reached(nowMs, vibrationStopsAtMs))
        stopVibration();
}

void setupVibration() {
    const m5ioe1_err_t error =
        ioe.begin(&M5.In_I2C, kIoeAddress, M5IOE1_I2C_FREQ_100K);
    vibrationReady = error == M5IOE1_OK;
    if (vibrationReady) {
        ioe.setPwmFrequency(200);
        // Configure the PWM pin once through the verified driver. Runtime
        // haptics then need only one two-byte register write instead of a
        // write/readback/ GPIO-mode sequence that can stall an animation frame.
        vibrationReady =
            ioe.setPwmDuty12bit(M5IOE1_PWM_CH1, 0, false, true) == M5IOE1_OK;
    }
}

void handleChargingState(uint32_t nowMs) {
    if (nowMs - lastPowerStatusPollMs < kPowerStatusPollIntervalMs)
        return;
    lastPowerStatusPollMs = nowMs;

    const int16_t vbusMillivolts = M5.Power.getVBUSVoltage();
    if (vbusMillivolts < 0)
        return;
    const bool connected = vbusMillivolts >= kExternalPowerMinimumMv;
    if (powerCandidateSamples == 0 || connected != externalPowerCandidate) {
        externalPowerCandidate = connected;
        powerCandidateSamples = 1;
        return;
    }
    if (powerCandidateSamples < kPowerStateDebounceSamples)
        ++powerCandidateSamples;
    if (powerCandidateSamples < kPowerStateDebounceSamples)
        return;

    if (!powerStateInitialized) {
        powerStateInitialized = true;
        externalPowerConnected = connected;
        lastChargingLevelRefreshMs = nowMs;
        if (externalPowerConnected) {
            const int32_t level = M5.Power.getBatteryLevel();
            mimoFace.setCharging(true, level, nowMs);
        }
        return;
    }

    if (connected != externalPowerConnected) {
        externalPowerConnected = connected;
        const int32_t level = M5.Power.getBatteryLevel();
        mimoFace.setCharging(externalPowerConnected, level, nowMs);
        lastChargingLevelRefreshMs = nowMs;
        return;
    }

    if (externalPowerConnected &&
        nowMs - lastChargingLevelRefreshMs >=
            kChargingLevelRefreshIntervalMs) {
        lastChargingLevelRefreshMs = nowMs;
        mimoFace.setCharging(true, M5.Power.getBatteryLevel(), nowMs);
    }
}

void trigger(ExpressionId expression, uint32_t nowMs,
             uint16_t firstTransitionMs = 0) {
    mimoFace.show(expression, nowMs, true, firstTransitionMs);
    startVibration();
}

uint32_t nextQuickdrawRandom() {
    quickdrawRandomState ^= quickdrawRandomState << 13;
    quickdrawRandomState ^= quickdrawRandomState >> 17;
    quickdrawRandomState ^= quickdrawRandomState << 5;
    return quickdrawRandomState;
}

void drawGameSelection() {
    M5.Display.startWrite();
    M5.Display.fillScreen(TFT_BLACK);

    const int centerX = M5.Display.width() / 2;
    const int centerY = M5.Display.height() / 2;
    const int iconY = centerY - 48;
    M5.Display.drawCircle(centerX, centerY, 224, kUiDim);
    M5.Display.drawCircle(centerX, iconY, 76, kUiAccent);
    M5.Display.drawCircle(centerX, iconY, 48, kUiDim);
    M5.Display.drawCircle(centerX, iconY, 20, kUiAccent);
    M5.Display.drawCircle(centerX, iconY, 6, TFT_WHITE);
    M5.Display.drawLine(centerX - 92, iconY, centerX - 62, iconY, kUiAccent);
    M5.Display.drawLine(centerX + 62, iconY, centerX + 92, iconY, kUiAccent);
    M5.Display.drawLine(centerX, iconY - 92, centerX, iconY - 62, kUiAccent);
    M5.Display.drawLine(centerX, iconY + 62, centerX, iconY + 92, kUiAccent);

    M5.Display.setTextDatum(middle_center);
    M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
    M5.Display.setFont(&fonts::Font4);
    M5.Display.drawString("QUICKDRAW", centerX, centerY + 58);
    M5.Display.setFont(&fonts::Font2);
    M5.Display.setTextColor(kUiAccent, TFT_BLACK);
    M5.Display.drawString("YOU VS MIMO", centerX, centerY + 91);
    M5.Display.setTextColor(kUiDim, TFT_BLACK);
    M5.Display.drawString("1 GAME", centerX, centerY + 126);
    M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
    M5.Display.drawString("A  PLAY", centerX, centerY + 166);
    M5.Display.setTextColor(kUiDim, TFT_BLACK);
    M5.Display.drawString("B  BACK", centerX, centerY + 197);
    M5.Display.endWrite();
}

void beginQuickdrawRound(uint32_t nowMs) {
    ++quickdrawRoundNumber;
    quickdrawPhase = QuickdrawPhase::Waiting;
    quickdrawFalseStart = false;
    quickdrawPlayerWonRound = false;
    quickdrawPlayerReactionMs = 0;
    quickdrawCueStartedMs = 0;
    const uint32_t cueDelayMs = 2200 + nextQuickdrawRandom() % 2200;
    quickdrawCueDeadlineMs = nowMs + cueDelayMs;
    quickdrawFeintWillHappen = quickdrawRoundNumber > 1 &&
                               (nextQuickdrawRandom() % 2 == 0);
    quickdrawFeintPlayed = false;
    quickdrawFeintDeadlineMs = nowMs + 600 + nextQuickdrawRandom() % 1100;
    const uint16_t difficultyRamp =
        std::min<uint16_t>(60, (quickdrawRoundNumber - 1) * 15);
    quickdrawMimoReactionMs =
        static_cast<uint16_t>(350 - difficultyRamp + nextQuickdrawRandom() % 140);
    mimoFace.show(ExpressionId::Listening, nowMs, false, 170);
}

void beginQuickdrawMatch(uint32_t nowMs) {
    quickdrawPlayerScore = 0;
    quickdrawMimoScore = 0;
    quickdrawRoundNumber = 0;
    quickdrawPlayerWonMatch = false;
    quickdrawRandomState = micros() ^ nowMs ^ 0xA5C31E27u;
    if (quickdrawRandomState == 0)
        quickdrawRandomState = 1;
    beginQuickdrawRound(nowMs);
    lastQuickdrawUiFrameMs = 0;
}

void finishQuickdrawRound(bool playerWon, bool falseStart, uint32_t nowMs) {
    quickdrawPhase = QuickdrawPhase::RoundResult;
    quickdrawFalseStart = falseStart;
    quickdrawPlayerWonRound = playerWon;
    quickdrawResultEndsAtMs = nowMs + kQuickdrawResultDurationMs;

    if (playerWon) {
        ++quickdrawPlayerScore;
        mimoFace.show(ExpressionId::Surprised, nowMs, false, 100);
        startVibration(185, 65);
    } else {
        ++quickdrawMimoScore;
        mimoFace.show(falseStart ? ExpressionId::Angry : ExpressionId::Happy,
                      nowMs, false, 100);
        startVibration(falseStart ? 145 : 120, falseStart ? 80 : 55);
    }
}

void updateQuickdraw(uint32_t nowMs) {
    if (quickdrawPhase == QuickdrawPhase::Waiting) {
        if (reached(nowMs, quickdrawCueDeadlineMs)) {
            quickdrawPhase = QuickdrawPhase::Draw;
            quickdrawCueStartedMs = nowMs;
            mimoFace.show(ExpressionId::Surprised, nowMs, false, 75);
            startVibration(150, 35);
        } else if (quickdrawFeintWillHappen && !quickdrawFeintPlayed &&
                   reached(nowMs, quickdrawFeintDeadlineMs)) {
            quickdrawFeintPlayed = true;
            mimoFace.show(ExpressionId::Confused, nowMs, false, 100);
        }
    } else if (quickdrawPhase == QuickdrawPhase::Draw &&
               nowMs - quickdrawCueStartedMs >= kQuickdrawReactionWindowMs) {
        finishQuickdrawRound(false, false, nowMs);
    } else if (quickdrawPhase == QuickdrawPhase::RoundResult &&
               reached(nowMs, quickdrawResultEndsAtMs)) {
        if (quickdrawPlayerScore >= kQuickdrawWinsNeeded ||
            quickdrawMimoScore >= kQuickdrawWinsNeeded) {
            quickdrawPhase = QuickdrawPhase::MatchOver;
            quickdrawPlayerWonMatch =
                quickdrawPlayerScore >= kQuickdrawWinsNeeded;
            mimoFace.show(quickdrawPlayerWonMatch ? ExpressionId::Sad
                                                  : ExpressionId::Excited,
                          nowMs, false, 180);
        } else {
            beginQuickdrawRound(nowMs);
        }
    }
}

void handleQuickdrawButton(uint32_t nowMs) {
    if (quickdrawPhase == QuickdrawPhase::MatchOver) {
        if (M5.BtnA.wasClicked()) {
            mimoFace.invalidate();
            beginQuickdrawMatch(nowMs);
        }
        return;
    }

    if (!M5.BtnA.wasPressed())
        return;

    if (quickdrawPhase == QuickdrawPhase::Waiting) {
        finishQuickdrawRound(false, true, nowMs);
    } else if (quickdrawPhase == QuickdrawPhase::Draw) {
        quickdrawPlayerReactionMs =
            static_cast<uint16_t>(nowMs - quickdrawCueStartedMs);
        finishQuickdrawRound(quickdrawPlayerReactionMs <= quickdrawMimoReactionMs,
                             false, nowMs);
    }
}

void drawQuickdrawOverlay(uint32_t nowMs) {
    const int centerX = M5.Display.width() / 2;
    const int centerY = M5.Display.height() / 2;
    uint16_t accent = kUiWait;
    const char *headline = "WAIT FOR IT";
    const char *hint = "ONLY GREEN IS GO";
    char hintBuffer[24];

    if (quickdrawPhase == QuickdrawPhase::Draw) {
        accent = kUiGo;
        headline = "DRAW!";
        hint = "PRESS A NOW";
    } else if (quickdrawPhase == QuickdrawPhase::RoundResult) {
        accent = quickdrawPlayerWonRound ? kUiGo : kUiLose;
        headline = quickdrawFalseStart
                       ? "FALSE START"
                       : quickdrawPlayerWonRound ? "YOU GOT ME!" : "I GOT YOU!";
        if (quickdrawFalseStart) {
            hint = "WAIT FOR THE FLASH";
        } else if (quickdrawPlayerWonRound) {
            snprintf(hintBuffer, sizeof(hintBuffer), "%u MS",
                     static_cast<unsigned>(quickdrawPlayerReactionMs));
            hint = hintBuffer;
        } else {
            hint = "MIMO WAS QUICKER";
        }
    } else if (quickdrawPhase == QuickdrawPhase::MatchOver) {
        accent = quickdrawPlayerWonMatch ? kUiGo : kUiLose;
        headline = quickdrawPlayerWonMatch ? "YOU BEAT MIMO" : "MIMO WINS";
        hint = "A AGAIN   B MENU";
    }

    M5.Display.startWrite();
    M5.Display.fillRect(centerX - 166, centerY - 212, 332, 84, TFT_BLACK);
    M5.Display.fillRect(centerX - 166, centerY + 149, 332, 48, TFT_BLACK);
    M5.Display.drawCircle(centerX, centerY, 202, kUiDim);

    const uint8_t movingDot = static_cast<uint8_t>((nowMs / 110) %
                                                    kQuickdrawRingDotCount);
    for (uint8_t index = 0; index < kQuickdrawRingDotCount; ++index) {
        const float angle =
            -1.57079632679f +
            6.28318530718f * index / kQuickdrawRingDotCount;
        const int x = centerX + lroundf(cosf(angle) * 211.0f);
        const int y = centerY + lroundf(sinf(angle) * 211.0f);
        uint16_t dotColor = kUiDim;
        if (quickdrawPhase == QuickdrawPhase::Waiting) {
            if (index == movingDot)
                dotColor = kUiWait;
        } else {
            dotColor = accent;
        }
        M5.Display.fillCircle(x, y, 3, dotColor);
    }

    M5.Display.setTextDatum(middle_center);
    M5.Display.setFont(&fonts::Font2);
    M5.Display.setTextColor(accent, TFT_BLACK);
    M5.Display.drawString(headline, centerX, centerY - 178);
    M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
    M5.Display.drawString(hint, centerX, centerY - 148);

    char scoreText[24];
    snprintf(scoreText, sizeof(scoreText), "YOU %u : %u MIMO",
             static_cast<unsigned>(quickdrawPlayerScore),
             static_cast<unsigned>(quickdrawMimoScore));
    M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
    M5.Display.drawString(scoreText, centerX, centerY + 171);
    M5.Display.endWrite();
}

void enterGameSelection(uint32_t nowMs) {
    shakeReactionActive = false;
    shakeQuietStartedMs = 0;
    resetShakeSequence();
    gestureAxis = GestureAxis::None;
    gestureCommitted = false;
    appMode = AppMode::LeavingMimo;
    appModeStartedMs = nowMs;
    mimoFace.dismiss(nowMs);
    startVibration(125, 35);
}

void returnToMimo(uint32_t nowMs) {
    appMode = AppMode::ReturningToMimo;
    appModeStartedMs = nowMs;
    mimoFace.invalidate();
    mimoFace.show(ExpressionId::Idle, nowMs, false,
                  kGameSelectionReturnMs);
    startVibration(125, 35);
}

void launchQuickdraw(uint32_t nowMs) {
    appMode = AppMode::Quickdraw;
    appModeStartedMs = nowMs;
    mimoFace.invalidate();
    beginQuickdrawMatch(nowMs);
    startVibration(150, 40);
}

void handleProductTouch(uint32_t nowMs) {
    if (!M5.Touch.isEnabled())
        return;
    const auto touch = M5.Touch.getDetail(0);

    if (touch.wasPressed()) {
        gestureAxis = GestureAxis::None;
        gestureCommitted = false;
    }

    if (touch.wasHold() && gestureAxis == GestureAxis::None &&
        !gestureCommitted) {
        gestureCommitted = true;
        mimoFace.releaseTouch();
        trigger(ExpressionId::Angry, nowMs);
        return;
    }

    if (touch.isPressed()) {
        const bool moving = touch.isFlicking() || touch.isDragging();
        const int deltaX = moving ? touch.distanceX() : 0;
        const int deltaY = moving ? touch.distanceY() : 0;

        if (gestureAxis == GestureAxis::None &&
            std::max(abs(deltaX), abs(deltaY)) >= kGestureDirectionLockPx) {
            gestureAxis = abs(deltaX) >= abs(deltaY) ? GestureAxis::Horizontal
                                                     : GestureAxis::Vertical;
        }

        if (gestureAxis == GestureAxis::Horizontal) {
            mimoFace.releaseTouch();
            const int8_t direction = deltaX > 0 ? -1 : 1;
            mimoFace.setSwipeOffset(deltaX, 0.0f,
                                    gestureCommitted ? 0 : direction);
            if (!gestureCommitted && abs(deltaX) >= kGestureCommitPx) {
                mimoFace.commitSwipe(direction, nowMs, kSwipeTransitionMs);
                gestureCommitted = true;
                startVibration(125, 35);
            }
            return;
        }

        if (gestureAxis == GestureAxis::Vertical) {
            mimoFace.releaseTouch();
            mimoFace.setSwipeOffset(0.0f, deltaY, 0);
            if (!gestureCommitted && abs(deltaY) >= kGestureCommitPx) {
                trigger(deltaY > 0 ? ExpressionId::Sleepy
                                   : ExpressionId::Surprised,
                        nowMs, kSwipeTransitionMs);
                gestureCommitted = true;
            }
            return;
        }

        if (!gestureCommitted)
            mimoFace.setTouchTarget(touch.x, touch.y);
    }

    if (touch.wasReleased()) {
        const bool consumed =
            gestureCommitted || gestureAxis != GestureAxis::None;
        mimoFace.releaseTouch();
        mimoFace.releaseSwipe();
        gestureAxis = GestureAxis::None;
        gestureCommitted = false;
        if (consumed)
            return;
    }

    if (gestureCommitted) {
        return;
    }

    if (touch.wasClicked()) {
        trigger(touch.getClickCount() >= 2 ? ExpressionId::Surprised
                                           : ExpressionId::Happy,
                nowMs);
    }
}

void handleImuInteraction(uint32_t nowMs) {
    if (nowMs - lastImuInteractionMs < kImuInteractionIntervalMs)
        return;
    lastImuInteractionMs = nowMs;
    if (!M5.Imu.update())
        return;

    const auto imu = M5.Imu.getImuData();
    // The official StopWatch demo swaps the BMI270 sensor's raw X/Y values to
    // obtain screen coordinates. Keep all avatar interaction in that same
    // coordinate system: X is screen-left/right and Y is screen-up/down.
    const float screenAccelX = imu.accel.y;
    const float screenAccelY = imu.accel.x;
    const float screenAccelZ = imu.accel.z;
    const float screenGyroX = imu.gyro.y;
    const float screenGyroY = imu.gyro.x;
    constexpr float kFilterAmount = 0.32f;
    if (imuCalibrationCount == 0) {
        filteredAccelX = screenAccelX;
        filteredAccelY = screenAccelY;
        previousAccelX = screenAccelX;
        previousAccelY = screenAccelY;
        previousAccelZ = screenAccelZ;
    } else {
        filteredAccelX += (screenAccelX - filteredAccelX) * kFilterAmount;
        filteredAccelY += (screenAccelY - filteredAccelY) * kFilterAmount;
    }

    if (imuCalibrationCount < kImuCalibrationSamples) {
        neutralAccelX += screenAccelX / kImuCalibrationSamples;
        neutralAccelY += screenAccelY / kImuCalibrationSamples;
        ++imuCalibrationCount;
    } else {
        // Roughly 0.28 g of tilt reaches full gaze travel. Neutral adaptation
        // is deliberately very slow so eyes keep looking in the chosen
        // direction while the user holds the device at an angle. Gyroscope
        // feed-forward makes the eyes lead during rotation; gravity keeps the
        // final direction.
        neutralAccelX += (filteredAccelX - neutralAccelX) * 0.00015f;
        neutralAccelY += (filteredAccelY - neutralAccelY) * 0.00015f;
        mimoFace.setTiltTarget(-(filteredAccelX - neutralAccelX) / 0.28f,
                               -(filteredAccelY - neutralAccelY) / 0.28f,
                               -screenGyroY / 180.0f, screenGyroX / 180.0f);
    }

    const float deltaX = screenAccelX - previousAccelX;
    const float deltaY = screenAccelY - previousAccelY;
    const float deltaZ = screenAccelZ - previousAccelZ;
    const float jerk = fabsf(deltaX) + fabsf(deltaY) + fabsf(deltaZ);
    previousAccelX = screenAccelX;
    previousAccelY = screenAccelY;
    previousAccelZ = screenAccelZ;
    shakeEnergy = shakeEnergy * 0.72f + jerk * 0.28f;

    if (imuCalibrationCount < kImuCalibrationSamples)
        return;

    const float shakeIntensity =
        std::max(0.0f, std::min(1.0f, (shakeEnergy - 0.055f) / 0.48f));
    const float shakeDirectionX =
        std::max(-1.0f, std::min(1.0f, -deltaX / 0.28f));
    const float shakeDirectionY =
        std::max(-1.0f, std::min(1.0f, -deltaY / 0.28f));
    mimoFace.setShakeTarget(shakeDirectionX, shakeDirectionY, shakeIntensity);

    if (!shakeReactionActive) {
        if (shakeSwingCount > 0 &&
            (nowMs - shakeSequenceStartedMs > kShakeSequenceTimeoutMs ||
             nowMs - lastStrongShakeMs > kShakeMaximumSwingGapMs)) {
            resetShakeSequence();
        }

        if (shakeSwingCount == 0 && jerk >= kStrongShakeJerk) {
            if (fabsf(deltaX) >= kStrongShakeAxisDelta) {
                shakeSwingCount = 1;
                previousShakeDirection = deltaX >= 0.0f ? 1 : -1;
                shakeSequenceStartedMs = nowMs;
                lastStrongShakeMs = nowMs;
            }
        } else if (shakeSwingCount > 0) {
            const int8_t direction = deltaX >= 0.0f ? 1 : -1;
            const uint32_t swingGapMs = nowMs - lastStrongShakeMs;
            const bool strongEnough = jerk >= kStrongShakeJerk &&
                                      fabsf(deltaX) >= kStrongShakeAxisDelta;
            if (strongEnough && direction != previousShakeDirection &&
                swingGapMs >= kShakeMinimumSwingGapMs &&
                swingGapMs <= kShakeMaximumSwingGapMs) {
                ++shakeSwingCount;
                previousShakeDirection = direction;
                lastStrongShakeMs = nowMs;
            }
        }

        if (shakeSwingCount >= kRequiredShakeSwings) {
            shakeReactionActive = true;
            shakeQuietStartedMs = 0;
            resetShakeSequence();
            mimoFace.play(ExpressionId::Dizzy, nowMs,
                          MimoFace::PlaybackMode::Loop, false, 150);
            startVibration(190, 80);
        }
        return;
    }

    if (shakeIntensity > 0.10f) {
        shakeQuietStartedMs = 0;
        return;
    }

    if (shakeQuietStartedMs == 0) {
        shakeQuietStartedMs = nowMs;
    } else if (nowMs - shakeQuietStartedMs >= kShakeReleaseDelayMs) {
        shakeReactionActive = false;
        shakeQuietStartedMs = 0;
        resetShakeSequence();
        if (mimoFace.activeExpression() == ExpressionId::Dizzy) {
            mimoFace.show(mimoFace.baseExpression(), nowMs, false, 260);
        }
    }
}

void handleSerialCommands(uint32_t nowMs) {
    while (Serial.available() > 0) {
        const char character = static_cast<char>(Serial.read());
        if (character == '\n' || character == '\r') {
            if (serialCommand.length() == 0)
                continue;
            if (mimoFace.showFromCommand(serialCommand, nowMs)) {
                startVibration();
            }
            serialCommand = "";
        } else if (serialCommand.length() < 32) {
            serialCommand += character;
        }
    }
}

} // namespace

void setup() {
    auto config = M5.config();
    config.serial_baudrate = 115200;
    M5.begin(config);
    Serial.begin(115200);

    setupPowerButton();
    M5.Display.setRotation(0);
    M5.Display.setBrightness(kMaximumDisplayBrightness);
    M5.Touch.setHoldThresh(650);
    M5.Touch.setFlickThresh(10);
    setupVibration();

    if (!mimoFace.begin()) {
        M5.Display.fillScreen(TFT_BLACK);
        M5.Display.setTextColor(TFT_RED, TFT_BLACK);
        M5.Display.setTextDatum(middle_center);
        M5.Display.drawString("Avatar buffer failed", M5.Display.width() / 2,
                              M5.Display.height() / 2);
    }

    lastDisplayActivityMs = millis();
    lastBrightnessUpdateMs = lastDisplayActivityMs;

}

void loop() {
    M5.update();
    const uint32_t nowMs = millis();
    const bool buttonBClicked = M5.BtnB.wasClicked();
    updateDisplayBrightness(nowMs);
    updateVibration(nowMs);
    if (appMode == AppMode::Mimo)
        handleChargingState(nowMs);

    switch (appMode) {
    case AppMode::Mimo:
        if (buttonBClicked) {
            enterGameSelection(nowMs);
        } else {
            if (M5.BtnA.wasClicked()) {
                const int32_t batteryLevel = M5.Power.getBatteryLevel();
                mimoFace.showBattery(batteryLevel, nowMs);
                startVibration(110, 30);
            }
            handleProductTouch(nowMs);
            handleImuInteraction(nowMs);
            handleSerialCommands(nowMs);
        }
        break;
    case AppMode::GameSelection:
        if (buttonBClicked) {
            returnToMimo(nowMs);
        } else if (M5.BtnA.wasClicked()) {
            launchQuickdraw(nowMs);
        }
        break;
    case AppMode::Quickdraw:
        if (buttonBClicked) {
            enterGameSelection(nowMs);
        } else {
            updateQuickdraw(nowMs);
            handleQuickdrawButton(nowMs);
        }
        break;
    case AppMode::LeavingMimo:
    case AppMode::ReturningToMimo:
        break;
    }

    if (appMode != AppMode::GameSelection)
        mimoFace.update(nowMs);

    if (appMode == AppMode::LeavingMimo && mimoFace.isDismissed()) {
        appMode = AppMode::GameSelection;
        drawGameSelection();
    } else if (appMode == AppMode::ReturningToMimo &&
               reached(nowMs, appModeStartedMs + kGameSelectionReturnMs)) {
        appMode = AppMode::Mimo;
    } else if (appMode == AppMode::Quickdraw &&
               (lastQuickdrawUiFrameMs == 0 ||
                nowMs - lastQuickdrawUiFrameMs >= kQuickdrawUiFrameMs)) {
        lastQuickdrawUiFrameMs = nowMs;
        drawQuickdrawOverlay(nowMs);
    }

    // A short cooperative yield keeps input responsive without quantizing the
    // 60 fps renderer onto a coarse 5 ms loop cadence.
    delay(1);
}
