// SPDX-License-Identifier: MIT

#include "mimo.h"
#include "mimoConfig.h"
#include "mimoMath.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr float kPi = 3.14159265358979323846f;
// All pose dimensions use a device-independent 1000 x 1000 design space.
// The 400 x 400 circular composition uses a 0.4 render scale.
constexpr float kDesignSize = 1000.0f;
constexpr float kEyeSizeMultiplier = 1.45f;
constexpr float kEyeSpacingMultiplier = 1.18f;
constexpr float kMinimumEyeGap = 20.0f;
constexpr uint32_t kFrameIntervalUs = 16667;
constexpr uint16_t kObservingDurationMs = 2400;
constexpr uint16_t kExpressionEntryMs = 220;
constexpr uint16_t kAmbientEntryMs = 380;
constexpr uint8_t kDoubleBlinkPercent = 40;
constexpr uint32_t kAmbientRestMinMs = 2500;
constexpr uint32_t kAmbientRestMaxMs = 5500;
constexpr uint32_t kActivityRestMinMs = 55000;
constexpr uint32_t kActivityRestMaxMs = 90000;
constexpr uint32_t kWinkRetryMinMs = 12000;
constexpr uint32_t kWinkRetryMaxMs = 20000;
constexpr uint16_t kBackground = TFT_BLACK;
constexpr uint16_t kEyeColor = TFT_WHITE;
// Gray outlines separate the moving rings and sparks in the dizzy effect.
constexpr uint16_t kEyeEdgeColor = 0x738E;

void waitForDisplayRefresh() {
    if (M5.getBoard() != m5::board_t::board_M5StopWatch ||
        !M5.Display.getPanel()->getAutoDisplay())
        return;

    // M5GFX enables the StopWatch's TE signal on GPIO38 at scanline 466.
    // The framebuffer flush at endWrite() must start on a fresh rising edge,
    // rather than racing the panel's scanout at an arbitrary point in a frame.
    // Bound the wait so a missing signal cannot freeze input or haptic service.
    constexpr uint8_t kTearEffectPin = 38;
    constexpr uint32_t kRefreshTimeoutUs = 20000;
    const uint32_t startedUs = micros();
    bool wasHigh = digitalRead(kTearEffectPin) == HIGH;
    while (static_cast<uint32_t>(micros() - startedUs) < kRefreshTimeoutUs) {
        const bool isHigh = digitalRead(kTearEffectPin) == HIGH;
        if (isHigh && !wasHigh)
            return;
        wasHigh = isHigh;
    }
}

constexpr float kTouchTravelX = 70.0f;
constexpr float kTouchTravelY = 56.0f;
constexpr float kTiltTravelX = 112.0f;
constexpr float kTiltTravelY = 92.0f;
constexpr float kTiltLeadTravelX = 34.0f;
constexpr float kTiltLeadTravelY = 28.0f;
constexpr float kShakeTravelX = 58.0f;
constexpr float kShakeTravelY = 44.0f;

// Eye shapes use design units. Bend lifts the ends when negative and the
// middle when positive. Lid and pupil coordinates are fractions of eye size.
constexpr MimoFace::EyePose eye(float x, float y, float width, float height,
                                float bend = 0, float angle = 0, float lid = 0,
                                float pupilX = 0, float pupilY = 0) {
    return {x, y, width, height, bend, angle, lid, pupilX, pupilY};
}

constexpr MimoFace::Pose makePose(const MimoFace::EyePose &left,
                                  const MimoFace::EyePose &right,
                                  float faceScale = 1.0f, float faceX = 0.0f,
                                  float faceY = -8.0f, float headYaw = 0.0f,
                                  float headPitch = 0.0f,
                                  float headRoll = 0.0f) {
    return {left, right, faceScale, faceX, faceY, headYaw, headPitch, headRoll};
}

constexpr MimoFace::Oscillator oscillator(float offset, float amplitude,
                                          float angularFrequency,
                                          float phase = 0.0f) {
    return {offset, amplitude, angularFrequency, phase};
}

constexpr MimoFace::MotionProfile makeMotion(
    const MimoFace::Oscillator &faceX, const MimoFace::Oscillator &faceY,
    const MimoFace::Oscillator &eyeX, const MimoFace::Oscillator &eyeY,
    const MimoFace::Oscillator &scale, uint16_t blendInMs = 180,
    uint16_t blendOutMs = 240) {
    return {faceX, faceY, eyeX, eyeY, scale, blendInMs, blendOutMs};
}

// Each expression has its own subtle movement and blink rhythm.
constexpr MimoFace::MotionProfile kIdleMotion =
    makeMotion(oscillator(0.0f, 0.0f, 0.0f), oscillator(0.0f, 3.2f, 1.15f),
               oscillator(0.0f, 0.0f, 0.0f), oscillator(0.0f, 0.0f, 0.0f),
               oscillator(1.0f, 0.0045f, 1.05f));

constexpr MimoFace::MotionProfile kHappyMotion = makeMotion(
    oscillator(0.0f, 0.0f, 0.0f), oscillator(0.0f, 2.0f, 4.0f),
    oscillator(0.0f, 3.5f, 1.1f), oscillator(0.0f, 2.0f, 0.9f, kPi * 0.5f),
    oscillator(1.0f, 0.008f, 2.4f));

constexpr MimoFace::MotionProfile kAngryMotion =
    makeMotion(oscillator(0.0f, 2.0f, 22.0f), oscillator(1.5f, 2.0f, 3.0f),
               oscillator(0.0f, 3.6f, 32.0f), oscillator(0.0f, 0.8f, 2.0f),
               oscillator(1.0f, 0.004f, 2.0f), 150, 220);

constexpr MimoFace::MotionProfile kSurprisedMotion = makeMotion(
    oscillator(0.0f, 1.5f, 2.2f), oscillator(-1.0f, 3.0f, 2.0f),
    oscillator(0.0f, 1.5f, 1.4f), oscillator(0.0f, 1.0f, 1.2f, kPi * 0.5f),
    oscillator(1.0f, 0.004f, 4.0f), 120, 260);

constexpr MimoFace::MotionProfile kSleepyMotion =
    makeMotion(oscillator(0.0f, 0.0f, 0.0f), oscillator(9.0f, 4.0f, 0.9f),
               oscillator(0.0f, 0.0f, 0.0f), oscillator(0.0f, 0.0f, 0.0f),
               oscillator(1.0f, 0.003f, 0.7f), 320, 420);

constexpr MimoFace::MotionProfile kDizzyMotion =
    makeMotion(oscillator(0.0f, 5.0f, 6.0f), oscillator(0.0f, 7.0f, 6.4f),
               oscillator(0.0f, 5.0f, 7.0f), oscillator(0.0f, 4.0f, 8.8f),
               oscillator(1.0f, 0.012f, 4.2f), 140, 300);

constexpr MimoFace::MotionProfile kListeningMotion =
    makeMotion(oscillator(0.0f, 1.2f, 0.65f), oscillator(-1.0f, 2.5f, 0.85f),
               oscillator(0.0f, 2.4f, 0.72f), oscillator(0.0f, 1.5f, 0.58f),
               oscillator(1.0f, 0.0035f, 0.95f), 280, 360);

constexpr MimoFace::MotionProfile kThinkingMotion = makeMotion(
    oscillator(0.0f, 2.8f, 0.52f), oscillator(-2.0f, 3.0f, 0.68f),
    oscillator(0.0f, 4.0f, 0.63f), oscillator(-2.0f, 2.6f, 0.49f, kPi * 0.5f),
    oscillator(1.0f, 0.003f, 0.72f), 320, 420);

constexpr MimoFace::MotionProfile kCuriousMotion =
    makeMotion(oscillator(0.0f, 2.0f, 0.9f), oscillator(-1.0f, 3.5f, 1.15f),
               oscillator(0.0f, 3.0f, 0.8f), oscillator(0.0f, 2.0f, 0.7f),
               oscillator(1.0f, 0.006f, 1.25f), 160, 300);

constexpr MimoFace::MotionProfile kConfusedMotion =
    makeMotion(oscillator(0.0f, 6.0f, 4.2f), oscillator(0.0f, 2.0f, 1.1f),
               oscillator(0.0f, 3.5f, 3.8f), oscillator(0.0f, 1.5f, 1.3f),
               oscillator(1.0f, 0.004f, 1.0f), 170, 320);

constexpr MimoFace::MotionProfile kExcitedMotion =
    makeMotion(oscillator(0.0f, 3.5f, 6.8f), oscillator(0.0f, 3.0f, 4.5f),
               oscillator(0.0f, 4.0f, 5.2f), oscillator(0.0f, 3.0f, 4.8f),
               oscillator(1.0f, 0.014f, 6.2f), 110, 260);

constexpr MimoFace::MotionProfile kSadMotion =
    makeMotion(oscillator(0.0f, 1.2f, 0.55f), oscillator(8.0f, 3.5f, 0.72f),
               oscillator(0.0f, 1.2f, 0.48f), oscillator(2.0f, 1.0f, 0.5f),
               oscillator(1.0f, 0.0025f, 0.62f), 300, 460);

constexpr MimoFace::BlinkSettings kNaturalBlink = {true, 2600, 3400,
                                                   6200, 112,  168};
constexpr MimoFace::BlinkSettings kExpressiveBlink = {true, 1200, 1800,
                                                      3600, 72,   112};
constexpr MimoFace::BlinkSettings kFocusedBlink = {true, 2100, 2800,
                                                   5000, 76,   116};
constexpr MimoFace::BlinkSettings kAttentiveBlink = {true, 1900, 2800,
                                                     5200, 95,   145};
constexpr MimoFace::BlinkSettings kThoughtfulBlink = {true, 2600, 4200,
                                                      6800, 120,  180};
constexpr MimoFace::BlinkSettings kSoftBlink = {true, 1800, 3200,
                                                5600, 130,  190};
constexpr MimoFace::BlinkSettings kNoBlink = {false, 0, 0, 0, 0, 0};

// A breath opens the eyes, then their weight settles back down.
constexpr MimoFace::Keyframe kIdleFrames[] = {
    // Keep watch; one eye carries slightly more weight.
    {makePose(eye(-190, 0, 202, 280, 2, 0, 0, 0, 0),
              eye(190, 8, 197, 255, 2, 0, 0, 0, 0),
              1, 0, -8, 0, 0, 0),
     600, 1250, MimoFace::Easing::Smooth},
    // A small inhale opens the taller eye first.
    {makePose(eye(-191, -7, 197, 305, 2, 0, 0, 0, 0),
              eye(191, -3, 193, 280, 2, 0, 0, 0, 0),
              1, 0, -17, 0, 0, 0),
     920, 120, MimoFace::Easing::Smooth},
    // Weight settles into the lower lids.
    {makePose(eye(-190, 3, 215, 255, 4, 0, 0, 0, 0),
              eye(189, 5, 208, 246, 4, 0, 0, 0, 0),
              1, 0, 3, 0, 0, 0),
     1150, 900, MimoFace::Easing::Smooth},
};

// Catch a sound on the right, turn after it, then wait for the echo.
constexpr MimoFace::Keyframe kListeningFrames[] = {
    // Catch something off to the right.
    {makePose(eye(-188, 0, 197, 165, 0, 0, 0.28f, 0.8f, 0),
              eye(190, -9, 195, 300, 0, 0, 0, 0.85f, 0),
              1, 0, -8, 0, 0, 0),
     150, 150, MimoFace::Easing::Snappy},
    // Lean toward it; the small eye tries harder.
    {makePose(eye(-183, 4, 145, 145, 0, 0, 0.25f, 0.2f, 0),
              eye(187, -9, 220, 340, 0, 0, 0, 0.22f, 0),
              1, 13, -7, 20, -3, -10),
     360, 800, MimoFace::Easing::Brake},
    // Lean a little too far, then listen in place.
    {makePose(eye(-183, 4, 162, 155, 0, 0, 0.12f, 0.2f, 0),
              eye(187, -9, 213, 320, 0, 0, 0, 0.22f, 0),
              1, 20, -7, 24, -3, -14),
     250, 700, MimoFace::Easing::Smooth},
    // Check back without losing the sound.
    {makePose(eye(-189, 0, 192, 258, 0, 0, 0, -0.35f, 0),
              eye(188, -5, 201, 284, 0, 0, 0, 0.1f, 0),
              1, 0, -8, 3, 0, -2),
     640, 500, MimoFace::Easing::Smooth},
};

// Look up to count, lose the count, then find the spot again.
constexpr MimoFace::Keyframe kThinkingFrames[] = {
    // Pin the thought above the left eye.
    {makePose(eye(-181, 1, 205, 170, 0, -6, 0.42f, -0.36f, -0.57f),
              eye(181, -9, 188, 310, 0, 4, 0.08f, -0.42f, -0.8f),
              1, -6, -6, -5, -3, -7),
     180, 650, MimoFace::Easing::Snappy},
    // Squeeze the idea until it nearly disappears.
    {makePose(eye(-172, 6, 221, 75, -12, -7, 0.25f, 0.12f, -0.2f),
              eye(179, -5, 183, 160, 0, 1, 0.4f, 0.08f, -0.28f),
              1, 0, -8, 0, 0, 0),
     420, 270, MimoFace::Easing::Gather},
    // An idea darts to the other side.
    {makePose(eye(-179, 2, 207, 270, 0, -4, 0.05f, 0.7f, -0.65f),
              eye(177, -10, 198, 320, 0, 2, 0.07f, 0.75f, -0.63f),
              1, 0, -20, 0, 0, 0),
     110, 160, MimoFace::Easing::Snappy},
    // No, that was not it; one lid drops.
    {makePose(eye(-172, 6, 221, 240, 3, -7, 0.15f, 0.12f, -0.2f),
              eye(179, -5, 183, 115, 0, 1, 0.5f, 0.08f, -0.28f),
              1, 0, -8, 0, 0, 8),
     260, 400, MimoFace::Easing::Brake},
    // Keep the thought just out of reach.
    {makePose(eye(-181, -1, 203, 233, 0, 0, 0.25f, 0.19f, -0.48f),
              eye(180, -6, 190, 268, 0, 1, 0.12f, 0.23f, -0.52f),
              1, 2, -9, 5, -4, 2),
     620, 850, MimoFace::Easing::Smooth},
};

// One eye starts smiling before the other catches up.
constexpr MimoFace::Keyframe kHappyFrames[] = {
    // Try to contain the smile.
    {makePose(eye(-185, 8, 218, 105, 30, -5, 0, 0, 0),
              eye(188, 4, 207, 200, 8, 3, 0, 0, 0),
              0.99f, 0, 15, 0, 0, 0),
     240, 90, MimoFace::Easing::Gather},
    // The first eye breaks into a grin.
    {makePose(eye(-184, -8, 250, 38, 76, -6, 0, 0, 0),
              eye(188, -2, 217, 160, 24, 5, 0, 0, 0),
              1, 0, -9, 0, 0, -6),
     120, 70, MimoFace::Easing::Brake},
    // Both eyes grin; lift the whole face.
    {makePose(eye(-184, -6, 241, 38, 72, -3, 0, 0, 0),
              eye(184, -7, 242, 44, 78, 3, 0, 0, 0),
              1.02f, 0, -35, 0, 0, 0),
     210, 550, MimoFace::Easing::Brake},
    // A little laugh drops the weight.
    {makePose(eye(-185, 8, 218, 85, 47, -5, 0, 0, 0),
              eye(188, 4, 207, 95, 50, 3, 0, 0, 0),
              0.99f, 0, 19, 0, 0, 0),
     150, 50, MimoFace::Easing::Fall},
    // The grin lingers after the laugh.
    {makePose(eye(-183, -3, 226, 45, 63, -2, 0, 0, 0),
              eye(186, -1, 232, 50, 58, 4, 0, 0, 0),
              1, 0, -8, 0, 0, 0),
     430, 700, MimoFace::Easing::Smooth},
};

// Crouch, hop left, land wide, then make a smaller hop to the right.
constexpr MimoFace::Keyframe kExcitedFrames[] = {
    // Store the jump in a deep crouch.
    {makePose(eye(-176, 12, 250, 75, 15, -9, 0, 0, 0),
              eye(176, 12, 240, 90, 15, 7, 0, 0, 0),
              0.98f, 0, 42, 0, 0, 0),
     270, 100, MimoFace::Easing::Gather},
    // Stretch on takeoff and hang at the top.
    {makePose(eye(-170, -10, 145, 370, 3, -7, 0, 0, 0),
              eye(179, -4, 155, 345, 3, 5, 0, 0, 0),
              1, -24, -82, 0, 0, -5),
     170, 130, MimoFace::Easing::Brake},
    // Hit the landing wide and flat.
    {makePose(eye(-178, 14, 252, 65, 38, -4, 0, 0, 0),
              eye(180, 10, 244, 80, 32, 6, 0, 0, 0),
              1, -18, 42, 0, 0, 0),
     165, 65, MimoFace::Easing::Fall},
    // A second hop escapes before settling.
    {makePose(eye(-180, -4, 184, 340, 4, -4, 0, 0, 0),
              eye(178, -8, 168, 315, 6, 4, 0, 0, 0),
              1, 27, -58, 0, 0, 5),
     190, 100, MimoFace::Easing::Brake},
    // The smaller landing ripples through the eyes.
    {makePose(eye(-182, 4, 230, 95, 26, 0, 0, 0, 0),
              eye(181, 7, 238, 75, 32, 0, 0, 0, 0),
              1, 15, 25, 0, 0, 0),
     170, 60, MimoFace::Easing::Fall},
    // Stay pleased with the performance.
    {makePose(eye(-185, 0, 219, 55, 66, -4, 0, 0, 0),
              eye(184, -3, 220, 65, 58, 3, 0, 0, 0),
              1, 7, -8, 0, 0, 0),
     400, 650, MimoFace::Easing::Smooth},
};

// Peer around the rim, bringing the near eye closer after the glance.
constexpr MimoFace::Keyframe kCuriousFrames[] = {
    // Find something at the rim.
    {makePose(eye(-185, 4, 200, 234, 0, 0, 0.1f, 0.75f, 0),
              eye(182, -3, 198, 276, 0, 0, 0, 0.85f, 0),
              1, 0, -8, 0, 0, 0),
     150, 180, MimoFace::Easing::Snappy},
    // Pull back to get a better look.
    {makePose(eye(-171, 8, 153, 190, 0, -9, 0.14f, 0.4f, 0),
              eye(180, -7, 232, 309, 0, 8, 0, 0.36f, 0),
              0.94f, -10, -9, 5, -4, 7),
     260, 130, MimoFace::Easing::Gather},
    // Push one eye forward like a magnifying glass.
    {makePose(eye(-172, 10, 140, 145, 0, -7, 0.2f, 0.28f, 0),
              eye(177, -11, 240, 345, 0, 7, 0, 0.21f, 0),
              1.02f, 18, -7, 22, -4, -13),
     390, 1000, MimoFace::Easing::Brake},
    // Keep the tilt while slowly backing away.
    {makePose(eye(-177, 4, 180, 224, 0, -3, 0.1f, 0.1f, 0),
              eye(181, -5, 216, 279, 0, 4, 0, 0.15f, 0),
              1, 7, -7, 5, 0, -9),
     620, 400, MimoFace::Easing::Smooth},
};

// One eye challenges the other, then both look inward.
constexpr MimoFace::Keyframe kConfusedFrames[] = {
    // One eye asks; the other refuses.
    {makePose(eye(-185, -10, 180, 340, 0, -9, 0, 0.32f, 0),
              eye(181, 9, 225, 110, 2, 8, 0.4f, -0.3f, 0),
              1, 0, -5, 0, 0, -11),
     260, 430, MimoFace::Easing::Brake},
    // Both focus on the impossible middle.
    {makePose(eye(-181, 0, 207, 145, 2, 4, 0.22f, 0.8f, 0),
              eye(181, 0, 211, 145, 2, -4, 0.24f, -0.8f, 0),
              1, 0, -8, 0, 0, 0),
     130, 180, MimoFace::Easing::Snappy},
    // Swap the question to the other eye.
    {makePose(eye(-182, 10, 222, 105, 2, -7, 0.4f, 0.2f, 0),
              eye(182, -11, 180, 340, 0, 8, 0, -0.2f, 0),
              1, 3, -3, 0, 0, 12),
     320, 500, MimoFace::Easing::Brake},
    // Try to agree, but keep a crooked stare.
    {makePose(eye(-170, 1, 211, 210, 1, -7, 0.28f, 0.53f, 0),
              eye(170, 2, 202, 255, 1, 5, 0.1f, -0.51f, 0),
              1, 0, 1, 0, 0, 4),
     440, 600, MimoFace::Easing::Smooth},
};

// Draw back in disbelief, screw the lids down, then shove forward.
constexpr MimoFace::Keyframe kAngryFrames[] = {
    // Recoil from the offending finger.
    {makePose(eye(-185, -4, 192, 295, 0, 8, 0.18f, 0, 0),
              eye(185, -4, 192, 280, 0, -8, 0.18f, 0, 0),
              0.88f, 0, -14, 0, 0, 0),
     250, 200, MimoFace::Easing::Gather},
    // Wind up behind nearly closed lids.
    {makePose(eye(-161, 0, 226, 100, 0, 26, 0.49f, 0, 0),
              eye(163, 0, 226, 110, 0, -25, 0.49f, 0, 0),
              0.99f, 0, 19, 0, 0, 0),
     290, 180, MimoFace::Easing::Gather},
    // Lunge and plant the glare.
    {makePose(eye(-158, -3, 226, 270, 0, 29, 0.43f, 0, -0.22f),
              eye(158, -3, 226, 260, 0, -28, 0.42f, 0, -0.22f),
              1.1f, 0, 4, 0, 0, 0),
     130, 800, MimoFace::Easing::Brake},
    // Keep the grudge while easing back.
    {makePose(eye(-167, 3, 217, 203, 0, 24, 0.4f, 0, 0),
              eye(169, 2, 219, 211, 0, -23, 0.38f, 0, 0),
              1.03f, 0, 8, 0, 0, 0),
     550, 550, MimoFace::Easing::Smooth},
};

// Flinch shut, shoot upward, then freeze with round eyes.
constexpr MimoFace::Keyframe kSurprisedFrames[] = {
    // Flinch into a tight crease.
    {makePose(eye(-183, 0, 227, 25, -17, 0, 0, 0, 0),
              eye(183, 1, 225, 30, -16, 0, 0, 0, 0),
              0.98f, 0, 18, 0, 0, 0),
     100, 70, MimoFace::Easing::Snappy},
    // Pop tall before the brain catches up.
    {makePose(eye(-182, -8, 158, 375, 0, 0, 0, 0, 0),
              eye(182, -12, 170, 390, 0, 0, 0, 0, 0),
              1, 0, -48, 0, 0, 0),
     100, 110, MimoFace::Easing::Brake},
    // Freeze round; let the silence carry it.
    {makePose(eye(-186, -4, 265, 285, 0, 0, 0, 0, 0),
              eye(186, -4, 258, 280, 0, 0, 0, 0, 0),
              1.02f, 0, -19, 0, 0, 0),
     220, 1050, MimoFace::Easing::Brake},
    // Check sideways while still wide awake.
    {makePose(eye(-184, 0, 224, 270, 0, 0, 0, -0.6f, 0),
              eye(184, 1, 225, 260, 0, 0, 0, -0.6f, 0),
              1, 0, -9, 0, 0, 0),
     420, 440, MimoFace::Easing::Smooth},
};

// Try to look up, then let the gaze and the head fall separately.
constexpr MimoFace::Keyframe kSadFrames[] = {
    // Make a small attempt to look brave.
    {makePose(eye(-178, -2, 197, 246, 0, -22, 0.14f, 0, -0.65f),
              eye(178, 0, 197, 250, 0, 21, 0.14f, 0, -0.65f),
              1, 0, -15, 0, 0, 0),
     420, 500, MimoFace::Easing::Smooth},
    // The pupils fall before the head does.
    {makePose(eye(-175, 5, 211, 222, 0, -17, 0.3f, 0, 0.85f),
              eye(177, 7, 209, 211, 0, 16, 0.35f, 0, 0.85f),
              1, 0, -5, 0, 0, 0),
     180, 260, MimoFace::Easing::Fall},
    // Let the whole weight sag.
    {makePose(eye(-169, 7, 213, 150, -8, -23, 0.32f, 0, 0.5f),
              eye(172, 10, 209, 135, -9, 21, 0.33f, 0, 0.52f),
              0.96f, -8, 52, -3, 10, -3),
     760, 650, MimoFace::Easing::Gather},
    // A tired exhale leaves the eyes uneven.
    {makePose(eye(-171, 7, 210, 165, -7, -15, 0.36f, -0.1f, 0.42f),
              eye(171, 9, 212, 140, -8, 14, 0.42f, -0.1f, 0.43f),
              0.97f, -5, 42, -2, 5, -2),
     850, 850, MimoFace::Easing::Smooth},
};

// Nod off, peek through one lid, then give in.
constexpr MimoFace::Keyframe kSleepyFrames[] = {
    // Fight the lids as they grow heavy.
    {makePose(eye(-184, 8, 209, 190, -6, 2, 0.62f, 0, 0.5f),
              eye(185, 6, 205, 230, -5, -1, 0.5f, 0, 0.45f),
              1, 0, 7, 0, 0, 0),
     650, 280, MimoFace::Easing::Gather},
    // Miss the moment and nod down.
    {makePose(eye(-182, 15, 227, 25, -26, 4, 0, 0, 0),
              eye(180, 14, 224, 30, -24, -4, 0, 0, 0),
              0.99f, 3, 47, 0, 5, 9),
     380, 420, MimoFace::Easing::Fall},
    // One eye jolts awake to save appearances.
    {makePose(eye(-181, 13, 220, 44, -21, 3, 0, 0, 0),
              eye(183, -1, 191, 265, 0, -3, 0.12f, -0.3f, 0),
              1, 0, -4, 0, 0, -4),
     125, 350, MimoFace::Easing::Brake},
    // Try to hold the head up once more.
    {makePose(eye(-184, 8, 209, 90, -6, 2, 0.3f, 0, 0.5f),
              eye(185, 6, 205, 130, -5, -1, 0.45f, 0, 0.45f),
              1, 0, 12, 0, 0, 0),
     400, 220, MimoFace::Easing::Gather},
    // Give up; the lids settle at different heights.
    {makePose(eye(-181, 22, 226, 22, -22, 4, 0, 0, 0),
              eye(181, 10, 226, 30, -25, -2, 0, 0, 0),
              0.98f, 4, 42, 0, 6, 8),
     900, 1200, MimoFace::Easing::Smooth},
};

// The face lists past center and traces a lopsided loop back.
constexpr MimoFace::Keyframe kDizzyFrames[] = {
    // Tip past balance to the left.
    {makePose(eye(-175, 0, 219, 226, 0, 0, 0, 0, 0),
              eye(181, 0, 257, 258, 0, 0, 0, 0, 0),
              1, -38, -10, 0, 0, -18),
     290, 40, MimoFace::Easing::Brake},
    // Drop through the bottom of the wobble.
    {makePose(eye(-179, 0, 245, 248, 0, 0, 0, 0, 0),
              eye(176, 0, 218, 224, 0, 0, 0, 0, 0),
              1, -5, 44, 0, 0, -5),
     230, 0, MimoFace::Easing::Fall},
    // Overcorrect to the right.
    {makePose(eye(-180, 0, 260, 261, 0, 0, 0, 0, 0),
              eye(176, 0, 220, 225, 0, 0, 0, 0, 0),
              1, 39, 2, 0, 0, 18),
     270, 70, MimoFace::Easing::Brake},
    // Float back over the top, still unequal.
    {makePose(eye(-177, 0, 230, 239, 0, 0, 0, 0, 0),
              eye(179, 0, 249, 252, 0, 0, 0, 0, 0),
              1, 4, -36, 0, 0, 5),
     380, 80, MimoFace::Easing::Smooth},
};

using Easing = MimoFace::Easing;

constexpr MimoFace::Keyframe kSkepticalFrames[] = {
    {makePose(eye(-189, -6, 199, 282, 1, -3, 0, 0.24f),
              eye(189, 12, 208, 192, 3, 7, 0.22f, 0.32f)),
     230, 160, Easing::Brake},
    {makePose(eye(-186, -11, 198, 284, 1, -4, 0, 0.25f),
              eye(186, 16, 215, 106, -3, 9, 0.42f, 0.36f),
              0.92f, -23, 10, 6, -7, 7),
     540, 610, Easing::Gather},
    {makePose(eye(-189, -9, 198, 280, 1, -4, 0, 0.53f),
              eye(189, 10, 215, 131, -3, 7, 0.30f, 0.5f),
              0.96f, -9, 0, 2, -3, 4),
     250, 600, Easing::Brake},
};

constexpr auto kFocusedPose =
    makePose(eye(-182, 13, 210, 145, 2, 8, 0.34f, 0, -0.10f),
             eye(182, 10, 207, 151, 2, -8, 0.33f, 0, -0.10f),
             0.98f, 0, 40, 0, 5, 0);

constexpr MimoFace::Keyframe kDeterminedFrames[] = {
    {makePose(eye(-187, 7, 205, 211, 2, 4, 0.16f),
              eye(187, 5, 205, 218, 2, -4, 0.14f),
              1, 0, 17),
     220, 150, Easing::Smooth},
    {kFocusedPose, 360, 540, Easing::Gather},
    {makePose(eye(-178, 13, 212, 147, 2, 8, 0.34f),
              eye(178, 8, 209, 157, 2, -8, 0.30f),
              1, 8, 34, 3, 3, -2),
     120, 640, Easing::Brake},
};

constexpr auto kSheepishSmile =
    makePose(eye(-186, 8, 219, 87, 30, -4, 0),
             eye(186, 3, 195, 190, 12, 4, 0.16f, 0.52f),
             0.96f, -8, 19, -6, 1, -5);

constexpr MimoFace::Keyframe kSheepishFrames[] = {
    {makePose(eye(-190, 1, 192, 277), eye(190, 2, 193, 265),
              0.96f, 0, 12),
     220, 420, Easing::Brake},
    {makePose(eye(-190, 4, 197, 210, 4, -2, 0.12f, 0.70f),
              eye(190, 6, 195, 232, 9, 3, 0.11f, 0.75f),
              0.96f, -9, 19, -5, 0, -3),
     150, 300, Easing::Snappy},
    {kSheepishSmile, 420, 810, Easing::Smooth},
};

constexpr auto kContentLeft = eye(-184, 4, 216, 184, 15, -3, 0.13f);
constexpr auto kContentRight = eye(185, 7, 208, 171, 13, 3, 0.15f);
constexpr MimoFace::Keyframe kContentFrames[] = {
    {makePose(eye(-185, -4, 203, 258, 3, -2),
              eye(185, -2, 201, 244, 4, 2),
              1, 0, -14),
     440, 160, Easing::Smooth},
    {makePose(kContentLeft, kContentRight, 0.98f, 0, 30),
     780, 730, Easing::Brake},
    {makePose(kContentLeft, kContentRight, 0.99f, 0, 25),
     700, 650, Easing::Smooth},
};

// The first attempt closes both eyes. The shorter cut ends at the awkward
// pause, giving the later retry something to pick up.
constexpr uint8_t kFailedWinkFrameCount = 4;
constexpr auto kWinkPose =
    makePose(eye(-183, 14, 220, 19, -16, -3),
             eye(187, -9, 202, 284, 4, 2, 0, 0.12f),
             1, 0, -8, 2, -3, -4);
constexpr MimoFace::Keyframe kPractiseWinkFrames[] = {
    {kFocusedPose, 320, 300, Easing::Gather},
    {makePose(eye(-182, 13, 221, 16, -17), eye(183, 6, 210, 110, -5),
              0.98f, 0, 16),
     190, 90, Easing::Gather},
    {makePose(eye(-182, 14, 221, 16, -17), eye(183, 14, 220, 16, -17),
              0.97f, 0, 21),
     100, 220, Easing::Snappy},
    {kSheepishSmile, 250, 650, Easing::Brake},
    {kFocusedPose, 400, 420, Easing::Gather},
    {makePose(eye(-183, 14, 221, 34, -12),
              eye(185, 4, 205, 130, 0, 0, 0.26f),
              1, 0, 9),
     250, 130, Easing::Gather},
    {kWinkPose, 160, 820, Easing::Snappy},
    {makePose(kContentLeft, kContentRight, 1, 0, 4),
     280, 470, Easing::Brake},
};

constexpr MimoFace::Keyframe kWinkRetryFrames[] = {
    {kFocusedPose, 310, 260, Easing::Gather},
    {kWinkPose, 220, 690, Easing::Brake},
    {makePose(kContentLeft, kContentRight, 1, 0, 4),
     300, 450, Easing::Smooth},
};

// Mimo settles low in the dial, shifts its weight, then stays for a breath.
constexpr MimoFace::Keyframe kGetComfortableFrames[] = {
    {makePose(eye(-180, 8, 204, 239, 0, -2, 0, 0, 0.58f),
              eye(181, 9, 200, 236, 0, 2, 0, 0, 0.62f),
              0.94f, 0, 65, 0, 8),
     360, 250, Easing::Brake},
    {makePose(eye(-175, 27, 222, 147, 11, -4),
              eye(181, -20, 198, 227, 5, 4),
              0.83f, -46, 267, 0, 8, -8),
     640, 450, Easing::Fall},
    {makePose(kContentLeft, kContentRight, 0.86f, 43, 220, 4, 1, 3),
     450, 470, Easing::Brake},
    {makePose(kContentLeft, kContentRight, 0.85f, 35, 249, 1, 0, 0),
     240, 450, Easing::Brake},
    {makePose(kContentLeft, kContentRight, 0.89f, 35, 239, 1, 0, 0),
     1050, 250, Easing::Smooth},
    {makePose(kContentLeft, kContentRight, 0.86f, 35, 246, 1, 0, 0),
     950, 450, Easing::Smooth},
};

constexpr auto kBelowRim =
    makePose(eye(-170, 0, 194, 200), eye(170, 0, 196, 208),
             0.78f, 12, 735);
constexpr MimoFace::Keyframe kCheckUnderneathFrames[] = {
    {makePose(eye(-182, 10, 196, 252, 1, 0, 0, 0.10f, 0.63f),
              eye(182, 8, 200, 280, 1, 0, 0, 0.08f, 0.66f),
              0.95f, 0, 70, 0, 10),
     360, 410, Easing::Brake},
    {makePose(eye(-165, 6, 190, 196), eye(165, 5, 193, 213),
              0.80f, 12, 466),
     770, 360, Easing::Brake},
    {kBelowRim, 420, 730, Easing::Fall},
    {makePose(eye(-170, 300, 194, 200),
              eye(170, -79, 205, 207, 2, -6, 0, -0.63f, -0.54f),
              0.78f, 12, 460, -7, -4),
     360, 540, Easing::Brake},
    {kBelowRim, 270, 450, Easing::Fall},
    {kSkepticalFrames[1].pose, 840, 700, Easing::Brake},
};

// Each twitch is followed by enough stillness to let the fake-out read.
constexpr auto kItchRest = makePose(eye(-190, 0, 202, 280),
                                    eye(190, 8, 197, 255));
constexpr MimoFace::Keyframe kMovingItchFrames[] = {
    {kItchRest, 230, 400, Easing::Smooth},
    {makePose(eye(-191, 6, 205, 138, -7, 9),
              eye(190, 8, 197, 255)),
     70, 50, Easing::Snappy},
    {makePose(eye(-187, 12, 219, 22, -24, 5),
              eye(189, 4, 195, 267, 0, 0, 0, -0.54f)),
     130, 370, Easing::Gather},
    {kItchRest, 300, 500, Easing::Smooth},
    {makePose(eye(-190, 0, 202, 280, 0, 0, 0, 0.48f),
              eye(191, 12, 200, 109, -8, -9)),
     70, 360, Easing::Snappy},
    {makePose(eye(-184, 13, 222, 18, -23, 4),
              eye(184, 13, 222, 18, -21, -4),
              0.96f, 0, 16),
     170, 410, Easing::Gather},
    {kSkepticalFrames[0].pose, 250, 720, Easing::Brake},
    {kItchRest, 370, 460, Easing::Smooth},
};

// The pupils converge on the connector at the top of the port-up display,
// then follow the face as it springs away from the contact.
constexpr MimoFace::Keyframe kPlugInFrames[] = {
    // Notice the connector overhead.
    {makePose(eye(-184, -6, 198, 280, 0, -3, 0.06f, 0.67f, -0.95f),
              eye(184, -6, 198, 265, 0, 3, 0.06f, -0.67f, -0.95f),
              1, 0, -8, 0, 0, 0),
     150, 230, MimoFace::Easing::Snappy},
    // Gather into the contact above.
    {makePose(eye(-167, -8, 226, 35, -24, -4, 0, 0, 0),
              eye(167, -8, 226, 45, -24, 4, 0, 0, 0),
              0.98f, 0, -37, 0, 0, 0),
     250, 130, MimoFace::Easing::Gather},
    // The charge shoots through the face.
    {makePose(eye(-174, 2, 130, 360, 0, -4, 0, 0.14f, 0.52f),
              eye(174, 2, 150, 335, 0, 4, 0, -0.14f, 0.52f),
              1.02f, 0, 42, 0, 0, 0),
     130, 100, MimoFace::Easing::Brake},
    // Squeeze into a delighted crescent.
    {makePose(eye(-183, -3, 223, 35, 68, -2, 0, 0, 0),
              eye(183, -3, 223, 42, 62, 2, 0, 0, 0),
              1, 0, 3, 0, 0, 0),
     260, 180, MimoFace::Easing::Smooth},
    // Release a long relieved exhale.
    {makePose(eye(-183, -3, 223, 51, 41, -2, 0, 0, 0),
              eye(183, -3, 223, 51, 41, 2, 0, 0, 0),
              1, 0, -9, 0, 0, 0),
     560, 600, MimoFace::Easing::Smooth},
};
constexpr uint16_t kPlugInReleaseMs = 320;

template <size_t Count>
constexpr uint8_t frameCount(const MimoFace::Keyframe (&)[Count]) {
    static_assert(Count <= UINT8_MAX, "Keyframe count must fit in uint8_t");
    return static_cast<uint8_t>(Count);
}

// Keep this catalog in ExpressionId order so an ID maps to its specification.
constexpr MimoFace::ExpressionSpec kExpressions[] = {
    {kIdleFrames, frameCount(kIdleFrames), MimoFace::PlaybackMode::Loop,
     kNaturalBlink,
     kIdleMotion, true},
    {kListeningFrames, frameCount(kListeningFrames),
     MimoFace::PlaybackMode::Loop, kAttentiveBlink, kListeningMotion, true},
    {kThinkingFrames, frameCount(kThinkingFrames), MimoFace::PlaybackMode::Loop,
     kThoughtfulBlink, kThinkingMotion, true},
    {kHappyFrames, frameCount(kHappyFrames), MimoFace::PlaybackMode::Once,
     kExpressiveBlink,
     kHappyMotion, false},
    {kExcitedFrames, frameCount(kExcitedFrames), MimoFace::PlaybackMode::Once,
     kExpressiveBlink, kExcitedMotion, false},
    {kCuriousFrames, frameCount(kCuriousFrames), MimoFace::PlaybackMode::Once,
     kAttentiveBlink, kCuriousMotion, false},
    {kConfusedFrames, frameCount(kConfusedFrames), MimoFace::PlaybackMode::Once,
     kFocusedBlink, kConfusedMotion, false},
    {kAngryFrames, frameCount(kAngryFrames), MimoFace::PlaybackMode::Once,
     kFocusedBlink,
     kAngryMotion, false},
    {kSurprisedFrames, frameCount(kSurprisedFrames),
     MimoFace::PlaybackMode::Once, kNoBlink, kSurprisedMotion, false},
    {kSadFrames, frameCount(kSadFrames), MimoFace::PlaybackMode::Once,
     kSoftBlink, kSadMotion,
     false},
    {kSleepyFrames, frameCount(kSleepyFrames), MimoFace::PlaybackMode::Once,
     kNoBlink,
     kSleepyMotion, false},
    {kDizzyFrames, frameCount(kDizzyFrames), MimoFace::PlaybackMode::Once,
     kNoBlink,
     kDizzyMotion, false},
    {kSkepticalFrames, frameCount(kSkepticalFrames), MimoFace::PlaybackMode::Once,
     kNoBlink, kIdleMotion, false},
    {kDeterminedFrames, frameCount(kDeterminedFrames),
     MimoFace::PlaybackMode::Once, kNoBlink, kIdleMotion, false},
    {kSheepishFrames, frameCount(kSheepishFrames), MimoFace::PlaybackMode::Once,
     kNoBlink, kIdleMotion, false},
    {kContentFrames, frameCount(kContentFrames), MimoFace::PlaybackMode::Once,
     kSoftBlink, kIdleMotion, false},
    {kPractiseWinkFrames, frameCount(kPractiseWinkFrames),
     MimoFace::PlaybackMode::Once, kNoBlink, kIdleMotion, false},
    {kGetComfortableFrames, frameCount(kGetComfortableFrames),
     MimoFace::PlaybackMode::Once, kNoBlink, kIdleMotion, false},
    {kCheckUnderneathFrames, frameCount(kCheckUnderneathFrames),
     MimoFace::PlaybackMode::Once, kNoBlink, kIdleMotion, false},
    {kMovingItchFrames, frameCount(kMovingItchFrames),
     MimoFace::PlaybackMode::Once, kNoBlink, kIdleMotion, false},
    {kPractiseWinkFrames, kFailedWinkFrameCount, MimoFace::PlaybackMode::Once,
     kNoBlink, kIdleMotion, false},
    {kWinkRetryFrames, frameCount(kWinkRetryFrames), MimoFace::PlaybackMode::Once,
     kNoBlink, kIdleMotion, false},
};

static_assert(sizeof(kExpressions) / sizeof(kExpressions[0]) ==
                  static_cast<size_t>(ExpressionId::Count),
              "Expression catalog must match ExpressionId");

constexpr bool isActivity(ExpressionId expression) {
    return expression >= ExpressionId::PractiseWink &&
           expression < ExpressionId::Count;
}

constexpr const char *kActivityNames[] = {
    "wink", "comfortable", "underneath", "itch", "failed wink", "wink retry",
};
static_assert(sizeof(kActivityNames) / sizeof(kActivityNames[0]) ==
                  static_cast<size_t>(ExpressionId::Count) -
                      static_cast<size_t>(ExpressionId::PractiseWink),
              "Activity names must match the activity clips");

const char *activityName(ExpressionId expression) {
    return kActivityNames[static_cast<size_t>(expression) -
                          static_cast<size_t>(ExpressionId::PractiseWink)];
}

// Sampling helpers build idle attention and continuous motion between frames.
float clamp01(float value) { return std::max(0.0f, std::min(1.0f, value)); }

float smootherStep(float value) {
    const float progress = clamp01(value);
    return progress * progress * progress *
           (progress * (progress * 6.0f - 15.0f) + 10.0f);
}

struct AttentionPose {
    float yaw;
    float pitch;
    float roll;
    float eyeX;
    float eyeY;
    uint16_t holdMs;
    uint16_t transitionMs;
};

struct ObservingSample {
    AttentionPose attention;
    float leftEyeWidthScale;
    float rightEyeWidthScale;
    float weight;
};

const AttentionPose kIdleAttention[] = {
    {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 4200, 620},
    {24.0f, -10.0f, 4.8f, 12.0f, -5.0f, 5200, 560},
    {-20.0f, 14.0f, -5.5f, -10.0f, 7.0f, 3600, 520},
    {11.0f, -16.0f, 2.2f, 6.0f, -8.0f, 4500, 500},
    {-27.0f, -4.0f, -4.0f, -12.0f, 1.0f, 5000, 640},
};

AttentionPose mixAttention(const AttentionPose &from, const AttentionPose &to,
                           float amount) {
    return {mimoMath::mix(from.yaw, to.yaw, amount),
            mimoMath::mix(from.pitch, to.pitch, amount),
            mimoMath::mix(from.roll, to.roll, amount),
            mimoMath::mix(from.eyeX, to.eyeX, amount),
            mimoMath::mix(from.eyeY, to.eyeY, amount),
            0,
            0};
}

ObservingSample sampleObserving(uint32_t elapsedMs, bool mirrored) {
    constexpr uint16_t kEyeLeadEndsMs = 170;
    constexpr uint16_t kHeadFollowEndsMs = 520;
    constexpr uint16_t kSettleStartsMs = 1300;
    constexpr uint16_t kSettleEndsMs = 1580;
    constexpr uint16_t kBlendInMs = 240;
    constexpr uint16_t kBlendOutStartsMs = 1850;

    const AttentionPose eyeLead = {-2.0f, -1.0f, -0.6f, -10.0f,
                                   -2.0f, 0,     0};
    const AttentionPose headFollow = {-12.0f, -5.0f, -3.0f, -8.0f,
                                      -3.0f,  0,     0};
    const AttentionPose settle = {-9.0f, -3.0f, -2.0f, -6.0f,
                                  -2.0f, 0,     0};
    constexpr float kLeadLeftWidth = 1.08f;
    constexpr float kLeadRightWidth = 0.96f;
    constexpr float kFollowLeftWidth = 1.06f;
    constexpr float kFollowRightWidth = 0.97f;
    constexpr float kSettleLeftWidth = 1.045f;
    constexpr float kSettleRightWidth = 0.985f;

    AttentionPose attention = eyeLead;
    float leftWidth = kLeadLeftWidth;
    float rightWidth = kLeadRightWidth;
    if (elapsedMs >= kEyeLeadEndsMs && elapsedMs < kHeadFollowEndsMs) {
        const float progress = smootherStep(
            (elapsedMs - kEyeLeadEndsMs) /
            static_cast<float>(kHeadFollowEndsMs - kEyeLeadEndsMs));
        attention = mixAttention(eyeLead, headFollow, progress);
        leftWidth =
            mimoMath::mix(kLeadLeftWidth, kFollowLeftWidth, progress);
        rightWidth =
            mimoMath::mix(kLeadRightWidth, kFollowRightWidth, progress);
    } else if (elapsedMs >= kHeadFollowEndsMs &&
               elapsedMs < kSettleStartsMs) {
        attention = headFollow;
        leftWidth = kFollowLeftWidth;
        rightWidth = kFollowRightWidth;
    } else if (elapsedMs >= kSettleStartsMs &&
               elapsedMs < kSettleEndsMs) {
        const float progress = smootherStep(
            (elapsedMs - kSettleStartsMs) /
            static_cast<float>(kSettleEndsMs - kSettleStartsMs));
        attention = mixAttention(headFollow, settle, progress);
        leftWidth =
            mimoMath::mix(kFollowLeftWidth, kSettleLeftWidth, progress);
        rightWidth =
            mimoMath::mix(kFollowRightWidth, kSettleRightWidth, progress);
    } else if (elapsedMs >= kSettleEndsMs) {
        attention = settle;
        leftWidth = kSettleLeftWidth;
        rightWidth = kSettleRightWidth;
    }

    const float blendIn = smootherStep(
        elapsedMs / static_cast<float>(kBlendInMs));
    float blendOut = 1.0f;
    if (elapsedMs > kBlendOutStartsMs) {
        blendOut = 1.0f - smootherStep(
                              (elapsedMs - kBlendOutStartsMs) /
                              static_cast<float>(kObservingDurationMs -
                                                 kBlendOutStartsMs));
    }

    if (mirrored) {
        attention.yaw = -attention.yaw;
        attention.roll = -attention.roll;
        attention.eyeX = -attention.eyeX;
        std::swap(leftWidth, rightWidth);
    }
    return {attention, leftWidth, rightWidth, blendIn * blendOut};
}

AttentionPose sampleIdleAttention(uint32_t nowMs) {
    uint32_t cycleMs = 0;
    for (const auto &pose : kIdleAttention) {
        cycleMs += pose.holdMs + pose.transitionMs;
    }
    uint32_t cursor = cycleMs == 0 ? 0 : nowMs % cycleMs;
    const size_t count = sizeof(kIdleAttention) / sizeof(kIdleAttention[0]);
    for (size_t index = 0; index < count; ++index) {
        const AttentionPose &pose = kIdleAttention[index];
        if (cursor < pose.holdMs)
            return pose;
        cursor -= pose.holdMs;
        if (cursor < pose.transitionMs) {
            const float progress = smootherStep(
                cursor /
                static_cast<float>(std::max<uint16_t>(1, pose.transitionMs)));
            return mixAttention(pose, kIdleAttention[(index + 1) % count],
                                progress);
        }
        cursor -= pose.transitionMs;
    }
    return kIdleAttention[0];
}

float attentionHash(uint32_t value, float seed) {
    const float raw = sinf(value * 127.1f + seed * 311.7f) * 43758.5453f;
    return (raw - floorf(raw)) * 2.0f - 1.0f;
}

float microSaccade(uint32_t nowMs, float seed) {
    constexpr uint32_t kIntervalMs = 1100;
    constexpr uint32_t kMoveMs = 145;
    const uint32_t step = nowMs / kIntervalMs;
    const uint32_t elapsed = nowMs % kIntervalMs;
    const float previous = step == 0 ? 0.0f : attentionHash(step - 1, seed);
    const float next = attentionHash(step, seed);
    const float progress =
        smootherStep(std::min(1.0f, elapsed / static_cast<float>(kMoveMs)));
    return mimoMath::mix(previous, next, progress);
}

float sampleOscillator(const MimoFace::Oscillator &oscillator, float time) {
    if (oscillator.amplitude == 0.0f || oscillator.angularFrequency == 0.0f) {
        return oscillator.offset;
    }
    return oscillator.offset +
           sinf(time * oscillator.angularFrequency + oscillator.phase) *
               oscillator.amplitude;
}

struct MotionSample {
    float faceX;
    float faceY;
    float eyeX;
    float eyeY;
    float scale;
};

MotionSample sampleMotion(const MimoFace::MotionProfile &profile, float time) {
    return {sampleOscillator(profile.faceX, time),
            sampleOscillator(profile.faceY, time),
            sampleOscillator(profile.eyeX, time),
            sampleOscillator(profile.eyeY, time),
            sampleOscillator(profile.scale, time)};
}

MotionSample mixMotion(const MotionSample &from, const MotionSample &to,
                       float amount) {
    return {mimoMath::mix(from.faceX, to.faceX, amount),
            mimoMath::mix(from.faceY, to.faceY, amount),
            mimoMath::mix(from.eyeX, to.eyeX, amount),
            mimoMath::mix(from.eyeY, to.eyeY, amount),
            mimoMath::mix(from.scale, to.scale, amount)};
}

// Apply head rotation to each eye before computing its display bounds.
void projectEyeOntoHead(MimoFace::EyePose &eye, float side, float headYaw,
                        float headPitch, float headRoll, float sinRoll,
                        float cosRoll) {
    const float yaw = mimoMath::clampSigned(headYaw / 35.0f);
    const float pitch = mimoMath::clampSigned(headPitch / 28.0f);
    const float horizontalCompression = 1.0f - fabsf(yaw) * 0.16f;
    const float depthScale =
        std::max(0.74f, 1.0f + side * yaw * 0.16f - fabsf(pitch) * 0.03f);

    eye.x = eye.x * horizontalCompression + yaw * 82.0f;
    eye.y += pitch * 62.0f;
    eye.width *= depthScale * (1.0f - fabsf(yaw) * 0.10f);
    eye.height *= depthScale * (1.0f - fabsf(pitch) * 0.05f);

    const float rotatedX = eye.x * cosRoll - eye.y * sinRoll;
    const float rotatedY = eye.x * sinRoll + eye.y * cosRoll;
    eye.x = rotatedX;
    eye.y = rotatedY;
    eye.angle += headRoll + yaw * 7.0f + side * yaw * 3.5f;
}

} // namespace

// Initialize the face timeline after the display has been configured.
bool MimoFace::begin() {
    ready_ = M5.Display.width() > 0 && M5.Display.height() > 0;
    targetExpression_ = ExpressionId::Idle;
    baseExpression_ = ExpressionId::Idle;
    browseExpression_ = ExpressionId::Idle;
    activePlaybackMode_ = spec(ExpressionId::Idle).defaultPlaybackMode;
    currentPose_ = spec(ExpressionId::Idle).keyframes[0].pose;
    fromPose_ = currentPose_;
    targetPose_ = currentPose_;
    const uint32_t nowMs = millis();
    drawFpsWindowStartMs_ = nowMs;
    drawFrameCount_ = 0;
    expressionStartedMs_ = nowMs;
    startKeyframe(0, nowMs);
    scheduleNextBlink(nowMs, true);
    forceRender_ = true;
    requiresFullClear_ = true;
    frameScheduled_ = false;
    interactionClockStarted_ = false;
    return ready_;
}

const MimoFace::ExpressionSpec &MimoFace::spec(ExpressionId expression) {
    const size_t index = std::min(static_cast<size_t>(expression),
                                  static_cast<size_t>(ExpressionId::Count) - 1);
    return kExpressions[index];
}

float MimoFace::ease(Easing easingMode, float progress) {
    const float value = clamp01(progress);
    // Both curves stay within their poses and stop with zero velocity.
    // Anticipation and recoil are authored poses, so squints cannot invert.
    if (easingMode == Easing::Brake) {
        const float inverse = 1.0f - value;
        return smootherStep(1.0f - inverse * inverse);
    }
    if (easingMode == Easing::Gather)
        return smootherStep(value * value);
    if (easingMode == Easing::Fall)
        return value * value;
    if (easingMode == Easing::Snappy) {
        const float inverse = 1.0f - value;
        return 1.0f - inverse * inverse * inverse;
    }
    return smootherStep(value);
}

MimoFace::EyePose MimoFace::interpolateEye(const EyePose &from,
                                           const EyePose &to, float amount) {
    return {mimoMath::mix(from.x, to.x, amount),
            mimoMath::mix(from.y, to.y, amount),
            mimoMath::mix(from.width, to.width, amount),
            mimoMath::mix(from.height, to.height, amount),
            mimoMath::mix(from.bend, to.bend, amount),
            mimoMath::mix(from.angle, to.angle, amount),
            mimoMath::mix(from.lid, to.lid, amount),
            mimoMath::mix(from.pupilX, to.pupilX, amount),
            mimoMath::mix(from.pupilY, to.pupilY, amount)};
}

MimoFace::Pose MimoFace::interpolate(const Pose &from, const Pose &to,
                                     float progress, Easing easingMode) {
    const float amount = ease(easingMode, progress);
    return {interpolateEye(from.leftEye, to.leftEye, amount),
            interpolateEye(from.rightEye, to.rightEye, amount),
            mimoMath::mix(from.faceScale, to.faceScale, amount),
            mimoMath::mix(from.faceX, to.faceX, amount),
            mimoMath::mix(from.faceY, to.faceY, amount),
            mimoMath::mix(from.headYaw, to.headYaw, amount),
            mimoMath::mix(from.headPitch, to.headPitch, amount),
            mimoMath::mix(from.headRoll, to.headRoll, amount)};
}

// Public playback methods choose the target expression and manage its return
// to the persistent base expression.
void MimoFace::show(ExpressionId expression, uint32_t nowMs, bool autoReturn,
                    uint16_t firstTransitionMs) {
    if (!ready_)
        return;

    browseExpression_ = expression;
    const ExpressionSpec &expressionSpec = spec(expression);
    if (expressionSpec.persistent &&
        (!autoReturn || expression == ExpressionId::Idle)) {
        baseExpression_ = expression;
        play(expression, nowMs, expressionSpec.defaultPlaybackMode, false,
             firstTransitionMs);
        return;
    }

    const PlaybackMode mode =
        autoReturn ? PlaybackMode::Once : expressionSpec.defaultPlaybackMode;
    play(expression, nowMs, mode, autoReturn, firstTransitionMs);
}

void MimoFace::play(ExpressionId expression, uint32_t nowMs, PlaybackMode mode,
                    bool returnToBase, uint16_t firstTransitionMs) {
    if (!ready_)
        return;

    if (isActivity(targetExpression_) && !playbackComplete_)
        Serial.printf("Activity interrupted: %s\n",
                      activityName(targetExpression_));

    // An input may interrupt between frames; start from the live pose.
    sampleCurrentPose(nowMs);

    // Explicit expression playback always takes precedence over the ambient
    // overlay, including a direct request to return to Idle.
    ambientScheduled_ = false;
    ambientPlaybackActive_ = false;
    observingActive_ = false;
    if (isActivity(expression)) {
        activityScheduled_ = false;
        if (expression == ExpressionId::PractiseWink ||
            expression == ExpressionId::WinkRetry)
            winkRetryPending_ = false;
        Serial.printf("Activity started: %s\n", activityName(expression));
    }
    // Returning to the resting face is part of the preceding performance.
    if (expression != ExpressionId::Idle && !isActivity(expression))
        lastPlayedExpression_ = expression;
    targetExpression_ = expression;
    // show() keeps persistent expressions active, while direct play() callers
    // may deliberately request one cycle followed by the base expression.
    returnToBase_ = returnToBase;
    activePlaybackMode_ = returnToBase_ ? PlaybackMode::Once : mode;
    playbackDirection_ = 1;
    playbackComplete_ = false;
    expressionStartedMs_ = nowMs;
    const ExpressionSpec &expressionSpec = spec(expression);
    const uint16_t entryMs = firstTransitionMs ? firstTransitionMs :
        std::max(kExpressionEntryMs, expressionSpec.keyframes[0].transitionMs);
    scheduleNextBlink(nowMs, true);
    startKeyframe(0, nowMs, entryMs);
    if (previousLeftBounds_.valid) {
        outgoing_ = displayed_;
        handoffMs_ = entryMs;
        // The renderer blends to the composed first drawing. Applying the
        // keyframe easing too would ease this same transition twice.
        fromPose_ = targetPose_;
    } else {
        handoffMs_ = 0;
    }
    forceRender_ = true;
}

void MimoFace::startKeyframe(uint8_t index, uint32_t nowMs,
                             uint16_t transitionOverrideMs) {
    const ExpressionSpec &expression = spec(targetExpression_);
    activeKeyframeIndex_ =
        std::min<uint8_t>(index, expression.keyframeCount - 1);
    const Keyframe &keyframe = expression.keyframes[activeKeyframeIndex_];
    fromPose_ = currentPose_;
    targetPose_ = keyframe.pose;
    transitionStartedMs_ = nowMs;
    transitionDurationMs_ = transitionOverrideMs == 0 ? keyframe.transitionMs
                                                      : transitionOverrideMs;
    transitionEasing_ = keyframe.easing;
}

void MimoFace::sampleCurrentPose(uint32_t nowMs) {
    const uint32_t elapsed = nowMs - transitionStartedMs_;
    if (transitionDurationMs_ > 0 && elapsed < transitionDurationMs_) {
        currentPose_ =
            interpolate(fromPose_, targetPose_,
                        elapsed / static_cast<float>(transitionDurationMs_),
                        transitionEasing_);
    } else {
        currentPose_ = targetPose_;
    }
}

uint32_t MimoFace::currentKeyframeEndsAt() const {
    const Keyframe &keyframe =
        spec(targetExpression_).keyframes[activeKeyframeIndex_];
    return transitionStartedMs_ + transitionDurationMs_ + keyframe.holdMs;
}

uint32_t MimoFace::remainingPlaybackMs(uint32_t nowMs) const {
    // Keyframes start when update() advances them, so use the current start
    // time instead of predicting the entire playback at its initial request.
    int32_t remainingMs =
        static_cast<int32_t>(currentKeyframeEndsAt() - nowMs);
    remainingMs = std::max<int32_t>(0, remainingMs);
    const ExpressionSpec &expression = spec(targetExpression_);
    for (uint8_t index = activeKeyframeIndex_ + 1;
         index < expression.keyframeCount; ++index) {
        const Keyframe &keyframe = expression.keyframes[index];
        remainingMs += keyframe.transitionMs + keyframe.holdMs;
    }
    return static_cast<uint32_t>(remainingMs);
}

void MimoFace::advanceTimeline(uint32_t nowMs) {
    if (playbackComplete_)
        return;

    const ExpressionSpec &expression = spec(targetExpression_);
    if (!mimoMath::deadlineReached(nowMs, currentKeyframeEndsAt()))
        return;

    const int nextIndex =
        static_cast<int>(activeKeyframeIndex_) + playbackDirection_;
    if (nextIndex >= 0 && nextIndex < expression.keyframeCount) {
        startKeyframe(static_cast<uint8_t>(nextIndex), nowMs);
        return;
    }

    if (activePlaybackMode_ == PlaybackMode::Loop) {
        playbackDirection_ = 1;
        startKeyframe(0, nowMs);
    } else if (activePlaybackMode_ == PlaybackMode::PingPong &&
               expression.keyframeCount > 1) {
        playbackDirection_ = -playbackDirection_;
        const int reflectedIndex =
            static_cast<int>(activeKeyframeIndex_) + playbackDirection_;
        startKeyframe(static_cast<uint8_t>(reflectedIndex), nowMs);
    } else {
        completePlayback(nowMs);
    }
}

void MimoFace::completePlayback(uint32_t nowMs) {
    playbackComplete_ = true;
    if (isActivity(targetExpression_))
        Serial.printf("Activity completed: %s\n",
                      activityName(targetExpression_));
    if (targetExpression_ == ExpressionId::FailedWink) {
        winkRetryPending_ = true;
        winkRetryAtMs_ = nowMs + random(kWinkRetryMinMs, kWinkRetryMaxMs + 1);
    }
    if (returnToBase_) {
        play(baseExpression_, nowMs, spec(baseExpression_).defaultPlaybackMode,
             false);
    }
}

ExpressionId MimoFace::adjacentExpression(int8_t direction) const {
    int index = static_cast<int>(browseExpression_) + (direction < 0 ? -1 : 1);
    const int lastBrowsableExpression =
        static_cast<int>(ExpressionId::PractiseWink) - 1;
    if (index > lastBrowsableExpression)
        index = 1;
    if (index <= 0)
        index = lastBrowsableExpression;
    return static_cast<ExpressionId>(index);
}

bool MimoFace::showFromCommand(const String &rawCommand, uint32_t nowMs) {
    if (!ready_)
        return false;

    String command = rawCommand;
    command.trim();
    command.toLowerCase();

    PlaybackMode requestedMode = PlaybackMode::Once;
    bool hasPlaybackOverride = false;
    if (command.startsWith("loop ")) {
        requestedMode = PlaybackMode::Loop;
        hasPlaybackOverride = true;
        command.remove(0, 5);
        command.trim();
    } else if (command.startsWith("pingpong ")) {
        requestedMode = PlaybackMode::PingPong;
        hasPlaybackOverride = true;
        command.remove(0, 9);
        command.trim();
    } else if (command.startsWith("once ")) {
        requestedMode = PlaybackMode::Once;
        hasPlaybackOverride = true;
        command.remove(0, 5);
        command.trim();
    }

    if (command.startsWith("activity ")) {
        if (hasPlaybackOverride)
            return false;
        command.remove(0, 9);
        command.trim();
        for (size_t i = 0; i < sizeof(kActivityNames) / sizeof(kActivityNames[0]);
             ++i) {
            if (command == kActivityNames[i]) {
                const auto activity = static_cast<ExpressionId>(
                    static_cast<size_t>(ExpressionId::PractiseWink) + i);
                play(activity, nowMs, PlaybackMode::Once, true);
                return true;
            }
        }
        return false;
    }

    ExpressionId expression = ExpressionId::Idle;
    if (command == "idle" || command == "neutral") {
        expression = ExpressionId::Idle;
    } else if (command == "listening" || command == "listen") {
        expression = ExpressionId::Listening;
    } else if (command == "thinking" || command == "think") {
        expression = ExpressionId::Thinking;
    } else if (command == "happy" || command == "smile") {
        expression = ExpressionId::Happy;
    } else if (command == "excited" || command == "excite") {
        expression = ExpressionId::Excited;
    } else if (command == "curious" || command == "curiosity") {
        expression = ExpressionId::Curious;
    } else if (command == "confused" || command == "confuse") {
        expression = ExpressionId::Confused;
    } else if (command == "angry") {
        expression = ExpressionId::Angry;
    } else if (command == "surprised" || command == "surprise") {
        expression = ExpressionId::Surprised;
    } else if (command == "sad") {
        expression = ExpressionId::Sad;
    } else if (command == "sleepy" || command == "sleep") {
        expression = ExpressionId::Sleepy;
    } else if (command == "dizzy") {
        expression = ExpressionId::Dizzy;
    } else if (command == "skeptical") {
        expression = ExpressionId::Skeptical;
    } else if (command == "determined") {
        expression = ExpressionId::Determined;
    } else if (command == "sheepish") {
        expression = ExpressionId::Sheepish;
    } else if (command == "content") {
        expression = ExpressionId::Content;
    } else {
        return false;
    }

    if (hasPlaybackOverride) {
        play(expression, nowMs, requestedMode, false);
    } else {
        show(expression, nowMs, !spec(expression).persistent);
    }
    return true;
}

// Input targets are smoothed in updateInteraction() rather than moving the
// visible face directly when a sensor delivers a new sample.
void MimoFace::setTouchTarget(int16_t screenX, int16_t screenY) {
    if (!ready_)
        return;
    const float halfWidth = std::max(1.0f, M5.Display.width() * 0.5f);
    const float halfHeight = std::max(1.0f, M5.Display.height() * 0.5f);
    const float normalizedX =
        mimoMath::clampSigned((screenX - halfWidth) / halfWidth);
    const float normalizedY =
        mimoMath::clampSigned((screenY - halfHeight) / halfHeight);
    touchTargetX_ = normalizedX * kTouchTravelX;
    touchTargetY_ = normalizedY * kTouchTravelY;
    touchActive_ = true;
}

void MimoFace::releaseTouch() { touchActive_ = false; }

void MimoFace::setSwipeOffset(float screenDeltaX, float screenDeltaY,
                              int8_t previewDirection) {
    swipeActive_ = true;
    swipeTargetX_ = std::max(-130.0f, std::min(130.0f, screenDeltaX * 0.96f));
    swipeTargetY_ = std::max(-115.0f, std::min(115.0f, screenDeltaY * 0.90f));
    swipePreviewTarget_ =
        previewDirection == 0
            ? 0.0f
            : std::min(0.34f, fabsf(screenDeltaX) /
                                    mimoConfig::kGestureCommitPx * 0.34f);
    swipePreviewDirection_ = previewDirection;
}

void MimoFace::releaseSwipe() {
    swipeActive_ = false;
    swipeTargetX_ = 0.0f;
    swipeTargetY_ = 0.0f;
    swipePreviewTarget_ = 0.0f;
}

void MimoFace::commitSwipe(int8_t direction, uint32_t nowMs,
                           uint16_t firstTransitionMs) {
    if (!ready_ || direction == 0)
        return;

    const ExpressionId target = adjacentExpression(direction);
    // Keep the swipe offset active after the expression changes. The same
    // finger may continue moving, so the new face must remain attached to it
    // until releaseSwipe() is called on finger-up.
    swipePreviewAmount_ = 0.0f;
    swipePreviewTarget_ = 0.0f;
    swipePreviewDirection_ = 0;
    show(target, nowMs, true, firstTransitionMs);
}

void MimoFace::setTiltTarget(float normalizedX, float normalizedY,
                             float motionLeadX, float motionLeadY) {
    tiltTargetX_ = mimoMath::clampSigned(normalizedX) * kTiltTravelX;
    tiltTargetY_ = mimoMath::clampSigned(normalizedY) * kTiltTravelY;
    tiltLeadTargetX_ =
        mimoMath::clampSigned(motionLeadX) * kTiltLeadTravelX;
    tiltLeadTargetY_ =
        mimoMath::clampSigned(motionLeadY) * kTiltLeadTravelY;
}

void MimoFace::setShakeTarget(float normalizedX, float normalizedY,
                              float intensity) {
    shakeIntensityTarget_ = clamp01(intensity);
    shakeTargetX_ = mimoMath::clampSigned(normalizedX) *
                    kShakeTravelX * shakeIntensityTarget_;
    shakeTargetY_ = mimoMath::clampSigned(normalizedY) *
                    kShakeTravelY * shakeIntensityTarget_;
}

void MimoFace::reactToPowerConnection(uint32_t nowMs) {
    if (!ready_)
        return;
    if (isActivity(targetExpression_))
        play(baseExpression_, nowMs, spec(baseExpression_).defaultPlaybackMode,
             false);
    chargingAnimationStartedMs_ = nowMs;
    chargingAnimationActive_ = true;
    ambientScheduled_ = false;
    observingActive_ = false;
    forceRender_ = true;
}

// The expression timeline keeps running beneath the reaction. Blend back to
// its live pose so a loop or gesture can continue from its current frame.
MimoFace::Pose MimoFace::chargingPose(const Pose &underlying, uint32_t nowMs) {
    uint32_t elapsed = nowMs - chargingAnimationStartedMs_;
    const Pose *from = &underlying;
    for (const Keyframe &frame : kPlugInFrames) {
        if (elapsed < frame.transitionMs)
            return interpolate(*from, frame.pose,
                               elapsed / static_cast<float>(frame.transitionMs),
                               frame.easing);
        elapsed -= frame.transitionMs;
        if (elapsed < frame.holdMs)
            return frame.pose;
        elapsed -= frame.holdMs;
        from = &frame.pose;
    }
    if (elapsed < kPlugInReleaseMs)
        return interpolate(*from, underlying,
                           elapsed / static_cast<float>(kPlugInReleaseMs),
                           Easing::Smooth);
    chargingAnimationActive_ = false;
    return underlying;
}

// Blend touch, motion, shake, and swipe into one spring-driven pose offset.
void MimoFace::updateInteraction(uint32_t nowMs) {
    if (!interactionClockStarted_) {
        lastInteractionUpdateMs_ = nowMs;
        interactionClockStarted_ = true;
        return;
    }

    const float elapsedSeconds = std::min(
        0.033f, std::max(0.001f, (nowMs - lastInteractionUpdateMs_) / 1000.0f));
    lastInteractionUpdateMs_ = nowMs;

    const float targetX =
        touchActive_ ? touchTargetX_ : tiltTargetX_ + tiltLeadTargetX_;
    const float targetY =
        touchActive_ ? touchTargetY_ : tiltTargetY_ + tiltLeadTargetY_;
    // A damped spring gives direct tracking while pressed and a short, visible
    // rebound when the finger leaves the glass. The values are in design space,
    // so the same feel is retained if the display resolution changes.
    const float stiffness = touchActive_ ? 150.0f : 185.0f;
    const float damping = touchActive_ ? 21.0f : 25.5f;
    mimoMath::updateSpringAxis(targetX, stiffness, damping, elapsedSeconds,
                               interactionX_, interactionVelocityX_);
    mimoMath::updateSpringAxis(targetY, stiffness, damping, elapsedSeconds,
                               interactionY_, interactionVelocityY_);

    // High-pass IMU acceleration drives a faster spring than ordinary tilt.
    // The small overshoot is intentional: the face appears to have mass instead
    // of merely copying the device position at the instant a shake begins.
    constexpr float kShakeStiffness = 235.0f;
    constexpr float kShakeDamping = 18.0f;
    mimoMath::updateSpringAxis(shakeTargetX_, kShakeStiffness, kShakeDamping,
                               elapsedSeconds, shakeOffsetX_, shakeVelocityX_);
    mimoMath::updateSpringAxis(shakeTargetY_, kShakeStiffness, kShakeDamping,
                               elapsedSeconds, shakeOffsetY_, shakeVelocityY_);
    shakeIntensity_ += (shakeIntensityTarget_ - shakeIntensity_) *
                       std::min(1.0f, elapsedSeconds * 13.0f);

    const float normalizedX = touchActive_ ? touchTargetX_ / kTouchTravelX
                                           : tiltTargetX_ / kTiltTravelX;
    const float normalizedY = touchActive_ ? touchTargetY_ / kTouchTravelY
                                           : tiltTargetY_ / kTiltTravelY;
    const float targetYaw = normalizedX * (touchActive_ ? 32.0f : 21.0f);
    const float targetPitch = normalizedY * (touchActive_ ? 24.0f : 16.0f);
    const float targetRoll = -normalizedX * (touchActive_ ? 7.0f : 4.0f);
    const float headStiffness = touchActive_ ? 46.0f : 15.0f;
    const float headDamping = touchActive_ ? 11.5f : 7.0f;

    mimoMath::updateSpringAxis(targetYaw, headStiffness, headDamping,
                               elapsedSeconds, headYaw_, headYawVelocity_);
    mimoMath::updateSpringAxis(targetPitch, headStiffness, headDamping,
                               elapsedSeconds, headPitch_, headPitchVelocity_);
    mimoMath::updateSpringAxis(targetRoll, headStiffness, headDamping,
                               elapsedSeconds, headRoll_, headRollVelocity_);

    if (swipeActive_) {
        swipeVelocityX_ =
            std::max(-900.0f, std::min(900.0f, (swipeTargetX_ - swipeOffsetX_) /
                                                   elapsedSeconds));
        swipeVelocityY_ =
            std::max(-900.0f, std::min(900.0f, (swipeTargetY_ - swipeOffsetY_) /
                                                   elapsedSeconds));
        swipeOffsetX_ = swipeTargetX_;
        swipeOffsetY_ = swipeTargetY_;
        swipePreviewAmount_ = swipePreviewTarget_;
    } else {
        constexpr float kSwipeReturnStiffness = 190.0f;
        constexpr float kSwipeReturnDamping = 24.0f;
        mimoMath::updateSpringAxis(swipeTargetX_, kSwipeReturnStiffness,
                                   kSwipeReturnDamping, elapsedSeconds,
                                   swipeOffsetX_, swipeVelocityX_);
        mimoMath::updateSpringAxis(swipeTargetY_, kSwipeReturnStiffness,
                                   kSwipeReturnDamping, elapsedSeconds,
                                   swipeOffsetY_, swipeVelocityY_);
        swipePreviewAmount_ += (swipePreviewTarget_ - swipePreviewAmount_) *
                               std::min(1.0f, elapsedSeconds * 18.0f);
        if (swipePreviewAmount_ < 0.005f)
            swipePreviewDirection_ = 0;
    }

    const float tiltMagnitude = std::min(
        1.0f, sqrtf(normalizedX * normalizedX + normalizedY * normalizedY));
    const float tiltControl = clamp01((tiltMagnitude - 0.06f) / 0.40f);
    const float attentionTarget =
        touchActive_ ? 0.08f : 1.0f - tiltControl * 0.90f;
    attentionWeight_ +=
        (attentionTarget - attentionWeight_) *
        std::min(1.0f, elapsedSeconds * (touchActive_ ? 8.0f : 3.5f));

}

// Blinks and occasional idle actions add life without requiring user input.
void MimoFace::scheduleNextBlink(uint32_t nowMs, bool useInitialDelay) {
    const BlinkSettings &blink = spec(targetExpression_).blink;
    blinkActive_ = false;
    secondBlinkPending_ = false;
    secondBlinkInProgress_ = false;
    if (!blink.enabled) {
        return;
    }

    const bool idle = targetExpression_ == ExpressionId::Idle;
    secondBlinkPending_ = idle && random(100) < kDoubleBlinkPercent;

    uint32_t delayMs = blink.initialDelayMs;
    if (idle || !useInitialDelay) {
        const uint16_t minimum = useInitialDelay ? blink.initialDelayMs
                                                 : blink.minIntervalMs;
        delayMs = random(minimum, blink.maxIntervalMs + 1);
    }
    nextBlinkAtMs_ = nowMs + delayMs;
}

float MimoFace::blinkScale(uint32_t nowMs) {
    const BlinkSettings &blink = spec(targetExpression_).blink;
    if (!blink.enabled)
        return 1.0f;

    if (!blinkActive_ &&
        mimoMath::deadlineReached(nowMs, nextBlinkAtMs_)) {
        blinkStartedMs_ = nowMs;
        blinkActive_ = true;
    }
    if (!blinkActive_)
        return 1.0f;

    const uint32_t elapsed = nowMs - blinkStartedMs_;
    const uint32_t durationMs = blink.closeMs + blink.openMs;
    if (durationMs == 0 || elapsed >= durationMs) {
        if (secondBlinkPending_) {
            blinkActive_ = false;
            secondBlinkPending_ = false;
            secondBlinkInProgress_ = true;
            nextBlinkAtMs_ = nowMs + random(95, 166);
        } else {
            scheduleNextBlink(nowMs, false);
        }
        return 1.0f;
    }
    constexpr float kClosedScale = 0.08f;
    if (elapsed < blink.closeMs) {
        const float progress = smootherStep(
            elapsed / static_cast<float>(std::max<uint16_t>(1, blink.closeMs)));
        return 1.0f + (kClosedScale - 1.0f) * progress;
    }
    const float progress =
        smootherStep((elapsed - blink.closeMs) /
                     static_cast<float>(std::max<uint16_t>(1, blink.openMs)));
    return kClosedScale + (1.0f - kClosedScale) * progress;
}

bool MimoFace::hasActiveAmbientInteraction() const {
    // A held tilt and ordinary backpack sway may steer the gaze without
    // suppressing the entire repertoire. Touch and strong shakes take over.
    return touchActive_ || swipeActive_ || shakeIntensityTarget_ > 0.35f;
}

void MimoFace::startAmbientAction(uint32_t nowMs) {
    ambientScheduled_ = false;
    if (winkRetryPending_ && mimoMath::deadlineReached(nowMs, winkRetryAtMs_)) {
        play(ExpressionId::WinkRetry, nowMs, PlaybackMode::Once, true,
             kAmbientEntryMs);
        return;
    }
    if (mimoMath::deadlineReached(nowMs, nextActivityAtMs_)) {
        lastActivityIndex_ = activitySelection_.next(
            lastActivityIndex_, [](uint8_t limit) {
                return static_cast<uint8_t>(random(limit));
            });
        auto activity = static_cast<ExpressionId>(
            static_cast<uint8_t>(ExpressionId::PractiseWink) +
            lastActivityIndex_);
        if (activity == ExpressionId::PractiseWink && random(2) == 0)
            activity = ExpressionId::FailedWink;
        play(activity, nowMs, PlaybackMode::Once, true, kAmbientEntryMs);
        return;
    }

    uint8_t excluded = kAmbientChoiceCount;
    for (uint8_t i = 0; i < kAmbientChoiceCount; ++i) {
        if (kIdleChoices[i] == lastPlayedExpression_) excluded = i;
    }
    const uint8_t index = ambientSelection_.next(excluded, [](uint8_t limit) {
        return static_cast<uint8_t>(random(limit));
    });
    const ExpressionId choice = kIdleChoices[index];
    if (choice == ExpressionId::Idle) {
        lastPlayedExpression_ = choice;
        observingMirrored_ = !observingMirrored_;
        observingStartedMs_ = nowMs;
        observingActive_ = true;
        return;
    }
    play(choice, nowMs, PlaybackMode::Once, true, kAmbientEntryMs);
    ambientPlaybackActive_ = true;
}

// Drawing helpers rasterize eyes and status without owning the expression
// timeline. render() clears old regions, or all pixels on the first frame.
bool MimoFace::drawEye(const EyePose &eye, float centerX, float centerY,
                       float blink, int8_t side, uint32_t nowMs,
                       float dizzyStrength, bool physicalCopy) {
    const DirtyRect bounds = eyeBounds(eye, centerX, centerY, blink);
    if (bounds.width == 0 || bounds.height == 0)
        return false;
    const size_t pixelCount =
        static_cast<size_t>(bounds.width) * bounds.height;
    if (pixelCount > eyePixelCapacity_) {
        const size_t byteCount = pixelCount * sizeof(uint16_t);
        uint16_t *pixels = static_cast<uint16_t *>(heap_caps_malloc(
            byteCount, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
        if (!pixels)
            pixels = static_cast<uint16_t *>(
                heap_caps_malloc(byteCount, MALLOC_CAP_8BIT));
        if (pixels) {
            eyePixels_.reset(pixels);
            eyePixelCapacity_ = pixelCount;
        }
    }
    const bool buffered = bounds.width > 0 && bounds.height > 0 &&
                          pixelCount <= eyePixelCapacity_;
    if (buffered)
        memset(eyePixels_.get(), 0, pixelCount * sizeof(uint16_t));
    else if (physicalCopy)
        M5.Display.setRotation(2);

    const float cx = centerX + eye.x;
    const float cy = centerY + eye.y;
    const float rx = std::max(2.0f, eye.width * 0.5f);
    const float ry = std::max(1.5f, eye.height * blink * 0.5f);
    // Shear the oval and bend its spine. Both terms also move the pupil,
    // keeping the iris attached as an open eye folds into a crescent.
    const float slope = sinf(eye.angle * kPi / 180.0f);
    const float bend = eye.bend - (1.0f - blink) * rx * 0.32f;
    const float pupilX = eye.pupilX * 0.46f;
    const float pupilY = eye.pupilY * 0.48f;
    const float pupilRadius = 0.50f * clamp01((ry / rx - 0.25f) * 2.4f);
    const float lid = clamp01(eye.lid);
    const int first = static_cast<int>(ceilf(cx - rx));
    const int last = static_cast<int>(floorf(cx + rx));
    for (int x = first; x <= last; ++x) {
        if (buffered && (x < bounds.x || x >= bounds.x + bounds.width))
            continue;
        const float u = (x - cx) / rx;
        const float arc = sqrtf(std::max(0.0f, 1.0f - u * u));
        const float spine = cy + slope * (x - cx) + bend * (u * u - 0.4f);
        const float top = spine + ry * std::max(-arc, -1.0f + lid *
                                               (1.9f - 0.32f * u * u));
        const float bottom = spine + ry * arc;
        const int y0 = static_cast<int>(ceilf(top));
        const int y1 = static_cast<int>(floorf(bottom));
        if (y1 < y0)
            continue;
        if (buffered) {
            const int clippedTop = std::max(y0, static_cast<int>(bounds.y));
            const int clippedBottom =
                std::min(y1, static_cast<int>(bounds.y + bounds.height - 1));
            if (clippedTop <= clippedBottom) {
                const int pixelX = physicalCopy
                                       ? bounds.width - 1 - (x - bounds.x)
                                       : x - bounds.x;
                const int pixelY = physicalCopy
                                       ? bounds.height - 1 -
                                             (clippedTop - bounds.y)
                                       : clippedTop - bounds.y;
                uint16_t *pixel = eyePixels_.get() +
                    static_cast<size_t>(pixelY) * bounds.width + pixelX;
                const int step = physicalCopy ? -bounds.width : bounds.width;
                for (int y = clippedTop; y <= clippedBottom; ++y) {
                    *pixel = kEyeColor;
                    if (y != clippedBottom)
                        pixel += step;
                }
            }
        } else {
            M5.Display.writeFastVLine(x, y0, y1 - y0 + 1, kEyeColor);
        }
        const float dx = u - pupilX;
        if (fabsf(dx) < pupilRadius) {
            const float chord = sqrtf(pupilRadius * pupilRadius - dx * dx);
            const int darkTop = std::max(y0, static_cast<int>(
                ceilf(spine + (pupilY - chord) * ry)));
            const int darkBottom = std::min(y1, static_cast<int>(
                floorf(spine + (pupilY + chord) * ry)));
            if (darkTop <= darkBottom) {
                if (buffered) {
                    const int clippedTop =
                        std::max(darkTop, static_cast<int>(bounds.y));
                    const int clippedBottom = std::min(
                        darkBottom,
                        static_cast<int>(bounds.y + bounds.height - 1));
                    if (clippedTop <= clippedBottom) {
                        const int pixelX = physicalCopy
                                               ? bounds.width - 1 -
                                                     (x - bounds.x)
                                               : x - bounds.x;
                        const int pixelY = physicalCopy
                                               ? bounds.height - 1 -
                                                     (clippedTop - bounds.y)
                                               : clippedTop - bounds.y;
                        uint16_t *pixel = eyePixels_.get() +
                            static_cast<size_t>(pixelY) * bounds.width +
                            pixelX;
                        const int step =
                            physicalCopy ? -bounds.width : bounds.width;
                        for (int y = clippedTop; y <= clippedBottom; ++y) {
                            *pixel = kBackground;
                            if (y != clippedBottom)
                                pixel += step;
                        }
                    }
                } else {
                    M5.Display.writeFastVLine(x, darkTop,
                                              darkBottom - darkTop + 1,
                                              kBackground);
                }
            }
        }
    }
    if (buffered) {
        if (dizzyStrength > 0)
            drawDizzyEyePattern(eye, centerX, centerY, side, nowMs,
                                dizzyStrength, &bounds, physicalCopy);
        const int pushX = physicalCopy
                              ? M5.Display.width() - bounds.x - bounds.width
                              : bounds.x;
        const int pushY = physicalCopy
                              ? M5.Display.height() - bounds.y - bounds.height
                              : bounds.y;
        M5.Display.pushImage(pushX, pushY, bounds.width, bounds.height,
                             eyePixels_.get());
    } else {
        if (physicalCopy)
            M5.Display.setRotation(0);
    }
    return buffered;
}

void MimoFace::fillCircleInEyeBuffer(const DirtyRect &bounds, int centerX,
                                     int centerY, int radius, uint16_t color,
                                     bool physicalCopy) {
    const int firstY = std::max<int>(bounds.y, centerY - radius);
    const int lastY = std::min<int>(bounds.y + bounds.height - 1,
                                    centerY + radius);
    for (int y = firstY; y <= lastY; ++y) {
        const int offsetY = y - centerY;
        const int halfWidth = static_cast<int>(sqrtf(
            static_cast<float>(radius * radius - offsetY * offsetY)));
        const int firstX = std::max<int>(bounds.x, centerX - halfWidth);
        const int lastX = std::min<int>(bounds.x + bounds.width - 1,
                                        centerX + halfWidth);
        if (firstX > lastX)
            continue;
        const int pixelY = physicalCopy
                               ? bounds.height - 1 - (y - bounds.y)
                               : y - bounds.y;
        const int pixelX = physicalCopy
                               ? bounds.width - 1 - (lastX - bounds.x)
                               : firstX - bounds.x;
        uint16_t *row = eyePixels_.get() +
            static_cast<size_t>(pixelY) * bounds.width + pixelX;
        std::fill_n(row, lastX - firstX + 1, color);
    }
}

void MimoFace::drawDizzyEyePattern(const EyePose &eye, float centerX,
                                   float centerY, int8_t side, uint32_t nowMs,
                                   float strength,
                                   const DirtyRect *bufferBounds,
                                   bool physicalCopy) {
    const float eyeX = centerX + eye.x;
    const float eyeY = centerY + eye.y;
    const float radius = std::min(eye.width, eye.height) * 0.5f * strength;
    if (radius < 8.0f)
        return;

    // Alternating black and white discs create concentric bands. Each smaller
    // disc has a slightly different orbit, turning regular rings into an
    // off-centre vortex that remains readable on a pure-black background.
    const float time = nowMs / 1000.0f;
    const float phase =
        time * (3.0f + shakeIntensity_ * 1.8f) + (side > 0 ? kPi : 0.0f);
    constexpr float kRadiusScale[] = {0.74f, 0.58f, 0.43f, 0.29f, 0.14f};
    constexpr uint16_t kColors[] = {kBackground, kEyeColor, kBackground,
                                    kEyeColor, kBackground};

    for (uint8_t index = 0; index < 5; ++index) {
        const float orbit = radius * (0.025f + index * 0.014f);
        const float layerPhase = phase + index * 0.82f;
        const int layerX = lroundf(eyeX + cosf(layerPhase) * orbit);
        const int layerY = lroundf(eyeY + sinf(layerPhase) * orbit);
        const int layerRadius = std::max(
            2, static_cast<int>(lroundf(radius * kRadiusScale[index])));
        if (bufferBounds) {
            fillCircleInEyeBuffer(*bufferBounds, layerX, layerY,
                                  layerRadius + 1, kEyeEdgeColor,
                                  physicalCopy);
            fillCircleInEyeBuffer(*bufferBounds, layerX, layerY,
                                  layerRadius, kColors[index], physicalCopy);
        } else {
            M5.Display.fillCircle(layerX, layerY, layerRadius + 1,
                                  kEyeEdgeColor);
            M5.Display.fillCircle(layerX, layerY, layerRadius,
                                  kColors[index]);
        }
    }
}

void MimoFace::drawDizzyLightning(const EyePose &eye, float centerX,
                                  float centerY, int8_t side) {
    const float eyeX = centerX + eye.x;
    const float eyeY = centerY + eye.y;
    const float radius = std::max(eye.width, eye.height) * 0.5f;
    const int direction = side < 0 ? -1 : 1;
    const int x0 = lroundf(eyeX + direction * radius * 0.72f);
    const int y0 = lroundf(eyeY - radius * 0.48f);
    const int x1 = x0 + direction * 9;
    const int y1 = y0 - 8;
    const int x2 = x1 - direction * 4;
    const int y2 = y1 - 9;
    const int x3 = x2 + direction * 11;
    const int y3 = y2 - 9;

    const auto drawBoltSegment = [](int startX, int startY, int endX,
                                    int endY) {
        M5.Display.drawLine(startX - 1, startY, endX - 1, endY, kEyeEdgeColor);
        M5.Display.drawLine(startX + 1, startY, endX + 1, endY, kEyeEdgeColor);
        M5.Display.drawLine(startX, startY, endX, endY, kEyeColor);
    };
    drawBoltSegment(x0, y0, x1, y1);
    drawBoltSegment(x1, y1, x2, y2);
    drawBoltSegment(x2, y2, x3, y3);
}

MimoFace::DirtyRect MimoFace::eyeBounds(const EyePose &eye, float centerX,
                                        float centerY, float blink) const {
    const float eyeX = centerX + eye.x;
    const float eyeY = centerY + eye.y;
    const float halfWidth = std::max(2.0f, eye.width * 0.5f);
    const float bend = eye.bend - (1.0f - blink) * halfWidth * 0.32f;
    const float halfHeight = std::max(1.5f, eye.height * blink * 0.5f) +
        fabsf(sinf(eye.angle * kPi / 180.0f)) * halfWidth + fabsf(bend);
    constexpr int kPadding = 4;
    const int left =
        std::max(0, static_cast<int>(floorf(eyeX - halfWidth)) - kPadding);
    const int top =
        std::max(0, static_cast<int>(floorf(eyeY - halfHeight)) - kPadding);
    const int right =
        std::min(M5.Display.width(),
                 static_cast<int>(ceilf(eyeX + halfWidth)) + kPadding);
    const int bottom =
        std::min(M5.Display.height(),
                 static_cast<int>(ceilf(eyeY + halfHeight)) + kPadding);
    return {static_cast<int16_t>(left), static_cast<int16_t>(top),
            static_cast<int16_t>(std::max(0, right - left)),
            static_cast<int16_t>(std::max(0, bottom - top)), true};
}

void MimoFace::clearDirtyRect(const DirtyRect &rect) {
    if (!rect.valid || rect.width <= 0 || rect.height <= 0)
        return;
    M5.Display.writeFillRect(rect.x, rect.y, rect.width, rect.height,
                             kBackground);
}

void MimoFace::clearUncoveredPrevious(const DirtyRect &previous,
                                      const DirtyRect &current) {
    if (!previous.valid || previous.width <= 0 || previous.height <= 0)
        return;
    if (!current.valid || current.width <= 0 || current.height <= 0) {
        clearDirtyRect(previous);
        return;
    }

    const int left = std::max<int>(previous.x, current.x);
    const int top = std::max<int>(previous.y, current.y);
    const int right = std::min<int>(previous.x + previous.width,
                                    current.x + current.width);
    const int bottom = std::min<int>(previous.y + previous.height,
                                     current.y + current.height);
    if (left >= right || top >= bottom) {
        clearDirtyRect(previous);
        return;
    }

    clearDirtyRect({previous.x, previous.y, previous.width,
                    static_cast<int16_t>(top - previous.y), true});
    clearDirtyRect({previous.x, static_cast<int16_t>(bottom), previous.width,
                    static_cast<int16_t>(previous.y + previous.height - bottom),
                    true});
    clearDirtyRect({previous.x, static_cast<int16_t>(top),
                    static_cast<int16_t>(left - previous.x),
                    static_cast<int16_t>(bottom - top), true});
    clearDirtyRect({static_cast<int16_t>(right), static_cast<int16_t>(top),
                    static_cast<int16_t>(previous.x + previous.width - right),
                    static_cast<int16_t>(bottom - top), true});
}

// Compose the current keyframe, ambient motion, and input offsets, then draw.
void MimoFace::render(uint32_t nowMs) {
    updateInteraction(nowMs);
    const int width = M5.Display.width();
    const int height = M5.Display.height();
    const float designScale = std::min(width, height) / kDesignSize;
    const float time = nowMs / 1000.0f;
    const ExpressionSpec &expression = spec(targetExpression_);
    const MotionSample lifeMotion = sampleMotion(kIdleMotion, time);
    MotionSample motion = lifeMotion;
    if (targetExpression_ != ExpressionId::Idle) {
        float emotionBlend = smootherStep(
            (nowMs - expressionStartedMs_) /
            static_cast<float>(std::max<uint16_t>(
                1, expression.motion.blendInMs)));
        if (returnToBase_) {
            const uint32_t remainingMs = remainingPlaybackMs(nowMs);
            emotionBlend *= smootherStep(remainingMs /
                                         static_cast<float>(std::max<uint16_t>(
                                             1, expression.motion.blendOutMs)));
        }
        motion = mixMotion(lifeMotion, sampleMotion(expression.motion, time),
                           emotionBlend);
    }
    Pose renderedPose = currentPose_;
    if (swipePreviewDirection_ != 0 && swipePreviewAmount_ > 0.005f) {
        const Pose &previewPose =
            spec(adjacentExpression(swipePreviewDirection_)).keyframes[0].pose;
        renderedPose = interpolate(renderedPose, previewPose,
                                   swipePreviewAmount_, Easing::Smooth);
    }
    const float swipeTravel = std::min(
        1.0f, (fabsf(swipeOffsetX_) + fabsf(swipeOffsetY_) * 0.6f) / 110.0f);
    if (chargingAnimationActive_)
        renderedPose = chargingPose(renderedPose, nowMs);
    const float scale = renderedPose.faceScale * motion.scale *
                        (1.0f - swipeTravel * 0.025f) *
                        (1.0f - shakeIntensity_ * 0.018f);
    AttentionPose attention = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0, 0};
    float leftEyeWidthScale = 1.0f;
    float rightEyeWidthScale = 1.0f;
    if (targetExpression_ == ExpressionId::Idle) {
        attention = sampleIdleAttention(nowMs);
        attention.eyeX += microSaccade(nowMs, 17.29f) * 3.8f;
        attention.eyeY += microSaccade(nowMs, 31.73f) * 2.3f;

        if (observingActive_) {
            const uint32_t observingElapsedMs = nowMs - observingStartedMs_;
            if (observingElapsedMs >= kObservingDurationMs) {
                observingActive_ = false;
            } else {
                const ObservingSample observing = sampleObserving(
                    observingElapsedMs, observingMirrored_);
                attention = mixAttention(attention, observing.attention,
                                         observing.weight);
                const float widthWeight =
                    observing.weight * attentionWeight_;
                leftEyeWidthScale =
                    mimoMath::mix(1.0f, observing.leftEyeWidthScale,
                                  widthWeight);
                rightEyeWidthScale =
                    mimoMath::mix(1.0f, observing.rightEyeWidthScale,
                                  widthWeight);
            }
        }
    }

    // Widen the pair around its own midpoint before adding gaze and rotation.
    const float eyeMidpointX =
        (renderedPose.leftEye.x + renderedPose.rightEye.x) * 0.5f;
    renderedPose.leftEye.x = eyeMidpointX +
        (renderedPose.leftEye.x - eyeMidpointX) * kEyeSpacingMultiplier;
    renderedPose.rightEye.x = eyeMidpointX +
        (renderedPose.rightEye.x - eyeMidpointX) * kEyeSpacingMultiplier;

    const float gazeX = motion.eyeX + interactionX_ + shakeOffsetX_ +
                        attention.eyeX * attentionWeight_;
    const float gazeY = motion.eyeY + interactionY_ + shakeOffsetY_ +
                        attention.eyeY * attentionWeight_;
    const float lookX = std::max(-0.45f, std::min(0.45f, gazeX / 210.0f));
    const float lookY = std::max(-0.40f, std::min(0.40f, gazeY / 190.0f));
    renderedPose.leftEye.pupilX += lookX;
    renderedPose.rightEye.pupilX += lookX;
    renderedPose.leftEye.pupilY += lookY;
    renderedPose.rightEye.pupilY += lookY;
    renderedPose.leftEye.x += gazeX;
    renderedPose.leftEye.y += gazeY;
    renderedPose.leftEye.width *= leftEyeWidthScale;
    renderedPose.rightEye.x += gazeX;
    renderedPose.rightEye.y += gazeY;
    renderedPose.rightEye.width *= rightEyeWidthScale;

    const float headYaw = renderedPose.headYaw + headYaw_ +
                          attention.yaw * attentionWeight_ +
                          shakeOffsetX_ / kShakeTravelX * 8.0f;
    const float headPitch = renderedPose.headPitch + headPitch_ +
                            attention.pitch * attentionWeight_ +
                            swipeOffsetY_ / 110.0f * 6.0f +
                            shakeOffsetY_ / kShakeTravelY * 6.0f;
    const float headRoll =
        renderedPose.headRoll + headRoll_ +
        attention.roll * attentionWeight_ -
        swipeOffsetX_ / 120.0f * 7.0f - shakeOffsetX_ / kShakeTravelX * 10.0f;
    const float rollRadians = headRoll * kPi / 180.0f;
    const float sinRoll = sinf(rollRadians);
    const float cosRoll = cosf(rollRadians);
    projectEyeOntoHead(renderedPose.leftEye, -1.0f, headYaw, headPitch,
                       headRoll, sinRoll, cosRoll);
    projectEyeOntoHead(renderedPose.rightEye, 1.0f, headYaw, headPitch,
                       headRoll, sinRoll, cosRoll);

    const float eyeScale = scale * designScale;
    const auto scaleEye = [eyeScale](EyePose &eye) {
        eye.x *= eyeScale;
        eye.y *= eyeScale;
        const float shapeScale = eyeScale * kEyeSizeMultiplier;
        eye.width *= shapeScale;
        eye.height *= shapeScale;
        eye.bend *= shapeScale;
    };
    scaleEye(renderedPose.leftEye);
    scaleEye(renderedPose.rightEye);

    const int centerX =
        width / 2 +
        lroundf((renderedPose.faceX + motion.faceX) * designScale +
                swipeOffsetX_ + shakeOffsetX_ * designScale * 0.30f);
    const int centerY =
        height / 2 +
        lroundf((renderedPose.faceY + motion.faceY) * designScale +
                swipeOffsetY_ + shakeOffsetY_ * designScale * 0.30f);

    const float blink = chargingAnimationActive_ ? 1.0f : blinkScale(nowMs);
    displayed_ = {renderedPose.leftEye, renderedPose.rightEye,
                  static_cast<float>(centerX), static_cast<float>(centerY),
                  blink, !chargingAnimationActive_ &&
                         targetExpression_ == ExpressionId::Dizzy ? 1.0f : 0.0f};
    const uint32_t entryElapsed = nowMs - expressionStartedMs_;
    if (entryElapsed < handoffMs_) {
        const float amount = smootherStep(entryElapsed / static_cast<float>(handoffMs_));
        displayed_.left = interpolateEye(outgoing_.left, displayed_.left, amount);
        displayed_.right = interpolateEye(outgoing_.right, displayed_.right, amount);
        displayed_.centerX =
            mimoMath::mix(outgoing_.centerX, displayed_.centerX, amount);
        displayed_.centerY =
            mimoMath::mix(outgoing_.centerY, displayed_.centerY, amount);
        displayed_.blink =
            mimoMath::mix(outgoing_.blink, displayed_.blink, amount);
        displayed_.dizzy =
            mimoMath::mix(outgoing_.dizzy, displayed_.dizzy, amount);
    } else {
        handoffMs_ = 0;
    }
    // Perspective and expression handoffs can pull wide eyes together.
    // Keep an eight-pixel gap at 400 px without changing the pair's midpoint.
    const float requiredSeparation =
        (displayed_.left.width + displayed_.right.width) * 0.5f +
        kMinimumEyeGap * designScale;
    const float extraSeparation = std::max(
        0.0f, requiredSeparation - (displayed_.right.x - displayed_.left.x));
    displayed_.left.x -= extraSeparation * 0.5f;
    displayed_.right.x += extraSeparation * 0.5f;

    const DisplayedFace &face = displayed_;
    DirtyRect leftBounds = eyeBounds(face.left, face.centerX, face.centerY, face.blink);
    DirtyRect rightBounds = eyeBounds(face.right, face.centerX, face.centerY, face.blink);
    const DirtyRect leftEyeBounds = leftBounds;
    const DirtyRect rightEyeBounds = rightBounds;
    const uint8_t lightningPeriodSlots = shakeIntensity_ > 0.55f ? 7 : 12;
    const bool leftLightning = face.dizzy >= 1.0f &&
        (nowMs / 85) % lightningPeriodSlots <= 1;
    const bool rightLightning = face.dizzy >= 1.0f &&
        (nowMs / 85 + lightningPeriodSlots / 2) %
            lightningPeriodSlots <= 1;
    if (leftLightning || rightLightning) {
        const auto expandForLightning = [width, height](DirtyRect &bounds) {
            constexpr int kEffectPadding = 28;
            const int left = std::max(0, bounds.x - kEffectPadding);
            const int top = std::max(0, bounds.y - kEffectPadding);
            const int right =
                std::min(width, bounds.x + bounds.width + kEffectPadding);
            const int bottom =
                std::min(height, bounds.y + bounds.height + kEffectPadding);
            bounds = {static_cast<int16_t>(left), static_cast<int16_t>(top),
                      static_cast<int16_t>(right - left),
                      static_cast<int16_t>(bottom - top), true};
        };
        if (leftLightning)
            expandForLightning(leftBounds);
        if (rightLightning)
            expandForLightning(rightBounds);
    }

    const size_t leftPixels =
        static_cast<size_t>(leftEyeBounds.width) * leftEyeBounds.height;
    const size_t rightPixels =
        static_cast<size_t>(rightEyeBounds.width) * rightEyeBounds.height;
    const bool bufferedEyesReady =
        eyePixels_ &&
        eyePixelCapacity_ >= std::max(leftPixels, rightPixels);

    M5.Display.startWrite();
    if (requiresFullClear_) {
        M5.Display.fillScreen(kBackground);
        requiresFullClear_ = false;
    } else if (bufferedEyesReady) {
        // The buffered eye image writes black over its whole current bounds.
        // Clear only old pixels outside those bounds before drawing either eye.
        clearUncoveredPrevious(previousLeftBounds_, leftEyeBounds);
        clearUncoveredPrevious(previousRightBounds_, rightEyeBounds);
    } else {
        // The direct-draw fallback does not overwrite its whole bounds.
        clearDirtyRect(previousLeftBounds_);
        clearDirtyRect(previousRightBounds_);
    }
    // Copy eye pixels in panel orientation to use the framebuffer's fast
    // row-copy path, then restore rotation for effects and touch coordinates.
    const bool physicalCopy =
        M5.getBoard() == m5::board_t::board_M5StopWatch &&
        M5.Display.getPanel()->getAutoDisplay() &&
        M5.Display.getRotation() == 2;
    if (physicalCopy)
        M5.Display.setRotation(0);
    const bool leftBuffered = drawEye(face.left, face.centerX, face.centerY,
                                      face.blink, -1, nowMs, face.dizzy,
                                      physicalCopy);
    const bool rightBuffered = drawEye(face.right, face.centerX, face.centerY,
                                       face.blink, 1, nowMs, face.dizzy,
                                       physicalCopy);
    if (physicalCopy)
        M5.Display.setRotation(2);
    if (face.dizzy > 0) {
        if (!leftBuffered)
            drawDizzyEyePattern(face.left, face.centerX, face.centerY, -1,
                                nowMs, face.dizzy, nullptr, false);
        if (!rightBuffered)
            drawDizzyEyePattern(face.right, face.centerX, face.centerY, 1,
                                nowMs, face.dizzy, nullptr, false);
        if (leftLightning)
            drawDizzyLightning(face.left, face.centerX, face.centerY, -1);
        if (rightLightning)
            drawDizzyLightning(face.right, face.centerX, face.centerY, 1);
    }
    waitForDisplayRefresh();
    M5.Display.endWrite();

    previousLeftBounds_ = leftBounds;
    previousRightBounds_ = rightBounds;
}

// Advance the timeline and render at the target frame interval.
void MimoFace::update(uint32_t nowMs) {
    if (!ready_)
        return;

    const bool ambientInteraction = hasActiveAmbientInteraction();
    if (ambientInteraction) {
        ambientScheduled_ = false;
        if (ambientPlaybackActive_ || observingActive_ ||
            isActivity(targetExpression_)) {
            play(baseExpression_, nowMs,
                 spec(baseExpression_).defaultPlaybackMode, false, 180);
        }
    }
    if (chargingAnimationActive_ || ambientInteraction) {
        ambientScheduled_ = false;
    } else if (targetExpression_ == ExpressionId::Idle &&
               baseExpression_ == ExpressionId::Idle &&
               !observingActive_) {
        if (!activityScheduled_) {
            nextActivityAtMs_ = nowMs +
                random(kActivityRestMinMs, kActivityRestMaxMs + 1);
            activityScheduled_ = true;
        }
        if (!ambientScheduled_) {
            // Rest is timed from completion, not the beginning of an action.
            nextAmbientAtMs_ = nowMs +
                random(kAmbientRestMinMs, kAmbientRestMaxMs + 1);
            ambientScheduled_ = true;
        } else if (mimoMath::deadlineReached(nowMs, nextAmbientAtMs_) &&
                   !blinkActive_ && !secondBlinkInProgress_) {
            // Finish any blink already in progress before changing the face.
            startAmbientAction(nowMs);
        }
    }

    const uint32_t nowUs = micros();
    const bool frameDue =
        !frameScheduled_ || static_cast<int32_t>(nowUs - nextFrameUs_) >= 0;
    const bool keyframeDue =
        !playbackComplete_ &&
        mimoMath::deadlineReached(nowMs, currentKeyframeEndsAt());
    if (!forceRender_ && !frameDue && !keyframeDue)
        return;

    // Keep timeline changes timely, while sampling ordinary motion only for
    // frames that will be drawn.
    sampleCurrentPose(nowMs);
    advanceTimeline(nowMs);
    if (!forceRender_ && !frameDue)
        return;

    if (forceRender_ || !frameScheduled_) {
        nextFrameUs_ = nowUs + kFrameIntervalUs;
    } else {
        nextFrameUs_ += kFrameIntervalUs;
        if (static_cast<int32_t>(nowUs - nextFrameUs_) >=
            static_cast<int32_t>(kFrameIntervalUs * 2)) {
            nextFrameUs_ = nowUs + kFrameIntervalUs;
        }
    }
    frameScheduled_ = true;
    forceRender_ = false;
    render(nowMs);

    ++drawFrameCount_;
    const uint32_t elapsedMs = nowMs - drawFpsWindowStartMs_;
    if (elapsedMs >= 5000) {
        const uint32_t fpsTenths = drawFrameCount_ * 10000UL / elapsedMs;
        Serial.printf("Mimo draw FPS: %lu.%lu\n",
                      static_cast<unsigned long>(fpsTenths / 10),
                      static_cast<unsigned long>(fpsTenths % 10));
        drawFrameCount_ = 0;
        drawFpsWindowStartMs_ = nowMs;
    }
}
