#pragma once

#include <stdint.h>

// Geometry and expression controls for one rounded eye
struct EyePose {
    float centerX;  // Horizontal center in display pixels
    float centerY;  // Vertical center in display pixels
    float width;  // Eye width in display pixels
    float height;  // Eye height in display pixels
    float radius;  // Rounded-corner radius in display pixels
    float upperLid;  // Upper-lid closure amount
    float upperLidTilt;  // Upper-lid tilt
    float lowerLid;  // Lower-lid closure amount
    float browY;  // Brow offset from the eye center in display pixels
    float browTilt;  // Brow tilt
    float browOpacity;  // Brow opacity
    float angle;  // Eye rotation angle
};

// Pair of eye poses that together describe the face
struct FacePose {
    EyePose leftEye;
    EyePose rightEye;
};

// Curves that control how a pose moves during a transition
enum class Easing : uint8_t {
    Smooth,  // Smooth acceleration and deceleration
    Snappy,  // Quick start with a gentle finish
    Spring,  // Damped overshoot before settling at the target
};

// Controls how the player continues after its final keyframe.
enum class PlaybackMode : uint8_t {
    Once,
    Loop,
    PingPong,
};

// One face pose and its timing within an expression sequence
struct Keyframe {
    FacePose pose;  // Pose to reach for this keyframe
    uint32_t transitionMs;  // Time to transition to this pose, in milliseconds
    uint32_t holdMs;  // Time to hold this pose, in milliseconds
    Easing easing;  // Curve used to reach this pose
};

// Persistent expressions used as the base for temporary keyframe sequences
enum class BaseExpression : uint8_t {
    Idle,
    Listening,
    Thinking,
};

// Animates Mimo's face expressions and reports display performance
class MimoFace {
public:
    // Draw the initial pose and initialize the animation timers
    void begin();

    // Advance animations and collect metrics using uptime in milliseconds
    void update(uint32_t nowMs);

    // Restore the current face after another screen has been displayed
    void redraw();

    // Request the default idle expression
    void showIdle(uint32_t nowMs);

    // Start a timed sequence of happy expression poses
    void showHappy(uint32_t nowMs);

    // Start the surprised expression keyframe sequence
    void showSurprised(uint32_t nowMs);

    // Start the excited expression keyframe sequence
    void showExcited(uint32_t nowMs);

    // Start the curious expression keyframe sequence
    void showCurious(uint32_t nowMs);

    // Start the confused expression keyframe sequence
    void showConfused(uint32_t nowMs);

    // Start the angry expression keyframe sequence
    void showAngry(uint32_t nowMs);

    // Start the sad expression keyframe sequence
    void showSad(uint32_t nowMs);

    // Start the sleepy expression keyframe sequence
    void showSleepy(uint32_t nowMs);

    // Start the dizzy expression keyframe sequence
    void showDizzy(uint32_t nowMs);

    // Keep the dizzy sequence looping until the caller resumes the base pose
    void showDizzyLoop(uint32_t nowMs);

    // Resume the persistent base expression after a looping reaction
    void resumeBaseExpression(uint32_t nowMs);

    // Browse forward or backward through all expression types
    void showNext(uint32_t nowMs);
    void showPrevious(uint32_t nowMs);

    // Move the gaze toward a screen point while touch is held
    void setTouchTarget(int16_t screenX, int16_t screenY);

    // Return the gaze toward the center after touch release
    void releaseTouch();

    // Set gaze from tilt and a short gyroscope lead during device rotation
    void setTiltTarget(float normalizedX, float normalizedY,
                      float motionLeadX = 0.0f, float motionLeadY = 0.0f);

    // Add short-lived face motion from normalized shake acceleration
    void setShakeTarget(float normalizedX, float normalizedY, float intensity);

    // Select the listening expression
    void showListening(uint32_t nowMs);

    // Select the thinking expression
    void showThinking(uint32_t nowMs);

private:
    FacePose basePose_;  // Active pose before breathing and blinking
    FacePose pose_;  // Geometry currently shown on the display
    FacePose idlePose_;  // Default face geometry
    FacePose activeBasePose_;  // Persistent pose used by temporary sequences
    BaseExpression activeBaseExpression_;  // Currently selected base expression
    FacePose transitionFromPose_;  // Starting pose for the active transition
    FacePose transitionTargetPose_;  // Target pose for the active transition
    uint32_t transitionStartedAtMs_;  // Start time of the active transition
    uint32_t transitionDurationMs_;  // Duration of the active transition
    bool transitionActive_;  // Whether an expression transition is in progress
    Easing transitionEasing_;  // Curve used by the active transition
    uint32_t nextBlinkAtMs_;  // Next blink deadline, in milliseconds
    uint32_t blinkStartedAtMs_;  // Start time of the active blink
    uint32_t lastFrameMs_;  // Time the previous frame was drawn
    bool blinkActive_;  // True while the eyes are closing or opening
    uint32_t metricsWindowStartedMs_;  // Start of the current metrics window
    uint32_t scheduledFrameCount_;  // Updates counted in the current window
    uint32_t drawCount_;  // Display draws completed during the current window
    uint32_t totalRenderTimeUs_;  // Total display-write time in this window
    uint32_t maximumRenderTimeUs_;  // Longest display-write time in the window
    uint32_t lastDizzyPatternFrameMs_;  // Last animated spiral redraw time
    Keyframe happyKeyframes_[3];  // Timed poses in the happy sequence
    Keyframe surprisedKeyframes_[2];  // Poses for the surprised expression
    Keyframe excitedKeyframes_[4];  // Poses for the excited reaction
    Keyframe curiousKeyframes_[3];  // Poses for the curious reaction
    Keyframe confusedKeyframes_[3];  // Poses for the confused reaction
    Keyframe angryKeyframes_[3];  // Poses for the angry reaction
    Keyframe sadKeyframes_[3];  // Poses for the sad reaction
    Keyframe sleepyKeyframes_[2];  // Poses for the sleepy reaction
    Keyframe dizzyKeyframes_[3];  // Poses for the dizzy reaction
    Keyframe listeningKeyframes_[3];  // Poses in the persistent listening cycle
    Keyframe thinkingKeyframes_[4];  // Poses in the persistent thinking cycle
    const Keyframe* activeKeyframes_;  // Keyframes in the active sequence
    uint8_t activeKeyframeCount_;  // Number of poses in the active sequence
    uint8_t activeKeyframeIndex_;  // Index of the pose being played
    uint32_t keyframeHoldUntilMs_;  // Deadline for the next keyframe
    bool sequenceActive_;  // Whether a keyframe sequence is playing
    PlaybackMode playbackMode_;  // End-of-sequence behavior
    int8_t playbackDirection_;  // Direction through ping-pong keyframes
    bool returnToBaseAfterSequence_;  // Return to base after the sequence
    uint8_t browseIndex_;  // Current position in the expression browse order
    float touchTargetX_;  // Horizontal gaze destination in display pixels
    float touchTargetY_;  // Vertical gaze destination in display pixels
    float touchOffsetX_;  // Current horizontal gaze offset
    float touchOffsetY_;  // Current vertical gaze offset
    float touchVelocityX_;  // Horizontal gaze spring velocity
    float touchVelocityY_;  // Vertical gaze spring velocity
    float tiltTargetX_;  // Horizontal gaze destination from device tilt
    float tiltTargetY_;  // Vertical gaze destination from device tilt
    float tiltLeadTargetX_;  // Temporary horizontal lead from rotation
    float tiltLeadTargetY_;  // Temporary vertical lead from rotation
    float shakeTargetX_;  // Horizontal face impulse from device movement
    float shakeTargetY_;  // Vertical face impulse from device movement
    float shakeOffsetX_;  // Current horizontal shake offset
    float shakeOffsetY_;  // Current vertical shake offset
    float shakeVelocityX_;  // Horizontal shake spring velocity
    float shakeVelocityY_;  // Vertical shake spring velocity
    float headYaw_;  // Current horizontal head turn in degrees
    float headPitch_;  // Current vertical head tilt in degrees
    float headRoll_;  // Current side-to-side head tilt in degrees
    float headYawVelocity_;  // Horizontal head spring velocity
    float headPitchVelocity_;  // Vertical head spring velocity
    float headRollVelocity_;  // Roll spring velocity
    bool touchActive_;  // Touch gaze takes priority over device tilt

    // Render both eyes from the supplied pose
    void drawFace(const FacePose& pose);

    // Render the eye, lids, and brow from the center-based pose
    void drawEye(const EyePose& eye);

    // Draw the moving dark spiral used by the dizzy expression
    void drawDizzySpiral(const EyePose& eye, uint32_t nowMs, int8_t side);

    // Erase previous eye pixels and the visible brow stroke before redrawing
    void clearEye(const EyePose& eye);

    // Set the transition target and timing for an expression change
    void transitionTo(
        const FacePose& targetPose,
        uint32_t nowMs,
        uint32_t durationMs,
        Easing easing = Easing::Smooth);
    // Play keyframes and optionally return to the base expression when finished
    void playKeyframes(
        const Keyframe* keyframes,
        uint8_t keyframeCount,
        uint32_t nowMs,
        bool returnToBase,
        PlaybackMode playbackMode = PlaybackMode::Once);

    // Set the persistent expression and transition to its pose
    void setBaseExpression(
        BaseExpression expression,
        const FacePose& targetPose,
        uint32_t nowMs);

    // Build and play the dizzy sequence once or continuously
    void startDizzySequence(uint32_t nowMs, PlaybackMode playbackMode,
                            bool returnToBase);

    // Dispatch an expression from the shared browse order
    void showExpressionAt(uint8_t index, uint32_t nowMs);
};
