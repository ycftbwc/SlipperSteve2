#pragma once

#include "render/fresh_moves.hpp"

#include <algorithm>
#include <cmath>

namespace ss {

/// Lively full-body animation in the spirit of Mo' Bends. Everything is built up from the hips: the legs reach for points on
/// the ground, so feet stay planted, knees find their own bend, and the torso, arms and head ride on top.
/// Angles as in the model: negative rx lifts a limb forward, positive rz takes the right arm away from the body.
class MobendsPose {
public:
    static HumanoidPose make(const HumanoidAnim& a) {
        MobendsPose m(a);
        m.build();
        return m.p_;
    }

private:
    explicit MobendsPose(const HumanoidAnim& a) : a_(a) {}

    static constexpr float kPi = 3.14159265358979323846f;
    static float mix(float a, float b, float t) { return a + (b - a) * t; }
    static float smooth(float e0, float e1, float v) {
        const float t = std::clamp((v - e0) / (e1 - e0), 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    }

    struct Arm {
        float rx = 0.0f, ry = 0.0f, rz = 0.0f, elbow = 0.0f;
        void to(const Arm& b, float t) {
            rx = mix(rx, b.rx, t);
            ry = mix(ry, b.ry, t);
            rz = mix(rz, b.rz, t);
            elbow = mix(elbow, b.elbow, t);
        }
    };
    struct Foot {
        float x = 0.0f, z = 0.0f, lift = 0.0f;  // pixels: to the side, backward, above the ground
    };

    /// Where a foot is in its step. `phase` 0..1, on the ground for the first `stance` of it.
    static Foot stride(float phase, float stance, float reach, float lift) {
        phase -= std::floor(phase);
        Foot f;
        if (phase < stance) {
            f.z = mix(-reach, reach, phase / stance);
        } else {
            const float s = (phase - stance) / (1.0f - stance), e = s * s * (3.0f - 2.0f * s);
            f.z = mix(reach, -reach, e);
            f.lift = lift * std::sin(kPi * std::pow(s, 0.8f));
        }
        return f;
    }

    void build() {
        const BodyMotion& m = a_.motion;
        const float rnd = static_cast<float>((static_cast<uint32_t>(a_.entity_id) * 2654435761u) >> 16u) / 65535.0f;
        const float breath = std::sin(a_.age * 0.095f + rnd * 6.28f), sway = std::sin(a_.age * 0.031f + rnd * 9.0f);
        const float ride = a_.riding ? 1.0f : 0.0f, climb = m.climb * (1.0f - ride), swim = m.swim * (1.0f - ride) * (1.0f - climb);
        const float air = m.air * (1.0f - ride) * (1.0f - climb) * (1.0f - swim), ground = 1.0f - std::max({air, climb, swim, ride});
        const float speed = std::clamp(a_.limb_speed, 0.0f, 1.0f), moving = smooth(0.02f, 0.35f, speed);
        const float sneak = a_.sneak, run = a_.sprint * (1.0f - sneak), walk = 1.0f - run;
        const float cycle = a_.limb_swing * 0.6662f / (2.0f * kPi), c = std::cos(cycle * 2.0f * kPi);

        // ---- On the ground: standing, walking, running, sneaking
        const float stance = mix(0.56f, 0.40f, run);
        Foot fr = stride(cycle + stance, stance, mix(6.0f, 8.4f, run) * speed * (1.0f - 0.25f * sneak), mix(2.4f, 6.5f, run) * moving);
        Foot fl = stride(cycle + stance + 0.5f, stance, mix(6.0f, 8.4f, run) * speed * (1.0f - 0.25f * sneak), mix(2.4f, 6.5f, run) * moving);
        const float still = 1.0f - moving;
        fr.z += still * (0.9f + 1.4f * sneak);
        fl.z -= still * (0.9f + 1.4f * sneak);
        fr.x = fl.x = 0.35f * still;
        float hip_y = 12.15f + 0.35f * moving + 0.9f * run * speed + 3.1f * sneak - std::fabs(std::sin(cycle * 2.0f * kPi)) * mix(0.55f, 1.5f, run) * speed + 0.12f * (breath + 1.0f) * still;
        float hip_z = 0.0f;
        float trx = 0.02f + 0.07f * walk * speed + 0.34f * run * speed + 0.52f * sneak + 0.018f * breath * still;
        float try_ = -c * mix(0.13f, 0.20f, run) * speed;
        float trz = 0.02f * sway * still + 0.03f * std::sin(cycle * 2.0f * kPi) * speed;
        float head_rx = a_.head_pitch, head_ry = a_.head_yaw;

        Arm r, l;
        const float swing_arm = mix(0.62f, 0.95f, run) * speed;
        r.rx = -c * swing_arm + 0.03f * breath;
        l.rx = c * swing_arm - 0.03f * breath;
        r.rz = l.rz = 0.07f + 0.03f * breath + 0.05f * run * speed + 0.07f * sneak;
        r.elbow = -(0.14f + 0.25f * speed + 1.20f * run * speed + 0.25f * sneak - 0.22f * c * speed);
        l.elbow = -(0.14f + 0.25f * speed + 1.20f * run * speed + 0.25f * sneak + 0.22f * c * speed);
        r.rx -= 0.35f * sneak;
        l.rx -= 0.35f * sneak;
        if (a_.holding) {
            // The hand with something in it swings less and keeps it ready
            r.rx = r.rx * 0.45f - 0.24f;
            r.elbow = mix(r.elbow, -0.42f, 0.7f);
            r.rz += 0.05f;
        }
        Leg lr = leg(fr, hip_y, hip_z), ll = leg(fl, hip_y, hip_z);

        // ---- In the air
        if (air > 0.001f) {
            const float up = std::clamp(m.rise * 2.6f, -1.0f, 1.0f), fall = std::max(0.0f, -up), far = smooth(0.62f, 1.1f, -m.rise);
            const float lead = std::sin(cycle * 2.0f * kPi) >= 0.0f ? 1.0f : -1.0f;
            const float flail = a_.age * 0.85f + rnd * 6.0f;
            auto jump_leg = [&](float side) {
                const bool front = side * lead > 0.0f;
                Leg j;
                j.rx = front ? mix(-0.95f, -0.42f, fall) : mix(0.30f, 0.16f, fall);
                j.knee = front ? mix(1.45f, 0.62f, fall) : mix(0.85f, 0.45f, fall);
                j.rx += far * 0.45f * std::sin(flail + (side > 0.0f ? 0.0f : kPi));
                j.knee += far * 0.4f;
                j.rz = 0.05f + 0.10f * fall;
                return j;
            };
            lr.to(jump_leg(1.0f), air);
            ll.to(jump_leg(-1.0f), air);
            Arm jr{mix(-0.55f, -0.35f, fall), 0.0f, mix(0.35f, 1.15f, fall) + far * 0.7f, mix(-0.9f, -0.45f, fall)}, jl = jr;
            jr.rx += far * 0.9f * std::sin(flail);
            jl.rx += far * 0.9f * std::sin(flail + 2.4f);
            if (up > 0.0f) {
                // Swung up with the jump, one arm higher than the other
                jr.rx -= 0.45f * up * lead;
                jl.rx += 0.45f * up * lead;
            }
            r.to(jr, air * (a_.holding ? 0.65f : 1.0f));
            l.to(jl, air);
            trx = mix(trx, 0.16f * std::max(0.0f, up) + 0.10f * fall + 0.20f * run * speed, air);
            hip_y = mix(hip_y, 12.0f, air);
        }
        // ---- Landing: down into the knees and up again
        if (const float land = m.land * m.land * ground; land > 0.001f) {
            hip_y += 3.6f * land;
            lr = leg(fr, hip_y, hip_z);
            ll = leg(fl, hip_y, hip_z);
            trx += 0.30f * land;
            r.rz += 0.45f * land;
            l.rz += 0.45f * land;
            r.rx -= 0.25f * land;
            l.rx -= 0.25f * land;
        }
        // ---- On a ladder: hand over hand, driven by the height itself
        if (climb > 0.001f) {
            const float h = a_.height_y * 2.9f, s = std::sin(h);
            lr.to(leg({0.6f, -2.6f, 2.2f + 2.2f * s}, 12.0f, 0.0f), climb);
            ll.to(leg({0.6f, -2.6f, 2.2f - 2.2f * s}, 12.0f, 0.0f), climb);
            r.to({-2.05f - 0.55f * s, -0.10f, 0.05f, -0.75f + 0.45f * s}, climb);
            l.to({-2.05f + 0.55f * s, -0.10f, 0.05f, -0.75f - 0.45f * s}, climb);
            trx = mix(trx, 0.05f, climb);
            try_ = mix(try_, 0.10f * s, climb);
            hip_y = mix(hip_y, 12.0f, climb);
        }
        // ---- In the water: strokes while moving, treading while not
        float lie = 0.0f;
        if (swim > 0.001f) {
            const float t = a_.age * (0.16f + 0.16f * speed) + rnd * 6.0f, go = smooth(0.10f, 0.45f, speed);
            const float kick = std::sin(t * 2.6f);
            auto stroke = [&](float ph) {
                // Forward over the water, back under it
                const float cs = std::cos(ph), sn = std::sin(ph);
                return Arm{-1.55f - 1.35f * cs, 0.0f, 0.18f + 0.45f * std::max(0.0f, sn), -0.15f - 0.95f * std::max(0.0f, sn)};
            };
            Arm tr{-0.35f + 0.2f * std::sin(t * 1.3f), 0.0f, 0.85f + 0.32f * std::sin(t * 1.3f), -0.45f}, tl = tr;
            tr.to(stroke(t * 1.5f), go);
            tl.to(stroke(t * 1.5f + kPi), go);
            r.to(tr, swim);
            l.to(tl, swim);
            Leg kr{mix(-0.55f + 0.35f * kick, 0.32f * kick, go), 0.05f, mix(0.95f + 0.4f * kick, 0.25f + 0.2f * kick, go)};
            Leg kl{mix(-0.55f - 0.35f * kick, -0.32f * kick, go), 0.05f, mix(0.95f - 0.4f * kick, 0.25f - 0.2f * kick, go)};
            lr.to(kr, swim);
            ll.to(kl, swim);
            trx = mix(trx, 0.08f, swim);
            hip_y = mix(hip_y, 12.0f + 0.8f * std::sin(t), swim);
            lie = 0.75f * go * swim;
        }
        // ---- Sitting on or in something
        if (a_.riding) {
            lr = {-1.38f, 0.30f, 1.15f};
            ll = {-1.38f, 0.30f, 1.15f};
            r = {-0.62f + 0.04f * breath, -0.18f, 0.06f, -0.62f};
            l = {-0.62f - 0.04f * breath, -0.18f, 0.06f, -0.62f};
            trx = 0.06f + 0.10f * speed;
            hip_y = 13.0f;
        }

        // ---- What the hands do
        const float aim = a_.head_pitch;
        if (a_.blocking) {
            r = {-0.94f + 0.03f * breath, -0.52f, 0.0f, -0.25f};
            l.to({-0.55f, -0.55f, 0.05f, -1.15f}, 0.85f);
            trx += 0.06f;
            try_ += 0.18f;
        } else if (a_.aiming_bow) {
            const float draw = std::clamp(a_.use_ticks / 20.0f, 0.0f, 1.0f), tremble = draw >= 1.0f ? std::sin(a_.age * 2.1f) * 0.012f : 0.0f;
            r = {-kPi * 0.5f + aim + tremble, -0.10f + a_.head_yaw, 0.0f, -0.05f};
            l = {-kPi * 0.5f + aim + tremble, -(0.55f + 0.20f * draw) - a_.head_yaw, 0.0f, -0.30f - 1.05f * draw};
            if (ground > 0.5f && still > 0.4f) {
                lr.to(leg({0.8f, 3.0f, 0.0f}, hip_y + 0.5f, 0.0f), still);
                ll.to(leg({0.8f, -3.2f, 0.0f}, hip_y + 0.5f, 0.0f), still);
                hip_y += 0.5f * still;
            }
        } else if (a_.eating) {
            const float chew = std::fabs(std::cos(a_.age * 0.785f)), in = std::clamp(a_.use_ticks / 4.0f, 0.0f, 1.0f);
            r.to({-1.02f - 0.14f * chew, -0.55f, 0.0f, -1.10f - 0.10f * chew}, in);
            head_rx += (a_.drinking ? -0.38f : 0.10f * chew) * in;
        }

        // ---- Attacks
        if (a_.swing > 0.0f && !a_.aiming_bow) {
            const float s = std::min(a_.swing, 1.0f), q = smooth(0.06f, 0.58f, s), w = smooth(0.0f, 0.14f, s) * (1.0f - smooth(0.62f, 1.0f, s));
            const float look = std::clamp(aim, -1.0f, 1.0f) * 0.55f;
            if (!a_.holding) {
                // Fists take turns
                const bool left = (a_.combo & 1) != 0;
                const float hit = std::sin(kPi * std::min(1.0f, s * 1.15f));
                Arm punch{-1.45f + look, -0.22f, 0.0f, mix(-1.9f, -0.06f, hit)}, guard{-0.95f, -0.45f, 0.05f, -1.75f};
                (left ? l : r).to(punch, w);
                (left ? r : l).to(guard, w * 0.8f);
                try_ += (left ? 0.42f : -0.42f) * hit;
                trx += 0.10f * hit;
            } else if (a_.grip == HumanoidAnim::BLADE && !a_.blocking) {
                const int move = a_.combo % 3;
                Arm from, to;
                float twist0 = 0.0f, twist1 = 0.0f, bow = 0.0f;
                if (move == 0) {         // from the right shoulder down across the body
                    from = {-2.65f, 0.30f, 0.55f, -0.95f};
                    to = {-0.55f, -0.95f, 0.10f, -0.08f};
                    twist0 = 0.40f;
                    twist1 = -0.50f;
                    bow = 0.20f;
                } else if (move == 1) {  // back up from the left
                    from = {-0.75f, -1.15f, 0.0f, -0.75f};
                    to = {-1.75f, 0.70f, 0.35f, -0.05f};
                    twist0 = -0.50f;
                    twist1 = 0.45f;
                } else {                 // straight down with the whole body
                    from = {-3.00f, 0.0f, 0.15f, -1.15f};
                    to = {-0.45f, -0.25f, 0.0f, -0.03f};
                    twist0 = 0.12f;
                    twist1 = -0.15f;
                    bow = 0.42f;
                }
                Arm now = from;
                now.to(to, q);
                now.rx += look;
                r.to(now, w);
                l.to({0.45f, 0.0f, 0.35f, -0.70f}, w * 0.7f);
                try_ += mix(twist0, twist1, q) * w;
                trx += bow * q * w;
                if (ground > 0.5f && still > 0.3f) {
                    // A step into the blow
                    const float step = w * still;
                    lr.to(leg({0.5f, 2.8f, 0.0f}, hip_y + 0.7f, 0.0f), step);
                    ll.to(leg({0.5f, -3.4f, 0.0f}, hip_y + 0.7f, 0.0f), step);
                    hip_y += 0.7f * step;
                }
            } else {
                // Tools chop, blocks and everything else get pushed forward
                const bool tool = a_.grip == HumanoidAnim::TOOL;
                Arm from = tool ? Arm{-2.45f, 0.10f, 0.15f, -0.95f} : Arm{-0.70f, 0.0f, 0.05f, -0.95f}, to = tool ? Arm{-0.60f, -0.25f, 0.0f, -0.10f} : Arm{-1.30f, -0.15f, 0.0f, -0.15f};
                from.to(to, q);
                from.rx += look;
                r.to(from, w);
                try_ += (tool ? mix(0.18f, -0.25f, q) : -0.15f * q) * w;
                trx += (tool ? 0.16f : 0.05f) * q * w;
            }
        }

        // ---- Hit: the upper body snaps back
        if (a_.hurt_time > 0.0f) {
            const float h = std::sin(std::min(1.0f, a_.hurt_time * 0.1f) * kPi) * 0.8f;
            trx -= 0.26f * h;
            head_rx -= 0.18f * h;
            r.rz += 0.30f * h;
            l.rz += 0.30f * h;
            r.elbow -= 0.3f * h;
            l.elbow -= 0.3f * h;
        }

        // ---- Dying: knees give way, then over backward with a small bounce
        float topple = 0.0f;
        if (a_.death > 0.0f) {
            const float d = std::clamp(a_.death, 0.0f, 1.0f), buckle = smooth(0.0f, 0.45f, d) * (1.0f - smooth(0.55f, 0.95f, d));
            const float over = smooth(0.18f, 0.80f, d);
            topple = -kPi * 0.5f * (over - 0.07f * std::sin(smooth(0.78f, 1.0f, d) * kPi));
            lr = {-0.85f * buckle + 0.10f * over, 0.10f + 0.16f * over, 1.35f * buckle + 0.15f * over};
            ll = {-0.60f * buckle - 0.12f * over, 0.10f + 0.10f * over, 1.05f * buckle + 0.35f * over};
            r = {-1.10f * buckle + 0.15f * over, 0.0f, 0.15f + 1.05f * over, -0.55f};
            l = {-0.80f * buckle + 0.05f * over, 0.0f, 0.15f + 0.75f * over, -0.85f};
            head_rx = mix(head_rx, 0.35f, buckle);
            head_ry = mix(head_ry, 0.45f, over);
            trx = 0.25f * buckle;
            try_ = trz = 0.0f;
            hip_y = 12.0f + 3.0f * buckle;
        }
        if (a_.sleeping) {
            lr = ll = {0.0f, 0.03f, 0.05f};
            r = l = {0.0f, 0.0f, 0.10f, -0.12f};
            trx = try_ = trz = head_ry = 0.0f;
            head_rx = -0.05f + 0.03f * breath;
            hip_y = 12.0f;
            topple = -kPi * 0.5f;
        }

        place(hip_y, hip_z, trx, try_, trz, r, l, lr, ll, head_rx, head_ry);
        if (lie != 0.0f) {
            pitch_all(lie, 12.0f);
            p_.head.rx = head_rx;  // it keeps looking where the player looks
        }
        if (topple != 0.0f) pitch_all(topple, 24.0f);
        if (a_.sleeping || a_.death > 0.0f) {
            // Lying on the back, not in the ground
            const float up = 2.2f * std::sin(std::min(1.0f, -topple / (kPi * 0.5f)) * kPi * 0.5f);
            for (ModelPart* part : {&p_.head, &p_.body, &p_.right_arm, &p_.left_arm, &p_.right_leg, &p_.left_leg}) part->ty -= up;
        }
        p_.tilt = a_.death > 0.0f || a_.sleeping ? 0.0f : -m.lean * 0.065f * ground * (1.0f - 0.5f * sneak);
        p_.head.rz += p_.tilt * 0.8f;
        for (int i = 0; i < BodyMotion::kCape; ++i) p_.cape[i] = std::max(m.cape[i] + 0.35f * sneak, p_.body.rx + 0.06f);
        p_.cape_side = m.cape_side;
    }

    struct Leg {
        float rx = 0.0f, rz = 0.0f, knee = 0.0f;
        void to(const Leg& b, float t) {
            rx = mix(rx, b.rx, t);
            rz = mix(rz, b.rz, t);
            knee = mix(knee, b.knee, t);
        }
    };
    /// Thigh and knee that bring a foot to its place. Both bones are six pixels long and the ground is at 24.
    static Leg leg(const Foot& f, float hip_y, float hip_z) {
        const float down = std::max(24.0f - hip_y - f.lift, 1.5f), back = f.z - hip_z;
        const float len = std::clamp(std::sqrt(down * down + back * back), 3.0f, 11.96f), half = std::acos(len / 12.0f);
        return {std::atan2(back, down) - half, f.x / 12.0f, 2.0f * half};
    }

    void place(float hip_y, float hip_z, float trx, float try_, float trz, const Arm& r, const Arm& l, const Leg& lr, const Leg& ll, float head_rx, float head_ry) {
        const float cx = std::cos(trx), sx = std::sin(trx), cy = std::cos(try_), sy = std::sin(try_), sz = std::sin(trz);
        ModelPart& b = p_.body;
        b = {12.0f * sz, hip_y - 12.0f * cx, hip_z - 12.0f * sx, trx, try_, trz};
        p_.head = {b.tx, b.ty, b.tz, std::clamp(head_rx, -1.45f, 1.45f), head_ry, trz * 0.5f};
        p_.right_arm = {b.tx - 5.0f * cy, b.ty + 2.0f * cx - 5.0f * sz, b.tz + 2.0f * sx + 5.0f * sy, r.rx, try_ + r.ry, r.rz + trz};
        p_.left_arm = {b.tx + 5.0f * cy, b.ty + 2.0f * cx + 5.0f * sz, b.tz + 2.0f * sx - 5.0f * sy, l.rx, try_ - l.ry, -l.rz + trz};
        p_.right_leg = {-1.9f, hip_y, hip_z + 0.1f, lr.rx, 0.0f, lr.rz};
        p_.left_leg = {1.9f, hip_y, hip_z + 0.1f, ll.rx, 0.0f, -ll.rz};
        p_.right_elbow = std::min(r.elbow, 0.0f);
        p_.left_elbow = std::min(l.elbow, 0.0f);
        p_.right_knee = std::max(lr.knee, 0.0f);
        p_.left_knee = std::max(ll.knee, 0.0f);
    }

    /// Turns the whole figure forward (positive) or backward around a height.
    void pitch_all(float angle, float pivot_y) {
        const float c = std::cos(angle), s = std::sin(angle);
        for (ModelPart* part : {&p_.head, &p_.body, &p_.right_arm, &p_.left_arm, &p_.right_leg, &p_.left_leg}) {
            const float y = part->ty - pivot_y, z = part->tz;
            part->ty = pivot_y + y * c - z * s;
            part->tz = y * s + z * c;
            part->rx += angle;
        }
    }

    const HumanoidAnim& a_;
    HumanoidPose p_;
};

/// The pose for one of the three styles.
inline HumanoidPose player_pose(const HumanoidAnim& a, bool fresh_moves, bool mobends) {
    return mobends && fresh_moves ? MobendsPose::make(a) : humanoid_pose(a, fresh_moves);
}

}  // namespace ss
