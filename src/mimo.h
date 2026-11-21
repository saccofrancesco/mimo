#pragma once
#include <stdint.h>

// Geometry for one rounded eye, measured in display pixels from its center
struct EyePose {
    float centerX;  // Horizontal center of the eye
    float centerY;  // Vertical center of the eye
    float width;    // Eye width
    float height;   // Eye height
    float radius;   // Rounded-corner radius
};

// Pair of eye poses that together describe the face
struct FacePose {
    EyePose leftEye;
    EyePose rightEye;
};

// Builds and renders Mimo's face on the active M5Unified display
class MimoFace {
    public:
        // Calculate the initial screen-scaled pose and draw it
        void begin();

        // Receive milliseconds since startup for time-based face behavior
        void update(uint32_t nowMs);

    private:
        FacePose basePose_;
        FacePose pose_;  // Current geometry used when the face is drawn
        uint32_t nextBlinkAtMs_;
        uint32_t blinkStartedAtMs_;
        uint32_t lastBlinkFrameMs_;
        bool blinkActive_;

        // Render both eyes from the supplied pose
        void drawFace(const FacePose& pose);

        // Render one eye from its center-based geometry
        void drawEye(const EyePose& eye);
        void clearEye(const EyePose& eye);
};
