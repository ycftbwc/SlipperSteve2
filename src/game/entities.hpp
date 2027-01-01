#pragma once

#include "core/types.hpp"
#include "game/body_motion.hpp"
#include "net/skin_store.hpp"
#include "physics/collision.hpp"

#include <climits>
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>

namespace ss {

/// Tracked remote entity in Protocol 47 world coordinates with exact 1/32 fixed-point positions.
struct Entity {
    enum class Kind : uint8_t {
        PLAYER = 0,
        MOB = 1,
        ITEM = 2,
        PROJECTILE = 3,
        OTHER = 4,
        ARMOR_STAND = 5,
    };

    int32_t id = 0;
    Kind kind = Kind::OTHER;
    uint8_t mob_type = 0;
    uint8_t uuid[16]{};
    std::string name;
    std::string name_fmt;  // custom name with formatting codes

    // Fixed-point server coordinates (1/32 block units) preventing S15/S17 delta drift
    int32_t srv_x = 0;
    int32_t srv_y = 0;
    int32_t srv_z = 0;

    // 20 TPS interpolation state (vanilla 3-step lerp)
    double prev_x = 0.0;
    double prev_y = 0.0;
    double prev_z = 0.0;
    double pos_x = 0.0;
    double pos_y = 0.0;
    double pos_z = 0.0;
    double target_x = 0.0;
    double target_y = 0.0;
    double target_z = 0.0;
    int lerp_steps = 0;

    // Items, arrows, pearls, ... report their position only once in a while and fly on their own in between
    bool simulated = false;
    double motion_x = 0.0, motion_y = 0.0, motion_z = 0.0;
    bool resting = false;          // lies on the ground
    float tumble = 0.0f, prev_tumble = 0.0f;  // degrees, for falling items
    int32_t pickup_by = 0;         // flies to this entity and vanishes
    int pickup_ticks = 0;
    int32_t vehicle = -1;
    float health = 0.0f;           // from metadata
    float absorption = 0.0f;       // players: the golden hearts, which the health does not contain
    float max_health = 20.0f;      // from the attributes
    float score_health = -1.0f;    // players: what a health scoreboard says, -1 without one
    bool hit_open = false;         // was hit, and no new health has come since
    int32_t xp_value = 0;

    float prev_yaw = 0.0f;
    float yaw = 0.0f;
    float pitch = 0.0f;
    float prev_head_yaw = 0.0f;
    float head_yaw = 0.0f;
    float prev_body_yaw = 0.0f;
    float body_yaw = 0.0f;
    bool body_yaw_init = false;
    bool on_ground = false;
    bool prev_on_ground = true;

    float half_width = 0.3f;
    float height = 1.8f;
    float half_depth = 0.0f;  // half extent on Z when it differs from half_width (item frames)
    bool pickable = false;    // OTHER kinds the crosshair can target

    int hurt_ticks = 0;
    int swing_ticks = 0;
    int combo = 0;              // swings in a row, each looks different
    int last_swing_age = -1000;
    bool sleeping = false;
    /// A swing restarts only after half of the last one, like EntityLivingBase.swingItem.
    void start_swing() {
        if (swing_ticks > 3) return;
        combo = age_ticks - last_swing_age < 25 ? combo + 1 : 0;
        last_swing_age = age_ticks;
        swing_ticks = 6;
    }
    float prev_limb_swing_amount = 0.0f;
    float limb_swing_amount = 0.0f;
    float prev_limb_swing = 0.0f;
    float limb_swing = 0.0f;     // runs backward while walking backward
    // Eased copies of the sneak and sprint flags
    float prev_anim_sneak = 0.0f;
    float anim_sneak = 0.0f;
    float prev_anim_sprint = 0.0f;
    float anim_sprint = 0.0f;
    float prev_swing_progress = 0.0f;
    float swing_progress = 0.0f;
    BodyMotion prev_motion, motion;
    bool sneaking = false;
    bool sprinting = false;
    bool using_item = false;
    int use_ticks = 0;  // how long, for the drawn bow
    bool invisible = false;
    bool on_fire = false;
    bool dead = false;
    int death_ticks = 0;
    int age_ticks = 0;
    float hover_start = 0.0f;
    bool spectator = false;
    bool armor_stand_small = false;
    bool armor_stand_marker = false;
    bool custom_name_visible = false;

    int16_t dropped_item_id = -1;
    int16_t dropped_item_damage = 0;
    uint8_t dropped_item_count = 1;
    uint32_t dropped_item_rgba = 0;
    bool dropped_item_enchanted = false;

    int16_t equipment_id[5]{-1, -1, -1, -1, -1};  // 0=held, 1=boots..4=helmet
    int16_t equipment_damage[5]{0, 0, 0, 0, 0};
    uint32_t equipment_rgba[5]{0, 0, 0, 0, 0};  // 0xAARRGGBB dyed leather color if non-zero
    uint8_t equipment_enchant_mask = 0;          // bit `slot` set if item in slot 0..4 is enchanted
    uint32_t team_rgba = 0;
    PlayerTextures textures;

    // Appearance details from metadata and spawn packets
    int32_t object_data = 0;                      // S0E data: block of a falling block, facing of an item frame, potion type
    float stand_pose[6][3] = {{0, 0, 0}, {0, 0, 0}, {-10, 0, -10}, {-15, 0, 10}, {-1, 0, -1}, {1, 0, 1}};  // head body arms legs
    bool stand_arms = false;
    bool stand_no_base = false;
    bool baby = false;
    bool sheared = false;
    uint8_t wool_color = 0;
    uint8_t horse_type = 0;    // horse, donkey, mule, zombie, skeleton
    uint8_t horse_color = 0;
    uint8_t profession = 0;
    uint8_t frame_rotation = 0;

    // Cached formatted nametag & voxel-DDA entity occlusion result
    std::string cached_nametag;  // formatted
    std::string below_name;      // objective under the name, usually health
    bool hide_nametag = false;
    int32_t occ_eye_bx = INT32_MIN;
    int32_t occ_eye_by = INT32_MIN;
    int32_t occ_eye_bz = INT32_MIN;
    int32_t occ_ent_bx = INT32_MIN;
    int32_t occ_ent_by = INT32_MIN;
    int32_t occ_ent_bz = INT32_MIN;
    uint32_t occ_world_ver = 0;
    bool occ_visible = true;
    std::string skull_skin;     // texture of a worn or dropped player head
    std::string painting;       // motive of a painting

    bool is_item_frame() const { return kind == Kind::OTHER && mob_type == 71; }

    /// Entity.canBeCollidedWith: what the crosshair can target. Dragons only through parts, never items or arrows.
    bool can_be_targeted() const {
        switch (kind) {
            case Kind::PLAYER: return true;
            case Kind::MOB: return mob_type != 63;
            case Kind::ARMOR_STAND: return !armor_stand_marker;
            case Kind::PROJECTILE: return mob_type == 63;
            case Kind::OTHER: return pickable;
            default: return false;
        }
    }

    double half_z() const { return static_cast<double>(half_depth > 0.0f ? half_depth : half_width); }

    Vec3 interpolated_pos(double alpha) const {
        return {
            static_cast<float>(prev_x + (pos_x - prev_x) * alpha),
            static_cast<float>(prev_y + (pos_y - prev_y) * alpha),
            static_cast<float>(prev_z + (pos_z - prev_z) * alpha),
        };
    }

    static float lerp_angle_deg(float prev_deg, float cur_deg, double alpha) {
        float diff = cur_deg - prev_deg;
        while (diff < -180.0f) diff += 360.0f;
        while (diff >= 180.0f) diff -= 360.0f;
        return prev_deg + diff * static_cast<float>(alpha);
    }

    float interpolated_yaw(double alpha) const {
        const double t = (alpha < 0.0) ? 0.0 : (alpha > 1.0 ? 1.0 : alpha);
        return lerp_angle_deg(prev_yaw, yaw, t);
    }

    float interpolated_head_yaw(double alpha) const {
        const double t = (alpha < 0.0) ? 0.0 : (alpha > 1.0 ? 1.0 : alpha);
        return lerp_angle_deg(prev_head_yaw, head_yaw, t);
    }

    float interpolated_body_yaw(double alpha) const {
        const double t = (alpha < 0.0) ? 0.0 : (alpha > 1.0 ? 1.0 : alpha);
        if (!body_yaw_init) return lerp_angle_deg(prev_yaw, yaw, t);
        return lerp_angle_deg(prev_body_yaw, body_yaw, t);
    }

    static float lerp_field(float prev, float cur, double alpha) {
        const float t = static_cast<float>((alpha < 0.0) ? 0.0 : (alpha > 1.0 ? 1.0 : alpha));
        return prev + (cur - prev) * t;
    }

    float interpolated_swing_progress(double alpha) const {
        const float t = static_cast<float>((alpha < 0.0) ? 0.0 : (alpha > 1.0 ? 1.0 : alpha));
        if (prev_swing_progress > 0.7f && swing_progress <= 0.001f) {
            const float v = prev_swing_progress + (1.0f - prev_swing_progress) * t;
            return (v >= 0.999f) ? 0.0f : v;
        }
        if (swing_progress <= 0.001f && prev_swing_progress <= 0.001f) return 0.0f;
        return prev_swing_progress + (swing_progress - prev_swing_progress) * t;
    }

    AABB bounding_box() const {
        return {
            pos_x - static_cast<double>(half_width),
            pos_y,
            pos_z - half_z(),
            pos_x + static_cast<double>(half_width),
            pos_y + static_cast<double>(height),
            pos_z + half_z(),
        };
    }

    AABB bounding_box_at(double alpha) const {
        const double t = (alpha < 0.0) ? 0.0 : (alpha > 1.0 ? 1.0 : alpha);
        const double ix = prev_x + (pos_x - prev_x) * t;
        const double iy = prev_y + (pos_y - prev_y) * t;
        const double iz = prev_z + (pos_z - prev_z) * t;
        return {
            ix - static_cast<double>(half_width),
            iy,
            iz - half_z(),
            ix + static_cast<double>(half_width),
            iy + static_cast<double>(height),
            iz + half_z(),
        };
    }
};

/// Hearts of a player as far as the server tells.
struct ShownHealth {
    bool known = false;
    float red = 0.0f, gold = 0.0f, max = 20.0f;
    float total() const { return red + gold; }
};

/// Decodes Protocol 47 entity packets and advances 20 TPS interpolation/animation state.
class EntityManager {
public:
    std::unordered_map<int32_t, Entity> entities;
    int32_t self_id = -1;
    Entity self_entity;  // flags the server reports about ourselves: burning, invisible
    double self_x = 0.0, self_y = 0.0, self_z = 0.0;  // where picked up items fly to for our own player

    void clear();
    /// With a world, items and projectiles move and collide on their own between server updates.
    void tick(const ChunkWorld* world = nullptr);
    bool handle_packet(int32_t id, const uint8_t* data, size_t size);
    const Entity* find(int32_t id) const;
    /// A health scoreboard beats the entity's own value: many servers send a false one there against health mods.
    ShownHealth shown_health(const Entity& e) const;
    /// False once hits have shown that the health in the metadata is made up.
    bool health_is_real() const { return false_health_ < 4 || false_health_ <= honest_health_ * 3; }
    Entity* find_mut(int32_t id) {
        auto it = entities.find(id);
        return (it == entities.end()) ? nullptr : &it->second;
    }

private:
    int honest_health_ = 0, false_health_ = 0;  // hits after which the health did or did not go down
};

}  // namespace ss
