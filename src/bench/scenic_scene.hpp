#pragma once

#include "core/types.hpp"
#include "game/entities.hpp"
#include "world/chunk_world.hpp"

#include <string>

namespace ss {

struct CameraPreset {
    Vec3 eye{};
    float yaw_deg = 0.0f;
    float pitch_deg = 0.0f;
    Vec3 orbit_target{};
    float orbit_radius = 28.0f;
    float orbit_height = 14.0f;
};

// Generates a deterministic 16x16 chunk (radius 8, [-8..7]) scenic showcase world with
// rolling biomes, oak/birch/spruce trees, flowers/tallgrass, river + cliffside waterfall + lake,
// cobblestone/oak village cottage with pitched stair roof + slabs + glass + torches + hearth,
// recessed stone cave with exposed ores + torches + lava pool, and full BFS sky/block light propagation.
void build_scenic_showcase_world(ChunkWorld& world);

// Returns deterministic camera preset for "overview" | "village" | "cave" | "water" | "combat".
CameraPreset get_showcase_preset(const std::string& name);

// Spawns 24 animated combat entities around the showcase village courtyard for worst-case combat FPS tests.
void populate_combat_stress_entities(EntityManager& em, float time_sec);
/// Contact sheet for checking models by eye: every phase of each walk cycle, items in hand, mobs and objects (--preset poses).
void populate_pose_sheet(EntityManager& em);

}  // namespace ss
