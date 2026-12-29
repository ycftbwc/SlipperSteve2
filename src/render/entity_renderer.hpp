#pragma once

#include "core/types.hpp"
#include "game/entities.hpp"
#include "game/inventory.hpp"
#include "render/frustum.hpp"
#include "render/item_atlas.hpp"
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

struct EntityDynLight {
    Vec3 pos{};
    float radius = 8.0f;
    Vec3 color{1.0f, 0.72f, 0.38f};
    float intensity = 1.0f;
};

struct EntityLightParams {
    Vec3 sun_dir{0.35777088f, 0.89442719f, 0.26832816f};
    Vec3 sun_col{2.35f, 2.20f, 1.95f};
    Vec3 sky_zen{0.05f, 0.20f, 0.72f};
    Vec3 sky_hor{0.42f, 0.62f, 0.88f};
    Vec3 ground_col{0.14f, 0.13f, 0.10f};
    float fog_inv = 1.0f / 100.0f;
    float fog_bias = -0.62f / 0.78f;
    bool shadows_active = false;
    uint32_t shadow_tex = 0;
    Mat4 light_vp{};
    EntityDynLight dyn_lights[4]{};
    int dyn_light_count = 0;
    bool capes_enabled = true;
    float day_factor = 1.0f;
    float direct_exp = 0.0f;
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

struct FirstPersonHandState {
    int16_t item_id = -1;
    int16_t damage = 0;
    uint32_t dye_rgba = 0;
    bool enchanted = false;
    float equip_progress = 0.0f;  // 0 = raised, 1 = lowered
    float swing_progress = 0.0f;  // 0..1
    ItemUseKind use_kind = ItemUseKind::NONE;
    float use_ticks = 0.0f;
    float use_max_ticks = 32.0f;
    float walk_bob = 0.0f;
    float sway_yaw = 0.0f;
    float sway_pitch = 0.0f;
    float anim_time_sec = 0.0f;
    bool anim_17 = true;
    float hand_scale = 1.0f;
    bool invisible = false;
    bool on_fire = false;
    bool low_fire = true;
    float hurt = 0.0f;
};

struct DroppedItemDraw {
    Vec3 pos{};
    int16_t id = -1;
    int16_t damage = 0;
    uint8_t count = 1;
    uint32_t dye_rgba = 0;
    bool enchanted = false;
    float age = 0.0f;
    float hover_start = 0.0f;
    float dist2 = 0.0f;
};

/// Single-draw-call instanced articulated Minecraft 1.8.9 skinned entity renderer (Phase 3 / 5B).
/// Supports 16-layer SS2S v1 atlas, billowing capes, blinking/emissive eyes, shadow casting/receiving,
/// 4 dynamic point lights, articulated mobs, authentic 1.7/1.8 first-person holding, and 3D spinning ground items.
class EntityRenderer {
public:
    EntityRenderer() = default;
    ~EntityRenderer();

    EntityRenderer(const EntityRenderer&) = delete;
    EntityRenderer& operator=(const EntityRenderer&) = delete;

    bool init(const std::string& skin_pack_path = "");
    void destroy();

    // Optional two-step path to cast entity shadows AND render main pass without duplicating CPU pose math.
    void prepare_entities(
        const Frustum* frustum, const Vec3& eye,
        EntityManager& entities, double alpha,
        int32_t self_eid, uint32_t frame_slot,
        const ChunkWorld* world = nullptr, const BlockPalette* pal = nullptr,
        bool entity_culling = true, int render_distance = 8,
        float anim_time_sec = 0.0f, bool capes_enabled = true, float day_factor = 1.0f,
        bool bendy_limbs = false, const Entity* self_override = nullptr, bool self_lower_only = false);

    void draw_shadow(const Mat4& light_vp, uint32_t frame_slot);

    void draw_prepared(
        const Mat4& view_proj, const Vec3& eye, uint32_t frame_slot,
        const EntityLightParams* light = nullptr);

    void draw_dropped_items(
        const Mat4& view_proj, const Vec3& eye, const EntityLightParams* light,
        uint32_t item_atlas_tex, const ItemTextureAtlas* item_atlas,
        uint32_t block_albedo_arr, const BlockPalette* pal,
        float anim_time_sec);

    void render(
        const Mat4& view_proj, const Frustum& frustum, const Vec3& eye,
        EntityManager& entities, double alpha, bool blobbies,
        int32_t self_eid, uint32_t frame_slot,
        const ChunkWorld* world = nullptr, const BlockPalette* pal = nullptr,
        bool entity_culling = true, int render_distance = 8,
        const EntityLightParams* light = nullptr, float anim_time_sec = 0.0f);

    // Exact Mojang 1.7/1.8 view-space first-person hand (bare Steve arm ONLY when empty; 3D block or 7-slice item otherwise).
    void render_first_person_hand(
        uint32_t win_w, uint32_t win_h,
        const FirstPersonHandState& st,
        uint32_t frame_slot, const EntityLightParams* light = nullptr,
        uint32_t item_atlas_tex = 0, const IconUV* held_uv = nullptr,
        uint32_t block_albedo_arr = 0, const BlockPalette* pal = nullptr);

    uint32_t last_box_count() const { return last_box_count_; }
    uint32_t last_opaque_box_count() const { return last_opaque_box_count_; }
    uint32_t last_shadow_box_count() const { return last_shadow_box_count_; }
    uint32_t last_dropped_item_count() const { return static_cast<uint32_t>(dropped_items_.size()); }
    const std::vector<const Entity*>& visible_nametags() const { return visible_nametags_; }

private:
    bool load_skin_array(const std::string& path);

    static constexpr uint32_t kInFlight = 3;
    static constexpr uint32_t kMaxBoxes = 4096;
    static constexpr uint32_t kHandBaseOffset = kInFlight * kMaxBoxes;
    static constexpr uint32_t kMaxHandBoxes = 16;

    uint32_t program_ = 0;
    uint32_t program_cutout_ = 0;
    uint32_t pvp_program_ = 0;
    uint32_t pvp_program_cutout_ = 0;
    uint32_t shadow_program_ = 0;
    uint32_t hand_item_prog_ = 0;
    uint32_t skin_tex_ = 0;
    int32_t hi_mvp_ = -1, hi_model_ = -1, hi_nmat_ = -1;
    int32_t hi_mode_ = -1, hi_slices_ = -1, hi_uv_ = -1, hi_layers_ = -1, hi_tint_ = -1, hi_tint_top_only_ = -1;
    int32_t hi_sun_dir_ = -1, hi_sun_ = -1, hi_amb_ = -1, hi_enc_ = -1, hi_time_ = -1;
    int32_t hi_direct_exp_ = -1, hi_fog_params_ = -1, hi_sky_hor_ = -1, hi_eye_ = -1, hi_hurt_ = -1;
    struct EntLocs {
        int32_t vp = -1, light_vp = -1, shadow_en = -1, eye = -1;
        int32_t sun_dir = -1, sun_col = -1, sky_zen = -1, sky_hor = -1, ground_col = -1;
        int32_t fog_params = -1, dyn_count = -1, dyn_pos_r = -1, dyn_col = -1, direct_exp = -1;
    };
    EntLocs ent_op_u_{}, ent_cu_u_{};
    struct EntPvpLocs {
        int32_t vp = -1, eye = -1, sun_dir = -1, sun_col = -1;
        int32_t sky_zen = -1, sky_hor = -1, ground_col = -1, fog_params = -1, direct_exp = -1;
    };
    EntPvpLocs pvp_op_u_{}, pvp_cu_u_{};
    int32_t u_sh_light_vp_loc_ = -1;

    uint32_t vao_ = 0;
    uint32_t cube_vbo_ = 0;
    uint32_t cube_ebo_ = 0;
    uint32_t ring_vbo_ = 0;
    uint32_t hand_item_vao_ = 0;
    EntityPartGPU* ring_ptr_ = nullptr;
    std::vector<EntityPartGPU> staging_;
    std::vector<EntityPartGPU> shadow_staging_;
    std::vector<EntityPartGPU> cutout_staging_;
    std::vector<EntityPartGPU> hand_staging_;
    std::vector<DroppedItemDraw> dropped_items_;
    std::vector<const Entity*> visible_nametags_;
    uint32_t last_box_count_ = 0;
    uint32_t last_opaque_box_count_ = 0;
    uint32_t last_shadow_box_count_ = 0;
};

}  // namespace ss
