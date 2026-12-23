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

    // Keep rapid reversals in arrival order instead of cancelling forces.
    void push(float x, float y) {
        const float length = hypotf(x, y);
        if (length < 0.01f) return;
        const float gain = std::min(1.35f, length) / length;
        const Swing swing{x * gain, y * gain};
        if (count_ == kCapacity) {
            // Bound latency under sustained shaking; retain the newest turn.
            swings_[(head_ + count_ - 1) % kCapacity] = swing;
        } else {
            swings_[(head_ + count_++) % kCapacity] = swing;
        }
        quiet_ = 0;
    }

    bool settled() const {
        return !count_ && quiet_ > 1.2f &&
               hypotf(left.vx, left.vy) < 20 &&
               hypotf(left.x + 190, left.y) < 3 &&
               hypotf(right.vx, right.vy) < 20 &&
               hypotf(right.x - 190, right.y) < 3;
    }

    void advance(float seconds, float ax = 0, float ay = 0) {
        // Manual demos use the same swing queue as sensor events.
        const float length = hypotf(ax, ay);
        if (length > 0.3f &&
            (lastX_ * ax + lastY_ * ay <= 0 || !driven_)) {
            push(ax, ay);
            lastX_ = ax; lastY_ = ay; driven_ = true;
        }
        if (length < 0.1f) driven_ = false;
        while (seconds > 0) {
            const float dt = std::min(seconds, 0.006f);
            seconds -= dt;
            if (count_ && (age_ >= 0.18f || (hit_ && age_ >= 0.09f))) {
                const Swing swing = swings_[head_];
                head_ = (head_ + 1) % kCapacity;
                --count_;
                // Pending swings retain their order but inherit the decay
                // since actual input stopped, rather than restarting it.
                const float energy = expf(-5.0f * std::max(0.0f, quiet_ - 0.15f));
                left.vx = left.vx * 0.15f + swing.x * 3000 * energy;
                left.vy = left.vy * 0.15f + swing.y * 3000 * energy;
                right.vx = right.vx * 0.15f + swing.x * 2700 * energy;
                right.vy = right.vy * 0.15f + swing.y * 2700 * energy;
                age_ = 0; hit_ = false;
            }
            age_ += dt;
            quiet_ += dt;
            // Ramp into a critically damped return after input stops.
            // The input clock is not restarted by queued playback.
            const float settle = std::max(0.0f, std::min(1.0f,
                (quiet_ - 0.15f) / 0.35f));
            const bool leftHit = move(left, -190, settle, dt);
            const bool rightHit = move(right, 190, settle, dt);
            hit_ = hit_ || leftHit || rightHit;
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

    struct Swing { float x, y; };
    static constexpr unsigned kCapacity = 16;
    Swing swings_[kCapacity]{};
    unsigned head_ = 0, count_ = 0;
    float age_ = 1, quiet_ = 0, lastX_ = 0, lastY_ = 0;
    bool hit_ = false, driven_ = false;

    static bool move(Body &b, float home, float settle, float dt) {
        // Critical damping removes the slow oscillation around home.
        const float spring = 225 * settle;
        const float damping = 0.16f + 30.0f * settle;
        b.vx += ((home - b.x) * spring - damping * b.vx) * dt;
        b.vy += (-b.y * spring - damping * b.vy) * dt;
        b.x += b.vx * dt;
        b.y += b.vy * dt;
        b.squashX *= 1 - 14 * dt;
        b.squashY *= 1 - 14 * dt;

        const float r2 = b.x * b.x + b.y * b.y;
        if (r2 <= kRadius * kRadius)
            return false;
        const float r = sqrtf(r2);
        const float nx = b.x / r, ny = b.y / r;
        b.x = nx * kRadius;
        b.y = ny * kRadius;
        // Reflect outward speed. A hard hit also skids along the rim,
        // sending the two eyes off at different angles on the next bounce.
        const float speed = std::max(0.0f, b.vx * nx + b.vy * ny);
        const float skid = 0.32f * std::max(0.0f, speed - 900);
        b.vx -= 1.94f * speed * nx + skid * ny;
        b.vy -= 1.94f * speed * ny - skid * nx;
        const float impact = std::min(1.0f, speed / 2450);
        b.squashX = std::max(b.squashX, impact * nx * nx);
        b.squashY = std::max(b.squashY, impact * ny * ny);
        return true;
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
                    b.vy *= -0.85f;
            }
            return sqrtf(kRadius * kRadius - b.y * b.y) - kGap * 0.5f;
        };
        const float minCenter = -room(left);
        const float maxCenter = room(right);
        const float center = std::max(minCenter, std::min(maxCenter, middle));
        left.x = center - kGap * 0.5f;
        right.x = center + kGap * 0.5f;
        const float closing = std::max(0.0f, left.vx - right.vx);
        left.vx -= 0.93f * closing;
        right.vx += 0.93f * closing;
        const float impact = std::min(1.0f, closing / 3500);
        left.squashX = std::max(left.squashX, impact);
        right.squashX = std::max(right.squashX, impact);
    }
};
