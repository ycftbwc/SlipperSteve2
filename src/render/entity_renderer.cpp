#include "render/entity_renderer.hpp"
#include "core/disk_cache.hpp"
#include "game/combat.hpp"
#include "game/inventory.hpp"
#include "render/gl_loader.hpp"
#include "render/shader_cache.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace ss {

namespace {

constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;
constexpr float kPx = 0.0625f * 0.9375f;  // Standard MC player scale (15/16 of 1/16 block)

// Flags in upper 4 bits of EntityPartGPU::color_flags
constexpr uint32_t kFlagCutout = 1u << 0;
constexpr uint32_t kFlagMirrorX = 1u << 1;
constexpr uint32_t kFlagSolidTint = 1u << 2;

// SS2S v1 skin layer indices
constexpr uint32_t kLayerSteve = 0;
constexpr uint32_t kLayerAlex = 1;
constexpr uint32_t kLayerAri = 2;
constexpr uint32_t kLayerKai = 3;
constexpr uint32_t kLayerZombie = 4;
constexpr uint32_t kLayerSkeleton = 5;
constexpr uint32_t kLayerCreeper = 6;
constexpr uint32_t kLayerVillager = 7;
constexpr uint32_t kLayerArmorDiamond = 8;
constexpr uint32_t kLayerArmorIron = 9;
constexpr uint32_t kLayerArmorGold = 10;
constexpr uint32_t kLayerWhite = 11;

const char* kEntityVS = R"GLSL(
#version 460 core
layout(location = 0) in vec3 aPivot;
layout(location = 1) in uint aUvWhd;
layout(location = 2) in vec3 aOffset;
layout(location = 3) in uint aColorFlags;
layout(location = 4) in vec3 aSize;
layout(location = 5) in vec3 aYpr;
layout(location = 6) in vec3 aVertPos;
layout(location = 7) in vec3 aVertNorm;
layout(location = 8) in vec2 aCorner;
layout(location = 9) in uint aFaceId;

uniform mat4 uViewProj;

layout(location = 0) out vec3 vWorldPos;
layout(location = 1) out vec3 vNorm;
layout(location = 2) out vec3 vUVLayer;
layout(location = 3) flat out vec3 vTintLin;
layout(location = 4) flat out float vHurt;
layout(location = 5) flat out uint vFlags;

vec3 rotatePart(vec3 p, vec3 ypr) {
    float cr = cos(ypr.z), sr = sin(ypr.z);
    vec3 r = vec3(p.x * cr - p.y * sr, p.x * sr + p.y * cr, p.z);
    float cp = cos(ypr.y), sp = sin(ypr.y);
    vec3 q = vec3(r.x, r.y * cp - r.z * sp, r.y * sp + r.z * cp);
    float cy = cos(ypr.x), sy = sin(ypr.x);
    return vec3(q.x * cy - q.z * sy, q.y, q.x * sy + q.z * cy);
}

void main() {
    uint flags = (aColorFlags >> 28u) & 0xFu;
    vec3 local = aVertPos * aSize + aOffset;
    vec3 wp = aPivot + rotatePart(local, aYpr);
    vec3 wn = normalize(rotatePart(aVertNorm, aYpr));

    uint u = aUvWhd & 0x3Fu;
    uint v = (aUvWhd >> 6u) & 0x3Fu;
    uint w = (aUvWhd >> 12u) & 0x1Fu;
    uint h = (aUvWhd >> 17u) & 0x1Fu;
    uint d = (aUvWhd >> 22u) & 0x1Fu;
    uint layer = (aUvWhd >> 27u) & 0x1Fu;

    float u0, v0, us, vs;
    if (aFaceId == 0u)      { u0 = float(u + d);         v0 = float(v + d); us = float(w); vs = float(h); } // +Z Front
    else if (aFaceId == 1u) { u0 = float(u + 2u*d + w);  v0 = float(v + d); us = float(w); vs = float(h); } // -Z Back
    else if (aFaceId == 2u) { u0 = float(u + d + w);     v0 = float(v + d); us = float(d); vs = float(h); } // +X Left
    else if (aFaceId == 3u) { u0 = float(u);             v0 = float(v + d); us = float(d); vs = float(h); } // -X Right
    else if (aFaceId == 4u) { u0 = float(u + d);         v0 = float(v);     us = float(w); vs = float(d); } // +Y Top
    else                    { u0 = float(u + d + w);     v0 = float(v);     us = float(w); vs = float(d); } // -Y Bottom

    vec2 c = aCorner;
    if ((flags & 2u) != 0u) c.x = 1.0 - c.x;
    c = mix(vec2(0.002), vec2(0.998), c);
    vec2 uv = (vec2(u0, v0) + vec2(us, vs) * c) * (1.0 / 64.0);

    vec3 tint = vec3(
        float(aColorFlags & 0xFFu),
        float((aColorFlags >> 8u) & 0xFFu),
        float((aColorFlags >> 16u) & 0xFFu)) / 255.0;

    vWorldPos = wp;
    vNorm = wn;
    vUVLayer = vec3(uv, float(layer));
    vTintLin = tint * tint;
    vHurt = float((aColorFlags >> 24u) & 0xFu) / 15.0;
    vFlags = flags;
    gl_Position = uViewProj * vec4(wp, 1.0);
}
)GLSL";

const char* kEntityFS = R"GLSL(
#version 460 core
layout(binding = 0) uniform sampler2DArray uSkinArray;

uniform vec3 uEyePos;
uniform vec3 uSunDir;
uniform vec3 uSunColor;
uniform vec3 uSkyZenith;
uniform vec3 uSkyHorizon;
uniform vec3 uGroundBounce;
uniform vec2 uFogParams;

layout(location = 0) in vec3 vWorldPos;
layout(location = 1) in vec3 vNorm;
layout(location = 2) in vec3 vUVLayer;
layout(location = 3) flat in vec3 vTintLin;
layout(location = 4) flat in float vHurt;
layout(location = 5) flat in uint vFlags;

layout(location = 0) out vec4 fragColor;

void main() {
    vec3 col;
    if ((vFlags & 4u) != 0u) {
        col = vTintLin;
    } else {
        vec4 tex = texture(uSkinArray, vUVLayer);
        if ((vFlags & 1u) != 0u && tex.a < 0.5) discard;
        col = tex.rgb * vTintLin;
    }

    vec3 N = normalize(vNorm);
    vec3 toEye = uEyePos - vWorldPos;
    float dist2 = dot(toEye, toEye);
    float invDist = inversesqrt(max(dist2, 1e-6));
    float dist = dist2 * invDist;
    vec3 V = toEye * invDist;

    float hemi = N.y * 0.5 + 0.5;
    vec3 skyAmb = mix(uGroundBounce * 1.75, uSkyZenith * 1.05 + uSkyHorizon * 0.92, 0.28 + 0.72 * hemi);
    float wrapNdl = max(0.0, (dot(N, uSunDir) + 0.28) * 0.78125);
    vec3 lit = col * (skyAmb * 0.90 + vec3(0.032, 0.038, 0.052) + uSunColor * wrapNdl * 0.92);
    lit = mix(lit, vec3(1.15, 0.14, 0.12), vHurt * 0.62);

    float fogFactor = clamp(dist * uFogParams.x + uFogParams.y, 0.0, 1.0);
    fogFactor = fogFactor * fogFactor * (3.0 - 2.0 * fogFactor);
    float m1 = max(dot(-V, uSunDir), 0.0);
    float m2 = m1 * m1;
    float mie = m2 * m2 * m2 * 0.28;
    vec3 fogCol = mix(uSkyHorizon, uSunColor * 0.95, mie);
    lit = mix(lit, fogCol, fogFactor);

    fragColor = vec4(lit, 1.0);
}
)GLSL";

struct SkinCubeVert {
    float px, py, pz;
    float nx, ny, nz;
    float u, v;
    uint32_t face_id;
};
static_assert(sizeof(SkinCubeVert) == 36, "SkinCubeVert must be 36 bytes");

// Exact outward-CCW cube matching Minecraft 1.8.9 ModelBox face UVs (front = +Z, viewer left = -X).
constexpr SkinCubeVert kSkinCubeVerts[24] = {
    // 0: +Z (Front)
    {-0.5f,-0.5f, 0.5f,  0, 0, 1,  0, 1, 0}, { 0.5f,-0.5f, 0.5f,  0, 0, 1,  1, 1, 0},
    { 0.5f, 0.5f, 0.5f,  0, 0, 1,  1, 0, 0}, {-0.5f, 0.5f, 0.5f,  0, 0, 1,  0, 0, 0},
    // 1: -Z (Back)
    { 0.5f,-0.5f,-0.5f,  0, 0,-1,  0, 1, 1}, {-0.5f,-0.5f,-0.5f,  0, 0,-1,  1, 1, 1},
    {-0.5f, 0.5f,-0.5f,  0, 0,-1,  1, 0, 1}, { 0.5f, 0.5f,-0.5f,  0, 0,-1,  0, 0, 1},
    // 2: +X (Character's Left)
    { 0.5f,-0.5f, 0.5f,  1, 0, 0,  0, 1, 2}, { 0.5f,-0.5f,-0.5f,  1, 0, 0,  1, 1, 2},
    { 0.5f, 0.5f,-0.5f,  1, 0, 0,  1, 0, 2}, { 0.5f, 0.5f, 0.5f,  1, 0, 0,  0, 0, 2},
    // 3: -X (Character's Right)
    {-0.5f,-0.5f,-0.5f, -1, 0, 0,  0, 1, 3}, {-0.5f,-0.5f, 0.5f, -1, 0, 0,  1, 1, 3},
    {-0.5f, 0.5f, 0.5f, -1, 0, 0,  1, 0, 3}, {-0.5f, 0.5f,-0.5f, -1, 0, 0,  0, 0, 3},
    // 4: +Y (Top)
    {-0.5f, 0.5f, 0.5f,  0, 1, 0,  0, 1, 4}, { 0.5f, 0.5f, 0.5f,  0, 1, 0,  1, 1, 4},
    { 0.5f, 0.5f,-0.5f,  0, 1, 0,  1, 0, 4}, {-0.5f, 0.5f,-0.5f,  0, 1, 0,  0, 0, 4},
    // 5: -Y (Bottom)
    {-0.5f,-0.5f,-0.5f,  0,-1, 0,  0, 1, 5}, { 0.5f,-0.5f,-0.5f,  0,-1, 0,  1, 1, 5},
    { 0.5f,-0.5f, 0.5f,  0,-1, 0,  1, 0, 5}, {-0.5f,-0.5f, 0.5f,  0,-1, 0,  0, 0, 5},
};

constexpr uint8_t kCubeIndices[36] = {
     0, 1, 2,   0, 2, 3,
     4, 5, 6,   4, 6, 7,
     8, 9,10,   8,10,11,
    12,13,14,  12,14,15,
    16,17,18,  16,18,19,
    20,21,22,  20,22,23
};

inline uint32_t pack_uv_whd(uint32_t u, uint32_t v, uint32_t w, uint32_t h, uint32_t d, uint32_t layer) {
    return (u & 0x3Fu) | ((v & 0x3Fu) << 6u) | ((w & 0x1Fu) << 12u) |
           ((h & 0x1Fu) << 17u) | ((d & 0x1Fu) << 22u) | ((layer & 0x1Fu) << 27u);
}

inline uint8_t to_u8(float v) {
    return static_cast<uint8_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
}

inline uint32_t pack_color_flags(float r, float g, float b, float hurt, uint32_t flags) {
    const uint32_t h4 = static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(hurt * 15.0f)), 0, 15));
    return static_cast<uint32_t>(to_u8(r)) |
           (static_cast<uint32_t>(to_u8(g)) << 8u) |
           (static_cast<uint32_t>(to_u8(b)) << 16u) |
           (h4 << 24u) |
           ((flags & 0xFu) << 28u);
}

void unpack_rgba_f(uint32_t rgba, float& r, float& g, float& b, float& a) {
    r = static_cast<float>((rgba >> 16) & 0xFFu) / 255.0f;
    g = static_cast<float>((rgba >> 8) & 0xFFu) / 255.0f;
    b = static_cast<float>(rgba & 0xFFu) / 255.0f;
    a = static_cast<float>((rgba >> 24) & 0xFFu) / 255.0f;
}

inline void rotate_y(float x, float z, float yaw_rad, float& ox, float& oz) {
    const float c = std::cos(yaw_rad), s = std::sin(yaw_rad);
    ox = x * c - z * s;
    oz = x * s + z * c;
}

void push_part(std::vector<EntityPartGPU>& out,
               float base_x, float base_y, float base_z, float body_yaw,
               float local_piv_x, float local_piv_y, float local_piv_z,
               float off_x, float off_y, float off_z,
               float sx, float sy, float sz,
               uint32_t u, uint32_t v, uint32_t w, uint32_t h, uint32_t d, uint32_t layer,
               float part_yaw, float part_pitch, float part_roll,
               float r, float g, float b, float hurt, uint32_t flags) {
    float rx = 0.0f, rz = 0.0f;
    rotate_y(local_piv_x, local_piv_z, body_yaw, rx, rz);
    EntityPartGPU gp{};
    gp.pivot[0] = base_x + rx;
    gp.pivot[1] = base_y + local_piv_y;
    gp.pivot[2] = base_z + rz;
    gp.uv_whd = pack_uv_whd(u, v, w, h, d, layer);
    gp.offset[0] = off_x;
    gp.offset[1] = off_y;
    gp.offset[2] = off_z;
    gp.color_flags = pack_color_flags(r, g, b, hurt, flags);
    gp.size[0] = sx;
    gp.size[1] = sy;
    gp.size[2] = sz;
    gp.yaw = part_yaw;
    gp.pitch = part_pitch;
    gp.roll = part_roll;
    out.push_back(gp);
}

void armor_layer_and_tint(int16_t id, uint32_t dye_rgba, uint8_t enc_mask, int slot,
                          uint32_t& out_layer, float& r, float& g, float& b) {
    r = 1.0f; g = 1.0f; b = 1.0f;
    if (id >= 310 && id <= 313) { out_layer = kLayerArmorDiamond; }
    else if (id >= 306 && id <= 309) { out_layer = kLayerArmorIron; }
    else if (id >= 314 && id <= 317) { out_layer = kLayerArmorGold; }
    else if (id >= 302 && id <= 305) { out_layer = kLayerArmorIron; r = 0.56f; g = 0.59f; b = 0.65f; }
    else if (id >= 298 && id <= 301) {
        out_layer = kLayerArmorIron;
        if (dye_rgba != 0) { float a = 1.0f; unpack_rgba_f(dye_rgba, r, g, b, a); }
        else { r = 0.64f; g = 0.42f; b = 0.24f; }
    } else {
        out_layer = kLayerArmorIron;
    }
    if ((enc_mask & static_cast<uint8_t>(1u << slot)) != 0u) {
        r = r * 0.86f + 0.72f * 0.14f;
        g = g * 0.86f + 0.40f * 0.14f;
        b = b * 0.86f + 1.00f * 0.14f;
    }
}

void push_held_weapon(std::vector<EntityPartGPU>& out,
                      float bx, float by, float bz, float body_yaw,
                      float arm_px, float arm_py, float arm_pz,
                      float arm_pitch, float arm_roll,
                      int16_t item_id, int16_t dmg, uint32_t dye_rgba, uint8_t enc_mask,
                      float hurt) {
    if (item_id <= 0) return;
    float ir = 0.90f, ig = 0.92f, ib = 0.95f, ia = 1.0f;
    if (dye_rgba != 0) {
        unpack_rgba_f(dye_rgba, ir, ig, ib, ia);
    } else if (item_id == 276) { ir = 0.26f; ig = 0.93f; ib = 0.88f; }  // Diamond sword
    else if (item_id == 267) { ir = 0.86f; ig = 0.88f; ib = 0.91f; }    // Iron sword
    else if (item_id == 283) { ir = 0.99f; ig = 0.86f; ib = 0.24f; }    // Gold sword
    else if (item_id == 261) { ir = 0.62f; ig = 0.44f; ib = 0.24f; }    // Bow
    else {
        unpack_rgba_f(item_meta_for(item_id, dmg).rgba, ir, ig, ib, ia);
    }
    if ((enc_mask & 1u) != 0u) {
        ir = ir * 0.84f + 0.72f * 0.16f;
        ig = ig * 0.84f + 0.36f * 0.16f;
        ib = ib * 0.84f + 1.00f * 0.16f;
    }

    const bool is_sword = (item_id == 267 || item_id == 268 || item_id == 272 || item_id == 276 || item_id == 283);
    const bool is_bow = (item_id == 261);
    if (is_sword) {
        // Hilt, crossguard, and tapered glowing blade extending from right hand forward (+Z)
        push_part(out, bx, by, bz, body_yaw, arm_px, arm_py, arm_pz,
                  0.0f, -9.8f * kPx, 1.0f * kPx, 0.055f, 0.055f, 0.20f,
                  0, 0, 1, 1, 1, kLayerWhite, body_yaw, arm_pitch, arm_roll,
                  0.36f, 0.22f, 0.12f, hurt, kFlagSolidTint);
        push_part(out, bx, by, bz, body_yaw, arm_px, arm_py, arm_pz,
                  0.0f, -9.8f * kPx, 3.6f * kPx, 0.22f, 0.055f, 0.065f,
                  0, 0, 1, 1, 1, kLayerWhite, body_yaw, arm_pitch, arm_roll,
                  ir * 0.68f, ig * 0.68f, ib * 0.68f, hurt, kFlagSolidTint);
        push_part(out, bx, by, bz, body_yaw, arm_px, arm_py, arm_pz,
                  0.0f, -9.8f * kPx, 9.2f * kPx, 0.048f, 0.105f, 0.56f,
                  0, 0, 1, 1, 1, kLayerWhite, body_yaw, arm_pitch, arm_roll,
                  ir, ig, ib, hurt, kFlagSolidTint);
    } else if (is_bow) {
        push_part(out, bx, by, bz, body_yaw, arm_px, arm_py, arm_pz,
                  0.0f, -9.5f * kPx, 3.0f * kPx, 0.055f, 0.58f, 0.09f,
                  0, 0, 1, 1, 1, kLayerWhite, body_yaw, arm_pitch, arm_roll,
                  ir, ig, ib, hurt, kFlagSolidTint);
        push_part(out, bx, by, bz, body_yaw, arm_px, arm_py, arm_pz,
                  0.0f, -9.5f * kPx, 1.8f * kPx, 0.025f, 0.54f, 0.025f,
                  0, 0, 1, 1, 1, kLayerWhite, body_yaw, arm_pitch, arm_roll,
                  0.88f, 0.88f, 0.86f, hurt, kFlagSolidTint);
    } else {
        push_part(out, bx, by, bz, body_yaw, arm_px, arm_py, arm_pz,
                  0.0f, -9.5f * kPx, 3.0f * kPx, 0.22f, 0.22f, 0.22f,
                  0, 0, 1, 1, 1, kLayerWhite, body_yaw, arm_pitch, arm_roll,
                  ir, ig, ib, hurt, kFlagSolidTint);
    }
}

void push_humanoid_player(std::vector<EntityPartGPU>& out, const Entity& e,
                          const Vec3& p, float body_yaw, float head_yaw,
                          float hurt, float anim_t, bool show_body) {
    // Pick among 4 real official Faithful 64x player skins deterministically by entity ID
    const uint32_t skin_layer = static_cast<uint32_t>(std::abs(e.id)) & 3u;
    const float sneak_drop = e.sneaking ? (-2.0f * kPx) : 0.0f;
    const float body_pitch = e.sneaking ? 0.42f : 0.0f;

    const float phase = anim_t * 5.4f + static_cast<float>(e.id) * 1.13f;
    const float stride = std::sin(phase) * 0.58f;
    const float breathe = std::sin(anim_t * 2.1f + static_cast<float>(e.id) * 0.7f) * 0.05f;
    const float swing = (e.swing_ticks > 0) ? (std::sin(static_cast<float>(e.swing_ticks) / 6.0f * 3.14159f) * 1.25f) : 0.0f;
    const float rarm_pitch = -stride * 0.72f - swing - (e.equipment_id[0] == 261 ? 1.15f : 0.18f);
    const float larm_pitch = stride * 0.72f + breathe;
    const float rarm_roll = 0.06f + breathe * 0.6f;
    const float larm_roll = -0.06f - breathe * 0.6f;

    const float head_pitch = std::clamp(e.pitch * kDegToRad, -1.2f, 1.2f);
    const float rleg_y = 12.0f * kPx;
    const float hip_z = e.sneaking ? (-2.5f * kPx) : 0.0f;
    const float torso_y = 24.0f * kPx + sneak_drop;
    const float arm_y = 22.0f * kPx + sneak_drop;
    const float arm_px = 6.0f * kPx;

    if (show_body) {
        // Right Leg (-X) & Left Leg (+X)
        push_part(out, p.x, p.y, p.z, body_yaw, -2.0f * kPx, rleg_y, hip_z,
                  0.0f, -6.0f * kPx, 0.0f, 4.0f * kPx, 12.0f * kPx, 4.0f * kPx,
                  0, 16, 4, 12, 4, skin_layer, body_yaw, stride, 0.0f, 1, 1, 1, hurt, 0u);
        push_part(out, p.x, p.y, p.z, body_yaw, 2.0f * kPx, rleg_y, hip_z,
                  0.0f, -6.0f * kPx, 0.0f, 4.0f * kPx, 12.0f * kPx, 4.0f * kPx,
                  16, 48, 4, 12, 4, skin_layer, body_yaw, -stride, 0.0f, 1, 1, 1, hurt, 0u);

        // Torso + 3D Jacket overlay
        push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, torso_y, 0.0f,
                  0.0f, -6.0f * kPx, 0.0f, 8.0f * kPx, 12.0f * kPx, 4.0f * kPx,
                  16, 16, 8, 12, 4, skin_layer, body_yaw, body_pitch, 0.0f, 1, 1, 1, hurt, 0u);
        push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, torso_y, 0.0f,
                  0.0f, -6.0f * kPx, 0.0f, 8.5f * kPx, 12.5f * kPx, 4.5f * kPx,
                  16, 32, 8, 12, 4, skin_layer, body_yaw, body_pitch, 0.0f, 1, 1, 1, hurt, kFlagCutout);

        // Head + 3D Hair/Hat overlay
        push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, torso_y, 0.0f,
                  0.0f, 4.0f * kPx, 0.0f, 8.0f * kPx, 8.0f * kPx, 8.0f * kPx,
                  0, 0, 8, 8, 8, skin_layer, head_yaw, head_pitch, 0.0f, 1, 1, 1, hurt, 0u);
        push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, torso_y, 0.0f,
                  0.0f, 4.0f * kPx, 0.0f, 9.0f * kPx, 9.0f * kPx, 9.0f * kPx,
                  32, 0, 8, 8, 8, skin_layer, head_yaw, head_pitch, 0.0f, 1, 1, 1, hurt, kFlagCutout);

        // Right Arm (-X) + Sleeve overlay
        push_part(out, p.x, p.y, p.z, body_yaw, -arm_px, arm_y, 0.0f,
                  0.0f, -4.0f * kPx, 0.0f, 4.0f * kPx, 12.0f * kPx, 4.0f * kPx,
                  40, 16, 4, 12, 4, skin_layer, body_yaw, rarm_pitch, rarm_roll, 1, 1, 1, hurt, 0u);
        push_part(out, p.x, p.y, p.z, body_yaw, -arm_px, arm_y, 0.0f,
                  0.0f, -4.0f * kPx, 0.0f, 4.5f * kPx, 12.5f * kPx, 4.5f * kPx,
                  40, 32, 4, 12, 4, skin_layer, body_yaw, rarm_pitch, rarm_roll, 1, 1, 1, hurt, kFlagCutout);

        // Left Arm (+X) + Sleeve overlay
        push_part(out, p.x, p.y, p.z, body_yaw, arm_px, arm_y, 0.0f,
                  0.0f, -4.0f * kPx, 0.0f, 4.0f * kPx, 12.0f * kPx, 4.0f * kPx,
                  32, 48, 4, 12, 4, skin_layer, body_yaw, larm_pitch, larm_roll, 1, 1, 1, hurt, 0u);
        push_part(out, p.x, p.y, p.z, body_yaw, arm_px, arm_y, 0.0f,
                  0.0f, -4.0f * kPx, 0.0f, 4.5f * kPx, 12.5f * kPx, 4.5f * kPx,
                  48, 48, 4, 12, 4, skin_layer, body_yaw, larm_pitch, larm_roll, 1, 1, 1, hurt, kFlagCutout);

        // Armor layers (4=helmet, 3=chestplate, 2=leggings in bottom half v+32, 1=boots)
        if (e.equipment_id[4] > 0) {
            uint32_t al = 0; float ar = 1, ag = 1, ab = 1;
            armor_layer_and_tint(e.equipment_id[4], e.equipment_rgba[4], e.equipment_enchant_mask, 4, al, ar, ag, ab);
            push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, torso_y, 0.0f,
                      0.0f, 4.0f * kPx, 0.0f, 9.4f * kPx, 9.4f * kPx, 9.4f * kPx,
                      0, 0, 8, 8, 8, al, head_yaw, head_pitch, 0.0f, ar, ag, ab, hurt, kFlagCutout);
        }
        if (e.equipment_id[3] > 0) {
            uint32_t al = 0; float ar = 1, ag = 1, ab = 1;
            armor_layer_and_tint(e.equipment_id[3], e.equipment_rgba[3], e.equipment_enchant_mask, 3, al, ar, ag, ab);
            push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, torso_y, 0.0f,
                      0.0f, -6.0f * kPx, 0.0f, 9.2f * kPx, 13.0f * kPx, 5.2f * kPx,
                      16, 16, 8, 12, 4, al, body_yaw, body_pitch, 0.0f, ar, ag, ab, hurt, kFlagCutout);
            push_part(out, p.x, p.y, p.z, body_yaw, -arm_px, arm_y, 0.0f,
                      0.0f, -4.0f * kPx, 0.0f, 4.9f * kPx, 12.8f * kPx, 4.9f * kPx,
                      40, 16, 4, 12, 4, al, body_yaw, rarm_pitch, rarm_roll, ar, ag, ab, hurt, kFlagCutout);
            push_part(out, p.x, p.y, p.z, body_yaw, arm_px, arm_y, 0.0f,
                      0.0f, -4.0f * kPx, 0.0f, 4.9f * kPx, 12.8f * kPx, 4.9f * kPx,
                      40, 16, 4, 12, 4, al, body_yaw, larm_pitch, larm_roll, ar, ag, ab, hurt, kFlagCutout | kFlagMirrorX);
        }
        if (e.equipment_id[2] > 0) {
            uint32_t al = 0; float ar = 1, ag = 1, ab = 1;
            armor_layer_and_tint(e.equipment_id[2], e.equipment_rgba[2], e.equipment_enchant_mask, 2, al, ar, ag, ab);
            push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, torso_y, 0.0f,
                      0.0f, -6.0f * kPx, 0.0f, 8.7f * kPx, 12.4f * kPx, 4.7f * kPx,
                      16, 48, 8, 12, 4, al, body_yaw, body_pitch, 0.0f, ar, ag, ab, hurt, kFlagCutout);
            push_part(out, p.x, p.y, p.z, body_yaw, -2.0f * kPx, rleg_y, hip_z,
                      0.0f, -6.0f * kPx, 0.0f, 4.5f * kPx, 12.4f * kPx, 4.5f * kPx,
                      0, 48, 4, 12, 4, al, body_yaw, stride, 0.0f, ar, ag, ab, hurt, kFlagCutout);
            push_part(out, p.x, p.y, p.z, body_yaw, 2.0f * kPx, rleg_y, hip_z,
                      0.0f, -6.0f * kPx, 0.0f, 4.5f * kPx, 12.4f * kPx, 4.5f * kPx,
                      0, 48, 4, 12, 4, al, body_yaw, -stride, 0.0f, ar, ag, ab, hurt, kFlagCutout | kFlagMirrorX);
        }
        if (e.equipment_id[1] > 0) {
            uint32_t al = 0; float ar = 1, ag = 1, ab = 1;
            armor_layer_and_tint(e.equipment_id[1], e.equipment_rgba[1], e.equipment_enchant_mask, 1, al, ar, ag, ab);
            push_part(out, p.x, p.y, p.z, body_yaw, -2.0f * kPx, rleg_y, hip_z,
                      0.0f, -6.0f * kPx, 0.0f, 4.9f * kPx, 12.5f * kPx, 4.9f * kPx,
                      0, 16, 4, 12, 4, al, body_yaw, stride, 0.0f, ar, ag, ab, hurt, kFlagCutout);
            push_part(out, p.x, p.y, p.z, body_yaw, 2.0f * kPx, rleg_y, hip_z,
                      0.0f, -6.0f * kPx, 0.0f, 4.9f * kPx, 12.5f * kPx, 4.9f * kPx,
                      0, 16, 4, 12, 4, al, body_yaw, -stride, 0.0f, ar, ag, ab, hurt, kFlagCutout | kFlagMirrorX);
        }
    }

    push_held_weapon(out, p.x, p.y, p.z, body_yaw, -arm_px, arm_y, 0.0f,
                     rarm_pitch, rarm_roll, e.equipment_id[0], e.equipment_damage[0],
                     e.equipment_rgba[0], e.equipment_enchant_mask, hurt);
}

void push_zombie(std::vector<EntityPartGPU>& out, const Entity& e,
                 const Vec3& p, float body_yaw, float head_yaw, float hurt, float anim_t) {
    const float phase = anim_t * 4.2f + static_cast<float>(e.id) * 0.9f;
    const float stride = std::sin(phase) * 0.45f;
    const float arm_bob = std::sin(anim_t * 2.4f + static_cast<float>(e.id)) * 0.08f;
    const float arm_pitch = -1.42f + arm_bob;
    push_part(out, p.x, p.y, p.z, body_yaw, -2.0f * kPx, 12.0f * kPx, 0.0f,
              0.0f, -6.0f * kPx, 0.0f, 4.0f * kPx, 12.0f * kPx, 4.0f * kPx,
              0, 16, 4, 12, 4, kLayerZombie, body_yaw, stride, 0.0f, 1, 1, 1, hurt, 0u);
    push_part(out, p.x, p.y, p.z, body_yaw, 2.0f * kPx, 12.0f * kPx, 0.0f,
              0.0f, -6.0f * kPx, 0.0f, 4.0f * kPx, 12.0f * kPx, 4.0f * kPx,
              16, 48, 4, 12, 4, kLayerZombie, body_yaw, -stride, 0.0f, 1, 1, 1, hurt, 0u);
    push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, 24.0f * kPx, 0.0f,
              0.0f, -6.0f * kPx, 0.0f, 8.0f * kPx, 12.0f * kPx, 4.0f * kPx,
              16, 16, 8, 12, 4, kLayerZombie, body_yaw, 0.0f, 0.0f, 1, 1, 1, hurt, 0u);
    push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, 24.0f * kPx, 0.0f,
              0.0f, 4.0f * kPx, 0.0f, 8.0f * kPx, 8.0f * kPx, 8.0f * kPx,
              0, 0, 8, 8, 8, kLayerZombie, head_yaw, e.pitch * kDegToRad, 0.0f, 1, 1, 1, hurt, 0u);
    push_part(out, p.x, p.y, p.z, body_yaw, -6.0f * kPx, 22.0f * kPx, 0.0f,
              0.0f, -4.0f * kPx, 0.0f, 4.0f * kPx, 12.0f * kPx, 4.0f * kPx,
              40, 16, 4, 12, 4, kLayerZombie, body_yaw, arm_pitch, 0.05f, 1, 1, 1, hurt, 0u);
    push_part(out, p.x, p.y, p.z, body_yaw, 6.0f * kPx, 22.0f * kPx, 0.0f,
              0.0f, -4.0f * kPx, 0.0f, 4.0f * kPx, 12.0f * kPx, 4.0f * kPx,
              32, 48, 4, 12, 4, kLayerZombie, body_yaw, arm_pitch - 0.08f, -0.05f, 1, 1, 1, hurt, 0u);
}

void push_skeleton(std::vector<EntityPartGPU>& out, const Entity& e,
                   const Vec3& p, float body_yaw, float head_yaw, float hurt, float anim_t) {
    const float phase = anim_t * 4.8f + static_cast<float>(e.id) * 0.7f;
    const float stride = std::sin(phase) * 0.50f;
    push_part(out, p.x, p.y, p.z, body_yaw, -2.0f * kPx, 12.0f * kPx, 0.0f,
              0.0f, -6.0f * kPx, 0.0f, 2.0f * kPx, 12.0f * kPx, 2.0f * kPx,
              0, 16, 2, 12, 2, kLayerSkeleton, body_yaw, stride, 0.0f, 1, 1, 1, hurt, 0u);
    push_part(out, p.x, p.y, p.z, body_yaw, 2.0f * kPx, 12.0f * kPx, 0.0f,
              0.0f, -6.0f * kPx, 0.0f, 2.0f * kPx, 12.0f * kPx, 2.0f * kPx,
              0, 16, 2, 12, 2, kLayerSkeleton, body_yaw, -stride, 0.0f, 1, 1, 1, hurt, kFlagMirrorX);
    push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, 24.0f * kPx, 0.0f,
              0.0f, -6.0f * kPx, 0.0f, 8.0f * kPx, 12.0f * kPx, 4.0f * kPx,
              16, 16, 8, 12, 4, kLayerSkeleton, body_yaw, 0.0f, 0.0f, 1, 1, 1, hurt, kFlagCutout);
    push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, 24.0f * kPx, 0.0f,
              0.0f, 4.0f * kPx, 0.0f, 8.0f * kPx, 8.0f * kPx, 8.0f * kPx,
              0, 0, 8, 8, 8, kLayerSkeleton, head_yaw, e.pitch * kDegToRad, 0.0f, 1, 1, 1, hurt, 0u);
    push_part(out, p.x, p.y, p.z, body_yaw, -5.0f * kPx, 22.0f * kPx, 0.0f,
              0.0f, -5.0f * kPx, 0.0f, 2.0f * kPx, 12.0f * kPx, 2.0f * kPx,
              40, 16, 2, 12, 2, kLayerSkeleton, body_yaw, -1.25f, 0.08f, 1, 1, 1, hurt, 0u);
    push_part(out, p.x, p.y, p.z, body_yaw, 5.0f * kPx, 22.0f * kPx, 0.0f,
              0.0f, -5.0f * kPx, 0.0f, 2.0f * kPx, 12.0f * kPx, 2.0f * kPx,
              40, 16, 2, 12, 2, kLayerSkeleton, body_yaw, -1.20f, -0.08f, 1, 1, 1, hurt, kFlagMirrorX);
    push_held_weapon(out, p.x, p.y, p.z, body_yaw, -5.0f * kPx, 22.0f * kPx, 0.0f,
                     -1.25f, 0.08f, 261, 0, 0, 0, hurt);
}

void push_creeper(std::vector<EntityPartGPU>& out, const Entity& e,
                  const Vec3& p, float body_yaw, float head_yaw, float hurt, float anim_t) {
    const float phase = anim_t * 5.2f + static_cast<float>(e.id) * 1.4f;
    const float s = std::sin(phase) * 0.55f;
    // 4 walking legs
    push_part(out, p.x, p.y, p.z, body_yaw, -2.0f * kPx, 6.0f * kPx, 4.0f * kPx,
              0.0f, -3.0f * kPx, 0.0f, 4.0f * kPx, 6.0f * kPx, 4.0f * kPx,
              0, 16, 4, 6, 4, kLayerCreeper, body_yaw, s, 0.0f, 1, 1, 1, hurt, 0u);
    push_part(out, p.x, p.y, p.z, body_yaw, 2.0f * kPx, 6.0f * kPx, 4.0f * kPx,
              0.0f, -3.0f * kPx, 0.0f, 4.0f * kPx, 6.0f * kPx, 4.0f * kPx,
              0, 16, 4, 6, 4, kLayerCreeper, body_yaw, -s, 0.0f, 1, 1, 1, hurt, 0u);
    push_part(out, p.x, p.y, p.z, body_yaw, -2.0f * kPx, 6.0f * kPx, -4.0f * kPx,
              0.0f, -3.0f * kPx, 0.0f, 4.0f * kPx, 6.0f * kPx, 4.0f * kPx,
              0, 16, 4, 6, 4, kLayerCreeper, body_yaw, -s, 0.0f, 1, 1, 1, hurt, 0u);
    push_part(out, p.x, p.y, p.z, body_yaw, 2.0f * kPx, 6.0f * kPx, -4.0f * kPx,
              0.0f, -3.0f * kPx, 0.0f, 4.0f * kPx, 6.0f * kPx, 4.0f * kPx,
              0, 16, 4, 6, 4, kLayerCreeper, body_yaw, s, 0.0f, 1, 1, 1, hurt, 0u);
    // Torso & head
    push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, 18.0f * kPx, 0.0f,
              0.0f, -6.0f * kPx, 0.0f, 8.0f * kPx, 12.0f * kPx, 4.0f * kPx,
              16, 16, 8, 12, 4, kLayerCreeper, body_yaw, 0.0f, 0.0f, 1, 1, 1, hurt, 0u);
    push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, 18.0f * kPx, 0.0f,
              0.0f, 4.0f * kPx, 0.0f, 8.0f * kPx, 8.0f * kPx, 8.0f * kPx,
              0, 0, 8, 8, 8, kLayerCreeper, head_yaw, e.pitch * kDegToRad, 0.0f, 1, 1, 1, hurt, 0u);
}

void push_villager(std::vector<EntityPartGPU>& out, const Entity& e,
                   const Vec3& p, float body_yaw, float head_yaw, float hurt, float anim_t) {
    const float stride = std::sin(anim_t * 3.8f + static_cast<float>(e.id)) * 0.25f;
    // Legs (visible below robe hem)
    push_part(out, p.x, p.y, p.z, body_yaw, -2.0f * kPx, 12.0f * kPx, 0.0f,
              0.0f, -6.0f * kPx, 0.0f, 4.0f * kPx, 12.0f * kPx, 4.0f * kPx,
              0, 22, 4, 12, 4, kLayerVillager, body_yaw, stride, 0.0f, 1, 1, 1, hurt, 0u);
    push_part(out, p.x, p.y, p.z, body_yaw, 2.0f * kPx, 12.0f * kPx, 0.0f,
              0.0f, -6.0f * kPx, 0.0f, 4.0f * kPx, 12.0f * kPx, 4.0f * kPx,
              0, 22, 4, 12, 4, kLayerVillager, body_yaw, -stride, 0.0f, 1, 1, 1, hurt, kFlagMirrorX);
    // Body + Long robe
    push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, 24.0f * kPx, 0.0f,
              0.0f, -6.0f * kPx, 0.0f, 8.0f * kPx, 12.0f * kPx, 6.0f * kPx,
              16, 20, 8, 12, 6, kLayerVillager, body_yaw, 0.0f, 0.0f, 1, 1, 1, hurt, 0u);
    push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, 24.0f * kPx, 0.0f,
              0.0f, -9.0f * kPx, 0.0f, 9.0f * kPx, 18.0f * kPx, 7.0f * kPx,
              0, 38, 8, 18, 6, kLayerVillager, body_yaw, 0.0f, 0.0f, 1, 1, 1, hurt, kFlagCutout);
    // Head + Straw hat + Nose
    push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, 24.0f * kPx, 0.0f,
              0.0f, 5.0f * kPx, 0.0f, 8.0f * kPx, 10.0f * kPx, 8.0f * kPx,
              0, 0, 8, 10, 8, kLayerVillager, head_yaw, e.pitch * kDegToRad, 0.0f, 1, 1, 1, hurt, 0u);
    push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, 24.0f * kPx, 0.0f,
              0.0f, 5.0f * kPx, 0.0f, 9.0f * kPx, 11.0f * kPx, 9.0f * kPx,
              32, 0, 8, 10, 8, kLayerVillager, head_yaw, e.pitch * kDegToRad, 0.0f, 1, 1, 1, hurt, kFlagCutout);
    push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, 24.0f * kPx, 0.0f,
              0.0f, 2.0f * kPx, 5.0f * kPx, 2.0f * kPx, 4.0f * kPx, 2.0f * kPx,
              24, 0, 2, 4, 2, kLayerVillager, head_yaw, e.pitch * kDegToRad, 0.0f, 1, 1, 1, hurt, 0u);
    // Folded arms across chest
    push_part(out, p.x, p.y, p.z, body_yaw, -6.0f * kPx, 21.0f * kPx, 0.0f,
              0.0f, -3.5f * kPx, 2.5f * kPx, 4.0f * kPx, 8.0f * kPx, 4.0f * kPx,
              44, 22, 4, 8, 4, kLayerVillager, body_yaw, -0.78f, 0.0f, 1, 1, 1, hurt, 0u);
    push_part(out, p.x, p.y, p.z, body_yaw, 6.0f * kPx, 21.0f * kPx, 0.0f,
              0.0f, -3.5f * kPx, 2.5f * kPx, 4.0f * kPx, 8.0f * kPx, 4.0f * kPx,
              44, 22, 4, 8, 4, kLayerVillager, body_yaw, -0.78f, 0.0f, 1, 1, 1, hurt, kFlagMirrorX);
    push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, 21.0f * kPx, 0.0f,
              0.0f, -6.5f * kPx, 3.8f * kPx, 8.0f * kPx, 4.0f * kPx, 4.0f * kPx,
              40, 38, 8, 4, 4, kLayerVillager, body_yaw, -0.78f, 0.0f, 1, 1, 1, hurt, 0u);
}

}  // namespace

EntityRenderer::~EntityRenderer() {
    destroy();
}

bool EntityRenderer::load_skin_array(const std::string& path) {
    const std::string resolved = path.empty()
        ? (cache_dir_path() + "/packs/faithful_64_skins.bin")
        : path;

    FILE* fp = std::fopen(resolved.c_str(), "rb");
    if (fp) {
        struct Header {
            char magic[4];
            uint32_t version;
            uint32_t res;
            uint32_t layers;
        } hdr{};
        if (std::fread(&hdr, 1, sizeof(hdr), fp) == sizeof(hdr) &&
            std::memcmp(hdr.magic, "SS2S", 4) == 0 && hdr.version == 1u &&
            hdr.res >= 64u && hdr.res <= 512u && hdr.layers >= 12u && hdr.layers <= 32u) {
            const size_t layer_bytes = static_cast<size_t>(hdr.res) * hdr.res * 4u;
            std::vector<uint8_t> pixels(layer_bytes * hdr.layers);
            if (std::fread(pixels.data(), 1, pixels.size(), fp) == pixels.size()) {
                std::fclose(fp);
                gl::glCreateTextures(GL_TEXTURE_2D_ARRAY, 1, &skin_tex_);
                gl::glTextureStorage3D(skin_tex_, 1, GL_SRGB8_ALPHA8,
                                       static_cast<GLsizei>(hdr.res),
                                       static_cast<GLsizei>(hdr.res),
                                       static_cast<GLsizei>(hdr.layers));
                gl::glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
                gl::glTextureSubImage3D(skin_tex_, 0, 0, 0, 0,
                                        static_cast<GLsizei>(hdr.res),
                                        static_cast<GLsizei>(hdr.res),
                                        static_cast<GLsizei>(hdr.layers),
                                        GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
                gl::glTextureParameteri(skin_tex_, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
                gl::glTextureParameteri(skin_tex_, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
                gl::glTextureParameteri(skin_tex_, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                gl::glTextureParameteri(skin_tex_, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                std::printf("[entity] Loaded SS2S skin atlas %s (%ux%ux%u)\n",
                            resolved.c_str(), hdr.res, hdr.res, hdr.layers);
                return true;
            }
        }
        std::fclose(fp);
        std::fprintf(stderr, "[entity] Invalid SS2S skin atlas %s, using fallback\n", resolved.c_str());
    }

    // Minimal clean fallback 64x64x12 texture array so online mode still works even without compiled pack
    constexpr uint32_t R = 64, L = 12;
    std::vector<uint8_t> fb(static_cast<size_t>(R) * R * L * 4u, 255u);
    for (uint32_t layer = 0; layer < 11; ++layer) {
        uint8_t rgb[3] = {180, 140, 110};
        if (layer == 4) { rgb[0] = 85; rgb[1] = 140; rgb[2] = 75; }
        else if (layer == 5) { rgb[0] = 215; rgb[1] = 215; rgb[2] = 215; }
        else if (layer == 6) { rgb[0] = 60; rgb[1] = 185; rgb[2] = 65; }
        else if (layer == 7) { rgb[0] = 140; rgb[1] = 100; rgb[2] = 72; }
        else if (layer == 8) { rgb[0] = 60; rgb[1] = 225; rgb[2] = 215; }
        else if (layer == 9) { rgb[0] = 210; rgb[1] = 215; rgb[2] = 222; }
        else if (layer == 10) { rgb[0] = 248; rgb[1] = 210; rgb[2] = 56; }
        uint8_t* dst = fb.data() + static_cast<size_t>(layer) * R * R * 4u;
        for (size_t i = 0; i < R * R; ++i) {
            dst[i * 4 + 0] = rgb[0]; dst[i * 4 + 1] = rgb[1]; dst[i * 4 + 2] = rgb[2]; dst[i * 4 + 3] = 255;
        }
    }
    gl::glCreateTextures(GL_TEXTURE_2D_ARRAY, 1, &skin_tex_);
    gl::glTextureStorage3D(skin_tex_, 1, GL_SRGB8_ALPHA8, R, R, L);
    gl::glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    gl::glTextureSubImage3D(skin_tex_, 0, 0, 0, 0, R, R, L, GL_RGBA, GL_UNSIGNED_BYTE, fb.data());
    gl::glTextureParameteri(skin_tex_, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    gl::glTextureParameteri(skin_tex_, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    gl::glTextureParameteri(skin_tex_, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl::glTextureParameteri(skin_tex_, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return true;
}

bool EntityRenderer::init(const std::string& skin_pack_path) {
    program_ = gl::build_or_load_cached_program("entity_skinned_v1", kEntityVS, kEntityFS);
    if (!program_) return false;
    u_view_proj_loc_ = gl::glGetUniformLocation(program_, "uViewProj");
    u_eye_loc_ = gl::glGetUniformLocation(program_, "uEyePos");
    u_sun_dir_loc_ = gl::glGetUniformLocation(program_, "uSunDir");
    u_sun_col_loc_ = gl::glGetUniformLocation(program_, "uSunColor");
    u_sky_zen_loc_ = gl::glGetUniformLocation(program_, "uSkyZenith");
    u_sky_hor_loc_ = gl::glGetUniformLocation(program_, "uSkyHorizon");
    u_ground_col_loc_ = gl::glGetUniformLocation(program_, "uGroundBounce");
    u_fog_params_loc_ = gl::glGetUniformLocation(program_, "uFogParams");

    if (!load_skin_array(skin_pack_path)) return false;

    const GLbitfield flags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
    const GLsizeiptr bytes = static_cast<GLsizeiptr>(kInFlight * kMaxBoxes * sizeof(EntityPartGPU));
    gl::glCreateBuffers(1, &ring_vbo_);
    gl::glNamedBufferStorage(ring_vbo_, bytes, nullptr, flags);
    ring_ptr_ = static_cast<EntityPartGPU*>(gl::glMapNamedBufferRange(ring_vbo_, 0, bytes, flags));
    if (!ring_ptr_) return false;

    gl::glCreateBuffers(1, &cube_vbo_);
    gl::glNamedBufferStorage(cube_vbo_, sizeof(kSkinCubeVerts), kSkinCubeVerts, 0);
    gl::glCreateBuffers(1, &cube_ebo_);
    gl::glNamedBufferStorage(cube_ebo_, sizeof(kCubeIndices), kCubeIndices, 0);

    gl::glCreateVertexArrays(1, &vao_);
    gl::glVertexArrayElementBuffer(vao_, cube_ebo_);

    // Instance buffer (binding 0, stride 64)
    gl::glVertexArrayVertexBuffer(vao_, 0, ring_vbo_, 0, static_cast<GLsizei>(sizeof(EntityPartGPU)));
    gl::glEnableVertexArrayAttrib(vao_, 0);
    gl::glVertexArrayAttribFormat(vao_, 0, 3, GL_FLOAT, GL_FALSE, 0);
    gl::glVertexArrayAttribBinding(vao_, 0, 0);
    gl::glEnableVertexArrayAttrib(vao_, 1);
    gl::glVertexArrayAttribIFormat(vao_, 1, 1, GL_UNSIGNED_INT, 12);
    gl::glVertexArrayAttribBinding(vao_, 1, 0);
    gl::glEnableVertexArrayAttrib(vao_, 2);
    gl::glVertexArrayAttribFormat(vao_, 2, 3, GL_FLOAT, GL_FALSE, 16);
    gl::glVertexArrayAttribBinding(vao_, 2, 0);
    gl::glEnableVertexArrayAttrib(vao_, 3);
    gl::glVertexArrayAttribIFormat(vao_, 3, 1, GL_UNSIGNED_INT, 28);
    gl::glVertexArrayAttribBinding(vao_, 3, 0);
    gl::glEnableVertexArrayAttrib(vao_, 4);
    gl::glVertexArrayAttribFormat(vao_, 4, 3, GL_FLOAT, GL_FALSE, 32);
    gl::glVertexArrayAttribBinding(vao_, 4, 0);
    gl::glEnableVertexArrayAttrib(vao_, 5);
    gl::glVertexArrayAttribFormat(vao_, 5, 3, GL_FLOAT, GL_FALSE, 44);
    gl::glVertexArrayAttribBinding(vao_, 5, 0);
    gl::glVertexArrayBindingDivisor(vao_, 0, 1);

    // Vertex buffer (binding 1, stride 36)
    gl::glVertexArrayVertexBuffer(vao_, 1, cube_vbo_, 0, static_cast<GLsizei>(sizeof(SkinCubeVert)));
    gl::glEnableVertexArrayAttrib(vao_, 6);
    gl::glVertexArrayAttribFormat(vao_, 6, 3, GL_FLOAT, GL_FALSE, 0);
    gl::glVertexArrayAttribBinding(vao_, 6, 1);
    gl::glEnableVertexArrayAttrib(vao_, 7);
    gl::glVertexArrayAttribFormat(vao_, 7, 3, GL_FLOAT, GL_FALSE, 12);
    gl::glVertexArrayAttribBinding(vao_, 7, 1);
    gl::glEnableVertexArrayAttrib(vao_, 8);
    gl::glVertexArrayAttribFormat(vao_, 8, 2, GL_FLOAT, GL_FALSE, 24);
    gl::glVertexArrayAttribBinding(vao_, 8, 1);
    gl::glEnableVertexArrayAttrib(vao_, 9);
    gl::glVertexArrayAttribIFormat(vao_, 9, 1, GL_UNSIGNED_INT, 32);
    gl::glVertexArrayAttribBinding(vao_, 9, 1);
    gl::glVertexArrayBindingDivisor(vao_, 1, 0);

    staging_.reserve(512u);
    visible_nametags_.reserve(48u);
    return true;
}

void EntityRenderer::destroy() {
    staging_.clear();
    visible_nametags_.clear();
    if (ring_vbo_) {
        if (ring_ptr_) gl::glUnmapNamedBuffer(ring_vbo_);
        gl::glDeleteBuffers(1, &ring_vbo_);
        ring_vbo_ = 0;
        ring_ptr_ = nullptr;
    }
    if (cube_ebo_) { gl::glDeleteBuffers(1, &cube_ebo_); cube_ebo_ = 0; }
    if (cube_vbo_) { gl::glDeleteBuffers(1, &cube_vbo_); cube_vbo_ = 0; }
    if (vao_) { gl::glDeleteVertexArrays(1, &vao_); vao_ = 0; }
    if (skin_tex_) { gl::glDeleteTextures(1, &skin_tex_); skin_tex_ = 0; }
    if (program_) { gl::glDeleteProgram(program_); program_ = 0; }
}

void EntityRenderer::render(
    const Mat4& view_proj, const Frustum& frustum, const Vec3& eye,
    EntityManager& entities, double alpha, bool /*blobbies*/,
    int32_t self_eid, uint32_t frame_slot,
    const ChunkWorld* world, const BlockPalette* pal,
    bool entity_culling, int render_distance,
    const EntityLightParams* light, float anim_time_sec) {
    last_box_count_ = 0;
    staging_.clear();
    visible_nametags_.clear();
    if (!ring_ptr_ || !skin_tex_) return;

    const uint32_t slot = frame_slot % kInFlight;
    const float player_max_d = std::max(64.0f, static_cast<float>(render_distance) * 16.0f + 8.0f);
    const float player_max_d2 = player_max_d * player_max_d;
    constexpr float kMobMaxD2 = 48.0f * 48.0f;
    constexpr float kSmallMaxD2 = 32.0f * 32.0f;
    constexpr float kTagPlayerD2 = 32.0f * 32.0f;
    constexpr float kTagOtherD2 = 24.0f * 24.0f;

    for (auto& [eid, e] : entities.entities) {
        if (eid == self_eid || e.dead || e.spectator) continue;
        const bool is_player = (e.kind == Entity::Kind::PLAYER);
        const bool is_stand = (e.kind == Entity::Kind::ARMOR_STAND);
        const bool is_mob = (e.kind == Entity::Kind::MOB);

        const Vec3 p = e.interpolated_pos(alpha);
        const float dx = p.x - eye.x, dy = p.y - eye.y, dz = p.z - eye.z;
        const float d2 = dx * dx + dy * dy + dz * dz;

        const bool may_tag =
            (visible_nametags_.size() < 48u) &&
            ((is_player && !e.invisible && d2 <= kTagPlayerD2) ||
             (is_stand && !e.name.empty() && d2 <= kTagOtherD2) ||
             (is_mob && !e.invisible && !e.name.empty() && d2 <= kTagOtherD2));

        if (e.armor_stand_marker) {
            if (may_tag) {
                const float pad = 0.5f;
                if (frustum.aabb_visible(p.x - pad, p.y - 0.1f, p.z - pad,
                                         p.x + pad, p.y + e.height + 0.5f, p.z + pad) &&
                    (!entity_culling || !world || !pal ||
                     check_entity_occluded_cached(e, eye, alpha, *world, *pal))) {
                    visible_nametags_.push_back(&e);
                }
            }
            continue;
        }
        if (e.invisible && (!is_player || e.equipment_id[0] <= 0)) continue;
        if (staging_.size() + 26u >= kMaxBoxes) continue;

        const float max_d2 = is_player
            ? player_max_d2
            : ((e.kind == Entity::Kind::ITEM || is_stand) ? kSmallMaxD2 : kMobMaxD2);
        if (d2 > max_d2) continue;

        const float pad = std::max(e.half_width, 0.5f) + 0.5f;
        if (!frustum.aabb_visible(p.x - pad, p.y - 0.1f, p.z - pad,
                                  p.x + pad, p.y + e.height + 0.35f, p.z + pad)) {
            continue;
        }
        if (entity_culling && world && pal &&
            !check_entity_occluded_cached(e, eye, alpha, *world, *pal)) {
            continue;
        }
        if (may_tag) visible_nametags_.push_back(&e);

        const float hurt = std::clamp(static_cast<float>(e.hurt_ticks) / 10.0f, 0.0f, 1.0f);
        const float body_yaw = e.interpolated_yaw(alpha) * kDegToRad;
        const float head_yaw = e.interpolated_head_yaw(alpha) * kDegToRad;

        if (is_player) {
            push_humanoid_player(staging_, e, p, body_yaw, head_yaw, hurt, anim_time_sec, !e.invisible);
        } else if (is_mob) {
            if (e.mob_type == 50) push_creeper(staging_, e, p, body_yaw, head_yaw, hurt, anim_time_sec);
            else if (e.mob_type == 51) push_skeleton(staging_, e, p, body_yaw, head_yaw, hurt, anim_time_sec);
            else if (e.mob_type == 120) push_villager(staging_, e, p, body_yaw, head_yaw, hurt, anim_time_sec);
            else push_zombie(staging_, e, p, body_yaw, head_yaw, hurt, anim_time_sec);
        } else if (is_stand && !e.invisible) {
            push_part(staging_, p.x, p.y, p.z, body_yaw, 0.0f, 0.0f, 0.0f,
                      0.0f, e.height * 0.5f, 0.0f, e.half_width * 1.4f, e.height, 0.22f,
                      0, 0, 1, 1, 1, kLayerWhite, body_yaw, 0.0f, 0.0f,
                      0.72f, 0.58f, 0.38f, hurt, kFlagSolidTint);
        } else if (e.kind == Entity::Kind::ITEM || e.kind == Entity::Kind::PROJECTILE) {
            const bool is_proj = (e.kind == Entity::Kind::PROJECTILE);
            push_part(staging_, p.x, p.y, p.z, body_yaw, 0.0f, e.height * 0.5f, 0.0f,
                      0.0f, 0.0f, 0.0f, e.half_width * 2.0f, e.height, e.half_width * 2.0f,
                      0, 0, 1, 1, 1, kLayerWhite, body_yaw, 0.0f, 0.0f,
                      is_proj ? 0.30f : 1.00f, is_proj ? 0.90f : 0.82f, is_proj ? 1.00f : 0.24f,
                      0.0f, kFlagSolidTint);
        }
    }

    const uint32_t count = static_cast<uint32_t>(staging_.size());
    if (count == 0u) return;
    last_box_count_ = count;
    std::memcpy(ring_ptr_ + static_cast<size_t>(slot) * kMaxBoxes,
                staging_.data(),
                static_cast<size_t>(count) * sizeof(EntityPartGPU));

    EntityLightParams dl{};
    const EntityLightParams& lp = light ? *light : dl;

    gl::glUseProgram(program_);
    gl::glUniformMatrix4fv(u_view_proj_loc_, 1, GL_FALSE, view_proj.m);
    gl::glUniform3f(u_eye_loc_, eye.x, eye.y, eye.z);
    gl::glUniform3f(u_sun_dir_loc_, lp.sun_dir.x, lp.sun_dir.y, lp.sun_dir.z);
    gl::glUniform3f(u_sun_col_loc_, lp.sun_col.x, lp.sun_col.y, lp.sun_col.z);
    gl::glUniform3f(u_sky_zen_loc_, lp.sky_zen.x, lp.sky_zen.y, lp.sky_zen.z);
    gl::glUniform3f(u_sky_hor_loc_, lp.sky_hor.x, lp.sky_hor.y, lp.sky_hor.z);
    gl::glUniform3f(u_ground_col_loc_, lp.ground_col.x, lp.ground_col.y, lp.ground_col.z);
    gl::glUniform2f(u_fog_params_loc_, lp.fog_inv, lp.fog_bias);
    gl::glDisable(GL_CULL_FACE);
    gl::glBindTextureUnit(0, skin_tex_);
    gl::glBindVertexArray(vao_);
    gl::glDrawElementsInstancedBaseInstance(
        GL_TRIANGLES, 36, GL_UNSIGNED_BYTE, nullptr,
        static_cast<GLsizei>(count),
        slot * kMaxBoxes);
    gl::glEnable(GL_CULL_FACE);
}

}  // namespace ss
