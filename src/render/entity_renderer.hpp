#pragma once

#include "core/types.hpp"
#include "game/entities.hpp"
#include "render/frustum.hpp"
#include "world/block_palette.hpp"
#include "world/chunk_world.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace ss {

inline uint32_t pack_yaw_cs_snorm(float yaw_rad) {
    if (yaw_rad == 0.0f) return 0x00007FFFu;
    const float c = std::clamp(std::cos(yaw_rad), -1.0f, 1.0f);
    const float s = std::clamp(std::sin(yaw_rad), -1.0f, 1.0f);
    const int16_t ic = static_cast<int16_t>(std::lround(c * 32767.0f));
    const int16_t is = static_cast<int16_t>(std::lround(s * 32767.0f));
    return static_cast<uint32_t>(static_cast<uint16_t>(ic)) |
           (static_cast<uint32_t>(static_cast<uint16_t>(is)) << 16u);
}

struct EntityLightParams {
    Vec3 sun_dir{0.35777088f, 0.89442719f, 0.26832816f};
    Vec3 sun_col{2.35f, 2.20f, 1.95f};
    Vec3 sky_zen{0.05f, 0.20f, 0.72f};
    Vec3 sky_hor{0.42f, 0.62f, 0.88f};
    Vec3 ground_col{0.14f, 0.13f, 0.10f};
    float fog_inv = 1.0f / 100.0f;
    float fog_bias = -0.62f / 0.78f;
};

struct alignas(16) EntityPartGPU {
    float pivot[3];        //  0..11: world-space joint pivot
    uint32_t uv_whd;       // 12..15: u(6b) | v(6b<<6) | w(5b<<12) | h(5b<<17) | d(5b<<22) | layer(5b<<27)
    float offset[3];       // 16..27: box center relative to pivot (pre-rotation)
    uint32_t color_flags;  // 28..31: RGB8 tint (0..23) | hurt(4b<<24) | flags(4b<<28)
    float size[3];         // 32..43: box full size (meters)
    float yaw;             // 44..47: world Y rotation (rad)
    float pitch;           // 48..51: local X rotation (rad)
    float roll;            // 52..55: local Z rotation (rad)
    float pad[2];          // 56..63: reserved
};
static_assert(sizeof(EntityPartGPU) == 64, "EntityPartGPU must be 64 bytes");

/// Single-draw-call instanced articulated Minecraft 1.8.9 skinned entity renderer (Reversed-Z [0,1]).
class EntityRenderer {
public:
    EntityRenderer() = default;
    ~EntityRenderer();

    EntityRenderer(const EntityRenderer&) = delete;
    EntityRenderer& operator=(const EntityRenderer&) = delete;

    bool init(const std::string& skin_pack_path = "");
    void destroy();

    void render(
        const Mat4& view_proj, const Frustum& frustum, const Vec3& eye,
        EntityManager& entities, double alpha, bool blobbies,
        int32_t self_eid, uint32_t frame_slot,
        const ChunkWorld* world = nullptr, const BlockPalette* pal = nullptr,
        bool entity_culling = true, int render_distance = 8,
        const EntityLightParams* light = nullptr, float anim_time_sec = 0.0f);

    uint32_t last_box_count() const { return last_box_count_; }
    const std::vector<const Entity*>& visible_nametags() const { return visible_nametags_; }

private:
    bool load_skin_array(const std::string& path);

    static constexpr uint32_t kInFlight = 3;
    static constexpr uint32_t kMaxBoxes = 4096;

    uint32_t program_ = 0;
    uint32_t skin_tex_ = 0;
    int32_t u_view_proj_loc_ = -1;
    int32_t u_eye_loc_ = -1;
    int32_t u_sun_dir_loc_ = -1;
    int32_t u_sun_col_loc_ = -1;
    int32_t u_sky_zen_loc_ = -1;
    int32_t u_sky_hor_loc_ = -1;
    int32_t u_ground_col_loc_ = -1;
    int32_t u_fog_params_loc_ = -1;

    uint32_t vao_ = 0;
    uint32_t cube_vbo_ = 0;
    uint32_t cube_ebo_ = 0;
    uint32_t ring_vbo_ = 0;
    EntityPartGPU* ring_ptr_ = nullptr;
    std::vector<EntityPartGPU> staging_;
    std::vector<const Entity*> visible_nametags_;
    uint32_t last_box_count_ = 0;
};

}  // namespace ss
