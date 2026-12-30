#pragma once

#include "core/types.hpp"
#include "world/chunk_world.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace ss {

struct alignas(16) ParticleGPU {
    float pos[3];         //  0..11: world position
    float size;           // 12..15: half-extent in meters
    float vel_stretch[3]; // 16..27: velocity stretch direction (0 = square billboard)
    uint32_t rgba_flags;  // 28..31: RGB8 (0..23) | shape/alpha bits (24..31: a6 | shape2)
};
static_assert(sizeof(ParticleGPU) == 32, "ParticleGPU must be 32 bytes");

/// Single-draw-call instanced particle system (weather + world ambience + combat bursts).
/// Uses premultiplied alpha (GL_ONE, GL_ONE_MINUS_SRC_ALPHA) so alpha-blended mist/smoke/snow/rain
/// and additive embers/fireflies/sparks all render in 1 draw call against Reversed-Z HDR depth.
class ParticleRenderer {
public:
    ParticleRenderer() = default;
    ~ParticleRenderer();

    ParticleRenderer(const ParticleRenderer&) = delete;
    ParticleRenderer& operator=(const ParticleRenderer&) = delete;

    bool init();
    void destroy();

    // Scans world once (around radius around `center`) for waterfall drops, chimneys, torches, lava, leaves.
    /// Looks for blocks that emit particles, one chunk column per scan_step() so no frame pays for the whole area.
    void begin_scan(const Vec3& center, float radius);
    bool scan_step(const ChunkWorld& world);
    void scan_world(const ChunkWorld& world, const Vec3& center, float radius = 38.0f);
    void clear_emitters();

    // Burst sparks for combat hits / crits / blocks.
    void spawn_burst(const Vec3& pos, int count, float r, float g, float b,
                     float speed = 3.2f, bool additive = true);

    // Block-break debris chips (ANM-03/IMM-09): gravity-affected, non-additive, tinted by block colour.
    void spawn_block_break_debris(const Vec3& pos, const Vec3& color, int count = 12);
    // Ground footprint decal on soft snow/sand/dirt/grass/soul sand (ANM-07).
    void spawn_footprint(const Vec3& pos, float yaw_deg, const Vec3& tint);
    // Subtle Effects micro-VFX: water-entry splash burst and cold-biome breath puff.
    void spawn_splash_burst(const Vec3& pos, int count = 14);
    void spawn_breath_puff(const Vec3& pos, const Vec3& fwd);

    void update_and_render(
        const Mat4& view_proj,
        const Vec3& eye,
        const Vec3& cam_right,
        const Vec3& cam_up,
        const ChunkWorld* world,
        const std::string& weather,
        float day_factor,
        int particle_level,  // 0=off, 1=minimal, 2=decreased, 3=all
        float dt_sec,
        float time_sec,
        uint32_t frame_slot,
        float wind_x = 1.0f,
        float wind_z = 0.45f,
        bool underwater = false,
        float direct_exp = 0.0f);

    uint32_t last_particle_count() const { return last_count_; }

private:
    struct Emitter {
        Vec3 pos{};
        uint8_t kind = 0;  // 0=mist, 1=smoke, 2=ember, 3=leaf, 4=firefly
    };
    struct BurstParticle {
        Vec3 pos{};
        Vec3 vel{};
        float life = 0.0f;
        float max_life = 0.5f;
        float size = 0.08f;
        uint8_t r = 255, g = 255, b = 255;
        bool additive = true;
        bool no_gravity = false;
    };

    static constexpr uint32_t kInFlight = 3;
    static constexpr uint32_t kMaxParticles = 2048;

    uint32_t program_ = 0;
    uint32_t vao_ = 0;
    uint32_t ring_vbo_ = 0;
    ParticleGPU* ring_ptr_ = nullptr;
    int32_t u_vp_loc_ = -1;
    int32_t u_right_loc_ = -1;
    int32_t u_up_loc_ = -1;
    int32_t u_direct_exp_loc_ = -1;

    std::vector<Emitter> emitters_;
    std::vector<Emitter> scan_found_;
    Vec3 scan_center_{};
    float scan_radius_ = 0.0f;
    int scan_count_[5]{};
    int scan_column_ = -1;  // next column, -1 = idle
    std::vector<BurstParticle> bursts_;
    std::vector<ParticleGPU> staging_;
    uint32_t last_count_ = 0;
    uint32_t rng_state_ = 0x9E3779B9u;
};

}  // namespace ss
