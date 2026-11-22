#include <M5Unified.h>
#include <mimo.h>
#include <stdint.h>

namespace {
// Blink timing uses milliseconds; minimum eye height uses display pixels
constexpr uint32_t kBlinkFirstDelayMs = 2200;
constexpr uint32_t kBlinkCloseMs = 100;
constexpr uint32_t kBlinkOpenMs = 120;
constexpr uint32_t kBlinkFrameIntervalMs = 16;
constexpr uint32_t kBlinkRepeatDelayMs = 4000;
constexpr float kMinimumBlinkHeight = 3.0f;
// Breathing varies eye height by 2% over a four-second cycle
constexpr float kBreathingAmplitude = 0.02f;
constexpr uint32_t kBreathingPeriodMs = 4000;
constexpr float kPi = 3.14159265f;
// Report update and rendering metrics at this interval
constexpr uint32_t kMetricsWindowMs = 5000;
// Base expression changes use the same transition duration
constexpr uint32_t kExpressionTransitionMs = 280;
// Apply squint dimensions and a vertical offset to a copy of an eye pose
EyePose makeSquintEye(const EyePose &source, float widthScale,
                      float heightScale, float verticalOffset) {
    EyePose eye = source;
    eye.width *= widthScale;
    eye.height *= heightScale;
    eye.centerY += verticalOffset;
    const float halfWidth = eye.width / 2.0f;
    const float halfHeight = eye.height / 2.0f;
    eye.radius = halfWidth < halfHeight ? halfWidth : halfHeight;
    return eye;
}
// Build a face pose by applying the same squint to both eyes
FacePose makeSquintPose(const FacePose &source, float widthScale,
                        float heightScale, float verticalOffset) {
    return FacePose{
        makeSquintEye(source.leftEye, widthScale, heightScale, verticalOffset),
        makeSquintEye(source.rightEye, widthScale, heightScale, verticalOffset),
    };
}

// Clamp progress and apply the selected transition curve
float applyEasing(Easing easing, float progress) {
    // Keep every curve within its expected input range
    if (progress < 0.0f) {
        progress = 0.0f;
    } else if (progress > 1.0f) {
        progress = 1.0f;
    }
    if (easing == Easing::Snappy) {
        // Use a cubic ease-out for a quick start and gentle finish
        const float inverse = 1.0f - progress;
        return 1.0f - inverse * inverse * inverse;
    }
    if (easing == Easing::Spring) {
        if (progress >= 1.0f) {
            return 1.0f;
        }
        // Use a damped cosine that overshoots before settling
        return 1.0f - expf(-6.5f * progress) * cosf(10.0f * progress);
    }
    // Smoothstep is the default easing curve
    return progress * progress * (3.0f - 2.0f * progress);
}

// Linearly interpolate between two scalar values
float mixValue(float from, float to, float amount) {
    return from + (to - from) * amount;
}

// Interpolate every geometric property of one eye
EyePose interpolateEyePose(const EyePose &from, const EyePose &to,
                           float amount) {
    return EyePose{
        mixValue(from.centerX, to.centerX, amount),
        mixValue(from.centerY, to.centerY, amount),
        mixValue(from.width, to.width, amount),
        mixValue(from.height, to.height, amount),
        mixValue(from.radius, to.radius, amount),
        mixValue(from.upperLid, to.upperLid, amount),
        mixValue(from.upperLidTilt, to.upperLidTilt, amount),
        mixValue(from.lowerLid, to.lowerLid, amount),
        mixValue(from.browY, to.browY, amount),
        mixValue(from.browTilt, to.browTilt, amount),
        mixValue(from.browOpacity, to.browOpacity, amount),
        mixValue(from.angle, to.angle, amount),
    };
}

// Build an intermediate face pose between the source and target poses
FacePose interpolateFacePose(const FacePose &from, const FacePose &to,
                             float amount) {
    return FacePose{
        interpolateEyePose(from.leftEye, to.leftEye, amount),
        interpolateEyePose(from.rightEye, to.rightEye, amount),
    };
}

// Apply a lightweight perspective transform while keeping the head invisible
void projectFaceOnHead(FacePose &pose, float centerX, float centerY,
                       float screenHeight, float yawDegrees, float pitchDegrees,
                       float rollDegrees) {
    const float yawRadians = yawDegrees * kPi / 180.0f;
    const float pitchRadians = pitchDegrees * kPi / 180.0f;
    const float rollRadians = rollDegrees * kPi / 180.0f;
    const float yawScale = cosf(yawRadians);
    const float pitchScale = cosf(pitchRadians);
    const float rollCosine = cosf(rollRadians);
    const float rollSine = sinf(rollRadians);
    const float nearSideScale = sinf(yawRadians) * 0.11f;
    const float pitchShift = sinf(pitchRadians) * screenHeight * 0.055f;
    const float pitchEyeScale = 1.0f - fabsf(sinf(pitchRadians)) * 0.06f;

    const auto projectEye = [&](EyePose &eye, float side) {
        const float relativeX = eye.centerX - centerX;
        const float relativeY = eye.centerY - centerY;
        const float rolledX = relativeX * rollCosine - relativeY * rollSine;
        const float rolledY = relativeX * rollSine + relativeY * rollCosine;
        const float perspectiveScale = 1.0f + side * nearSideScale;

        eye.centerX = centerX + rolledX * yawScale;
        eye.centerY = centerY + rolledY * pitchScale + pitchShift;
        eye.width *= perspectiveScale;
        eye.height *= perspectiveScale * pitchEyeScale;
        eye.radius *= perspectiveScale;
        eye.browY *= perspectiveScale;
        eye.browTilt += rollDegrees;
        eye.angle += rollDegrees;
    };

    projectEye(pose.leftEye, -1.0f);
    projectEye(pose.rightEye, 1.0f);
}

// Return a short, slow gaze toward one of four directions during idle
struct EyeAttentionOffset {
    float x;
    float y;
};

EyeAttentionOffset sampleIdleGlance(uint32_t nowMs, float screenWidth,
                                    float screenHeight) {
    constexpr uint32_t kStartupDelayMs = 1200;
    constexpr uint32_t kGlancePeriodMs = 5200;
    constexpr uint32_t kGlanceInMs = 280;
    constexpr uint32_t kGlanceHoldUntilMs = 1180;
    constexpr uint32_t kGlanceEndMs = 1460;
    if (nowMs < kStartupDelayMs) {
        return {0.0f, 0.0f};
    }

    const uint32_t elapsedMs = nowMs - kStartupDelayMs;
    const uint32_t cycleIndex = elapsedMs / kGlancePeriodMs;
    const uint32_t cyclePhaseMs = elapsedMs % kGlancePeriodMs;
    const uint32_t directionSeed = cycleIndex * 1664525u + 1013904223u;
    const uint8_t direction = static_cast<uint8_t>((directionSeed >> 16) % 4);

    float targetX = 0.0f;
    float targetY = 0.0f;
    if (direction == 0) {
        targetX = -screenWidth * 0.015f;
    } else if (direction == 1) {
        targetX = screenWidth * 0.015f;
    } else if (direction == 2) {
        targetY = -screenHeight * 0.012f;
    } else {
        targetY = screenHeight * 0.012f;
    }

    float amount = 0.0f;
    if (cyclePhaseMs < kGlanceInMs) {
        amount = applyEasing(Easing::Smooth,
                             cyclePhaseMs / static_cast<float>(kGlanceInMs));
    } else if (cyclePhaseMs < kGlanceHoldUntilMs) {
        amount = 1.0f;
    } else if (cyclePhaseMs < kGlanceEndMs) {
        const float returnProgress =
            (cyclePhaseMs - kGlanceHoldUntilMs) /
            static_cast<float>(kGlanceEndMs - kGlanceHoldUntilMs);
        amount = 1.0f - applyEasing(Easing::Smooth, returnProgress);
    }

    return {targetX * amount, targetY * amount};
}

// Limit a normalized fraction to the range used for lid coverage
float clampUnit(float value) {
    if (value < 0.0f) {
        return 0.0f;
    } else if (value > 1.0f) {
        return 1.0f;
    }
    return value;
}

// Endpoints and stroke width for a brow in display coordinates
struct BrowGeometry {
    int x1;
    int y1;
    int x2;
    int y2;
    float thickness;
};

// Derive the brow line position, angle, and thickness from the eye pose
BrowGeometry makeBrowGeometry(const EyePose &eye) {
    const float radians = eye.browTilt * kPi / 180.0f;
    // Use 88% of the eye width for the brow line
    const float halfLength = eye.width * 0.44f;
    const float dx = cosf(radians) * halfLength;
    const float dy = sinf(radians) * halfLength;
    const float centerY = eye.centerY + eye.browY;
    const float smallerDimension =
        eye.width < eye.height ? eye.width : eye.height;
    // Scale brow thickness with eye size and keep it at least two pixels
    float thickness = smallerDimension * 0.04f;
    if (thickness < 2.0f) {
        thickness = 2.0f;
    }
    return BrowGeometry{
        static_cast<int>(lroundf(eye.centerX - dx)),
        static_cast<int>(lroundf(centerY - dy)),
        static_cast<int>(lroundf(eye.centerX + dx)),
        static_cast<int>(lroundf(centerY + dy)),
        thickness,
    };
}

// Convert lid closure to the number of eye rows covered on the display
int lidCoverPixels(float fraction, float eyeHeight) {
    const int height = static_cast<int>(eyeHeight);
    return static_cast<int>(clampUnit(fraction) * height);
}

// Clamp normalized tilt and scale it by eye height to get a pixel offset
int lidTiltPixels(float tilt, float eyeHeight) {
    if (tilt < -1.0f) {
        tilt = -1.0f;
    } else if (tilt > 1.0f) {
        tilt = 1.0f;
    }
    const int height = static_cast<int>(eyeHeight);
    return static_cast<int>(tilt * height * 0.34f);
}

// Rotate near-capsule eyes only when lids and brows add no overlays
bool canRotateEye(const EyePose &eye) {
    const float smallerDimension =
        eye.width < eye.height ? eye.width : eye.height;
    return fabsf(eye.angle) > 0.25f && eye.upperLid < 0.01f &&
           eye.lowerLid < 0.01f && fabsf(eye.upperLidTilt) < 0.01f &&
           eye.browOpacity < 0.01f && eye.radius >= smallerDimension * 0.46f;
}

// Render a rounded eye along its rotated major axis
void drawRotatedEye(const EyePose &eye) {
    const int width = static_cast<int>(eye.width);
    const int height = static_cast<int>(eye.height);
    if (width <= 0 || height <= 0) {
        return;
    }
    const bool vertical = height >= width;
    const float major = vertical ? height : width;
    const float minor = vertical ? width : height;
    // Rotate the eye's long axis by its pose angle
    const float radians = eye.angle * kPi / 180.0f;
    const float axisX = vertical ? -sinf(radians) : cosf(radians);
    const float axisY = vertical ? cosf(radians) : sinf(radians);
    // Place a rounded cap at each end of the capsule's center line
    const float halfLine = (major - minor) / 2.0f;
    const float radius = minor / 2.0f;
    const float startX = eye.centerX - axisX * halfLine;
    const float startY = eye.centerY - axisY * halfLine;
    const float endX = eye.centerX + axisX * halfLine;
    const float endY = eye.centerY + axisY * halfLine;
    // Offset the center line perpendicularly to get the body corners
    const float perpendicularX = -axisY * radius;
    const float perpendicularY = axisX * radius;
    const int startLeftX = lroundf(startX + perpendicularX);
    const int startLeftY = lroundf(startY + perpendicularY);
    const int startRightX = lroundf(startX - perpendicularX);
    const int startRightY = lroundf(startY - perpendicularY);
    const int endLeftX = lroundf(endX + perpendicularX);
    const int endLeftY = lroundf(endY + perpendicularY);
    const int endRightX = lroundf(endX - perpendicularX);
    const int endRightY = lroundf(endY - perpendicularY);
    // Join the rounded ends with a filled quadrilateral
    M5.Display.fillTriangle(startLeftX, startLeftY, startRightX, startRightY,
                            endLeftX, endLeftY, TFT_WHITE);
    M5.Display.fillTriangle(startRightX, startRightY, endRightX, endRightY,
                            endLeftX, endLeftY, TFT_WHITE);
    const int capRadius = static_cast<int>(lroundf(radius));
    M5.Display.fillCircle(lroundf(startX), lroundf(startY), capRadius,
                          TFT_WHITE);
    M5.Display.fillCircle(lroundf(endX), lroundf(endY), capRadius, TFT_WHITE);
}

// Detect eye shape, rotation, lid, or brow changes that require a redraw
bool eyeGeometryChanged(const EyePose &from, const EyePose &to) {
    const int fromX = static_cast<int>(from.centerX - from.width / 2.0f);
    const int toX = static_cast<int>(to.centerX - to.width / 2.0f);
    const int fromY = static_cast<int>(from.centerY - from.height / 2.0f);
    const int toY = static_cast<int>(to.centerY - to.height / 2.0f);
    return fromX != toX || fromY != toY ||
           static_cast<int>(from.width) != static_cast<int>(to.width) ||
           static_cast<int>(from.height) != static_cast<int>(to.height) ||
           static_cast<int>(from.radius) != static_cast<int>(to.radius) ||
           lidCoverPixels(from.upperLid, from.height) !=
               lidCoverPixels(to.upperLid, to.height) ||
           lidCoverPixels(from.lowerLid, from.height) !=
               lidCoverPixels(to.lowerLid, to.height) ||
           lidTiltPixels(from.upperLidTilt, from.height) !=
               lidTiltPixels(to.upperLidTilt, to.height) ||
           from.centerX != to.centerX || from.centerY != to.centerY ||
           from.browY != to.browY || from.browTilt != to.browTilt ||
           from.browOpacity != to.browOpacity || from.angle != to.angle;
}
} // namespace

void MimoFace::begin() {
    // Read the display dimensions so the face scales to the connected device
    const int screenWidth = M5.Display.width();
    const int screenHeight = M5.Display.height();
    const int centerX = screenWidth / 2;
    const int centerY = screenHeight / 2;

    // Define eye size and spacing as proportions of the display dimensions
    const int eyeWidth = static_cast<int>(screenWidth * 0.155f);
    const int eyeHeight = static_cast<int>(screenHeight * 0.36f);
    const int eyeOffset = static_cast<int>(screenWidth * 0.225f);
    const int radius = eyeWidth / 2;

    // Compute symmetric positions; store each eye's pose by its center
    const int leftX = centerX - eyeOffset - eyeWidth / 2;
    const int rightX = centerX + eyeOffset - eyeWidth / 2;
    const int topY = centerY - eyeHeight / 2;
    // Place each default brow anchor above its eye by 64% of eye height
    pose_.leftEye = EyePose{
        leftX + eyeWidth / 2.0f,
        topY + eyeHeight / 2.0f,
        static_cast<float>(eyeWidth),
        static_cast<float>(eyeHeight),
        static_cast<float>(radius),
        0.0f,
        0.0f,
        0.0f,
        -eyeHeight * 0.64f,
        0.0f,
        0.0f,
        0.0f,
    };
    pose_.rightEye = EyePose{
        rightX + eyeWidth / 2.0f,
        topY + eyeHeight / 2.0f,
        static_cast<float>(eyeWidth),
        static_cast<float>(eyeHeight),
        static_cast<float>(radius),
        0.0f,
        0.0f,
        0.0f,
        -eyeHeight * 0.64f,
        0.0f,
        0.0f,
        0.0f,
    };
    // Reuse the open-eye pose as the source for every blink frame
    basePose_ = pose_;
    idlePose_ = pose_;
    activeBasePose_ = idlePose_;
    activeBaseExpression_ = BaseExpression::Idle;
    transitionFromPose_ = pose_;
    transitionTargetPose_ = pose_;
    transitionStartedAtMs_ = 0;
    transitionDurationMs_ = 0;
    transitionActive_ = false;
    activeKeyframes_ = nullptr;
    activeKeyframeCount_ = 0;
    activeKeyframeIndex_ = 0;
    keyframeHoldUntilMs_ = 0;
    sequenceActive_ = false;
    playbackMode_ = PlaybackMode::Once;
    playbackDirection_ = 1;
    returnToBaseAfterSequence_ = false;
    browseIndex_ = 0;
    touchTargetX_ = 0.0f;
    touchTargetY_ = 0.0f;
    touchOffsetX_ = 0.0f;
    touchOffsetY_ = 0.0f;
    touchVelocityX_ = 0.0f;
    touchVelocityY_ = 0.0f;
    tiltTargetX_ = 0.0f;
    tiltTargetY_ = 0.0f;
    tiltLeadTargetX_ = 0.0f;
    tiltLeadTargetY_ = 0.0f;
    shakeTargetX_ = 0.0f;
    shakeTargetY_ = 0.0f;
    shakeOffsetX_ = 0.0f;
    shakeOffsetY_ = 0.0f;
    shakeVelocityX_ = 0.0f;
    shakeVelocityY_ = 0.0f;
    headYaw_ = 0.0f;
    headPitch_ = 0.0f;
    headRoll_ = 0.0f;
    headYawVelocity_ = 0.0f;
    headPitchVelocity_ = 0.0f;
    headRollVelocity_ = 0.0f;
    touchActive_ = false;
    blinkActive_ = false;
    blinkStartedAtMs_ = 0;
    lastFrameMs_ = millis();
    // Start the performance window and clear its counters
    metricsWindowStartedMs_ = millis();
    scheduledFrameCount_ = 0;
    drawCount_ = 0;
    totalRenderTimeUs_ = 0;
    maximumRenderTimeUs_ = 0;
    lastDizzyPatternFrameMs_ = 0;
    // Set the first blink deadline after a short startup pause
    nextBlinkAtMs_ = millis() + kBlinkFirstDelayMs;
    // Clear the background before drawing the initial pose
    M5.Display.fillScreen(TFT_BLACK);
    drawFace(pose_);
}

// Restore the current face after a temporary screen replaces it
void MimoFace::redraw() {
    const uint32_t nowMs = millis();
    const bool dizzyActive =
        sequenceActive_ && activeKeyframes_ == dizzyKeyframes_;

    M5.Display.startWrite();
    M5.Display.fillScreen(TFT_BLACK);
    drawFace(pose_);
    if (dizzyActive) {
        drawDizzySpiral(pose_.leftEye, nowMs, -1);
        drawDizzySpiral(pose_.rightEye, nowMs, 1);
        lastDizzyPatternFrameMs_ = nowMs;
    } else {
        lastDizzyPatternFrameMs_ = 0;
    }
    M5.Display.endWrite();
}

// Select a persistent expression and transition to its pose
void MimoFace::setBaseExpression(BaseExpression expression,
                                 const FacePose &targetPose, uint32_t nowMs) {
    sequenceActive_ = false;
    playbackMode_ = PlaybackMode::Once;
    playbackDirection_ = 1;
    activeKeyframes_ = nullptr;
    activeKeyframeCount_ = 0;
    returnToBaseAfterSequence_ = false;
    activeBaseExpression_ = expression;
    activeBasePose_ = targetPose;
    transitionTo(activeBasePose_, nowMs, kExpressionTransitionMs);
}

// Save the starting pose, target pose, and timing for an expression change
void MimoFace::transitionTo(const FacePose &targetPose, uint32_t nowMs,
                            uint32_t durationMs, Easing easing) {
    transitionFromPose_ = basePose_;
    transitionTargetPose_ = targetPose;
    transitionStartedAtMs_ = nowMs;
    transitionDurationMs_ = durationMs;
    transitionEasing_ = easing;
    transitionActive_ = durationMs > 0;
    if (!transitionActive_) {
        basePose_ = targetPose;
    }
}

// Start a keyframe sequence and optionally return to idle when it ends
void MimoFace::playKeyframes(const Keyframe *keyframes, uint8_t keyframeCount,
                             uint32_t nowMs, bool returnToBase,
                             PlaybackMode playbackMode) {
    // Ignore sequences without any poses
    if (keyframes == nullptr || keyframeCount == 0) {
        return;
    }

    // Store the sequence state and begin transitioning to its first pose
    activeKeyframes_ = keyframes;
    activeKeyframeCount_ = keyframeCount;
    activeKeyframeIndex_ = 0;
    playbackDirection_ = 1;
    keyframeHoldUntilMs_ = 0;
    sequenceActive_ = true;
    playbackMode_ = playbackMode;
    returnToBaseAfterSequence_ = returnToBase;
    transitionTo(activeKeyframes_[0].pose, nowMs,
                 activeKeyframes_[0].transitionMs, activeKeyframes_[0].easing);
}

// Request a transition back to the default face pose
void MimoFace::showIdle(uint32_t nowMs) {
    browseIndex_ = 0;
    setBaseExpression(BaseExpression::Idle, idlePose_, nowMs);
}

// Build the happy keyframes from the idle pose
void MimoFace::showHappy(uint32_t nowMs) {
    browseIndex_ = 3;
    // Build the timed poses that make up the happy expression sequence
    happyKeyframes_[0] = Keyframe{
        makeSquintPose(idlePose_, 1.16f, 0.79f, 4.0f),
        115,
        20,
        Easing::Snappy,
    };
    happyKeyframes_[1] = Keyframe{
        makeSquintPose(idlePose_, 1.87f, 0.20f, 0.0f),
        225,
        140,
        Easing::Spring,
    };
    happyKeyframes_[2] = Keyframe{
        makeSquintPose(idlePose_, 1.74f, 0.24f, -2.0f),
        175,
        80,
        Easing::Smooth,
    };
    playKeyframes(happyKeyframes_, 3, nowMs, true);
}

void MimoFace::showSurprised(uint32_t nowMs) {
    browseIndex_ = 8;
    // Build surprised keyframes from idle geometry and start the sequence
    surprisedKeyframes_[0] = Keyframe{
        makeSquintPose(idlePose_, 0.95f, 0.78f, 4.0f),
        90,
        25,
        Easing::Snappy,
    };
    surprisedKeyframes_[1] = Keyframe{
        makeSquintPose(idlePose_, 2.30f, 1.0f, -2.0f),
        180,
        350,
        Easing::Spring,
    };
    playKeyframes(surprisedKeyframes_, 2, nowMs, true);
}

void MimoFace::showExcited(uint32_t nowMs) {
    browseIndex_ = 4;
    // Compress, spring open, then settle into a broad smile.
    excitedKeyframes_[0] = Keyframe{
        makeSquintPose(idlePose_, 0.96f, 0.34f, 10.0f),
        100,
        25,
        Easing::Snappy,
    };
    excitedKeyframes_[1] = Keyframe{
        makeSquintPose(idlePose_, 1.30f, 1.08f, -20.0f),
        180,
        180,
        Easing::Spring,
    };
    excitedKeyframes_[2] = Keyframe{
        makeSquintPose(idlePose_, 1.15f, 0.92f, -8.0f),
        150,
        100,
        Easing::Spring,
    };
    excitedKeyframes_[3] = Keyframe{
        makeSquintPose(idlePose_, 1.72f, 0.25f, -4.0f),
        190,
        650,
        Easing::Spring,
    };
    playKeyframes(excitedKeyframes_, 4, nowMs, true);
}

void MimoFace::showCurious(uint32_t nowMs) {
    browseIndex_ = 5;
    FacePose curious = idlePose_;
    curious.leftEye = makeSquintEye(idlePose_.leftEye, 1.18f, 1.12f, -8.0f);
    curious.rightEye = makeSquintEye(idlePose_.rightEye, 0.88f, 0.84f, 2.0f);
    curious.leftEye.browY = -idlePose_.leftEye.height * 0.64f;
    curious.rightEye.browY = -idlePose_.rightEye.height * 0.64f;
    curious.leftEye.browTilt = -12.0f;
    curious.rightEye.browTilt = 8.0f;
    curious.leftEye.browOpacity = 0.8f;
    curious.rightEye.browOpacity = 0.55f;
    curiousKeyframes_[0] = Keyframe{
        makeSquintPose(idlePose_, 1.0f, 0.92f, -4.0f),
        120,
        40,
        Easing::Snappy,
    };
    curiousKeyframes_[1] = Keyframe{curious, 240, 850, Easing::Spring};
    FacePose settle = curious;
    settle.leftEye.width = idlePose_.leftEye.width * 1.12f;
    settle.rightEye.width = idlePose_.rightEye.width * 0.92f;
    curiousKeyframes_[2] = Keyframe{settle, 260, 520, Easing::Smooth};
    playKeyframes(curiousKeyframes_, 3, nowMs, true);
}

void MimoFace::showConfused(uint32_t nowMs) {
    browseIndex_ = 6;
    FacePose first = idlePose_;
    first.leftEye = makeSquintEye(idlePose_.leftEye, 1.16f, 0.94f, -4.0f);
    first.rightEye = makeSquintEye(idlePose_.rightEye, 0.86f, 0.82f, 2.0f);
    first.leftEye.angle = 8.0f;
    first.rightEye.angle = -6.0f;
    FacePose second = first;
    second.leftEye = makeSquintEye(idlePose_.leftEye, 0.86f, 0.82f, 2.0f);
    second.rightEye = makeSquintEye(idlePose_.rightEye, 1.16f, 0.94f, -4.0f);
    second.leftEye.angle = 6.0f;
    second.rightEye.angle = -8.0f;
    FacePose finalPose = idlePose_;
    finalPose.leftEye.upperLid = 0.20f;
    finalPose.rightEye.upperLid = 0.20f;
    finalPose.leftEye.upperLidTilt = -0.30f;
    finalPose.rightEye.upperLidTilt = 0.30f;
    finalPose.leftEye.browY = -idlePose_.leftEye.height * 0.64f;
    finalPose.rightEye.browY = -idlePose_.rightEye.height * 0.64f;
    finalPose.leftEye.browTilt = 12.0f;
    finalPose.rightEye.browTilt = -12.0f;
    finalPose.leftEye.browOpacity = 0.8f;
    finalPose.rightEye.browOpacity = 0.8f;
    confusedKeyframes_[0] = Keyframe{first, 170, 280, Easing::Snappy};
    confusedKeyframes_[1] = Keyframe{second, 280, 400, Easing::Spring};
    confusedKeyframes_[2] = Keyframe{finalPose, 260, 700, Easing::Smooth};
    playKeyframes(confusedKeyframes_, 3, nowMs, true);
}

void MimoFace::showAngry(uint32_t nowMs) {
    browseIndex_ = 7;
    FacePose angry = idlePose_;
    const auto shapeAngryEye = [](EyePose &eye, float tilt) {
        eye.width *= 1.22f;
        eye.height *= 0.74f;
        eye.radius = eye.height / 2.0f;
        eye.upperLid = 0.20f;
        eye.upperLidTilt = tilt;
        eye.browY = -eye.height * 0.72f;
        eye.browTilt = tilt > 0.0f ? 20.0f : -20.0f;
        eye.browOpacity = 1.0f;
    };
    shapeAngryEye(angry.leftEye, 0.52f);
    shapeAngryEye(angry.rightEye, -0.52f);
    angryKeyframes_[0] = Keyframe{
        makeSquintPose(idlePose_, 0.98f, 0.82f, 4.0f),
        150,
        70,
        Easing::Snappy,
    };
    angryKeyframes_[1] = Keyframe{angry, 240, 1000, Easing::Spring};
    FacePose release = angry;
    release.leftEye.upperLid = 0.12f;
    release.rightEye.upperLid = 0.12f;
    release.leftEye.browOpacity = 0.78f;
    release.rightEye.browOpacity = 0.78f;
    angryKeyframes_[2] = Keyframe{release, 190, 300, Easing::Smooth};
    playKeyframes(angryKeyframes_, 3, nowMs, true);
}

void MimoFace::showSad(uint32_t nowMs) {
    browseIndex_ = 9;
    FacePose first = idlePose_;
    first.leftEye.upperLid = 0.12f;
    first.rightEye.upperLid = 0.12f;
    first.leftEye.upperLidTilt = -0.20f;
    first.rightEye.upperLidTilt = 0.20f;
    first.leftEye.browY = -idlePose_.leftEye.height * 0.64f;
    first.rightEye.browY = -idlePose_.rightEye.height * 0.64f;
    first.leftEye.browTilt = -12.0f;
    first.rightEye.browTilt = 12.0f;
    first.leftEye.browOpacity = 0.55f;
    first.rightEye.browOpacity = 0.55f;
    FacePose droop = first;
    droop.leftEye.height *= 0.78f;
    droop.rightEye.height *= 0.78f;
    droop.leftEye.centerY += 12.0f;
    droop.rightEye.centerY += 12.0f;
    droop.leftEye.upperLid = 0.32f;
    droop.rightEye.upperLid = 0.32f;
    droop.leftEye.browTilt = -18.0f;
    droop.rightEye.browTilt = 18.0f;
    droop.leftEye.browOpacity = 0.9f;
    droop.rightEye.browOpacity = 0.9f;
    sadKeyframes_[0] = Keyframe{first, 280, 250, Easing::Smooth};
    sadKeyframes_[1] = Keyframe{droop, 430, 1200, Easing::Smooth};
    sadKeyframes_[2] = Keyframe{
        makeSquintPose(droop, 1.02f, 0.72f, 5.0f),
        360,
        700,
        Easing::Smooth,
    };
    playKeyframes(sadKeyframes_, 3, nowMs, true);
}

void MimoFace::showSleepy(uint32_t nowMs) {
    browseIndex_ = 10;
    FacePose heavyLids = idlePose_;
    heavyLids.leftEye.upperLid = 0.36f;
    heavyLids.rightEye.upperLid = 0.36f;
    heavyLids.leftEye.browY = -idlePose_.leftEye.height * 0.64f;
    heavyLids.rightEye.browY = -idlePose_.rightEye.height * 0.64f;
    FacePose nearlyClosed = heavyLids;
    nearlyClosed.leftEye.height *= 0.42f;
    nearlyClosed.rightEye.height *= 0.42f;
    nearlyClosed.leftEye.centerY += 24.0f;
    nearlyClosed.rightEye.centerY += 24.0f;
    nearlyClosed.leftEye.upperLid = 0.72f;
    nearlyClosed.rightEye.upperLid = 0.72f;
    sleepyKeyframes_[0] = Keyframe{heavyLids, 320, 380, Easing::Smooth};
    sleepyKeyframes_[1] = Keyframe{nearlyClosed, 520, 1300, Easing::Smooth};
    playKeyframes(sleepyKeyframes_, 2, nowMs, true);
}

void MimoFace::startDizzySequence(uint32_t nowMs, PlaybackMode playbackMode,
                                  bool returnToBase) {
    browseIndex_ = 11;
    FacePose first = makeSquintPose(idlePose_, 1.55f, 1.55f, -3.0f);
    first.leftEye.height = first.leftEye.width;
    first.rightEye.height = first.rightEye.width;
    first.leftEye.radius = first.leftEye.width / 2.0f;
    first.rightEye.radius = first.rightEye.width / 2.0f;
    FacePose second = first;
    second.leftEye.centerY += 12.0f;
    second.rightEye.centerY -= 12.0f;
    second.leftEye.width *= 0.92f;
    second.rightEye.width *= 1.08f;
    second.leftEye.height = second.leftEye.width;
    second.rightEye.height = second.rightEye.width;
    second.leftEye.radius = second.leftEye.width / 2.0f;
    second.rightEye.radius = second.rightEye.width / 2.0f;
    FacePose settle = first;
    settle.leftEye.centerY -= 6.0f;
    settle.rightEye.centerY += 6.0f;
    dizzyKeyframes_[0] = Keyframe{first, 180, 150, Easing::Spring};
    dizzyKeyframes_[1] = Keyframe{second, 210, 150, Easing::Spring};
    dizzyKeyframes_[2] = Keyframe{settle, 210, 360, Easing::Spring};
    playKeyframes(dizzyKeyframes_, 3, nowMs, returnToBase, playbackMode);
}

void MimoFace::showDizzy(uint32_t nowMs) {
    startDizzySequence(nowMs, PlaybackMode::Once, true);
}

void MimoFace::showDizzyLoop(uint32_t nowMs) {
    startDizzySequence(nowMs, PlaybackMode::Loop, false);
}

void MimoFace::resumeBaseExpression(uint32_t nowMs) {
    const uint8_t savedBrowseIndex = browseIndex_;
    if (activeBaseExpression_ == BaseExpression::Listening) {
        showListening(nowMs);
    } else if (activeBaseExpression_ == BaseExpression::Thinking) {
        showThinking(nowMs);
    } else {
        showIdle(nowMs);
    }
    browseIndex_ = savedBrowseIndex;
}

void MimoFace::showListening(uint32_t nowMs) {
    browseIndex_ = 1;
    // Alternate between attentive and slightly asymmetric listening poses.
    listeningKeyframes_[0].pose =
        makeSquintPose(idlePose_, 1.04f, 1.03f, -3.0f);
    listeningKeyframes_[0].pose.leftEye.angle = -12.0f;
    listeningKeyframes_[0].pose.rightEye.angle = 12.0f;
    listeningKeyframes_[0].transitionMs = 360;
    listeningKeyframes_[0].holdMs = 900;
    listeningKeyframes_[0].easing = Easing::Smooth;

    listeningKeyframes_[1].pose = idlePose_;
    listeningKeyframes_[1].pose.leftEye =
        makeSquintEye(idlePose_.leftEye, 0.98f, 0.96f, -4.0f);
    listeningKeyframes_[1].pose.rightEye =
        makeSquintEye(idlePose_.rightEye, 1.08f, 1.04f, -2.0f);
    listeningKeyframes_[1].pose.leftEye.angle = -5.0f;
    listeningKeyframes_[1].pose.rightEye.angle = 5.0f;
    listeningKeyframes_[1].transitionMs = 560;
    listeningKeyframes_[1].holdMs = 1300;
    listeningKeyframes_[1].easing = Easing::Smooth;

    listeningKeyframes_[2].pose = makeSquintPose(idlePose_, 1.02f, 1.0f, -1.0f);
    listeningKeyframes_[2].pose.leftEye.angle = -2.0f;
    listeningKeyframes_[2].pose.rightEye.angle = 2.0f;
    listeningKeyframes_[2].transitionMs = 500;
    listeningKeyframes_[2].holdMs = 1100;
    listeningKeyframes_[2].easing = Easing::Smooth;

    setBaseExpression(BaseExpression::Listening, listeningKeyframes_[0].pose,
                      nowMs);
    playKeyframes(listeningKeyframes_, 3, nowMs, false, PlaybackMode::Loop);
}

void MimoFace::showThinking(uint32_t nowMs) {
    browseIndex_ = 2;
    // Build each thinking pose from the canonical open-eye geometry.
    const auto makeThinkingPose = [this](float leftWidth, float leftHeight,
                                         float leftOffset, float rightWidth,
                                         float rightHeight, float rightOffset,
                                         float browTilt) {
        FacePose pose = idlePose_;
        pose.leftEye =
            makeSquintEye(idlePose_.leftEye, leftWidth, leftHeight, leftOffset);
        pose.rightEye = makeSquintEye(idlePose_.rightEye, rightWidth,
                                      rightHeight, rightOffset);
        pose.leftEye.centerX += 5.0f;
        pose.rightEye.centerX += 5.0f;
        pose.leftEye.upperLid = 0.30f;
        pose.rightEye.upperLid = 0.30f;
        pose.leftEye.lowerLid = 0.12f;
        pose.rightEye.lowerLid = 0.12f;
        pose.leftEye.upperLidTilt = 0.45f;
        pose.rightEye.upperLidTilt = -0.45f;
        pose.leftEye.browY = -105.0f;
        pose.rightEye.browY = -105.0f;
        pose.leftEye.browTilt = browTilt;
        pose.rightEye.browTilt = -browTilt;
        pose.leftEye.browOpacity = 1.0f;
        pose.rightEye.browOpacity = 1.0f;
        return pose;
    };

    thinkingKeyframes_[0] = Keyframe{
        makeThinkingPose(0.88f, 0.86f, -6.0f, 1.06f, 0.94f, -2.0f, 15.0f),
        620,
        1200,
        Easing::Smooth,
    };
    thinkingKeyframes_[1] = Keyframe{
        makeThinkingPose(0.94f, 0.90f, -3.0f, 0.88f, 0.83f, -5.0f, 10.0f),
        640,
        1300,
        Easing::Smooth,
    };
    thinkingKeyframes_[2] = Keyframe{
        makeThinkingPose(0.86f, 0.82f, -5.0f, 1.02f, 0.92f, -3.0f, 18.0f),
        600,
        1250,
        Easing::Smooth,
    };
    thinkingKeyframes_[3] = Keyframe{
        makeThinkingPose(0.92f, 0.88f, -4.0f, 0.90f, 0.84f, -5.0f, 12.0f),
        620,
        1150,
        Easing::Smooth,
    };

    setBaseExpression(BaseExpression::Thinking, thinkingKeyframes_[0].pose,
                      nowMs);
    playKeyframes(thinkingKeyframes_, 4, nowMs, false, PlaybackMode::Loop);
}

void MimoFace::showNext(uint32_t nowMs) {
    showExpressionAt(static_cast<uint8_t>((browseIndex_ + 1) % 12), nowMs);
}

void MimoFace::showPrevious(uint32_t nowMs) {
    showExpressionAt(static_cast<uint8_t>((browseIndex_ + 11) % 12), nowMs);
}

void MimoFace::setTouchTarget(int16_t screenX, int16_t screenY) {
    touchActive_ = true;
    const int centerX = M5.Display.width() / 2;
    const int centerY = M5.Display.height() / 2;
    const int halfWidth = centerX > 0 ? centerX : 1;
    const int halfHeight = centerY > 0 ? centerY : 1;
    float normalizedX = (screenX - centerX) / static_cast<float>(halfWidth);
    float normalizedY = (screenY - centerY) / static_cast<float>(halfHeight);
    if (normalizedX < -1.0f)
        normalizedX = -1.0f;
    if (normalizedX > 1.0f)
        normalizedX = 1.0f;
    if (normalizedY < -1.0f)
        normalizedY = -1.0f;
    if (normalizedY > 1.0f)
        normalizedY = 1.0f;
    touchTargetX_ = normalizedX * M5.Display.width() * 0.075f;
    touchTargetY_ = normalizedY * M5.Display.height() * 0.075f;
}

void MimoFace::releaseTouch() { touchActive_ = false; }

void MimoFace::setTiltTarget(float normalizedX, float normalizedY,
                             float motionLeadX, float motionLeadY) {
    if (normalizedX < -1.0f)
        normalizedX = -1.0f;
    if (normalizedX > 1.0f)
        normalizedX = 1.0f;
    if (normalizedY < -1.0f)
        normalizedY = -1.0f;
    if (normalizedY > 1.0f)
        normalizedY = 1.0f;
    tiltTargetX_ = normalizedX * M5.Display.width() * 0.075f;
    tiltTargetY_ = normalizedY * M5.Display.height() * 0.075f;
    // Keep rotation lead small; the gaze spring naturally smooths gyro noise.
    if (motionLeadX < -1.0f)
        motionLeadX = -1.0f;
    if (motionLeadX > 1.0f)
        motionLeadX = 1.0f;
    if (motionLeadY < -1.0f)
        motionLeadY = -1.0f;
    if (motionLeadY > 1.0f)
        motionLeadY = 1.0f;
    tiltLeadTargetX_ = motionLeadX * M5.Display.width() * 0.025f;
    tiltLeadTargetY_ = motionLeadY * M5.Display.height() * 0.025f;
}

void MimoFace::setShakeTarget(float normalizedX, float normalizedY,
                              float intensity) {
    if (normalizedX < -1.0f)
        normalizedX = -1.0f;
    if (normalizedX > 1.0f)
        normalizedX = 1.0f;
    if (normalizedY < -1.0f)
        normalizedY = -1.0f;
    if (normalizedY > 1.0f)
        normalizedY = 1.0f;
    const float strength = clampUnit(intensity);
    shakeTargetX_ = normalizedX * M5.Display.width() * 0.025f * strength;
    shakeTargetY_ = normalizedY * M5.Display.height() * 0.025f * strength;
}

void MimoFace::showExpressionAt(uint8_t index, uint32_t nowMs) {
    switch (index) {
    case 0:
        showIdle(nowMs);
        break;
    case 1:
        showListening(nowMs);
        break;
    case 2:
        showThinking(nowMs);
        break;
    case 3:
        showHappy(nowMs);
        break;
    case 4:
        showExcited(nowMs);
        break;
    case 5:
        showCurious(nowMs);
        break;
    case 6:
        showConfused(nowMs);
        break;
    case 7:
        showAngry(nowMs);
        break;
    case 8:
        showSurprised(nowMs);
        break;
    case 9:
        showSad(nowMs);
        break;
    case 10:
        showSleepy(nowMs);
        break;
    case 11:
        showDizzy(nowMs);
        break;
    default:
        showIdle(nowMs);
        break;
    }
}

// Draw both eyes using the supplied face pose
void MimoFace::drawFace(const FacePose &pose) {
    drawEye(pose.leftEye);
    drawEye(pose.rightEye);
}

// Render the eye, lids, and brow from the center-based pose
void MimoFace::drawEye(const EyePose &eye) {
    const int x = static_cast<int>(eye.centerX - eye.width / 2.0f);
    const int y = static_cast<int>(eye.centerY - eye.height / 2.0f);
    const int width = static_cast<int>(eye.width);
    const int height = static_cast<int>(eye.height);
    const int radius = static_cast<int>(eye.radius);
    if (canRotateEye(eye)) {
        drawRotatedEye(eye);
    } else {
        M5.Display.fillRoundRect(x, y, width, height, radius, TFT_WHITE);
    }
    // Render lid closure and upper-lid tilt as black display coverage
    const int upperCover = lidCoverPixels(eye.upperLid, eye.height);
    if (upperCover > 0) {
        M5.Display.fillRect(x, y, width, upperCover, TFT_BLACK);
    }
    const int tilt = lidTiltPixels(eye.upperLidTilt, eye.height);
    const int remainingHeight = height - upperCover;
    int tiltHeight = tilt < 0 ? -tilt : tilt;
    if (tiltHeight > remainingHeight) {
        tiltHeight = remainingHeight;
    }
    if (width > 0 && remainingHeight > 0 && tiltHeight > 0) {
        const int lidY = y + upperCover;
        const int rightX = x + width - 1;
        const int bottomY = lidY + tiltHeight - 1;
        if (tilt > 0) {
            M5.Display.fillTriangle(x, lidY, rightX, lidY, rightX, bottomY,
                                    TFT_BLACK);
        } else {
            M5.Display.fillTriangle(x, lidY, x, bottomY, rightX, lidY,
                                    TFT_BLACK);
        }
    }
    const int lowerCover = lidCoverPixels(eye.lowerLid, eye.height);
    if (lowerCover > 0) {
        M5.Display.fillRect(x, y + height - lowerCover, width, lowerCover,
                            TFT_BLACK);
    }
    // Draw the brow only when its clamped opacity is visible
    const float browOpacity = clampUnit(eye.browOpacity);
    if (browOpacity > 0.01f) {
        const BrowGeometry brow = makeBrowGeometry(eye);
        // Map opacity to a gray value, from dark gray to white
        const uint8_t brightness =
            static_cast<uint8_t>(160.0f + 95.0f * browOpacity);
        const uint16_t browColor =
            M5.Display.color565(brightness, brightness, brightness);
        M5.Display.drawWideLine(brow.x1, brow.y1, brow.x2, brow.y2,
                                brow.thickness, browColor);
    }
}

void MimoFace::drawDizzySpiral(const EyePose &eye, uint32_t nowMs,
                               int8_t side) {
    constexpr uint32_t kSpiralRotationPeriodMs = 3200;
    constexpr int kSpiralSegments = 28;
    const float rotationPhase = (nowMs % kSpiralRotationPeriodMs) *
                                (2.0f * kPi / kSpiralRotationPeriodMs) * side;
    const float eyeRotation = eye.angle * kPi / 180.0f;
    const float radiusX = eye.width * 0.31f;
    const float radiusY = eye.height * 0.31f;
    const float thickness =
        (eye.width < eye.height ? eye.width : eye.height) * 0.065f;

    float previousX = eye.centerX + radiusX * cosf(rotationPhase + eyeRotation);
    float previousY = eye.centerY + radiusY * sinf(rotationPhase + eyeRotation);
    for (int segment = 1; segment <= kSpiralSegments; ++segment) {
        const float progress = segment / static_cast<float>(kSpiralSegments);
        const float radiusScale = 1.0f - progress * 0.84f;
        const float angle = rotationPhase + eyeRotation + progress * 4.0f * kPi;
        const float x = eye.centerX + radiusX * radiusScale * cosf(angle);
        const float y = eye.centerY + radiusY * radiusScale * sinf(angle);
        M5.Display.drawWideLine(previousX, previousY, x, y, thickness,
                                TFT_BLACK);
        previousX = x;
        previousY = y;
    }
    M5.Display.fillCircle(eye.centerX, eye.centerY, thickness * 0.65f,
                          TFT_WHITE);
}

void MimoFace::clearEye(const EyePose &eye) {
    const int x = static_cast<int>(eye.centerX - eye.width / 2.0f);
    const int y = static_cast<int>(eye.centerY - eye.height / 2.0f);
    const int width = static_cast<int>(eye.width);
    const int height = static_cast<int>(eye.height);
    // Clear the padded bounds of a rotated eye before drawing its new pose
    if (canRotateEye(eye)) {
        const float radians = eye.angle * kPi / 180.0f;
        const float halfWidth = eye.width / 2.0f;
        const float halfHeight = eye.height / 2.0f;
        // Find the axis-aligned bounds of the rotated eye
        const float rotatedHalfWidth = fabsf(cosf(radians)) * halfWidth +
                                       fabsf(sinf(radians)) * halfHeight;
        const float rotatedHalfHeight = fabsf(sinf(radians)) * halfWidth +
                                        fabsf(cosf(radians)) * halfHeight;
        // Leave a margin around the rotated outline when clearing pixels
        const int padding = 4;
        const int left =
            static_cast<int>(floorf(eye.centerX - rotatedHalfWidth)) - padding;
        const int top =
            static_cast<int>(floorf(eye.centerY - rotatedHalfHeight)) - padding;
        const int right =
            static_cast<int>(ceilf(eye.centerX + rotatedHalfWidth)) + padding;
        const int bottom =
            static_cast<int>(ceilf(eye.centerY + rotatedHalfHeight)) + padding;
        M5.Display.fillRect(left, top, right - left + 1, bottom - top + 1,
                            TFT_BLACK);
    } else {
        M5.Display.fillRect(x, y, width, height, TFT_BLACK);
    }
    if (clampUnit(eye.browOpacity) > 0.01f) {
        const BrowGeometry brow = makeBrowGeometry(eye);
        const int left = brow.x1 < brow.x2 ? brow.x1 : brow.x2;
        const int right = brow.x1 > brow.x2 ? brow.x1 : brow.x2;
        const int top = brow.y1 < brow.y2 ? brow.y1 : brow.y2;
        const int bottom = brow.y1 > brow.y2 ? brow.y1 : brow.y2;
        const int padding = static_cast<int>(ceilf(brow.thickness)) + 4;
        // Clear the padded bounds of the previous brow stroke
        M5.Display.fillRect(left - padding, top - padding,
                            right - left + 1 + 2 * padding,
                            bottom - top + 1 + 2 * padding, TFT_BLACK);
    }
}

void MimoFace::update(uint32_t nowMs) {
    // Update animations at a fixed cadence to limit display work
    if (nowMs - lastFrameMs_ < kBlinkFrameIntervalMs) {
        return;
    }
    lastFrameMs_ = nowMs;
    // Count updates that pass the cadence check for the performance report
    ++scheduledFrameCount_;
    // Advance the base pose toward its target during a transition
    // Track when the transition reaches its target pose
    bool transitionJustFinished = false;
    if (transitionActive_) {
        const uint32_t transitionElapsedMs = nowMs - transitionStartedAtMs_;
        if (transitionElapsedMs >= transitionDurationMs_) {
            basePose_ = transitionTargetPose_;
            transitionActive_ = false;
            transitionJustFinished = true;
        } else {
            const float progress =
                transitionElapsedMs / static_cast<float>(transitionDurationMs_);
            const float easedProgress =
                applyEasing(transitionEasing_, progress);
            basePose_ = interpolateFacePose(
                transitionFromPose_, transitionTargetPose_, easedProgress);
        }
    }
    if (sequenceActive_) {
        // Hold each completed pose before advancing to the next keyframe
        if (transitionJustFinished) {
            keyframeHoldUntilMs_ =
                nowMs + activeKeyframes_[activeKeyframeIndex_].holdMs;
        } else if (!transitionActive_ &&
                   static_cast<int32_t>(nowMs - keyframeHoldUntilMs_) >= 0) {
            int16_t nextIndex =
                static_cast<int16_t>(activeKeyframeIndex_) + playbackDirection_;

            if (playbackMode_ == PlaybackMode::Loop &&
                nextIndex >= activeKeyframeCount_) {
                nextIndex = 0;
            } else if (playbackMode_ == PlaybackMode::PingPong &&
                       activeKeyframeCount_ > 1) {
                if (nextIndex < 0 || nextIndex >= activeKeyframeCount_) {
                    playbackDirection_ = -playbackDirection_;
                    nextIndex = static_cast<int16_t>(activeKeyframeIndex_) +
                                playbackDirection_;
                }
            } else if (playbackMode_ == PlaybackMode::PingPong) {
                nextIndex = 0;
            }

            if (playbackMode_ != PlaybackMode::Once ||
                nextIndex < activeKeyframeCount_) {
                activeKeyframeIndex_ = static_cast<uint8_t>(nextIndex);
                const Keyframe &nextKeyframe =
                    activeKeyframes_[activeKeyframeIndex_];
                transitionTo(nextKeyframe.pose, nowMs,
                             nextKeyframe.transitionMs, nextKeyframe.easing);
            } else {
                sequenceActive_ = false;
                activeKeyframes_ = nullptr;
                activeKeyframeCount_ = 0;
                const bool shouldReturnToBase = returnToBaseAfterSequence_;
                returnToBaseAfterSequence_ = false;
                if (shouldReturnToBase) {
                    resumeBaseExpression(nowMs);
                }
            }
        }
    }
    // Start at the deadline; signed delta handles millis() wrapping
    if (!blinkActive_ && static_cast<int32_t>(nowMs - nextBlinkAtMs_) >= 0) {
        blinkActive_ = true;
        blinkStartedAtMs_ = nowMs;
    }
    const uint32_t totalBlinkMs = kBlinkCloseMs + kBlinkOpenMs;
    uint32_t elapsedMs = 0;
    float openness = 1.0f;
    bool blinkFinished = false;
    if (blinkActive_) {
        elapsedMs = nowMs - blinkStartedAtMs_;
        // Linearly close, then reopen the eyes over the configured durations
        if (elapsedMs < kBlinkCloseMs) {
            openness = 1.0f - elapsedMs / static_cast<float>(kBlinkCloseMs);
        } else if (elapsedMs < totalBlinkMs) {
            openness =
                (elapsedMs - kBlinkCloseMs) / static_cast<float>(kBlinkOpenMs);
        } else {
            openness = 1.0f;
            blinkFinished = true;
        }
    }

    // Use uptime to calculate the point in the repeating breathing cycle
    const float phase = 2.0f * kPi * (nowMs % kBreathingPeriodMs) /
                        static_cast<float>(kBreathingPeriodMs);
    const float breathingScale = 1.0f + kBreathingAmplitude * sin(phase);
    FacePose nextPose = basePose_;

    // Apply breathing first, then scale eye height by the blink openness
    const float leftBreathingHeight = basePose_.leftEye.height * breathingScale;
    const float rightBreathingHeight =
        basePose_.rightEye.height * breathingScale;
    nextPose.leftEye.height =
        kMinimumBlinkHeight +
        (leftBreathingHeight - kMinimumBlinkHeight) * openness;
    nextPose.rightEye.height =
        kMinimumBlinkHeight +
        (rightBreathingHeight - kMinimumBlinkHeight) * openness;
    const float leftRadiusLimit = nextPose.leftEye.height / 2.0f;
    nextPose.leftEye.radius = leftRadiusLimit < basePose_.leftEye.radius
                                  ? leftRadiusLimit
                                  : basePose_.leftEye.radius;
    const float rightRadiusLimit = nextPose.rightEye.height / 2.0f;
    nextPose.rightEye.radius = rightRadiusLimit < basePose_.rightEye.radius
                                   ? rightRadiusLimit
                                   : basePose_.rightEye.radius;

    // A damped spring lets the gaze follow touch and settle back smoothly.
    constexpr float kInteractionStepSeconds = 0.016f;
    constexpr float kTouchStiffness = 180.0f;
    constexpr float kTouchDamping = 24.0f;
    const float gazeTargetX =
        touchActive_ ? touchTargetX_ : tiltTargetX_ + tiltLeadTargetX_;
    const float gazeTargetY =
        touchActive_ ? touchTargetY_ : tiltTargetY_ + tiltLeadTargetY_;
    touchVelocityX_ += ((gazeTargetX - touchOffsetX_) * kTouchStiffness -
                        touchVelocityX_ * kTouchDamping) *
                       kInteractionStepSeconds;
    touchVelocityY_ += ((gazeTargetY - touchOffsetY_) * kTouchStiffness -
                        touchVelocityY_ * kTouchDamping) *
                       kInteractionStepSeconds;
    touchOffsetX_ += touchVelocityX_ * kInteractionStepSeconds;
    touchOffsetY_ += touchVelocityY_ * kInteractionStepSeconds;

    // Let the invisible head follow gaze more slowly than the eyes.
    const float gazeRangeX = M5.Display.width() * 0.075f;
    const float gazeRangeY = M5.Display.height() * 0.075f;
    float normalizedHeadX = gazeRangeX > 0.0f ? gazeTargetX / gazeRangeX : 0.0f;
    float normalizedHeadY = gazeRangeY > 0.0f ? gazeTargetY / gazeRangeY : 0.0f;
    if (normalizedHeadX < -1.0f)
        normalizedHeadX = -1.0f;
    if (normalizedHeadX > 1.0f)
        normalizedHeadX = 1.0f;
    if (normalizedHeadY < -1.0f)
        normalizedHeadY = -1.0f;
    if (normalizedHeadY > 1.0f)
        normalizedHeadY = 1.0f;
    const float targetYaw = normalizedHeadX * (touchActive_ ? 32.0f : 24.0f);
    const float targetPitch = normalizedHeadY * (touchActive_ ? 23.0f : 16.0f);
    const float targetRoll = -normalizedHeadX * (touchActive_ ? 8.0f : 5.0f);
    const float headStiffness = touchActive_ ? 48.0f : 20.0f;
    const float headDamping = touchActive_ ? 11.5f : 8.0f;
    const auto updateHeadAxis = [&](float target, float &angle,
                                    float &velocity) {
        velocity +=
            ((target - angle) * headStiffness - velocity * headDamping) *
            kInteractionStepSeconds;
        angle += velocity * kInteractionStepSeconds;
    };
    updateHeadAxis(targetYaw, headYaw_, headYawVelocity_);
    updateHeadAxis(targetPitch, headPitch_, headPitchVelocity_);
    updateHeadAxis(targetRoll, headRoll_, headRollVelocity_);
    if (headYaw_ < -34.0f)
        headYaw_ = -34.0f;
    if (headYaw_ > 34.0f)
        headYaw_ = 34.0f;
    if (headPitch_ < -25.0f)
        headPitch_ = -25.0f;
    if (headPitch_ > 25.0f)
        headPitch_ = 25.0f;
    if (headRoll_ < -10.0f)
        headRoll_ = -10.0f;
    if (headRoll_ > 10.0f)
        headRoll_ = 10.0f;

    // A quicker spring turns sudden device movement into a brief face recoil.
    constexpr float kShakeStiffness = 235.0f;
    constexpr float kShakeDamping = 18.0f;
    shakeVelocityX_ += ((shakeTargetX_ - shakeOffsetX_) * kShakeStiffness -
                        shakeVelocityX_ * kShakeDamping) *
                       kInteractionStepSeconds;
    shakeVelocityY_ += ((shakeTargetY_ - shakeOffsetY_) * kShakeStiffness -
                        shakeVelocityY_ * kShakeDamping) *
                       kInteractionStepSeconds;
    shakeOffsetX_ += shakeVelocityX_ * kInteractionStepSeconds;
    shakeOffsetY_ += shakeVelocityY_ * kInteractionStepSeconds;

    // Small idle glances yield as tilt becomes the stronger attention cue.
    float idleGlanceX = 0.0f;
    float idleGlanceY = 0.0f;
    if (activeBaseExpression_ == BaseExpression::Idle && !sequenceActive_ &&
        !transitionActive_ && !touchActive_) {
        const float gazeRangeX = M5.Display.width() * 0.075f;
        const float gazeRangeY = M5.Display.height() * 0.075f;
        const float horizontalTilt =
            gazeRangeX > 0.0f ? fabsf(tiltTargetX_ / gazeRangeX) : 0.0f;
        const float verticalTilt =
            gazeRangeY > 0.0f ? fabsf(tiltTargetY_ / gazeRangeY) : 0.0f;
        const float strongerTilt =
            horizontalTilt > verticalTilt ? horizontalTilt : verticalTilt;
        const float attentionWeight =
            1.0f - clampUnit((strongerTilt - 0.08f) / 0.32f);
        const EyeAttentionOffset glance =
            sampleIdleGlance(nowMs, M5.Display.width(), M5.Display.height());
        idleGlanceX = glance.x * attentionWeight;
        idleGlanceY = glance.y * attentionWeight;
    }

    const float gazeOffsetX = touchOffsetX_ + shakeOffsetX_ + idleGlanceX;
    const float gazeOffsetY = touchOffsetY_ + shakeOffsetY_ + idleGlanceY;
    projectFaceOnHead(nextPose, M5.Display.width() / 2.0f,
                      M5.Display.height() / 2.0f, M5.Display.height(), headYaw_,
                      headPitch_, headRoll_);
    nextPose.leftEye.centerX += gazeOffsetX;
    nextPose.rightEye.centerX += gazeOffsetX;
    nextPose.leftEye.centerY += gazeOffsetY;
    nextPose.rightEye.centerY += gazeOffsetY;

    // Animate spirals more slowly than the main face to limit display writes.
    const bool dizzyActive =
        sequenceActive_ && activeKeyframes_ == dizzyKeyframes_;
    const bool spiralFrameDue =
        dizzyActive && nowMs - lastDizzyPatternFrameMs_ >= 32;
    // Skip ordinary frames unless pixel rounding changes eye geometry.
    const bool poseChanged =
        eyeGeometryChanged(pose_.leftEye, nextPose.leftEye) ||
        eyeGeometryChanged(pose_.rightEye, nextPose.rightEye) || spiralFrameDue;
    if (poseChanged) {
        // Measure the time spent updating the display for this frame
        const uint32_t renderStartedUs = micros();
        M5.Display.startWrite();
        clearEye(pose_.leftEye);
        clearEye(pose_.rightEye);
        pose_ = nextPose;
        drawEye(pose_.leftEye);
        drawEye(pose_.rightEye);
        if (dizzyActive) {
            drawDizzySpiral(pose_.leftEye, nowMs, -1);
            drawDizzySpiral(pose_.rightEye, nowMs, 1);
            lastDizzyPatternFrameMs_ = nowMs;
        }
        M5.Display.endWrite();
        const uint32_t renderTimeUs = micros() - renderStartedUs;
        ++drawCount_;
        totalRenderTimeUs_ += renderTimeUs;
        if (renderTimeUs > maximumRenderTimeUs_) {
            maximumRenderTimeUs_ = renderTimeUs;
        }
    } else {
        pose_ = nextPose;
    }
    if (blinkFinished) {
        blinkActive_ = false;
        // Schedule the next blink after this one finishes
        nextBlinkAtMs_ = nowMs + kBlinkRepeatDelayMs;
    }

    // Report update and draw rates and render latency for each metrics window
    const uint32_t windowMs = nowMs - metricsWindowStartedMs_;
    if (windowMs >= kMetricsWindowMs) {
        const float updateFps = scheduledFrameCount_ * 1000.0f / windowMs;
        const float drawFps = drawCount_ * 1000.0f / windowMs;
        const float averageRenderMs =
            drawCount_ > 0 ? totalRenderTimeUs_ / (drawCount_ * 1000.0f) : 0.0f;
        Serial.printf("[Mimo perf] update_fps=%.1f draw_fps=%.1f "
                      "draw_avg=%.2fms draw_max=%.2fms\n",
                      updateFps, drawFps, averageRenderMs,
                      maximumRenderTimeUs_ / 1000.0f);
        metricsWindowStartedMs_ = nowMs;
        scheduledFrameCount_ = 0;
        drawCount_ = 0;
        totalRenderTimeUs_ = 0;
        maximumRenderTimeUs_ = 0;
    }
}
