#include "game/entities.hpp"
#include "game/inventory.hpp"
#include "net/byte_buf.hpp"
#include "net/chat_json.hpp"
#include "net/protocol47.hpp"
#include "world/chunk_world.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace ss {

namespace {

float mc_angle_deg(int8_t raw) {
    return static_cast<float>(static_cast<uint8_t>(raw)) * (360.0f / 256.0f);
}

float mc_pitch_deg(int8_t raw) {
    return static_cast<float>(raw) * (360.0f / 256.0f);
}

void mob_dimensions(uint8_t type, float& hw, float& h) {
    switch (type) {
        case 30: hw = 0.25f; h = 1.975f; break;  // ArmorStand
        case 52: hw = 0.7f; h = 0.9f; break;     // Spider
        case 53: hw = 1.8f; h = 10.8f; break;    // Giant
        case 54:
        case 57:
        case 66: hw = 0.3f; h = 1.95f; break;    // Zombie / PigZombie / Witch
        case 55:
        case 62: hw = 0.255f; h = 0.51f; break;  // Slime / MagmaCube, scaled by metadata
        case 56: hw = 2.0f; h = 4.0f; break;     // Ghast
        case 58: hw = 0.3f; h = 2.9f; break;     // Enderman
        case 59: hw = 0.35f; h = 0.5f; break;    // CaveSpider
        case 60:
        case 67: hw = 0.2f; h = 0.3f; break;     // Silverfish / Endermite
        case 64: hw = 0.45f; h = 3.5f; break;    // Wither
        case 65: hw = 0.25f; h = 0.9f; break;    // Bat
        case 68: hw = 0.425f; h = 0.85f; break;  // Guardian
        case 90: hw = 0.45f; h = 0.9f; break;    // Pig
        case 91:
        case 92:
        case 96: hw = 0.45f; h = 1.3f; break;    // Sheep / Cow / Mooshroom
        case 93: hw = 0.2f; h = 0.7f; break;     // Chicken
        case 94: hw = 0.475f; h = 0.95f; break;  // Squid
        case 95: hw = 0.3f; h = 0.8f; break;     // Wolf
        case 97: hw = 0.35f; h = 1.9f; break;    // SnowMan
        case 98:
        case 101: hw = 0.3f; h = 0.7f; break;    // Ocelot / Rabbit
        case 99: hw = 0.7f; h = 2.9f; break;     // IronGolem
        case 100: hw = 0.7f; h = 1.6f; break;    // Horse
        default: hw = 0.3f; h = 1.8f; break;     // Creeper, Skeleton, Blaze, Villager and Entity's default
    }
}

bool is_ageable(uint8_t type) {
    return (type >= 90 && type <= 93) || type == 95 || type == 96 || type == 98 ||
           type == 100 || type == 101 || type == 120;
}

void init_entity_fixed_pos(Entity& e, int32_t sx, int32_t sy, int32_t sz) {
    e.srv_x = sx;
    e.srv_y = sy;
    e.srv_z = sz;
    e.pos_x = e.prev_x = e.target_x = static_cast<double>(sx) / 32.0;
    e.pos_y = e.prev_y = e.target_y = static_cast<double>(sy) / 32.0;
    e.pos_z = e.prev_z = e.target_z = static_cast<double>(sz) / 32.0;
    e.lerp_steps = 0;
}

void set_entity_target_fixed(Entity& e, int32_t sx, int32_t sy, int32_t sz) {
    e.srv_x = sx;
    e.srv_y = sy;
    e.srv_z = sz;
    e.target_x = static_cast<double>(sx) / 32.0;
    e.target_y = static_cast<double>(sy) / 32.0;
    e.target_z = static_cast<double>(sz) / 32.0;
    e.lerp_steps = 3;
}

/// Applies a server position. Objects that fly on their own are only corrected when they strayed.
void move_entity_to(Entity& e, int32_t sx, int32_t sy, int32_t sz) {
    if (!e.simulated) {
        set_entity_target_fixed(e, sx, sy, sz);
        return;
    }
    e.srv_x = sx;
    e.srv_y = sy;
    e.srv_z = sz;
    const double x = static_cast<double>(sx) / 32.0, y = static_cast<double>(sy) / 32.0, z = static_cast<double>(sz) / 32.0;
    const double d2 = (x - e.pos_x) * (x - e.pos_x) + (y - e.pos_y) * (y - e.pos_y) + (z - e.pos_z) * (z - e.pos_z);
    if (d2 > 0.0025) {
        e.pos_x = x;
        e.pos_y = y;
        e.pos_z = z;
        e.resting = false;
    }
}

/// Objects the server moves only every 10 or 20 ticks; clients fly them on their own (EntityTracker.trackEntity).
bool flies_on_its_own(const Entity& e) {
    if (e.kind == Entity::Kind::ITEM) return true;
    switch (e.mob_type) {
        case 50: case 60: case 61: case 62: case 65: case 70: case 73: case 75: return e.kind != Entity::Kind::MOB && e.kind != Entity::Kind::PLAYER && e.kind != Entity::Kind::ARMOR_STAND;
        default: return false;
    }
}

void set_motion(Entity& e, int16_t vx, int16_t vy, int16_t vz) {
    e.motion_x = static_cast<double>(vx) / 8000.0;
    e.motion_y = static_cast<double>(vy) / 8000.0;
    e.motion_z = static_cast<double>(vz) / 8000.0;
}

void fly(Entity& e, const ChunkWorld& world) {
    const bool item = e.kind == Entity::Kind::ITEM;
    const bool arrow = e.mob_type == 60;
    const bool solid = item || e.mob_type == 50 || e.mob_type == 70;  // slides and rests, the others stop where they hit
    double gravity = 0.03, drag = 0.99;
    if (solid) { gravity = 0.04; drag = 0.98; }
    else if (arrow || e.mob_type == 73) gravity = 0.05;
    else if (e.mob_type == 75) gravity = 0.07;
    if (arrow && e.resting) return;

    if (solid) e.motion_y -= gravity;
    const AABB box = e.bounding_box();
    std::vector<AABB> walls;
    AABB sweep = box;
    sweep.min_x += std::min(0.0, e.motion_x);
    sweep.max_x += std::max(0.0, e.motion_x);
    sweep.min_y += std::min(0.0, e.motion_y);
    sweep.max_y += std::max(0.0, e.motion_y);
    sweep.min_z += std::min(0.0, e.motion_z);
    sweep.max_z += std::max(0.0, e.motion_z);
    if (std::fabs(e.motion_x) + std::fabs(e.motion_y) + std::fabs(e.motion_z) < 12.0) collect_colliding_boxes(world, sweep, walls);
    double dx = e.motion_x, dy = e.motion_y, dz = e.motion_z;
    AABB b = box;
    for (const AABB& w : walls) dy = w.calculate_y_offset(b, dy);
    b = b.offset(0.0, dy, 0.0);
    for (const AABB& w : walls) dx = w.calculate_x_offset(b, dx);
    b = b.offset(dx, 0.0, 0.0);
    for (const AABB& w : walls) dz = w.calculate_z_offset(b, dz);
    const bool hit_y = dy != e.motion_y, hit_x = dx != e.motion_x, hit_z = dz != e.motion_z;
    const bool grounded = hit_y && e.motion_y < 0.0;
    e.pos_x += dx;
    e.pos_y += dy;
    e.pos_z += dz;
    if (!solid && (hit_x || hit_y || hit_z)) {
        e.motion_x = e.motion_y = e.motion_z = 0.0;
        e.resting = true;
        return;
    }
    if (hit_x) e.motion_x = 0.0;
    if (hit_y) e.motion_y = 0.0;
    if (hit_z) e.motion_z = 0.0;
    double slide = drag;
    if (grounded) {
        const uint16_t under = world.get_block_state(static_cast<int>(std::floor(e.pos_x)), static_cast<int>(std::floor(box.min_y)) - 1, static_cast<int>(std::floor(e.pos_z)));
        slide = static_cast<double>(block_slipperiness(under)) * drag;
    }
    e.motion_x *= slide;
    e.motion_y *= drag;
    e.motion_z *= slide;
    if (!solid) {
        e.motion_y -= gravity;
        // EntityArrow.onUpdate: it points where it flies
        if (arrow) {
            const double h = std::sqrt(e.motion_x * e.motion_x + e.motion_z * e.motion_z);
            e.yaw = static_cast<float>(std::atan2(e.motion_x, e.motion_z) * (180.0 / 3.14159265358979323846));
            e.pitch = static_cast<float>(std::atan2(e.motion_y, h) * (180.0 / 3.14159265358979323846));
            e.prev_yaw = e.yaw + std::remainder(e.prev_yaw - e.yaw, 360.0f);
        }
    }
    e.resting = grounded;
    e.prev_tumble = e.tumble;
    if (!grounded) e.tumble += 14.0f + 20.0f * static_cast<float>(std::min(1.0, std::fabs(e.motion_y)));
}

bool parse_entity_metadata(ByteReader& r, Entity& e) {
    for (;;) {
        uint8_t item = 0;
        if (!r.read_u8(item)) return false;
        if (item == 0x7Fu) return true;
        const uint8_t type = item >> 5;
        const uint8_t idx = item & 0x1Fu;
        switch (type) {
            case 0: {
                int8_t b = 0;
                if (!r.read_i8(b)) return false;
                if (idx == 0) {
                    e.on_fire = (b & 0x01) != 0;
                    e.sneaking = (b & 0x02) != 0;
                    e.sprinting = (b & 0x08) != 0;
                    e.using_item = (b & 0x10) != 0;
                    e.invisible = (b & 0x20) != 0;
                } else if (idx == 3) {
                    e.custom_name_visible = (b != 0);
                } else if (e.kind == Entity::Kind::ARMOR_STAND && idx == 10) {
                    const uint8_t flags = static_cast<uint8_t>(b);
                    e.armor_stand_small = (flags & 0x01u) != 0u;
                    e.stand_arms = (flags & 0x04u) != 0u;
                    e.stand_no_base = (flags & 0x08u) != 0u;
                    e.armor_stand_marker = (flags & 0x10u) != 0u;
                    if (e.armor_stand_marker) {
                        e.half_width = 0.0f;
                        e.height = 0.0f;
                    } else if (e.armor_stand_small) {
                        e.half_width = 0.125f;
                        e.height = 0.9875f;
                    } else {
                        e.half_width = 0.25f;
                        e.height = 1.975f;
                    }
                } else if (e.kind == Entity::Kind::MOB) {
                    if (idx == 16 && e.mob_type == 91) {
                        e.wool_color = static_cast<uint8_t>(b & 15);
                        e.sheared = (b & 16) != 0;
                    }
                    if (idx == 12 && (e.mob_type == 54 || e.mob_type == 57)) {
                        e.baby = b != 0;
                        if (b != 0) { e.half_width = 0.15f; e.height = 0.975f; }
                        else        { e.half_width = 0.30f; e.height = 1.95f; }
                    } else if (idx == 12 && is_ageable(e.mob_type)) {
                        e.baby = b < 0;
                        mob_dimensions(e.mob_type, e.half_width, e.height);
                        if (b < 0) { e.half_width *= 0.5f; e.height *= 0.5f; }
                    } else if (idx == 13 && e.mob_type == 51) {
                        if (b == 1) { e.half_width = 0.36f; e.height = 2.535f; }
                        else        { e.half_width = 0.30f; e.height = 1.80f; }
                    } else if (idx == 16 && (e.mob_type == 55 || e.mob_type == 62)) {
                        const int sz = std::clamp(static_cast<int>(static_cast<uint8_t>(b)), 1, 16);
                        e.half_width = 0.255f * static_cast<float>(sz);
                        e.height = 0.51f * static_cast<float>(sz);
                    }
                } else if (e.is_item_frame() && idx == 9) {
                    e.frame_rotation = static_cast<uint8_t>(b & 7);
                }
                break;
            }
            case 1: if (!r.skip(2)) return false; break;
            case 2: {
                int32_t v = 0;
                if (!r.read_i32(v)) return false;
                if (idx == 16 && e.kind == Entity::Kind::MOB && e.mob_type == 120) e.profession = static_cast<uint8_t>(v & 0xFF);
                break;
            }
            case 3: {
                float fv = 0.0f;
                if (!r.read_f32(fv)) return false;
                if (idx == 6 && (e.kind == Entity::Kind::PLAYER || e.kind == Entity::Kind::MOB)) {
                    e.dead = (fv <= 0.0f);
                    e.health = std::isfinite(fv) ? fv : 0.0f;
                } else if (idx == 17 && e.kind == Entity::Kind::PLAYER) {
                    e.absorption = std::isfinite(fv) ? std::clamp(fv, 0.0f, 1024.0f) : 0.0f;
                }
                break;
            }
            case 4: {
                std::string s;
                if (!r.read_string(s)) return false;
                if (idx == 2 && e.kind != Entity::Kind::PLAYER) {
                    e.name_fmt = s;
                    e.name = strip_mc_formatting(s);
                }
                break;
            }
            case 5: {
                if (e.kind == Entity::Kind::ITEM && idx == 10) {
                    ItemStack st;
                    if (!ItemStack::read_wire(r, st)) return false;
                    e.dropped_item_id = st.id;
                    e.dropped_item_damage = st.damage;
                    e.dropped_item_count = static_cast<uint8_t>(std::clamp<int>(st.count, 1, 64));
                    e.dropped_item_rgba = st.leather_color;
                    e.dropped_item_enchanted = st.enchanted;
                    e.skull_skin = st.skull_skin;
                } else if (e.is_item_frame() && idx == 8) {
                    ItemStack st;
                    if (!ItemStack::read_wire(r, st)) return false;
                    e.equipment_id[0] = st.empty() ? int16_t{-1} : st.id;
                    e.equipment_damage[0] = st.damage;
                    e.equipment_rgba[0] = st.leather_color;
                    e.equipment_enchant_mask = st.enchanted ? 1u : 0u;
                } else {
                    if (!r.skip_slot()) return false;
                }
                break;
            }
            case 6: if (!r.skip(12)) return false; break;
            case 7: {
                float rot[3];
                for (float& f : rot) {
                    if (!r.read_f32(f)) return false;
                }
                if (e.kind == Entity::Kind::ARMOR_STAND && idx >= 11 && idx <= 16) std::copy(rot, rot + 3, e.stand_pose[idx - 11]);
                break;
            }
            default: return false;
        }
    }
}

}  // namespace

void EntityManager::clear() {
    entities.clear();
    honest_health_ = false_health_ = 0;
}

void EntityManager::tick(const ChunkWorld* world) {
    std::erase_if(entities, [](const auto& kv) { return kv.second.pickup_by != 0 && kv.second.pickup_ticks >= 3; });
    for (auto& [eid, e] : entities) {
        (void)eid;
        e.use_ticks = e.using_item ? e.use_ticks + 1 : 0;
        e.prev_x = e.pos_x;
        e.prev_y = e.pos_y;
        e.prev_z = e.pos_z;
        e.prev_yaw = e.yaw;
        e.prev_head_yaw = e.head_yaw;
        if (e.pickup_by != 0) {
            // EntityPickupFX: three ticks toward the chest of whoever took it
            double tx = self_x, ty = self_y, tz = self_z;
            if (const Entity* by = find(e.pickup_by); by && e.pickup_by != self_id) {
                tx = by->pos_x;
                ty = by->pos_y;
                tz = by->pos_z;
            }
            ++e.pickup_ticks;
            const double f = 1.0 / static_cast<double>(std::max(1, 4 - e.pickup_ticks));
            e.pos_x += (tx - e.pos_x) * f;
            e.pos_y += (ty + 0.5 - e.pos_y) * f;
            e.pos_z += (tz - e.pos_z) * f;
            ++e.age_ticks;
            continue;
        }
        if (world && e.simulated) {
            fly(e, *world);
            ++e.age_ticks;
            continue;
        }
        if (e.vehicle >= 0) {
            if (const Entity* v = find(e.vehicle); v && e.vehicle != e.id) {
                e.pos_x = v->pos_x;
                e.pos_y = v->pos_y + static_cast<double>(v->height) * 0.75 - (e.kind == Entity::Kind::PLAYER ? 0.35 : 0.0);
                e.pos_z = v->pos_z;
                e.lerp_steps = 0;
            } else {
                e.vehicle = -1;
            }
        }
        if (e.lerp_steps > 0) {
            const double inv = 1.0 / static_cast<double>(e.lerp_steps);
            e.pos_x += (e.target_x - e.pos_x) * inv;
            e.pos_y += (e.target_y - e.pos_y) * inv;
            e.pos_z += (e.target_z - e.pos_z) * inv;
            --e.lerp_steps;
        }
        // Vanilla 1.8.9 velocity-driven limb swing so AFK/stationary entities stand still!
        const double mvx = e.pos_x - e.prev_x;
        const double mvz = e.pos_z - e.prev_z;
        const double dy = e.pos_y - e.prev_y;
        const float horiz_speed = static_cast<float>(std::sqrt(mvx * mvx + mvz * mvz));
        float dist = horiz_speed * 4.0f;
        if (dist > 1.0f) dist = 1.0f;
        e.prev_limb_swing_amount = e.limb_swing_amount;
        e.limb_swing_amount += (dist - e.limb_swing_amount) * 0.4f;
        if (e.limb_swing_amount < 0.01f && dist == 0.0f) e.limb_swing_amount = 0.0f;

        // EntityLivingBase.onUpdate: the torso turns toward the walking direction and follows the head
        if (!e.body_yaw_init) {
            e.body_yaw = e.yaw;
            e.body_yaw_init = true;
        }
        e.prev_body_yaw = e.body_yaw;
        auto wrap_deg = [](float d) { return std::remainder(d, 360.0f); };
        float target = e.body_yaw;
        bool backward = false;
        if (horiz_speed > 0.05f) {
            target = static_cast<float>(std::atan2(mvz, mvx) * (180.0 / 3.14159265358979323846)) - 90.0f;
            // Players walking backward keep facing forward, and their legs run in reverse
            if (e.kind == Entity::Kind::PLAYER && std::fabs(wrap_deg(target - e.yaw)) > 112.0f) {
                target += 180.0f;
                backward = true;
            }
        }
        e.prev_limb_swing = e.limb_swing;
        e.limb_swing += backward ? -e.limb_swing_amount : e.limb_swing_amount;
        if (e.swing_ticks > 0) target = e.yaw;
        e.body_yaw += wrap_deg(target - e.body_yaw) * 0.3f;
        const float turn = std::clamp(wrap_deg(e.yaw - e.body_yaw), -75.0f, 75.0f);
        e.body_yaw = e.yaw - turn;
        if (turn * turn > 2500.0f) e.body_yaw += turn * 0.2f;
        e.prev_body_yaw = e.body_yaw + wrap_deg(e.prev_body_yaw - e.body_yaw);

        if (e.kind == Entity::Kind::PLAYER) {
            const float yr = e.body_yaw * (3.14159265f / 180.0f), sy = std::sin(yr), cy = std::cos(yr);
            const float fx = static_cast<float>(mvx), fz = static_cast<float>(mvz);
            e.prev_motion = e.motion;
            if (world) {
                const int bx = static_cast<int>(std::floor(e.pos_x)), bz = static_cast<int>(std::floor(e.pos_z));
                const uint16_t mid = world->get_block_state(bx, static_cast<int>(std::floor(e.pos_y + 0.9)), bz) >> 4, feet = world->get_block_state(bx, static_cast<int>(std::floor(e.pos_y)), bz) >> 4;
                e.motion.in_water = mid == 8 || mid == 9;
                e.motion.on_ladder = feet == 65 || feet == 106;
            }
            // Landing and standing both report no vertical speed, falling shows up before on_ground does
            e.motion.step(1.0f, fz * cy - fx * sy, fx * cy + fz * sy, static_cast<float>(dy), e.body_yaw - e.prev_body_yaw,
                          e.on_ground || e.vehicle >= 0 || std::fabs(dy) < 0.001);
        }

        e.prev_anim_sneak = e.anim_sneak;
        e.anim_sneak += ((e.sneaking ? 1.0f : 0.0f) - e.anim_sneak) * 0.5f;
        e.prev_anim_sprint = e.anim_sprint;
        e.anim_sprint += ((e.sprinting && !e.sneaking ? 1.0f : 0.0f) - e.anim_sprint) * 0.35f;

        e.prev_swing_progress = e.swing_progress;
        e.swing_progress = (e.swing_ticks > 0) ? (1.0f - static_cast<float>(e.swing_ticks - 1) / 6.0f) : 0.0f;

        ++e.age_ticks;
        if (e.dead && e.death_ticks < 20) ++e.death_ticks;
        if (e.hurt_ticks > 0) --e.hurt_ticks;
        if (e.swing_ticks > 0) --e.swing_ticks;
    }
}

const Entity* EntityManager::find(int32_t id) const {
    auto it = entities.find(id);
    if (it == entities.end()) return (id >= 0 && id == self_id) ? &self_entity : nullptr;
    return &it->second;
}

bool EntityManager::handle_packet(int32_t id, const uint8_t* data, size_t size) {
    ByteReader r(data, size);
    switch (id) {
        case p47::kS_SpawnPlayer: {
            int32_t eid = 0, x = 0, y = 0, z = 0;
            uint8_t uuid[16]{};
            int8_t yaw_b = 0, pitch_b = 0;
            int16_t cur_item = -1;
            if (!r.read_varint(eid) || r.remaining() < 16u) return true;
            std::memcpy(uuid, r.cursor(), 16u);
            r.skip(16u);
            if (!r.read_i32(x) || !r.read_i32(y) || !r.read_i32(z) ||
                !r.read_i8(yaw_b) || !r.read_i8(pitch_b) || !r.read_i16(cur_item)) {
                return true;
            }
            Entity& e = entities[eid];
            e = Entity{};
            e.id = eid;
            e.kind = Entity::Kind::PLAYER;
            std::memcpy(e.uuid, uuid, 16u);
            init_entity_fixed_pos(e, x, y, z);
            e.yaw = mc_angle_deg(yaw_b);
            e.prev_yaw = e.yaw;
            e.head_yaw = e.yaw;
            e.prev_head_yaw = e.head_yaw;
            e.body_yaw = e.yaw;
            e.prev_body_yaw = e.yaw;
            e.body_yaw_init = true;
            e.pitch = mc_pitch_deg(pitch_b);
            e.half_width = 0.3f;
            e.height = 1.8f;
            e.equipment_id[0] = (cur_item > 0) ? cur_item : -1;
            parse_entity_metadata(r, e);
            return true;
        }
        case p47::kS_SpawnMob: {
            int32_t eid = 0, x = 0, y = 0, z = 0;
            uint8_t type = 0;
            int8_t yaw_b = 0, pitch_b = 0, head_b = 0;
            int16_t vx = 0, vy = 0, vz = 0;
            if (!r.read_varint(eid) || !r.read_u8(type) ||
                !r.read_i32(x) || !r.read_i32(y) || !r.read_i32(z) ||
                !r.read_i8(yaw_b) || !r.read_i8(pitch_b) || !r.read_i8(head_b) ||
                !r.read_i16(vx) || !r.read_i16(vy) || !r.read_i16(vz)) {
                return true;
            }
            (void)vx;
            (void)vy;
            (void)vz;
            Entity& e = entities[eid];
            e = Entity{};
            e.id = eid;
            e.kind = (type == 30) ? Entity::Kind::ARMOR_STAND : Entity::Kind::MOB;
            e.mob_type = type;
            init_entity_fixed_pos(e, x, y, z);
            e.yaw = mc_angle_deg(yaw_b);
            e.prev_yaw = e.yaw;
            e.pitch = mc_pitch_deg(pitch_b);
            e.head_yaw = mc_angle_deg(head_b);
            e.prev_head_yaw = e.head_yaw;
            e.body_yaw = e.yaw;
            e.prev_body_yaw = e.yaw;
            e.body_yaw_init = true;
            mob_dimensions(type, e.half_width, e.height);
            parse_entity_metadata(r, e);
            return true;
        }
        case p47::kS_SpawnObject: {
            int32_t eid = 0, x = 0, y = 0, z = 0, obj_data = 0;
            int8_t type = 0, pitch_b = 0, yaw_b = 0;
            if (!r.read_varint(eid) || !r.read_i8(type) ||
                !r.read_i32(x) || !r.read_i32(y) || !r.read_i32(z) ||
                !r.read_i8(pitch_b) || !r.read_i8(yaw_b) || !r.read_i32(obj_data)) {
                return true;
            }
            Entity& e = entities[eid];
            e = Entity{};
            e.object_data = obj_data;
            e.id = eid;
            e.mob_type = static_cast<uint8_t>(type);
            init_entity_fixed_pos(e, x, y, z);
            e.yaw = mc_angle_deg(yaw_b);
            e.prev_yaw = e.yaw;
            e.head_yaw = e.yaw;
            e.prev_head_yaw = e.head_yaw;
            e.body_yaw = e.yaw;
            e.prev_body_yaw = e.yaw;
            e.body_yaw_init = true;
            e.pitch = mc_pitch_deg(pitch_b);
            int16_t vx = 0, vy = 0, vz = 0;
            if (obj_data != 0 && r.read_i16(vx) && r.read_i16(vy) && r.read_i16(vz)) set_motion(e, vx, vy, vz);
            if (type == 2) {
                e.kind = Entity::Kind::ITEM;
                e.half_width = 0.125f;
                e.height = 0.25f;
                e.hover_start = static_cast<float>((static_cast<uint32_t>(eid) * 2654435761u) & 0xFFFFu) * (6.2831853f / 65536.0f);
            } else if (type == 63) {
                e.kind = Entity::Kind::PROJECTILE;
                e.half_width = 0.5f;
                e.height = 1.0f;
            } else if (type == 64) {
                e.kind = Entity::Kind::PROJECTILE;
                e.half_width = 0.15625f;
                e.height = 0.3125f;
            } else if (type == 60 || type == 61 || type == 62 ||
                       type == 65 || type == 66 || type == 73 || type == 90) {
                e.kind = Entity::Kind::PROJECTILE;
                e.half_width = 0.125f;
                e.height = 0.25f;
            } else if (type == 78) {
                e.kind = Entity::Kind::ARMOR_STAND;
                e.half_width = 0.25f;
                e.height = 1.975f;
            } else if (type == 51) {
                e.kind = Entity::Kind::OTHER;
                e.half_width = 1.0f;
                e.height = 2.0f;
                e.pickable = true;
            } else if (type == 71) {
                // Item frame: 12x12 px plate centered on the block, 1/32 off the wall behind it
                constexpr int kFrontX[4] = {0, -1, 0, 1};  // S W N E
                constexpr int kFrontZ[4] = {1, 0, -1, 0};
                const int f = obj_data & 3;
                const bool z_axis = (kFrontZ[f] != 0);
                e.kind = Entity::Kind::OTHER;
                e.half_width = z_axis ? 0.375f : 0.03125f;
                e.half_depth = z_axis ? 0.03125f : 0.375f;
                e.height = 0.75f;
                e.pickable = true;
                e.pos_x = std::floor(e.pos_x) + 0.5 - kFrontX[f] * 0.46875;
                e.pos_y = std::floor(e.pos_y) + 0.125;
                e.pos_z = std::floor(e.pos_z) + 0.5 - kFrontZ[f] * 0.46875;
                e.prev_x = e.target_x = e.pos_x;
                e.prev_y = e.target_y = e.pos_y;
                e.prev_z = e.target_z = e.pos_z;
            } else {
                e.kind = Entity::Kind::OTHER;
                e.pickable = true;
                switch (type) {
                    case 1:  e.half_width = 0.75f; e.height = 0.6f; break;   // boat
                    case 10: e.half_width = 0.49f; e.height = 0.7f; break;   // minecart
                    case 50:
                    case 70: e.half_width = 0.49f; e.height = 0.98f; break;  // primed TNT, falling block
                    default: e.half_width = 0.125f; e.height = 0.25f; e.pickable = false; break;
                }
            }
            e.simulated = flies_on_its_own(e);
            return true;
        }
        case p47::kS_SpawnXpOrb: {
            int32_t eid = 0, x = 0, y = 0, z = 0;
            int16_t value = 0;
            if (!r.read_varint(eid) || !r.read_i32(x) || !r.read_i32(y) || !r.read_i32(z) || !r.read_i16(value)) return true;
            Entity& e = entities[eid];
            e = Entity{};
            e.id = eid;
            e.kind = Entity::Kind::ITEM;
            e.mob_type = 2;
            e.xp_value = std::max<int32_t>(1, value);
            init_entity_fixed_pos(e, x, y, z);
            e.half_width = 0.125f;
            e.height = 0.25f;
            e.simulated = true;
            return true;
        }
        case p47::kS_SpawnPainting: {
            int32_t eid = 0, x = 0, y = 0, z = 0;
            std::string motive;
            uint8_t dir = 0;
            if (!r.read_varint(eid) || !r.read_string(motive) || !r.read_position(x, y, z) || !r.read_u8(dir)) return true;
            Entity& e = entities[eid];
            e = Entity{};
            e.id = eid;
            e.kind = Entity::Kind::OTHER;
            e.mob_type = 255;
            e.painting = motive;
            e.object_data = dir & 3;
            init_entity_fixed_pos(e, x * 32 + 16, y * 32 + 16, z * 32 + 16);
            e.half_width = 0.5f;
            e.height = 1.0f;
            return true;
        }
        case p47::kS_DestroyEntities: {
            int32_t cnt = 0;
            if (!r.read_varint(cnt) || cnt < 0 || cnt > 65536) return true;
            for (int32_t i = 0; i < cnt; ++i) {
                int32_t eid = 0;
                if (!r.read_varint(eid)) break;
                entities.erase(eid);
            }
            return true;
        }
        case p47::kS_CollectItem: {
            int32_t collected = 0, collector = 0;
            if (r.read_varint(collected) && r.read_varint(collector)) {
                if (const auto it = entities.find(collected); it != entities.end()) {
                    Entity ghost = it->second;
                    entities.erase(it);
                    // Kept under an id of its own: the server destroys the real one right after
                    if (ghost.kind == Entity::Kind::ITEM && collector != 0) {
                        static int32_t next_ghost = INT32_MIN / 2;
                        ghost.pickup_by = collector;
                        ghost.pickup_ticks = 0;
                        ghost.id = ++next_ghost;
                        entities[ghost.id] = std::move(ghost);
                    }
                }
            }
            return true;
        }
        case p47::kS_EntityRelMove: {
            int32_t eid = 0;
            int8_t dx = 0, dy = 0, dz = 0;
            bool og = false;
            if (r.read_varint(eid) && r.read_i8(dx) && r.read_i8(dy) && r.read_i8(dz) && r.read_bool(og)) {
                if (auto it = entities.find(eid); it != entities.end()) {
                    move_entity_to(it->second, it->second.srv_x + dx, it->second.srv_y + dy, it->second.srv_z + dz);
                    it->second.on_ground = og;
                }
            }
            return true;
        }
        case p47::kS_EntityLook: {
            int32_t eid = 0;
            int8_t yb = 0, pb = 0;
            bool og = false;
            if (r.read_varint(eid) && r.read_i8(yb) && r.read_i8(pb) && r.read_bool(og)) {
                if (auto it = entities.find(eid); it != entities.end()) {
                    it->second.yaw = mc_angle_deg(yb);
                    it->second.pitch = mc_pitch_deg(pb);
                    it->second.on_ground = og;
                }
            }
            return true;
        }
        case p47::kS_EntityMoveLook: {
            int32_t eid = 0;
            int8_t dx = 0, dy = 0, dz = 0, yb = 0, pb = 0;
            bool og = false;
            if (r.read_varint(eid) && r.read_i8(dx) && r.read_i8(dy) && r.read_i8(dz) &&
                r.read_i8(yb) && r.read_i8(pb) && r.read_bool(og)) {
                if (auto it = entities.find(eid); it != entities.end()) {
                    move_entity_to(it->second, it->second.srv_x + dx, it->second.srv_y + dy, it->second.srv_z + dz);
                    it->second.yaw = mc_angle_deg(yb);
                    it->second.pitch = mc_pitch_deg(pb);
                    it->second.on_ground = og;
                }
            }
            return true;
        }
        case p47::kS_EntityTeleport: {
            int32_t eid = 0, x = 0, y = 0, z = 0;
            int8_t yb = 0, pb = 0;
            bool og = false;
            if (r.read_varint(eid) && r.read_i32(x) && r.read_i32(y) && r.read_i32(z) &&
                r.read_i8(yb) && r.read_i8(pb) && r.read_bool(og)) {
                if (auto it = entities.find(eid); it != entities.end()) {
                    const double nx = static_cast<double>(x) / 32.0;
                    const double ny = static_cast<double>(y) / 32.0;
                    const double nz = static_cast<double>(z) / 32.0;
                    const double dx = nx - it->second.pos_x;
                    const double dy = ny - it->second.pos_y;
                    const double dz = nz - it->second.pos_z;
                    if (dx * dx + dy * dy + dz * dz > 100.0) {
                        init_entity_fixed_pos(it->second, x, y, z);
                    } else if (std::abs(dx) < 0.03125 && std::abs(dy) < 0.015625 && std::abs(dz) < 0.03125) {
                        it->second.srv_x = x;
                        it->second.srv_y = y;
                        it->second.srv_z = z;
                        it->second.target_x = it->second.pos_x;
                        it->second.target_y = it->second.pos_y;
                        it->second.target_z = it->second.pos_z;
                        it->second.lerp_steps = 3;
                    } else {
                        move_entity_to(it->second, x, y, z);
                    }
                    it->second.yaw = mc_angle_deg(yb);
                    it->second.pitch = mc_pitch_deg(pb);
                    it->second.on_ground = og;
                }
            }
            return true;
        }
        case p47::kS_EntityHeadLook: {
            int32_t eid = 0;
            int8_t hy = 0;
            if (r.read_varint(eid) && r.read_i8(hy)) {
                if (auto it = entities.find(eid); it != entities.end()) {
                    it->second.head_yaw = mc_angle_deg(hy);
                }
            }
            return true;
        }
        case p47::kS_UseBed: {
            int32_t eid = 0, x = 0, y = 0, z = 0;
            if (r.read_varint(eid) && r.read_position(x, y, z)) {
                if (auto it = entities.find(eid); it != entities.end()) {
                    Entity& e = it->second;
                    e.sleeping = true;
                    init_entity_fixed_pos(e, x * 32 + 16, y * 32 + 18, z * 32 + 16);
                }
            }
            return true;
        }
        case p47::kS_Animation: {
            int32_t eid = 0;
            uint8_t anim = 0;
            if (r.read_varint(eid) && r.read_u8(anim)) {
                if (auto it = entities.find(eid); it != entities.end()) {
                    if (anim == 0) it->second.start_swing();
                    else if (anim == 2) it->second.sleeping = false;
                }
            }
            return true;
        }
        case p47::kS_EntityStatus: {
            int32_t eid = 0;
            int8_t status = 0;
            if (r.read_i32(eid) && r.read_i8(status)) {
                if (status == 2) {
                    if (auto it = entities.find(eid); it != entities.end()) {
                        if (it->second.kind == Entity::Kind::PLAYER) {
                            if (it->second.hit_open) ++false_health_;
                            it->second.hit_open = true;
                        }
                        if (it->second.hurt_ticks < 6) {
                            it->second.hurt_ticks = 10;
                        }
                    }
                } else if (status == 3) {
                    if (auto it = entities.find(eid); it != entities.end()) {
                        it->second.dead = true;
                    }
                }
            }
            return true;
        }
        case p47::kS_EntityEquipment: {
            int32_t eid = 0;
            int16_t slot = 0;
            ItemStack item;
            if (r.read_varint(eid) && r.read_i16(slot) && ItemStack::read_wire(r, item)) {
                if (slot >= 0 && slot < 5) {
                    if (auto it = entities.find(eid); it != entities.end()) {
                        if (item.empty()) {
                            it->second.equipment_id[slot] = -1;
                            it->second.equipment_damage[slot] = 0;
                            it->second.equipment_rgba[slot] = 0;
                            it->second.equipment_enchant_mask &= static_cast<uint8_t>(~(1u << slot));
                        } else {
                            it->second.equipment_id[slot] = item.id;
                            it->second.equipment_damage[slot] = item.damage;
                            it->second.equipment_rgba[slot] = item.leather_color;
                            if (slot == 4) it->second.skull_skin = item.skull_skin;
                            if (item.enchanted) {
                                it->second.equipment_enchant_mask |= static_cast<uint8_t>(1u << slot);
                            } else {
                                it->second.equipment_enchant_mask &= static_cast<uint8_t>(~(1u << slot));
                            }
                        }
                    }
                }
            }
            return true;
        }
        case p47::kS_EntityVelocity: {
            int32_t eid = 0;
            int16_t vx = 0, vy = 0, vz = 0;
            if (r.read_varint(eid) && r.read_i16(vx) && r.read_i16(vy) && r.read_i16(vz)) {
                if (auto it = entities.find(eid); it != entities.end() && it->second.simulated) {
                    set_motion(it->second, vx, vy, vz);
                    it->second.resting = false;
                }
            }
            return true;
        }
        case p47::kS_EntityMetadata: {
            int32_t eid = 0;
            if (r.read_varint(eid)) {
                if (auto it = entities.find(eid); it != entities.end()) {
                    Entity& e = it->second;
                    const float before = e.health + e.absorption;
                    parse_entity_metadata(r, e);
                    const float now = e.health + e.absorption;
                    if (e.hit_open && now != before) {
                        // A hit takes health. Some servers answer with a random number instead
                        ++(now < before ? honest_health_ : false_health_);
                        e.hit_open = false;
                    }
                } else if (eid == self_id) {
                    self_entity.kind = Entity::Kind::PLAYER;
                    parse_entity_metadata(r, self_entity);
                }
            }
            return true;
        }
        case p47::kS_EntityProperties: {
            int32_t eid = 0, count = 0;
            if (!r.read_varint(eid) || !r.read_i32(count) || count < 0 || count > 64) return true;
            const auto it = entities.find(eid);
            if (it == entities.end()) return true;
            for (int32_t i = 0; i < count; ++i) {
                std::string key;
                double base = 0.0, add = 0.0, mul = 1.0, total = 1.0;
                int32_t mods = 0;
                if (!r.read_string(key) || !r.read_f64(base) || !r.read_varint(mods) || mods < 0 || mods > 128) return true;
                for (int32_t m = 0; m < mods; ++m) {
                    uint64_t uuid = 0;
                    double amount = 0.0;
                    int8_t op = 0;
                    if (!r.read_u64(uuid) || !r.read_u64(uuid) || !r.read_f64(amount) || !r.read_i8(op)) return true;
                    if (op == 0) add += amount;
                    else if (op == 1) mul += amount;
                    else if (op == 2) total *= 1.0 + amount;
                }
                if (key == "generic.maxHealth") it->second.max_health = static_cast<float>(std::clamp((base + add) * mul * total, 1.0, 1024.0));
            }
            return true;
        }
        default:
            return false;
    }
}

ShownHealth EntityManager::shown_health(const Entity& e) const {
    ShownHealth out;
    out.max = e.max_health;
    const bool usable = e.health > 0.0f && e.health <= 1024.0f;
    if (e.score_health > 0.0f) {
        // When both agree the entity's own value is the better one: it has fractions and knows which hearts are golden
        const bool agree = usable && (std::fabs(std::ceil(e.health) - e.score_health) <= 1.0f || std::fabs(std::ceil(e.health + e.absorption) - e.score_health) <= 1.0f);
        out.known = true;
        if (!agree) {
            out.red = std::min(e.score_health, out.max);
            out.gold = e.score_health - out.red;
            return out;
        }
    } else if (!usable || !health_is_real()) {
        return out;
    }
    out.known = true;
    out.gold = e.absorption;
    out.red = e.health;
    out.max = std::max(out.max, out.red);
    return out;
}

}  // namespace ss
