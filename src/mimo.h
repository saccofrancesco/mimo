// SPDX-License-Identifier: MIT

#pragma once

#include <M5Unified.h>
#include <esp_heap_caps.h>
#include <memory>

#include "ambientSelection.h"

enum class ExpressionId : uint8_t {
    Idle = 0,
    Listening,
    Thinking,
    Happy,
    Excited,
    Curious,
    Confused,
    Angry,
    Surprised,
    Sad,
    Sleepy,
    Dizzy,
    Skeptical,
    Determined,
    Sheepish,
    Content,
    // Activity clips share the keyframe player and stay out of swipe browsing.
    PractiseWink,
    GetComfortable,
    CheckUnderneath,
    MovingItch,
    FailedWink,
    WinkRetry,
    Count,
};

// Idle represents the observing glance. Gesture reactions are not spontaneous.
constexpr ExpressionId kIdleChoices[] = {
    ExpressionId::Idle,     ExpressionId::Listening, ExpressionId::Thinking,
    ExpressionId::Excited,  ExpressionId::Curious,   ExpressionId::Confused,
    ExpressionId::Sad,
};
constexpr uint8_t kAmbientChoiceCount =
    sizeof(kIdleChoices) / sizeof(kIdleChoices[0]);

// Owns Mimo's expression timeline, ambient motion, and direct display drawing.
// Home-screen input interpretation lives in MimoInteractions.
class MimoFace {
  public:
    enum class Easing : uint8_t { Smooth, Snappy, Fall, Brake, Gather };
    enum class PlaybackMode : uint8_t { Once, Loop, PingPong };

    // Expression data uses a 1000 x 1000 design space, scaled while drawing.
    struct Oscillator {
        float offset;
        float amplitude;
        float angularFrequency;
        float phase;
    };

    struct MotionProfile {
        Oscillator faceX;
        Oscillator faceY;
        Oscillator eyeX;
        Oscillator eyeY;
        Oscillator scale;
        uint16_t blendInMs;
        uint16_t blendOutMs;
    };

    struct BlinkSettings {
        bool enabled;
        uint16_t initialDelayMs;
        uint16_t minIntervalMs;
        uint16_t maxIntervalMs;
        uint16_t closeMs;
        uint16_t openMs;
    };

    struct EyePose {
        float x;
        float y;
        float width;
        float height;
        float bend;
        float angle;
        float lid;
        float pupilX;
        float pupilY;
    };

    struct Pose {
        EyePose leftEye;
        EyePose rightEye;
        float faceScale;
        float faceX;
        float faceY;
        float headYaw;
        float headPitch;
        float headRoll;
    };

    struct Keyframe {
        Pose pose;
        uint16_t transitionMs;
        uint16_t holdMs;
        Easing easing;
    };

    struct ExpressionSpec {
        const Keyframe *keyframes;
        uint8_t keyframeCount;
        PlaybackMode defaultPlaybackMode;
        BlinkSettings blink;
        MotionProfile motion;
        bool persistent;
    };

    // Expression playback.
    bool begin();
    void update(uint32_t nowMs);
    void show(ExpressionId expression, uint32_t nowMs, bool autoReturn = true,
              uint16_t firstTransitionMs = 0);
    void play(ExpressionId expression, uint32_t nowMs, PlaybackMode mode,
              bool returnToBase = false, uint16_t firstTransitionMs = 0);
    bool showFromCommand(const String &command, uint32_t nowMs);

    // Interactive offsets are targets; update() eases the visible pose to them.
    void setTouchTarget(int16_t screenX, int16_t screenY);
    void releaseTouch();
    void setSwipeOffset(float screenDeltaX, float screenDeltaY,
                        int8_t previewDirection);
    void releaseSwipe();
    void commitSwipe(int8_t direction, uint32_t nowMs,
                     uint16_t firstTransitionMs = 160);
    void setTiltTarget(float normalizedX, float normalizedY,
                       float motionLeadX = 0.0f, float motionLeadY = 0.0f);
    void setShakeTarget(float normalizedX, float normalizedY, float intensity);

    void reactToPowerConnection(uint32_t nowMs);

    ExpressionId activeExpression() const { return targetExpression_; }
    ExpressionId baseExpression() const { return baseExpression_; }

  private:
    // Track the affected pixels so animation clears only the previous drawing.
    struct DirtyRect {
        DirtyRect() = default;
        DirtyRect(int16_t rectX, int16_t rectY, int16_t rectWidth,
                  int16_t rectHeight, bool isValid)
            : x(rectX), y(rectY), width(rectWidth), height(rectHeight),
              valid(isValid) {}

        int16_t x = 0;
        int16_t y = 0;
        int16_t width = 0;
        int16_t height = 0;
        bool valid = false;
    };

    static const ExpressionSpec &spec(ExpressionId expression);
    static Pose interpolate(const Pose &from, const Pose &to, float progress,
                            Easing easing);
    static EyePose interpolateEye(const EyePose &from, const EyePose &to,
                                  float amount);
    static float ease(Easing easing, float progress);

    ExpressionId adjacentExpression(int8_t direction) const;
    void startKeyframe(uint8_t index, uint32_t nowMs,
                       uint16_t transitionOverrideMs = 0);
    void sampleCurrentPose(uint32_t nowMs);
    uint32_t currentKeyframeEndsAt() const;
    uint32_t remainingPlaybackMs(uint32_t nowMs) const;
    void advanceTimeline(uint32_t nowMs);
    void completePlayback(uint32_t nowMs);
    void scheduleNextBlink(uint32_t nowMs, bool useInitialDelay);
    bool hasActiveAmbientInteraction() const;
    void startAmbientAction(uint32_t nowMs);
    void updateInteraction(uint32_t nowMs);
    Pose chargingPose(const Pose &underlying, uint32_t nowMs);
    void render(uint32_t nowMs);
    bool drawEye(const EyePose &eye, float centerX, float centerY, float blink,
                 int8_t side, uint32_t nowMs, float dizzyStrength,
                 bool physicalCopy);
    void drawDizzyEyePattern(const EyePose &eye, float centerX, float centerY,
                             int8_t side, uint32_t nowMs, float strength,
                             const DirtyRect *bufferBounds,
                             bool physicalCopy);
    void fillCircleInEyeBuffer(const DirtyRect &bounds, int centerX,
                               int centerY, int radius, uint16_t color,
                               bool physicalCopy);
    void drawDizzyLightning(const EyePose &eye, float centerX, float centerY,
                            int8_t side);
    DirtyRect eyeBounds(const EyePose &eye, float centerX, float centerY,
                        float blink) const;
    void clearDirtyRect(const DirtyRect &rect);
    void clearUncoveredPrevious(const DirtyRect &previous,
                                const DirtyRect &current);
    float blinkScale(uint32_t nowMs);

    // Playback state describes the target expression and current keyframe.
    bool ready_ = false;
    bool forceRender_ = true;
    bool requiresFullClear_ = true;
    std::unique_ptr<uint16_t, void (*)(void *)> eyePixels_{nullptr,
                                                         heap_caps_free};
    size_t eyePixelCapacity_ = 0;
    uint32_t drawFpsWindowStartMs_ = 0;
    uint32_t drawFrameCount_ = 0;
    // Capture the composed frame, including gaze, tilt and eyelid closure.
    // These are screen coordinates, after projection and display scaling.
    struct DisplayedFace {
        EyePose left;
        EyePose right;
        float centerX;
        float centerY;
        float blink;
        float dizzy;
    };
    DisplayedFace displayed_{};
    DisplayedFace outgoing_{};
    uint16_t handoffMs_ = 0;
    Pose currentPose_{};
    Pose fromPose_{};
    Pose targetPose_{};
    ExpressionId targetExpression_ = ExpressionId::Idle;
    ExpressionId baseExpression_ = ExpressionId::Idle;
    ExpressionId browseExpression_ = ExpressionId::Idle;
    uint8_t activeKeyframeIndex_ = 0;
    PlaybackMode activePlaybackMode_ = PlaybackMode::Loop;
    int8_t playbackDirection_ = 1;
    bool playbackComplete_ = false;
    bool returnToBase_ = false;
    uint32_t transitionStartedMs_ = 0;
    uint32_t transitionDurationMs_ = 260;
    Easing transitionEasing_ = Easing::Smooth;
    uint32_t expressionStartedMs_ = 0;
    uint32_t nextBlinkAtMs_ = 0;
    uint32_t blinkStartedMs_ = 0;
    bool blinkActive_ = false;
    bool secondBlinkPending_ = false;
    bool secondBlinkInProgress_ = false;
    uint32_t nextAmbientAtMs_ = 0;
    bool ambientScheduled_ = false;
    AmbientSelection<kAmbientChoiceCount> ambientSelection_;
    bool ambientPlaybackActive_ = false;
    ExpressionId lastPlayedExpression_ = ExpressionId::Count;

    // Full activities get their own cooldown and a failed wink can cue a retry.
    bool activityScheduled_ = false;
    uint32_t nextActivityAtMs_ = 0;
    static constexpr uint8_t kActivityCount =
        static_cast<uint8_t>(ExpressionId::FailedWink) -
        static_cast<uint8_t>(ExpressionId::PractiseWink);
    AmbientSelection<kActivityCount> activitySelection_;
    uint8_t lastActivityIndex_ = kActivityCount;
    bool winkRetryPending_ = false;
    uint32_t winkRetryAtMs_ = 0;

    // Ambient observing temporarily directs the gaze while Idle is playing.
    bool observingMirrored_ = false;
    uint32_t observingStartedMs_ = 0;
    bool observingActive_ = false;

    uint32_t chargingAnimationStartedMs_ = 0;
    bool chargingAnimationActive_ = false;

    // Touch, tilt, shake, and swipe targets blend into the rendered pose.
    bool touchActive_ = false;
    float touchTargetX_ = 0.0f;
    float touchTargetY_ = 0.0f;
    float tiltTargetX_ = 0.0f;
    float tiltTargetY_ = 0.0f;
    float tiltLeadTargetX_ = 0.0f;
    float tiltLeadTargetY_ = 0.0f;
    float shakeTargetX_ = 0.0f;
    float shakeTargetY_ = 0.0f;
    float shakeOffsetX_ = 0.0f;
    float shakeOffsetY_ = 0.0f;
    float shakeVelocityX_ = 0.0f;
    float shakeVelocityY_ = 0.0f;
    float shakeIntensityTarget_ = 0.0f;
    float shakeIntensity_ = 0.0f;
    float interactionX_ = 0.0f;
    float interactionY_ = 0.0f;
    float interactionVelocityX_ = 0.0f;
    float interactionVelocityY_ = 0.0f;
    float headYaw_ = 0.0f;
    float headPitch_ = 0.0f;
    float headRoll_ = 0.0f;
    float headYawVelocity_ = 0.0f;
    float headPitchVelocity_ = 0.0f;
    float headRollVelocity_ = 0.0f;
    float attentionWeight_ = 1.0f;
    bool swipeActive_ = false;
    float swipeTargetX_ = 0.0f;
    float swipeTargetY_ = 0.0f;
    float swipeOffsetX_ = 0.0f;
    float swipeOffsetY_ = 0.0f;
    float swipeVelocityX_ = 0.0f;
    float swipeVelocityY_ = 0.0f;
    float swipePreviewAmount_ = 0.0f;
    float swipePreviewTarget_ = 0.0f;
    int8_t swipePreviewDirection_ = 0;
    uint32_t lastInteractionUpdateMs_ = 0;
    bool interactionClockStarted_ = false;
    uint32_t nextFrameUs_ = 0;
    bool frameScheduled_ = false;
    DirtyRect previousLeftBounds_{};
    DirtyRect previousRightBounds_{};
};
