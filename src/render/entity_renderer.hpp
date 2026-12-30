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

/// Exact CPU match for GLSL rotatePart(p, ypr) (Z-roll, X-pitch, Y-yaw).
inline Vec3 rotate_part_vec(const Vec3& p, float yaw, float pitch, float roll) {
    const float cr = std::cos(roll), sr = std::sin(roll);
    const float rx = p.x * cr - p.y * sr;
    const float ry = p.x * sr + p.y * cr;
    const float rz = p.z;
    const float cp = std::cos(pitch), sp = std::sin(pitch);
    const float qx = rx;
    const float qy = ry * cp - rz * sp;
    const float qz = ry * sp + rz * cp;
    const float cy = std::cos(yaw), sy = std::sin(yaw);
    return {qx * cy - qz * sy, qy, qx * sy + qz * cy};
}

/// Watertight CC0 Fresh Moves humanoid rig (body-local coordinates, +X left, +Y up from feet, +Z forward).
struct FreshMovesRig {
    Vec3 head_piv{};
    Vec3 body_top{};
    Vec3 r_shoulder{};
    Vec3 l_shoulder{};
    Vec3 waist{};
    Vec3 r_hip{};
    Vec3 l_hip{};
    Vec3 cape_top{};
    Vec3 cape_seg_piv[4]{};
    float cape_seg_pitch[4]{};
    float body_yaw_off = 0.0f;
    float body_pitch = 0.0f;
    float body_roll = 0.0f;
    float head_pitch = 0.0f;
    float rarm_yaw_off = 0.0f;
    float rarm_pitch = 0.0f;
    float rarm_roll = 0.0f;
    float larm_yaw_off = 0.0f;
    float larm_pitch = 0.0f;
    float larm_roll = 0.0f;
    float rleg_pitch = 0.0f;
    float rleg_roll = 0.0f;
    float lleg_pitch = 0.0f;
    float lleg_roll = 0.0f;
    bool rarm_uses_head_yaw = false;
    bool larm_uses_head_yaw = false;
};

inline FreshMovesRig compute_fresh_moves_rig(
    int32_t entity_id, float anim_t, float head_pitch_deg,
    float limb_swing, float limb_amt,
    float swing_p, float sneak_w, float sprint_w, float air_w, float land_sq,
    float hurt, bool hurt_active, int16_t held_id, bool using_item,
    bool on_ladder, float pos_y, float dy_vel, bool fresh_moves) {
    constexpr float kPx = 1.0f / 16.0f;
    constexpr float kPi = 3.14159265358979323846f;
    constexpr float kToRad = kPi / 180.0f;
    FreshMovesRig rig{};
    const float amt = std::clamp(limb_amt, 0.0f, 1.0f);
    const float sw_phase = limb_swing * 0.6662f;
    const float ls = sw_phase + kPi * 0.5f;  // Fresh Moves var.ls
    const float swing_arc = (swing_p > 0.001f) ? std::sin(std::sqrt(std::clamp(swing_p, 0.0f, 1.0f)) * kPi) : 0.0f;
    const float swing_sin = (swing_p > 0.001f) ? std::sin(std::clamp(swing_p, 0.0f, 1.0f) * kPi) : 0.0f;
    const float injured_lean = hurt_active ? (0.14f * hurt) : 0.0f;
    const bool is_sword = (held_id == 267 || held_id == 268 || held_id == 272 || held_id == 276 || held_id == 283);

    // Deterministic per-entity phase matching Fresh Moves var.r / var.breathe
    const uint32_t h = (static_cast<uint32_t>(entity_id) * 2654435761u) >> 16u;
    const float rand01 = static_cast<float>(h & 0xFFFFu) / 65535.0f;
    const float r_ph = 2.0f * kPi * rand01;
    const float age = anim_t * 20.0f;
    const float breathe = r_ph + age / (11.0f - rand01 * 2.0f);
    const float walk_w = std::clamp(amt * 6.0f, 0.0f, 1.0f) * std::clamp(2.0f - amt * 3.0f, 0.0f, 1.0f);
    const float squash_drop = land_sq * 1.35f * kPx;

    if (fresh_moves) {
        // Authentic CC0 Fresh Moves (IthanMendoza/Fresh-Moves player.jem) ported to SS2 (+X left, +Y up, +Z fwd)
        const float head_ty = 0.25f + 3.2f * sneak_w + 1.0f * sprint_w * amt + amt * walk_w
                            - std::sin(((amt > 0.5f) ? -45.0f : 45.0f) * kToRad + ls * 2.0f) * amt * 0.65f
                            + std::sin(breathe) / 6.0f;
        const float head_tz = -3.4f * sneak_w - 1.6f * sprint_w * amt - std::sin(breathe) / 6.0f
                            - std::cos(ls * 2.0f) * 0.35f * std::clamp(amt * 3.0f, 0.0f, 1.0f);
        const float body_ty = head_ty - 1.0f * sneak_w;
        const float body_tz = head_tz + 0.4f * sneak_w;

        rig.head_piv = {0.0f, (24.0f - head_ty) * kPx - squash_drop, -head_tz * kPx};
        rig.body_top = {0.0f, (24.0f - body_ty) * kPx - squash_drop, -body_tz * kPx};
        rig.body_pitch = -2.0f * kToRad + 36.0f * kToRad * sneak_w + 20.0f * kToRad * sprint_w * amt
                       - 0.5f * kToRad * std::sin(breathe) + (std::cos(ls * 2.0f) / 18.0f) * amt
                       - 2.5f * kToRad * std::clamp(1.0f - amt * 2.0f, 0.0f, 1.0f)
                       + land_sq * 0.14f + injured_lean;
        rig.body_yaw_off = (1.0f * kToRad * sprint_w + 6.5f * kToRad * (1.0f - sprint_w) * (1.0f - sneak_w))
                         * std::cos(ls + 30.0f * kToRad) * amt + swing_sin * 0.28f;
        rig.body_roll = 0.0f;
        rig.head_pitch = std::clamp(head_pitch_deg * kToRad, -1.396f, 1.396f) - 0.10f * sprint_w * amt + injured_lean * 0.5f;

        // Fresh Moves leg angles (sin(ls) * 45° walk / 55° sprint / 75° sneak + 15°*sprint forward bias)
        const float leg_amp = (55.0f * kToRad) * sprint_w + (75.0f * kToRad) * sneak_w * (1.0f - sprint_w)
                            + (45.0f * kToRad) * (1.0f - sprint_w) * (1.0f - sneak_w);
        const float leg_bias = (15.0f * kToRad) * sprint_w + (2.5f * kToRad) * sneak_w * (1.0f - sprint_w);
        rig.rleg_pitch = 2.0f * kToRad + 1.0f * kToRad * std::sin(breathe) + (std::sin(ls) * leg_amp + leg_bias) * amt;
        rig.lleg_pitch = 2.0f * kToRad + 1.0f * kToRad * std::sin(breathe) + (-std::sin(ls) * leg_amp + leg_bias) * amt;
        const float leg_rz = std::clamp(1.0f * kToRad - amt, 0.0f, 1.0f * kToRad) + 1.0f * kToRad;
        rig.rleg_roll = -leg_rz;
        rig.lleg_roll =  leg_rz;

        // Fresh Moves arm angles (vanilla swing + sprint tuck + idle breathing)
        const float arm_swing_amp = 1.05f + 0.35f * sprint_w;
        rig.rarm_pitch = std::cos(sw_phase) * arm_swing_amp * amt - std::sin(breathe) * 0.03f;
        rig.larm_pitch = -std::cos(sw_phase) * arm_swing_amp * amt + std::sin(breathe) * 0.03f;
        rig.rarm_yaw_off = rig.body_yaw_off - 10.0f * kToRad * amt * sprint_w;
        rig.larm_yaw_off = rig.body_yaw_off + 10.0f * kToRad * amt * sprint_w;
        rig.rarm_roll = -(5.0f * kToRad * sneak_w + 7.5f * kToRad * amt * sprint_w + 0.04f);
        rig.larm_roll =  (5.0f * kToRad * sneak_w + 7.5f * kToRad * amt * sprint_w + 0.04f);
    } else {
        // Classic stiff vanilla ModelBiped (still using exact shoulder/waist sockets!)
        const float drop = 2.2f * kPx * sneak_w;
        rig.head_piv = {0.0f, 24.0f * kPx - drop, 0.0f};
        rig.body_top = {0.0f, 24.0f * kPx - drop, 0.0f};
        rig.body_pitch = 0.50f * sneak_w + injured_lean;
        rig.body_yaw_off = swing_sin * 0.20f;
        rig.body_roll = 0.0f;
        rig.head_pitch = std::clamp(head_pitch_deg * kToRad, -1.396f, 1.396f);
        const float stride = std::cos(sw_phase) * 1.4f * amt;
        rig.rleg_pitch = -stride;
        rig.lleg_pitch = stride;
        rig.rarm_pitch = stride * 0.5f;
        rig.larm_pitch = -stride * 0.5f;
        rig.rarm_yaw_off = rig.body_yaw_off;
        rig.larm_yaw_off = rig.body_yaw_off;
        rig.rarm_roll = -0.04f;
        rig.larm_roll = 0.04f;
    }

    // Attack swing & held weapon idle tilt
    rig.rarm_pitch -= swing_arc * 1.35f + (held_id == 261 ? 1.15f : (held_id == 50 ? 0.58f : 0.0f));
    if (swing_sin > 0.001f) rig.rarm_yaw_off -= swing_sin * 0.25f;

    if (on_ladder) {
        const float cl = std::sin(pos_y * 5.2f);
        rig.rarm_pitch = -1.55f + cl * 0.65f;
        rig.larm_pitch = -1.55f - cl * 0.65f;
        rig.rleg_pitch = -cl * 0.52f;
        rig.lleg_pitch = cl * 0.52f;
    } else if (air_w > 0.05f) {
        const float fall_w = std::clamp((-dy_vel - 0.35f) / 0.30f, 0.0f, 1.0f);
        const float j_w = air_w * (1.0f - fall_w);
        rig.rleg_pitch = rig.rleg_pitch * (1.0f - j_w) + 0.38f * j_w;
        rig.lleg_pitch = rig.lleg_pitch * (1.0f - j_w) - 0.28f * j_w;
        rig.rarm_roll -= 0.22f * j_w + 0.52f * fall_w;
        rig.larm_roll += 0.22f * j_w + 0.52f * fall_w;
        if (fall_w > 0.01f) {
            rig.rarm_pitch = rig.rarm_pitch * (1.0f - fall_w) + (-2.35f + std::sin(anim_t * 11.0f) * 0.45f) * fall_w;
            rig.larm_pitch = rig.larm_pitch * (1.0f - fall_w) + (-2.35f - std::sin(anim_t * 11.0f) * 0.45f) * fall_w;
            rig.rleg_pitch = rig.rleg_pitch * (1.0f - fall_w) + std::sin(anim_t * 14.0f) * 0.65f * fall_w;
            rig.lleg_pitch = rig.lleg_pitch * (1.0f - fall_w) - std::sin(anim_t * 14.0f) * 0.65f * fall_w;
        }
    }

    if (using_item) {
        if (held_id == 261) {
            rig.rarm_pitch = -1.45f + rig.head_pitch * 0.7f;
            rig.rarm_yaw_off = -0.10f;
            rig.rarm_uses_head_yaw = true;
            rig.rarm_roll = -0.06f;
            rig.larm_pitch = -1.38f + rig.head_pitch * 0.7f;
            rig.larm_yaw_off = 0.45f;
            rig.larm_uses_head_yaw = true;
            rig.larm_roll = 0.25f;
        } else if (is_sword) {
            rig.rarm_pitch = rig.rarm_pitch * 0.5f - 0.9424779f;
            rig.rarm_yaw_off = rig.body_yaw_off - 0.5235988f;
            rig.rarm_roll = -0.22f;
        } else {
            rig.rarm_pitch = -1.35f + std::fabs(std::cos(anim_t * 15.7f) * 0.22f);
            rig.rarm_yaw_off = rig.body_yaw_off - 0.30f;
            rig.rarm_roll = 0.30f;
        }
    }

    // Watertight parent-socket anchoring (ZERO floating limbs, shoulders, hips, or capes!)
    const Vec3 rsh_off = rotate_part_vec({-5.0f * kPx, -2.0f * kPx, 0.0f}, rig.body_yaw_off, rig.body_pitch, rig.body_roll);
    const Vec3 lsh_off = rotate_part_vec({ 5.0f * kPx, -2.0f * kPx, 0.0f}, rig.body_yaw_off, rig.body_pitch, rig.body_roll);
    rig.r_shoulder = {rig.body_top.x + rsh_off.x, rig.body_top.y + rsh_off.y, rig.body_top.z + rsh_off.z};
    rig.l_shoulder = {rig.body_top.x + lsh_off.x, rig.body_top.y + lsh_off.y, rig.body_top.z + lsh_off.z};

    const Vec3 waist_off = rotate_part_vec({0.0f, -12.0f * kPx, 0.0f}, rig.body_yaw_off, rig.body_pitch, rig.body_roll);
    rig.waist = {rig.body_top.x + waist_off.x, rig.body_top.y + waist_off.y, rig.body_top.z + waist_off.z};
    const float lift_amp = fresh_moves ? (1.25f * kPx * std::min(amt * 2.0f, 1.0f)) : 0.0f;
    const float r_lift = std::max(0.0f, -std::cos((amt >= 0.6f ? -0.5236f : 0.0f) + ls)) * lift_amp;
    const float l_lift = std::max(0.0f,  std::cos((amt >= 0.6f ? -0.5236f : 0.0f) + ls)) * lift_amp;
    const Vec3 rh_off = rotate_part_vec({-1.95f * kPx, 0.0f, 0.0f}, rig.body_yaw_off, rig.body_pitch, rig.body_roll);
    const Vec3 lh_off = rotate_part_vec({ 1.95f * kPx, 0.0f, 0.0f}, rig.body_yaw_off, rig.body_pitch, rig.body_roll);
    rig.r_hip = {rig.waist.x + rh_off.x, rig.waist.y + r_lift, rig.waist.z + rh_off.z};
    rig.l_hip = {rig.waist.x + lh_off.x, rig.waist.y + l_lift, rig.waist.z + lh_off.z};

    // Fresh Moves cape (player_cape.jem) anchored flush to upper back of rotated body
    const Vec3 cape_off = rotate_part_vec({0.0f, -0.8f * kPx, -2.05f * kPx}, rig.body_yaw_off, rig.body_pitch, rig.body_roll);
    rig.cape_top = {rig.body_top.x + cape_off.x, rig.body_top.y + cape_off.y, rig.body_top.z + cape_off.z};
    const float seg_h = 4.0f * kPx;
    const float cape_base = std::max(0.0f, rig.body_pitch) + 0.13f + 0.35f * amt
                          + (0.26f - 0.044f * std::sin(2.0f * ls)) * sprint_w + 0.24f * sneak_w;
    Vec3 cur = rig.cape_top;
    for (int si = 0; si < 4; ++si) {
        const float wave = std::sin(anim_t * 3.2f - static_cast<float>(si) * 0.75f + static_cast<float>(entity_id))
                         * (0.024f + 0.044f * amt);
        const float sp = cape_base + static_cast<float>(si) * (0.05f + 0.10f * amt) + wave;
        rig.cape_seg_piv[si] = cur;
        rig.cape_seg_pitch[si] = sp;
        const Vec3 step = rotate_part_vec({0.0f, -seg_h, 0.0f}, rig.body_yaw_off, sp, 0.0f);
        cur = {cur.x + step.x, cur.y + step.y, cur.z + step.z};
    }
    return rig;
}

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
    uint32_t program_direct_ = 0;
    uint32_t program_cutout_direct_ = 0;
    uint32_t pvp_program_ = 0;
    uint32_t pvp_program_cutout_ = 0;
    uint32_t pvp_program_direct_ = 0;
    uint32_t pvp_program_cutout_direct_ = 0;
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
    EntLocs ent_op_u_{}, ent_cu_u_{}, ent_op_dir_u_{}, ent_cu_dir_u_{};
    struct EntPvpLocs {
        int32_t vp = -1, eye = -1, sun_dir = -1, sun_col = -1;
        int32_t sky_zen = -1, sky_hor = -1, ground_col = -1, fog_params = -1;
        int32_t dyn_count = -1, dyn_pos_r = -1, dyn_col = -1, direct_exp = -1;
    };
    EntPvpLocs pvp_op_u_{}, pvp_cu_u_{}, pvp_op_dir_u_{}, pvp_cu_dir_u_{};
    int32_t u_sh_light_vp_loc_ = -1;

    uint32_t vao_ = 0;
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
    std::vector<std::pair<float, const Entity*>> tag_candidates_;  // squared distance
    std::vector<std::pair<float, const Entity*>> tag_candidates_;  // squared distance
    uint32_t last_box_count_ = 0;
    uint32_t last_opaque_box_count_ = 0;
    uint32_t last_shadow_box_count_ = 0;
};

}  // namespace ss
