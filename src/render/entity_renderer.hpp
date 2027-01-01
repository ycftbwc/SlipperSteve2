#pragma once

#include "core/types.hpp"
#include "game/entities.hpp"
#include "game/inventory.hpp"
#include "render/frustum.hpp"
#include "net/skin_store.hpp"
#include "render/entity_models.hpp"
#include "render/item_atlas.hpp"
#include "render/item_mesh.hpp"
#include "world/block_palette.hpp"
#include "world/chunk_world.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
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
    float saturation = 1.0f;  // only for the hand, the world gets it in the resolve
};

/// What of our own body is in view from inside.
enum class OwnBody { None, WithoutRightArm, BothArms };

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
    Vec3 offset{};
    float light = 1.0f;           // local brightness 0..1
    PlayerTextures textures;      // own skin
    std::string_view item_name;
    bool invisible = false;
    bool on_fire = false;
    bool low_fire = true;
    float hurt = 0.0f;
};

/// What the player can change about how entities look.
struct EntityLooks {
    bool item_physics = false, skin_layers_3d = false, joints = false, mobends = false;
    Vec3 hit_color{1.0f, 0.12f, 0.10f};
    float hit_strength = 0.68f;
    Vec3 glint{0.50f, 0.25f, 0.80f};
    float brightness = 0.0f;
};

/// A head placed as a block. `pos` is the middle of its underside.
struct WorldSkull {
    Vec3 pos{};
    float yaw = 0.0f;   // radians
    uint8_t type = 0;
    std::string skin;
};

/// Draws every entity as instanced boxes in up to two calls (opaque, cutout), plus held, worn and dropped items.
/// Skins announced by the server are downloaded in the background and share one texture array with the mob textures.
/// An opening chest. `pos` is the middle of its underside.
struct WorldLid {
    Vec3 pos{};
    float yaw = 0.0f;
    float open = 0.0f;
    uint32_t kind = 0;  // normal, ender, trapped
};

class EntityRenderer {
public:
    EntityRenderer() = default;
    ~EntityRenderer();

    EntityRenderer(const EntityRenderer&) = delete;
    EntityRenderer& operator=(const EntityRenderer&) = delete;

    bool init(const std::string& pack_dir, const std::string& jar_path);
    /// Item icons and block textures used by held, worn and dropped items.
    void set_item_textures(const ItemTextureAtlas* atlas, uint32_t atlas_tex, uint32_t block_array) { items_.set_atlas(atlas, atlas_tex, block_array); }
    void destroy();
    void set_looks(const EntityLooks& l);
    std::vector<WorldLid>& world_lids() { return world_lids_; }
    void set_world_skulls(std::vector<WorldSkull> skulls) { world_skulls_ = std::move(skulls); }

    // Optional two-step path to cast entity shadows AND render main pass without duplicating CPU pose math.
    void prepare_entities(
        const Frustum* frustum, const Vec3& eye,
        EntityManager& entities, double alpha,
        int32_t self_eid, uint32_t frame_slot,
        const ChunkWorld* world = nullptr, const BlockPalette* pal = nullptr,
        bool entity_culling = true, int render_distance = 8,
        float anim_time_sec = 0.0f, bool capes_enabled = true,
        bool fresh_moves = true, const Entity* self_override = nullptr, OwnBody own_body = OwnBody::None);

    void draw_shadow(const Mat4& light_vp, uint32_t frame_slot);

    void draw_prepared(
        const Mat4& view_proj, const Vec3& eye, uint32_t frame_slot,
        const EntityLightParams* light = nullptr);

    /// Draws every item prepare_entities() queued.
    void draw_items(const Mat4& view_proj, const Vec3& eye, const EntityLightParams& light, float anim_time_sec);

    /// One player on its own at the origin, feet down: the model in the inventory. Call it after the world is done.
    void draw_portrait(const Mat4& view_proj, const Entity& e, float body_yaw, float head_yaw, uint32_t frame_slot,
                       const EntityLightParams& light, const BlockPalette* pal, float anim_time_sec);

    void render(
        const Mat4& view_proj, const Frustum& frustum, const Vec3& eye,
        EntityManager& entities, double alpha, bool blobbies,
        int32_t self_eid, uint32_t frame_slot,
        const ChunkWorld* world = nullptr, const BlockPalette* pal = nullptr,
        bool entity_culling = true, int render_distance = 8,
        const EntityLightParams* light = nullptr, float anim_time_sec = 0.0f);

    /// ItemRenderer.renderItemInFirstPerson: the bare arm only with an empty hand, otherwise the item alone.
    void render_first_person_hand(uint32_t win_w, uint32_t win_h, const FirstPersonHandState& st,
                                  const EntityLightParams& light, const BlockPalette* pal);

    uint32_t last_box_count() const { return last_box_count_; }
    uint32_t last_opaque_box_count() const { return last_opaque_box_count_; }
    uint32_t last_shadow_box_count() const { return last_shadow_box_count_; }
    const std::vector<const Entity*>& visible_nametags() const { return visible_nametags_; }

private:
    struct SkinSlot {
        std::string hash;
        enum : uint8_t { FREE, PENDING, READY, FAILED } state = FREE;
        uint64_t last_used = 0;
    };
    /// Texture layer of a downloaded skin or cape, or 0 while it is missing. Reuses the slot unseen for longest.
    uint32_t texture_layer(const std::string& hash, bool cape);
    void upload_finished_skins();
    const std::vector<SkinRelief>* relief_for(uint32_t layer, bool slim);

    static constexpr uint32_t kInFlight = 3;
    static constexpr uint32_t kMaxBoxes = 8192;
    static constexpr size_t kMaxDetail = 1400;
    static constexpr size_t kMaxDroppedItems = 64;

    uint32_t program_ = 0;
    uint32_t program_cutout_ = 0;
    uint32_t program_direct_ = 0;
    uint32_t program_cutout_direct_ = 0;
    uint32_t pvp_program_ = 0;
    uint32_t pvp_program_cutout_ = 0;
    uint32_t pvp_program_direct_ = 0;
    uint32_t pvp_program_cutout_direct_ = 0;
    uint32_t shadow_program_ = 0;
    uint32_t skin_tex_ = 0;
    uint32_t arm_prog_ = 0, arm_vao_ = 0;
    int32_t arm_u_mvp_ = -1, arm_u_nmat_ = -1, arm_u_layer_ = -1, arm_u_slim_ = -1, arm_u_sun_ = -1, arm_u_amb_ = -1, arm_u_exp_ = -1, arm_u_hurt_ = -1;
    ItemMeshRenderer items_;
    SkinStore skin_store_;
    SkinSlot skin_slots_[kDynamicSkins];
    uint64_t skin_frame_ = 0;
    struct SkinDepth {
        SkinAlpha alpha;
        std::vector<SkinRelief> relief;
        bool built = false, slim = false;
    };
    SkinDepth skin_depth_[kEntityLayers];
    EntityLooks looks_;
    float sent_hit_[4]{};
    float sent_brightness_ = 0.0f;
    std::vector<WorldSkull> world_skulls_;
    std::vector<WorldLid> world_lids_;
    struct EntLocs {
        int32_t vp = -1, light_vp = -1, shadow_en = -1, eye = -1;
        int32_t sun_dir = -1, sun_col = -1, sky_zen = -1, sky_hor = -1, ground_col = -1;
        int32_t fog_params = -1, dyn_count = -1, dyn_pos_r = -1, dyn_col = -1, direct_exp = -1;
    };
    EntLocs ent_op_u_{}, ent_cu_u_{}, ent_op_dir_u_{}, ent_cu_dir_u_{};
    struct EntPvpLocs {
        int32_t vp = -1, eye = -1, sun_dir = -1, sun_col = -1;
        int32_t sky_zen = -1, sky_hor = -1, ground_col = -1, fog_params = -1;
        int32_t dyn_count = -1, dyn_pos_r = -1, dyn_col = -1, direct_exp = -1;
    };
    EntPvpLocs pvp_op_u_{}, pvp_cu_u_{}, pvp_op_dir_u_{}, pvp_cu_dir_u_{};
    int32_t u_sh_light_vp_loc_ = -1;

    uint32_t vao_ = 0;
    uint32_t cube_vbo_ = 0;
    uint32_t cube_ebo_ = 0;
    uint32_t ring_vbo_ = 0;
    EntityPartGPU* ring_ptr_ = nullptr;
    std::vector<EntityPartGPU> staging_;
    std::vector<EntityPartGPU> shadow_staging_;
    std::vector<EntityPartGPU> cutout_staging_;
    std::vector<EntityPartGPU> detail_staging_;
    std::vector<float> near_;  // squared distances of players
    std::vector<std::pair<float, const Entity*>> dropped_;  // squared distance
    std::vector<const Entity*> visible_nametags_;
    std::vector<std::pair<float, const Entity*>> tag_candidates_;  // squared distance
    uint32_t last_box_count_ = 0;
    uint32_t draw_offset_ = 0;
    uint32_t last_opaque_box_count_ = 0;
    uint32_t last_shadow_box_count_ = 0;
};

}  // namespace ss
