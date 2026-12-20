// SPDX-License-Identifier: MIT

#pragma once

#include "mimoMath.h"
#include <cmath>

// Positions are in the same 1000-unit dial as the authored poses. Integrate
// in short steps so a slow display frame cannot skip a collision.
class DizzyMotion {
  public:
    struct Body {
        float x, y, vx, vy;
        float squashX, squashY;
    };
    Body left{-190, 0, 0, 0, 0, 0};
    Body right{190, 0, 0, 0, 0, 0};

    void advance(float seconds, float ax, float ay) {
        while (seconds > 0) {
            const float dt = std::min(seconds, 0.006f);
            seconds -= dt;
            // Unequal response times keep the pair from moving in lockstep.
            move(left, -190, ax, ay, 1.0f, dt);
            move(right, 190, ax, ay, 0.84f, dt);
            separate();
        }
    }

    // Stretch along travel, flatten against the rim, then spring back.
    // The pupils trail the eye whites and stay inside their silhouette.
    template <typename Eye>
    static void pose(Eye &eye, const Body &body, float scale) {
        const float u = mimoMath::clampSigned(body.vx / 3800.0f);
        const float v = mimoMath::clampSigned(body.vy / 3800.0f);
        const float strain = 0.19f * (u * u - v * v) +
                             0.32f * (body.squashY - body.squashX);
        const float stretch = std::max(-0.31f, std::min(0.25f, strain));
        eye.x = body.x * scale;
        eye.y = body.y * scale;
        eye.width = 224 * (1 + stretch) * scale;
        eye.height = 246 * (1 - 0.8f * stretch) * scale;
        eye.angle = 19 * u * v;
        eye.bend = -12 * v * scale;
        eye.pupilX = -0.65f * u;
        eye.pupilY = -0.65f * v;
        eye.pupilScale = 0.87f - 0.25f * std::max(fabsf(u), fabsf(v));
    }

  private:
    static constexpr float kRadius = 345;
    static constexpr float kGap = 300;

    static void move(Body &b, float home, float ax, float ay, float response,
                     float dt) {
        const float spring = 135 * response;
        const float drive = 78000 * response;
        b.vx += ((home - b.x) * spring - 9 * b.vx + drive * ax) * dt;
        b.vy += (-b.y * spring - 9 * b.vy + drive * ay) * dt;
        b.x += b.vx * dt;
        b.y += b.vy * dt;
        b.squashX *= 1 - 14 * dt;
        b.squashY *= 1 - 14 * dt;

        const float r2 = b.x * b.x + b.y * b.y;
        if (r2 <= kRadius * kRadius)
            return;
        const float r = sqrtf(r2);
        const float nx = b.x / r, ny = b.y / r;
        b.x = nx * kRadius;
        b.y = ny * kRadius;
        // Reflect outward speed. A hard hit also skids along the rim,
        // sending the two eyes off at different angles on the next bounce.
        const float speed = std::max(0.0f, b.vx * nx + b.vy * ny);
        const float skid = 0.32f * std::max(0.0f, speed - 900);
        b.vx -= 1.66f * speed * nx + skid * ny;
        b.vy -= 1.66f * speed * ny - skid * nx;
        const float impact = std::min(1.0f, speed / 2450);
        b.squashX = std::max(b.squashX, impact * nx * nx);
        b.squashY = std::max(b.squashY, impact * ny * ny);
    }

    void separate() {
        // Keep eyes in left/right order and their display buffers disjoint.
        if (right.x - left.x >= kGap)
            return;
        const float middle = (left.x + right.x) * 0.5f;
        // Make room for both eyes near the poles before separating them.
        const auto room = [](Body &b) {
            const float yMax =
                sqrtf(kRadius * kRadius - kGap * kGap * 0.25f);
            if (fabsf(b.y) > yMax) {
                b.y = copysignf(yMax, b.y);
                if (b.y * b.vy > 0)
                    b.vy *= -0.55f;
            }
            return sqrtf(kRadius * kRadius - b.y * b.y) - kGap * 0.5f;
        };
        const float minCenter = -room(left);
        const float maxCenter = room(right);
        const float center = std::max(minCenter, std::min(maxCenter, middle));
        left.x = center - kGap * 0.5f;
        right.x = center + kGap * 0.5f;
        const float closing = std::max(0.0f, left.vx - right.vx);
        left.vx -= 0.78f * closing;
        right.vx += 0.78f * closing;
        const float impact = std::min(1.0f, closing / 3500);
        left.squashX = std::max(left.squashX, impact);
        right.squashX = std::max(right.squashX, impact);
    }
};
