#pragma once

#include <algorithm>
#include <cmath>

namespace ss {

/// The part of an animation that has momentum: cape cloth, jumping, landing, leaning into a strafe.
/// Time is in ticks, so other players advance by whole ticks and our own model by frames.
struct BodyMotion {
    static constexpr int kCape = 4;
    float cape[kCape] = {0.1f, 0.1f, 0.1f, 0.1f};  // backward swing of each quarter, radians, top first
    float cape_v[kCape]{};
    float cape_side = 0.0f, cape_side_v = 0.0f;    // radians, positive = toward the left hand
    float air = 0.0f;    // 0 standing .. 1 in the air
    float rise = 0.0f;   // smoothed vertical speed, blocks per tick
    float land = 0.0f;   // 1 right after a hard landing, then fading
    float lean = 0.0f;   // -1..1, strafing to the right .. left
    float swim = 0.0f, climb = 0.0f;  // 0..1, in the water and on a ladder
    bool in_water = false, on_ladder = false;
    float fell = 0.0f;
    bool ready = false;

    /// Speeds in blocks per tick relative to the body: forward, toward the left hand, up. `turn` in degrees per tick.
    void step(float dt, float forward, float left, float up, float turn, bool ground) {
        dt = std::clamp(dt, 0.0f, 4.0f);
        auto ease = [&](float rate) { return 1.0f - std::exp(-rate * dt); };
        if (!ground) {
            fell = std::max(fell, -up);
        } else {
            if (fell > 0.2f) land = std::max(land, std::min(1.0f, fell * 1.3f));
            fell = 0.0f;
        }
        land *= std::exp(-0.26f * dt);
        swim += ((in_water ? 1.0f : 0.0f) - swim) * ease(0.25f);
        climb += ((on_ladder && !ground ? 1.0f : 0.0f) - climb) * ease(0.35f);
        air += ((ground ? 0.0f : 1.0f) - air) * ease(ground ? 0.9f : 0.45f);
        rise += (up - rise) * ease(0.7f);
        lean += (std::clamp(left / 0.25f, -1.0f, 1.0f) - lean) * ease(0.28f);

        // LayerCape works out the same three numbers from a point that trails behind the player
        const float drag = std::clamp(forward, 0.0f, 0.6f) * 2.7f, lift = std::clamp(-up * 0.9f, -0.12f, 1.1f);
        const float want = std::clamp(0.10f + drag + lift, 0.05f, 2.1f);
        const float want_side = std::clamp(-left * 1.6f - turn * 0.011f, -0.55f, 0.55f);
        if (!ready) {
            for (float& c : cape) c = want;
            ready = true;
        }
        for (float left_over = dt; left_over > 0.0f;) {
            const float h = std::min(left_over, 0.5f);
            left_over -= h;
            for (int i = 0; i < kCape; ++i) {
                // Each part hangs on the one above it, which makes a swing run down the cloth
                const float target = i == 0 ? want : want * 0.45f + cape[i - 1] * 0.55f;
                const float stiff = 0.34f - 0.05f * static_cast<float>(i);
                cape_v[i] += ((target - cape[i]) * stiff - cape_v[i] * 0.36f) * h;
                cape[i] = std::clamp(cape[i] + cape_v[i] * h, 0.0f, 2.5f);
            }
            cape_side_v += ((want_side - cape_side) * 0.20f - cape_side_v * 0.34f) * h;
            cape_side += cape_side_v * h;
        }
    }

    static BodyMotion mix(const BodyMotion& a, const BodyMotion& b, float t) {
        BodyMotion o = b;
        auto m = [t](float x, float y) { return x + (y - x) * t; };
        for (int i = 0; i < kCape; ++i) o.cape[i] = m(a.cape[i], b.cape[i]);
        o.cape_side = m(a.cape_side, b.cape_side);
        o.air = m(a.air, b.air);
        o.rise = m(a.rise, b.rise);
        o.land = m(a.land, b.land);
        o.swim = m(a.swim, b.swim);
        o.climb = m(a.climb, b.climb);
        o.lean = m(a.lean, b.lean);
        return o;
    }
};

}  // namespace ss
