#pragma once

#include "core/types.hpp"
#include "game/body_motion.hpp"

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
    BodyMotion motion;              // jumping, landing, strafing and cape cloth
    bool joints = false;            // knees and elbows
    int combo = 0;                  // how many swings in a row
    enum Grip : uint8_t { OTHER, BLADE, TOOL } grip = OTHER;  // how the held item is swung
    float use_ticks = 0.0f;         // drawing, eating
    float death = 0.0f;             // 0..1
    float height_y = 0.0f;          // world height, drives climbing
    bool drinking = false, sleeping = false;
    bool holding = false, blocking = false, aiming_bow = false, eating = false, riding = false, climbing = false;
};

/// One model part in vanilla's model space: pixels, Y down, -Z forward. Rotations are applied X, then Y, then Z.
struct ModelPart {
    float tx = 0.0f, ty = 0.0f, tz = 0.0f;
    float rx = 0.0f, ry = 0.0f, rz = 0.0f;
};

struct HumanoidPose {
    ModelPart head, body, right_arm, left_arm, right_leg, left_leg;
    // Forward bend of the lower half of each limb, radians. Knees are positive, elbows negative.
    float right_elbow = 0.0f, left_elbow = 0.0f, right_knee = 0.0f, left_knee = 0.0f;
    float tilt = 0.0f;                                     // whole body sideways around the feet
    float cape[BodyMotion::kCape]{}, cape_side = 0.0f;     // swing of each quarter away from straight down
};

struct Quat {
    float x = 0.0f, y = 0.0f, z = 0.0f, w = 1.0f;
};

inline Quat operator*(const Quat& a, const Quat& b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

/// Exact CPU copy of the shader's rotatePart().
inline Vec3 rotate_vec(const Quat& q, const Vec3& p) {
    const Vec3 u{q.x, q.y, q.z};
    const Vec3 t = cross(u, p) + p * q.w;
    return p + cross(u, t) * 2.0f;
}

/// Turn around the vertical axis by a yaw in Minecraft's direction.
inline Quat yaw_quat(float yaw) { return {0.0f, std::sin(-yaw * 0.5f), 0.0f, std::cos(yaw * 0.5f)}; }
inline Quat pitch_quat(float pitch) { return {std::sin(pitch * 0.5f), 0.0f, 0.0f, std::cos(pitch * 0.5f)}; }

/// The same part for the entity shader: pivot in blocks (+X left, +Y up from the feet, +Z forward) and its rotation.
struct PartXform {
    Vec3 pivot{};
    Quat rot{};
};

/// `fall` tips the whole body over sideways around the feet, like a dying entity.
inline PartXform to_entity_space(const ModelPart& p, float fall = 0.0f) {
    constexpr float kPx = 1.0f / 16.0f;
    // Model space is upside down. Half a turn around X puts it upright and flips the sign of the Y and Z angles.
    const Quat rx{std::sin(p.rx * 0.5f), 0.0f, 0.0f, std::cos(p.rx * 0.5f)};
    const Quat ry{0.0f, std::sin(-p.ry * 0.5f), 0.0f, std::cos(p.ry * 0.5f)};
    const Quat rz{0.0f, 0.0f, std::sin(-p.rz * 0.5f), std::cos(p.rz * 0.5f)};
    PartXform out{{p.tx * kPx, (24.0f - p.ty) * kPx, -p.tz * kPx}, rz * ry * rx};
    if (fall != 0.0f) {
        const Quat f{0.0f, 0.0f, std::sin(fall * 0.5f), std::cos(fall * 0.5f)};
        out.pivot = rotate_vec(f, out.pivot);
        out.rot = f * out.rot;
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
    for (int i = 0; i < BodyMotion::kCape; ++i) p.cape[i] = std::max(a.motion.cape[i], p.body.rx + 0.06f) + 0.42f * a.sneak;
    p.cape_side = a.motion.cape_side;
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

    // What follows is not from the pack: jumping, landing, strafing and bending joints
    const BodyMotion& m = a.motion;
    const float air = a.climbing || a.riding ? 0.0f : m.air, up = clampf(m.rise * 2.4f, -1.0f, 1.0f), falling = std::max(0.0f, -up);
    const float lead_side = std::sin(ls) / (std::fabs(std::sin(ls)) + 0.25f);  // which leg is in front, without a jump at the change
    if (air > 0.001f && !keep_vanilla_legs) {
        const float calm = 1.0f - 0.65f * air;
        p.right_leg.rx = p.right_leg.rx * calm + air * (-0.16f - 0.34f * lead_side * (0.6f + 0.4f * up));
        p.left_leg.rx = p.left_leg.rx * calm + air * (-0.16f + 0.34f * lead_side * (0.6f + 0.4f * up));
        const float spread = air * (0.16f + 0.55f * falling);
        p.right_arm.rz += spread;
        p.left_arm.rz -= spread;
        if (!a.holding && !a.blocking && !a.eating && !a.aiming_bow) p.right_arm.rx -= air * 0.30f * falling;
        if (!a.aiming_bow) p.left_arm.rx -= air * 0.30f * falling;
        p.body.rx += air * (0.10f * std::max(0.0f, up) - 0.05f * falling);
    }
    const float dip = m.land * m.land * 2.2f;
    for (ModelPart* part : {&p.head, &p.body, &p.right_arm, &p.left_arm}) part->ty += dip;
    p.right_arm.rz += 0.22f * m.land;
    p.left_arm.rz -= 0.22f * m.land;
    p.tilt = -m.lean * 0.055f * (1.0f - 0.5f * sneak);
    p.head.rz += p.tilt * 0.8f;

    if (a.joints) {
        // A leg folds while it swings forward and is straight when it pushes off
        const float fold = speed * (0.95f * walk_w + 1.45f * sprint + 0.75f * sneak);
        auto knee = [&](float sgn) {
            const float swing_fwd = std::max(0.0f, -sgn * std::cos(ls + 0.45f));
            const float jump = air * (0.55f + 0.45f * sgn * lead_side) * (0.75f + 0.25f * up);
            return keep_vanilla_legs || a.riding ? 0.0f : clampf(0.05f + fold * swing_fwd * (1.0f - air) + jump + 0.85f * m.land * m.land + 0.38f * sneak, 0.0f, 2.1f);
        };
        p.right_knee = knee(1.0f);
        p.left_knee = knee(-1.0f);
        // Thighs make room for what the knees take away, so the feet stay under the body
        p.right_leg.rx -= 0.42f * m.land * m.land + 0.19f * sneak;
        p.left_leg.rx -= 0.42f * m.land * m.land + 0.19f * sneak;

        const float run = speed * (0.28f * walk_w + 1.15f * sprint) * (1.0f - 0.6f * air);
        const float rest = 0.10f - 0.03f * sb + 0.20f * sneak + 0.25f * air;
        p.left_elbow = -(rest + run * (0.85f + 0.15f * std::sin(ls)));
        p.right_elbow = -(rest + run * (a.holding ? 0.35f : 0.85f - 0.15f * std::sin(ls)));
        if (a.blocking) p.right_elbow = -0.25f;
        if (a.eating) {
            p.right_elbow = -0.75f;
            p.right_arm.rx += 0.35f;
        }
        if (a.aiming_bow) {
            p.right_elbow = 0.0f;
            p.left_elbow = -0.35f;
        }
        if (a.swing > 0.0f) {
            const float open = std::sin(std::min(a.swing, 1.0f) * kPi);
            p.right_elbow = p.right_elbow * (1.0f - open) - 0.05f * open;
        }
    }
    for (int i = 0; i < BodyMotion::kCape; ++i) p.cape[i] = std::max(m.cape[i] + 0.35f * sneak - 0.05f * std::sin(2.0f * ls) * sprint * speed, p.body.rx + 0.06f);
    p.cape_side = m.cape_side;
    return p;
}

/// Full pose. A sneaking player is drawn lower: 0.2 blocks in 1.8, 1/8 block in the versions Fresh Moves is made for.
inline HumanoidPose humanoid_pose(const HumanoidAnim& a, bool fresh_moves) {
    HumanoidPose p = fresh_moves ? fresh_moves_pose(a) : vanilla_humanoid_pose(a);
    for (ModelPart* part : {&p.head, &p.body, &p.right_arm, &p.left_arm, &p.right_leg, &p.left_leg}) part->ty += (fresh_moves ? 2.0f : 3.2f) * a.sneak;
    return p;
}

}  // namespace ss
