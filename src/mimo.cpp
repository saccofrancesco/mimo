// SPDX-License-Identifier: MIT

#include "mimo.h"

#include <algorithm>
#include <cmath>

namespace {

constexpr float kPi = 3.14159265358979323846f;
// All pose dimensions use a device-independent 1000 x 1000 design space.
// The 400 x 400 circular composition uses a 0.4 render scale.
constexpr float kDesignSize = 1000.0f;
constexpr float kEyeSizeMultiplier = 1.30f;
constexpr uint32_t kFrameIntervalUs = 16667;
constexpr uint16_t kDoubleBlinkGapMs = 120;
constexpr uint16_t kObservingDurationMs = 2400;
constexpr uint8_t kAmbientObservingWeight = 55;
constexpr uint8_t kAmbientThinkingWeight = 22;
constexpr uint8_t kAmbientHappyWeight = 17;
constexpr uint8_t kAmbientSleepyWeight = 6;
constexpr uint16_t kBackground = TFT_BLACK;
constexpr uint16_t kEyeColor = TFT_WHITE;
constexpr uint16_t kStatusBackground = 0x1082;
constexpr uint16_t kStatusBorder = 0x3186;
constexpr uint16_t kChargingGreen = 0x5F0E;
constexpr uint16_t kChargingAnimationDurationMs = 2400;
// Gray outlines separate the moving rings and sparks in the dizzy effect.
constexpr uint16_t kEyeEdgeColor = 0x738E;
constexpr float kTouchTravelX = 70.0f;
constexpr float kTouchTravelY = 56.0f;
constexpr float kTiltTravelX = 112.0f;
constexpr float kTiltTravelY = 92.0f;
constexpr float kTiltLeadTravelX = 34.0f;
constexpr float kTiltLeadTravelY = 28.0f;
constexpr float kShakeTravelX = 58.0f;
constexpr float kShakeTravelY = 44.0f;

static_assert(kAmbientObservingWeight + kAmbientThinkingWeight +
                      kAmbientHappyWeight + kAmbientSleepyWeight ==
                  100,
              "Ambient action weights must total 100 percent");

// Eye shapes use design units. Bend lifts the ends when negative and the
// middle when positive. Lid and pupil coordinates are fractions of eye size.
MimoFace::EyePose eye(float x, float y, float width, float height,
                      float bend = 0, float angle = 0, float lid = 0,
                      float pupilX = 0, float pupilY = 0) {
    return {x, y, width, height, bend, angle, lid, pupilX, pupilY};
}

MimoFace::Pose makePose(const MimoFace::EyePose &left,
                        const MimoFace::EyePose &right, float faceScale = 1.0f,
                        float faceX = 0.0f, float faceY = -8.0f,
                        float headYaw = 0.0f, float headPitch = 0.0f,
                        float headRoll = 0.0f) {
    return {left, right, faceScale, faceX, faceY, headYaw, headPitch, headRoll};
}

MimoFace::Oscillator oscillator(float offset, float amplitude,
                                float angularFrequency, float phase = 0.0f) {
    return {offset, amplitude, angularFrequency, phase};
}

MimoFace::MotionProfile makeMotion(
    const MimoFace::Oscillator &faceX, const MimoFace::Oscillator &faceY,
    const MimoFace::Oscillator &eyeX, const MimoFace::Oscillator &eyeY,
    const MimoFace::Oscillator &scale, uint16_t blendInMs = 180,
    uint16_t blendOutMs = 240) {
    return {faceX, faceY, eyeX, eyeY, scale, blendInMs, blendOutMs};
}

// Each expression has its own subtle movement and blink rhythm.
const MimoFace::MotionProfile kIdleMotion =
    makeMotion(oscillator(0.0f, 0.0f, 0.0f), oscillator(0.0f, 3.2f, 1.15f),
               oscillator(0.0f, 0.0f, 0.0f), oscillator(0.0f, 0.0f, 0.0f),
               oscillator(1.0f, 0.0045f, 1.05f));

const MimoFace::MotionProfile kHappyMotion = makeMotion(
    oscillator(0.0f, 0.0f, 0.0f), oscillator(0.0f, 2.0f, 4.0f),
    oscillator(0.0f, 3.5f, 1.1f), oscillator(0.0f, 2.0f, 0.9f, kPi * 0.5f),
    oscillator(1.0f, 0.008f, 2.4f));

const MimoFace::MotionProfile kAngryMotion =
    makeMotion(oscillator(0.0f, 2.0f, 22.0f), oscillator(1.5f, 2.0f, 3.0f),
               oscillator(0.0f, 3.6f, 32.0f), oscillator(0.0f, 0.8f, 2.0f),
               oscillator(1.0f, 0.004f, 2.0f), 150, 220);

const MimoFace::MotionProfile kSurprisedMotion = makeMotion(
    oscillator(0.0f, 1.5f, 2.2f), oscillator(-1.0f, 3.0f, 2.0f),
    oscillator(0.0f, 1.5f, 1.4f), oscillator(0.0f, 1.0f, 1.2f, kPi * 0.5f),
    oscillator(1.0f, 0.004f, 4.0f), 120, 260);

const MimoFace::MotionProfile kSleepyMotion =
    makeMotion(oscillator(0.0f, 0.0f, 0.0f), oscillator(9.0f, 4.0f, 0.9f),
               oscillator(0.0f, 0.0f, 0.0f), oscillator(0.0f, 0.0f, 0.0f),
               oscillator(1.0f, 0.003f, 0.7f), 320, 420);

const MimoFace::MotionProfile kDizzyMotion =
    makeMotion(oscillator(0.0f, 5.0f, 6.0f), oscillator(0.0f, 7.0f, 6.4f),
               oscillator(0.0f, 5.0f, 7.0f), oscillator(0.0f, 4.0f, 8.8f),
               oscillator(1.0f, 0.012f, 4.2f), 140, 300);

const MimoFace::MotionProfile kListeningMotion =
    makeMotion(oscillator(0.0f, 1.2f, 0.65f), oscillator(-1.0f, 2.5f, 0.85f),
               oscillator(0.0f, 2.4f, 0.72f), oscillator(0.0f, 1.5f, 0.58f),
               oscillator(1.0f, 0.0035f, 0.95f), 280, 360);

const MimoFace::MotionProfile kThinkingMotion = makeMotion(
    oscillator(0.0f, 2.8f, 0.52f), oscillator(-2.0f, 3.0f, 0.68f),
    oscillator(0.0f, 4.0f, 0.63f), oscillator(-2.0f, 2.6f, 0.49f, kPi * 0.5f),
    oscillator(1.0f, 0.003f, 0.72f), 320, 420);

const MimoFace::MotionProfile kCuriousMotion =
    makeMotion(oscillator(0.0f, 2.0f, 0.9f), oscillator(-1.0f, 3.5f, 1.15f),
               oscillator(0.0f, 3.0f, 0.8f), oscillator(0.0f, 2.0f, 0.7f),
               oscillator(1.0f, 0.006f, 1.25f), 160, 300);

const MimoFace::MotionProfile kConfusedMotion =
    makeMotion(oscillator(0.0f, 6.0f, 4.2f), oscillator(0.0f, 2.0f, 1.1f),
               oscillator(0.0f, 3.5f, 3.8f), oscillator(0.0f, 1.5f, 1.3f),
               oscillator(1.0f, 0.004f, 1.0f), 170, 320);

const MimoFace::MotionProfile kExcitedMotion =
    makeMotion(oscillator(0.0f, 3.5f, 6.8f), oscillator(0.0f, 3.0f, 4.5f),
               oscillator(0.0f, 4.0f, 5.2f), oscillator(0.0f, 3.0f, 4.8f),
               oscillator(1.0f, 0.014f, 6.2f), 110, 260);

const MimoFace::MotionProfile kSadMotion =
    makeMotion(oscillator(0.0f, 1.2f, 0.55f), oscillator(8.0f, 3.5f, 0.72f),
               oscillator(0.0f, 1.2f, 0.48f), oscillator(2.0f, 1.0f, 0.5f),
               oscillator(1.0f, 0.0025f, 0.62f), 300, 460);

const MimoFace::MotionProfile kExitMotion = makeMotion(
    oscillator(0.0f, 0.0f, 0.0f), oscillator(0.0f, 0.0f, 0.0f),
    oscillator(0.0f, 0.0f, 0.0f), oscillator(0.0f, 0.0f, 0.0f),
    oscillator(1.0f, 0.0f, 0.0f), 100, 0);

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
const MimoFace::Keyframe kIdleFrames[] = {
    {makePose(eye(-190, 0, 202, 275, 2),
              eye(190, 2, 197, 269, 2)),
     460, 1050, MimoFace::Easing::Smooth},
    {makePose(eye(-191, -4, 197, 290, 2),
              eye(191, -3, 193, 282, 2), 1, 0, -13),
     860, 100, MimoFace::Easing::Smooth},
    {makePose(eye(-190, 3, 206, 263, 4),
              eye(189, 5, 201, 257, 4), 1, 0, -4),
     1050, 750, MimoFace::Easing::Smooth},
};

// Catch a sound on the right, turn after it, then wait for the echo.
const MimoFace::Keyframe kListeningFrames[] = {
    {makePose(eye(-188, 0, 197, 219, 0, 0, 0.12f, 0.48f),
              eye(190, -9, 195, 302, 0, 0, 0, 0.55f)),
     125, 110, MimoFace::Easing::Snappy},
    {makePose(eye(-183, 4, 162, 210, 0, 0, 0.12f, 0.2f),
              eye(187, -9, 213, 323, 0, 0, 0, 0.22f), 1, 4, -7, 14, -3, -5),
     350, 1100, MimoFace::Easing::Smooth},
    {makePose(eye(-189, 0, 192, 258, 0, 0, 0, -0.12f),
              eye(188, -5, 201, 284, 0, 0, 0, -0.1f), 1, 0, -8, 3, 0, -2),
     510, 560, MimoFace::Easing::Smooth},
};

// Look up to count, lose the count, then find the spot again.
const MimoFace::Keyframe kThinkingFrames[] = {
    {makePose(eye(-181, 1, 205, 232, 0, -6, 0.24f, -0.36f, -0.57f),
              eye(181, -9, 188, 292, 0, 4, 0.08f, -0.42f, -0.57f),
              1, -6, -6, -5, -3, -3),
     180, 580, MimoFace::Easing::Snappy},
    {makePose(eye(-172, 6, 221, 163, 3, -7, 0.42f, 0.12f, -0.2f),
              eye(179, -5, 183, 247, 0, 1, 0.14f, 0.08f, -0.28f)),
     260, 240, MimoFace::Easing::Smooth},
    {makePose(eye(-179, 2, 207, 215, 0, -4, 0.32f, 0.52f, -0.65f),
              eye(177, -10, 198, 293, 0, 2, 0.07f, 0.55f, -0.63f)),
     95, 320, MimoFace::Easing::Snappy},
    {makePose(eye(-181, -1, 203, 233, 0, 0, 0.25f, 0.19f, -0.48f),
              eye(180, -6, 190, 268, 0, 1, 0.12f, 0.23f, -0.52f),
              1, 2, -9, 5, -4, 2),
     480, 760, MimoFace::Easing::Smooth},
};

// One eye starts smiling before the other catches up.
const MimoFace::Keyframe kHappyFrames[] = {
    {makePose(eye(-185, 8, 218, 156, 18, -5),
              eye(188, 4, 207, 204, 8, 3), 0.99f, 0, 6),
     140, 35, MimoFace::Easing::Smooth},
    {makePose(eye(-184, -8, 246, 52, 58, -6),
              eye(188, -2, 217, 126, 37, 5), 1, 0, -9, 0, 0, -2),
     155, 30, MimoFace::Easing::Snappy},
    {makePose(eye(-184, -6, 241, 47, 54, -3),
              eye(184, -7, 242, 51, 59, 3), 1.02f, 0, -20),
     205, 620, MimoFace::Easing::Smooth},
    {makePose(eye(-183, -3, 226, 62, 47, -2),
              eye(186, -1, 232, 57, 51, 4), 1, 0, -8),
     340, 350, MimoFace::Easing::Smooth},
};

// Crouch, hop left, land wide, then make a smaller hop to the right.
const MimoFace::Keyframe kExcitedFrames[] = {
    {makePose(eye(-176, 12, 230, 124, 15, -9),
              eye(176, 12, 230, 133, 15, 7), 0.98f, 0, 27),
     150, 40, MimoFace::Easing::Smooth},
    {makePose(eye(-170, -10, 157, 351, 3, -7),
              eye(179, -4, 170, 331, 3, 5), 1, -24, -84, 0, 0, -5),
     205, 20, MimoFace::Easing::Snappy},
    {makePose(eye(-178, 14, 252, 116, 29, -4),
              eye(180, 10, 244, 125, 22, 6), 1, -18, 35),
     175, 45, MimoFace::Easing::Fall},
    {makePose(eye(-180, -4, 184, 307, 4, -4),
              eye(178, -8, 168, 325, 6, 4), 1, 27, -52, 0, 0, 5),
     225, 35, MimoFace::Easing::Snappy},
    {makePose(eye(-182, 4, 230, 145, 26),
              eye(181, 7, 238, 133, 32), 1, 15, 19),
     175, 0, MimoFace::Easing::Fall},
    {makePose(eye(-185, 0, 219, 101, 44, -4),
              eye(184, -3, 220, 103, 48, 3), 1, 7, -8),
     240, 420, MimoFace::Easing::Smooth},
};

// Peer around the rim, bringing the near eye closer after the glance.
const MimoFace::Keyframe kCuriousFrames[] = {
    {makePose(eye(-185, 4, 200, 234, 0, 0, 0.1f, 0.56f),
              eye(182, -3, 198, 276, 0, 0, 0, 0.57f)),
     125, 130, MimoFace::Easing::Snappy},
    {makePose(eye(-171, 8, 153, 190, 0, -9, 0.14f, 0.4f),
              eye(180, -7, 232, 309, 0, 8, 0, 0.36f),
              1.02f, 19, -9, 14, -4, -7),
     430, 80, MimoFace::Easing::Smooth},
    {makePose(eye(-172, 10, 164, 203, 0, -7, 0.13f, 0.28f),
              eye(177, -11, 247, 326, 0, 7, 0, 0.21f),
              1.03f, 20, -7, 13, -4, -8),
     220, 780, MimoFace::Easing::Spring},
    {makePose(eye(-177, 4, 180, 224, 0, -3, 0.1f, 0.1f),
              eye(181, -5, 216, 279, 0, 4, 0, 0.15f), 1, 7, -7, 5, 0, -4),
     290, 270, MimoFace::Easing::Smooth},
};

// One eye challenges the other, then both look inward.
const MimoFace::Keyframe kConfusedFrames[] = {
    {makePose(eye(-185, -10, 196, 307, 0, -9, 0, 0.32f),
              eye(181, 9, 225, 171, 2, 8, 0.35f, -0.3f), 1, 0, -5, 0, 0, -7),
     210, 280, MimoFace::Easing::Smooth},
    {makePose(eye(-181, 0, 207, 182, 2, 4, 0.22f, 0.48f),
              eye(181, 0, 211, 196, 2, -4, 0.24f, -0.5f)),
     90, 80, MimoFace::Easing::Snappy},
    {makePose(eye(-182, 10, 222, 157, 2, -7, 0.33f, 0.2f),
              eye(182, -11, 191, 303, 0, 8, 0, -0.2f), 1, 3, -3, 0, 0, 8),
     240, 360, MimoFace::Easing::Spring},
    {makePose(eye(-170, 1, 211, 225, 1, -7, 0.21f, 0.53f),
              eye(170, 2, 202, 242, 1, 5, 0.16f, -0.51f), 1, 0, 1),
     330, 580, MimoFace::Easing::Smooth},
};

// Draw back in disbelief, screw the lids down, then shove forward.
const MimoFace::Keyframe kAngryFrames[] = {
    {makePose(eye(-185, -4, 192, 275, 0, 8, 0.18f),
              eye(185, -4, 192, 275, 0, -8, 0.18f), 0.92f, 0, -6),
     180, 110, MimoFace::Easing::Smooth},
    {makePose(eye(-161, 0, 226, 152, 0, 19, 0.49f),
              eye(163, 0, 226, 153, 0, -19, 0.49f), 0.99f, 0, 10),
     205, 95, MimoFace::Easing::Smooth},
    {makePose(eye(-158, -3, 226, 247, 0, 23, 0.39f, 0, -0.22f),
              eye(158, -3, 226, 247, 0, -23, 0.39f, 0, -0.22f), 1.12f, 0, 4),
     170, 710, MimoFace::Easing::Snappy},
    {makePose(eye(-167, 3, 217, 203, 0, 17, 0.36f),
              eye(169, 2, 219, 211, 0, -16, 0.34f), 1.03f, 0, 8),
     370, 320, MimoFace::Easing::Smooth},
};

// Flinch shut, shoot upward, then freeze with round eyes.
const MimoFace::Keyframe kSurprisedFrames[] = {
    {makePose(eye(-183, 0, 227, 39, -17),
              eye(183, 1, 225, 44, -16), 0.98f, 0, 9),
     85, 30, MimoFace::Easing::Snappy},
    {makePose(eye(-182, -8, 180, 355),
              eye(182, -12, 187, 372), 1, 0, -47),
     115, 45, MimoFace::Easing::Snappy},
    {makePose(eye(-186, -4, 251, 264),
              eye(186, -4, 250, 265), 1.04f, 0, -19),
     190, 880, MimoFace::Easing::Smooth},
    {makePose(eye(-184, 0, 224, 250, 0, 0, 0, -0.25f),
              eye(184, 1, 225, 249, 0, 0, 0, -0.25f), 1, 0, -9),
     350, 280, MimoFace::Easing::Smooth},
};

// Try to look up, then let the gaze and the head fall separately.
const MimoFace::Keyframe kSadFrames[] = {
    {makePose(eye(-178, -2, 197, 246, 0, -15, 0.14f, 0, -0.42f),
              eye(178, 0, 197, 250, 0, 15, 0.14f, 0, -0.4f), 1, 0, -7),
     290, 200, MimoFace::Easing::Smooth},
    {makePose(eye(-175, 5, 211, 222, 0, -17, 0.25f, 0, 0.65f),
              eye(177, 7, 209, 211, 0, 16, 0.29f, 0, 0.65f), 1, 0, -5),
     220, 150, MimoFace::Easing::Smooth},
    {makePose(eye(-169, 7, 213, 191, -8, -18, 0.32f, 0, 0.5f),
              eye(172, 10, 209, 184, -9, 16, 0.33f, 0, 0.52f),
              0.96f, -8, 37, -3, 7, -3),
     540, 480, MimoFace::Easing::Fall},
    {makePose(eye(-171, 7, 210, 185, -7, -15, 0.32f, -0.1f, 0.42f),
              eye(171, 9, 212, 182, -8, 14, 0.34f, -0.1f, 0.43f),
              0.97f, -5, 30, -2, 5, -2),
     530, 600, MimoFace::Easing::Smooth},
};

// Nod off, peek through one lid, then give in.
const MimoFace::Keyframe kSleepyFrames[] = {
    {makePose(eye(-184, 8, 209, 210, -6, 2, 0.49f, 0, 0.5f),
              eye(185, 6, 205, 228, -5, -1, 0.44f, 0, 0.45f), 1, 0, 7),
     470, 250, MimoFace::Easing::Smooth},
    {makePose(eye(-182, 15, 227, 36, -26, 4),
              eye(180, 14, 224, 39, -24, -4), 0.99f, 3, 30, 0, 5, 4),
     420, 360, MimoFace::Easing::Fall},
    {makePose(eye(-181, 13, 220, 44, -21, 3),
              eye(183, -1, 191, 193, 0, -3, 0.31f, -0.3f), 1, 0, 8, 0, 0, 1),
     135, 230, MimoFace::Easing::Snappy},
    {makePose(eye(-181, 18, 226, 29, -22, 4),
              eye(181, 16, 226, 31, -25, -2), 0.98f, 4, 34, 0, 6, 5),
     680, 950, MimoFace::Easing::Smooth},
};

// The face lists past center and traces a lopsided loop back.
const MimoFace::Keyframe kDizzyFrames[] = {
    {makePose(eye(-175, 0, 219, 226),
              eye(181, 0, 257, 258), 1, -29, -10, 0, 0, -13),
     230, 60, MimoFace::Easing::Smooth},
    {makePose(eye(-179, 0, 245, 248),
              eye(176, 0, 218, 224), 1, -5, 29, 0, 0, -3),
     240, 0, MimoFace::Easing::Smooth},
    {makePose(eye(-180, 0, 260, 261),
              eye(176, 0, 220, 225), 1, 30, 2, 0, 0, 12),
     210, 70, MimoFace::Easing::Smooth},
    {makePose(eye(-177, 0, 230, 239),
              eye(179, 0, 249, 252), 1, 4, -25, 0, 0, 2),
     280, 160, MimoFace::Easing::Smooth},
};

// Dip, look back over one shoulder, then pinch down to a point.
const MimoFace::Keyframe kExitFrames[] = {
    {makePose(eye(-177, 1, 219, 153, 9),
              eye(177, 0, 219, 161, 9), 1, 0, 18),
     140, 55, MimoFace::Easing::Smooth},
    {makePose(eye(-166, -2, 175, 261, 0, -3, 0, -0.51f),
              eye(171, -6, 188, 272, 0, 3, 0, -0.49f),
              0.93f, 19, -24, 8, -2, 4),
     190, 100, MimoFace::Easing::Snappy},
    {makePose(eye(-105, 2, 160, 79, -4),
              eye(105, 1, 158, 76, -4), 0.49f, 4, 10),
     230, 0, MimoFace::Easing::Fall},
    {makePose(eye(-23, 0, 45, 43),
              eye(23, 0, 45, 43), 0.13f, 0, 12),
     125, 30, MimoFace::Easing::Snappy},
};

// Keep this catalog in ExpressionId order so an ID maps to its specification.
const MimoFace::ExpressionSpec kExpressions[] = {
    {"IDLE", kIdleFrames, 3, MimoFace::PlaybackMode::Loop, kNaturalBlink,
     kIdleMotion, true},
    {"LISTENING", kListeningFrames, 3, MimoFace::PlaybackMode::Loop,
     kAttentiveBlink, kListeningMotion, true},
    {"THINKING", kThinkingFrames, 4, MimoFace::PlaybackMode::Loop,
     kThoughtfulBlink, kThinkingMotion, true},
    {"HAPPY", kHappyFrames, 4, MimoFace::PlaybackMode::Once, kExpressiveBlink,
     kHappyMotion, false},
    {"EXCITED", kExcitedFrames, 6, MimoFace::PlaybackMode::Once,
     kExpressiveBlink, kExcitedMotion, false},
    {"CURIOUS", kCuriousFrames, 4, MimoFace::PlaybackMode::Once,
     kAttentiveBlink, kCuriousMotion, false},
    {"CONFUSED", kConfusedFrames, 4, MimoFace::PlaybackMode::Once,
     kFocusedBlink, kConfusedMotion, false},
    {"ANGRY", kAngryFrames, 4, MimoFace::PlaybackMode::Once, kFocusedBlink,
     kAngryMotion, false},
    {"SURPRISED", kSurprisedFrames, 4, MimoFace::PlaybackMode::Once, kNoBlink,
     kSurprisedMotion, false},
    {"SAD", kSadFrames, 4, MimoFace::PlaybackMode::Once, kSoftBlink, kSadMotion,
     false},
    {"SLEEPY", kSleepyFrames, 4, MimoFace::PlaybackMode::Once, kNoBlink,
     kSleepyMotion, false},
    {"DIZZY", kDizzyFrames, 4, MimoFace::PlaybackMode::Once, kNoBlink,
     kDizzyMotion, false},
    {"EXIT", kExitFrames, 4, MimoFace::PlaybackMode::Once, kNoBlink,
     kExitMotion, false},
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

const AttentionPose kIdleAttention[] = {
    {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 4200, 620},
    {24.0f, -10.0f, 4.8f, 12.0f, -5.0f, 5200, 560},
    {-20.0f, 14.0f, -5.5f, -10.0f, 7.0f, 3600, 520},
    {11.0f, -16.0f, 2.2f, 6.0f, -8.0f, 4500, 500},
    {-27.0f, -4.0f, -4.0f, -12.0f, 1.0f, 5000, 640},
};

float mixFloat(float from, float to, float amount) {
    return from + (to - from) * amount;
}

AttentionPose mixAttention(const AttentionPose &from, const AttentionPose &to,
                           float amount) {
    return {mixFloat(from.yaw, to.yaw, amount),
            mixFloat(from.pitch, to.pitch, amount),
            mixFloat(from.roll, to.roll, amount),
            mixFloat(from.eyeX, to.eyeX, amount),
            mixFloat(from.eyeY, to.eyeY, amount),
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
            mixFloat(kLeadLeftWidth, kFollowLeftWidth, progress);
        rightWidth =
            mixFloat(kLeadRightWidth, kFollowRightWidth, progress);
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
            mixFloat(kFollowLeftWidth, kSettleLeftWidth, progress);
        rightWidth =
            mixFloat(kFollowRightWidth, kSettleRightWidth, progress);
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
    return mixFloat(previous, next, progress);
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
    const auto mix = [amount](float a, float b) {
        return a + (b - a) * amount;
    };
    return {mix(from.faceX, to.faceX), mix(from.faceY, to.faceY),
            mix(from.eyeX, to.eyeX), mix(from.eyeY, to.eyeY),
            mix(from.scale, to.scale)};
}

// Apply head rotation to each eye before computing its display bounds.
void projectEyeOntoHead(MimoFace::EyePose &eye, float side, float headYaw,
                        float headPitch, float headRoll) {
    const float yaw = std::max(-1.0f, std::min(1.0f, headYaw / 35.0f));
    const float pitch = std::max(-1.0f, std::min(1.0f, headPitch / 28.0f));
    const float horizontalCompression = 1.0f - fabsf(yaw) * 0.16f;
    const float depthScale =
        std::max(0.74f, 1.0f + side * yaw * 0.16f - fabsf(pitch) * 0.03f);

    eye.x = eye.x * horizontalCompression + yaw * 82.0f;
    eye.y += pitch * 62.0f;
    eye.width *= depthScale * (1.0f - fabsf(yaw) * 0.10f);
    eye.height *= depthScale * (1.0f - fabsf(pitch) * 0.05f);

    const float rollRadians = headRoll * kPi / 180.0f;
    const float rotatedX =
        eye.x * cosf(rollRadians) - eye.y * sinf(rollRadians);
    const float rotatedY =
        eye.x * sinf(rollRadians) + eye.y * cosf(rollRadians);
    eye.x = rotatedX;
    eye.y = rotatedY;
    eye.angle += headRoll + yaw * 7.0f + side * yaw * 3.5f;
}

bool deadlineReached(uint32_t now, uint32_t deadline) {
    return deadline != 0 && static_cast<int32_t>(now - deadline) >= 0;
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
    expressionStartedMs_ = nowMs;
    startKeyframe(0, nowMs);
    scheduleNextBlink(nowMs, true);
    forceRender_ = true;
    requiresFullClear_ = true;
    return ready_;
}

const MimoFace::ExpressionSpec &MimoFace::spec(ExpressionId expression) {
    const size_t index = std::min(static_cast<size_t>(expression),
                                  static_cast<size_t>(ExpressionId::Count) - 1);
    return kExpressions[index];
}

const char *MimoFace::activeName() const {
    return spec(targetExpression_).name;
}

float MimoFace::ease(Easing easingMode, float progress) {
    const float value = clamp01(progress);
    if (easingMode == Easing::Fall)
        return value * value;
    if (easingMode == Easing::Snappy) {
        const float inverse = 1.0f - value;
        return 1.0f - inverse * inverse * inverse;
    }
    if (easingMode == Easing::Spring) {
        if (value >= 1.0f)
            return 1.0f;
        return 1.0f - expf(-6.5f * value) * cosf(10.0f * value);
    }
    return smootherStep(value);
}

MimoFace::EyePose MimoFace::interpolateEye(const EyePose &from,
                                           const EyePose &to, float amount) {
    const auto mix = [amount](float a, float b) {
        return a + (b - a) * amount;
    };
    return {mix(from.x, to.x),
            mix(from.y, to.y),
            mix(from.width, to.width),
            mix(from.height, to.height),
            mix(from.bend, to.bend),
            mix(from.angle, to.angle),
            mix(from.lid, to.lid),
            mix(from.pupilX, to.pupilX),
            mix(from.pupilY, to.pupilY)};
}

MimoFace::Pose MimoFace::interpolate(const Pose &from, const Pose &to,
                                     float progress, Easing easingMode) {
    const float amount = ease(easingMode, progress);
    const auto mix = [amount](float a, float b) {
        return a + (b - a) * amount;
    };
    return {interpolateEye(from.leftEye, to.leftEye, amount),
            interpolateEye(from.rightEye, to.rightEye, amount),
            mix(from.faceScale, to.faceScale),
            mix(from.faceX, to.faceX),
            mix(from.faceY, to.faceY),
            mix(from.headYaw, to.headYaw),
            mix(from.headPitch, to.headPitch),
            mix(from.headRoll, to.headRoll)};
}

// Public playback methods choose the target expression and manage its return
// to the persistent base expression.
void MimoFace::show(ExpressionId expression, uint32_t nowMs, bool autoReturn,
                    uint16_t firstTransitionMs) {
    if (!ready_)
        return;

    browseExpression_ = expression;
    const ExpressionSpec &expressionSpec = spec(expression);
    if (expressionSpec.persistent) {
        baseExpression_ = expression;
        play(expression, nowMs, expressionSpec.defaultPlaybackMode, false,
             firstTransitionMs);
        return;
    }

    const PlaybackMode mode =
        autoReturn ? PlaybackMode::Once : expressionSpec.defaultPlaybackMode;
    play(expression, nowMs, mode, autoReturn, firstTransitionMs);
}

void MimoFace::dismiss(uint32_t nowMs) {
    if (!ready_)
        return;

    releaseTouch();
    releaseSwipe();
    setTiltTarget(0.0f, 0.0f);
    setShakeTarget(0.0f, 0.0f, 0.0f);
    batteryVisibleUntilMs_ = 0;
    batteryRevealWeight_ = 0.0f;
    batteryCharging_ = false;
    chargingAnimationActive_ = false;
    play(ExpressionId::Exit, nowMs, PlaybackMode::Once, false);
}

void MimoFace::play(ExpressionId expression, uint32_t nowMs, PlaybackMode mode,
                    bool returnToBase, uint16_t firstTransitionMs) {
    if (!ready_)
        return;

    // Explicit expression playback always takes precedence over the ambient
    // overlay, including a direct request to return to Idle.
    ambientActionPending_ = false;
    ambientPlaybackActive_ = false;
    observingStartedMs_ = 0;
    targetExpression_ = expression;
    // show() keeps persistent expressions active, while direct play() callers
    // may deliberately request one cycle followed by the base expression.
    returnToBase_ = returnToBase;
    activePlaybackMode_ = returnToBase_ ? PlaybackMode::Once : mode;
    playbackDirection_ = 1;
    playbackComplete_ = false;
    expressionStartedMs_ = nowMs;
    expressionEndsAtMs_ = 0;
    if (returnToBase_) {
        const ExpressionSpec &expressionSpec = spec(expression);
        expressionEndsAtMs_ = nowMs;
        for (uint8_t index = 0; index < expressionSpec.keyframeCount; ++index) {
            expressionEndsAtMs_ +=
                expressionSpec.keyframes[index].transitionMs +
                expressionSpec.keyframes[index].holdMs;
        }
    }
    scheduleNextBlink(nowMs, true);
    startKeyframe(0, nowMs, firstTransitionMs);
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

void MimoFace::advanceTimeline(uint32_t nowMs) {
    if (playbackComplete_)
        return;

    const ExpressionSpec &expression = spec(targetExpression_);
    const Keyframe &keyframe = expression.keyframes[activeKeyframeIndex_];
    const uint32_t keyframeEndsAt =
        transitionStartedMs_ + transitionDurationMs_ + keyframe.holdMs;
    if (!deadlineReached(nowMs, keyframeEndsAt))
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
        static_cast<int>(ExpressionId::Exit) - 1;
    if (index > lastBrowsableExpression)
        index = 1;
    if (index <= 0)
        index = lastBrowsableExpression;
    return static_cast<ExpressionId>(index);
}

void MimoFace::next(uint32_t nowMs, uint16_t firstTransitionMs) {
    show(adjacentExpression(1), nowMs, true, firstTransitionMs);
}

void MimoFace::previous(uint32_t nowMs, uint16_t firstTransitionMs) {
    show(adjacentExpression(-1), nowMs, true, firstTransitionMs);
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
        std::max(-1.0f, std::min(1.0f, (screenX - halfWidth) / halfWidth));
    const float normalizedY =
        std::max(-1.0f, std::min(1.0f, (screenY - halfHeight) / halfHeight));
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
            : std::min(0.34f, fabsf(screenDeltaX) / 52.0f * 0.34f);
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
    const Pose &previewPose = spec(target).keyframes[0].pose;
    if (swipePreviewAmount_ > 0.01f) {
        currentPose_ = interpolate(currentPose_, previewPose,
                                   swipePreviewAmount_, Easing::Smooth);
    }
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
    tiltTargetX_ = std::max(-1.0f, std::min(1.0f, normalizedX)) * kTiltTravelX;
    tiltTargetY_ = std::max(-1.0f, std::min(1.0f, normalizedY)) * kTiltTravelY;
    tiltLeadTargetX_ =
        std::max(-1.0f, std::min(1.0f, motionLeadX)) * kTiltLeadTravelX;
    tiltLeadTargetY_ =
        std::max(-1.0f, std::min(1.0f, motionLeadY)) * kTiltLeadTravelY;
}

void MimoFace::setShakeTarget(float normalizedX, float normalizedY,
                              float intensity) {
    shakeIntensityTarget_ = clamp01(intensity);
    shakeTargetX_ = std::max(-1.0f, std::min(1.0f, normalizedX)) *
                    kShakeTravelX * shakeIntensityTarget_;
    shakeTargetY_ = std::max(-1.0f, std::min(1.0f, normalizedY)) *
                    kShakeTravelY * shakeIntensityTarget_;
}

void MimoFace::showBattery(int32_t percentage, uint32_t nowMs,
                           uint16_t durationMs) {
    if (!ready_)
        return;

    if (ambientPlaybackActive_) {
        play(baseExpression_, nowMs,
             spec(baseExpression_).defaultPlaybackMode, false, 180);
    }
    ambientActionPending_ = false;
    observingStartedMs_ = 0;
    batteryLevel_ = static_cast<int16_t>(
        std::max<int32_t>(-1, std::min<int32_t>(100, percentage)));
    batteryVisibleUntilMs_ = nowMs + std::max<uint16_t>(1, durationMs);
    forceRender_ = true;
}

void MimoFace::setCharging(bool charging, int32_t percentage,
                           uint32_t nowMs) {
    if (!ready_)
        return;

    batteryLevel_ = static_cast<int16_t>(
        std::max<int32_t>(-1, std::min<int32_t>(100, percentage)));
    if (charging == batteryCharging_) {
        forceRender_ = true;
        return;
    }

    batteryCharging_ = charging;
    if (batteryCharging_) {
        batteryVisibleUntilMs_ = 0;
        chargingAnimationStartedMs_ = nowMs;
        chargingAnimationActive_ = true;
        ambientActionPending_ = false;
        observingStartedMs_ = 0;
        if (ambientPlaybackActive_) {
            play(baseExpression_, nowMs,
                 spec(baseExpression_).defaultPlaybackMode, false, 140);
        }
        scheduleNextBlink(nowMs, false);
    } else {
        batteryVisibleUntilMs_ = nowMs + 3200;
    }
    forceRender_ = true;
}

// Blend touch, motion, shake, and swipe into one spring-driven pose offset.
void MimoFace::updateInteraction(uint32_t nowMs) {
    if (lastInteractionUpdateMs_ == 0) {
        lastInteractionUpdateMs_ = nowMs;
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
    interactionVelocityX_ += ((targetX - interactionX_) * stiffness -
                              interactionVelocityX_ * damping) *
                             elapsedSeconds;
    interactionVelocityY_ += ((targetY - interactionY_) * stiffness -
                              interactionVelocityY_ * damping) *
                             elapsedSeconds;
    interactionX_ += interactionVelocityX_ * elapsedSeconds;
    interactionY_ += interactionVelocityY_ * elapsedSeconds;

    // High-pass IMU acceleration drives a faster spring than ordinary tilt.
    // The small overshoot is intentional: the face appears to have mass instead
    // of merely copying the device position at the instant a shake begins.
    constexpr float kShakeStiffness = 235.0f;
    constexpr float kShakeDamping = 18.0f;
    shakeVelocityX_ += ((shakeTargetX_ - shakeOffsetX_) * kShakeStiffness -
                        shakeVelocityX_ * kShakeDamping) *
                       elapsedSeconds;
    shakeVelocityY_ += ((shakeTargetY_ - shakeOffsetY_) * kShakeStiffness -
                        shakeVelocityY_ * kShakeDamping) *
                       elapsedSeconds;
    shakeOffsetX_ += shakeVelocityX_ * elapsedSeconds;
    shakeOffsetY_ += shakeVelocityY_ * elapsedSeconds;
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

    const auto updateHeadAxis = [elapsedSeconds, headStiffness,
                                 headDamping](float target, float &value,
                                              float &velocity) {
        velocity +=
            ((target - value) * headStiffness - velocity * headDamping) *
            elapsedSeconds;
        value += velocity * elapsedSeconds;
    };
    updateHeadAxis(targetYaw, headYaw_, headYawVelocity_);
    updateHeadAxis(targetPitch, headPitch_, headPitchVelocity_);
    updateHeadAxis(targetRoll, headRoll_, headRollVelocity_);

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
        swipeVelocityX_ +=
            ((swipeTargetX_ - swipeOffsetX_) * kSwipeReturnStiffness -
             swipeVelocityX_ * kSwipeReturnDamping) *
            elapsedSeconds;
        swipeVelocityY_ +=
            ((swipeTargetY_ - swipeOffsetY_) * kSwipeReturnStiffness -
             swipeVelocityY_ * kSwipeReturnDamping) *
            elapsedSeconds;
        swipeOffsetX_ += swipeVelocityX_ * elapsedSeconds;
        swipeOffsetY_ += swipeVelocityY_ * elapsedSeconds;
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

    const bool batteryVisible =
        batteryCharging_ || (batteryVisibleUntilMs_ != 0 &&
                             !deadlineReached(nowMs, batteryVisibleUntilMs_));
    const float batteryTarget = batteryVisible ? 1.0f : 0.0f;
    batteryRevealWeight_ +=
        (batteryTarget - batteryRevealWeight_) *
        std::min(1.0f, elapsedSeconds * 8.0f);
    if (!batteryVisible && batteryRevealWeight_ < 0.001f) {
        batteryRevealWeight_ = 0.0f;
        batteryVisibleUntilMs_ = 0;
    }
}

void MimoFace::invalidate() {
    forceRender_ = true;
    requiresFullClear_ = true;
    previousLeftBounds_.valid = false;
    previousRightBounds_.valid = false;
    previousBatteryBounds_.valid = false;
    nextFrameUs_ = 0;
}

// Blinks and occasional idle actions add life without requiring user input.
void MimoFace::scheduleNextBlink(uint32_t nowMs, bool useInitialDelay) {
    const BlinkSettings &blink = spec(targetExpression_).blink;
    blinkStartedMs_ = 0;
    secondBlinkPending_ = false;
    secondBlinkInProgress_ = false;
    if (!blink.enabled) {
        nextBlinkAtMs_ = 0;
        return;
    }

    // Alternate single and double blinks while idle. Expressions retain their
    // own blink cadence so a reaction is not interrupted by the idle accent.
    if (targetExpression_ == ExpressionId::Idle) {
        secondBlinkPending_ = nextIdleBlinkIsDouble_;
        nextIdleBlinkIsDouble_ = !nextIdleBlinkIsDouble_;
    }

    uint32_t delayMs = blink.initialDelayMs;
    if (!useInitialDelay) {
        delayMs = blink.minIntervalMs;
        if (blink.maxIntervalMs > blink.minIntervalMs) {
            delayMs += random(0, blink.maxIntervalMs - blink.minIntervalMs + 1);
        }
    }
    nextBlinkAtMs_ = nowMs + delayMs;
}

float MimoFace::blinkScale(uint32_t nowMs) {
    const BlinkSettings &blink = spec(targetExpression_).blink;
    if (!blink.enabled)
        return 1.0f;

    if (blinkStartedMs_ == 0 &&
        deadlineReached(nowMs, nextBlinkAtMs_)) {
        blinkStartedMs_ = nowMs;
    }
    if (blinkStartedMs_ == 0)
        return 1.0f;

    const uint32_t elapsed = nowMs - blinkStartedMs_;
    const uint32_t durationMs = blink.closeMs + blink.openMs;
    if (durationMs == 0 || elapsed >= durationMs) {
        if (secondBlinkPending_) {
            blinkStartedMs_ = 0;
            secondBlinkPending_ = false;
            secondBlinkInProgress_ = true;
            nextBlinkAtMs_ = nowMs + kDoubleBlinkGapMs;
        } else {
            if (secondBlinkInProgress_ &&
                targetExpression_ == ExpressionId::Idle) {
                ambientActionPending_ = true;
            }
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
    const float normalizedTiltX = tiltTargetX_ / kTiltTravelX;
    const float normalizedTiltY = tiltTargetY_ / kTiltTravelY;
    const float tiltMagnitude =
        sqrtf(normalizedTiltX * normalizedTiltX +
              normalizedTiltY * normalizedTiltY);
    return touchActive_ || swipeActive_ || tiltMagnitude > 0.12f ||
           shakeIntensityTarget_ > 0.08f;
}

void MimoFace::startPendingAmbientAction(uint32_t nowMs) {
    if (!ambientActionPending_)
        return;
    ambientActionPending_ = false;

    if (targetExpression_ != ExpressionId::Idle ||
        baseExpression_ != ExpressionId::Idle ||
        hasActiveAmbientInteraction()) {
        return;
    }

    const uint8_t roll = static_cast<uint8_t>(random(100));
    ExpressionId selectedExpression = ExpressionId::Idle;
    uint8_t threshold = kAmbientObservingWeight;
    if (roll < threshold) {
        observingMirrored_ = !observingMirrored_;
        observingStartedMs_ = nowMs;
        lastAmbientExpression_ = ExpressionId::Idle;
        return;
    }

    threshold += kAmbientThinkingWeight;
    if (roll < threshold) {
        selectedExpression = ExpressionId::Thinking;
    } else {
        threshold += kAmbientHappyWeight;
        selectedExpression = roll < threshold ? ExpressionId::Happy
                                              : ExpressionId::Sleepy;
    }

    // Replace an immediate repeat with the neutral Observing action. This
    // preserves variation without rerolling until a preferred result appears.
    if (selectedExpression == lastAmbientExpression_) {
        observingMirrored_ = !observingMirrored_;
        observingStartedMs_ = nowMs;
        lastAmbientExpression_ = ExpressionId::Idle;
        return;
    }

    play(selectedExpression, nowMs, PlaybackMode::Once, true);
    // The double blink already scheduled the following single blink before
    // this borrowed expression began. Restore that sequence on return to Idle.
    nextIdleBlinkIsDouble_ = false;
    ambientPlaybackActive_ = true;
    lastAmbientExpression_ = selectedExpression;
}

// Drawing helpers rasterize eyes and status without owning the expression
// timeline. render() clears old regions, or all pixels after invalidate().
void MimoFace::drawEye(const EyePose &eye, float centerX, float centerY,
                       float blink) {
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
        M5.Display.drawFastVLine(x, y0, y1 - y0 + 1, kEyeColor);
        const float dx = u - pupilX;
        if (fabsf(dx) < pupilRadius) {
            const float chord = sqrtf(pupilRadius * pupilRadius - dx * dx);
            const int darkTop = std::max(y0, static_cast<int>(
                ceilf(spine + (pupilY - chord) * ry)));
            const int darkBottom = std::min(y1, static_cast<int>(
                floorf(spine + (pupilY + chord) * ry)));
            if (darkTop <= darkBottom)
                M5.Display.drawFastVLine(x, darkTop, darkBottom - darkTop + 1,
                                         kBackground);
        }
    }
}

void MimoFace::drawDizzyEyePattern(const EyePose &eye, float centerX,
                                   float centerY, int8_t side, uint32_t nowMs) {
    const float eyeX = centerX + eye.x;
    const float eyeY = centerY + eye.y;
    const float radius = std::min(eye.width, eye.height) * 0.5f;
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
        M5.Display.fillCircle(layerX, layerY, layerRadius + 1, kEyeEdgeColor);
        M5.Display.fillCircle(layerX, layerY, layerRadius, kColors[index]);
    }
}

void MimoFace::drawDizzyLightning(const EyePose &eye, float centerX,
                                  float centerY, int8_t side, uint32_t nowMs) {
    const uint8_t periodSlots = shakeIntensity_ > 0.55f ? 7 : 12;
    const uint8_t sideOffset = side > 0 ? periodSlots / 2 : 0;
    const uint8_t slot = (nowMs / 85 + sideOffset) % periodSlots;
    if (slot > 1)
        return;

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

MimoFace::DirtyRect MimoFace::mergeRects(const DirtyRect &first,
                                         const DirtyRect &second) {
    if (!first.valid)
        return second;
    if (!second.valid)
        return first;
    const int left = std::min<int>(first.x, second.x);
    const int top = std::min<int>(first.y, second.y);
    const int right =
        std::max<int>(first.x + first.width, second.x + second.width);
    const int bottom =
        std::max<int>(first.y + first.height, second.y + second.height);
    return {static_cast<int16_t>(left), static_cast<int16_t>(top),
            static_cast<int16_t>(right - left),
            static_cast<int16_t>(bottom - top), true};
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

MimoFace::DirtyRect MimoFace::batteryBounds(float reveal) const {
    if (reveal <= 0.001f)
        return {};

    const int screenWidth = M5.Display.width();
    const int screenHeight = M5.Display.height();
    const float designScale =
        std::min(screenWidth, screenHeight) / kDesignSize;
    const int pillWidth = lroundf(400.0f * designScale);
    const int pillHeight = lroundf(116.0f * designScale);
    const int centerX = screenWidth / 2;
    const int targetCenterY =
        screenHeight - lroundf(210.0f * designScale);
    const int hiddenCenterY = screenHeight + pillHeight / 2 + 4;
    const int centerY = lroundf(
        mixFloat(hiddenCenterY, targetCenterY, smootherStep(reveal)));
    constexpr int kPadding = 3;
    const int left = centerX - pillWidth / 2 - kPadding;
    const int top = centerY - pillHeight / 2 - kPadding;
    const int right = centerX + (pillWidth + 1) / 2 + kPadding;
    const int bottom = centerY + (pillHeight + 1) / 2 + kPadding;
    return {static_cast<int16_t>(left), static_cast<int16_t>(top),
            static_cast<int16_t>(right - left),
            static_cast<int16_t>(bottom - top), true};
}

void MimoFace::drawBatteryStatus(const DirtyRect &bounds,
                                 uint32_t nowMs) const {
    if (!bounds.valid)
        return;

    const float designScale =
        std::min(M5.Display.width(), M5.Display.height()) / kDesignSize;
    const int padding =
        std::max(2, static_cast<int>(lroundf(7.0f * designScale)));
    const int left = bounds.x + padding;
    const int top = bounds.y + padding;
    const int width = bounds.width - padding * 2;
    const int height = bounds.height - padding * 2;
    if (width <= 0 || height <= 0)
        return;

    const uint16_t accent = batteryCharging_      ? kChargingGreen
                            : batteryLevel_ < 0   ? TFT_LIGHTGREY
                            : batteryLevel_ <= 10 ? TFT_RED
                            : batteryLevel_ <= 20 ? TFT_ORANGE
                                                  : TFT_WHITE;
    const int radius = height / 2;
    M5.Display.fillRoundRect(left, top, width, height, radius,
                             kStatusBackground);
    M5.Display.drawRoundRect(left, top, width, height, radius,
                             batteryCharging_ ? accent : kStatusBorder);

    const int centerY = top + height / 2;
    const int iconWidth =
        std::max(18, static_cast<int>(lroundf(58.0f * designScale)));
    const int iconHeight =
        std::max(10, static_cast<int>(lroundf(30.0f * designScale)));
    const int iconX = left + lroundf(38.0f * designScale);
    const int iconY = centerY - iconHeight / 2;
    const int iconRadius =
        std::max(2, static_cast<int>(lroundf(6.0f * designScale)));
    M5.Display.drawRoundRect(iconX, iconY, iconWidth, iconHeight, iconRadius,
                             accent);
    const int terminalWidth =
        std::max(2, static_cast<int>(lroundf(6.0f * designScale)));
    const int terminalHeight = std::max(4, iconHeight / 2);
    M5.Display.fillRoundRect(iconX + iconWidth, centerY - terminalHeight / 2,
                             terminalWidth, terminalHeight,
                             std::max(1, terminalWidth / 2), accent);
    if (batteryLevel_ >= 0) {
        const int fillPadding =
            std::max(2, static_cast<int>(lroundf(5.0f * designScale)));
        const int availableWidth = iconWidth - fillPadding * 2;
        const int fillWidth =
            lroundf(availableWidth * batteryLevel_ / 100.0f);
        if (fillWidth > 0) {
            M5.Display.fillRoundRect(
                iconX + fillPadding, iconY + fillPadding, fillWidth,
                iconHeight - fillPadding * 2, std::max(1, iconRadius / 2),
                accent);
        }
    }

    if (batteryCharging_) {
        const int boltCenterX =
            iconX + iconWidth + terminalWidth +
            std::max(6, static_cast<int>(lroundf(15.0f * designScale)));
        const int boltHalfHeight =
            std::max(7, static_cast<int>(lroundf(17.0f * designScale)));
        const int boltWidth =
            std::max(4, static_cast<int>(lroundf(9.0f * designScale)));
        const uint16_t boltColor =
            (nowMs / 420) % 2 == 0 ? TFT_WHITE : kChargingGreen;
        M5.Display.fillTriangle(
            boltCenterX + boltWidth / 2, centerY - boltHalfHeight,
            boltCenterX - boltWidth, centerY + 1,
            boltCenterX + 1, centerY + 1, boltColor);
        M5.Display.fillTriangle(
            boltCenterX - 1, centerY - 1,
            boltCenterX + boltWidth, centerY - 1,
            boltCenterX - boltWidth / 2, centerY + boltHalfHeight,
            boltColor);
    }

    char percentage[8];
    if (batteryLevel_ < 0) {
        snprintf(percentage, sizeof(percentage), "--%%");
    } else {
        snprintf(percentage, sizeof(percentage), "%d%%", batteryLevel_);
    }
    const int textX = left + lroundf(width * 0.69f);
    M5.Display.setFont(&fonts::Font4);
    M5.Display.setTextSize(1);
    M5.Display.setTextDatum(middle_center);
    M5.Display.setTextColor(accent, kStatusBackground);
    M5.Display.drawString(percentage, textX, centerY);
    M5.Display.setTextDatum(top_left);
}

void MimoFace::clearDirtyRect(const DirtyRect &rect) {
    if (!rect.valid || rect.width <= 0 || rect.height <= 0)
        return;
    M5.Display.fillRect(rect.x, rect.y, rect.width, rect.height, kBackground);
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
    const MotionSample emotionMotion = sampleMotion(expression.motion, time);

    float emotionBlend = 0.0f;
    if (targetExpression_ != ExpressionId::Idle) {
        emotionBlend = smootherStep((nowMs - expressionStartedMs_) /
                                    static_cast<float>(std::max<uint16_t>(
                                        1, expression.motion.blendInMs)));
        if (returnToBase_ && expressionEndsAtMs_ != 0) {
            const int32_t remainingMs =
                static_cast<int32_t>(expressionEndsAtMs_ - nowMs);
            emotionBlend *= smootherStep(remainingMs /
                                         static_cast<float>(std::max<uint16_t>(
                                             1, expression.motion.blendOutMs)));
        }
    }

    const MotionSample motion =
        mixMotion(lifeMotion, emotionMotion, emotionBlend);
    Pose renderedPose = currentPose_;
    if (swipePreviewDirection_ != 0 && swipePreviewAmount_ > 0.005f) {
        const Pose &previewPose =
            spec(adjacentExpression(swipePreviewDirection_)).keyframes[0].pose;
        renderedPose = interpolate(renderedPose, previewPose,
                                   swipePreviewAmount_, Easing::Smooth);
    }
    const float swipeTravel = std::min(
        1.0f, (fabsf(swipeOffsetX_) + fabsf(swipeOffsetY_) * 0.6f) / 110.0f);
    const float batteryReveal = smootherStep(batteryRevealWeight_);

    float chargingFaceScale = 1.0f;
    float chargingFaceY = 0.0f;
    float chargingGazeY = 0.0f;
    float chargingEyeWidth = 1.0f;
    float chargingLeftEyeWidth = 1.0f;
    float chargingRightEyeWidth = 1.0f;
    float chargingEyeHeight = 1.0f;
    float chargingHeadPitch = 0.0f;
    float chargingHeadRoll = 0.0f;
    float chargingBlink = 1.0f;
    if (chargingAnimationActive_) {
        const uint32_t elapsedMs = nowMs - chargingAnimationStartedMs_;
        if (elapsedMs >= kChargingAnimationDurationMs) {
            chargingAnimationActive_ = false;
        } else if (elapsedMs < 220) {
            const float close = smootherStep(elapsedMs / 220.0f);
            chargingBlink = 1.0f - 0.92f * close;
            chargingEyeWidth = 1.0f + 0.10f * close;
            chargingFaceScale = 1.0f - 0.06f * close;
            chargingFaceY = 11.0f * close;
            chargingHeadPitch = 5.0f * close;
            chargingHeadRoll = 3.0f * close;
        } else if (elapsedMs < 500) {
            const float open = smootherStep((elapsedMs - 220) / 280.0f);
            const float rebound = sinf(open * kPi) * (1.0f - open);
            chargingBlink = 0.08f + 0.92f * open;
            chargingEyeWidth = 1.0f + 0.10f * (1.0f - open) +
                               0.04f * rebound;
            chargingEyeHeight = 1.0f + 0.30f * rebound;
            chargingFaceScale = 0.94f + 0.06f * open + 0.10f * rebound;
            chargingFaceY = 11.0f * (1.0f - open) - 8.0f * open;
            chargingHeadPitch = 5.0f * (1.0f - open) - 4.0f * open;
            chargingHeadRoll = 3.0f * (1.0f - open) - 3.0f * open +
                               2.2f * rebound;
        } else {
            const float pulseTime = (elapsedMs - 500) / 330.0f;
            const float pulse = std::max(0.0f, sinf(pulseTime * 2.0f * kPi));
            const float laggedPulse =
                std::max(0.0f, sinf(pulseTime * 2.0f * kPi - 0.45f));
            const float settle = elapsedMs < 1500
                                     ? 1.0f
                                     : 1.0f - smootherStep(
                                                   (elapsedMs - 1500) / 900.0f);
            chargingFaceScale = 1.0f + 0.045f * pulse * settle;
            chargingFaceY = -8.0f * settle;
            chargingGazeY = 12.0f * settle;
            chargingLeftEyeWidth = 1.0f + 0.13f * pulse * settle;
            chargingRightEyeWidth = 1.0f + 0.13f * laggedPulse * settle;
            chargingEyeHeight = 1.0f + 0.08f * pulse * settle;
            chargingHeadPitch = -4.0f * settle;
            chargingHeadRoll = 2.5f * sinf(pulseTime * kPi) * settle;
        }
    }

    renderedPose.faceScale *= chargingFaceScale;
    renderedPose.faceY += chargingFaceY;
    const float scale = renderedPose.faceScale * motion.scale *
                        (1.0f - swipeTravel * 0.025f) *
                        (1.0f - shakeIntensity_ * 0.018f) *
                        (1.0f - batteryReveal * 0.06f);
    AttentionPose attention = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0, 0};
    float leftEyeWidthScale = 1.0f;
    float rightEyeWidthScale = 1.0f;
    if (targetExpression_ == ExpressionId::Idle) {
        attention = sampleIdleAttention(nowMs);
        attention.eyeX += microSaccade(nowMs, 17.29f) * 3.8f;
        attention.eyeY += microSaccade(nowMs, 31.73f) * 2.3f;

        if (observingStartedMs_ != 0) {
            const uint32_t observingElapsedMs = nowMs - observingStartedMs_;
            if (observingElapsedMs >= kObservingDurationMs) {
                observingStartedMs_ = 0;
            } else {
                const ObservingSample observing = sampleObserving(
                    observingElapsedMs, observingMirrored_);
                attention = mixAttention(attention, observing.attention,
                                         observing.weight);
                const float widthWeight =
                    observing.weight * attentionWeight_;
                leftEyeWidthScale =
                    mixFloat(1.0f, observing.leftEyeWidthScale, widthWeight);
                rightEyeWidthScale =
                    mixFloat(1.0f, observing.rightEyeWidthScale, widthWeight);
            }
        }
    }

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
    renderedPose.leftEye.y += gazeY + chargingGazeY;
    renderedPose.leftEye.width *=
        leftEyeWidthScale * chargingEyeWidth * chargingLeftEyeWidth;
    renderedPose.leftEye.height *= chargingEyeHeight;
    renderedPose.rightEye.x += gazeX;
    renderedPose.rightEye.y += gazeY + chargingGazeY;
    renderedPose.rightEye.width *=
        rightEyeWidthScale * chargingEyeWidth * chargingRightEyeWidth;
    renderedPose.rightEye.height *= chargingEyeHeight;

    const float headYaw = renderedPose.headYaw + headYaw_ +
                          attention.yaw * attentionWeight_ +
                          shakeOffsetX_ / kShakeTravelX * 8.0f;
    const float headPitch = renderedPose.headPitch + headPitch_ +
                            chargingHeadPitch +
                            attention.pitch * attentionWeight_ +
                            swipeOffsetY_ / 110.0f * 6.0f +
                            shakeOffsetY_ / kShakeTravelY * 6.0f;
    const float headRoll =
        renderedPose.headRoll + headRoll_ + chargingHeadRoll +
        attention.roll * attentionWeight_ -
        swipeOffsetX_ / 120.0f * 7.0f - shakeOffsetX_ / kShakeTravelX * 10.0f;
    projectEyeOntoHead(renderedPose.leftEye, -1.0f, headYaw, headPitch,
                       headRoll);
    projectEyeOntoHead(renderedPose.rightEye, 1.0f, headYaw, headPitch,
                       headRoll);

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
                swipeOffsetY_ + shakeOffsetY_ * designScale * 0.30f -
                58.0f * designScale * batteryReveal);

    const float blink = std::min(blinkScale(nowMs), chargingBlink);
    DirtyRect leftBounds =
        eyeBounds(renderedPose.leftEye, centerX, centerY, blink);
    DirtyRect rightBounds =
        eyeBounds(renderedPose.rightEye, centerX, centerY, blink);
    const DirtyRect currentBatteryBounds = batteryBounds(batteryReveal);
    if (targetExpression_ == ExpressionId::Dizzy) {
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
        expandForLightning(leftBounds);
        expandForLightning(rightBounds);
    }

    M5.Display.startWrite();
    if (requiresFullClear_) {
        M5.Display.fillScreen(kBackground);
        requiresFullClear_ = false;
    } else {
        clearDirtyRect(mergeRects(previousLeftBounds_, leftBounds));
        clearDirtyRect(mergeRects(previousRightBounds_, rightBounds));
        clearDirtyRect(
            mergeRects(previousBatteryBounds_, currentBatteryBounds));
    }
    const bool faceHasDismissed =
        targetExpression_ == ExpressionId::Exit && playbackComplete_;
    if (!faceHasDismissed) {
        drawEye(renderedPose.leftEye, centerX, centerY, blink);
        drawEye(renderedPose.rightEye, centerX, centerY, blink);
    }
    if (!faceHasDismissed && targetExpression_ == ExpressionId::Dizzy) {
        drawDizzyEyePattern(renderedPose.leftEye, centerX, centerY, -1, nowMs);
        drawDizzyEyePattern(renderedPose.rightEye, centerX, centerY, 1, nowMs);
        drawDizzyLightning(renderedPose.leftEye, centerX, centerY, -1, nowMs);
        drawDizzyLightning(renderedPose.rightEye, centerX, centerY, 1, nowMs);
    }
    drawBatteryStatus(currentBatteryBounds, nowMs);
    M5.Display.endWrite();

    previousLeftBounds_ = leftBounds;
    previousRightBounds_ = rightBounds;
    previousBatteryBounds_ = currentBatteryBounds;
}

// Advance the timeline and render at the target frame interval.
void MimoFace::update(uint32_t nowMs) {
    if (!ready_)
        return;

    const bool ambientInteraction = hasActiveAmbientInteraction();
    if (ambientInteraction) {
        ambientActionPending_ = false;
        observingStartedMs_ = 0;
        if (ambientPlaybackActive_) {
            play(baseExpression_, nowMs,
                 spec(baseExpression_).defaultPlaybackMode, false, 180);
        }
    }
    if (chargingAnimationActive_) {
        ambientActionPending_ = false;
    } else {
        startPendingAmbientAction(nowMs);
    }

    // Blend the current keyframe, then move to the next one when it is due.
    const uint32_t elapsed = nowMs - transitionStartedMs_;
    if (transitionDurationMs_ > 0 && elapsed < transitionDurationMs_) {
        currentPose_ =
            interpolate(fromPose_, targetPose_,
                        elapsed / static_cast<float>(transitionDurationMs_),
                        transitionEasing_);
    } else {
        currentPose_ = targetPose_;
    }
    advanceTimeline(nowMs);

    const uint32_t nowUs = micros();
    const bool frameDue =
        nextFrameUs_ == 0 || static_cast<int32_t>(nowUs - nextFrameUs_) >= 0;
    if (!forceRender_ && !frameDue)
        return;

    if (forceRender_ || nextFrameUs_ == 0) {
        nextFrameUs_ = nowUs + kFrameIntervalUs;
    } else {
        nextFrameUs_ += kFrameIntervalUs;
        if (static_cast<int32_t>(nowUs - nextFrameUs_) >=
            static_cast<int32_t>(kFrameIntervalUs * 2)) {
            nextFrameUs_ = nowUs + kFrameIntervalUs;
        }
    }
    forceRender_ = false;
    render(nowMs);
}
