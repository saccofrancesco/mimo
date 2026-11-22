#include <mimo.h>
#include <M5Unified.h>
#include <stdint.h>
#include <math.h>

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
}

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
    pose_.leftEye = EyePose{
        leftX + eyeWidth / 2.0f,
        topY + eyeHeight / 2.0f,
        static_cast<float>(eyeWidth),
        static_cast<float>(eyeHeight),
        static_cast<float>(radius),
    };
    pose_.rightEye = EyePose{
        rightX + eyeWidth / 2.0f,
        topY + eyeHeight / 2.0f,
        static_cast<float>(eyeWidth),
        static_cast<float>(eyeHeight),
        static_cast<float>(radius),
    };
    // Reuse the open-eye pose as the source for every blink frame
    basePose_ = pose_;
    blinkActive_ = false;
    blinkStartedAtMs_ = 0;
    lastFrameMs_ = millis();
    blinkFrameCount_ = 0;
    blinkRenderTimeTotalUs_ = 0;
    blinkRenderTimeMaxUs_ = 0;
    // Leave a short pause before the first blink after initialization
    nextBlinkAtMs_ = millis() + kBlinkFirstDelayMs;
    // Clear the background before drawing the initial pose
    M5.Display.fillScreen(TFT_BLACK);
    drawFace(pose_);
}

// Draw both eyes using the supplied face pose
void MimoFace::drawFace(const FacePose& pose) {
    drawEye(pose.leftEye);
    drawEye(pose.rightEye);
}

// Convert the center-based pose to the top-left rectangle used by M5Unified
void MimoFace::drawEye(const EyePose& eye) {
    const int x = static_cast<int>(eye.centerX - eye.width / 2.0f);
    const int y = static_cast<int>(eye.centerY - eye.height / 2.0f);
    const int width = static_cast<int>(eye.width);
    const int height = static_cast<int>(eye.height);
    const int radius = static_cast<int>(eye.radius);
    M5.Display.fillRoundRect(x, y, width, height, radius, TFT_WHITE);
}

void MimoFace::clearEye(const EyePose& eye) {
    const int x = static_cast<int>(eye.centerX - eye.width / 2.0f);
    const int y = static_cast<int>(eye.centerY - eye.height / 2.0f);
    const int width = static_cast<int>(eye.width);
    const int height = static_cast<int>(eye.height);
    M5.Display.fillRect(x, y, width, height, TFT_BLACK);
}

void MimoFace::update(uint32_t nowMs) {
    // Update both animations at a fixed cadence to limit display work
    if (nowMs - lastFrameMs_ < kBlinkFrameIntervalMs) {
        return;
    }
    lastFrameMs_ = nowMs;

    // Signed delta keeps the deadline check safe when millis() wraps
    if (!blinkActive_ && static_cast<int32_t>(nowMs - nextBlinkAtMs_) >= 0) {
        blinkActive_ = true;
        blinkStartedAtMs_ = nowMs;
        blinkFrameCount_ = 0;
        blinkRenderTimeTotalUs_ = 0;
        blinkRenderTimeMaxUs_ = 0;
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
                (elapsedMs - kBlinkCloseMs) /
                static_cast<float>(kBlinkOpenMs);
        } else {
            openness = 1.0f;
            blinkFinished = true;
        }
    }

    // Use uptime to calculate the point in the repeating breathing cycle
    const float phase =
        2.0f * kPi * (nowMs % kBreathingPeriodMs) /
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
    nextPose.leftEye.radius =
        leftRadiusLimit < basePose_.leftEye.radius
            ? leftRadiusLimit
            : basePose_.leftEye.radius;
    const float rightRadiusLimit = nextPose.rightEye.height / 2.0f;
    nextPose.rightEye.radius =
        rightRadiusLimit < basePose_.rightEye.radius
            ? rightRadiusLimit
            : basePose_.rightEye.radius;

    // Integer pixel heights determine whether the rendered eyes visibly change
    const bool eyeHeightChanged =
        static_cast<int>(pose_.leftEye.height) !=
            static_cast<int>(nextPose.leftEye.height) ||
        static_cast<int>(pose_.rightEye.height) !=
            static_cast<int>(nextPose.rightEye.height);
    if (eyeHeightChanged) {
        // Measure the display transaction for this changed animation frame
        const uint32_t renderStartedUs = micros();
        M5.Display.startWrite();
        clearEye(pose_.leftEye);
        clearEye(pose_.rightEye);
        pose_ = nextPose;
        drawEye(pose_.leftEye);
        drawEye(pose_.rightEye);
        M5.Display.endWrite();
        const uint32_t renderTimeUs = micros() - renderStartedUs;
        ++blinkFrameCount_;
        blinkRenderTimeTotalUs_ += renderTimeUs;
        if (renderTimeUs > blinkRenderTimeMaxUs_) {
            blinkRenderTimeMaxUs_ = renderTimeUs;
        }
    } else {
        pose_ = nextPose;
    }
    // Log frame rate and render timing when the blink completes
    if (blinkFinished) {
        const float blinkFps = blinkFrameCount_ * 1000.0f / elapsedMs;
        const float averageRenderMs =
            blinkFrameCount_ > 0
                ? blinkRenderTimeTotalUs_ / (blinkFrameCount_ * 1000.0f)
                : 0.0f;
        Serial.printf(
            "[Mimo perf] frames=%lu duration=%lums fps=%.1f "
            "render_avg=%.2fms render_max=%.2fms\n",
            static_cast<unsigned long>(blinkFrameCount_),
            static_cast<unsigned long>(elapsedMs),
            blinkFps,
            averageRenderMs,
            blinkRenderTimeMaxUs_ / 1000.0f);
        blinkActive_ = false;
        nextBlinkAtMs_ = nowMs + kBlinkRepeatDelayMs;
    }
}
