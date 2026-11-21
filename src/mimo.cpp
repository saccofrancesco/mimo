#include <mimo.h>
#include <M5Unified.h>
#include <stdint.h>

namespace {
    constexpr uint32_t kBlinkFirstDelayMs = 2200;
    constexpr uint32_t kBlinkCloseMs = 100;
    constexpr uint32_t kBlinkOpenMs = 120;
    constexpr uint32_t kBlinkFrameIntervalMs = 16;
    constexpr uint32_t kBlinkRepeatDelayMs = 4000;
    constexpr float kMinimumBlinkHeight = 3.0f;
}

void MimoFace::begin() {
    // Read the active display dimensions so the face scales to the connected device
    const int screenWidth = M5.Display.width();
    const int screenHeight = M5.Display.height();
    const int centerX = screenWidth / 2;
    const int centerY = screenHeight / 2;

    // Define the eye size and spacing as proportions of the screen dimensions
    const int eyeWidth = static_cast<int>(screenWidth * 0.155f);
    const int eyeHeight = static_cast<int>(screenHeight * 0.36f);
    const int eyeOffset = static_cast<int>(screenWidth * 0.225f);
    const int radius = eyeWidth / 2;

    // Compute symmetric rectangle positions; the pose stores each eye by its center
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
    basePose_ = pose_;
    blinkActive_ = false;
    blinkStartedAtMs_ = 0;
    lastBlinkFrameMs_ = 0;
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

// Convert the center-based eye pose to the top-left rectangle expected by M5Unified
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
        if (static_cast<int32_t>(nowMs - nextBlinkAtMs_) < 0) {
            return;
        }
        blinkActive_ = true;
        blinkStartedAtMs_ = nowMs;
        lastBlinkFrameMs_ = nowMs - kBlinkFrameIntervalMs;
    }
    if (nowMs - lastBlinkFrameMs_ < kBlinkFrameIntervalMs) {
        return;
    }
    lastBlinkFrameMs_ = nowMs;
    const uint32_t elapsedMs = nowMs - blinkStartedAtMs_;
    const uint32_t totalBlinkMs = kBlinkCloseMs + kBlinkOpenMs;
    float openness = 1.0f;
    if (elapsedMs < kBlinkCloseMs) {
        openness = 1.0f - elapsedMs / static_cast<float>(kBlinkCloseMs);
    } else if (elapsedMs < totalBlinkMs) {
        openness = (elapsedMs - kBlinkCloseMs) / static_cast<float>(kBlinkOpenMs);
    } else {
        openness = 1.0f;
    }
    FacePose nextPose = basePose_;
    nextPose.leftEye.height = kMinimumBlinkHeight + (basePose_.leftEye.height - kMinimumBlinkHeight) * openness;
    nextPose.rightEye.height = kMinimumBlinkHeight + (basePose_.rightEye.height - kMinimumBlinkHeight) * openness;
    const float leftRadiusLimit = nextPose.leftEye.height / 2.0f;
    nextPose.leftEye.radius = leftRadiusLimit < basePose_.leftEye.radius ? leftRadiusLimit : basePose_.leftEye.radius;
    const float rightRadiusLimit = nextPose.rightEye.height / 2.0f;
    nextPose.rightEye.radius = rightRadiusLimit < basePose_.rightEye.radius ? rightRadiusLimit : basePose_.rightEye.radius;
    const bool eyeHeightChanged = static_cast<int>(pose_.leftEye.height) != static_cast<int>(nextPose.leftEye.height) || static_cast<int>(pose_.rightEye.height) != static_cast<int>(nextPose.rightEye.height);
    if (eyeHeightChanged) {
        M5.Display.startWrite();
        clearEye(pose_.leftEye);
        clearEye(pose_.rightEye);
        pose_ = nextPose;
        drawEye(pose_.leftEye);
        drawEye(pose_.rightEye);
        M5.Display.endWrite();
    } else {
        pose_ = nextPose;
    }
    if (elapsedMs >= totalBlinkMs) {
        blinkActive_ = false;
        nextBlinkAtMs_ = nowMs + kBlinkRepeatDelayMs;
    }
}
