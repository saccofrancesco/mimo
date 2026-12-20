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
                                float pupilX = 0, float pupilY = 0,
                                float pupilScale = 1.0f) {
    return {x, y, width, height, bend, angle, lid, pupilX, pupilY, pupilScale};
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

// The chuckle is in the poses. Keep just a breath under the held smile.
constexpr MimoFace::MotionProfile kHappyMotion = makeMotion(
    oscillator(0.0f, 0.9f, 1.4f), oscillator(0.0f, 2.4f, 2.1f),
    oscillator(0.0f, 0.0f, 0.0f), oscillator(0.0f, 0.0f, 0.0f),
    oscillator(1.0f, 0.003f, 2.1f, kPi), 180, 300);

// Keep the stare fixed. A shallow breath moves the face under the glare.
constexpr MimoFace::MotionProfile kAngryMotion =
    makeMotion(oscillator(0.0f, 0.0f, 0.0f), oscillator(0.0f, 2.8f, 3.6f),
               oscillator(0.0f, 0.0f, 0.0f), oscillator(0.0f, 0.0f, 0.0f),
               oscillator(1.0f, 0.004f, 3.6f, kPi), 160, 300);

// Suspend breathing during the double take. Input tracking stays live.
constexpr MimoFace::MotionProfile kSurprisedMotion = makeMotion(
    oscillator(0, 0, 0), oscillator(0, 0, 0), oscillator(0, 0, 0),
    oscillator(0, 0, 0), oscillator(1, 0, 0), 120, 400);

// The final breath follows the nod on the timeline, independent of uptime.
constexpr MimoFace::MotionProfile kSleepyMotion = makeMotion(
    oscillator(0, 0, 0), oscillator(0, 0, 0), oscillator(0, 0, 0),
    oscillator(0, 0, 0), oscillator(1, 0, 0), 250, 400);

constexpr MimoFace::MotionProfile kDizzyMotion =
    makeMotion(oscillator(0.0f, 5.0f, 6.0f), oscillator(0.0f, 7.0f, 6.4f),
               oscillator(0.0f, 5.0f, 7.0f), oscillator(0.0f, 4.0f, 8.8f),
               oscillator(1.0f, 0.012f, 4.2f), 140, 300);

// Keep the gaze fixed on the sound while the face breathes beneath it.
constexpr MimoFace::MotionProfile kListeningMotion =
    makeMotion(oscillator(0.0f, 0.8f, 1.1f), oscillator(0.0f, 2.8f, 1.45f),
               oscillator(0.0f, 0.0f, 0.0f), oscillator(0.0f, 0.0f, 0.0f),
               oscillator(1.0f, 0.004f, 1.45f, kPi), 180, 400);

// A slow drift under the held poses keeps the quick gaze changes clear.
constexpr MimoFace::MotionProfile kThinkingMotion = makeMotion(
    oscillator(0.0f, 1.6f, 0.82f), oscillator(0.0f, 2.8f, 1.24f),
    oscillator(0.0f, 0.0f, 0.0f), oscillator(0.0f, 0.0f, 0.0f),
    oscillator(1.0f, 0.003f, 1.24f, kPi), 260, 380);

// Keep the gaze on the moving target during the close inspection.
constexpr MimoFace::MotionProfile kCuriousMotion =
    makeMotion(oscillator(0.0f, 1.1f, 0.9f), oscillator(0.0f, 2.6f, 1.5f),
               oscillator(0.0f, 0.0f, 0.0f), oscillator(0.0f, 0.0f, 0.0f),
               oscillator(1.0f, 0.004f, 1.5f, kPi), 200, 320);

// Keep the pauses still enough to see which eye moves first.
constexpr MimoFace::MotionProfile kConfusedMotion =
    makeMotion(oscillator(0.0f, 0.9f, 1.3f), oscillator(0.0f, 2.4f, 1.5f),
               oscillator(0.0f, 0.0f, 0.0f), oscillator(0.0f, 0.0f, 0.0f),
               oscillator(1.0f, 0.003f, 1.5f, kPi), 180, 320);

// Keep the pupils steady in flight. A quick breath carries the final grin.
constexpr MimoFace::MotionProfile kExcitedMotion =
    makeMotion(oscillator(0.0f, 1.2f, 2.4f), oscillator(0.0f, 3.8f, 5.2f),
               oscillator(0.0f, 0.0f, 0.0f), oscillator(0.0f, 0.0f, 0.0f),
               oscillator(1.0f, 0.005f, 5.2f, kPi), 160, 240);

// A shallow breath under the bowed pose. The keyframes direct the gaze.
constexpr MimoFace::MotionProfile kSadMotion =
    makeMotion(oscillator(0.0f, 0.8f, 0.75f), oscillator(0.0f, 3.2f, 1.25f),
               oscillator(0.0f, 0.0f, 0.0f), oscillator(0.0f, 0.0f, 0.0f),
               oscillator(1.0f, 0.003f, 1.25f, kPi), 320, 460);

constexpr MimoFace::BlinkSettings kNaturalBlink = {true, 2600, 3400,
                                                   6200, 112,  168};
// Blink in the quiet hold after the second sound.
constexpr MimoFace::BlinkSettings kListeningBlink = {true, 2650, 3600,
                                                     5500, 80,   135};
constexpr MimoFace::BlinkSettings kCuriousBlink = {true, 2500, 3700,
                                                   4100, 75,   125};
constexpr MimoFace::BlinkSettings kNoBlink = {false, 0, 0, 0, 0, 0};

// Idle breath, 216 frames at 60 fps. Frame zero starts at the end of
// the exhale. On entry the player blends straight into the resting pose.
constexpr MimoFace::Keyframe kIdleFrames[] = {
    // F30: regain height, keeping the right eye a little softer.
    {makePose(eye(-190, 0, 201, 278, 3, -1),
              eye(190, 6, 197, 259, 3, 1)),
     500, 300, MimoFace::Easing::Smooth},
    // F84: lift into the breath, stretching the leading eye first.
    {makePose(eye(-191, -6, 195, 301, 4, -1),
              eye(191, 3, 194, 271, 3, 1),
              1.008f, -2, -19),
     600, 0, MimoFace::Easing::Smooth},
    // F102: the other lid catches up as the head floats at the top.
    {makePose(eye(-191, -4, 196, 296, 4, -1),
              eye(191, -2, 192, 287, 4, 1),
              1.01f, 0, -21),
     300, 100, MimoFace::Easing::Smooth},
    // F180: release the breath. Widen the eyes as their height compresses.
    {makePose(eye(-189, 4, 210, 253, 6, -1),
              eye(189, 8, 205, 239, 5, 1),
              0.994f, 2, 5),
     1200, 100, MimoFace::Easing::Smooth},
    // F216: a small rebound before the next inhale.
    {makePose(eye(-190, 2, 206, 265, 4, -1),
              eye(190, 7, 201, 249, 4, 1),
              0.998f, 1, -3),
     500, 0, MimoFace::Easing::Brake},
};

// Listening: 258 frames at 60 fps. Frame numbers mark arrivals in the
// repeating cycle. The first entry blends from the previous expression.
constexpr MimoFace::Keyframe kListeningFrames[] = {
    // F12: the eyes find a faint sound before the head moves.
    {makePose(eye(-190, 0, 197, 271, 3, -1, 0, 0.75f, -0.15f),
              eye(190, -6, 190, 302, 3, 1, 0, 0.78f, -0.16f)),
     200, 100, MimoFace::Easing::Brake},
    // F27: draw back and compress, keeping the sound in sight.
    {makePose(eye(-189, 7, 207, 212, 4, -2, 0.12f, 0.8f, -0.2f),
              eye(189, 1, 203, 253, 4, 2, 0, 0.82f, -0.2f),
              0.978f, -10, 10, -2, 1, 2),
     150, 0, MimoFace::Easing::Smooth},
    // F48: sweep up and right. The near eye stretches into the turn.
    {makePose(eye(-185, 5, 175, 186, 2, -2, 0.16f, 0.36f, 0),
              eye(187, -9, 209, 328, 3, 2, 0, 0.4f, 0),
              1.022f, 18, -18, 19, -3, -8),
     350, 0, MimoFace::Easing::Brake},
    // F63: the tilt catches up as the weight settles. Wait for an echo.
    {makePose(eye(-185, 5, 173, 176, 2, -2, 0.18f, 0.33f, 0.04f),
              eye(187, -6, 212, 310, 3, 2, 0, 0.36f, 0.04f),
              1.01f, 15, -5, 17, -1, -12),
     250, 750, MimoFace::Easing::Smooth},
    // F117: a second sound, a little higher. Only the eyes react.
    {makePose(eye(-185, 0, 171, 210, 2, -2, 0.1f, 0.55f, -0.43f),
              eye(187, -9, 205, 329, 3, 2, 0, 0.59f, -0.45f),
              1.01f, 15, -5, 17, -1, -12),
     150, 100, MimoFace::Easing::Brake},
    // F144: lean closer and listen hard.
    {makePose(eye(-184, 4, 170, 168, 2, -3, 0.14f, 0.25f, -0.16f),
              eye(186, -5, 217, 321, 3, 2, 0, 0.29f, -0.18f),
              1.025f, 23, -10, 22, -5, -14),
     350, 700, MimoFace::Easing::Smooth},
    // F195: look back while the head is still cocked.
    {makePose(eye(-184, 2, 182, 219, 3, -2, 0.08f, -0.52f, 0.15f),
              eye(186, -3, 210, 302, 3, 1, 0, -0.49f, 0.15f),
              1.025f, 23, -10, 22, -5, -14),
     150, 0, MimoFace::Easing::Brake},
    // F234: release the tilt, leaving a trace of attention on the right.
    {makePose(eye(-190, 2, 201, 269, 3, -1),
              eye(190, 0, 197, 278, 3, 1),
              1, 0, -8, 1, 0, -1),
     650, 400, MimoFace::Easing::Smooth},
};

// Thinking: 270 frames at 60 fps. Arrival frames refer to the repeating
// cycle. The squeeze replaces automatic blinking so the reveal stays clear.
constexpr MimoFace::Keyframe kThinkingFrames[] = {
    // F12: search the upper left before moving the head.
    {makePose(eye(-188, 0, 198, 263, 3, -2, 0.02f, -0.54f, -0.56f),
              eye(188, -5, 194, 290, 3, 1, 0, -0.57f, -0.59f)),
     200, 150, MimoFace::Easing::Brake},
    // F48: tip back and narrow one eye to weigh the first possibility.
    {makePose(eye(-181, 7, 213, 181, 2, -7, 0.13f, -0.34f, -0.23f),
              eye(183, -9, 183, 314, 3, 4, 0, -0.39f, -0.58f),
              0.985f, -7, -13, -7, -8, -6),
     450, 550, MimoFace::Easing::Smooth},
    // F90: check the other possibility without turning.
    {makePose(eye(-181, 3, 209, 205, 2, -6, 0.12f, 0.64f, -0.33f),
              eye(183, -9, 185, 302, 3, 4, 0, 0.67f, -0.55f),
              0.985f, -7, -13, -7, -8, -6),
     150, 300, MimoFace::Easing::Brake},
    // F123: gather the eyes together before the lids close in unison.
    {makePose(eye(-178, 5, 216, 163, -4, -5, 0.08f, 0.22f, -0.1f),
              eye(177, 0, 210, 166, -3, 4, 0.06f, 0.24f, -0.12f),
              0.985f, -3, 8, -2, 0, -2),
     250, 0, MimoFace::Easing::Fall},
    // F132: sink into the problem and squeeze both eyes shut.
    {makePose(eye(-176, 6, 226, 23, -25, -5),
              eye(176, 3, 219, 24, -22, 5),
              0.966f, 0, 32, 0, 4, 1),
     150, 150, MimoFace::Easing::Brake},
    // F150: an idea! Open wide before the head reaches the top.
    {makePose(eye(-183, -7, 187, 325, 2, -1, 0, 0.44f, -0.51f),
              eye(183, -9, 184, 342, 2, 1, 0, 0.47f, -0.53f),
              1.025f, 6, -23, 4, -3, 0),
     150, 0, MimoFace::Easing::Brake},
    // F165: float past the mark as the pupils steady.
    {makePose(eye(-187, -3, 198, 296, 3, -1, 0, 0.32f, -0.36f),
              eye(187, -6, 193, 312, 3, 1, 0, 0.35f, -0.38f),
              1.012f, 10, -31, 7, -5, 3),
     250, 250, MimoFace::Easing::Smooth},
    // F201: doubt creeps in on the opposite side.
    {makePose(eye(-184, -6, 193, 279, 2, -2, 0, 0.14f, -0.28f),
              eye(184, 7, 213, 174, 2, 7, 0.2f, 0.12f, -0.08f),
              0.99f, 5, -4, 5, -1, 7),
     350, 450, MimoFace::Easing::Smooth},
    // F258: level out, still looking just above the viewer.
    {makePose(eye(-189, 0, 201, 269, 3, -1, 0, 0, -0.23f),
              eye(189, 5, 198, 247, 3, 1, 0.06f, 0, -0.19f)),
     500, 200, MimoFace::Easing::Smooth},
};

// Happy: 180 frames at 60 fps. The smile closes the eyes itself, so a
// separate blink would flatten the crescents. Frame numbers mark arrivals.
constexpr MimoFace::Keyframe kHappyFrames[] = {
    // F15: tuck down toward the tap. The left cheek lifts first.
    {makePose(eye(-186, 7, 217, 153, 23, -4),
              eye(187, 2, 205, 230, 9, 2),
              0.984f, -4, 17, -1, 2, -1),
     250, 0, MimoFace::Easing::Smooth},
    // F24: a crooked half-smile escapes before the head rises.
    {makePose(eye(-184, -5, 236, 46, 65, -5),
              eye(187, 1, 214, 159, 28, 4),
              0.99f, -9, 6, -2, 1, -4),
     150, 50, MimoFace::Easing::Brake},
    // F33: close the second lid while the head is still on its way up.
    {makePose(eye(-184, -6, 241, 44, 75, -4),
              eye(185, -2, 239, 29, 61, 4),
              1.01f, -8, -20, -1, -1, -3),
     100, 0, MimoFace::Easing::Smooth},
    // F39: finish the lift and round out the grin.
    {makePose(eye(-184, -6, 244, 44, 80, -4),
              eye(184, -4, 238, 49, 74, 4),
              1.026f, -4, -43, 0, -2, -2),
     100, 0, MimoFace::Easing::Brake},
    // F54: settle a little off center and let the smile read.
    {makePose(eye(-185, -2, 237, 49, 73, -3),
              eye(185, -4, 239, 47, 76, 3),
              1.01f, 6, -24, 1, 0, 2),
     250, 450, MimoFace::Easing::Smooth},
    // F93: a quiet chuckle squashes both arcs without reopening the eyes.
    {makePose(eye(-181, 5, 249, 57, 48, -5),
              eye(182, 3, 246, 55, 53, 5),
              0.984f, 9, 13, 2, 2, 3),
     200, 0, MimoFace::Easing::Smooth},
    // F108: a smaller rebound, with the right cheek leading this time.
    {makePose(eye(-184, -2, 232, 46, 65, -4),
              eye(185, -6, 240, 42, 75, 4),
              1.014f, 4, -29, 1, -1, 2),
     250, 50, MimoFace::Easing::Smooth},
    // F138: exhale into a soft, lingering smile.
    {makePose(eye(-186, 0, 225, 48, 57, -3),
              eye(186, -1, 229, 51, 61, 3),
              1, 0, -8, 0, 0, 1),
     450, 400, MimoFace::Easing::Smooth},
    // F180: open together, keeping a little warmth for the handoff.
    {makePose(eye(-188, 2, 211, 199, 20, -3),
              eye(188, 0, 207, 213, 18, 3),
              1, 0, -5),
     300, 0, MimoFace::Easing::Smooth},
};

// Excited: 180 frames at 60 fps. Arrival frames refer to the repeating
// cycle. The first landing closes the eyes for the entire second hop.
constexpr MimoFace::Keyframe kExcitedFrames[] = {
    // F15: light up before winding up for the jump.
    {makePose(eye(-188, -5, 198, 319, 3, -2, 0, -0.12f, -0.2f),
              eye(189, 0, 194, 298, 3, 2, 0, -0.1f, -0.18f),
              1.018f, 0, -21, 0, -2, -1),
     250, 50, MimoFace::Easing::Smooth},
    // F30: pull low and slightly right, against the direction of travel.
    {makePose(eye(-180, 9, 248, 47, 28, -5),
              eye(180, 13, 242, 54, 25, 5),
              0.964f, 10, 53, 1, 3, 2),
     200, 50, MimoFace::Easing::Gather},
    // F42: stretch through takeoff with the left eye leading.
    {makePose(eye(-177, -12, 161, 353, 3, -5, 0, -0.22f, -0.32f),
              eye(179, -3, 170, 329, 3, 4, 0, -0.2f, -0.3f),
              1.012f, -17, -55, -2, -2, -3),
     150, 0, MimoFace::Easing::Snappy},
    // F54: float left while the eyes round out and the tilt catches up.
    {makePose(eye(-182, -4, 193, 320, 3, -2, 0, 0.16f, 0.1f),
              eye(182, -1, 189, 310, 3, 2, 0, 0.19f, 0.12f),
              1.02f, -42, -91, -2, -1, -6),
     200, 0, MimoFace::Easing::Smooth},
    // F66: accelerate down, keeping the tall silhouette until contact.
    {makePose(eye(-179, 2, 178, 307, 6, -2, 0, 0.22f, 0.25f),
              eye(180, 5, 185, 282, 7, 3, 0, 0.23f, 0.27f),
              1, -23, 12, 0, 1, -2),
     200, 0, MimoFace::Easing::Fall},
    // F72: absorb the impact and load the rebound.
    {makePose(eye(-180, 10, 251, 54, 38, -5),
              eye(180, 12, 247, 49, 42, 5),
              0.97f, -14, 53, 0, 2, 1),
     100, 50, MimoFace::Easing::Brake},
    // F84: a grin springs out of the landing.
    {makePose(eye(-183, -3, 229, 44, 75, -4),
              eye(184, -8, 236, 42, 84, 5),
              1.018f, 19, -38, 2, -1, 3),
     150, 0, MimoFace::Easing::Snappy},
    // F90: carry the smile a little farther right at the lower apex.
    {makePose(eye(-184, -4, 238, 45, 80, -3),
              eye(184, -6, 241, 44, 85, 4),
              1.022f, 33, -55, 2, -1, 5),
     100, 50, MimoFace::Easing::Smooth},
    // F102: descend toward center.
    {makePose(eye(-183, 3, 234, 48, 69, -4),
              eye(183, 1, 239, 47, 73, 4),
              1, 19, 9, 1, 0, 2),
     150, 0, MimoFace::Easing::Fall},
    // F108: a softer second impact.
    {makePose(eye(-182, 6, 242, 53, 50, -4),
              eye(182, 4, 245, 55, 54, 4),
              0.985f, 13, 28, 0, 1, 0),
     100, 0, MimoFace::Easing::Brake},
    // F120: one last lift as the weight comes off.
    {makePose(eye(-184, -3, 236, 43, 78, -4),
              eye(184, -2, 233, 48, 73, 4),
              1.012f, -4, -26, 0, -1, -2),
     200, 0, MimoFace::Easing::Brake},
    // F138: hold the grin long enough to read.
    {makePose(eye(-185, -2, 234, 48, 73, -3),
              eye(185, 0, 231, 49, 68, 3),
              1, 0, -10),
     300, 500, MimoFace::Easing::Smooth},
    // F171: relax the bend before the pupils come back into view.
    {makePose(eye(-186, 0, 226, 41, 51, -3),
              eye(186, 1, 225, 40, 49, 3)),
     50, 0, MimoFace::Easing::Fall},
    // F180: open together for the return to base or another jump.
    {makePose(eye(-188, 1, 206, 232, 15, -2),
              eye(188, 3, 203, 222, 14, 2)),
     150, 0, MimoFace::Easing::Brake},
};

// Curious: 246 frames at 60 fps. Arrival frames describe the repeating
// cycle. Follow a tiny moving spot, then check whether the viewer saw it.
constexpr MimoFace::Keyframe kCuriousFrames[] = {
    // F12: the pupils catch something near the lower right rim.
    {makePose(eye(-188, 3, 201, 251, 3, -1, 0.04f, 0.63f, 0.49f),
              eye(188, 1, 195, 297, 3, 1, 0, 0.67f, 0.51f)),
     200, 150, MimoFace::Easing::Brake},
    // F39: draw back to judge its distance, keeping both eyes on it.
    {makePose(eye(-178, 4, 176, 205, 2, -4, 0.14f, 0.7f, 0.44f),
              eye(182, -4, 212, 286, 2, 3, 0, 0.72f, 0.47f),
              0.92f, -18, -27, -3, -3, -4),
     300, 50, MimoFace::Easing::Gather},
    // F63: sweep down and forward. The near eye becomes a magnifier.
    {makePose(eye(-169, 1, 143, 156, 2, -4, 0.15f, 0.41f, 0.2f),
              eye(163, -4, 245, 328, 2, -3, 0, 0.32f, 0.25f),
              1.08f, 19, 34, 13, 6, 8),
     350, 0, MimoFace::Easing::Brake},
    // F78: settle into the inspection as the tilt catches up.
    {makePose(eye(-170, 3, 146, 150, 2, -5, 0.17f, 0.39f, 0.15f),
              eye(162, -5, 247, 313, 2, -4, 0, 0.31f, 0.18f),
              1.058f, 14, 23, 12, 4, 11),
     250, 450, MimoFace::Easing::Smooth},
    // F114: it moves! Track it upward before lifting the head.
    {makePose(eye(-170, 0, 152, 189, 2, -4, 0.03f, 0.17f, -0.47f),
              eye(162, -7, 240, 329, 2, -4, 0, 0.14f, -0.63f),
              1.058f, 14, 23, 12, 4, 11),
     150, 100, MimoFace::Easing::Brake},
    // F126: follow the rim before rolling back toward center.
    {makePose(eye(-170, 1, 158, 196, 2, -3, 0.04f, 0.12f, -0.44f),
              eye(163, -7, 234, 324, 2, -2, 0, 0.09f, -0.54f),
              1.05f, 28, -6, 12, -1, 9),
     200, 0, MimoFace::Easing::Fall},
    // F141: arc up after it and pause for a quick blink.
    {makePose(eye(-176, 2, 169, 215, 3, -2, 0.06f, 0.08f, -0.37f),
              eye(174, -6, 223, 313, 3, 2, 0, 0.05f, -0.43f),
              1.035f, 5, -31, 7, -7, 2),
     150, 550, MimoFace::Easing::Brake},
    // F183: glance back at the viewer while still leaning in.
    {makePose(eye(-176, 1, 190, 258, 3, -2, 0, -0.24f, 0.2f),
              eye(174, -4, 215, 290, 3, 2, 0, -0.27f, 0.19f),
              1.035f, 5, -31, 7, -7, 2),
     150, 100, MimoFace::Easing::Brake},
    // F222: ease back with a small questioning tilt.
    {makePose(eye(-188, 4, 202, 245, 3, -2, 0.07f),
              eye(188, -2, 196, 286, 3, 2),
              1, -3, -7, -1, 0, -4),
     550, 400, MimoFace::Easing::Smooth},
};

// Confused: 264 frames at 60 fps. Arrival frames refer to the repeating
// cycle. The blink is part of the performance so it always punctuates the swap.
constexpr MimoFace::Keyframe kConfusedFrames[] = {
    // F12: stop short. Only the right eye seems to have noticed.
    {makePose(eye(-188, -2, 198, 279, 3, -1),
              eye(187, 6, 212, 207, 2, 5, 0.15f, -0.57f, -0.08f),
              0.97f, 0, -13),
     200, 100, MimoFace::Easing::Smooth},
    // F36: raise the left eye as the right lid bears down.
    {makePose(eye(-183, -8, 184, 329, 2, -6, 0, 0.08f, 0.04f),
              eye(184, 9, 221, 146, 3, 5, 0.2f, -0.57f, 0.09f),
              0.985f, -9, -10, -3, -1, 9),
     300, 450, MimoFace::Easing::Brake},
    // F72: the left pupil catches the right one staring.
    {makePose(eye(-183, -8, 186, 312, 2, -6, 0, 0.76f, 0.26f),
              eye(184, 8, 218, 164, 3, 5, 0.16f, -0.68f, -0.02f),
              0.985f, -9, -10, -3, -1, 9),
     150, 150, MimoFace::Easing::Brake},
    // F93: dip through center and try to focus on the same spot.
    {makePose(eye(-166, 4, 211, 192, 3, -2, 0.1f, 0.82f, 0.08f),
              eye(166, 4, 211, 192, 3, 2, 0.1f, -0.82f, 0.08f),
              1.022f, 0, 18, 0, 3, 0),
     200, 200, MimoFace::Easing::Smooth},
    // F120: now the other eye has the question.
    {makePose(eye(-183, 9, 222, 146, 3, -5, 0.2f, 0.55f, 0.08f),
              eye(184, -9, 183, 336, 2, 6, 0, -0.08f, 0.03f),
              1, 12, -9, 3, -1, -11),
     250, 450, MimoFace::Easing::Brake},
    // F153: shut both eyes to clear the confusion.
    {makePose(eye(-183, 5, 220, 22, -24, -2),
              eye(183, 4, 217, 24, -23, 2),
              0.98f, 6, 8, 1, 1, -5),
     100, 50, MimoFace::Easing::Smooth},
    // F165: look straight ahead. Hold the blank stare.
    {makePose(eye(-188, 0, 194, 291, 2),
              eye(188, 0, 194, 291, 2),
              0.974f, 0, -10),
     150, 300, MimoFace::Easing::Brake},
    // F201: one lid slowly gives up again.
    {makePose(eye(-184, 6, 215, 173, 3, -5, 0.19f, 0.28f, 0.08f),
              eye(186, -5, 189, 301, 3, 4, 0, -0.12f, 0),
              1.012f, 5, -4, 1, 0, -6),
     300, 500, MimoFace::Easing::Gather},
    // F255: ease out with a hint of doubt for the return to Idle.
    {makePose(eye(-189, 2, 204, 241, 3, -2, 0.06f, 0.09f, 0),
              eye(189, -2, 196, 277, 3, 2, 0, -0.04f, 0),
              1, 0, -8, 0, 0, -2),
     400, 150, MimoFace::Easing::Smooth},
};

// Angry: 207 frames at 60 fps, starting when the hold registers.
// The windup closes the eyes. Skip automatic blinks during the glare.
constexpr MimoFace::Keyframe kAngryFrames[] = {
    // F15: recoil from the finger. One lid drops before the other.
    {makePose(eye(-186, -5, 194, 297, 2, 6, 0.08f),
              eye(185, 3, 206, 232, 2, -12, 0.18f),
              0.89f, -5, -24, -2, -2, -2),
     250, 100, MimoFace::Easing::Smooth},
    // F36: pull the inner corners down and brace for the lunge.
    {makePose(eye(-169, 6, 234, 44, -9, 18),
              eye(169, 7, 231, 47, -8, -19),
              0.949f, 0, 29, 0, 4, 0),
     250, 100, MimoFace::Easing::Gather},
    // F51: snap forward past the resting glare.
    {makePose(eye(-163, -4, 220, 279, 2, 29, 0.32f, 0.11f, 0.04f),
              eye(163, -4, 220, 279, 2, -29, 0.32f, -0.11f, 0.04f),
              1.14f, 0, -16, 0, -2, 0),
     150, 0, MimoFace::Easing::Brake},
    // F63: plant the weight and hold eye contact.
    {makePose(eye(-166, 0, 221, 239, 1, 25, 0.34f, 0.1f, 0.06f),
              eye(166, 0, 221, 239, 1, -25, 0.34f, -0.1f, 0.06f),
              1.066f, 0, -6, 0, 1, 0),
     200, 650, MimoFace::Easing::Smooth},
    // F111: pinch one lid first in a second warning.
    {makePose(eye(-166, 3, 225, 171, 1, 27, 0.31f, 0.12f, 0.07f),
              eye(166, 0, 221, 211, 1, -25, 0.33f, -0.1f, 0.06f),
              1.074f, -3, -3, -1, 1, -1),
     150, 0, MimoFace::Easing::Smooth},
    // F123: the other lid follows as the head tips down.
    {makePose(eye(-166, 2, 226, 159, 1, 24, 0.31f, 0.1f, 0.04f),
              eye(166, 3, 224, 162, 1, -24, 0.31f, -0.1f, 0.04f),
              1.085f, 0, 5, 0, 3, 0),
     200, 450, MimoFace::Easing::Smooth},
    // F177: back away, still frowning.
    {makePose(eye(-178, 2, 212, 219, 2, 15, 0.23f),
              eye(178, 1, 209, 229, 2, -16, 0.22f),
              0.988f, 0, -9, 0, 0, 1),
     450, 250, MimoFace::Easing::Smooth},
    // F207: let the lids soften last before handing back to the base pose.
    {makePose(eye(-185, 1, 205, 244, 2, 8, 0.12f),
              eye(185, 4, 202, 231, 2, -9, 0.14f)),
     250, 0, MimoFace::Easing::Smooth},
};

// Surprised: 180 frames at 60 fps. Arrival frames use the standard entry.
// A swipe blends into the first pose faster. The last eye argument controls
// pupil size independently of the face moving toward or away from us.
constexpr MimoFace::Keyframe kSurprisedFrames[] = {
    // F15: pull straight back, keeping the gaze fixed on the viewer.
    {makePose(eye(-186, -6, 221, 294, 1, -2, 0, 0, 0.09f, 0.51f),
              eye(186, -2, 215, 287, 1, 2, 0, 0, 0.09f, 0.54f),
              0.825f, -6, -33, -1, -3, -2),
     250, 0, MimoFace::Easing::Smooth},
    // F21: the pupils contract a beat after the head stops.
    {makePose(eye(-186, -6, 224, 302, 1, -2, 0, 0, 0.09f, 0.3f),
              eye(186, -2, 223, 298, 1, 2, 0, 0, 0.09f, 0.3f),
              0.825f, -6, -33, -1, -3, -2),
     100, 50, MimoFace::Easing::Brake},
    // F30: rush forward to check what just happened.
    {makePose(eye(-181, 0, 256, 315, 0, 0, 0, 0, 0, 0.32f),
              eye(181, 0, 256, 315, 0, 0, 0, 0, 0, 0.32f),
              1.105f, 2, 6),
     150, 0, MimoFace::Easing::Snappy},
    // F42: settle into two circles and hold absolutely still.
    {makePose(eye(-184, 0, 270, 270, 0, 0, 0, 0, 0, 0.34f),
              eye(184, 0, 270, 270, 0, 0, 0, 0, 0, 0.34f),
              1.035f, 0, -6),
     200, 650, MimoFace::Easing::Smooth},
    // F87: a reflex blink breaks the freeze.
    {makePose(eye(-183, 3, 249, 21, -19, 0, 0, 0, 0, 0.34f),
              eye(183, 3, 249, 21, -19, 0, 0, 0, 0, 0.34f),
              1, 0, 6),
     100, 50, MimoFace::Easing::Smooth},
    // F96: still there. Keep the pupils small for one more beat.
    {makePose(eye(-184, -3, 253, 283, 1, 0, 0, 0, 0, 0.46f),
              eye(184, 0, 248, 276, 1, 0, 0, 0, 0, 0.46f),
              1.015f, 0, -9),
     100, 250, MimoFace::Easing::Brake},
    // F117: a deeper nod on the second blink.
    {makePose(eye(-184, 6, 235, 21, -24, -2, 0, 0, 0, 0.46f),
              eye(184, 5, 232, 24, -22, 2, 0, 0, 0, 0.46f),
              0.987f, 4, 15, 0, 2, 1),
     100, 50, MimoFace::Easing::Smooth},
    // F132: one eye recovers more slowly as the pupils widen again.
    {makePose(eye(-187, -4, 216, 296, 2, -1, 0, 0, 0, 0.82f),
              eye(187, 5, 219, 234, 2, 2, 0.08f, 0, 0, 0.79f),
              1, 3, -13, 0, -1, 2),
     200, 150, MimoFace::Easing::Smooth},
    // F168: exhale, leaving a little extra height in the eyes.
    {makePose(eye(-189, -2, 202, 291, 3, -1),
              eye(189, 2, 199, 271, 3, 1)),
     450, 200, MimoFace::Easing::Smooth},
};

// Sad: 309 frames at 60 fps. Arrival frames describe the repeating cycle.
// Let the eyes break contact and find the viewer again before the head moves.
// The slow blink belongs to the sigh, so its timing is part of the poses.
constexpr MimoFace::Keyframe kSadFrames[] = {
    // F24: lift the inner corners and hold a tentative, wide-eyed look.
    {makePose(eye(-180, -3, 203, 281, -3, -17, 0.1f, 0.12f, -0.18f, 1.2f),
              eye(181, 1, 200, 264, -3, 16, 0.12f, -0.1f, -0.16f, 1.2f),
              0.985f, 0, -17, 0, -2, 0),
     400, 350, MimoFace::Easing::Smooth},
    // F57: glance down and away, holding the head up for one more beat.
    {makePose(eye(-180, 0, 205, 255, -4, -18, 0.15f, -0.29f, 0.58f, 1.1f),
              eye(181, 4, 204, 239, -4, 17, 0.18f, -0.38f, 0.55f, 1.1f),
              0.985f, 0, -17, 0, -2, 0),
     200, 200, MimoFace::Easing::Brake},
    // F96: the head gives way, drifting after the eyes.
    {makePose(eye(-175, 6, 215, 187, -8, -20, 0.21f, -0.22f, 0.45f),
              eye(177, 8, 211, 170, -8, 19, 0.25f, -0.3f, 0.42f),
              0.961f, -12, 27, -5, 5, -2),
     450, 0, MimoFace::Easing::Fall},
    // F111: settle lower, letting the right lid droop a little farther.
    {makePose(eye(-174, 7, 217, 171, -9, -21, 0.23f, -0.16f, 0.38f),
              eye(176, 9, 215, 152, -9, 19, 0.26f, -0.24f, 0.35f),
              0.946f, -17, 51, -6, 9, -3),
     250, 450, MimoFace::Easing::Brake},
    // F150: close into two drooping arcs at the bottom of the sigh.
    {makePose(eye(-175, 8, 219, 24, -23, -12),
              eye(176, 9, 218, 22, -21, 11),
              0.94f, -16, 62, -5, 10, -2),
     200, 200, MimoFace::Easing::Smooth},
    // F183: reopen reluctantly, still looking down.
    {makePose(eye(-176, 5, 211, 206, -6, -18, 0.18f, -0.1f, 0.38f, 1.06f),
              eye(177, 8, 213, 183, -7, 17, 0.23f, -0.18f, 0.36f, 1.06f),
              0.954f, -12, 45, -4, 7, -2),
     350, 400, MimoFace::Easing::Smooth},
    // F219: look back up from under the lids without lifting the head.
    {makePose(eye(-176, 1, 206, 253, -4, -20, 0.06f, 0.24f, -0.32f, 1.18f),
              eye(177, 4, 205, 235, -5, 18, 0.07f, 0.04f, -0.3f, 1.18f),
              0.954f, -12, 45, -4, 7, -2),
     200, 350, MimoFace::Easing::Brake},
    // F273: take a breath and slowly meet the viewer halfway.
    {makePose(eye(-181, 1, 206, 264, -3, -15, 0.1f, 0.13f, -0.16f, 1.15f),
              eye(182, 4, 203, 249, -3, 14, 0.13f, -0.06f, -0.14f, 1.15f),
              0.982f, -3, 6, -1, 2, -1),
     550, 250, MimoFace::Easing::Smooth},
    // F309: soften the tilt, leaving a trace of sadness on the return.
    {makePose(eye(-187, 1, 203, 266, 0, -8, 0.06f, 0.05f, 0, 1.06f),
              eye(188, 5, 201, 249, 0, 7, 0.08f, -0.04f, 0, 1.06f),
              0.995f, 0, -3),
     350, 0, MimoFace::Easing::Smooth},
};

// Sleepy: 360 frames at 60 fps. Arrival frames describe the repeating
// cycle. A downward swipe shortens the first transition to 160 ms.
constexpr MimoFace::Keyframe kSleepyFrames[] = {
    // F21: the lids start slipping while the head is still upright.
    {makePose(eye(-188, 3, 206, 247, -3, 1, 0.32f, 0, 0.24f),
              eye(187, 1, 203, 259, -3, -1, 0.24f, 0, 0.2f),
              1, 0, -6),
     350, 150, MimoFace::Easing::Smooth},
    // F63: lose focus, the left eye giving in first.
    {makePose(eye(-184, 6, 215, 165, -6, 2, 0.56f, 0, 0.44f, 0.89f),
              eye(184, 4, 210, 192, -5, -1, 0.46f, 0, 0.41f, 0.92f),
              0.991f, 5, 6, 1, 2, 2),
     550, 0, MimoFace::Easing::Smooth},
    // F78: the head drops as the last sliver of light disappears.
    {makePose(eye(-181, 9, 225, 22, -24, 2),
              eye(182, 8, 221, 29, -23, -2),
              0.972f, 15, 44, 3, 7, 6),
     250, 0, MimoFace::Easing::Fall},
    // F87: the tilt carries on after the lids meet.
    {makePose(eye(-181, 9, 229, 24, -27, 2),
              eye(182, 9, 225, 25, -25, -2),
              0.96f, 20, 57, 4, 9, 9),
     150, 300, MimoFace::Easing::Brake},
    // F114: caught dozing! One eye springs open as the head jerks up.
    {makePose(eye(-182, 8, 221, 31, -22, 2),
              eye(186, -8, 187, 290, 1, -2, 0.04f, -0.21f, 0, 0.8f),
              1.012f, -5, -18, -1, -2, -4),
     150, 150, MimoFace::Easing::Brake},
    // F135: the other lid makes a halfhearted effort to catch up.
    {makePose(eye(-186, 4, 212, 177, -5, 2, 0.42f, 0, 0.31f),
              eye(186, 0, 201, 252, -2, -1, 0.18f, -0.09f, 0.15f),
              1, -4, -4, -1, 0, -2),
     200, 150, MimoFace::Easing::Smooth},
    // F177: the left eye closes for good. The right tries to stay open.
    {makePose(eye(-183, 7, 222, 29, -22, 2),
              eye(183, 5, 211, 176, -6, -2, 0.52f, 0, 0.44f, 0.9f),
              0.99f, -9, 12, -2, 3, -4),
     550, 100, MimoFace::Easing::Smooth},
    // F195: cover the pupil with the lid before flattening the eye.
    {makePose(eye(-182, 8, 223, 27, -24, 2),
              eye(183, 6, 216, 144, -9, -2, 0.88f, 0, 0.32f, 0),
              0.985f, -12, 21, -2, 4, -5),
     200, 0, MimoFace::Easing::Smooth},
    // F207: surrender, rolling gently toward the opposite side.
    {makePose(eye(-182, 8, 224, 25, -26, 2),
              eye(182, 7, 222, 24, -25, -2, 0, 0, 0, 0),
              0.977f, -16, 33, -3, 6, -7),
     200, 0, MimoFace::Easing::Smooth},
    // F231: sink into the resting pose.
    {makePose(eye(-181, 9, 227, 24, -27, 2),
              eye(182, 8, 224, 25, -26, -2),
              0.965f, -19, 47, -4, 8, -8),
     400, 300, MimoFace::Easing::Smooth},
    // F294: inhale, lifting both closed eyes together.
    {makePose(eye(-182, 7, 223, 25, -25, 2),
              eye(182, 6, 221, 26, -24, -2),
              0.983f, -16, 30, -3, 6, -7),
     750, 100, MimoFace::Easing::Smooth},
    // F351: exhale a little longer, easing the tilt before the handoff.
    {makePose(eye(-182, 9, 226, 24, -27, 2),
              eye(182, 8, 224, 25, -26, -2),
              0.967f, -11, 44, -2, 7, -5),
     850, 150, MimoFace::Easing::Smooth},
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
     MimoFace::PlaybackMode::Loop, kListeningBlink, kListeningMotion, true},
    {kThinkingFrames, frameCount(kThinkingFrames), MimoFace::PlaybackMode::Loop,
     kNoBlink, kThinkingMotion, true},
    {kHappyFrames, frameCount(kHappyFrames), MimoFace::PlaybackMode::Once,
     kNoBlink, kHappyMotion, false},
    {kExcitedFrames, frameCount(kExcitedFrames), MimoFace::PlaybackMode::Once,
     kNoBlink, kExcitedMotion, false},
    {kCuriousFrames, frameCount(kCuriousFrames), MimoFace::PlaybackMode::Once,
     kCuriousBlink, kCuriousMotion, false},
    {kConfusedFrames, frameCount(kConfusedFrames), MimoFace::PlaybackMode::Once,
     kNoBlink, kConfusedMotion, false},
    {kAngryFrames, frameCount(kAngryFrames), MimoFace::PlaybackMode::Once,
     kNoBlink, kAngryMotion, false},
    {kSurprisedFrames, frameCount(kSurprisedFrames),
     MimoFace::PlaybackMode::Once, kNoBlink, kSurprisedMotion, false},
    {kSadFrames, frameCount(kSadFrames), MimoFace::PlaybackMode::Once,
     kNoBlink, kSadMotion,
     false},
    {kSleepyFrames, frameCount(kSleepyFrames), MimoFace::PlaybackMode::Once,
     kNoBlink,
     kSleepyMotion, false},
    {kDizzyFrames, frameCount(kDizzyFrames), MimoFace::PlaybackMode::Once,
     kNoBlink,
     kDizzyMotion, false},
};

static_assert(sizeof(kExpressions) / sizeof(kExpressions[0]) ==
                  static_cast<size_t>(ExpressionId::Count),
              "Expression catalog must match ExpressionId");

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

// A glance above the right shoulder, a check back, then a smaller
// glance down to the left. Each row holds before travelling to the next.
// Keep this clock independent of the breath and of expression interruptions.
constexpr AttentionPose kIdleAttention[] = {
    // yaw, pitch, roll, gaze X/Y, hold and travel in ms
    {0, 0, 0, 0, 0, 950, 600},
    {13, -6, 3, 10, -5, 1150, 500},
    {0, 0, 0, 0, 0, 2750, 550},
    {-10, 4, -2, -8, 3, 850, 550},
    {-6, -3, -1, -5, -3, 1050, 500},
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
            const auto &next = kIdleAttention[(index + 1) % count];
            const float t = cursor / static_cast<float>(pose.transitionMs);
            // Fix the gaze in the first 100-120 ms. As the head catches
            // up, ease the eyes back so the focus stays on the same spot.
            const float eyes = smootherStep(t * 5.0f);
            const float head = smootherStep((t - 0.14f) / 0.86f);
            const float lead = eyes - head;
            auto sample = mixAttention(pose, next, head);
            sample.eyeX += (next.eyeX - pose.eyeX) * lead * 1.55f;
            sample.eyeY += (next.eyeY - pose.eyeY) * lead * 1.4f;
            // Dip through the turn and let the roll arrive last.
            sample.pitch += 2.0f * sinf(kPi * head);
            sample.roll = mimoMath::mix(pose.roll, next.roll,
                                        smootherStep((t - 0.26f) / 0.74f));
            return sample;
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
            mimoMath::mix(from.pupilY, to.pupilY, amount),
            mimoMath::mix(from.pupilScale, to.pupilScale, amount)};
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

    // An input may interrupt between frames; start from the live pose.
    sampleCurrentPose(nowMs);

    // Explicit expression playback always takes precedence over the ambient
    // overlay, including a direct request to return to Idle.
    ambientScheduled_ = false;
    ambientPlaybackActive_ = false;
    observingActive_ = false;
    // Returning to the resting face is part of the preceding performance.
    if (expression != ExpressionId::Idle)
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
    if (returnToBase_) {
        play(baseExpression_, nowMs, spec(baseExpression_).defaultPlaybackMode,
             false);
    }
}

ExpressionId MimoFace::adjacentExpression(int8_t direction) const {
    int index = static_cast<int>(browseExpression_) + (direction < 0 ? -1 : 1);
    const int lastBrowsableExpression =
        static_cast<int>(ExpressionId::Count) - 1;
    if (index > lastBrowsableExpression)
        index = 1;
    if (index <= 0)
        index = lastBrowsableExpression;
    return static_cast<ExpressionId>(index);
}

bool MimoFace::showFromCommand(const String &rawCommand, uint32_t nowMs) {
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
    const float pupilRadius =
        0.50f * eye.pupilScale * clamp01((ry / rx - 0.25f) * 2.4f);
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
        // Let the pupils find the target before the whole face turns.
        // Yield to the observing clip and to direct input.
        const float pupilX = attention.eyeX * 0.019f;
        const float pupilY = attention.eyeY * 0.021f;
        float gazeWeight = chargingAnimationActive_ ? 0.0f : attentionWeight_;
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
                gazeWeight *= 1.0f - observing.weight;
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
        renderedPose.leftEye.pupilX += pupilX * gazeWeight;
        renderedPose.rightEye.pupilX += pupilX * gazeWeight;
        renderedPose.leftEye.pupilY += pupilY * gazeWeight;
        renderedPose.rightEye.pupilY += pupilY * gazeWeight;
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
        if (ambientPlaybackActive_ || observingActive_) {
            play(baseExpression_, nowMs,
                 spec(baseExpression_).defaultPlaybackMode, false, 180);
        }
    }
    if (chargingAnimationActive_ || ambientInteraction) {
        ambientScheduled_ = false;
    } else if (targetExpression_ == ExpressionId::Idle &&
               baseExpression_ == ExpressionId::Idle &&
               !observingActive_) {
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
