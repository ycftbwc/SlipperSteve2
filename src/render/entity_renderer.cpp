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
constexpr uint32_t kFlagCutout    = 1u << 0;
constexpr uint32_t kFlagMirrorX   = 1u << 1;
constexpr uint32_t kFlagSolidTint = 1u << 2;
constexpr uint32_t kFlagEmissive  = 1u << 3;

// SS2S v1 16-layer skin atlas indices
constexpr uint32_t kLayerSteve        = 0;
constexpr uint32_t kLayerZombie       = 4;
constexpr uint32_t kLayerSkeleton     = 5;
constexpr uint32_t kLayerCreeper      = 6;
constexpr uint32_t kLayerVillager     = 7;
constexpr uint32_t kLayerArmorDiamond = 8;
constexpr uint32_t kLayerArmorIron    = 9;
constexpr uint32_t kLayerArmorGold    = 10;
constexpr uint32_t kLayerWhite        = 11;
constexpr uint32_t kLayerCapeCrimson  = 12;
constexpr uint32_t kLayerCapeCobalt   = 13;
constexpr uint32_t kLayerCapeCreeper  = 14;
constexpr uint32_t kLayerEmissive     = 15;

const char* kHandItemVS = R"GLSL(#version 460 core
uniform mat4 uViewProj;
uniform vec3 uPivot;
uniform vec3 uYpr;
uniform vec3 uScale;
uniform int uMode;       // 0 = extruded 2D pack item sprite, 1 = 3D textured block cube
uniform vec4 uUVRect;    // u0, v0, u1, v1 (for mode 0)
uniform int uLayers[6];  // block array layers per cube face (+Z,-Z,+X,-X,+Y,-Y)

layout(location = 0) out vec2 vUV;
layout(location = 1) flat out vec3 vNorm;
layout(location = 2) flat out int vFace;

vec3 rotYPR(vec3 p, vec3 ypr) {
    float cr = cos(ypr.z), sr = sin(ypr.z);
    vec3 r = vec3(p.x * cr - p.y * sr, p.x * sr + p.y * cr, p.z);
    float cp = cos(ypr.y), sp = sin(ypr.y);
    vec3 q = vec3(r.x, r.y * cp - r.z * sp, r.y * sp + r.z * cp);
    float cy = cos(ypr.x), sy = sin(ypr.x);
    return vec3(q.x * cy - q.z * sy, q.y, q.x * sy + q.z * cy);
}

const vec3 kBoxN[6] = vec3[6](
    vec3(0,0,1), vec3(0,0,-1), vec3(1,0,0), vec3(-1,0,0), vec3(0,1,0), vec3(0,-1,0));
const vec3 kBoxP[36] = vec3[36](
    vec3(-0.5,-0.5, 0.5), vec3( 0.5,-0.5, 0.5), vec3( 0.5, 0.5, 0.5), vec3(-0.5,-0.5, 0.5), vec3( 0.5, 0.5, 0.5), vec3(-0.5, 0.5, 0.5),
    vec3( 0.5,-0.5,-0.5), vec3(-0.5,-0.5,-0.5), vec3(-0.5, 0.5,-0.5), vec3( 0.5,-0.5,-0.5), vec3(-0.5, 0.5,-0.5), vec3( 0.5, 0.5,-0.5),
    vec3( 0.5,-0.5, 0.5), vec3( 0.5,-0.5,-0.5), vec3( 0.5, 0.5,-0.5), vec3( 0.5,-0.5, 0.5), vec3( 0.5, 0.5,-0.5), vec3( 0.5, 0.5, 0.5),
    vec3(-0.5,-0.5,-0.5), vec3(-0.5,-0.5, 0.5), vec3(-0.5, 0.5, 0.5), vec3(-0.5,-0.5,-0.5), vec3(-0.5, 0.5, 0.5), vec3(-0.5, 0.5,-0.5),
    vec3(-0.5, 0.5, 0.5), vec3( 0.5, 0.5, 0.5), vec3( 0.5, 0.5,-0.5), vec3(-0.5, 0.5, 0.5), vec3( 0.5, 0.5,-0.5), vec3(-0.5, 0.5,-0.5),
    vec3(-0.5,-0.5,-0.5), vec3( 0.5,-0.5,-0.5), vec3( 0.5,-0.5, 0.5), vec3(-0.5,-0.5,-0.5), vec3( 0.5,-0.5, 0.5), vec3(-0.5,-0.5, 0.5));
const vec2 kQuadUV[6] = vec2[6](
    vec2(0,1), vec2(1,1), vec2(1,0), vec2(0,1), vec2(1,0), vec2(0,0));

void main() {
    if (uMode == 0) {
        // 3-slice extruded sprite (18 verts total -> crisp 3D edge thickness, 40% less overdraw)
        int slice = gl_VertexID / 6;
        int v = gl_VertexID % 6;
        float zOff = (float(slice) - 1.0) * 0.018;
        vec2 q = kQuadUV[v];
        vec3 local = vec3((q.x - 0.5) * uScale.x, (0.5 - q.y) * uScale.y, zOff);
        vec3 wp = uPivot + rotYPR(local, uYpr);
        vUV = mix(uUVRect.xy, uUVRect.zw, q);
        vNorm = normalize(rotYPR(vec3(0, 0, 1), uYpr));
        vFace = 0;
        gl_Position = uViewProj * vec4(wp, 1.0);
    } else {
        int f = gl_VertexID / 6;
        int v = gl_VertexID % 6;
        vec3 local = kBoxP[gl_VertexID] * uScale;
        vec3 wp = uPivot + rotYPR(local, uYpr);
        vUV = kQuadUV[v];
        vNorm = normalize(rotYPR(kBoxN[f], uYpr));
        vFace = f;
        gl_Position = uViewProj * vec4(wp, 1.0);
    }
}
)GLSL";

const char* kHandItemFS = R"GLSL(#version 460 core
layout(binding = 0) uniform sampler2D uItemAtlas;
layout(binding = 1) uniform sampler2DArray uBlockArray;

uniform int uMode;
uniform int uLayers[6];
uniform vec3 uTint;
uniform vec3 uSunColor;
uniform vec3 uAmbient;
uniform float uEnchanted;
uniform float uTime;
uniform float uDirectExp;

layout(location = 0) in vec2 vUV;
layout(location = 1) flat in vec3 vNorm;
layout(location = 2) flat in int vFace;
layout(location = 0) out vec4 fragColor;

void main() {
    vec4 tex;
    vec3 col;
    if (uMode == 0) {
        tex = textureLod(uItemAtlas, vUV, 0.0);
        if (tex.a < 0.35) discard;
        tex.rgb = tex.rgb * tex.rgb;
        col = tex.rgb * uTint;
    } else {
        tex = textureLod(uBlockArray, vec3(vUV, float(uLayers[vFace])), 0.0);
        col = (vFace == 4) ? (tex.rgb * uTint) : tex.rgb;
    }
    vec3 L = normalize(vec3(0.35, 0.85, 0.45));
    float ndl = max(0.0, (dot(vNorm, L) + 0.35) * 0.74);
    if (uMode == 0 && !gl_FrontFacing) ndl = 0.62;
    vec3 lit = col * (uAmbient + uSunColor * ndl * 0.85);
    if (uEnchanted > 0.5) {
        float g = sin((vUV.x * 16.0 + vUV.y * 10.0) - uTime * 3.5) * 0.5 + 0.5;
        lit += vec3(0.38, 0.14, 0.62) * (g * g * 0.45);
    }
    if (uDirectExp > 0.0) {
        vec3 x = max(lit * uDirectExp, vec3(0.0));
        vec3 m = clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
        vec3 s = sqrt(m);
        lit = mix(s, sqrt(s), 0.182);
    }
    fragColor = vec4(lit, 1.0);
}
)GLSL";

const char* kEntityShadowVS = R"GLSL(
#version 460 core
layout(location = 0) in vec3 aPivot;
layout(location = 2) in vec3 aOffset;
layout(location = 4) in vec3 aSize;
layout(location = 5) in vec3 aYpr;
layout(location = 6) in vec3 aVertPos;

uniform mat4 uLightVP;

vec3 rotatePart(vec3 p, vec3 ypr) {
    float cr = cos(ypr.z), sr = sin(ypr.z);
    vec3 r = vec3(p.x * cr - p.y * sr, p.x * sr + p.y * cr, p.z);
    float cp = cos(ypr.y), sp = sin(ypr.y);
    vec3 q = vec3(r.x, r.y * cp - r.z * sp, r.y * sp + r.z * cp);
    float cy = cos(ypr.x), sy = sin(ypr.x);
    return vec3(q.x * cy - q.z * sy, q.y, q.x * sy + q.z * cy);
}

void main() {
    vec3 local = aVertPos * aSize + aOffset;
    vec3 wp = aPivot + rotatePart(local, aYpr);
    gl_Position = uLightVP * vec4(wp, 1.0);
}
)GLSL";

const char* kEntityShadowFS = R"GLSL(#version 460 core
void main() {}
)GLSL";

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
uniform mat4 uLightVP;

layout(location = 0) out vec3 vWorldPos;
layout(location = 1) flat out vec3 vNorm;
layout(location = 2) out vec3 vUVLayer;
layout(location = 3) flat out vec3 vTintLin;
layout(location = 4) flat out float vHurt;
layout(location = 5) flat out uint vFlags;
layout(location = 6) out vec3 vShadowPos;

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
    if (aFaceId == 0u)      { u0 = float(u + d);         v0 = float(v + d); us = float(w); vs = float(h); }
    else if (aFaceId == 1u) { u0 = float(u + 2u*d + w);  v0 = float(v + d); us = float(w); vs = float(h); }
    else if (aFaceId == 2u) { u0 = float(u + d + w);     v0 = float(v + d); us = float(d); vs = float(h); }
    else if (aFaceId == 3u) { u0 = float(u);             v0 = float(v + d); us = float(d); vs = float(h); }
    else if (aFaceId == 4u) { u0 = float(u + d);         v0 = float(v);     us = float(w); vs = float(d); }
    else                    { u0 = float(u + d + w);     v0 = float(v);     us = float(w); vs = float(d); }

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
    vec4 sc = uLightVP * vec4(wp + wn * 0.06, 1.0);
    vShadowPos = vec3(sc.xy * 0.5 + 0.5, sc.z);
    gl_Position = uViewProj * vec4(wp, 1.0);
}
)GLSL";

const char* kEntityFS = R"GLSL(
#version 460 core
layout(binding = 0) uniform sampler2DArray uSkinArray;
layout(binding = 4) uniform sampler2DShadow uShadowMap;

uniform vec3 uEyePos;
uniform vec3 uSunDir;
uniform vec3 uSunColor;
uniform vec3 uSkyZenith;
uniform vec3 uSkyHorizon;
uniform vec3 uGroundBounce;
uniform vec2 uFogParams;
uniform float uShadowEnabled;
uniform int uDynLightCount;
uniform vec4 uDynLightPosR[4];
uniform vec4 uDynLightCol[4];
uniform float uDirectExp;

layout(location = 0) in vec3 vWorldPos;
layout(location = 1) flat in vec3 vNorm;
layout(location = 2) in vec3 vUVLayer;
layout(location = 3) flat in vec3 vTintLin;
layout(location = 4) flat in float vHurt;
layout(location = 5) flat in uint vFlags;
layout(location = 6) in vec3 vShadowPos;

layout(location = 0) out vec4 fragColor;

vec3 evalEntityDyn(vec4 posR, vec4 col, vec3 wp) {
    vec3 toL = posR.xyz - wp;
    float att = max(0.0, 1.0 - dot(toL, toL) * posR.w);
    return col.rgb * (att * att * col.w);
}

void main() {
    vec3 col;
    if ((vFlags & 4u) != 0u) {
        col = vTintLin;
    } else {
        vec4 tex = texture(uSkinArray, vUVLayer);
        if ((vFlags & 1u) != 0u && tex.a < 0.5) discard;
        col = tex.rgb * vTintLin;
    }

    vec3 lit;
    if ((vFlags & 8u) != 0u) {
        // Subtle emissive eyes / glowing torch tip
        lit = col * 2.2;
    } else {
        vec3 N = vNorm;
        vec3 toEye = uEyePos - vWorldPos;
        float dist2 = dot(toEye, toEye);
        float invDist = inversesqrt(max(dist2, 1e-6));
        float dist = dist2 * invDist;
        vec3 V = toEye * invDist;

        float shadowVis = 1.0;
        if (uShadowEnabled > 0.5 && dist2 < 961.0) {
            float fade = clamp((31.0 - dist) * 0.166667, 0.0, 1.0);
            float sh = texture(uShadowMap, vShadowPos);
            shadowVis = mix(1.0, sh, fade * 0.85);
        }

        float hemi = N.y * 0.5 + 0.5;
        vec3 skyAmb = mix(uGroundBounce * 1.05, uSkyZenith * 0.46 + uSkyHorizon * 0.48, 0.25 + 0.75 * hemi);
        float wrapNdl = max(0.0, (dot(N, uSunDir) + 0.16) * 0.862);
        vec3 dynGlow = vec3(0.0);
        if (uDynLightCount > 0) {
            dynGlow += evalEntityDyn(uDynLightPosR[0], uDynLightCol[0], vWorldPos);
            if (uDynLightCount > 1) {
                dynGlow += evalEntityDyn(uDynLightPosR[1], uDynLightCol[1], vWorldPos);
                if (uDynLightCount > 2) {
                    dynGlow += evalEntityDyn(uDynLightPosR[2], uDynLightCol[2], vWorldPos);
                    if (uDynLightCount > 3) {
                        dynGlow += evalEntityDyn(uDynLightPosR[3], uDynLightCol[3], vWorldPos);
                    }
                }
            }
        }
        lit = col * (skyAmb * 0.82 + vec3(0.018, 0.022, 0.032) + dynGlow + uSunColor * wrapNdl * 1.05 * shadowVis);
        // Fresnel hit rim flash on struck entities (CMB-07)
        float rf = 1.0 - max(dot(N, V), 0.0);
        lit = mix(lit, vec3(1.15, 0.14, 0.12), vHurt * 0.62) + vec3(1.4, 0.25, 0.22) * (rf * rf * rf * vHurt);

        if (uFogParams.x > 0.0) {
            float fogFactor = clamp(dist * uFogParams.x + uFogParams.y, 0.0, 1.0);
            fogFactor = fogFactor * fogFactor * (3.0 - 2.0 * fogFactor);
            float m1 = max(dot(-V, uSunDir), 0.0);
            float m2 = m1 * m1;
            float mie = m2 * m2 * m2 * 0.28;
            vec3 fogCol = mix(uSkyHorizon, uSunColor * 0.95, mie);
            lit = mix(lit, fogCol, fogFactor);
        }
    }

    if (uDirectExp > 0.0) {
        vec3 x = max(lit * uDirectExp, vec3(0.0));
        vec3 m = clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
        vec3 s = sqrt(m);
        lit = mix(s, sqrt(s), 0.182);
    }

    fragColor = vec4(lit, 1.0);
}
)GLSL";

const char* kEntityPvpFS = R"GLSL(
#version 460 core
layout(binding = 0) uniform sampler2DArray uSkinArray;

uniform vec3 uEyePos;
uniform vec3 uSunDir;
uniform vec3 uSunColor;
uniform vec3 uSkyZenith;
uniform vec3 uSkyHorizon;
uniform vec3 uGroundBounce;
uniform vec2 uFogParams;
uniform float uDirectExp;

layout(location = 0) in vec3 vWorldPos;
layout(location = 1) flat in vec3 vNorm;
layout(location = 2) in vec3 vUVLayer;
layout(location = 3) flat in vec3 vTintLin;
layout(location = 4) flat in float vHurt;
layout(location = 5) flat in uint vFlags;
layout(location = 6) in vec3 vShadowPos;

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
    if ((vFlags & 8u) != 0u) {
        fragColor = vec4(col * 2.2, 1.0);
        return;
    }
    vec3 N = vNorm;
    vec3 toEye = uEyePos - vWorldPos;
    float dist2 = dot(toEye, toEye);
    float invDist = inversesqrt(max(dist2, 1e-6));
    float dist = dist2 * invDist;
    vec3 V = toEye * invDist;
    float hemi = N.y * 0.5 + 0.5;
    vec3 skyAmb = mix(uGroundBounce * 1.05, uSkyZenith * 0.46 + uSkyHorizon * 0.48, 0.25 + 0.75 * hemi);
    float wrapNdl = max(0.0, (dot(N, uSunDir) + 0.16) * 0.862);
    vec3 lit = col * (skyAmb * 0.82 + vec3(0.018, 0.022, 0.032) + uSunColor * wrapNdl * 1.05);
    float rf = 1.0 - max(dot(N, V), 0.0);
    lit = mix(lit, vec3(1.15, 0.14, 0.12), vHurt * 0.62) + vec3(1.4, 0.25, 0.22) * (rf * rf * rf * vHurt);
    if (uFogParams.x > 0.0) {
        float fogFactor = clamp(dist * uFogParams.x + uFogParams.y, 0.0, 1.0);
        lit = mix(lit, uSkyHorizon, fogFactor * fogFactor * (3.0 - 2.0 * fogFactor));
    }
    if (uDirectExp > 0.0) {
        vec3 x = max(lit * uDirectExp, vec3(0.0));
        vec3 m = clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
        vec3 s = sqrt(m);
        lit = mix(s, sqrt(s), 0.182);
    }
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
    else if (id >= 306 && id <= 309) {
        // Critic fix: crisp steel contrast so iron armor doesn't wash out into pale white!
        out_layer = kLayerArmorIron;
        r = 0.68f; g = 0.71f; b = 0.77f;
    } else if (id >= 314 && id <= 317) { out_layer = kLayerArmorGold; }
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
    } else if (item_id == 276) { ir = 0.26f; ig = 0.93f; ib = 0.88f; }
    else if (item_id == 267) { ir = 0.78f; ig = 0.81f; ib = 0.86f; }
    else if (item_id == 283) { ir = 0.99f; ig = 0.86f; ib = 0.24f; }
    else if (item_id == 261) { ir = 0.62f; ig = 0.44f; ib = 0.24f; }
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
    const bool is_torch = (item_id == 50);
    if (is_torch) {
        push_part(out, bx, by, bz, body_yaw, arm_px, arm_py, arm_pz,
                  0.0f, -9.8f * kPx, 2.2f * kPx, 0.08f, 0.42f, 0.08f,
                  0, 0, 1, 1, 1, kLayerWhite, body_yaw, arm_pitch, arm_roll,
                  0.45f, 0.28f, 0.14f, hurt, kFlagSolidTint);
        push_part(out, bx, by, bz, body_yaw, arm_px, arm_py, arm_pz,
                  0.0f, -6.2f * kPx, 2.2f * kPx, 0.11f, 0.11f, 0.11f,
                  0, 0, 1, 1, 1, kLayerEmissive, body_yaw, arm_pitch, arm_roll,
                  1.0f, 0.82f, 0.36f, 0.0f, kFlagSolidTint | kFlagEmissive);
    } else if (is_sword) {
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
                          float hurt, float anim_t, bool show_body, bool capes_enabled,
                          float limb_swing, float limb_amt, int lod) {
    const uint32_t skin_layer = static_cast<uint32_t>(std::abs(e.id)) & 3u;
    const float sneak_drop = e.sneaking ? (-2.0f * kPx) : 0.0f;
    const float injured_lean = (e.hurt_ticks > 0) ? (0.14f * hurt) : 0.0f;
    const float body_pitch = (e.sneaking ? 0.42f : 0.0f) + injured_lean;

    const float stride = std::sin(limb_swing * 0.6662f) * 1.15f * limb_amt;
    const float stride_mag = std::fabs(stride);
    const float breathe = std::sin(anim_t * 1.8f + static_cast<float>(e.id) * 0.7f) * 0.018f;
    const float swing = (e.swing_ticks > 0) ? (std::sin(static_cast<float>(e.swing_ticks) / 6.0f * 3.14159f) * 1.25f) : 0.0f;
    const float rarm_pitch = -stride * 0.72f - swing - (e.equipment_id[0] == 261 ? 1.15f : (e.equipment_id[0] == 50 ? 0.58f : breathe));
    const float larm_pitch = stride * 0.72f + breathe;
    const float rarm_roll = 0.03f + breathe * 0.4f;
    const float larm_roll = -0.03f - breathe * 0.4f;

    const float head_pitch = std::clamp(e.pitch * kDegToRad, -1.2f, 1.2f) + injured_lean * 0.5f;
    const float rleg_y = 12.0f * kPx;
    const float hip_z = e.sneaking ? (-2.5f * kPx) : 0.0f;
    const float torso_y = 24.0f * kPx + sneak_drop;
    const float arm_y = 22.0f * kPx + sneak_drop;
    const float arm_px = 6.0f * kPx;

    if (show_body) {
        push_part(out, p.x, p.y, p.z, body_yaw, -2.0f * kPx, rleg_y, hip_z,
                  0.0f, -6.0f * kPx, 0.0f, 4.0f * kPx, 12.0f * kPx, 4.0f * kPx,
                  0, 16, 4, 12, 4, skin_layer, body_yaw, stride, 0.0f, 1, 1, 1, hurt, 0u);
        push_part(out, p.x, p.y, p.z, body_yaw, 2.0f * kPx, rleg_y, hip_z,
                  0.0f, -6.0f * kPx, 0.0f, 4.0f * kPx, 12.0f * kPx, 4.0f * kPx,
                  16, 48, 4, 12, 4, skin_layer, body_yaw, -stride, 0.0f, 1, 1, 1, hurt, 0u);

        push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, torso_y, 0.0f,
                  0.0f, -6.0f * kPx, 0.0f, 8.0f * kPx, 12.0f * kPx, 4.0f * kPx,
                  16, 16, 8, 12, 4, skin_layer, body_yaw, body_pitch, 0.0f, 1, 1, 1, hurt, 0u);
        if (lod == 0) {
            push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, torso_y, 0.0f,
                      0.0f, -6.0f * kPx, 0.0f, 8.5f * kPx, 12.5f * kPx, 4.5f * kPx,
                      16, 32, 8, 12, 4, skin_layer, body_yaw, body_pitch, 0.0f, 1, 1, 1, hurt, kFlagCutout);
            if (capes_enabled && (e.id % 3 != 2)) {
                const uint32_t cape_layer = kLayerCapeCrimson + (static_cast<uint32_t>(std::abs(e.id)) % 3u);
                const float cape_pitch = 0.08f + stride_mag * 0.55f + std::sin(anim_t * 1.9f + static_cast<float>(e.id)) * (0.025f + 0.03f * limb_amt) + (e.sneaking ? 0.32f : 0.0f);
                push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, 23.2f * kPx + sneak_drop, -2.25f * kPx,
                          0.0f, -8.0f * kPx, -0.55f * kPx, 10.0f * kPx, 16.0f * kPx, 1.0f * kPx,
                          0, 0, 10, 16, 1, cape_layer, body_yaw, cape_pitch, 0.0f, 1, 1, 1, hurt, 0u);
            }
        }

        push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, torso_y, 0.0f,
                  0.0f, 4.0f * kPx, 0.0f, 8.0f * kPx, 8.0f * kPx, 8.0f * kPx,
                  0, 0, 8, 8, 8, skin_layer, head_yaw, head_pitch, 0.0f, 1, 1, 1, hurt, 0u);
        if (lod == 0) {
            push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, torso_y, 0.0f,
                      0.0f, 4.0f * kPx, 0.0f, 9.0f * kPx, 9.0f * kPx, 9.0f * kPx,
                      32, 0, 8, 8, 8, skin_layer, head_yaw, head_pitch, 0.0f, 1, 1, 1, hurt, kFlagCutout);
            const float blink_ph = std::fmod(anim_t + static_cast<float>(e.id) * 1.37f, 4.2f);
            if (blink_ph > 4.06f && e.equipment_id[4] <= 0) {
                push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, torso_y, 0.0f,
                          0.0f, 3.55f * kPx, 4.05f * kPx, 6.2f * kPx, 1.0f * kPx, 0.12f * kPx,
                          0, 0, 1, 1, 1, kLayerWhite, head_yaw, head_pitch, 0.0f,
                          0.78f, 0.56f, 0.42f, hurt, kFlagSolidTint);
            }
        }

        push_part(out, p.x, p.y, p.z, body_yaw, -arm_px, arm_y, 0.0f,
                  0.0f, -4.0f * kPx, 0.0f, 4.0f * kPx, 12.0f * kPx, 4.0f * kPx,
                  40, 16, 4, 12, 4, skin_layer, body_yaw, rarm_pitch, rarm_roll, 1, 1, 1, hurt, 0u);
        push_part(out, p.x, p.y, p.z, body_yaw, arm_px, arm_y, 0.0f,
                  0.0f, -4.0f * kPx, 0.0f, 4.0f * kPx, 12.0f * kPx, 4.0f * kPx,
                  32, 48, 4, 12, 4, skin_layer, body_yaw, larm_pitch, larm_roll, 1, 1, 1, hurt, 0u);
        if (lod == 0) {
            push_part(out, p.x, p.y, p.z, body_yaw, -arm_px, arm_y, 0.0f,
                      0.0f, -4.0f * kPx, 0.0f, 4.5f * kPx, 12.5f * kPx, 4.5f * kPx,
                      40, 32, 4, 12, 4, skin_layer, body_yaw, rarm_pitch, rarm_roll, 1, 1, 1, hurt, kFlagCutout);
            push_part(out, p.x, p.y, p.z, body_yaw, arm_px, arm_y, 0.0f,
                      0.0f, -4.0f * kPx, 0.0f, 4.5f * kPx, 12.5f * kPx, 4.5f * kPx,
                      48, 48, 4, 12, 4, skin_layer, body_yaw, larm_pitch, larm_roll, 1, 1, 1, hurt, kFlagCutout);
        }

        if (lod <= 1) {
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
    }

    if (lod <= 1) {
        push_held_weapon(out, p.x, p.y, p.z, body_yaw, -arm_px, arm_y, 0.0f,
                         rarm_pitch, rarm_roll, e.equipment_id[0], e.equipment_damage[0],
                         e.equipment_rgba[0], e.equipment_enchant_mask, hurt);
    }
}

void push_zombie(std::vector<EntityPartGPU>& out, const Entity& e,
                 const Vec3& p, float body_yaw, float head_yaw, float hurt, float anim_t, float day_factor,
                 float limb_swing, float limb_amt) {
    const float stride = std::sin(limb_swing * 0.6662f) * 1.05f * limb_amt;
    const float arm_bob = std::sin(anim_t * 1.9f + static_cast<float>(e.id)) * 0.05f;
    const float arm_pitch = -1.42f + arm_bob;
    const float lean = (e.hurt_ticks > 0) ? (0.18f * hurt) : 0.04f;
    const float hp = e.pitch * kDegToRad + lean;
    push_part(out, p.x, p.y, p.z, body_yaw, -2.0f * kPx, 12.0f * kPx, 0.0f,
              0.0f, -6.0f * kPx, 0.0f, 4.0f * kPx, 12.0f * kPx, 4.0f * kPx,
              0, 16, 4, 12, 4, kLayerZombie, body_yaw, stride, 0.0f, 1, 1, 1, hurt, 0u);
    push_part(out, p.x, p.y, p.z, body_yaw, 2.0f * kPx, 12.0f * kPx, 0.0f,
              0.0f, -6.0f * kPx, 0.0f, 4.0f * kPx, 12.0f * kPx, 4.0f * kPx,
              0, 16, 4, 12, 4, kLayerZombie, body_yaw, -stride, 0.0f, 1, 1, 1, hurt, kFlagMirrorX);
    push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, 24.0f * kPx, 0.0f,
              0.0f, -6.0f * kPx, 0.0f, 8.0f * kPx, 12.0f * kPx, 4.0f * kPx,
              16, 16, 8, 12, 4, kLayerZombie, body_yaw, lean, 0.0f, 1, 1, 1, hurt, 0u);
    push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, 24.0f * kPx, 0.0f,
              0.0f, 4.0f * kPx, 0.0f, 8.0f * kPx, 8.0f * kPx, 8.0f * kPx,
              0, 0, 8, 8, 8, kLayerZombie, head_yaw, hp, 0.0f, 1, 1, 1, hurt, 0u);
    // Subtle emissive hostile eyes in dim light / night
    const float eg = 0.25f + 0.75f * std::clamp(1.0f - day_factor, 0.0f, 1.0f);
    push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, 24.0f * kPx, 0.0f,
              -2.0f * kPx, 3.6f * kPx, 4.06f * kPx, 1.25f * kPx, 0.55f * kPx, 0.08f * kPx,
              0, 0, 1, 1, 1, kLayerEmissive, head_yaw, hp, 0.0f,
              0.32f * eg, 0.90f * eg, 0.28f * eg, 0.0f, kFlagSolidTint | kFlagEmissive);
    push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, 24.0f * kPx, 0.0f,
              2.0f * kPx, 3.6f * kPx, 4.06f * kPx, 1.25f * kPx, 0.55f * kPx, 0.08f * kPx,
              0, 0, 1, 1, 1, kLayerEmissive, head_yaw, hp, 0.0f,
              0.32f * eg, 0.90f * eg, 0.28f * eg, 0.0f, kFlagSolidTint | kFlagEmissive);
    push_part(out, p.x, p.y, p.z, body_yaw, -6.0f * kPx, 22.0f * kPx, 0.0f,
              0.0f, -4.0f * kPx, 0.0f, 4.0f * kPx, 12.0f * kPx, 4.0f * kPx,
              40, 16, 4, 12, 4, kLayerZombie, body_yaw, arm_pitch, 0.05f, 1, 1, 1, hurt, 0u);
    push_part(out, p.x, p.y, p.z, body_yaw, 6.0f * kPx, 22.0f * kPx, 0.0f,
              0.0f, -4.0f * kPx, 0.0f, 4.0f * kPx, 12.0f * kPx, 4.0f * kPx,
              40, 16, 4, 12, 4, kLayerZombie, body_yaw, arm_pitch - 0.08f, -0.05f, 1, 1, 1, hurt, kFlagMirrorX);
}

void push_skeleton(std::vector<EntityPartGPU>& out, const Entity& e,
                   const Vec3& p, float body_yaw, float head_yaw, float hurt, float anim_t, float day_factor,
                   float limb_swing, float limb_amt) {
    (void)anim_t;
    const float stride = std::sin(limb_swing * 0.6662f) * 1.05f * limb_amt;
    const float lean = (e.hurt_ticks > 0) ? (0.18f * hurt) : 0.0f;
    const float hp = e.pitch * kDegToRad + lean;
    push_part(out, p.x, p.y, p.z, body_yaw, -2.0f * kPx, 12.0f * kPx, 0.0f,
              0.0f, -6.0f * kPx, 0.0f, 2.0f * kPx, 12.0f * kPx, 2.0f * kPx,
              0, 16, 2, 12, 2, kLayerSkeleton, body_yaw, stride, 0.0f, 1, 1, 1, hurt, 0u);
    push_part(out, p.x, p.y, p.z, body_yaw, 2.0f * kPx, 12.0f * kPx, 0.0f,
              0.0f, -6.0f * kPx, 0.0f, 2.0f * kPx, 12.0f * kPx, 2.0f * kPx,
              0, 16, 2, 12, 2, kLayerSkeleton, body_yaw, -stride, 0.0f, 1, 1, 1, hurt, kFlagMirrorX);
    push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, 24.0f * kPx, 0.0f,
              0.0f, -6.0f * kPx, 0.0f, 8.0f * kPx, 12.0f * kPx, 4.0f * kPx,
              16, 16, 8, 12, 4, kLayerSkeleton, body_yaw, lean, 0.0f, 1, 1, 1, hurt, kFlagCutout);
    push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, 24.0f * kPx, 0.0f,
              0.0f, 4.0f * kPx, 0.0f, 8.0f * kPx, 8.0f * kPx, 8.0f * kPx,
              0, 0, 8, 8, 8, kLayerSkeleton, head_yaw, hp, 0.0f, 1, 1, 1, hurt, 0u);
    const float eg = 0.20f + 0.80f * std::clamp(1.0f - day_factor, 0.0f, 1.0f);
    push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, 24.0f * kPx, 0.0f,
              -2.0f * kPx, 3.6f * kPx, 4.06f * kPx, 0.9f * kPx, 0.55f * kPx, 0.08f * kPx,
              0, 0, 1, 1, 1, kLayerEmissive, head_yaw, hp, 0.0f,
              0.70f * eg, 0.88f * eg, 1.0f * eg, 0.0f, kFlagSolidTint | kFlagEmissive);
    push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, 24.0f * kPx, 0.0f,
              2.0f * kPx, 3.6f * kPx, 4.06f * kPx, 0.9f * kPx, 0.55f * kPx, 0.08f * kPx,
              0, 0, 1, 1, 1, kLayerEmissive, head_yaw, hp, 0.0f,
              0.70f * eg, 0.88f * eg, 1.0f * eg, 0.0f, kFlagSolidTint | kFlagEmissive);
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
                  const Vec3& p, float body_yaw, float head_yaw, float hurt, float anim_t, float day_factor,
                  float limb_swing, float limb_amt) {
    (void)anim_t;
    const float s = std::sin(limb_swing * 0.6662f) * 1.1f * limb_amt;
    const float hp = e.pitch * kDegToRad;
    push_part(out, p.x, p.y, p.z, body_yaw, -2.0f * kPx, 6.0f * kPx, 4.0f * kPx,
              0.0f, -3.0f * kPx, 0.0f, 4.0f * kPx, 6.0f * kPx, 4.0f * kPx,
              0, 16, 4, 6, 4, kLayerCreeper, body_yaw, s, 0.0f, 0.84f, 0.88f, 0.84f, hurt, 0u);
    push_part(out, p.x, p.y, p.z, body_yaw, 2.0f * kPx, 6.0f * kPx, 4.0f * kPx,
              0.0f, -3.0f * kPx, 0.0f, 4.0f * kPx, 6.0f * kPx, 4.0f * kPx,
              0, 16, 4, 6, 4, kLayerCreeper, body_yaw, -s, 0.0f, 0.84f, 0.88f, 0.84f, hurt, 0u);
    push_part(out, p.x, p.y, p.z, body_yaw, -2.0f * kPx, 6.0f * kPx, -4.0f * kPx,
              0.0f, -3.0f * kPx, 0.0f, 4.0f * kPx, 6.0f * kPx, 4.0f * kPx,
              0, 16, 4, 6, 4, kLayerCreeper, body_yaw, -s, 0.0f, 0.84f, 0.88f, 0.84f, hurt, 0u);
    push_part(out, p.x, p.y, p.z, body_yaw, 2.0f * kPx, 6.0f * kPx, -4.0f * kPx,
              0.0f, -3.0f * kPx, 0.0f, 4.0f * kPx, 6.0f * kPx, 4.0f * kPx,
              0, 16, 4, 6, 4, kLayerCreeper, body_yaw, s, 0.0f, 0.84f, 0.88f, 0.84f, hurt, 0u);
    push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, 18.0f * kPx, 0.0f,
              0.0f, -6.0f * kPx, 0.0f, 8.0f * kPx, 12.0f * kPx, 4.0f * kPx,
              16, 16, 8, 12, 4, kLayerCreeper, body_yaw, 0.0f, 0.0f, 0.84f, 0.88f, 0.84f, hurt, 0u);
    push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, 18.0f * kPx, 0.0f,
              0.0f, 4.0f * kPx, 0.0f, 8.0f * kPx, 8.0f * kPx, 8.0f * kPx,
              0, 0, 8, 8, 8, kLayerCreeper, head_yaw, hp, 0.0f, 0.84f, 0.88f, 0.84f, hurt, 0u);
    if (day_factor < 0.72f) {
        const float eg = std::clamp((0.72f - day_factor) / 0.5f, 0.0f, 1.0f);
        push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, 18.0f * kPx, 0.0f,
                  -2.0f * kPx, 4.8f * kPx, 4.06f * kPx, 1.1f * kPx, 0.9f * kPx, 0.08f * kPx,
                  0, 0, 1, 1, 1, kLayerEmissive, head_yaw, hp, 0.0f,
                  0.40f * eg, 1.0f * eg, 0.35f * eg, 0.0f, kFlagSolidTint | kFlagEmissive);
        push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, 18.0f * kPx, 0.0f,
                  2.0f * kPx, 4.8f * kPx, 4.06f * kPx, 1.1f * kPx, 0.9f * kPx, 0.08f * kPx,
                  0, 0, 1, 1, 1, kLayerEmissive, head_yaw, hp, 0.0f,
                  0.40f * eg, 1.0f * eg, 0.35f * eg, 0.0f, kFlagSolidTint | kFlagEmissive);
    }
}

void push_villager(std::vector<EntityPartGPU>& out, const Entity& e,
                   const Vec3& p, float body_yaw, float head_yaw, float hurt, float anim_t,
                   float limb_swing, float limb_amt) {
    (void)anim_t;
    const float stride = std::sin(limb_swing * 0.6662f) * 0.9f * limb_amt;
    push_part(out, p.x, p.y, p.z, body_yaw, -2.0f * kPx, 12.0f * kPx, 0.0f,
              0.0f, -6.0f * kPx, 0.0f, 4.0f * kPx, 12.0f * kPx, 4.0f * kPx,
              0, 22, 4, 12, 4, kLayerVillager, body_yaw, stride, 0.0f, 1, 1, 1, hurt, 0u);
    push_part(out, p.x, p.y, p.z, body_yaw, 2.0f * kPx, 12.0f * kPx, 0.0f,
              0.0f, -6.0f * kPx, 0.0f, 4.0f * kPx, 12.0f * kPx, 4.0f * kPx,
              0, 22, 4, 12, 4, kLayerVillager, body_yaw, -stride, 0.0f, 1, 1, 1, hurt, kFlagMirrorX);
    push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, 24.0f * kPx, 0.0f,
              0.0f, -6.0f * kPx, 0.0f, 8.0f * kPx, 12.0f * kPx, 6.0f * kPx,
              16, 20, 8, 12, 6, kLayerVillager, body_yaw, 0.0f, 0.0f, 1, 1, 1, hurt, 0u);
    push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, 24.0f * kPx, 0.0f,
              0.0f, -9.0f * kPx, 0.0f, 9.0f * kPx, 18.0f * kPx, 7.0f * kPx,
              0, 38, 8, 18, 6, kLayerVillager, body_yaw, 0.0f, 0.0f, 1, 1, 1, hurt, kFlagCutout);
    push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, 24.0f * kPx, 0.0f,
              0.0f, 5.0f * kPx, 0.0f, 8.0f * kPx, 10.0f * kPx, 8.0f * kPx,
              0, 0, 8, 10, 8, kLayerVillager, head_yaw, e.pitch * kDegToRad, 0.0f, 1, 1, 1, hurt, 0u);
    push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, 24.0f * kPx, 0.0f,
              0.0f, 5.0f * kPx, 0.0f, 9.0f * kPx, 11.0f * kPx, 9.0f * kPx,
              32, 0, 8, 10, 8, kLayerVillager, head_yaw, e.pitch * kDegToRad, 0.0f, 1, 1, 1, hurt, kFlagCutout);
    push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, 24.0f * kPx, 0.0f,
              0.0f, 2.0f * kPx, 5.0f * kPx, 2.0f * kPx, 4.0f * kPx, 2.0f * kPx,
              24, 0, 2, 4, 2, kLayerVillager, head_yaw, e.pitch * kDegToRad, 0.0f, 1, 1, 1, hurt, 0u);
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

    // Minimal clean fallback 64x64x16 texture array
    constexpr uint32_t R = 64, L = 16;
    std::vector<uint8_t> fb(static_cast<size_t>(R) * R * L * 4u, 255u);
    for (uint32_t layer = 0; layer < 15; ++layer) {
        uint8_t rgb[3] = {180, 140, 110};
        if (layer == 4) { rgb[0] = 85; rgb[1] = 140; rgb[2] = 75; }
        else if (layer == 5) { rgb[0] = 215; rgb[1] = 215; rgb[2] = 215; }
        else if (layer == 6) { rgb[0] = 60; rgb[1] = 185; rgb[2] = 65; }
        else if (layer == 7) { rgb[0] = 140; rgb[1] = 100; rgb[2] = 72; }
        else if (layer == 8) { rgb[0] = 60; rgb[1] = 225; rgb[2] = 215; }
        else if (layer == 9) { rgb[0] = 195; rgb[1] = 202; rgb[2] = 214; }
        else if (layer == 10) { rgb[0] = 248; rgb[1] = 210; rgb[2] = 56; }
        else if (layer == 12) { rgb[0] = 165; rgb[1] = 28; rgb[2] = 32; }
        else if (layer == 13) { rgb[0] = 28; rgb[1] = 58; rgb[2] = 145; }
        else if (layer == 14) { rgb[0] = 48; rgb[1] = 155; rgb[2] = 58; }
        else if (layer == 11) { continue; }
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
    program_ = gl::build_or_load_cached_program("entity_skinned_v7", kEntityVS, kEntityFS);
    if (!program_) return false;
    pvp_program_ = gl::build_or_load_cached_program("entity_skinned_pvp_v2", kEntityVS, kEntityPvpFS);
    if (!pvp_program_) return false;
    pvp_vp_ = gl::glGetUniformLocation(pvp_program_, "uViewProj");
    pvp_eye_ = gl::glGetUniformLocation(pvp_program_, "uEyePos");
    pvp_sun_dir_ = gl::glGetUniformLocation(pvp_program_, "uSunDir");
    pvp_sun_col_ = gl::glGetUniformLocation(pvp_program_, "uSunColor");
    pvp_sky_zen_ = gl::glGetUniformLocation(pvp_program_, "uSkyZenith");
    pvp_sky_hor_ = gl::glGetUniformLocation(pvp_program_, "uSkyHorizon");
    pvp_ground_col_ = gl::glGetUniformLocation(pvp_program_, "uGroundBounce");
    pvp_fog_params_ = gl::glGetUniformLocation(pvp_program_, "uFogParams");
    pvp_direct_exp_ = gl::glGetUniformLocation(pvp_program_, "uDirectExp");
    shadow_program_ = gl::build_or_load_cached_program("entity_shadow_v1", kEntityShadowVS, kEntityShadowFS);
    if (!shadow_program_) return false;
    hand_item_prog_ = gl::build_or_load_cached_program("entity_hand_item_v3", kHandItemVS, kHandItemFS);
    if (!hand_item_prog_) return false;
    hi_vp_ = gl::glGetUniformLocation(hand_item_prog_, "uViewProj");
    hi_piv_ = gl::glGetUniformLocation(hand_item_prog_, "uPivot");
    hi_ypr_ = gl::glGetUniformLocation(hand_item_prog_, "uYpr");
    hi_scale_ = gl::glGetUniformLocation(hand_item_prog_, "uScale");
    hi_mode_ = gl::glGetUniformLocation(hand_item_prog_, "uMode");
    hi_uv_ = gl::glGetUniformLocation(hand_item_prog_, "uUVRect");
    hi_layers_ = gl::glGetUniformLocation(hand_item_prog_, "uLayers");
    hi_tint_ = gl::glGetUniformLocation(hand_item_prog_, "uTint");
    hi_sun_ = gl::glGetUniformLocation(hand_item_prog_, "uSunColor");
    hi_amb_ = gl::glGetUniformLocation(hand_item_prog_, "uAmbient");
    hi_enc_ = gl::glGetUniformLocation(hand_item_prog_, "uEnchanted");
    hi_time_ = gl::glGetUniformLocation(hand_item_prog_, "uTime");
    hi_direct_exp_ = gl::glGetUniformLocation(hand_item_prog_, "uDirectExp");
    gl::glCreateVertexArrays(1, &hand_item_vao_);

    u_view_proj_loc_ = gl::glGetUniformLocation(program_, "uViewProj");
    u_light_vp_loc_ = gl::glGetUniformLocation(program_, "uLightVP");
    u_shadow_en_loc_ = gl::glGetUniformLocation(program_, "uShadowEnabled");
    u_eye_loc_ = gl::glGetUniformLocation(program_, "uEyePos");
    u_sun_dir_loc_ = gl::glGetUniformLocation(program_, "uSunDir");
    u_sun_col_loc_ = gl::glGetUniformLocation(program_, "uSunColor");
    u_sky_zen_loc_ = gl::glGetUniformLocation(program_, "uSkyZenith");
    u_sky_hor_loc_ = gl::glGetUniformLocation(program_, "uSkyHorizon");
    u_ground_col_loc_ = gl::glGetUniformLocation(program_, "uGroundBounce");
    u_fog_params_loc_ = gl::glGetUniformLocation(program_, "uFogParams");
    u_dyn_count_loc_ = gl::glGetUniformLocation(program_, "uDynLightCount");
    u_dyn_pos_r_loc_ = gl::glGetUniformLocation(program_, "uDynLightPosR");
    u_dyn_col_loc_ = gl::glGetUniformLocation(program_, "uDynLightCol");
    u_direct_exp_loc_ = gl::glGetUniformLocation(program_, "uDirectExp");
    u_sh_light_vp_loc_ = gl::glGetUniformLocation(shadow_program_, "uLightVP");

    if (!load_skin_array(skin_pack_path)) return false;

    const GLbitfield flags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
    const GLsizeiptr bytes = static_cast<GLsizeiptr>((kInFlight * kMaxBoxes + kMaxHandBoxes) * sizeof(EntityPartGPU));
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

    staging_.reserve(640u);
    hand_staging_.reserve(kMaxHandBoxes);
    visible_nametags_.reserve(48u);
    return true;
}

void EntityRenderer::destroy() {
    staging_.clear();
    hand_staging_.clear();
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
    if (hand_item_vao_) { gl::glDeleteVertexArrays(1, &hand_item_vao_); hand_item_vao_ = 0; }
    if (skin_tex_) { gl::glDeleteTextures(1, &skin_tex_); skin_tex_ = 0; }
    if (hand_item_prog_) { gl::glDeleteProgram(hand_item_prog_); hand_item_prog_ = 0; }
    if (shadow_program_) { gl::glDeleteProgram(shadow_program_); shadow_program_ = 0; }
    if (pvp_program_) { gl::glDeleteProgram(pvp_program_); pvp_program_ = 0; }
    if (program_) { gl::glDeleteProgram(program_); program_ = 0; }
}

void EntityRenderer::prepare_entities(
    const Frustum* frustum, const Vec3& eye,
    EntityManager& entities, double alpha,
    int32_t self_eid, uint32_t frame_slot,
    const ChunkWorld* world, const BlockPalette* pal,
    bool entity_culling, int render_distance,
    float anim_time_sec, bool capes_enabled, float day_factor) {
    last_box_count_ = 0;
    last_shadow_box_count_ = 0;
    staging_.clear();
    shadow_staging_.clear();
    visible_nametags_.clear();
    if (!ring_ptr_ || !skin_tex_) return;

    const float player_max_d = std::max(64.0f, static_cast<float>(render_distance) * 16.0f + 8.0f);
    const float player_max_d2 = player_max_d * player_max_d;
    constexpr float kMobMaxD2 = 48.0f * 48.0f;
    constexpr float kSmallMaxD2 = 32.0f * 32.0f;
    constexpr float kTagPlayerD2 = 32.0f * 32.0f;
    constexpr float kTagOtherD2 = 24.0f * 24.0f;
    constexpr float kShadowMaxD2 = 24.0f * 24.0f;
    int shadow_ents = 0;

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
            if (may_tag && frustum) {
                const float pad = 0.5f;
                if (frustum->aabb_visible(p.x - pad, p.y - 0.1f, p.z - pad,
                                          p.x + pad, p.y + e.height + 0.5f, p.z + pad) &&
                    (!entity_culling || !world || !pal ||
                     check_entity_occluded_cached(e, eye, alpha, *world, *pal))) {
                    visible_nametags_.push_back(&e);
                }
            }
            continue;
        }
        const bool has_any_eq = (e.equipment_id[0] > 0 || e.equipment_id[1] > 0 ||
                                 e.equipment_id[2] > 0 || e.equipment_id[3] > 0 || e.equipment_id[4] > 0);
        if (e.invisible && (!is_player || !has_any_eq)) continue;
        if (shadow_staging_.size() + staging_.size() + 30u >= kMaxBoxes) continue;

        const float max_d2 = is_player
            ? player_max_d2
            : ((e.kind == Entity::Kind::ITEM || is_stand) ? kSmallMaxD2 : kMobMaxD2);
        if (d2 > max_d2) continue;

        const float pad = std::max(e.half_width, 0.5f) + 0.5f;
        if (frustum && !frustum->aabb_visible(p.x - pad, p.y - 0.1f, p.z - pad,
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
        const float limb_amt = e.prev_limb_swing_amount + (e.limb_swing_amount - e.prev_limb_swing_amount) * static_cast<float>(alpha);
        const float limb_sw = e.limb_swing - e.limb_swing_amount * (1.0f - static_cast<float>(alpha));

        // Lobby 100+ FPS LOD & shadow-caster cap (<=12 entities within 24m)
        const int lod = (d2 > 48.0f * 48.0f) ? 2 : ((d2 > 14.0f * 14.0f) ? 1 : 0);
        const bool casts_shadow = (d2 <= kShadowMaxD2 && shadow_ents < 12 && shadow_staging_.size() + 24u < 256u);
        auto& dst = casts_shadow ? shadow_staging_ : staging_;
        if (casts_shadow) ++shadow_ents;

        if (is_player) {
            push_humanoid_player(dst, e, p, body_yaw, head_yaw, hurt, anim_time_sec, !e.invisible, capes_enabled, limb_sw, limb_amt, lod);
        } else if (is_mob) {
            if (e.mob_type == 50) push_creeper(dst, e, p, body_yaw, head_yaw, hurt, anim_time_sec, day_factor, limb_sw, limb_amt);
            else if (e.mob_type == 51) push_skeleton(dst, e, p, body_yaw, head_yaw, hurt, anim_time_sec, day_factor, limb_sw, limb_amt);
            else if (e.mob_type == 120) push_villager(dst, e, p, body_yaw, head_yaw, hurt, anim_time_sec, limb_sw, limb_amt);
            else push_zombie(dst, e, p, body_yaw, head_yaw, hurt, anim_time_sec, day_factor, limb_sw, limb_amt);
        } else if (is_stand && !e.invisible) {
            push_part(dst, p.x, p.y, p.z, body_yaw, 0.0f, 0.0f, 0.0f,
                      0.0f, e.height * 0.5f, 0.0f, e.half_width * 1.4f, e.height, 0.22f,
                      0, 0, 1, 1, 1, kLayerWhite, body_yaw, 0.0f, 0.0f,
                      0.72f, 0.58f, 0.38f, hurt, kFlagSolidTint);
        } else if (e.kind == Entity::Kind::ITEM || e.kind == Entity::Kind::PROJECTILE) {
            const bool is_proj = (e.kind == Entity::Kind::PROJECTILE);
            push_part(dst, p.x, p.y, p.z, body_yaw, 0.0f, e.height * 0.5f, 0.0f,
                      0.0f, 0.0f, 0.0f, e.half_width * 2.0f, e.height, e.half_width * 2.0f,
                      0, 0, 1, 1, 1, kLayerWhite, body_yaw, 0.0f, 0.0f,
                      is_proj ? 0.30f : 1.00f, is_proj ? 0.90f : 0.82f, is_proj ? 1.00f : 0.24f,
                      0.0f, kFlagSolidTint);
        }
    }

    last_shadow_box_count_ = static_cast<uint32_t>(shadow_staging_.size());
    const uint32_t far_count = static_cast<uint32_t>(staging_.size());
    const uint32_t count = last_shadow_box_count_ + far_count;
    last_box_count_ = count;
    if (count == 0u) return;

    const uint32_t slot = frame_slot % kInFlight;
    EntityPartGPU* base = ring_ptr_ + static_cast<size_t>(slot) * kMaxBoxes;
    if (last_shadow_box_count_ > 0u) {
        std::memcpy(base, shadow_staging_.data(),
                    static_cast<size_t>(last_shadow_box_count_) * sizeof(EntityPartGPU));
    }
    if (far_count > 0u) {
        std::memcpy(base + last_shadow_box_count_, staging_.data(),
                    static_cast<size_t>(far_count) * sizeof(EntityPartGPU));
    }
}

void EntityRenderer::draw_shadow(const Mat4& light_vp, uint32_t frame_slot) {
    if (last_shadow_box_count_ == 0u || !shadow_program_ || !vao_) return;
    const uint32_t slot = frame_slot % kInFlight;
    gl::glUseProgram(shadow_program_);
    gl::glUniformMatrix4fv(u_sh_light_vp_loc_, 1, GL_FALSE, light_vp.m);
    gl::glBindVertexArray(vao_);
    gl::glDrawElementsInstancedBaseInstance(
        GL_TRIANGLES, 36, GL_UNSIGNED_BYTE, nullptr,
        static_cast<GLsizei>(last_shadow_box_count_),
        slot * kMaxBoxes);
}

void EntityRenderer::draw_prepared(
    const Mat4& view_proj, const Vec3& eye, uint32_t frame_slot,
    const EntityLightParams* light) {
    if (last_box_count_ == 0u || !ring_ptr_ || !skin_tex_) return;
    const uint32_t slot = frame_slot % kInFlight;

    EntityLightParams dl{};
    const EntityLightParams& lp = light ? *light : dl;

    gl::glEnable(GL_DEPTH_TEST);
    gl::glDepthFunc(GL_GREATER);
    gl::glDepthMask(GL_TRUE);
    gl::glEnable(GL_CULL_FACE);
    gl::glCullFace(GL_BACK);
    gl::glFrontFace(GL_CCW);

    const bool use_pvp_prog = (!lp.shadows_active || lp.shadow_tex == 0u) && lp.dyn_light_count == 0 && pvp_program_ != 0u;
    if (use_pvp_prog) {
        gl::glUseProgram(pvp_program_);
        gl::glUniformMatrix4fv(pvp_vp_, 1, GL_FALSE, view_proj.m);
        gl::glUniform3f(pvp_eye_, eye.x, eye.y, eye.z);
        gl::glUniform3f(pvp_sun_dir_, lp.sun_dir.x, lp.sun_dir.y, lp.sun_dir.z);
        gl::glUniform3f(pvp_sun_col_, lp.sun_col.x, lp.sun_col.y, lp.sun_col.z);
        gl::glUniform3f(pvp_sky_zen_, lp.sky_zen.x, lp.sky_zen.y, lp.sky_zen.z);
        gl::glUniform3f(pvp_sky_hor_, lp.sky_hor.x, lp.sky_hor.y, lp.sky_hor.z);
        gl::glUniform3f(pvp_ground_col_, lp.ground_col.x, lp.ground_col.y, lp.ground_col.z);
        gl::glUniform2f(pvp_fog_params_, lp.fog_inv, lp.fog_bias);
        if (pvp_direct_exp_ >= 0) gl::glUniform1f(pvp_direct_exp_, lp.direct_exp);
    } else {
        gl::glUseProgram(program_);
        gl::glUniformMatrix4fv(u_view_proj_loc_, 1, GL_FALSE, view_proj.m);
        gl::glUniformMatrix4fv(u_light_vp_loc_, 1, GL_FALSE, lp.light_vp.m);
        gl::glUniform1f(u_shadow_en_loc_, (lp.shadows_active && lp.shadow_tex != 0u) ? 1.0f : 0.0f);
        gl::glUniform3f(u_eye_loc_, eye.x, eye.y, eye.z);
        gl::glUniform3f(u_sun_dir_loc_, lp.sun_dir.x, lp.sun_dir.y, lp.sun_dir.z);
        gl::glUniform3f(u_sun_col_loc_, lp.sun_col.x, lp.sun_col.y, lp.sun_col.z);
        gl::glUniform3f(u_sky_zen_loc_, lp.sky_zen.x, lp.sky_zen.y, lp.sky_zen.z);
        gl::glUniform3f(u_sky_hor_loc_, lp.sky_hor.x, lp.sky_hor.y, lp.sky_hor.z);
        gl::glUniform3f(u_ground_col_loc_, lp.ground_col.x, lp.ground_col.y, lp.ground_col.z);
        gl::glUniform2f(u_fog_params_loc_, lp.fog_inv, lp.fog_bias);

        const int n_lights = std::clamp(lp.dyn_light_count, 0, 4);
        float pos_r[16]{};
        float cols[16]{};
        for (int i = 0; i < n_lights; ++i) {
            pos_r[i * 4 + 0] = lp.dyn_lights[i].pos.x;
            pos_r[i * 4 + 1] = lp.dyn_lights[i].pos.y;
            pos_r[i * 4 + 2] = lp.dyn_lights[i].pos.z;
            pos_r[i * 4 + 3] = 1.0f / std::max(0.25f, lp.dyn_lights[i].radius * lp.dyn_lights[i].radius);
            cols[i * 4 + 0] = lp.dyn_lights[i].color.x;
            cols[i * 4 + 1] = lp.dyn_lights[i].color.y;
            cols[i * 4 + 2] = lp.dyn_lights[i].color.z;
            cols[i * 4 + 3] = lp.dyn_lights[i].intensity;
        }
        gl::glUniform1i(u_dyn_count_loc_, n_lights);
        gl::glUniform4fv(u_dyn_pos_r_loc_, 4, pos_r);
        gl::glUniform4fv(u_dyn_col_loc_, 4, cols);
        if (u_direct_exp_loc_ >= 0) gl::glUniform1f(u_direct_exp_loc_, lp.direct_exp);
    }

    gl::glBindTextureUnit(0, skin_tex_);
    if (lp.shadows_active && lp.shadow_tex != 0u) {
        gl::glBindTextureUnit(4, lp.shadow_tex);
    }
    gl::glBindVertexArray(vao_);
    gl::glDrawElementsInstancedBaseInstance(
        GL_TRIANGLES, 36, GL_UNSIGNED_BYTE, nullptr,
        static_cast<GLsizei>(last_box_count_),
        slot * kMaxBoxes);
}

void EntityRenderer::render(
    const Mat4& view_proj, const Frustum& frustum, const Vec3& eye,
    EntityManager& entities, double alpha, bool /*blobbies*/,
    int32_t self_eid, uint32_t frame_slot,
    const ChunkWorld* world, const BlockPalette* pal,
    bool entity_culling, int render_distance,
    const EntityLightParams* light, float anim_time_sec) {
    const bool capes = light ? light->capes_enabled : true;
    const float day_f = light ? light->day_factor : 1.0f;
    prepare_entities(&frustum, eye, entities, alpha, self_eid, frame_slot,
                     world, pal, entity_culling, render_distance, anim_time_sec, capes, day_f);
    draw_prepared(view_proj, eye, frame_slot, light);
}

void EntityRenderer::render_first_person_hand(
    uint32_t win_w, uint32_t win_h,
    int16_t held_item_id, int16_t held_damage,
    uint32_t held_dye_rgba, bool enchanted,
    float swing_progress, float walk_bob, float anim_time_sec,
    uint32_t /*frame_slot*/, const EntityLightParams* light,
    uint32_t item_atlas_tex, const IconUV* held_uv,
    uint32_t block_albedo_arr, const BlockPalette* pal) {
    if (!ring_ptr_ || !skin_tex_) return;
    hand_staging_.clear();

    const float sp = std::clamp(swing_progress, 0.0f, 1.0f);
    const float sw_sin = std::sin(sp * 3.14159265f);
    const float sw_sq = std::sin(std::sqrt(sp) * 3.14159265f);
    const float bob_x = std::sin(walk_bob * 0.5f) * 0.024f + std::sin(anim_time_sec * 1.4f) * 0.004f;
    const float bob_y = std::fabs(std::cos(walk_bob * 0.5f)) * 0.022f + std::cos(anim_time_sec * 1.1f) * 0.004f;

    // Upright right-hand view-space pose: +Y (blue sleeve) goes BACK into bottom-right shoulder,
    // while -Y (bare skin fist) extends FORWARD gripping the held item like vanilla 1.8.9!
    const float arm_x = 0.42f - sw_sq * 0.28f + bob_x;
    const float arm_y = -0.36f + sw_sin * 0.14f - bob_y;
    const float arm_z = -0.68f - sw_sin * 0.10f;
    const float arm_pitch = 0.88f + sw_sq * 0.55f;
    const float arm_yaw = 0.28f - sw_sq * 0.48f;
    const float arm_roll = -0.14f + sw_sin * 0.26f;

    push_part(hand_staging_, arm_x, arm_y, arm_z, 0.0f, 0.0f, 0.0f, 0.0f,
              0.0f, -0.04f, 0.0f, 0.19f, 0.56f, 0.19f,
              40, 16, 4, 12, 4, kLayerSteve, arm_yaw, arm_pitch, arm_roll, 1, 1, 1, 0.0f, 0u);
    push_part(hand_staging_, arm_x, arm_y, arm_z, 0.0f, 0.0f, 0.0f, 0.0f,
              0.0f, -0.04f, 0.0f, 0.21f, 0.58f, 0.21f,
              40, 32, 4, 12, 4, kLayerSteve, arm_yaw, arm_pitch, arm_roll, 1, 1, 1, 0.0f, kFlagCutout);

    const bool is_block_item = (held_item_id >= 1 && held_item_id < 256 &&
                                held_item_id != 6 && held_item_id != 27 && held_item_id != 28 &&
                                held_item_id != 30 && held_item_id != 31 && held_item_id != 32 &&
                                held_item_id != 37 && held_item_id != 38 && held_item_id != 39 &&
                                held_item_id != 40 && held_item_id != 50 && held_item_id != 51 &&
                                held_item_id != 55 && held_item_id != 59 && held_item_id != 63 &&
                                held_item_id != 64 && held_item_id != 65 && held_item_id != 66 &&
                                held_item_id != 68 && held_item_id != 69 && held_item_id != 71 &&
                                held_item_id != 75 && held_item_id != 76 && held_item_id != 83 &&
                                held_item_id != 96 && held_item_id != 101 && held_item_id != 102 &&
                                held_item_id != 104 && held_item_id != 105 && held_item_id != 106 &&
                                held_item_id != 111 && held_item_id != 115 && held_item_id != 117 &&
                                held_item_id != 131 && held_item_id != 132 && held_item_id != 140 &&
                                held_item_id != 141 && held_item_id != 142 && held_item_id != 157 &&
                                held_item_id != 160 && held_item_id != 167 && held_item_id != 175 &&
                                held_item_id != 176 && held_item_id != 177 &&
                                !(held_item_id >= 193 && held_item_id <= 197));

    const bool can_draw_block_tex = (is_block_item && block_albedo_arr != 0u && pal != nullptr);
    const bool can_draw_sprite_tex = (!is_block_item && held_item_id > 0 && item_atlas_tex != 0u && held_uv != nullptr && hand_item_prog_ != 0u);

    const uint32_t count = static_cast<uint32_t>(std::min<size_t>(hand_staging_.size(), kMaxHandBoxes));
    if (count == 0u) return;
    std::memcpy(ring_ptr_ + kHandBaseOffset, hand_staging_.data(), static_cast<size_t>(count) * sizeof(EntityPartGPU));

    const float aspect = static_cast<float>(win_w) / static_cast<float>(std::max(1u, win_h));
    const Mat4 vp = mat4_perspective_reversed_z(68.0f * kDegToRad, aspect, 0.05f, 10.0f);

    EntityLightParams dl{};
    const EntityLightParams& lp = light ? *light : dl;

    const float zero_depth = 0.0f;
    gl::glDisable(GL_BLEND);
    gl::glDepthMask(GL_TRUE);
    gl::glClearBufferfv(GL_DEPTH, 0, &zero_depth);
    gl::glEnable(GL_DEPTH_TEST);
    gl::glDepthFunc(GL_GREATER);
    gl::glEnable(GL_CULL_FACE);
    gl::glCullFace(GL_BACK);
    gl::glFrontFace(GL_CCW);

    gl::glUseProgram(program_);
    gl::glUniformMatrix4fv(u_view_proj_loc_, 1, GL_FALSE, vp.m);
    gl::glUniform1f(u_shadow_en_loc_, 0.0f);
    gl::glUniform3f(u_eye_loc_, 0.0f, 0.0f, 0.0f);
    gl::glUniform3f(u_sun_dir_loc_, 0.35f, 0.85f, 0.40f);
    gl::glUniform3f(u_sun_col_loc_, lp.sun_col.x * 0.65f + 0.35f, lp.sun_col.y * 0.65f + 0.35f, lp.sun_col.z * 0.65f + 0.35f);
    gl::glUniform3f(u_sky_zen_loc_, lp.sky_zen.x, lp.sky_zen.y, lp.sky_zen.z);
    gl::glUniform3f(u_sky_hor_loc_, lp.sky_hor.x, lp.sky_hor.y, lp.sky_hor.z);
    gl::glUniform3f(u_ground_col_loc_, lp.ground_col.x, lp.ground_col.y, lp.ground_col.z);
    gl::glUniform2f(u_fog_params_loc_, 0.0f, 0.0f);
    if (u_direct_exp_loc_ >= 0) gl::glUniform1f(u_direct_exp_loc_, lp.direct_exp);
    gl::glUniform1i(u_dyn_count_loc_, held_item_id == 50 ? 1 : 0);
    if (held_item_id == 50) {
        float pr[16] = {arm_x - 0.14f, arm_y + 0.36f, arm_z - 0.24f, 1.0f / (4.0f * 4.0f)};
        float cl[16] = {1.0f, 0.72f, 0.34f, 1.35f};
        gl::glUniform4fv(u_dyn_pos_r_loc_, 4, pr);
        gl::glUniform4fv(u_dyn_col_loc_, 4, cl);
    }

    gl::glBindTextureUnit(0, skin_tex_);
    gl::glBindVertexArray(vao_);
    gl::glDrawElementsInstancedBaseInstance(
        GL_TRIANGLES, 36, GL_UNSIGNED_BYTE, nullptr,
        static_cast<GLsizei>(count),
        kHandBaseOffset);

    if (held_item_id > 0 && hand_item_prog_ != 0u && (can_draw_block_tex || can_draw_sprite_tex)) {
        float tr = 1.0f, tg = 1.0f, tb = 1.0f, ta = 1.0f;
        if (held_dye_rgba != 0) unpack_rgba_f(held_dye_rgba, tr, tg, tb, ta);
        else if (held_item_id == 2 || held_item_id == 18 || held_item_id == 31 || held_item_id == 161) {
            tr = 0.56f; tg = 0.86f; tb = 0.42f;
        } else if (held_uv && held_uv->tint_fallback) {
            unpack_rgba_f(item_meta_for(held_item_id, held_damage).rgba, tr, tg, tb, ta);
        }

        const bool is_tool = (held_item_id >= 256 && held_item_id <= 258) ||
                             (held_item_id >= 267 && held_item_id <= 279) ||
                             (held_item_id >= 283 && held_item_id <= 286) ||
                             (held_item_id >= 290 && held_item_id <= 294) ||
                             held_item_id == 261 || held_item_id == 346 || held_item_id == 359 || held_item_id == 50;

        gl::glUseProgram(hand_item_prog_);
        gl::glUniformMatrix4fv(hi_vp_, 1, GL_FALSE, vp.m);
        gl::glUniform3f(hi_sun_, lp.sun_col.x * 0.65f + 0.35f, lp.sun_col.y * 0.65f + 0.35f, lp.sun_col.z * 0.65f + 0.35f);
        gl::glUniform3f(hi_amb_, (lp.sky_zen.x + lp.sky_hor.x) * 0.35f + 0.14f,
                        (lp.sky_zen.y + lp.sky_hor.y) * 0.35f + 0.14f,
                        (lp.sky_zen.z + lp.sky_hor.z) * 0.35f + 0.14f);
        gl::glUniform3f(hi_tint_, tr, tg, tb);
        gl::glUniform1f(hi_enc_, enchanted ? 1.0f : 0.0f);
        gl::glUniform1f(hi_time_, anim_time_sec);
        if (hi_direct_exp_ >= 0) gl::glUniform1f(hi_direct_exp_, lp.direct_exp);
        gl::glBindVertexArray(hand_item_vao_);

        if (can_draw_block_tex) {
            const uint16_t bst = static_cast<uint16_t>(((held_item_id & 0xFF) << 4) | (held_damage & 0xF));
            // Face order in kHandItemVS: +Z(4), -Z(5), +X(0), -X(1), +Y(2), -Y(3)
            const int layers[6] = {
                static_cast<int>(pal->layer_for_face(bst, 4) == 0xFFFFu ? 0 : pal->layer_for_face(bst, 4)),
                static_cast<int>(pal->layer_for_face(bst, 5) == 0xFFFFu ? 0 : pal->layer_for_face(bst, 5)),
                static_cast<int>(pal->layer_for_face(bst, 0) == 0xFFFFu ? 0 : pal->layer_for_face(bst, 0)),
                static_cast<int>(pal->layer_for_face(bst, 1) == 0xFFFFu ? 0 : pal->layer_for_face(bst, 1)),
                static_cast<int>(pal->layer_for_face(bst, 2) == 0xFFFFu ? 0 : pal->layer_for_face(bst, 2)),
                static_cast<int>(pal->layer_for_face(bst, 3) == 0xFFFFu ? 0 : pal->layer_for_face(bst, 3)),
            };
            gl::glUniform1i(hi_mode_, 1);
            gl::glUniform1iv(hi_layers_, 6, layers);
            // Grass block only tints +Y top face softly here (keep side dirt warm, avoid green dirt)
            if (held_item_id == 2) gl::glUniform3f(hi_tint_, 0.72f, 0.90f, 0.60f);
            gl::glUniform3f(hi_piv_, arm_x - 0.09f, arm_y + 0.13f, arm_z - 0.14f);
            gl::glUniform3f(hi_ypr_, 0.78f - sw_sq * 0.45f, 0.30f - sw_sq * 0.40f, 0.06f);
            gl::glUniform3f(hi_scale_, 0.23f, 0.23f, 0.23f);
            gl::glBindTextureUnit(1, block_albedo_arr);
            gl::glDrawArrays(GL_TRIANGLES, 0, 36);
        } else {
            // Real 64x Faithful item PNG from HudRenderer's 1024x640 atlas (v * 0.8f matches HudRenderer::push_textured_rect!)
            constexpr float kVScale = 512.0f / 640.0f;
            gl::glUniform1i(hi_mode_, 0);
            gl::glUniform4f(hi_uv_, held_uv->u0, held_uv->v0 * kVScale, held_uv->u1, held_uv->v1 * kVScale);
            if (is_tool) {
                gl::glUniform3f(hi_piv_, arm_x - 0.08f, arm_y + 0.16f, arm_z - 0.12f);
                gl::glUniform3f(hi_ypr_, 0.50f - sw_sq * 0.65f, -0.10f - sw_sq * 0.95f, -0.12f + sw_sin * 0.25f);
                gl::glUniform3f(hi_scale_, 0.38f, 0.38f, 1.0f);
            } else {
                gl::glUniform3f(hi_piv_, arm_x - 0.06f, arm_y + 0.12f, arm_z - 0.12f);
                gl::glUniform3f(hi_ypr_, 0.24f - sw_sq * 0.40f, -0.08f - sw_sq * 0.40f, 0.04f);
                gl::glUniform3f(hi_scale_, 0.26f, 0.26f, 1.0f);
            }
            gl::glDisable(GL_CULL_FACE);
            gl::glBindTextureUnit(0, item_atlas_tex);
            gl::glDrawArrays(GL_TRIANGLES, 0, 18);
            gl::glEnable(GL_CULL_FACE);
        }
    }
}

}  // namespace ss
