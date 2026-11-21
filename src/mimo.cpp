#include <mimo.h>
#include <M5Unified.h>
#include <stdint.h>

namespace {
    // Blink timing uses milliseconds; minimum eye height uses display pixels
    constexpr uint32_t kBlinkFirstDelayMs = 2200;
    constexpr uint32_t kBlinkCloseMs = 100;
    constexpr uint32_t kBlinkOpenMs = 120;
    constexpr uint32_t kBlinkFrameIntervalMs = 16;
    constexpr uint32_t kBlinkRepeatDelayMs = 4000;
    constexpr float kMinimumBlinkHeight = 3.0f;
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
    lastBlinkFrameMs_ = 0;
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
    if (!blinkActive_) {
        // Signed comparison keeps the deadline check safe across millis() wrap
        if (static_cast<int32_t>(nowMs - nextBlinkAtMs_) < 0) {
            return;
        }
        blinkActive_ = true;
        blinkStartedAtMs_ = nowMs;
        lastBlinkFrameMs_ = nowMs - kBlinkFrameIntervalMs;
        blinkFrameCount_ = 0;
        blinkRenderTimeTotalUs_ = 0;
        blinkRenderTimeMaxUs_ = 0;
    }
    // Limit drawing frequency to avoid rendering on every main-loop pass
    if (nowMs - lastBlinkFrameMs_ < kBlinkFrameIntervalMs) {
        return;
    }
    lastBlinkFrameMs_ = nowMs;
    const uint32_t elapsedMs = nowMs - blinkStartedAtMs_;
    const uint32_t totalBlinkMs = kBlinkCloseMs + kBlinkOpenMs;
    float openness = 1.0f;
    // Linearly close, then reopen the eyes over the configured blink durations
    if (elapsedMs < kBlinkCloseMs) {
        openness = 1.0f - elapsedMs / static_cast<float>(kBlinkCloseMs);
    } else if (elapsedMs < totalBlinkMs) {
        openness =
            (elapsedMs - kBlinkCloseMs) /
            static_cast<float>(kBlinkOpenMs);
    } else {
        openness = 1.0f;
    }
    // Start from the open pose and cap each radius at half its eye height
    FacePose nextPose = basePose_;
    nextPose.leftEye.height =
        kMinimumBlinkHeight +
        (basePose_.leftEye.height - kMinimumBlinkHeight) * openness;
    nextPose.rightEye.height =
        kMinimumBlinkHeight +
        (basePose_.rightEye.height - kMinimumBlinkHeight) * openness;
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

    // Redraw only when the integer pixel height changes
    const bool eyeHeightChanged =
        static_cast<int>(pose_.leftEye.height) !=
            static_cast<int>(nextPose.leftEye.height) ||
        static_cast<int>(pose_.rightEye.height) !=
            static_cast<int>(nextPose.rightEye.height);
    if (eyeHeightChanged) {
        // Group clearing and drawing in one display write transaction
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
    if (elapsedMs >= totalBlinkMs) {
        // Report rendered frame rate and display-write timing for this blink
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
        // Schedule the next blink relative to the completion of this one
        nextBlinkAtMs_ = nowMs + kBlinkRepeatDelayMs;
    }
}
