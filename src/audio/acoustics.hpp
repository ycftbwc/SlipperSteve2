#pragma once

// AUD-07: ray-traced room acoustics using the math from Sound Physics Remastered (SoundPhysics.java):
//   directCutoff        = exp(-occlusion * blockAbsorption * 3)
//   reflectionDelay     = totalRayDistance * 0.12 * blockReflectivity
//   energyTowardsPlayer = 0.25 * (blockReflectivity * 0.75 + 0.25)
// Header-only, pure and deterministic so it can be unit-tested without a GL/audio device.

#include "core/types.hpp"
#include "world/block_palette.hpp"
#include "world/chunk_world.hpp"

#include <algorithm>
#include <cmath>

namespace ss {

struct AcousticsProbe {
    float reverb_wet = 0.0f;      // 0..0.85 (feeds SoundCueEngine::set_cave_reverb)
    float mean_delay_s = 0.0f;    // average reflection delay of rays that hit something
    float open_fraction = 1.0f;   // fraction of rays that escaped to open air
};

/// Number of solid-block occluders on the straight line eye->src (capped), weighted by absorption.
inline float acoustic_direct_cutoff(const ChunkWorld& world, const BlockPalette& pal, const Vec3& from, const Vec3& to) {
    const float dx = to.x - from.x, dy = to.y - from.y, dz = to.z - from.z;
    const float len = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (len < 0.5f) return 1.0f;
    const int steps = std::min(64, static_cast<int>(len * 2.0f));
    float occlusion_absorption = 0.0f;
    int last_bx = 0x7fffffff, last_by = 0, last_bz = 0;
    for (int i = 1; i < steps; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(steps);
        const int bx = static_cast<int>(std::floor(from.x + dx * t));
        const int by = static_cast<int>(std::floor(from.y + dy * t));
        const int bz = static_cast<int>(std::floor(from.z + dz * t));
        if (bx == last_bx && by == last_by && bz == last_bz) continue;
        last_bx = bx; last_by = by; last_bz = bz;
        const uint16_t st = world.get_block_state(bx, by, bz);
        if (pal.occludes_for_state(st)) {
            occlusion_absorption += material_for_block(static_cast<uint16_t>(st >> 4)).acoustic_absorption;
        }
    }
    return std::exp(-occlusion_absorption * 3.0f * 0.5f);
}

/// Casts a fixed fan of rays from `eye` and accumulates room reverb (open air => ~0, stone cave => high).
inline AcousticsProbe probe_acoustics(const ChunkWorld& world, const BlockPalette& pal, const Vec3& eye,
                                      float max_dist = 24.0f) {
    static constexpr float kDirs[14][3] = {
        {1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}, {0, 1, 0}, {0, -1, 0},
        {0.707f, 0.5f, 0.5f}, {-0.707f, 0.5f, 0.5f}, {0.5f, 0.5f, -0.707f}, {-0.5f, 0.5f, -0.707f},
        {0.707f, -0.4f, 0.58f}, {-0.707f, -0.4f, 0.58f}, {0.58f, -0.4f, -0.707f}, {-0.58f, -0.4f, -0.707f},
    };
    AcousticsProbe out;
    float energy = 0.0f, delay_sum = 0.0f;
    int hits = 0;
    for (const auto& d : kDirs) {
        const float inv = 1.0f / std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        const float rx = d[0] * inv, ry = d[1] * inv, rz = d[2] * inv;
        bool hit = false;
        for (float t = 0.75f; t < max_dist; t += 0.75f) {
            const uint16_t st = world.get_block_state(static_cast<int>(std::floor(eye.x + rx * t)),
                                                      static_cast<int>(std::floor(eye.y + ry * t)),
                                                      static_cast<int>(std::floor(eye.z + rz * t)));
            if (pal.occludes_for_state(st)) {
                const BlockMaterialInfo& m = material_for_block(static_cast<uint16_t>(st >> 4));
                const float refl = m.acoustic_reflectivity;
                const float dist_factor = 1.0f - std::min(1.0f, t / max_dist);  // near walls echo more
                energy += 0.25f * (refl * 0.75f + 0.25f) * (0.4f + 0.6f * dist_factor);
                delay_sum += t * 2.0f * 0.12f * refl / 343.0f * 10.0f;
                ++hits;
                hit = true;
                break;
            }
        }
        (void)hit;
    }
    const float n = static_cast<float>(sizeof(kDirs) / sizeof(kDirs[0]));
    out.open_fraction = 1.0f - static_cast<float>(hits) / n;
    out.reverb_wet = std::clamp(energy / n * 4.2f, 0.0f, 0.85f);
    out.mean_delay_s = hits > 0 ? delay_sum / static_cast<float>(hits) : 0.0f;
    return out;
}

}  // namespace ss
