#pragma once

#include "core/types.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace ss {

/// Animation inputs of one humanoid, already interpolated to the current frame.
struct HumanoidAnim {
    int32_t entity_id = 0;
    float age = 0.0f;               // ticks
    float limb_swing = 0.0f;
    float limb_speed = 0.0f;        // 0..1
    float head_yaw = 0.0f;          // radians, relative to the body
    float head_pitch = 0.0f;        // radians
    float swing = 0.0f;             // attack swing 0..1
    float sneak = 0.0f, sprint = 0.0f;  // 0..1 blends of the two flags
    float hurt_time = 0.0f;         // 10..0 ticks
    bool holding = false, blocking = false, aiming_bow = false, eating = false, riding = false, climbing = false;
};

/// One model part in vanilla's model space: pixels, Y down, -Z forward. Rotations are applied X, then Y, then Z.
struct ModelPart {
    float tx = 0.0f, ty = 0.0f, tz = 0.0f;
    float rx = 0.0f, ry = 0.0f, rz = 0.0f;
};

struct HumanoidPose {
    ModelPart head, body, right_arm, left_arm, right_leg, left_leg;
    float cape_pitch = 0.0f;  // backward swing, radians
};

/// The same part for the entity shader: pivot in blocks (+X left, +Y up from the feet, +Z forward) and yaw/pitch/roll.
struct PartXform {
    Vec3 pivot{};
    float yaw = 0.0f, pitch = 0.0f, roll = 0.0f;
};

/// Exact CPU copy of the shader's rotatePart(): roll, pitch, yaw.
inline Vec3 rotate_part_vec(const Vec3& p, float yaw, float pitch, float roll) {
    const float cr = std::cos(roll), sr = std::sin(roll);
    const float rx = p.x * cr - p.y * sr, ry = p.x * sr + p.y * cr;
    const float cp = std::cos(pitch), sp = std::sin(pitch);
    const float qy = ry * cp - p.z * sp, qz = ry * sp + p.z * cp;
    const float cy = std::cos(yaw), sy = std::sin(yaw);
    return {rx * cy - qz * sy, qy, rx * sy + qz * cy};
}

/// `fall` tips the whole body over sideways around the feet, like a dying entity.
inline PartXform to_entity_space(const ModelPart& p, float fall = 0.0f) {
    constexpr float kPx = 1.0f / 16.0f;
    const float cx = std::cos(p.rx), sx = std::sin(p.rx);
    const float cy = std::cos(-p.ry), sy = std::sin(-p.ry);
    const float cz = std::cos(-p.rz), sz = std::sin(-p.rz);
    // M = Rz * Ry * Rx after turning model space upside down (half a turn around X flips the sign of Y and Z angles)
    float m00 = cz * cy, m01 = cz * sy * sx - sz * cx, m02 = cz * sy * cx + sz * sx;
    float m10 = sz * cy, m11 = sz * sy * sx + cz * cx, m12 = sz * sy * cx - cz * sx;
    const float m20 = -sy, m22 = cy * cx;
    float px = p.tx * kPx, py = (24.0f - p.ty) * kPx;
    if (fall != 0.0f) {
        const float cf = std::cos(fall), sf = std::sin(fall);
        auto turn = [&](float& a, float& b) {
            const float t = cf * a - sf * b;
            b = sf * a + cf * b;
            a = t;
        };
        turn(m00, m10);
        turn(m01, m11);
        turn(m02, m12);
        turn(px, py);
    }

    // The shader rolls, pitches, then yaws: M = Ry(-yaw) * Rx(pitch) * Rz(roll)
    PartXform out;
    out.pivot = {px, py, -p.tz * kPx};
    out.pitch = std::asin(std::clamp(-m12, -1.0f, 1.0f));
    if (std::fabs(m12) < 0.9999f) {
        out.roll = std::atan2(m10, m11);
        out.yaw = -std::atan2(m02, m22);
    } else {
        out.yaw = -std::atan2(-m20, m00);
    }
    return out;
}

/// ModelBiped / ModelPlayer.setRotationAngles from 1.8.9.
inline HumanoidPose vanilla_humanoid_pose(const HumanoidAnim& a) {
    constexpr float kPi = 3.14159265358979323846f;
    HumanoidPose p;
    const float speed = std::clamp(a.limb_speed, 0.0f, 1.0f);
    const float phase = a.limb_swing * 0.6662f;
    p.head.ry = a.head_yaw;
    p.head.rx = a.head_pitch;
    p.right_arm = {-5.0f, 2.0f, 0.0f, std::cos(phase + kPi) * speed, 0.0f, 0.0f};
    p.left_arm = {5.0f, 2.0f, 0.0f, std::cos(phase) * speed, 0.0f, 0.0f};
    p.right_leg = {-1.9f, 12.0f, 0.1f, std::cos(phase) * 1.4f * speed, 0.0f, 0.0f};
    p.left_leg = {1.9f, 12.0f, 0.1f, std::cos(phase + kPi) * 1.4f * speed, 0.0f, 0.0f};

    if (a.riding) {
        p.right_arm.rx -= kPi / 5.0f;
        p.left_arm.rx -= kPi / 5.0f;
        p.right_leg.rx = p.left_leg.rx = -kPi * 2.0f / 5.0f;
        p.right_leg.ry = kPi / 10.0f;
        p.left_leg.ry = -kPi / 10.0f;
    }
    if (a.blocking) {
        p.right_arm.rx = p.right_arm.rx * 0.5f - kPi * 0.3f;
        p.right_arm.ry = -kPi / 6.0f;
    } else if (a.holding) {
        p.right_arm.rx = p.right_arm.rx * 0.5f - kPi * 0.1f;
    }

    if (a.swing > 0.0f) {
        const float s = std::min(a.swing, 1.0f);
        p.body.ry = std::sin(std::sqrt(s) * kPi * 2.0f) * 0.2f;
        p.right_arm.tz = std::sin(p.body.ry) * 5.0f;
        p.right_arm.tx = -std::cos(p.body.ry) * 5.0f;
        p.left_arm.tz = -std::sin(p.body.ry) * 5.0f;
        p.left_arm.tx = std::cos(p.body.ry) * 5.0f;
        p.right_arm.ry += p.body.ry;
        p.left_arm.ry += p.body.ry;
        p.left_arm.rx += p.body.ry;
        float f = 1.0f - s;
        f = 1.0f - f * f * f * f;
        p.right_arm.rx -= std::sin(f * kPi) * 1.2f + std::sin(s * kPi) * -(p.head.rx - 0.7f) * 0.75f;
        p.right_arm.ry += p.body.ry * 2.0f;
        p.right_arm.rz += std::sin(s * kPi) * -0.4f;
    }

    p.body.rx = 0.5f * a.sneak;
    p.right_arm.rx += 0.4f * a.sneak;
    p.left_arm.rx += 0.4f * a.sneak;
    for (ModelPart* leg : {&p.right_leg, &p.left_leg}) {
        leg->tz += 3.9f * a.sneak;
        leg->ty -= 3.0f * a.sneak;
    }
    p.head.ty = 1.0f * a.sneak;

    if (a.aiming_bow) {
        p.right_arm.rz = p.left_arm.rz = 0.0f;
        p.right_arm.ry = -0.1f + p.head.ry;
        p.left_arm.ry = 0.5f + p.head.ry;
        p.right_arm.rx = p.left_arm.rx = -kPi * 0.5f + p.head.rx;
    } else if (a.eating) {
        p.right_arm.rx = -1.35f + std::fabs(std::cos(a.age * 0.785f)) * 0.22f;
        p.right_arm.ry = -0.45f;
    }
    const float idle_z = std::cos(a.age * 0.09f) * 0.05f + 0.05f, idle_x = std::sin(a.age * 0.067f) * 0.05f;
    p.right_arm.rz += idle_z;
    p.left_arm.rz -= idle_z;
    p.right_arm.rx += idle_x;
    p.left_arm.rx -= idle_x;
    p.cape_pitch = 0.10f + 0.9f * speed + 0.42f * a.sneak;
    return p;
}

/// Fresh Moves' player.jem and player_cape.jem (github.com/IthanMendoza/Fresh-Moves, CC0-1.0), formula by formula on top
/// of the vanilla pose. The pack's sneaking and sprinting switches are blended here, so changing between them is smooth.
inline HumanoidPose fresh_moves_pose(const HumanoidAnim& a) {
    constexpr float kPi = 3.14159265358979323846f;
    constexpr float kRad = kPi / 180.0f;
    auto clampf = [](float v, float lo, float hi) { return std::min(std::max(v, lo), hi); };
    HumanoidPose p = vanilla_humanoid_pose(a);
    const float sneak = a.sneak, sprint = a.sprint * (1.0f - a.sneak), walk_w = (1.0f - sprint) * (1.0f - sneak);

    const uint32_t h = (static_cast<uint32_t>(a.entity_id) * 2654435761u) >> 16u;
    const float rnd = static_cast<float>(h) / 65535.0f;
    const float speed = clampf(a.limb_speed, 0.0f, 1.0f) * (a.climbing ? 0.025f : 1.0f);
    const float r = 2.0f * kPi * rnd;
    const float b = a.age / (11.0f - rnd * 2.0f);
    const float breathe = r + b;
    const float ls = a.limb_swing * 0.6662f + kPi * 0.5f;
    const float walk = clampf(speed * 6.0f, 0.0f, 1.0f) * clampf(2.0f - speed * 3.0f, 0.0f, 1.0f);
    const float nov2 = clampf(-39.0f + std::cos(-kPi * 0.25f + r + b / 20.0f) * 40.0f, 0.0f, 1.0f) * clampf(1.0f - speed * 2.0f, 0.0f, 1.0f);
    const float sb = std::sin(breathe);
    const float hurt = (a.hurt_time > 0.0f) ? -std::sin(a.hurt_time * kPi / 5.0f) / 6.0f * a.hurt_time : 0.0f;

    p.head.tx = 0.0f;
    p.head.ty = 0.25f + 4.5f * sneak + sprint * speed + speed * walk
              - std::sin((speed > 0.5f ? -45.0f : 45.0f) * kRad + ls * 2.0f) * speed + sb / 6.0f
              + (std::cos(breathe + sb * 1.5f) * 0.5f + 0.5f) * nov2;
    p.head.tz = -4.0f * sneak - 2.0f * sprint * speed - sb / 6.0f
              - std::cos(ls * 2.0f) * 0.5f * clampf(speed * 3.0f, 0.0f, 1.0f) + (std::sin(a.limb_swing * 0.5f) + 2.0f) * hurt;
    p.head.rx = clampf(p.head.rx, -80.0f * kRad, 80.0f * kRad);

    p.body.tx = p.head.tx;
    p.body.ty = p.head.ty - 1.25f * sneak;
    p.body.tz = p.head.tz + 0.5f * sneak;
    p.body.rx = -2.0f * kRad + 40.0f * kRad * sneak + 20.0f * kRad * sprint * speed - 0.5f * kRad * sb
              + std::cos(ls * 2.0f) / 18.0f * speed - 2.5f * kRad * clampf(1.0f - speed * 2.0f, 0.0f, 1.0f)
              + std::cos(breathe + sb) / 12.0f * nov2 - (std::sin(a.limb_swing * 0.5f) * 0.5f + 20.0f * kRad) / 3.0f * hurt;
    p.body.ry += (1.0f * sprint + 6.5f * walk_w) * kRad * std::cos(ls + 30.0f * kRad) * speed;

    const float cby = std::cos(p.body.ry), sby = std::sin(p.body.ry);
    p.right_arm.tx = p.body.tx - 5.0f * cby;
    p.left_arm.tx = p.body.tx + 5.0f * cby;
    p.right_arm.ty = p.left_arm.ty = p.body.ty + 2.0f;
    p.right_arm.tz = p.body.tz + 5.0f * sby;
    p.left_arm.tz = p.body.tz - 5.0f * sby;
    p.right_arm.ry -= 10.0f * kRad * speed * sprint;
    p.left_arm.ry += 10.0f * kRad * speed * sprint;
    p.right_arm.rz += 5.0f * kRad * sneak + 7.5f * kRad * speed * sprint;
    p.left_arm.rz -= 5.0f * kRad * sneak + 7.5f * kRad * speed * sprint;

    const bool keep_vanilla_legs = a.climbing;
    const float still = (speed > 0.01f || a.sneak > 0.5f || a.riding) ? 0.0f : 1.0f;
    const float lift_phase = (speed >= 0.6f ? -30.0f * kRad : 0.0f) + ls;
    const float reach = clampf(speed * 2.0f, 0.0f, 1.0f);
    const float stride = (sprint * 55.0f + sneak * 75.0f + walk_w * 45.0f) * kRad;
    const float lead = (sprint * 15.0f + sneak * 2.5f) * kRad;
    for (int side = 0; side < 2; ++side) {
        const float sgn = side == 0 ? 1.0f : -1.0f;  // right, left
        ModelPart& leg = side == 0 ? p.right_leg : p.left_leg;
        leg.tx = sgn * (-1.9f + clampf(-0.1f + speed, -0.1f, 0.0f));
        leg.ty = 0.1f - 2.0f * sneak
               + clampf(12.0f + sgn * std::cos(lift_phase) * 2.0f * clampf(speed * 2.0f, 0.0f, 2.0f)
                        + clampf(-1.0f + speed * 1.5f, 0.0f, 1.0f), 0.0f, 12.2f)
               - (a.riding ? 1.0f : 0.0f)
               + clampf((-sgn * std::sin(ls) + p.body.ty) * clampf(-std::cos(speed * kPi), 0.0f, 1.0f), -4.0f, 0.0f);
        // One deliberate change: sneaking legs sit 3.5 px further back, under the hips the pack leaves hanging behind them
        const float rest = -0.1f + 12.0f * std::sin(-kRad) * sb + 3.5f * sneak
                         + sprint * clampf(-1.5f + speed * 6.0f, -1.5f, 0.0f)
                         + (1.0f - sprint) * clampf(-1.5f + speed * 2.0f, -1.5f, -0.5f);
        leg.tz = (a.riding ? -2.0f : rest)
               + clampf(3.0f + sgn * 6.0f * std::cos(ls) * reach, -6.0f, 1.0f) * (sprint * 1.2f + (1.0f - sprint) * 0.75f);
        if (keep_vanilla_legs) continue;
        if (a.riding) {
            leg.rx = -81.0f * kRad;
            leg.ry = sgn * 18.0f * kRad;
            leg.rz = sgn * 4.5f * kRad;
            continue;
        }
        leg.rx = leg.rx * still + 2.0f * kRad + kRad * sb + sneak * clampf(7.5f * kRad - 45.0f * kRad * speed, 0.0f, 7.5f * kRad)
               + (sgn * std::sin(ls) * stride + lead) * speed;
        leg.ry *= still;
        leg.rz = leg.rz * still + sgn * clampf(kRad - speed, 0.0f, kRad) + kRad;
    }
    p.cape_pitch = p.body.rx + 7.5f * kRad + 20.0f * kRad * speed + (15.0f - 2.5f * std::sin(2.0f * ls)) * kRad * sprint;
    return p;
}

/// Full pose. A sneaking player is drawn lower: 0.2 blocks in 1.8, 1/8 block in the versions Fresh Moves is made for.
inline HumanoidPose humanoid_pose(const HumanoidAnim& a, bool fresh_moves) {
    HumanoidPose p = fresh_moves ? fresh_moves_pose(a) : vanilla_humanoid_pose(a);
    for (ModelPart* part : {&p.head, &p.body, &p.right_arm, &p.left_arm, &p.right_leg, &p.left_leg}) part->ty += (fresh_moves ? 2.0f : 3.2f) * a.sneak;
    return p;
}

}  // namespace ss
