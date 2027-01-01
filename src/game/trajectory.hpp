#pragma once

#include "core/types.hpp"
#include "game/entities.hpp"
#include "physics/collision.hpp"
#include "world/chunk_world.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace ss {

/// Where something thrown or shot would fly, tick by tick like EntityThrowable and EntityArrow.
struct Trajectory {
    std::vector<Vec3> points;  // one per tick, the last one is where it stops
    bool lands = false;
    Vec3 normal{0.0f, 1.0f, 0.0f};
    int32_t target = -1;       // entity in the way
};

struct Throwable {
    bool valid = false;
    double speed = 1.5, gravity = 0.03, drag = 0.99, pitch_offset = 0.0;
    bool arrow = false;
};

/// What the held item throws right now. `draw_ticks` is how long a bow has been drawn, 0 = not at all.
inline Throwable throwable_for(int16_t id, int16_t damage, int draw_ticks) {
    Throwable t;
    switch (id) {
        case 261: {
            if (draw_ticks <= 0) return t;
            // ItemBow.onPlayerStoppedUsing
            double f = static_cast<double>(draw_ticks) / 20.0;
            f = std::min(1.0, (f * f + f * 2.0) / 3.0);
            if (f < 0.1) return t;
            t.speed = f * 3.0;
            t.gravity = 0.05;
            t.arrow = true;
            break;
        }
        case 332: case 344: case 368: break;                 // snowball, egg, ender pearl
        case 373:
            if ((damage & 16384) == 0) return t;             // only splash potions fly
            t.speed = 0.5;
            t.gravity = 0.05;
            t.pitch_offset = -20.0;
            break;
        case 384:
            t.speed = 0.7;
            t.gravity = 0.07;
            t.pitch_offset = -20.0;
            break;
        default: return t;
    }
    t.valid = true;
    return t;
}

inline Trajectory estimate_trajectory(const Throwable& t, double ex, double ey, double ez, float yaw_deg, float pitch_deg,
                                      const ChunkWorld& world, const EntityManager& entities, int32_t self_eid) {
    Trajectory out;
    constexpr double kRad = 3.14159265358979 / 180.0;
    const double yaw = static_cast<double>(yaw_deg) * kRad, pitch = static_cast<double>(pitch_deg) * kRad;
    // Both start at the eye, a little to the right and down
    double x = ex - std::cos(yaw) * 0.16, y = ey - 0.10000000149011612, z = ez - std::sin(yaw) * 0.16;
    double mx = -std::sin(yaw) * std::cos(pitch), mz = std::cos(yaw) * std::cos(pitch), my = -std::sin(pitch + t.pitch_offset * kRad);
    const double len = std::sqrt(mx * mx + my * my + mz * mz);
    mx *= t.speed / len;
    my *= t.speed / len;
    mz *= t.speed / len;
    std::vector<AABB> walls;
    out.points.push_back({static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)});
    for (int tick = 0; tick < 160 && y > -8.0; ++tick) {
        walls.clear();
        const AABB sweep{std::min(x, x + mx), std::min(y, y + my), std::min(z, z + mz), std::max(x, x + mx), std::max(y, y + my), std::max(z, z + mz)};
        collect_colliding_boxes(world, sweep, walls);
        double best = 1.0;
        int face = -1;
        auto cast = [&](const AABB& b, bool block, int32_t eid) {
            const double from[3] = {x, y, z}, step[3] = {mx, my, mz}, lo[3] = {b.min_x, b.min_y, b.min_z}, hi[3] = {b.max_x, b.max_y, b.max_z};
            double enter = 0.0, leave = 1.0;
            int axis = -1;
            for (int a = 0; a < 3; ++a) {
                if (std::fabs(step[a]) < 1e-9) {
                    if (from[a] < lo[a] || from[a] > hi[a]) return;
                    continue;
                }
                double t0 = (lo[a] - from[a]) / step[a], t1 = (hi[a] - from[a]) / step[a];
                if (t0 > t1) std::swap(t0, t1);
                if (t0 > enter) {
                    enter = t0;
                    axis = a;
                }
                leave = std::min(leave, t1);
            }
            if (enter > leave || enter >= best) return;
            best = enter;
            face = axis < 0 ? 1 : axis;
            out.target = block ? -1 : eid;
            out.lands = true;
        };
        for (const AABB& b : walls) cast(b, true, -1);
        if (tick > 0) {
            for (const auto& [eid, e] : entities.entities) {
                if (eid == self_eid || e.dead || e.spectator || !e.can_be_targeted()) continue;
                AABB b = e.bounding_box();
                b.min_x -= 0.3; b.min_y -= 0.3; b.min_z -= 0.3;
                b.max_x += 0.3; b.max_y += 0.3; b.max_z += 0.3;
                cast(b, false, eid);
            }
        }
        if (out.lands) {
            out.points.push_back({static_cast<float>(x + mx * best), static_cast<float>(y + my * best), static_cast<float>(z + mz * best)});
            out.normal = face == 0 ? Vec3{mx > 0 ? -1.0f : 1.0f, 0, 0} : face == 2 ? Vec3{0, 0, mz > 0 ? -1.0f : 1.0f} : Vec3{0, my > 0 ? -1.0f : 1.0f, 0};
            return out;
        }
        x += mx;
        y += my;
        z += mz;
        out.points.push_back({static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)});
        mx *= t.drag;
        my = my * t.drag - t.gravity;
        mz *= t.drag;
    }
    return out;
}

}  // namespace ss
