#include "render/entity_models.hpp"

#include "core/disk_cache.hpp"
#include "game/inventory.hpp"
#include "world/zip_png.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace ss {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kPx = 1.0f / 16.0f;

constexpr uint32_t kFlagCutout = 1u;
constexpr uint32_t kFlagMirrorX = 2u;
constexpr uint32_t kFlagSolidTint = 4u;  // ignore the texture

struct Rgb {
    float r = 1.0f, g = 1.0f, b = 1.0f;
};

/// Box in vanilla's model space: origin and size in pixels, texture offset, growth on every side.
struct Box {
    float x, y, z;
    uint8_t w, h, d;
    uint8_t u, v;
    float grow = 0.0f;
    bool mirror = false;
};

/// Places boxes of one entity in the world.
class Sink {
public:
    Sink(std::vector<EntityPartGPU>& out, const EntityModelInput& in, float scale)
        : out_(out), pos_(in.pos), scale_(scale), yaw_(in.body_yaw), cs_(std::cos(in.body_yaw)), sn_(std::sin(in.body_yaw)),
          turn_(yaw_quat(in.body_yaw)),
          fall_(in.death * kPi * 0.5f), hurt_(in.hurt) {
        // The shader squares the tint, so its square root scales light linearly
        light_ = std::sqrt(std::clamp(in.light, 0.0f, 1.0f));
    }

    void box(const ModelPart& part, const Box& b, uint32_t layer, uint32_t flags = 0, Rgb c = {}, bool big_texture = false) {
        box(xform(part), b, layer, flags, c, big_texture);
    }

    void box(const PartXform& x, const Box& b, uint32_t layer, uint32_t flags = 0, Rgb c = {}, bool big_texture = false) {
        EntityPartGPU gp{};
        gp.pivot[0] = pos_.x + (x.pivot.x * cs_ - x.pivot.z * sn_) * scale_;
        gp.pivot[1] = pos_.y + x.pivot.y * scale_;
        gp.pivot[2] = pos_.z + (x.pivot.x * sn_ + x.pivot.z * cs_) * scale_;
        const float s = kPx * scale_;
        gp.offset[0] = (b.x + b.w * 0.5f) * s;
        gp.offset[1] = -(b.y + b.h * 0.5f) * s;
        gp.offset[2] = -(b.z + b.d * 0.5f) * s;
        gp.size[0] = (b.w + 2.0f * b.grow) * s;
        gp.size[1] = (b.h + 2.0f * b.grow) * s;
        gp.size[2] = (b.d + 2.0f * b.grow) * s;
        const Quat q = turn_ * x.rot;
        const float sign = q.w < 0.0f ? -1.0f : 1.0f;
        gp.rot[0] = q.x * sign;
        gp.rot[1] = q.y * sign;
        gp.rot[2] = q.z * sign;
        gp.uv_whd = (b.u & 0x3Fu) | ((b.v & 0x3Fu) << 6u) | ((b.w & 0x1Fu) << 12u) | ((b.h & 0x1Fu) << 17u) |
                    ((b.d & 0x1Fu) << 22u) | ((layer & 0x1Fu) << 27u);
        gp.extra = (layer & 0xE0u) | ((b.u & 0x40u) << 2u) | ((b.v & 0x40u) << 3u) | (big_texture ? 1024u : 0u);
        if (b.mirror) flags |= kFlagMirrorX;
        auto u8 = [&](float v) { return static_cast<uint32_t>(std::clamp(v * light_, 0.0f, 1.0f) * 255.0f + 0.5f); };
        gp.color_flags = u8(c.r) | (u8(c.g) << 8u) | (u8(c.b) << 16u) |
                         (static_cast<uint32_t>(std::clamp(hurt_, 0.0f, 1.0f) * 15.0f + 0.5f) << 24u) | ((flags & 0xFu) << 28u);
        out_.push_back(gp);
    }

    PartXform xform(const ModelPart& p) const { return to_entity_space(p, fall_); }

    /// Matrix from vanilla model space (in blocks) attached to `part` to the world.
    Mat4 attach(const ModelPart& p) const {
        Mat4 m = mat4_translate(pos_.x, pos_.y, pos_.z);
        m = mat4_mul(m, rot(-yaw_, 0, 1, 0));
        if (fall_ != 0.0f) m = mat4_mul(m, rot(fall_, 0, 0, 1));
        m = mat4_mul(m, mat4_scale(scale_, scale_, scale_));
        m = mat4_mul(m, mat4_translate(0.0f, 1.5f, 0.0f));
        m = mat4_mul(m, mat4_scale(1.0f, -1.0f, -1.0f));
        m = mat4_mul(m, mat4_translate(p.tx * kPx, p.ty * kPx, p.tz * kPx));
        m = mat4_mul(m, rot(p.rz, 0, 0, 1));
        m = mat4_mul(m, rot(p.ry, 0, 1, 0));
        return mat4_mul(m, rot(p.rx, 1, 0, 0));
    }

    static Mat4 rot(float rad, float x, float y, float z) { return mat4_rotate_axis_deg(rad * 180.0f / kPi, x, y, z); }

private:
    std::vector<EntityPartGPU>& out_;
    Vec3 pos_;
    float scale_, yaw_, cs_, sn_;
    Quat turn_;
    float fall_, hurt_, light_ = 1.0f;
};

Rgb rgb_of(uint32_t argb) {
    return {static_cast<float>((argb >> 16) & 0xFFu) / 255.0f, static_cast<float>((argb >> 8) & 0xFFu) / 255.0f,
            static_cast<float>(argb & 0xFFu) / 255.0f};
}

/// ItemCameraTransforms entry: pixels, degrees (applied Y, X, Z), scale.
struct Display {
    float rx, ry, rz, tx, ty, tz, s;
};

Mat4 apply_display(Mat4 m, const Display& d) {
    // ItemRenderer doubles every item before the transform, RenderItem halves it afterwards
    m = mat4_mul(m, mat4_scale(2.0f, 2.0f, 2.0f));
    m = mat4_mul(m, mat4_translate(d.tx * kPx, d.ty * kPx, d.tz * kPx));
    m = mat4_mul(m, mat4_rotate_axis_deg(d.ry, 0.0f, 1.0f, 0.0f));
    m = mat4_mul(m, mat4_rotate_axis_deg(d.rx, 1.0f, 0.0f, 0.0f));
    m = mat4_mul(m, mat4_rotate_axis_deg(d.rz, 0.0f, 0.0f, 1.0f));
    return mat4_mul(m, mat4_scale(d.s * 0.5f, d.s * 0.5f, d.s * 0.5f));
}

bool is_handheld(int16_t id) {
    return (id >= 256 && id <= 258) || (id >= 267 && id <= 279) || (id >= 283 && id <= 286) || (id >= 290 && id <= 294) ||
           id == 280 || id == 352 || id == 369;
}

bool is_sword(int16_t id) { return id == 267 || id == 268 || id == 272 || id == 276 || id == 283; }

Display third_person_display(int16_t id) {
    if (ItemMeshRenderer::is_block_model(id)) return {10, -45, 170, 0, 1.5f, -2.75f, 0.375f};
    if (id == 261) return {5, 80, -45, 0.75f, 0, 0.25f, 1.0f};
    if (id == 346 || id == 398) return {180, 90, -35, 0, 0, -3.5f, 0.85f};
    if (is_handheld(id)) return {0, 90, -35, 0, 1.25f, -3.5f, 0.85f};
    return {-90, 0, 0, 0, 1, -3, 0.55f};
}

ItemMeshRenderer::Style item_style(int16_t id, uint32_t dye, bool enchanted, const EntityModelInput& in) {
    ItemMeshRenderer::Style st;
    if (dye != 0u) st.rgb = dye & 0xFFFFFFu;
    else if (id == 2 || id == 18 || id == 161) st.rgb = 0x91BD59u;  // plains grass and foliage
    st.tint_top_only = (id == 2);
    st.enchanted = enchanted;
    st.light = in.light;
    st.hurt = in.hurt;
    return st;
}

struct ArmorLook {
    uint32_t layer = LAYER_IRON;
    Rgb tint{};
    bool leather = false;
};

ArmorLook armor_look(const Entity& e, int slot) {
    const int16_t id = e.equipment_id[slot];
    ArmorLook a;
    if (id >= 298 && id <= 301) {
        a.layer = LAYER_LEATHER;
        a.leather = true;
        a.tint = rgb_of(e.equipment_rgba[slot] != 0u ? e.equipment_rgba[slot] : 0xA06540u);
    } else if (id >= 302 && id <= 305) a.layer = LAYER_CHAIN;
    else if (id >= 310 && id <= 313) a.layer = LAYER_DIAMOND;
    else if (id >= 314 && id <= 317) a.layer = LAYER_GOLD;
    if ((e.equipment_enchant_mask >> slot) & 1u) {
        a.tint = {a.tint.r * 0.88f + 0.09f, a.tint.g * 0.84f + 0.05f, a.tint.b * 0.88f + 0.12f};
    }
    return a;
}

/// Distance in pixels from the middle of the torso to its back, over chest armor if any.
float back_offset(const Entity& e) { return (e.equipment_id[3] >= 298 && e.equipment_id[3] <= 317) ? 3.0f : 2.0f; }

bool is_armor(int16_t id) { return id >= 298 && id <= 317; }

/// LayerBipedArmor + LayerHeldItem + LayerCustomHead on an already posed humanoid.
void push_equipment(Sink& s, const EntityModelInput& in, const HumanoidPose& p, bool thin_arms, ItemMeshRenderer* items, const BlockPalette* pal) {
    const Entity& e = *in.e;
    if (in.lod <= 1) {
        for (int slot = 1; slot <= 4; ++slot) {
            if (!is_armor(e.equipment_id[slot]) || (in.legs_only && slot >= 3)) continue;
            const ArmorLook a = armor_look(e, slot);
            const bool leggings = (slot == 2);
            const uint8_t v = leggings ? 32 : 0;  // *_layer_2 sits in the lower half of the texture
            const float g = leggings ? 0.5f : 1.0f;
            for (int pass = 0; pass < (a.leather && in.lod == 0 ? 2 : 1); ++pass) {
                const uint32_t layer = pass == 0 ? a.layer : static_cast<uint32_t>(LAYER_LEATHER_OVERLAY);
                const Rgb c = pass == 0 ? a.tint : Rgb{};
                const float grow = g + 0.02f * static_cast<float>(pass);
                auto put = [&](const ModelPart& part, Box b) {
                    b.v = static_cast<uint8_t>(b.v + v);
                    b.grow = grow;
                    s.box(part, b, layer, kFlagCutout, c);
                };
                if (slot == 4) put(p.head, {-4, -8, -4, 8, 8, 8, 0, 0});
                if (slot == 3 || slot == 2) put(p.body, {-4, 0, -2, 8, 12, 4, 16, 16});
                if (slot == 3) {
                    put(p.right_arm, {-3, -2, -2, 4, 12, 4, 40, 16});
                    put(p.left_arm, {-1, -2, -2, 4, 12, 4, 40, 16, 0.0f, true});
                }
                if (slot <= 2) {
                    put(p.right_leg, {-2, 0, -2, 4, 12, 4, 0, 16});
                    put(p.left_leg, {-2, 0, -2, 4, 12, 4, 0, 16, 0.0f, true});
                }
            }
        }
    }
    if (!items || in.legs_only || in.lod >= 2) return;

    const int16_t held = e.equipment_id[0];
    if (held > 0) {
        Mat4 m = s.attach(p.right_arm);
        m = mat4_mul(m, mat4_translate(thin_arms ? 0.0f : -kPx, 7.0f * kPx, kPx));
        if (e.using_item && is_sword(held)) {
            // 1.7 RenderPlayer turns the blade across the body while blocking
            m = mat4_mul(m, mat4_translate(0.05f, 0.0f, -0.1f));
            m = mat4_mul(m, mat4_rotate_axis_deg(-50.0f, 0.0f, 1.0f, 0.0f));
            m = mat4_mul(m, mat4_rotate_axis_deg(-10.0f, 1.0f, 0.0f, 0.0f));
            m = mat4_mul(m, mat4_rotate_axis_deg(-60.0f, 0.0f, 0.0f, 1.0f));
        }
        items->add(apply_display(m, third_person_display(held)), held,
                   held == 261 && e.using_item ? ItemTextureAtlas::drawn_bow_damage(e.equipment_damage[0], static_cast<float>(e.use_ticks)) : e.equipment_damage[0], {}, pal,
                   item_style(held, e.equipment_rgba[0], (e.equipment_enchant_mask & 1u) != 0u, in));
    }
    const int16_t hat = e.equipment_id[4];
    if (hat > 0 && !is_armor(hat)) {
        Mat4 m = s.attach(p.head);
        m = mat4_mul(m, mat4_translate(0.0f, -0.25f, 0.0f));
        m = mat4_mul(m, mat4_rotate_axis_deg(180.0f, 0.0f, 1.0f, 0.0f));
        m = mat4_mul(m, mat4_scale(0.625f, -0.625f, -0.625f));
        items->add(m, hat, e.equipment_damage[4], {}, pal, item_style(hat, e.equipment_rgba[4], ((e.equipment_enchant_mask >> 4) & 1u) != 0u, in));
    }
}

HumanoidAnim humanoid_anim(const EntityModelInput& in) {
    const Entity& e = *in.e;
    HumanoidAnim a;
    a.entity_id = e.id;
    a.age = in.age;
    a.limb_swing = in.limb_swing;
    a.limb_speed = in.limb_speed;
    a.head_yaw = std::remainder(in.head_yaw - in.body_yaw, 2.0f * kPi);
    a.head_pitch = e.pitch * kPi / 180.0f;
    a.swing = in.swing;
    a.sneak = in.sneak;
    a.sprint = in.sprint;
    a.hurt_time = in.hurt * 10.0f;
    a.climbing = in.climbing;
    const int16_t held = e.equipment_id[0];
    a.holding = held > 0;
    if (e.using_item) {
        a.blocking = is_sword(held);
        a.aiming_bow = (held == 261);
        a.eating = !a.blocking && !a.aiming_bow && held > 0;
    }
    return a;
}

void push_player(const EntityModelInput& in, std::vector<EntityPartGPU>& out, ItemMeshRenderer* items, const BlockPalette* pal) {
    Sink s(out, in, kPlayerScale);
    const HumanoidPose p = humanoid_pose(humanoid_anim(in), in.fresh_moves);
    const Entity& e = *in.e;
    const uint8_t aw = in.slim ? 3 : 4;
    const float rx = in.slim ? -2.0f : -3.0f;
    if (!e.invisible) {
        const uint32_t skin = in.skin_layer;
        s.box(p.right_leg, {-2, 0, -2, 4, 12, 4, 0, 16}, skin);
        s.box(p.left_leg, {-2, 0, -2, 4, 12, 4, 16, 48}, skin);
        s.box(p.body, {-4, 0, -2, 8, 12, 4, 16, 16}, skin);
        const bool outer = in.lod == 0;
        const bool legs_armored = is_armor(e.equipment_id[2]), chest_armored = is_armor(e.equipment_id[3]);
        if (outer && !legs_armored) {
            s.box(p.right_leg, {-2, 0, -2, 4, 12, 4, 0, 32, 0.25f}, skin, kFlagCutout);
            s.box(p.left_leg, {-2, 0, -2, 4, 12, 4, 0, 48, 0.25f}, skin, kFlagCutout);
        }
        if (outer && !chest_armored) s.box(p.body, {-4, 0, -2, 8, 12, 4, 16, 32, 0.25f}, skin, kFlagCutout);
        if (!in.legs_only) {
            s.box(p.head, {-4, -8, -4, 8, 8, 8, 0, 0}, skin);
            s.box(p.right_arm, {rx, -2, -2, aw, 12, 4, 40, 16}, skin);
            s.box(p.left_arm, {-1, -2, -2, aw, 12, 4, 32, 48}, skin);
            if (in.lod <= 1 && !is_armor(e.equipment_id[4])) s.box(p.head, {-4, -8, -4, 8, 8, 8, 32, 0, 0.5f}, skin, kFlagCutout);
            if (outer) {
                if (!chest_armored) {
                    s.box(p.right_arm, {rx, -2, -2, aw, 12, 4, 40, 32, 0.25f}, skin, kFlagCutout);
                    s.box(p.left_arm, {-1, -2, -2, aw, 12, 4, 48, 48, 0.25f}, skin, kFlagCutout);
                }
            }
        }
    }
    if (in.cape_layer != 0u && in.lod <= 1 && !in.legs_only && !e.invisible) {
        // Four strips that bend a little more each, hanging from the top of the back
        ModelPart strip = p.body;
        const float z = back_offset(e) + 0.1f;
        const float c = std::cos(p.body.rx), sn = std::sin(p.body.rx);
        strip.ty += -z * sn;
        strip.tz += z * c;
        const float flutter = 0.02f + 0.05f * in.limb_speed;
        for (int i = 0; i < 4; ++i) {
            const float k = static_cast<float>(i);
            strip.rx = p.cape_pitch * (0.82f + 0.12f * k) + std::sin(in.age * 0.16f - k * 0.75f + static_cast<float>(e.id)) * flutter;
            Box b{-5, 0, 0, 10, 4, 1, 0, static_cast<uint8_t>(i * 4)};
            // Turned around: the design faces backward
            ModelPart back = strip;
            back.ry += kPi;
            back.rx = -strip.rx;
            b.z = -1;
            s.box(back, b, in.cape_layer);
            const float cr = std::cos(strip.rx), sr = std::sin(strip.rx);
            strip.ty += 4.0f * cr;
            strip.tz += 4.0f * sr * std::cos(p.body.ry);
            strip.tx += 4.0f * sr * std::sin(p.body.ry);
        }
    }
    push_equipment(s, in, p, in.slim, items, pal);
}

void push_zombie_like(const EntityModelInput& in, std::vector<EntityPartGPU>& out, ItemMeshRenderer* items, const BlockPalette* pal,
                      uint32_t layer, bool thin, bool arms_out, float scale) {
    Sink s(out, in, scale);
    HumanoidAnim a = humanoid_anim(in);
    a.sneak = a.sprint = 0.0f;
    HumanoidPose p = vanilla_humanoid_pose(a);
    if (arms_out) {
        // ModelZombie: both arms stretched forward
        const float f = std::sin(in.swing * kPi), f1 = std::sin((1.0f - (1.0f - in.swing) * (1.0f - in.swing)) * kPi);
        const float iz = std::cos(in.age * 0.09f) * 0.05f + 0.05f, ix = std::sin(in.age * 0.067f) * 0.05f;
        p.right_arm = {-5, 2, 0, -kPi * 0.5f - f * 1.2f + f1 * 0.4f + ix, -(0.1f - f * 0.6f), iz};
        p.left_arm = {5, 2, 0, -kPi * 0.5f - f * 1.2f + f1 * 0.4f - ix, 0.1f - f * 0.6f, -iz};
    }
    s.box(p.head, {-4, -8, -4, 8, 8, 8, 0, 0}, layer);
    s.box(p.body, {-4, 0, -2, 8, 12, 4, 16, 16}, layer, thin ? kFlagCutout : 0u);
    if (thin) {
        p.right_leg.tx = -2.0f;
        p.left_leg.tx = 2.0f;
        s.box(p.right_arm, {-1, -2, -1, 2, 12, 2, 40, 16}, layer);
        s.box(p.left_arm, {-1, -2, -1, 2, 12, 2, 40, 16, 0.0f, true}, layer);
        s.box(p.right_leg, {-1, 0, -1, 2, 12, 2, 0, 16}, layer);
        s.box(p.left_leg, {-1, 0, -1, 2, 12, 2, 0, 16, 0.0f, true}, layer);
    } else {
        s.box(p.right_arm, {-3, -2, -2, 4, 12, 4, 40, 16}, layer);
        s.box(p.left_arm, {-1, -2, -2, 4, 12, 4, 40, 16, 0.0f, true}, layer);
        s.box(p.right_leg, {-2, 0, -2, 4, 12, 4, 0, 16}, layer);
        s.box(p.left_leg, {-2, 0, -2, 4, 12, 4, 0, 16, 0.0f, true}, layer);
    }
    push_equipment(s, in, p, thin, items, pal);
}

void push_armor_stand(const EntityModelInput& in, std::vector<EntityPartGPU>& out, ItemMeshRenderer* items, const BlockPalette* pal) {
    const Entity& e = *in.e;
    Sink s(out, in, e.armor_stand_small ? 0.5f : 1.0f);
    constexpr float kDeg = kPi / 180.0f;
    auto posed = [&](float tx, float ty, int i) {
        return ModelPart{tx, ty, 0.0f, e.stand_pose[i][0] * kDeg, e.stand_pose[i][1] * kDeg, e.stand_pose[i][2] * kDeg};
    };
    HumanoidPose p;
    p.head = posed(0, 0, 0);
    p.body = posed(0, 0, 1);
    p.left_arm = posed(5, 2, 2);
    p.right_arm = posed(-5, 2, 3);
    p.left_leg = posed(1.9f, 12, 4);
    p.right_leg = posed(-1.9f, 12, 5);
    if (!e.invisible) {
        s.box(p.head, {-1, -7, -1, 2, 7, 2, 0, 0}, LAYER_STAND);
        s.box(p.body, {-6, 0, -1.5f, 12, 3, 3, 0, 26}, LAYER_STAND);
        s.box(p.body, {-3, 3, -1, 2, 7, 2, 16, 0}, LAYER_STAND);
        s.box(p.body, {1, 3, -1, 2, 7, 2, 48, 16}, LAYER_STAND);
        s.box(p.body, {-4, 10, -1, 8, 2, 2, 0, 48}, LAYER_STAND);
        s.box(p.right_leg, {-1, 0, -1, 2, 11, 2, 8, 0}, LAYER_STAND);
        s.box(p.left_leg, {-1, 0, -1, 2, 11, 2, 40, 16, 0.0f, true}, LAYER_STAND);
        if (e.stand_arms) {
            s.box(p.right_arm, {-2, -2, -1, 2, 12, 2, 24, 0}, LAYER_STAND);
            s.box(p.left_arm, {0, -2, -1, 2, 12, 2, 32, 16, 0.0f, true}, LAYER_STAND);
        }
        if (!e.stand_no_base) s.box(ModelPart{0, 12, 0, 0, -in.body_yaw, 0}, {-6, 11, -6, 12, 1, 12, 0, 32}, LAYER_STAND);
    }
    push_equipment(s, in, p, false, items, pal);
}

/// Pigs, cows and sheep share ModelQuadruped's legs.
void push_farm_animal(const EntityModelInput& in, std::vector<EntityPartGPU>& out, uint8_t type) {
    const Entity& e = *in.e;
    const bool pig = type == 90, sheep = type == 91;
    Sink s(out, in, e.baby ? 0.5f : 1.0f);
    const uint32_t layer = pig ? LAYER_PIG : sheep ? LAYER_SHEEP : LAYER_COW;
    const float hy = std::remainder(in.head_yaw - in.body_yaw, 2.0f * kPi), hp = e.pitch * kPi / 180.0f;
    const uint8_t leg_h = pig ? 6 : 12;
    const float leg_y = 24.0f - static_cast<float>(leg_h);
    const float a = std::cos(in.limb_swing * 0.6662f) * 1.4f * in.limb_speed;
    const float lx = (!pig && !sheep) ? 4.0f : 3.0f, front_z = (!pig && !sheep) ? -6.0f : -5.0f;
    const ModelPart legs[4] = {{-lx, leg_y, 7, a}, {lx, leg_y, 7, -a}, {-lx, leg_y, front_z, -a}, {lx, leg_y, front_z, a}};
    for (const ModelPart& l : legs) s.box(l, {-2, 0, -2, 4, leg_h, 4, 0, 16}, layer);
    if (pig) {
        const ModelPart head{0, 12, -6, hp, hy, 0}, body{0, 11, 2, kPi * 0.5f};
        s.box(head, {-4, -4, -8, 8, 8, 8, 0, 0}, layer);
        s.box(head, {-2, 0, -9, 4, 3, 1, 16, 16}, layer);
        s.box(body, {-5, -10, -7, 10, 16, 8, 28, 8}, layer);
    } else if (sheep) {
        const ModelPart head{0, 6, -8, hp, hy, 0}, body{0, 5, 2, kPi * 0.5f};
        s.box(head, {-3, -4, -6, 6, 6, 8, 0, 0}, layer);
        s.box(body, {-4, -10, -7, 8, 16, 6, 28, 8}, layer);
        if (!e.sheared) {
            constexpr uint32_t kWool[16] = {0xFFFFFF, 0xD87F33, 0xB24CD8, 0x6699D8, 0xE5E533, 0x7FCC19, 0xF27FA5, 0x4C4C4C,
                                            0x999999, 0x4C7F99, 0x7F3FB2, 0x334CB2, 0x664C33, 0x667F33, 0x993333, 0x191919};
            const Rgb c = rgb_of(kWool[e.wool_color & 15u]);
            s.box(head, {-3, -4, -4, 6, 6, 6, 0, 0, 0.6f}, LAYER_FUR, kFlagCutout, c);
            s.box(body, {-4, -10, -7, 8, 16, 6, 28, 8, 1.75f}, LAYER_FUR, kFlagCutout, c);
            for (const ModelPart& l : legs) s.box(l, {-2, 0, -2, 4, 6, 4, 0, 16, 0.5f}, LAYER_FUR, kFlagCutout, c);
        }
    } else {
        const ModelPart head{0, 4, -8, hp, hy, 0}, body{0, 5, 2, kPi * 0.5f};
        s.box(head, {-4, -4, -6, 8, 8, 6, 0, 0}, layer);
        s.box(head, {-5, -5, -4, 1, 3, 1, 22, 0}, layer);
        s.box(head, {4, -5, -4, 1, 3, 1, 22, 0}, layer);
        s.box(body, {-6, -10, -7, 12, 18, 10, 18, 4}, layer);
        s.box(body, {-2, 2, -8, 4, 6, 1, 52, 0}, layer);
    }
}

void push_other_mob(const EntityModelInput& in, std::vector<EntityPartGPU>& out, ItemMeshRenderer* items, const BlockPalette* pal) {
    const Entity& e = *in.e;
    const float hy = std::remainder(in.head_yaw - in.body_yaw, 2.0f * kPi), hp = e.pitch * kPi / 180.0f;
    const float ls = in.limb_swing * 0.6662f, amt = in.limb_speed;
    const float c0 = std::cos(ls) * 1.4f * amt;
    const float baby = e.baby ? 0.5f : 1.0f;
    switch (e.mob_type) {
        case 50: {  // Creeper
            Sink s(out, in, 1.0f);
            s.box(ModelPart{0, 6, 0, hp, hy, 0}, {-4, -8, -4, 8, 8, 8, 0, 0}, LAYER_CREEPER);
            s.box(ModelPart{0, 6, 0}, {-4, 0, -2, 8, 12, 4, 16, 16}, LAYER_CREEPER);
            for (const ModelPart& l : {ModelPart{-2, 18, 4, c0}, ModelPart{2, 18, 4, -c0}, ModelPart{-2, 18, -4, -c0}, ModelPart{2, 18, -4, c0}}) {
                s.box(l, {-2, 0, -2, 4, 6, 4, 0, 16}, LAYER_CREEPER);
            }
            return;
        }
        case 51: push_zombie_like(in, out, items, pal, LAYER_SKELETON, true, true, e.height > 2.0f ? 1.2f : 1.0f); return;
        case 52:
        case 59: {  // Spiders
            Sink s(out, in, e.mob_type == 59 ? 0.7f : 1.0f);
            s.box(ModelPart{0, 15, -3, hp, hy, 0}, {-4, -4, -8, 8, 8, 8, 32, 4}, LAYER_SPIDER);
            s.box(ModelPart{0, 15, 0}, {-3, -3, -3, 6, 6, 6, 0, 0}, LAYER_SPIDER);
            s.box(ModelPart{0, 15, 9}, {-5, -4, -6, 10, 8, 12, 0, 12}, LAYER_SPIDER);
            constexpr float q = kPi / 4.0f, w = kPi / 8.0f;
            constexpr float kPhase[4] = {0.0f, kPi, kPi * 0.5f, kPi * 1.5f};
            constexpr float kRz[4] = {q, q * 0.74f, q * 0.74f, q}, kRy[4] = {2.0f * w, w, -w, -2.0f * w};
            for (int i = 0; i < 4; ++i) {
                const float turn = -std::cos(ls * 2.0f + kPhase[i]) * 0.4f * amt, lift = std::fabs(std::sin(ls + kPhase[i]) * 0.4f) * amt;
                const float z = 2.0f - static_cast<float>(i);
                s.box(ModelPart{-4, 15, z, 0, kRy[i] + turn, -kRz[i] + lift}, {-15, -1, -1, 16, 2, 2, 18, 0}, LAYER_SPIDER);
                s.box(ModelPart{4, 15, z, 0, -kRy[i] - turn, kRz[i] - lift}, {-1, -1, -1, 16, 2, 2, 18, 0}, LAYER_SPIDER);
            }
            return;
        }
        case 55:
        case 62: {  // Slime, magma cube
            Sink s(out, in, std::max(1.0f, e.height / 0.51f));
            const bool magma = e.mob_type == 62;
            const ModelPart o{};
            if (magma) {
                for (int i = 0; i < 8; ++i) {
                    const uint8_t u = i == 2 ? 24 : i == 3 ? 24 : 0, v = i == 2 ? 10 : i == 3 ? 19 : static_cast<uint8_t>(i);
                    s.box(o, {-4, static_cast<float>(16 + i), -4, 8, 1, 8, u, v}, LAYER_MAGMA);
                }
                return;
            }
            s.box(o, {-4, 16, -4, 8, 8, 8, 0, 0}, LAYER_SLIME);
            s.box(o, {-3.25f, 18, -4.2f, 2, 2, 2, 32, 0}, LAYER_SLIME);
            s.box(o, {1.25f, 18, -4.2f, 2, 2, 2, 32, 4}, LAYER_SLIME);
            s.box(o, {0, 21, -4.2f, 1, 1, 1, 32, 8}, LAYER_SLIME);
            return;
        }
        case 57: push_zombie_like(in, out, items, pal, LAYER_PIGMAN, false, true, baby); return;
        case 58: {  // Enderman
            Sink s(out, in, 1.0f);
            const float ax = std::clamp(std::cos(ls + kPi) * amt * 0.5f, -0.4f, 0.4f), lx = std::clamp(c0 * 0.5f, -0.4f, 0.4f);
            const float iz = std::cos(in.age * 0.09f) * 0.05f + 0.05f;
            s.box(ModelPart{0, -13, 0, hp, hy, 0}, {-4, -8, -4, 8, 8, 8, 0, 0}, LAYER_ENDERMAN);
            s.box(ModelPart{0, -14, 0}, {-4, 0, -2, 8, 12, 4, 32, 16}, LAYER_ENDERMAN);
            s.box(ModelPart{-5, -12, 0, ax, 0, iz}, {-1, -2, -1, 2, 30, 2, 56, 0}, LAYER_ENDERMAN);
            s.box(ModelPart{5, -12, 0, -ax, 0, -iz}, {-1, -2, -1, 2, 30, 2, 56, 0, 0.0f, true}, LAYER_ENDERMAN);
            s.box(ModelPart{-2, -2, 0, lx}, {-1, 0, -1, 2, 30, 2, 56, 0}, LAYER_ENDERMAN);
            s.box(ModelPart{2, -2, 0, -lx}, {-1, 0, -1, 2, 30, 2, 56, 0, 0.0f, true}, LAYER_ENDERMAN);
            return;
        }
        case 93: {  // Chicken
            Sink s(out, in, baby);
            const ModelPart head{0, 15, -4, hp, hy, 0}, body{0, 16, 0, kPi * 0.5f};
            s.box(head, {-2, -6, -2, 4, 6, 3, 0, 0}, LAYER_CHICKEN);
            s.box(head, {-2, -4, -4, 4, 2, 2, 14, 0}, LAYER_CHICKEN);
            s.box(head, {-1, -2, -3, 2, 2, 2, 14, 4}, LAYER_CHICKEN);
            s.box(body, {-3, -4, -3, 6, 8, 6, 0, 9}, LAYER_CHICKEN);
            s.box(ModelPart{-2, 19, 1, c0}, {-1, 0, -3, 3, 5, 3, 26, 0}, LAYER_CHICKEN, kFlagCutout);
            s.box(ModelPart{1, 19, 1, -c0}, {-1, 0, -3, 3, 5, 3, 26, 0}, LAYER_CHICKEN, kFlagCutout);
            const float flap = e.on_ground ? 0.0f : std::sin(in.age * 1.6f) + 1.0f;
            s.box(ModelPart{-4, 13, 0, 0, 0, flap}, {0, 0, -3, 1, 4, 6, 24, 13}, LAYER_CHICKEN);
            s.box(ModelPart{4, 13, 0, 0, 0, -flap}, {-1, 0, -3, 1, 4, 6, 24, 13}, LAYER_CHICKEN);
            return;
        }
        case 95: {  // Wolf
            Sink s(out, in, baby);
            const ModelPart head{-1, 13.5f, -7, hp, hy, 0};
            s.box(head, {-3, -3, -2, 6, 6, 4, 0, 0}, LAYER_WOLF);
            s.box(head, {-3, -5, 0, 2, 2, 1, 16, 14}, LAYER_WOLF);
            s.box(head, {1, -5, 0, 2, 2, 1, 16, 14}, LAYER_WOLF);
            s.box(head, {-1.5f, 0, -5, 3, 3, 4, 0, 10}, LAYER_WOLF);
            s.box(ModelPart{0, 14, 2, kPi * 0.5f}, {-4, -2, -3, 6, 9, 6, 18, 14}, LAYER_WOLF);
            s.box(ModelPart{-1, 14, -3, kPi * 0.5f}, {-4, -3, -3, 8, 6, 7, 21, 0}, LAYER_WOLF);
            s.box(ModelPart{-1, 12, 8, kPi / 5.0f, c0}, {-1, 0, -1, 2, 8, 2, 9, 18}, LAYER_WOLF);
            for (const ModelPart& l : {ModelPart{-2.5f, 16, 7, c0}, ModelPart{0.5f, 16, 7, -c0}, ModelPart{-2.5f, 16, -4, -c0}, ModelPart{0.5f, 16, -4, c0}}) {
                s.box(l, {-1, 0, -1, 2, 8, 2, 0, 18}, LAYER_WOLF);
            }
            return;
        }
        case 99: {  // Iron golem
            Sink s(out, in, 1.0f);
            auto tri = [](float a, float b) { return (std::fabs(std::fmod(a, b) - b * 0.5f) - b * 0.25f) / (b * 0.25f); };
            const float t = tri(in.limb_swing, 13.0f);
            const ModelPart head{0, -7, -2, hp, hy, 0}, body{0, -7, 0};
            auto big = [&](const ModelPart& p, const Box& b) { s.box(p, b, LAYER_GOLEM, 0u, {}, true); };
            big(head, {-4, -12, -5.5f, 8, 10, 8, 0, 0});
            big(head, {-1, -5, -7.5f, 2, 4, 2, 24, 0});
            big(body, {-9, -2, -6, 18, 12, 11, 0, 40});
            big(body, {-4.5f, 10, -3, 9, 5, 6, 0, 70, 0.5f});
            const float punch = std::sin(in.swing * kPi) * -2.0f;
            big(ModelPart{0, -7, 0, punch + (-0.2f + 1.5f * t) * amt}, {-13, -2.5f, -3, 4, 30, 6, 60, 21});
            big(ModelPart{0, -7, 0, punch + (-0.2f - 1.5f * t) * amt}, {9, -2.5f, -3, 4, 30, 6, 60, 58});
            big(ModelPart{-4, 11, 0, -1.5f * t * amt}, {-3.5f, -3, -3, 6, 16, 5, 37, 0});
            big(ModelPart{5, 11, 0, 1.5f * t * amt}, {-3.5f, -3, -3, 6, 16, 5, 60, 0, 0.0f, true});
            return;
        }
        case 66:
        case 120: {  // Witch, villager
            Sink s(out, in, baby * 0.9375f);
            constexpr uint32_t kJobs[5] = {LAYER_FARMER, LAYER_LIBRARIAN, LAYER_PRIEST, LAYER_SMITH, LAYER_FARMER};
            const uint32_t layer = e.mob_type == 66 ? static_cast<uint32_t>(LAYER_PRIEST) : kJobs[e.profession % 5u];
            const ModelPart head{0, 0, 0, hp, hy, 0};
            s.box(head, {-4, -10, -4, 8, 10, 8, 0, 0}, layer);
            s.box(head, {-1, -3, -6, 2, 4, 2, 24, 0}, layer);
            s.box(ModelPart{}, {-4, 0, -3, 8, 12, 6, 16, 20}, layer);
            s.box(ModelPart{}, {-4, 0, -3, 8, 18, 6, 0, 38, 0.5f}, layer, kFlagCutout);
            const ModelPart arms{0, 3, -1, -0.75f};
            s.box(arms, {-8, -2, -2, 4, 8, 4, 44, 22}, layer);
            s.box(arms, {4, -2, -2, 4, 8, 4, 44, 22}, layer);
            s.box(arms, {-4, 2, -2, 8, 4, 4, 40, 38}, layer);
            s.box(ModelPart{-2, 12, 0, c0 * 0.5f}, {-2, 0, -2, 4, 12, 4, 0, 22}, layer);
            s.box(ModelPart{2, 12, 0, -c0 * 0.5f}, {-2, 0, -2, 4, 12, 4, 0, 22, 0.0f, true}, layer);
            return;
        }
        case 90:
        case 91:
        case 92:
        case 96: push_farm_animal(in, out, e.mob_type); return;
        case 100: {  // Horse: a slimmer cow until its own texture layout is supported
            push_farm_animal(in, out, 92);
            return;
        }
        default: push_zombie_like(in, out, items, pal, LAYER_ZOMBIE, false, true, baby); return;
    }
}

/// Boats, minecarts, primed TNT, falling blocks, item frames, arrows and thrown items.
void push_object(const EntityModelInput& in, std::vector<EntityPartGPU>& out, ItemMeshRenderer* items, const BlockPalette* pal) {
    const Entity& e = *in.e;
    const ItemMeshRenderer::Style plain = item_style(0, 0u, false, in);
    auto cube = [&](int16_t id, int16_t damage, float size, float y) {
        if (!items) return;
        items->add(mat4_mul(mat4_translate(in.pos.x, in.pos.y + y, in.pos.z), mat4_scale(size, size, size)), id, damage, {}, pal,
                   item_style(id, 0u, false, in));
    };
    if (e.kind == Entity::Kind::PROJECTILE && e.mob_type == 60) {
        // RenderArrow points the model along the flight path
        EntityModelInput dir = in;
        dir.body_yaw = -e.yaw * kPi / 180.0f;
        Sink s(out, dir, 0.9f);
        const PartXform x{{0, 0, 0}, pitch_quat(-e.pitch * kPi / 180.0f)};
        s.box(x, {-0.4f, -0.4f, -6, 1, 1, 12, 0, 0, -0.1f}, LAYER_WHITE, kFlagSolidTint, {0.55f, 0.42f, 0.26f});
        s.box(x, {-0.75f, -0.75f, -8, 2, 2, 2, 0, 0, -0.25f}, LAYER_WHITE, kFlagSolidTint, {0.62f, 0.62f, 0.64f});
        s.box(x, {-1, -0.1f, 5, 2, 1, 3, 0, 0, -0.35f}, LAYER_WHITE, kFlagSolidTint, {0.92f, 0.92f, 0.92f});
        s.box(x, {-0.1f, -1, 5, 1, 2, 3, 0, 0, -0.35f}, LAYER_WHITE, kFlagSolidTint, {0.92f, 0.92f, 0.92f});
        return;
    }
    if (e.kind == Entity::Kind::PROJECTILE || (e.kind == Entity::Kind::OTHER && !e.pickable)) {
        int16_t id = 0;
        switch (e.mob_type) {
            case 61: id = 332; break;
            case 62: id = 344; break;
            case 63: case 64: case 66: id = 385; break;
            case 65: id = 368; break;
            case 72: id = 381; break;
            case 73: id = 373; break;
            case 75: id = 384; break;
            case 76: id = 401; break;
            default: break;
        }
        if (id == 0 || !items) return;
        // RenderSnowball: a flat icon that always faces the camera
        Mat4 m = mat4_translate(in.pos.x, in.pos.y, in.pos.z);
        m = mat4_mul(m, Sink::rot(-in.head_yaw, 0, 1, 0));
        m = mat4_mul(m, mat4_scale(0.5f, 0.5f, 0.5f));
        items->add(m, id, static_cast<int16_t>(e.object_data), {}, pal, plain);
        return;
    }
    if (e.kind != Entity::Kind::OTHER) return;
    switch (e.mob_type) {
        case 50: cube(46, 0, 0.98f, 0.49f); return;
        case 70: cube(static_cast<int16_t>(e.object_data & 0xFFF), static_cast<int16_t>((e.object_data >> 12) & 15), 0.98f, 0.49f); return;
        case 71: {
            const float yaw = static_cast<float>(e.object_data & 3) * kPi * 0.5f;
            EntityModelInput wall = in;
            wall.body_yaw = yaw;
            wall.pos.y += e.height * 0.5f;
            Sink s(out, wall, 1.0f);
            const PartXform x{};
            s.box(x, {-6, -6, -0.5f, 12, 12, 1, 0, 0}, LAYER_WHITE, kFlagSolidTint, {0.58f, 0.44f, 0.30f});
            s.box(x, {-5, -5, -0.7f, 10, 10, 1, 0, 0}, LAYER_WHITE, kFlagSolidTint, {0.72f, 0.56f, 0.40f});
            if (items && e.equipment_id[0] > 0) {
                Mat4 m = mat4_translate(wall.pos.x, wall.pos.y, wall.pos.z);
                m = mat4_mul(m, Sink::rot(-yaw, 0, 1, 0));
                m = mat4_mul(m, mat4_translate(0.0f, 0.0f, 0.075f));
                m = mat4_mul(m, mat4_rotate_axis_deg(static_cast<float>(e.frame_rotation) * -45.0f, 0.0f, 0.0f, 1.0f));
                const float k = ItemMeshRenderer::is_block_model(e.equipment_id[0]) ? 0.25f : 0.5f;
                items->add(mat4_mul(m, mat4_scale(k, k, k)), e.equipment_id[0], e.equipment_damage[0], {}, pal,
                           item_style(e.equipment_id[0], e.equipment_rgba[0], (e.equipment_enchant_mask & 1u) != 0u, in));
            }
            return;
        }
        case 1:
        case 10: {
            const bool boat = e.mob_type == 1;
            EntityModelInput veh = in;
            veh.body_yaw = (e.yaw + (boat ? 0.0f : 90.0f)) * kPi / 180.0f;
            veh.pos.y += 0.375f - 1.5f;
            Sink s(out, veh, 1.0f);
            const uint32_t layer = boat ? LAYER_BOAT : LAYER_MINECART;
            if (boat) {
                s.box(ModelPart{0, 4, 0, kPi * 0.5f}, {-12, -8, -3, 24, 16, 4, 0, 8}, layer);
                const Box side{-10, -7, -1, 20, 6, 2, 0, 0};
                s.box(ModelPart{-11, 4, 0, 0, kPi * 1.5f}, side, layer);
                s.box(ModelPart{11, 4, 0, 0, kPi * 0.5f}, side, layer);
                s.box(ModelPart{0, 4, -7, 0, kPi}, side, layer);
                s.box(ModelPart{0, 4, 7}, side, layer);
            } else {
                s.box(ModelPart{0, 4, 0, kPi * 0.5f}, {-10, -8, -1, 20, 16, 2, 0, 10}, layer);
                const Box side{-8, -9, -1, 16, 8, 2, 0, 0};
                s.box(ModelPart{-9, 4, 0, 0, kPi * 1.5f}, side, layer);
                s.box(ModelPart{9, 4, 0, 0, kPi * 0.5f}, side, layer);
                s.box(ModelPart{0, 4, -7, 0, kPi}, side, layer);
                s.box(ModelPart{0, 4, 7}, side, layer);
            }
            return;
        }
        case 51: {  // Ender crystal
            EntityModelInput spin = in;
            spin.body_yaw = in.age * 0.05f;
            spin.pos.y += 1.0f + std::sin(in.age * 0.2f) * 0.1f;
            Sink s(out, spin, 1.0f);
            const PartXform x{{0, 0, 0}, pitch_quat(0.7f) * Quat{0.0f, 0.0f, 0.3429f, 0.9394f}};
            s.box(x, {-5, -5, -5, 10, 10, 10, 0, 0}, LAYER_WHITE, kFlagSolidTint, {0.86f, 0.72f, 0.94f});
            return;
        }
        default: return;
    }
}

}  // namespace

void push_entity_model(const EntityModelInput& in, std::vector<EntityPartGPU>& out, ItemMeshRenderer* items, const BlockPalette* pal) {
    switch (in.e->kind) {
        case Entity::Kind::PLAYER: push_player(in, out, items, pal); return;
        case Entity::Kind::ARMOR_STAND: push_armor_stand(in, out, items, pal); return;
        case Entity::Kind::MOB: push_other_mob(in, out, items, pal); return;
        default: push_object(in, out, items, pal); return;
    }
}

Mat4 first_person_item_transform(int16_t id) {
    if (ItemMeshRenderer::is_block_model(id)) return apply_display(mat4_scale(1, 1, 1), {0, 0, 0, 0, 0, 0, 1.0f});
    if (id == 346 || id == 398) return apply_display(mat4_scale(1, 1, 1), {0, 45, 25, 0, 4, 2, 1.7f});
    return apply_display(mat4_scale(1, 1, 1), {0, -135, 25, 0, 4, 2, 1.7f});
}

std::vector<uint8_t> load_entity_textures(const std::string& pack_dir, const std::string& jar_path) {
    struct Source {
        uint32_t layer;
        const char* path;
        uint32_t y;  // in kEntityTexSize pixels
    };
    constexpr Source kSources[] = {
        {LAYER_STEVE, "entity/steve", 0}, {LAYER_ALEX, "entity/alex", 0}, {LAYER_PIGMAN, "entity/zombie_pigman", 0},
        {LAYER_STAND, "entity/armorstand/wood", 0}, {LAYER_ZOMBIE, "entity/zombie/zombie", 0},
        {LAYER_SKELETON, "entity/skeleton/skeleton", 0}, {LAYER_CREEPER, "entity/creeper/creeper", 0},
        {LAYER_FARMER, "entity/villager/farmer", 0}, {LAYER_LIBRARIAN, "entity/villager/librarian", 0},
        {LAYER_PRIEST, "entity/villager/priest", 0}, {LAYER_SMITH, "entity/villager/smith", 0},
        {LAYER_DIAMOND, "models/armor/diamond_layer_1", 0}, {LAYER_DIAMOND, "models/armor/diamond_layer_2", 64},
        {LAYER_IRON, "models/armor/iron_layer_1", 0}, {LAYER_IRON, "models/armor/iron_layer_2", 64},
        {LAYER_GOLD, "models/armor/gold_layer_1", 0}, {LAYER_GOLD, "models/armor/gold_layer_2", 64},
        {LAYER_CHAIN, "models/armor/chainmail_layer_1", 0}, {LAYER_CHAIN, "models/armor/chainmail_layer_2", 64},
        {LAYER_LEATHER, "models/armor/leather_layer_1", 0}, {LAYER_LEATHER, "models/armor/leather_layer_2", 64},
        {LAYER_LEATHER_OVERLAY, "models/armor/leather_layer_1_overlay", 0}, {LAYER_LEATHER_OVERLAY, "models/armor/leather_layer_2_overlay", 64},
        {LAYER_COW, "entity/cow/cow", 0}, {LAYER_PIG, "entity/pig/pig", 0}, {LAYER_SHEEP, "entity/sheep/sheep", 0},
        {LAYER_FUR, "entity/sheep/sheep_fur", 0}, {LAYER_CHICKEN, "entity/chicken", 0}, {LAYER_WOLF, "entity/wolf/wolf", 0},
        {LAYER_SPIDER, "entity/spider/spider", 0}, {LAYER_ENDERMAN, "entity/enderman/enderman", 0},
        {LAYER_SLIME, "entity/slime/slime", 0}, {LAYER_MAGMA, "entity/slime/magmacube", 0}, {LAYER_GOLEM, "entity/iron_golem", 0},
        {LAYER_BOAT, "entity/boat", 0}, {LAYER_MINECART, "entity/minecart", 0},
    };
    constexpr size_t kLayerBytes = static_cast<size_t>(kEntityTexSize) * kEntityTexSize * 4u;
    std::vector<uint8_t> px(kLayerBytes * LAYER_DYNAMIC, 0u);

    std::vector<std::string> archives;
    if (!pack_dir.empty()) archives.push_back(pack_dir + "/Faithful 32x - 1.8.9.zip");
    if (!jar_path.empty()) archives.push_back(jar_path);
    const uint64_t key = fingerprint_files(fnv1a_str("SS_ENTITY_TEX_V1", 14695981039346656037ULL), archives);
    const std::string cache = cache_dir_path() + "/entity_tex_v1.bin";
    std::vector<uint8_t> blob;
    if (read_cache_file(cache, blob) && blob.size() == px.size() + sizeof(key) && std::memcmp(blob.data(), &key, sizeof(key)) == 0) {
        std::memcpy(px.data(), blob.data() + sizeof(key), px.size());
        return px;
    }

    std::vector<ZipArchive> zips;
    for (const std::string& a : archives) {
        ZipArchive z;
        if (z.open(a)) zips.push_back(std::move(z));
    }
    for (const Source& src : kSources) {
        uint8_t* layer = px.data() + kLayerBytes * src.layer;
        std::vector<uint8_t> png, rgba;
        uint32_t w = 0, h = 0;
        bool ok = false;
        for (const ZipArchive& z : zips) {
            if ((ok = z.read_file(std::string("assets/minecraft/textures/") + src.path + ".png", png) &&
                      decode_png_rgba(png.data(), png.size(), w, h, rgba))) break;
        }
        const uint32_t rows = std::min(kEntityTexSize - src.y, ok ? h * kEntityTexSize / w : kEntityTexSize);
        for (uint32_t y = 0; y < rows; ++y) {
            for (uint32_t x = 0; x < kEntityTexSize; ++x) {
                uint8_t* d = layer + (static_cast<size_t>(src.y + y) * kEntityTexSize + x) * 4u;
                if (!ok) {
                    d[0] = d[1] = d[2] = 160u;
                    d[3] = 255u;
                    continue;
                }
                std::memcpy(d, &rgba[(static_cast<size_t>(y * w / kEntityTexSize) * w + x * w / kEntityTexSize) * 4u], 4u);
            }
        }
    }
    for (const uint32_t l : {LAYER_WHITE, LAYER_EMISSIVE}) std::memset(px.data() + kLayerBytes * l, 0xFF, kLayerBytes);
    if (!zips.empty()) {
        blob.resize(sizeof(key) + px.size());
        std::memcpy(blob.data(), &key, sizeof(key));
        std::memcpy(blob.data() + sizeof(key), px.data(), px.size());
        atomic_write_file(cache, blob.data(), blob.size());
    }
    return px;
}

}  // namespace ss
