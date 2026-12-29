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
[[maybe_unused]] constexpr uint32_t kLayerSteve = 0;
constexpr uint32_t kLayerZombie       = 4;
constexpr uint32_t kLayerSkeleton     = 5;
constexpr uint32_t kLayerCreeper      = 6;
constexpr uint32_t kLayerVillager     = 7;
constexpr uint32_t kLayerArmorDiamond = 8;
constexpr uint32_t kLayerArmorIron    = 9;
constexpr uint32_t kLayerArmorGold    = 10;
constexpr uint32_t kLayerWhite        = 11;
constexpr uint32_t kLayerCapeCrimson  = 12;
[[maybe_unused]] constexpr uint32_t kLayerCapeCobalt   = 13;
[[maybe_unused]] constexpr uint32_t kLayerCapeCreeper  = 14;
constexpr uint32_t kLayerEmissive     = 15;

const char* kHandItemVS = R"GLSL(#version 460 core
uniform mat4 uMVP;
uniform mat4 uModel;
uniform mat3 uNormalMat;
uniform int uMode;       // 0 = extruded 2D pack item sprite, 1 = 3D textured block cube, 2 = Steve right arm, 3 = arm outer sleeve
uniform int uSlices;     // 7 (hand, 42v), 3 (near drop, 18v), 1 (far drop, 6v)
uniform vec4 uUVRect;    // u0, v0, u1, v1 (for mode 0)

layout(location = 0) out vec2 vUV;
layout(location = 1) flat out vec3 vNorm;
layout(location = 2) flat out int vFace;
layout(location = 3) flat out float vSliceShade;
layout(location = 4) out vec3 vWorldPos;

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
    vec3 local;
    if (uMode == 0) {
        // Variable-slice extruded sprite (exact 1/16 voxel thickness + bevel edge shading)
        int ns = max(uSlices, 1);
        int slice = gl_VertexID / 6;
        int v = gl_VertexID % 6;
        float halfS = 0.5 * float(ns - 1);
        float zOff = (ns <= 1) ? 0.0 : (float(slice) - halfS) * (0.063 / float(ns - 1));
        vec2 q = kQuadUV[v];
        local = vec3(q.x - 0.5, 0.5 - q.y, zOff);
        vUV = mix(uUVRect.xy, uUVRect.zw, q);
        vNorm = normalize(uNormalMat * vec3(0.0, 0.0, 1.0));
        vFace = 0;
        vSliceShade = (ns <= 1 || slice == 0 || slice == ns - 1) ? 1.0 : 0.78;
    } else if (uMode == 1) {
        int f = gl_VertexID / 6;
        int v = gl_VertexID % 6;
        local = kBoxP[gl_VertexID];
        vUV = kQuadUV[v];
        vNorm = normalize(uNormalMat * kBoxN[f]);
        vFace = f;
        vSliceShade = 1.0;
    } else {
        // Exact MCP ModelPlayer.bipedRightArm (u=40,v=16 inner / u=40,v=32 sleeve; w=4,h=12,d=4)
        int f = gl_VertexID / 6;
        int v = gl_VertexID % 6;
        vec3 sz = (uMode == 2) ? vec3(0.25, -0.75, 0.25) : vec3(0.28125, -0.78125, 0.28125);
        local = vec3(-0.375, 0.375, 0.0) + kBoxP[gl_VertexID] * sz;
        float uB = 40.0;
        float vB = (uMode == 2) ? 16.0 : 32.0;
        float u0, v0, us, vs;
        if (f == 0)      { u0 = uB + 4.0;  v0 = vB + 4.0; us = 4.0; vs = 12.0; }
        else if (f == 1) { u0 = uB + 12.0; v0 = vB + 4.0; us = 4.0; vs = 12.0; }
        else if (f == 2) { u0 = uB + 8.0;  v0 = vB + 4.0; us = 4.0; vs = 12.0; }
        else if (f == 3) { u0 = uB;        v0 = vB + 4.0; us = 4.0; vs = 12.0; }
        else if (f == 4) { u0 = uB + 4.0;  v0 = vB;       us = 4.0; vs = 4.0;  }
        else             { u0 = uB + 8.0;  v0 = vB;       us = 4.0; vs = 4.0;  }
        vec2 q = mix(vec2(0.004), vec2(0.996), kQuadUV[v]);
        vUV = (vec2(u0, v0) + vec2(us, vs) * q) * (1.0 / 64.0);
        vNorm = normalize(uNormalMat * (kBoxN[f] * vec3(1.0, -1.0, 1.0)));
        vFace = f;
        vSliceShade = 1.0;
    }
    vWorldPos = (uModel * vec4(local, 1.0)).xyz;
    gl_Position = uMVP * vec4(local, 1.0);
}
)GLSL";

const char* kHandItemFS = R"GLSL(#version 460 core
layout(binding = 0) uniform sampler2D uItemAtlas;
layout(binding = 1) uniform sampler2DArray uBlockArray;
layout(binding = 2) uniform sampler2DArray uSkinArray;

uniform int uMode;
uniform int uLayers[6];
uniform vec3 uTint;
uniform float uTintTopOnly;
uniform vec3 uSunDir;
uniform vec3 uSunColor;
uniform vec3 uAmbient;
uniform float uEnchanted;
uniform float uTime;
uniform float uDirectExp;
uniform vec2 uFogParams;
uniform vec3 uSkyHorizon;
uniform vec3 uEyePos;
uniform float uHurt;

layout(location = 0) in vec2 vUV;
layout(location = 1) flat in vec3 vNorm;
layout(location = 2) flat in int vFace;
layout(location = 3) flat in float vSliceShade;
layout(location = 4) in vec3 vWorldPos;
layout(location = 0) out vec4 fragColor;

void main() {
    vec4 tex;
    vec3 col;
    if (uMode == 0) {
        tex = textureLod(uItemAtlas, vUV, 0.0);
        if (tex.a < 0.35) discard;
        tex.rgb = tex.rgb * tex.rgb;
        col = tex.rgb * uTint;
    } else if (uMode == 1) {
        tex = textureLod(uBlockArray, vec3(vUV, float(uLayers[vFace])), 0.0);
        col = ((uTintTopOnly < 0.5) || (vFace == 4)) ? (tex.rgb * uTint) : tex.rgb;
    } else {
        tex = textureLod(uSkinArray, vec3(vUV, 0.0), 0.0);
        if (uMode == 3 && tex.a < 0.5) discard;
        col = tex.rgb;
    }
    vec3 N = (uMode == 0 && !gl_FrontFacing) ? -vNorm : vNorm;
    float ndl = max(0.0, (dot(N, uSunDir) + 0.35) * 0.74);
    vec3 lit = col * (uAmbient + uSunColor * ndl * 0.85) * vSliceShade;
    if (uMode >= 2 && uHurt > 0.01) {
        lit = mix(lit, vec3(1.15, 0.14, 0.12), uHurt * 0.55);
    }
    if (uEnchanted > 0.5) {
        float g = sin((vUV.x * 16.0 + vUV.y * 10.0) - uTime * 3.5) * 0.5 + 0.5;
        lit += vec3(0.42, 0.16, 0.68) * (g * g * 0.48);
    }
    if (uFogParams.x > 0.0) {
        float dist = length(uEyePos - vWorldPos);
        float ff = clamp(dist * uFogParams.x + uFogParams.y, 0.0, 1.0);
        lit = mix(lit, uSkyHorizon, ff * ff * (3.0 - 2.0 * ff));
    }
    if (uDirectExp > 0.0) {
        vec3 r = inversesqrt(max(lit * uDirectExp, vec3(0.0)) + 0.039);
        lit = clamp(0.974046 + r * (0.167320 + r * (-0.317983 + r * (0.084250 - r * 0.006989))), 0.0, 1.0);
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

std::string build_entity_fs(bool cutout) {
    std::string s = "#version 460 core\n";
    if (!cutout) s += "layout(early_fragment_tests) in;\n";
    s += R"GLSL(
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
)GLSL";
    if (cutout) s += "        if (tex.a < 0.5) discard;\n";
    s += R"GLSL(
        col = tex.rgb * vTintLin;
    }

    vec3 lit;
    if ((vFlags & 8u) != 0u) {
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
        float rf = 1.0 - max(dot(N, V), 0.0);
        lit = mix(lit, vec3(1.15, 0.14, 0.12), vHurt * 0.68) + vec3(1.4, 0.25, 0.22) * (rf * rf * rf * vHurt);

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
        vec3 r = inversesqrt(max(lit * uDirectExp, vec3(0.0)) + 0.039);
        lit = clamp(0.974046 + r * (0.167320 + r * (-0.317983 + r * (0.084250 - r * 0.006989))), 0.0, 1.0);
    }

    fragColor = vec4(lit, 1.0);
}
)GLSL";
    return s;
}

const char* kEntityPvpVS = R"GLSL(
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
uniform vec3 uEyePos;
uniform vec3 uSunDir;
uniform vec3 uSunColor;
uniform vec3 uSkyZenith;
uniform vec3 uSkyHorizon;
uniform vec3 uGroundBounce;
uniform vec2 uFogParams;

layout(location = 0) out vec3 vUVLayer;
layout(location = 1) flat out vec3 vTintLin;
layout(location = 2) flat out float vHurt;
layout(location = 3) flat out uint vFlags;
layout(location = 4) out vec3 vLitMul;
layout(location = 5) out float vFogFactor;
layout(location = 6) out float vRim;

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
    float hurt = float((aColorFlags >> 24u) & 0xFu) / 15.0;

    float hemi = wn.y * 0.5 + 0.5;
    vec3 skyAmb = mix(uGroundBounce * 1.05, uSkyZenith * 0.46 + uSkyHorizon * 0.48, 0.25 + 0.75 * hemi);
    float wrapNdl = max(0.0, (dot(wn, uSunDir) + 0.16) * 0.862);
    vec3 toEye = uEyePos - wp;
    float dist2 = dot(toEye, toEye);
    float invDist = inversesqrt(max(dist2, 1e-6));
    float dist = dist2 * invDist;
    vec3 V = toEye * invDist;
    float rf = 1.0 - max(dot(wn, V), 0.0);
    float ff = 0.0;
    if (uFogParams.x > 0.0) {
        ff = clamp(dist * uFogParams.x + uFogParams.y, 0.0, 1.0);
        ff = ff * ff * (3.0 - 2.0 * ff);
    }

    vUVLayer = vec3(uv, float(layer));
    vTintLin = tint * tint;
    vHurt = hurt;
    vFlags = flags;
    vLitMul = skyAmb * 0.82 + vec3(0.018, 0.022, 0.032) + uSunColor * wrapNdl * 1.05;
    vFogFactor = ff;
    vRim = rf * rf * rf * hurt;
    gl_Position = uViewProj * vec4(wp, 1.0);
}
)GLSL";

std::string build_entity_pvp_fs(bool cutout) {
    std::string s = "#version 460 core\n";
    if (!cutout) s += "layout(early_fragment_tests) in;\n";
    s += R"GLSL(
layout(binding = 0) uniform sampler2DArray uSkinArray;

uniform vec3 uSkyHorizon;
uniform float uDirectExp;

layout(location = 0) in vec3 vUVLayer;
layout(location = 1) flat in vec3 vTintLin;
layout(location = 2) flat in float vHurt;
layout(location = 3) flat in uint vFlags;
layout(location = 4) in vec3 vLitMul;
layout(location = 5) in float vFogFactor;
layout(location = 6) in float vRim;

layout(location = 0) out vec4 fragColor;

void main() {
    vec3 col;
    if ((vFlags & 4u) != 0u) {
        col = vTintLin;
    } else {
        vec4 tex = texture(uSkinArray, vUVLayer);
)GLSL";
    if (cutout) s += "        if (tex.a < 0.5) discard;\n";
    s += R"GLSL(
        col = tex.rgb * vTintLin;
    }
    if ((vFlags & 8u) != 0u) {
        fragColor = vec4(col * 2.2, 1.0);
        return;
    }
    vec3 lit = col * vLitMul;
    lit = mix(lit, vec3(1.15, 0.14, 0.12), vHurt * 0.68) + vec3(1.4, 0.25, 0.22) * vRim;
    lit = mix(lit, uSkyHorizon, vFogFactor);
    if (uDirectExp > 0.0) {
        vec3 r = inversesqrt(max(lit * uDirectExp, vec3(0.0)) + 0.039);
        lit = clamp(0.974046 + r * (0.167320 + r * (-0.317983 + r * (0.084250 - r * 0.006989))), 0.0, 1.0);
    }
    fragColor = vec4(lit, 1.0);
}
)GLSL";
    return s;
}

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

void armor_layer_and_tint(int16_t id, int16_t dmg, uint32_t dye_rgba, uint8_t enc_mask, int slot,
                          uint32_t& out_layer, float& r, float& g, float& b) {
    r = 1.0f; g = 1.0f; b = 1.0f;
    if (id >= 310 && id <= 313) { out_layer = kLayerArmorDiamond; }
    else if (id >= 306 && id <= 309) {
        // Crisp steel contrast so iron armor doesn't wash out into pale white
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
    // Subtle durability wear darkening (ENT-07)
    if (dmg > 0) {
        const float wear = std::clamp(static_cast<float>(dmg) / 400.0f, 0.0f, 0.32f);
        const float wmul = 1.0f - wear;
        r *= wmul; g *= wmul; b *= wmul;
    }
    if ((enc_mask & static_cast<uint8_t>(1u << slot)) != 0u) {
        r = r * 0.86f + 0.72f * 0.14f;
        g = g * 0.86f + 0.40f * 0.14f;
        b = b * 0.86f + 1.00f * 0.14f;
    }
}

bool is_3d_block_item(int16_t id) {
    return (id >= 1 && id < 256 &&
            id != 6 && id != 27 && id != 28 && id != 30 && id != 31 && id != 32 &&
            id != 37 && id != 38 && id != 39 && id != 40 && id != 50 && id != 51 &&
            id != 55 && id != 59 && id != 63 && id != 64 && id != 65 && id != 66 &&
            id != 68 && id != 69 && id != 71 && id != 75 && id != 76 && id != 83 &&
            id != 96 && id != 101 && id != 102 && id != 104 && id != 105 && id != 106 &&
            id != 111 && id != 115 && id != 117 && id != 131 && id != 132 && id != 140 &&
            id != 141 && id != 142 && id != 157 && id != 160 && id != 167 && id != 175 &&
            id != 176 && id != 177 && !(id >= 193 && id <= 197));
}

void normal_mat3_from_mat4(const Mat4& M, float out[9]) {
    const float a00 = M.m[0], a01 = M.m[4], a02 = M.m[8];
    const float a10 = M.m[1], a11 = M.m[5], a12 = M.m[9];
    const float a20 = M.m[2], a21 = M.m[6], a22 = M.m[10];
    const float c00 = a11 * a22 - a12 * a21;
    const float c01 = -(a10 * a22 - a12 * a20);
    const float c02 = a10 * a21 - a11 * a20;
    const float det = a00 * c00 + a01 * c01 + a02 * c02;
    if (std::fabs(det) < 1e-12f) {
        out[0] = 1; out[1] = 0; out[2] = 0;
        out[3] = 0; out[4] = 1; out[5] = 0;
        out[6] = 0; out[7] = 0; out[8] = 1;
        return;
    }
    const float inv = 1.0f / det;
    // Column-major inverse-transpose = cofactor matrix * inv
    out[0] = c00 * inv;
    out[1] = (a02 * a21 - a01 * a22) * inv;
    out[2] = (a01 * a12 - a02 * a11) * inv;
    out[3] = c01 * inv;
    out[4] = (a00 * a22 - a02 * a20) * inv;
    out[5] = (a02 * a10 - a00 * a12) * inv;
    out[6] = c02 * inv;
    out[7] = (a01 * a20 - a00 * a21) * inv;
    out[8] = (a00 * a11 - a01 * a10) * inv;
}

void transform_fp_item(Mat4& M, float equip, float swing, float hand_scale) {
    constexpr float kPi = 3.14159265358979323846f;
    const float f = std::sin(swing * swing * kPi);
    const float f1 = std::sin(std::sqrt(std::max(0.0f, swing)) * kPi);
    M = mat4_mul(M, mat4_translate(0.56f, -0.52f, -0.71999997f));
    M = mat4_mul(M, mat4_translate(0.0f, equip * -0.6f, 0.0f));
    M = mat4_mul(M, mat4_rotate_axis_deg(45.0f, 0.0f, 1.0f, 0.0f));
    M = mat4_mul(M, mat4_rotate_axis_deg(f * -20.0f, 0.0f, 1.0f, 0.0f));
    M = mat4_mul(M, mat4_rotate_axis_deg(f1 * -20.0f, 0.0f, 0.0f, 1.0f));
    M = mat4_mul(M, mat4_rotate_axis_deg(f1 * -80.0f, 1.0f, 0.0f, 0.0f));
    const float sc = 0.4f * hand_scale;
    M = mat4_mul(M, mat4_scale(sc, sc, sc));
}

void do_item_used_transforms(Mat4& M, float swing) {
    constexpr float kPi = 3.14159265358979323846f;
    const float sq = std::sqrt(std::max(0.0f, swing));
    const float fx = -0.4f * std::sin(sq * kPi);
    const float fy = 0.2f * std::sin(sq * kPi * 2.0f);
    const float fz = -0.2f * std::sin(swing * kPi);
    M = mat4_mul(M, mat4_translate(fx, fy, fz));
}

void do_block_transforms(Mat4& M) {
    M = mat4_mul(M, mat4_translate(-0.5f, 0.2f, 0.0f));
    M = mat4_mul(M, mat4_rotate_axis_deg(30.0f, 0.0f, 1.0f, 0.0f));
    M = mat4_mul(M, mat4_rotate_axis_deg(-80.0f, 1.0f, 0.0f, 0.0f));
    M = mat4_mul(M, mat4_rotate_axis_deg(60.0f, 0.0f, 1.0f, 0.0f));
}

void perform_drinking_transforms(Mat4& M, float rem, float max_use) {
    constexpr float kPi = 3.14159265358979323846f;
    const float mu = std::max(1.0f, max_use);
    const float f1 = std::clamp(rem / mu, 0.0f, 1.0f);
    float f2 = std::fabs(std::cos(rem / 4.0f * kPi) * 0.1f);
    if (f1 >= 0.8f) f2 = 0.0f;
    M = mat4_mul(M, mat4_translate(0.0f, f2, 0.0f));
    const float f3 = 1.0f - std::pow(f1, 27.0f);
    M = mat4_mul(M, mat4_translate(f3 * 0.6f, f3 * -0.5f, 0.0f));
    M = mat4_mul(M, mat4_rotate_axis_deg(f3 * 90.0f, 0.0f, 1.0f, 0.0f));
    M = mat4_mul(M, mat4_rotate_axis_deg(f3 * 10.0f, 1.0f, 0.0f, 0.0f));
    M = mat4_mul(M, mat4_rotate_axis_deg(f3 * 30.0f, 0.0f, 0.0f, 1.0f));
}

void do_bow_transforms(Mat4& M, float use_t) {
    M = mat4_mul(M, mat4_rotate_axis_deg(-18.0f, 0.0f, 0.0f, 1.0f));
    M = mat4_mul(M, mat4_rotate_axis_deg(-12.0f, 0.0f, 1.0f, 0.0f));
    M = mat4_mul(M, mat4_rotate_axis_deg(-8.0f, 1.0f, 0.0f, 0.0f));
    M = mat4_mul(M, mat4_translate(-0.9f, 0.2f, 0.0f));
    const float t = use_t / 20.0f;
    float f1 = (t * t + t * 2.0f) / 3.0f;
    if (f1 > 1.0f) f1 = 1.0f;
    if (f1 > 0.1f) {
        const float wob = std::sin((use_t - 0.1f) * 1.3f) * (f1 - 0.1f) * 0.01f;
        M = mat4_mul(M, mat4_translate(0.0f, wob, 0.0f));
    }
    M = mat4_mul(M, mat4_translate(0.0f, 0.0f, f1 * 0.1f));
    M = mat4_mul(M, mat4_scale(1.0f, 1.0f, 1.0f + f1 * 0.2f));
}

void push_held_weapon(std::vector<EntityPartGPU>& out,
                      float bx, float by, float bz, float body_yaw,
                      float arm_px, float arm_py, float arm_pz,
                      float arm_yaw, float arm_pitch, float arm_roll,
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
                  0, 0, 1, 1, 1, kLayerWhite, arm_yaw, arm_pitch, arm_roll,
                  0.45f, 0.28f, 0.14f, hurt, kFlagSolidTint);
        push_part(out, bx, by, bz, body_yaw, arm_px, arm_py, arm_pz,
                  0.0f, -6.2f * kPx, 2.2f * kPx, 0.11f, 0.11f, 0.11f,
                  0, 0, 1, 1, 1, kLayerEmissive, arm_yaw, arm_pitch, arm_roll,
                  1.0f, 0.82f, 0.36f, 0.0f, kFlagSolidTint | kFlagEmissive);
    } else if (is_sword) {
        push_part(out, bx, by, bz, body_yaw, arm_px, arm_py, arm_pz,
                  0.0f, -9.8f * kPx, 1.0f * kPx, 0.055f, 0.055f, 0.20f,
                  0, 0, 1, 1, 1, kLayerWhite, arm_yaw, arm_pitch, arm_roll,
                  0.36f, 0.22f, 0.12f, hurt, kFlagSolidTint);
        push_part(out, bx, by, bz, body_yaw, arm_px, arm_py, arm_pz,
                  0.0f, -9.8f * kPx, 3.6f * kPx, 0.22f, 0.055f, 0.065f,
                  0, 0, 1, 1, 1, kLayerWhite, arm_yaw, arm_pitch, arm_roll,
                  ir * 0.68f, ig * 0.68f, ib * 0.68f, hurt, kFlagSolidTint);
        push_part(out, bx, by, bz, body_yaw, arm_px, arm_py, arm_pz,
                  0.0f, -9.8f * kPx, 9.2f * kPx, 0.048f, 0.105f, 0.56f,
                  0, 0, 1, 1, 1, kLayerWhite, arm_yaw, arm_pitch, arm_roll,
                  ir, ig, ib, hurt, kFlagSolidTint);
    } else if (is_bow) {
        push_part(out, bx, by, bz, body_yaw, arm_px, arm_py, arm_pz,
                  0.0f, -9.5f * kPx, 3.0f * kPx, 0.055f, 0.58f, 0.09f,
                  0, 0, 1, 1, 1, kLayerWhite, arm_yaw, arm_pitch, arm_roll,
                  ir, ig, ib, hurt, kFlagSolidTint);
        push_part(out, bx, by, bz, body_yaw, arm_px, arm_py, arm_pz,
                  0.0f, -9.5f * kPx, 1.8f * kPx, 0.025f, 0.54f, 0.025f,
                  0, 0, 1, 1, 1, kLayerWhite, arm_yaw, arm_pitch, arm_roll,
                  0.88f, 0.88f, 0.86f, hurt, kFlagSolidTint);
    } else {
        push_part(out, bx, by, bz, body_yaw, arm_px, arm_py, arm_pz,
                  0.0f, -9.5f * kPx, 3.0f * kPx, 0.22f, 0.22f, 0.22f,
                  0, 0, 1, 1, 1, kLayerWhite, arm_yaw, arm_pitch, arm_roll,
                  ir, ig, ib, hurt, kFlagSolidTint);
    }
}

void push_humanoid_player(std::vector<EntityPartGPU>& out, const Entity& e,
                          const Vec3& p, float body_yaw, float head_yaw,
                          float hurt, float anim_t, bool show_body, bool capes_enabled,
                          float limb_swing, float limb_amt, int lod,
                          bool bendy_limbs = true, bool lower_only = false, float death_roll = 0.0f,
                          const ChunkWorld* world = nullptr,
                          float swing_p = 0.0f, float sneak_w = 0.0f, float sprint_w = 0.0f,
                          float air_w = 0.0f, float land_sq = 0.0f) {
    constexpr float kPi = 3.14159265358979323846f;
    const uint32_t skin_layer = static_cast<uint32_t>(std::abs(e.id)) & 3u;
    const float idle_w = std::clamp(1.0f - limb_amt, 0.0f, 1.0f);
    const float walk_w = limb_amt * (1.0f - sprint_w);
    const float sw_phase = limb_swing * 0.6662f;
    const float sw_sin = std::sin(sw_phase);
    const float sw_cos = std::cos(sw_phase);

    // Smooth Fresh Moves vertical bounce, breathing, landing squash, and torso counter-twist
    const float idle_breath = std::sin(anim_t * 2.1f + static_cast<float>(e.id) * 0.7f);
    const float idle_bob = idle_breath * 0.012f * idle_w;
    const float walk_bounce = std::fabs(sw_sin) * (0.045f * walk_w + 0.072f * sprint_w);
    const float squash_drop = land_sq * 1.4f * kPx;
    const float sneak_drop = -2.2f * kPx * sneak_w;
    const float body_y_off = idle_bob + walk_bounce - squash_drop;
    const float injured_lean = (e.hurt_ticks > 0) ? (0.14f * hurt) : 0.0f;

    const float swing_arc = (swing_p > 0.001f) ? std::sin(std::sqrt(std::clamp(swing_p, 0.0f, 1.0f)) * kPi) : 0.0f;
    const float swing_sin = (swing_p > 0.001f) ? std::sin(std::clamp(swing_p, 0.0f, 1.0f) * kPi) : 0.0f;

    const float torso_twist = -sw_cos * (0.14f * walk_w + 0.24f * sprint_w) + swing_sin * 0.28f;
    const float torso_yaw = body_yaw + torso_twist;
    const float body_roll = sw_sin * (0.038f * walk_w + 0.060f * sprint_w);
    const float body_pitch = 0.42f * sneak_w + 0.24f * sprint_w + land_sq * 0.14f + injured_lean;
    const float head_pitch = std::clamp(e.pitch * kDegToRad, -1.2f, 1.2f) - 0.12f * sprint_w + injured_lean * 0.5f;

    float stride = sw_sin * (1.15f * walk_w + 1.28f * sprint_w);
    const float stride_mag = std::fabs(stride);
    const float arm_scale = 0.72f + 0.43f * sprint_w;
    const float sway_idle = std::sin(anim_t * 1.7f + static_cast<float>(e.id) * 1.1f);
    const int16_t hid = e.equipment_id[0];
    const bool is_sword = (hid == 267 || hid == 268 || hid == 272 || hid == 276 || hid == 283);

    float rarm_yaw = torso_yaw, larm_yaw = torso_yaw;
    float rarm_pitch = -stride * arm_scale - swing_arc * 1.35f - (hid == 261 ? 1.15f : (hid == 50 ? 0.58f : idle_breath * 0.03f));
    float larm_pitch = stride * arm_scale + idle_breath * 0.03f;
    float rarm_roll = 0.05f + 0.02f * sway_idle * idle_w + 0.04f * sprint_w;
    float larm_roll = -0.05f - 0.02f * sway_idle * idle_w - 0.04f * sprint_w;
    if (swing_sin > 0.001f) rarm_yaw -= swing_sin * 0.25f;

    // Lean mod-inspired motion poses (zero world lookups unless moving vertically!)
    const float dy_vel = static_cast<float>(e.pos_y - e.prev_y);
    bool on_ladder = false;
    if (world && lod == 0 && std::fabs(dy_vel) > 0.02f) {
        const int bx = static_cast<int>(std::floor(p.x));
        const int by = static_cast<int>(std::floor(p.y));
        const int bz = static_cast<int>(std::floor(p.z));
        const int id0 = world->get_block_state(bx, by, bz) >> 4;
        const int id1 = world->get_block_state(bx, by + 1, bz) >> 4;
        on_ladder = (id0 == 65 || id0 == 106 || id1 == 65 || id1 == 106);
    }
    float rleg_pitch = stride;
    float lleg_pitch = -stride;
    if (on_ladder && death_roll == 0.0f) {
        const float cl = std::sin(p.y * 5.2f);
        rarm_pitch = -1.55f + cl * 0.65f;
        larm_pitch = -1.55f - cl * 0.65f;
        rleg_pitch = -cl * 0.52f;
        lleg_pitch = cl * 0.52f;
    } else if (death_roll == 0.0f && air_w > 0.05f) {
        // Subtle jump leg tuck + balance arms; blend into dramatic flail only on fast drop
        const float fall_w = std::clamp((-dy_vel - 0.35f) / 0.30f, 0.0f, 1.0f);
        const float j_w = air_w * (1.0f - fall_w);
        rleg_pitch = rleg_pitch * (1.0f - j_w) + (0.38f * j_w);
        lleg_pitch = lleg_pitch * (1.0f - j_w) - (0.28f * j_w);
        rarm_roll += 0.24f * j_w + 0.55f * fall_w;
        larm_roll -= 0.24f * j_w + 0.55f * fall_w;
        if (fall_w > 0.01f) {
            rarm_pitch = rarm_pitch * (1.0f - fall_w) + (-2.35f + std::sin(anim_t * 11.0f) * 0.45f) * fall_w;
            larm_pitch = larm_pitch * (1.0f - fall_w) + (-2.35f - std::sin(anim_t * 11.0f) * 0.45f) * fall_w;
            rleg_pitch = rleg_pitch * (1.0f - fall_w) + std::sin(anim_t * 14.0f) * 0.65f * fall_w;
            lleg_pitch = lleg_pitch * (1.0f - fall_w) - std::sin(anim_t * 14.0f) * 0.65f * fall_w;
        }
    }
    if (e.using_item) {
        if (hid == 261) {
            rarm_pitch = -1.45f + head_pitch * 0.7f;
            rarm_yaw = head_yaw - 0.10f;
            rarm_roll = -0.06f;
            larm_pitch = -1.38f + head_pitch * 0.7f;
            larm_yaw = head_yaw + 0.45f;
            larm_roll = 0.25f;
        } else if (is_sword) {
            rarm_pitch = rarm_pitch * 0.5f - 0.9424779f;
            rarm_yaw = torso_yaw - 0.5235988f;
            rarm_roll = -0.22f;
        } else {
            rarm_pitch = -1.35f + std::fabs(std::cos(anim_t * 15.7f) * 0.22f);
            rarm_yaw = torso_yaw - 0.30f;
            rarm_roll = 0.30f;
        }
    }

    const float rleg_y = 12.0f * kPx + body_y_off;
    const float hip_z = -2.5f * kPx * sneak_w;
    const float torso_y = 24.0f * kPx + sneak_drop + body_y_off;
    const float arm_y = 22.0f * kPx + sneak_drop + body_y_off;
    const float arm_px = 6.0f * kPx;

    if (show_body) {
        if (bendy_limbs && lod == 0 && death_roll == 0.0f) {
            const float knee_r = std::max(0.0f, rleg_pitch) * (0.48f + 0.24f * sprint_w) + sneak_w * 0.35f + land_sq * 0.35f;
            const float knee_l = std::max(0.0f, lleg_pitch) * (0.48f + 0.24f * sprint_w) + sneak_w * 0.35f + land_sq * 0.35f;
            push_part(out, p.x, p.y, p.z, body_yaw, -2.0f * kPx, rleg_y, hip_z,
                      0.0f, -3.0f * kPx, 0.0f, 4.0f * kPx, 6.0f * kPx, 4.0f * kPx,
                      0, 16, 4, 6, 4, skin_layer, body_yaw, rleg_pitch, 0.0f, 1, 1, 1, hurt, 0u);
            push_part(out, p.x, p.y, p.z, body_yaw, -2.0f * kPx, rleg_y - 5.6f * kPx * std::cos(rleg_pitch), hip_z + 5.6f * kPx * std::sin(rleg_pitch),
                      0.0f, -3.0f * kPx, 0.0f, 3.9f * kPx, 6.0f * kPx, 3.9f * kPx,
                      0, 22, 4, 6, 4, skin_layer, body_yaw, rleg_pitch + knee_r, 0.0f, 1, 1, 1, hurt, 0u);
            push_part(out, p.x, p.y, p.z, body_yaw, 2.0f * kPx, rleg_y, hip_z,
                      0.0f, -3.0f * kPx, 0.0f, 4.0f * kPx, 6.0f * kPx, 4.0f * kPx,
                      16, 48, 4, 6, 4, skin_layer, body_yaw, lleg_pitch, 0.0f, 1, 1, 1, hurt, 0u);
            push_part(out, p.x, p.y, p.z, body_yaw, 2.0f * kPx, rleg_y - 5.6f * kPx * std::cos(lleg_pitch), hip_z + 5.6f * kPx * std::sin(lleg_pitch),
                      0.0f, -3.0f * kPx, 0.0f, 3.9f * kPx, 6.0f * kPx, 3.9f * kPx,
                      16, 54, 4, 6, 4, skin_layer, body_yaw, lleg_pitch + knee_l, 0.0f, 1, 1, 1, hurt, 0u);
        } else {
            push_part(out, p.x, p.y, p.z, body_yaw, -2.0f * kPx, rleg_y, hip_z,
                      0.0f, -6.0f * kPx, 0.0f, 4.0f * kPx, 12.0f * kPx, 4.0f * kPx,
                      0, 16, 4, 12, 4, skin_layer, body_yaw, rleg_pitch, death_roll, 1, 1, 1, hurt, 0u);
            push_part(out, p.x, p.y, p.z, body_yaw, 2.0f * kPx, rleg_y, hip_z,
                      0.0f, -6.0f * kPx, 0.0f, 4.0f * kPx, 12.0f * kPx, 4.0f * kPx,
                      16, 48, 4, 12, 4, skin_layer, body_yaw, lleg_pitch, death_roll, 1, 1, 1, hurt, 0u);
        }

        push_part(out, p.x, p.y, p.z, torso_yaw, 0.0f, torso_y, 0.0f,
                  0.0f, -6.0f * kPx, 0.0f, 8.0f * kPx, 12.0f * kPx, 4.0f * kPx,
                  16, 16, 8, 12, 4, skin_layer, torso_yaw, body_pitch, body_roll + death_roll, 1, 1, 1, hurt, 0u);
        if (lod == 0 && !lower_only) {
            // Skip hidden inner jacket cutout when covered by chestplate
            if (e.equipment_id[3] <= 0) {
                push_part(out, p.x, p.y, p.z, torso_yaw, 0.0f, torso_y, 0.0f,
                          0.0f, -6.0f * kPx, 0.0f, 8.5f * kPx, 12.5f * kPx, 4.5f * kPx,
                          16, 32, 8, 12, 4, skin_layer, torso_yaw, body_pitch, body_roll + death_roll, 1, 1, 1, hurt, kFlagCutout);
            }
            if (capes_enabled && (e.id % 3 != 2)) {
                const uint32_t cape_layer = kLayerCapeCrimson + (static_cast<uint32_t>(std::abs(e.id)) % 3u);
                const float cape_base = 0.08f + stride_mag * 0.42f + 0.30f * sneak_w + 0.22f * sprint_w;
                const float seg_h = 4.0f * kPx;
                float cy = 23.2f * kPx + sneak_drop + body_y_off;
                float cz = -2.25f * kPx;
                for (int si = 0; si < 4; ++si) {
                    const float seg_pitch = cape_base +
                        static_cast<float>(si) * (0.055f + stride_mag * 0.11f) +
                        std::sin(anim_t * 3.2f - static_cast<float>(si) * 0.75f + static_cast<float>(e.id)) *
                            (0.028f + 0.048f * limb_amt);
                    push_part(out, p.x, p.y, p.z, torso_yaw, 0.0f, cy, cz,
                              0.0f, -seg_h * 0.5f, -0.55f * kPx, 10.0f * kPx, seg_h + 0.002f, 1.0f * kPx,
                              0, static_cast<uint32_t>(si * 4), 10, 4, 1, cape_layer, torso_yaw, seg_pitch, death_roll, 1, 1, 1, hurt, 0u);
                    cy -= seg_h * std::cos(seg_pitch);
                    cz -= seg_h * std::sin(seg_pitch);
                }
            }
        }

        if (!lower_only) {
            push_part(out, p.x, p.y, p.z, torso_yaw, 0.0f, torso_y, 0.0f,
                      0.0f, 4.0f * kPx, 0.0f, 8.0f * kPx, 8.0f * kPx, 8.0f * kPx,
                      0, 0, 8, 8, 8, skin_layer, head_yaw, head_pitch, death_roll, 1, 1, 1, hurt, 0u);
            if (lod == 0) {
                // Skip hidden inner hat cutout when covered by helmet
                if (e.equipment_id[4] <= 0) {
                    push_part(out, p.x, p.y, p.z, torso_yaw, 0.0f, torso_y, 0.0f,
                              0.0f, 4.0f * kPx, 0.0f, 9.0f * kPx, 9.0f * kPx, 9.0f * kPx,
                              32, 0, 8, 8, 8, skin_layer, head_yaw, head_pitch, death_roll, 1, 1, 1, hurt, kFlagCutout);
                }
                const float blink_ph = std::fmod(anim_t + static_cast<float>(e.id) * 1.37f, 4.2f);
                if (blink_ph > 4.06f && e.equipment_id[4] <= 0 && death_roll == 0.0f) {
                    push_part(out, p.x, p.y, p.z, torso_yaw, 0.0f, torso_y, 0.0f,
                              0.0f, 3.55f * kPx, 4.05f * kPx, 6.2f * kPx, 1.0f * kPx, 0.12f * kPx,
                              0, 0, 1, 1, 1, kLayerWhite, head_yaw, head_pitch, 0.0f,
                              0.78f, 0.56f, 0.42f, hurt, kFlagSolidTint);
                }
            }

            if (bendy_limbs && lod == 0 && death_roll == 0.0f) {
                const float r_elb = -0.18f - 0.15f * walk_w - (0.55f + 0.32f * std::max(0.0f, -rarm_pitch)) * sprint_w - swing_arc * 0.25f;
                const float l_elb = -0.18f - 0.15f * walk_w - (0.55f + 0.32f * std::max(0.0f, -larm_pitch)) * sprint_w;
                push_part(out, p.x, p.y, p.z, torso_yaw, -arm_px, arm_y, 0.0f,
                          0.0f, -2.0f * kPx, 0.0f, 4.0f * kPx, 6.0f * kPx, 4.0f * kPx,
                          40, 16, 4, 6, 4, skin_layer, rarm_yaw, rarm_pitch, rarm_roll, 1, 1, 1, hurt, 0u);
                push_part(out, p.x, p.y, p.z, torso_yaw, -arm_px, arm_y - 5.2f * kPx * std::cos(rarm_pitch), 5.2f * kPx * std::sin(rarm_pitch),
                          0.0f, -2.0f * kPx, 0.0f, 3.9f * kPx, 6.0f * kPx, 3.9f * kPx,
                          40, 22, 4, 6, 4, skin_layer, rarm_yaw, rarm_pitch + r_elb, rarm_roll, 1, 1, 1, hurt, 0u);
                push_part(out, p.x, p.y, p.z, torso_yaw, arm_px, arm_y, 0.0f,
                          0.0f, -2.0f * kPx, 0.0f, 4.0f * kPx, 6.0f * kPx, 4.0f * kPx,
                          32, 48, 4, 6, 4, skin_layer, larm_yaw, larm_pitch, larm_roll, 1, 1, 1, hurt, 0u);
                push_part(out, p.x, p.y, p.z, torso_yaw, arm_px, arm_y - 5.2f * kPx * std::cos(larm_pitch), 5.2f * kPx * std::sin(larm_pitch),
                          0.0f, -2.0f * kPx, 0.0f, 3.9f * kPx, 6.0f * kPx, 3.9f * kPx,
                          32, 54, 4, 6, 4, skin_layer, larm_yaw, larm_pitch + l_elb, larm_roll, 1, 1, 1, hurt, 0u);
            } else {
                push_part(out, p.x, p.y, p.z, torso_yaw, -arm_px, arm_y, 0.0f,
                          0.0f, -4.0f * kPx, 0.0f, 4.0f * kPx, 12.0f * kPx, 4.0f * kPx,
                          40, 16, 4, 12, 4, skin_layer, rarm_yaw, rarm_pitch, rarm_roll + death_roll, 1, 1, 1, hurt, 0u);
                push_part(out, p.x, p.y, p.z, torso_yaw, arm_px, arm_y, 0.0f,
                          0.0f, -4.0f * kPx, 0.0f, 4.0f * kPx, 12.0f * kPx, 4.0f * kPx,
                          32, 48, 4, 12, 4, skin_layer, larm_yaw, larm_pitch, larm_roll + death_roll, 1, 1, 1, hurt, 0u);
            }
            if (lod == 0 && !bendy_limbs && e.equipment_id[3] <= 0) {
                push_part(out, p.x, p.y, p.z, torso_yaw, -arm_px, arm_y, 0.0f,
                          0.0f, -4.0f * kPx, 0.0f, 4.5f * kPx, 12.5f * kPx, 4.5f * kPx,
                          40, 32, 4, 12, 4, skin_layer, rarm_yaw, rarm_pitch, rarm_roll + death_roll, 1, 1, 1, hurt, kFlagCutout);
                push_part(out, p.x, p.y, p.z, torso_yaw, arm_px, arm_y, 0.0f,
                          0.0f, -4.0f * kPx, 0.0f, 4.5f * kPx, 12.5f * kPx, 4.5f * kPx,
                          48, 48, 4, 12, 4, skin_layer, larm_yaw, larm_pitch, larm_roll + death_roll, 1, 1, 1, hurt, kFlagCutout);
            }
        }

        if (lod <= 1) {
            if (!lower_only && e.equipment_id[4] > 0) {
                uint32_t al = 0; float ar = 1, ag = 1, ab = 1;
                armor_layer_and_tint(e.equipment_id[4], e.equipment_damage[4], e.equipment_rgba[4], e.equipment_enchant_mask, 4, al, ar, ag, ab);
                push_part(out, p.x, p.y, p.z, torso_yaw, 0.0f, torso_y, 0.0f,
                          0.0f, 4.0f * kPx, 0.0f, 9.4f * kPx, 9.4f * kPx, 9.4f * kPx,
                          0, 0, 8, 8, 8, al, head_yaw, head_pitch, death_roll, ar, ag, ab, hurt, kFlagCutout);
                if (lod == 0) {
                    push_part(out, p.x, p.y, p.z, torso_yaw, 0.0f, torso_y, 0.0f,
                              0.0f, 7.2f * kPx, 4.82f * kPx, 9.5f * kPx, 1.0f * kPx, 0.35f * kPx,
                              0, 0, 1, 1, 1, kLayerWhite, head_yaw, head_pitch, death_roll,
                              std::min(1.0f, ar * 1.18f), std::min(1.0f, ag * 1.18f), std::min(1.0f, ab * 1.18f), hurt, kFlagSolidTint);
                }
            }
            if (!lower_only && e.equipment_id[3] > 0) {
                uint32_t al = 0; float ar = 1, ag = 1, ab = 1;
                armor_layer_and_tint(e.equipment_id[3], e.equipment_damage[3], e.equipment_rgba[3], e.equipment_enchant_mask, 3, al, ar, ag, ab);
                push_part(out, p.x, p.y, p.z, torso_yaw, 0.0f, torso_y, 0.0f,
                          0.0f, -6.0f * kPx, 0.0f, 9.2f * kPx, 13.0f * kPx, 5.2f * kPx,
                          16, 16, 8, 12, 4, al, torso_yaw, body_pitch, body_roll + death_roll, ar, ag, ab, hurt, kFlagCutout);
                push_part(out, p.x, p.y, p.z, torso_yaw, -arm_px, arm_y, 0.0f,
                          0.0f, -4.0f * kPx, 0.0f, 4.9f * kPx, 12.8f * kPx, 4.9f * kPx,
                          40, 16, 4, 12, 4, al, rarm_yaw, rarm_pitch, rarm_roll + death_roll, ar, ag, ab, hurt, kFlagCutout);
                push_part(out, p.x, p.y, p.z, torso_yaw, arm_px, arm_y, 0.0f,
                          0.0f, -4.0f * kPx, 0.0f, 4.9f * kPx, 12.8f * kPx, 4.9f * kPx,
                          40, 16, 4, 12, 4, al, larm_yaw, larm_pitch, larm_roll + death_roll, ar, ag, ab, hurt, kFlagCutout | kFlagMirrorX);
            }
            if (e.equipment_id[2] > 0) {
                uint32_t al = 0; float ar = 1, ag = 1, ab = 1;
                armor_layer_and_tint(e.equipment_id[2], e.equipment_damage[2], e.equipment_rgba[2], e.equipment_enchant_mask, 2, al, ar, ag, ab);
                push_part(out, p.x, p.y, p.z, torso_yaw, 0.0f, torso_y, 0.0f,
                          0.0f, -6.0f * kPx, 0.0f, 8.7f * kPx, 12.4f * kPx, 4.7f * kPx,
                          16, 48, 8, 12, 4, al, torso_yaw, body_pitch, body_roll + death_roll, ar, ag, ab, hurt, kFlagCutout);
                push_part(out, p.x, p.y, p.z, body_yaw, -2.0f * kPx, rleg_y, hip_z,
                          0.0f, -6.0f * kPx, 0.0f, 4.5f * kPx, 12.4f * kPx, 4.5f * kPx,
                          0, 48, 4, 12, 4, al, body_yaw, rleg_pitch, death_roll, ar, ag, ab, hurt, kFlagCutout);
                push_part(out, p.x, p.y, p.z, body_yaw, 2.0f * kPx, rleg_y, hip_z,
                          0.0f, -6.0f * kPx, 0.0f, 4.5f * kPx, 12.4f * kPx, 4.5f * kPx,
                          0, 48, 4, 12, 4, al, body_yaw, lleg_pitch, death_roll, ar, ag, ab, hurt, kFlagCutout | kFlagMirrorX);
            }
            if (e.equipment_id[1] > 0) {
                uint32_t al = 0; float ar = 1, ag = 1, ab = 1;
                armor_layer_and_tint(e.equipment_id[1], e.equipment_damage[1], e.equipment_rgba[1], e.equipment_enchant_mask, 1, al, ar, ag, ab);
                push_part(out, p.x, p.y, p.z, body_yaw, -2.0f * kPx, rleg_y, hip_z,
                          0.0f, -6.0f * kPx, 0.0f, 4.9f * kPx, 12.5f * kPx, 4.9f * kPx,
                          0, 16, 4, 12, 4, al, body_yaw, rleg_pitch, death_roll, ar, ag, ab, hurt, kFlagCutout);
                push_part(out, p.x, p.y, p.z, body_yaw, 2.0f * kPx, rleg_y, hip_z,
                          0.0f, -6.0f * kPx, 0.0f, 4.9f * kPx, 12.5f * kPx, 4.9f * kPx,
                          0, 16, 4, 12, 4, al, body_yaw, lleg_pitch, death_roll, ar, ag, ab, hurt, kFlagCutout | kFlagMirrorX);
            }
        }
    }

    if (lod <= 1 && !lower_only) {
        push_held_weapon(out, p.x, p.y, p.z, torso_yaw, -arm_px, arm_y, 0.0f,
                         rarm_yaw, rarm_pitch, rarm_roll + death_roll, e.equipment_id[0], e.equipment_damage[0],
                         e.equipment_rgba[0], e.equipment_enchant_mask, hurt);
    }
}

void push_zombie(std::vector<EntityPartGPU>& out, const Entity& e,
                 const Vec3& p, float body_yaw, float head_yaw, float hurt, float anim_t, float day_factor,
                 float limb_swing, float limb_amt) {
    const float stride = std::sin(limb_swing * 0.6662f) * 1.05f * limb_amt;
    const float bob = std::fabs(std::sin(limb_swing * 0.6662f)) * 0.032f * limb_amt + std::sin(anim_t * 2.0f + static_cast<float>(e.id)) * 0.01f;
    const float arm_bob = std::sin(anim_t * 1.9f + static_cast<float>(e.id)) * 0.05f;
    const float arm_pitch = -1.42f + arm_bob;
    const float lean = (e.hurt_ticks > 0) ? (0.18f * hurt) : 0.04f;
    const float sway = std::sin(limb_swing * 0.6662f) * 0.04f * limb_amt;
    const float hp = e.pitch * kDegToRad + lean;
    push_part(out, p.x, p.y, p.z, body_yaw, -2.0f * kPx, 12.0f * kPx + bob, 0.0f,
              0.0f, -6.0f * kPx, 0.0f, 4.0f * kPx, 12.0f * kPx, 4.0f * kPx,
              0, 16, 4, 12, 4, kLayerZombie, body_yaw, stride, 0.0f, 1, 1, 1, hurt, 0u);
    push_part(out, p.x, p.y, p.z, body_yaw, 2.0f * kPx, 12.0f * kPx + bob, 0.0f,
              0.0f, -6.0f * kPx, 0.0f, 4.0f * kPx, 12.0f * kPx, 4.0f * kPx,
              0, 16, 4, 12, 4, kLayerZombie, body_yaw, -stride, 0.0f, 1, 1, 1, hurt, kFlagMirrorX);
    push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, 24.0f * kPx + bob, 0.0f,
              0.0f, -6.0f * kPx, 0.0f, 8.0f * kPx, 12.0f * kPx, 4.0f * kPx,
              16, 16, 8, 12, 4, kLayerZombie, body_yaw, lean, sway, 1, 1, 1, hurt, 0u);
    push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, 24.0f * kPx + bob, 0.0f,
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
    const float stride = std::sin(limb_swing * 0.6662f) * 1.05f * limb_amt;
    const float bob = std::fabs(std::sin(limb_swing * 0.6662f)) * 0.028f * limb_amt + std::sin(anim_t * 2.3f + static_cast<float>(e.id)) * 0.008f;
    const float lean = (e.hurt_ticks > 0) ? (0.18f * hurt) : 0.0f;
    const float hp = e.pitch * kDegToRad + lean;
    push_part(out, p.x, p.y, p.z, body_yaw, -2.0f * kPx, 12.0f * kPx + bob, 0.0f,
              0.0f, -6.0f * kPx, 0.0f, 2.0f * kPx, 12.0f * kPx, 2.0f * kPx,
              0, 16, 2, 12, 2, kLayerSkeleton, body_yaw, stride, 0.0f, 1, 1, 1, hurt, 0u);
    push_part(out, p.x, p.y, p.z, body_yaw, 2.0f * kPx, 12.0f * kPx + bob, 0.0f,
              0.0f, -6.0f * kPx, 0.0f, 2.0f * kPx, 12.0f * kPx, 2.0f * kPx,
              0, 16, 2, 12, 2, kLayerSkeleton, body_yaw, -stride, 0.0f, 1, 1, 1, hurt, kFlagMirrorX);
    push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, 24.0f * kPx + bob, 0.0f,
              0.0f, -6.0f * kPx, 0.0f, 8.0f * kPx, 12.0f * kPx, 4.0f * kPx,
              16, 16, 8, 12, 4, kLayerSkeleton, body_yaw, lean, 0.0f, 1, 1, 1, hurt, kFlagCutout);
    push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, 24.0f * kPx + bob, 0.0f,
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
                     body_yaw, -1.25f, 0.08f, 261, 0, 0, 0, hurt);
}

void push_creeper(std::vector<EntityPartGPU>& out, const Entity& e,
                  const Vec3& p, float body_yaw, float head_yaw, float hurt, float anim_t, float day_factor,
                  float limb_swing, float limb_amt) {
    const float s = std::sin(limb_swing * 0.6662f) * 1.1f * limb_amt;
    const float bob = std::fabs(std::sin(limb_swing * 0.6662f)) * 0.025f * limb_amt + std::sin(anim_t * 2.1f + static_cast<float>(e.id)) * 0.008f;
    const float sway = std::sin(limb_swing * 0.6662f) * 0.045f * limb_amt;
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
    push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, 18.0f * kPx + bob, 0.0f,
              0.0f, -6.0f * kPx, 0.0f, 8.0f * kPx, 12.0f * kPx, 4.0f * kPx,
              16, 16, 8, 12, 4, kLayerCreeper, body_yaw, 0.0f, sway, 0.84f, 0.88f, 0.84f, hurt, 0u);
    push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, 18.0f * kPx + bob, 0.0f,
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
    const float stride = std::sin(limb_swing * 0.6662f) * 0.9f * limb_amt;
    const float bob = std::fabs(std::sin(limb_swing * 0.6662f)) * 0.025f * limb_amt + std::sin(anim_t * 1.9f + static_cast<float>(e.id)) * 0.009f;
    const float sway = std::sin(limb_swing * 0.6662f) * 0.035f * limb_amt;
    push_part(out, p.x, p.y, p.z, body_yaw, -2.0f * kPx, 12.0f * kPx, 0.0f,
              0.0f, -6.0f * kPx, 0.0f, 4.0f * kPx, 12.0f * kPx, 4.0f * kPx,
              0, 22, 4, 12, 4, kLayerVillager, body_yaw, stride, 0.0f, 1, 1, 1, hurt, 0u);
    push_part(out, p.x, p.y, p.z, body_yaw, 2.0f * kPx, 12.0f * kPx, 0.0f,
              0.0f, -6.0f * kPx, 0.0f, 4.0f * kPx, 12.0f * kPx, 4.0f * kPx,
              0, 22, 4, 12, 4, kLayerVillager, body_yaw, -stride, 0.0f, 1, 1, 1, hurt, kFlagMirrorX);
    push_part(out, p.x, p.y, p.z, body_yaw, 0.0f, 24.0f * kPx + bob, 0.0f,
              0.0f, -6.0f * kPx, 0.0f, 8.0f * kPx, 12.0f * kPx, 6.0f * kPx,
              16, 20, 8, 12, 6, kLayerVillager, body_yaw, 0.0f, sway, 1, 1, 1, hurt, 0u);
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

void push_quadruped(std::vector<EntityPartGPU>& out, const Entity& e,
                    const Vec3& p, float body_yaw, float head_yaw, float hurt,
                    float limb_swing, float limb_amt,
                    float br, float bg, float bb, float hr, float hg, float hb,
                    float leg_h, float body_w, float body_h, float body_l,
                    bool snout, bool horns, bool wool, bool horse_neck, bool wolf_tail) {
    const float s = std::sin(limb_swing * 0.6662f) * 1.1f * limb_amt;
    const float hp = e.pitch * kDegToRad;
    const float lx = body_w * 0.34f, lz = body_l * 0.36f;
    const float lw = horse_neck ? 0.22f : 0.24f;
    const float lr = wool ? 0.78f : br, lg = wool ? 0.70f : bg, lb = wool ? 0.62f : bb;
    push_part(out, p.x, p.y, p.z, body_yaw, -lx, leg_h,  lz, 0, -leg_h*0.5f, 0, lw, leg_h, lw, 0,0,1,1,1, kLayerWhite, body_yaw,  s, 0, lr, lg, lb, hurt, kFlagSolidTint);
    push_part(out, p.x, p.y, p.z, body_yaw,  lx, leg_h,  lz, 0, -leg_h*0.5f, 0, lw, leg_h, lw, 0,0,1,1,1, kLayerWhite, body_yaw, -s, 0, lr, lg, lb, hurt, kFlagSolidTint);
    push_part(out, p.x, p.y, p.z, body_yaw, -lx, leg_h, -lz, 0, -leg_h*0.5f, 0, lw, leg_h, lw, 0,0,1,1,1, kLayerWhite, body_yaw, -s, 0, lr, lg, lb, hurt, kFlagSolidTint);
    push_part(out, p.x, p.y, p.z, body_yaw,  lx, leg_h, -lz, 0, -leg_h*0.5f, 0, lw, leg_h, lw, 0,0,1,1,1, kLayerWhite, body_yaw,  s, 0, lr, lg, lb, hurt, kFlagSolidTint);
    const float by = leg_h + body_h * 0.45f + std::fabs(std::sin(limb_swing * 0.6662f)) * 0.022f * limb_amt;
    const float bsway = std::sin(limb_swing * 0.6662f) * 0.03f * limb_amt;
    push_part(out, p.x, p.y, p.z, body_yaw, 0, by, 0, 0, 0, 0, body_w, body_h, body_l, 0,0,1,1,1, kLayerWhite, body_yaw, 0, bsway, br, bg, bb, hurt, kFlagSolidTint);
    if (horse_neck) {
        const float ny = by + body_h * 0.35f, nz = body_l * 0.42f;
        push_part(out, p.x, p.y, p.z, body_yaw, 0, ny, nz, 0, 0.32f, 0.14f, 0.28f, 0.72f, 0.34f, 0,0,1,1,1, kLayerWhite, body_yaw, 0.45f, 0, br*0.9f, bg*0.9f, bb*0.9f, hurt, kFlagSolidTint);
        push_part(out, p.x, p.y, p.z, body_yaw, 0, ny + 0.62f, nz + 0.32f, 0, 0.04f, 0.22f, 0.32f, 0.30f, 0.56f, 0,0,1,1,1, kLayerWhite, head_yaw, hp + 0.25f, 0, hr, hg, hb, hurt, kFlagSolidTint);
        push_part(out, p.x, p.y, p.z, body_yaw, 0, by + 0.18f, -body_l * 0.52f, 0, -0.32f, -0.06f, 0.16f, 0.72f, 0.16f, 0,0,1,1,1, kLayerWhite, body_yaw, -0.35f, 0, br*0.55f, bg*0.55f, bb*0.55f, hurt, kFlagSolidTint);
    } else {
        const float hy = by + body_h * 0.25f, hz = body_l * 0.52f;
        push_part(out, p.x, p.y, p.z, body_yaw, 0, hy, hz, 0, 0.08f, 0.18f, 0.48f, 0.46f, 0.48f, 0,0,1,1,1, kLayerWhite, head_yaw, hp, 0, hr, hg, hb, hurt, kFlagSolidTint);
        if (snout) {
            push_part(out, p.x, p.y, p.z, body_yaw, 0, hy, hz, 0, -0.04f, 0.48f, 0.24f, 0.18f, 0.14f, 0,0,1,1,1, kLayerWhite, head_yaw, hp, 0, hr*0.92f, hg*0.72f, hb*0.75f, hurt, kFlagSolidTint);
        }
        if (horns) {
            push_part(out, p.x, p.y, p.z, body_yaw, 0, hy, hz, -0.26f, 0.32f, 0.18f, 0.08f, 0.20f, 0.08f, 0,0,1,1,1, kLayerWhite, head_yaw, hp, 0, 0.85f, 0.82f, 0.76f, hurt, kFlagSolidTint);
            push_part(out, p.x, p.y, p.z, body_yaw, 0, hy, hz,  0.26f, 0.32f, 0.18f, 0.08f, 0.20f, 0.08f, 0,0,1,1,1, kLayerWhite, head_yaw, hp, 0, 0.85f, 0.82f, 0.76f, hurt, kFlagSolidTint);
        }
        if (wolf_tail) {
            push_part(out, p.x, p.y, p.z, body_yaw, 0, by + 0.08f, -body_l * 0.52f, 0, 0, -0.22f, 0.12f, 0.12f, 0.48f, 0,0,1,1,1, kLayerWhite, body_yaw, 0.55f, 0, br, bg, bb, hurt, kFlagSolidTint);
        }
    }
}

void push_chicken(std::vector<EntityPartGPU>& out, const Entity& e,
                  const Vec3& p, float body_yaw, float head_yaw, float hurt, float anim_t,
                  float limb_swing, float limb_amt) {
    const float s = std::sin(limb_swing * 0.6662f) * 1.1f * limb_amt;
    const float flap = std::sin(anim_t * 6.0f + static_cast<float>(e.id)) * 0.18f;
    push_part(out, p.x, p.y, p.z, body_yaw, -0.10f, 0.30f, 0, 0, -0.15f, 0, 0.08f, 0.30f, 0.08f, 0,0,1,1,1, kLayerWhite, body_yaw, s, 0, 0.92f, 0.72f, 0.18f, hurt, kFlagSolidTint);
    push_part(out, p.x, p.y, p.z, body_yaw,  0.10f, 0.30f, 0, 0, -0.15f, 0, 0.08f, 0.30f, 0.08f, 0,0,1,1,1, kLayerWhite, body_yaw, -s, 0, 0.92f, 0.72f, 0.18f, hurt, kFlagSolidTint);
    push_part(out, p.x, p.y, p.z, body_yaw, 0, 0.48f, 0, 0, 0, 0, 0.38f, 0.36f, 0.50f, 0,0,1,1,1, kLayerWhite, body_yaw, 0, 0, 0.95f, 0.95f, 0.93f, hurt, kFlagSolidTint);
    push_part(out, p.x, p.y, p.z, body_yaw, -0.22f, 0.62f, 0, 0, -0.12f, 0, 0.06f, 0.24f, 0.38f, 0,0,1,1,1, kLayerWhite, body_yaw, 0,  flap, 0.90f, 0.90f, 0.88f, hurt, kFlagSolidTint);
    push_part(out, p.x, p.y, p.z, body_yaw,  0.22f, 0.62f, 0, 0, -0.12f, 0, 0.06f, 0.24f, 0.38f, 0,0,1,1,1, kLayerWhite, body_yaw, 0, -flap, 0.90f, 0.90f, 0.88f, hurt, kFlagSolidTint);
    push_part(out, p.x, p.y, p.z, body_yaw, 0, 0.70f, 0.24f, 0, 0.08f, 0.04f, 0.26f, 0.34f, 0.22f, 0,0,1,1,1, kLayerWhite, head_yaw, e.pitch * kDegToRad, 0, 0.96f, 0.96f, 0.94f, hurt, kFlagSolidTint);
    push_part(out, p.x, p.y, p.z, body_yaw, 0, 0.70f, 0.24f, 0, 0.04f, 0.22f, 0.24f, 0.12f, 0.14f, 0,0,1,1,1, kLayerWhite, head_yaw, e.pitch * kDegToRad, 0, 0.94f, 0.68f, 0.14f, hurt, kFlagSolidTint);
    push_part(out, p.x, p.y, p.z, body_yaw, 0, 0.70f, 0.24f, 0, -0.05f, 0.18f, 0.10f, 0.12f, 0.08f, 0,0,1,1,1, kLayerWhite, head_yaw, e.pitch * kDegToRad, 0, 0.84f, 0.14f, 0.14f, hurt, kFlagSolidTint);
}

void push_spider(std::vector<EntityPartGPU>& out, const Entity& e,
                 const Vec3& p, float body_yaw, float head_yaw, float hurt,
                 float limb_swing, float limb_amt) {
    (void)e;
    push_part(out, p.x, p.y, p.z, body_yaw, 0, 0.42f, -0.45f, 0, 0, 0, 0.62f, 0.50f, 0.72f, 0,0,1,1,1, kLayerWhite, body_yaw, 0, 0, 0.16f, 0.14f, 0.14f, hurt, kFlagSolidTint);
    push_part(out, p.x, p.y, p.z, body_yaw, 0, 0.40f, 0.06f,  0, 0, 0, 0.38f, 0.34f, 0.36f, 0,0,1,1,1, kLayerWhite, body_yaw, 0, 0, 0.18f, 0.15f, 0.15f, hurt, kFlagSolidTint);
    push_part(out, p.x, p.y, p.z, body_yaw, 0, 0.42f, 0.44f,  0, 0, 0.10f, 0.46f, 0.40f, 0.42f, 0,0,1,1,1, kLayerWhite, head_yaw, 0, 0, 0.14f, 0.12f, 0.12f, hurt, kFlagSolidTint);
    push_part(out, p.x, p.y, p.z, body_yaw, 0, 0.42f, 0.44f, -0.14f, 0.06f, 0.32f, 0.10f, 0.08f, 0.04f, 0,0,1,1,1, kLayerEmissive, head_yaw, 0, 0, 1.0f, 0.12f, 0.12f, 0, kFlagSolidTint | kFlagEmissive);
    push_part(out, p.x, p.y, p.z, body_yaw, 0, 0.42f, 0.44f,  0.14f, 0.06f, 0.32f, 0.10f, 0.08f, 0.04f, 0,0,1,1,1, kLayerEmissive, head_yaw, 0, 0, 1.0f, 0.12f, 0.12f, 0, kFlagSolidTint | kFlagEmissive);
    for (int i = 0; i < 4; ++i) {
        const float lz = -0.22f + static_cast<float>(i) * 0.18f;
        const float sw = std::sin(limb_swing * 0.9f + static_cast<float>(i) * 1.4f) * 0.35f * limb_amt;
        push_part(out, p.x, p.y, p.z, body_yaw, -0.24f, 0.40f, lz, -0.44f, -0.16f, 0, 0.88f, 0.10f, 0.10f, 0,0,1,1,1, kLayerWhite, body_yaw + sw, 0,  0.38f, 0.18f, 0.15f, 0.14f, hurt, kFlagSolidTint);
        push_part(out, p.x, p.y, p.z, body_yaw,  0.24f, 0.40f, lz,  0.44f, -0.16f, 0, 0.88f, 0.10f, 0.10f, 0,0,1,1,1, kLayerWhite, body_yaw - sw, 0, -0.38f, 0.18f, 0.15f, 0.14f, hurt, kFlagSolidTint);
    }
}

void push_enderman(std::vector<EntityPartGPU>& out, const Entity& e,
                   const Vec3& p, float body_yaw, float head_yaw, float hurt,
                   float limb_swing, float limb_amt) {
    const float s = std::sin(limb_swing * 0.6662f) * 0.8f * limb_amt;
    const float hp = e.pitch * kDegToRad;
    push_part(out, p.x, p.y, p.z, body_yaw, -0.14f, 1.56f, 0, 0, -0.78f, 0, 0.12f, 1.56f, 0.12f, 0,0,1,1,1, kLayerWhite, body_yaw,  s, 0, 0.08f, 0.08f, 0.09f, hurt, kFlagSolidTint);
    push_part(out, p.x, p.y, p.z, body_yaw,  0.14f, 1.56f, 0, 0, -0.78f, 0, 0.12f, 1.56f, 0.12f, 0,0,1,1,1, kLayerWhite, body_yaw, -s, 0, 0.08f, 0.08f, 0.09f, hurt, kFlagSolidTint);
    push_part(out, p.x, p.y, p.z, body_yaw, 0, 2.28f, 0, 0, -0.36f, 0, 0.48f, 0.72f, 0.24f, 0,0,1,1,1, kLayerWhite, body_yaw, 0, 0, 0.09f, 0.09f, 0.10f, hurt, kFlagSolidTint);
    push_part(out, p.x, p.y, p.z, body_yaw, -0.30f, 2.20f, 0, 0, -0.78f, 0, 0.12f, 1.56f, 0.12f, 0,0,1,1,1, kLayerWhite, body_yaw, -s*0.8f, 0.04f, 0.08f, 0.08f, 0.09f, hurt, kFlagSolidTint);
    push_part(out, p.x, p.y, p.z, body_yaw,  0.30f, 2.20f, 0, 0, -0.78f, 0, 0.12f, 1.56f, 0.12f, 0,0,1,1,1, kLayerWhite, body_yaw,  s*0.8f, -0.04f, 0.08f, 0.08f, 0.09f, hurt, kFlagSolidTint);
    push_part(out, p.x, p.y, p.z, body_yaw, 0, 2.28f, 0, 0, 0.24f, 0, 0.48f, 0.48f, 0.48f, 0,0,1,1,1, kLayerWhite, head_yaw, hp, 0, 0.08f, 0.08f, 0.10f, hurt, kFlagSolidTint);
    push_part(out, p.x, p.y, p.z, body_yaw, 0, 2.28f, 0, -0.14f, 0.22f, 0.25f, 0.14f, 0.06f, 0.03f, 0,0,1,1,1, kLayerEmissive, head_yaw, hp, 0, 0.85f, 0.28f, 1.0f, 0, kFlagSolidTint | kFlagEmissive);
    push_part(out, p.x, p.y, p.z, body_yaw, 0, 2.28f, 0,  0.14f, 0.22f, 0.25f, 0.14f, 0.06f, 0.03f, 0,0,1,1,1, kLayerEmissive, head_yaw, hp, 0, 0.85f, 0.28f, 1.0f, 0, kFlagSolidTint | kFlagEmissive);
}

void push_slime(std::vector<EntityPartGPU>& out, const Entity& e,
                const Vec3& p, float body_yaw, float hurt, float anim_t, bool magma) {
    const float sz = std::max(0.51f, e.height);
    const float squish = 1.0f + std::sin(anim_t * 3.8f + static_cast<float>(e.id)) * 0.06f;
    const float r = magma ? 0.28f : 0.34f, g = magma ? 0.10f : 0.78f, b = magma ? 0.08f : 0.32f;
    push_part(out, p.x, p.y, p.z, body_yaw, 0, sz * 0.5f, 0, 0, 0, 0, sz * squish, sz / squish, sz * squish, 0,0,1,1,1, kLayerWhite, body_yaw, 0, 0, r, g, b, hurt, kFlagSolidTint);
    push_part(out, p.x, p.y, p.z, body_yaw, 0, sz * 0.58f, 0, -sz*0.18f, sz*0.08f, sz*0.51f, sz*0.16f, sz*0.16f, 0.04f, 0,0,1,1,1, magma ? kLayerEmissive : kLayerWhite, body_yaw, 0, 0, magma ? 1.0f : 0.08f, magma ? 0.72f : 0.18f, 0.08f, 0, kFlagSolidTint | (magma ? kFlagEmissive : 0u));
    push_part(out, p.x, p.y, p.z, body_yaw, 0, sz * 0.58f, 0,  sz*0.18f, sz*0.08f, sz*0.51f, sz*0.16f, sz*0.16f, 0.04f, 0,0,1,1,1, magma ? kLayerEmissive : kLayerWhite, body_yaw, 0, 0, magma ? 1.0f : 0.08f, magma ? 0.72f : 0.18f, 0.08f, 0, kFlagSolidTint | (magma ? kFlagEmissive : 0u));
}

void push_iron_golem(std::vector<EntityPartGPU>& out, const Entity& e,
                     const Vec3& p, float body_yaw, float head_yaw, float hurt,
                     float limb_swing, float limb_amt) {
    const float s = std::sin(limb_swing * 0.5f) * 0.85f * limb_amt;
    const float hp = e.pitch * kDegToRad;
    push_part(out, p.x, p.y, p.z, body_yaw, -0.26f, 1.0f, 0, 0, -0.50f, 0, 0.34f, 1.0f, 0.32f, 0,0,1,1,1, kLayerWhite, body_yaw,  s, 0, 0.80f, 0.79f, 0.76f, hurt, kFlagSolidTint);
    push_part(out, p.x, p.y, p.z, body_yaw,  0.26f, 1.0f, 0, 0, -0.50f, 0, 0.34f, 1.0f, 0.32f, 0,0,1,1,1, kLayerWhite, body_yaw, -s, 0, 0.80f, 0.79f, 0.76f, hurt, kFlagSolidTint);
    push_part(out, p.x, p.y, p.z, body_yaw, 0, 1.62f, 0, 0, 0.12f, 0, 1.12f, 0.90f, 0.68f, 0,0,1,1,1, kLayerWhite, body_yaw, 0, 0, 0.84f, 0.83f, 0.80f, hurt, kFlagSolidTint);
    push_part(out, p.x, p.y, p.z, body_yaw, -0.68f, 2.02f, 0, 0, -0.82f, 0, 0.24f, 1.65f, 0.34f, 0,0,1,1,1, kLayerWhite, body_yaw, -s*0.9f, 0.05f, 0.78f, 0.77f, 0.74f, hurt, kFlagSolidTint);
    push_part(out, p.x, p.y, p.z, body_yaw,  0.68f, 2.02f, 0, 0, -0.82f, 0, 0.24f, 1.65f, 0.34f, 0,0,1,1,1, kLayerWhite, body_yaw,  s*0.9f, -0.05f, 0.78f, 0.77f, 0.74f, hurt, kFlagSolidTint);
    push_part(out, p.x, p.y, p.z, body_yaw, 0, 2.18f, 0.10f, 0, 0.28f, 0, 0.50f, 0.62f, 0.50f, 0,0,1,1,1, kLayerWhite, head_yaw, hp, 0, 0.86f, 0.85f, 0.82f, hurt, kFlagSolidTint);
    push_part(out, p.x, p.y, p.z, body_yaw, 0, 2.18f, 0.10f, 0, 0.10f, 0.30f, 0.12f, 0.24f, 0.12f, 0,0,1,1,1, kLayerWhite, head_yaw, hp, 0, 0.70f, 0.69f, 0.66f, hurt, kFlagSolidTint);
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
    const std::string ent_op_fs = build_entity_fs(false);
    const std::string ent_cu_fs = build_entity_fs(true);
    const std::string pvp_op_fs = build_entity_pvp_fs(false);
    const std::string pvp_cu_fs = build_entity_pvp_fs(true);
    program_ = gl::build_or_load_cached_program("entity_pbr_op_v2", kEntityVS, ent_op_fs.c_str());
    program_cutout_ = gl::build_or_load_cached_program("entity_pbr_cu_v2", kEntityVS, ent_cu_fs.c_str());
    if (!program_ || !program_cutout_) return false;
    pvp_program_ = gl::build_or_load_cached_program("entity_pvp_op_v2", kEntityPvpVS, pvp_op_fs.c_str());
    pvp_program_cutout_ = gl::build_or_load_cached_program("entity_pvp_cu_v2", kEntityPvpVS, pvp_cu_fs.c_str());
    if (!pvp_program_ || !pvp_program_cutout_) return false;

    auto load_ent_locs = [](uint32_t prog, EntLocs& u) {
        u.vp = gl::glGetUniformLocation(prog, "uViewProj");
        u.light_vp = gl::glGetUniformLocation(prog, "uLightVP");
        u.shadow_en = gl::glGetUniformLocation(prog, "uShadowEnabled");
        u.eye = gl::glGetUniformLocation(prog, "uEyePos");
        u.sun_dir = gl::glGetUniformLocation(prog, "uSunDir");
        u.sun_col = gl::glGetUniformLocation(prog, "uSunColor");
        u.sky_zen = gl::glGetUniformLocation(prog, "uSkyZenith");
        u.sky_hor = gl::glGetUniformLocation(prog, "uSkyHorizon");
        u.ground_col = gl::glGetUniformLocation(prog, "uGroundBounce");
        u.fog_params = gl::glGetUniformLocation(prog, "uFogParams");
        u.dyn_count = gl::glGetUniformLocation(prog, "uDynLightCount");
        u.dyn_pos_r = gl::glGetUniformLocation(prog, "uDynLightPosR");
        u.dyn_col = gl::glGetUniformLocation(prog, "uDynLightCol");
        u.direct_exp = gl::glGetUniformLocation(prog, "uDirectExp");
    };
    auto load_pvp_locs = [](uint32_t prog, EntPvpLocs& u) {
        u.vp = gl::glGetUniformLocation(prog, "uViewProj");
        u.eye = gl::glGetUniformLocation(prog, "uEyePos");
        u.sun_dir = gl::glGetUniformLocation(prog, "uSunDir");
        u.sun_col = gl::glGetUniformLocation(prog, "uSunColor");
        u.sky_zen = gl::glGetUniformLocation(prog, "uSkyZenith");
        u.sky_hor = gl::glGetUniformLocation(prog, "uSkyHorizon");
        u.ground_col = gl::glGetUniformLocation(prog, "uGroundBounce");
        u.fog_params = gl::glGetUniformLocation(prog, "uFogParams");
        u.direct_exp = gl::glGetUniformLocation(prog, "uDirectExp");
    };
    load_ent_locs(program_, ent_op_u_);
    load_ent_locs(program_cutout_, ent_cu_u_);
    load_pvp_locs(pvp_program_, pvp_op_u_);
    load_pvp_locs(pvp_program_cutout_, pvp_cu_u_);
    shadow_program_ = gl::build_or_load_cached_program("entity_shadow_v1", kEntityShadowVS, kEntityShadowFS);
    if (!shadow_program_) return false;
    hand_item_prog_ = gl::build_or_load_cached_program("entity_hand_item_v8", kHandItemVS, kHandItemFS);
    if (!hand_item_prog_) return false;
    hi_mvp_ = gl::glGetUniformLocation(hand_item_prog_, "uMVP");
    hi_model_ = gl::glGetUniformLocation(hand_item_prog_, "uModel");
    hi_nmat_ = gl::glGetUniformLocation(hand_item_prog_, "uNormalMat");
    hi_mode_ = gl::glGetUniformLocation(hand_item_prog_, "uMode");
    hi_slices_ = gl::glGetUniformLocation(hand_item_prog_, "uSlices");
    hi_uv_ = gl::glGetUniformLocation(hand_item_prog_, "uUVRect");
    hi_layers_ = gl::glGetUniformLocation(hand_item_prog_, "uLayers");
    hi_tint_ = gl::glGetUniformLocation(hand_item_prog_, "uTint");
    hi_tint_top_only_ = gl::glGetUniformLocation(hand_item_prog_, "uTintTopOnly");
    hi_sun_dir_ = gl::glGetUniformLocation(hand_item_prog_, "uSunDir");
    hi_sun_ = gl::glGetUniformLocation(hand_item_prog_, "uSunColor");
    hi_amb_ = gl::glGetUniformLocation(hand_item_prog_, "uAmbient");
    hi_enc_ = gl::glGetUniformLocation(hand_item_prog_, "uEnchanted");
    hi_time_ = gl::glGetUniformLocation(hand_item_prog_, "uTime");
    hi_direct_exp_ = gl::glGetUniformLocation(hand_item_prog_, "uDirectExp");
    hi_fog_params_ = gl::glGetUniformLocation(hand_item_prog_, "uFogParams");
    hi_sky_hor_ = gl::glGetUniformLocation(hand_item_prog_, "uSkyHorizon");
    hi_eye_ = gl::glGetUniformLocation(hand_item_prog_, "uEyePos");
    hi_hurt_ = gl::glGetUniformLocation(hand_item_prog_, "uHurt");
    gl::glCreateVertexArrays(1, &hand_item_vao_);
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
    cutout_staging_.reserve(256u);
    hand_staging_.reserve(kMaxHandBoxes);
    visible_nametags_.reserve(48u);
    return true;
}

void EntityRenderer::destroy() {
    staging_.clear();
    shadow_staging_.clear();
    cutout_staging_.clear();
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
    if (pvp_program_cutout_) { gl::glDeleteProgram(pvp_program_cutout_); pvp_program_cutout_ = 0; }
    if (pvp_program_) { gl::glDeleteProgram(pvp_program_); pvp_program_ = 0; }
    if (program_cutout_) { gl::glDeleteProgram(program_cutout_); program_cutout_ = 0; }
    if (program_) { gl::glDeleteProgram(program_); program_ = 0; }
}

void EntityRenderer::prepare_entities(
    const Frustum* frustum, const Vec3& eye,
    EntityManager& entities, double alpha,
    int32_t self_eid, uint32_t frame_slot,
    const ChunkWorld* world, const BlockPalette* pal,
    bool entity_culling, int render_distance,
    float anim_time_sec, bool capes_enabled, float day_factor,
    bool bendy_limbs, const Entity* self_override, bool self_lower_only) {
    last_box_count_ = 0;
    last_opaque_box_count_ = 0;
    last_shadow_box_count_ = 0;
    staging_.clear();
    shadow_staging_.clear();
    cutout_staging_.clear();
    dropped_items_.clear();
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

    if (self_override) {
        const Vec3 sp = self_override->interpolated_pos(alpha);
        const float hurt = std::clamp(static_cast<float>(self_override->hurt_ticks) / 10.0f, 0.0f, 1.0f);
        const float by = self_override->interpolated_body_yaw(alpha) * kDegToRad;
        const float hy = self_override->interpolated_head_yaw(alpha) * kDegToRad;
        const float la = self_override->prev_limb_swing_amount + (self_override->limb_swing_amount - self_override->prev_limb_swing_amount) * static_cast<float>(alpha);
        const float ls = self_override->limb_swing - self_override->limb_swing_amount * (1.0f - static_cast<float>(alpha));
        const float sw_p = self_override->interpolated_swing_progress(alpha);
        const float sn_w = Entity::lerp_field(self_override->prev_anim_sneak, self_override->anim_sneak, alpha);
        const float sp_w = Entity::lerp_field(self_override->prev_anim_sprint, self_override->anim_sprint, alpha);
        const float ai_w = Entity::lerp_field(self_override->prev_anim_air, self_override->anim_air, alpha);
        const float ld_s = Entity::lerp_field(self_override->prev_land_squash, self_override->land_squash, alpha);
        push_humanoid_player(shadow_staging_, *self_override, sp, by, hy, hurt, anim_time_sec,
                             !self_override->invisible, capes_enabled, ls, la, 0, bendy_limbs, self_lower_only, 0.0f, world,
                             sw_p, sn_w, sp_w, ai_w, ld_s);
        ++shadow_ents;
    }

    for (auto& [eid, e] : entities.entities) {
        if (eid == self_eid || e.spectator) continue;
        if (e.dead && e.death_ticks >= 20) continue;
        const bool is_player = (e.kind == Entity::Kind::PLAYER);
        const bool is_stand = (e.kind == Entity::Kind::ARMOR_STAND);
        const bool is_mob = (e.kind == Entity::Kind::MOB);

        const Vec3 p = e.interpolated_pos(alpha);
        const float dx = p.x - eye.x, dy = p.y - eye.y, dz = p.z - eye.z;
        const float d2 = dx * dx + dy * dy + dz * dz;

        const bool may_tag =
            (visible_nametags_.size() < 48u) && !e.dead &&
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

        if (e.kind == Entity::Kind::ITEM) {
            if (d2 > kSmallMaxD2) continue;
            if (frustum && !frustum->aabb_visible(p.x - 0.4f, p.y - 0.1f, p.z - 0.4f,
                                                  p.x + 0.4f, p.y + 0.85f, p.z + 0.4f)) {
                continue;
            }
            dropped_items_.push_back({
                p, e.dropped_item_id, e.dropped_item_damage, e.dropped_item_count,
                e.dropped_item_rgba, e.dropped_item_enchanted,
                static_cast<float>(e.age_ticks) + static_cast<float>(alpha),
                e.hover_start, d2});
            continue;
        }

        if (shadow_staging_.size() + staging_.size() + 30u >= kMaxBoxes) continue;

        const float max_d2 = is_player ? player_max_d2 : (is_stand ? kSmallMaxD2 : kMobMaxD2);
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

        const float death_roll = e.dead ? std::min(1.0f, (static_cast<float>(e.death_ticks) + static_cast<float>(alpha)) / 10.0f) * 1.50f : 0.0f;
        const float hurt = e.dead ? 1.0f : std::clamp(static_cast<float>(e.hurt_ticks) / 10.0f, 0.0f, 1.0f);
        const float body_yaw = e.interpolated_body_yaw(alpha) * kDegToRad;
        const float head_yaw = e.interpolated_head_yaw(alpha) * kDegToRad;
        const float limb_amt = e.prev_limb_swing_amount + (e.limb_swing_amount - e.prev_limb_swing_amount) * static_cast<float>(alpha);
        const float limb_sw = e.limb_swing - e.limb_swing_amount * (1.0f - static_cast<float>(alpha));

        // Lobby 100+ FPS LOD & shadow-caster cap (<=12 entities within 24m)
        const int lod = (d2 > 48.0f * 48.0f) ? 2 : ((d2 > 14.0f * 14.0f) ? 1 : 0);
        const bool casts_shadow = (!e.dead && d2 <= kShadowMaxD2 && shadow_ents < 12 && shadow_staging_.size() + 24u < 256u);
        auto& dst = casts_shadow ? shadow_staging_ : staging_;
        if (casts_shadow) ++shadow_ents;

        if (is_player) {
            const float sw_p = e.interpolated_swing_progress(alpha);
            const float sn_w = Entity::lerp_field(e.prev_anim_sneak, e.anim_sneak, alpha);
            const float sp_w = Entity::lerp_field(e.prev_anim_sprint, e.anim_sprint, alpha);
            const float ai_w = Entity::lerp_field(e.prev_anim_air, e.anim_air, alpha);
            const float ld_s = Entity::lerp_field(e.prev_land_squash, e.land_squash, alpha);
            push_humanoid_player(dst, e, p, body_yaw, head_yaw, hurt, anim_time_sec, !e.invisible, capes_enabled,
                                 limb_sw, limb_amt, lod, bendy_limbs, false, death_roll, world,
                                 sw_p, sn_w, sp_w, ai_w, ld_s);
        } else if (is_mob) {
            uint8_t biome = 1;
            if (world) biome = world->get_biome(static_cast<int>(std::floor(p.x)), static_cast<int>(std::floor(p.z)));
            const bool desert = (biome == 2 || biome == 17 || biome == 130);
            const bool snowy = (biome == 12 || biome == 13 || biome == 30 || biome == 31 || biome == 158);
            if (e.mob_type == 50) push_creeper(dst, e, p, body_yaw, head_yaw, hurt, anim_time_sec, day_factor, limb_sw, limb_amt);
            else if (e.mob_type == 51) push_skeleton(dst, e, p, body_yaw, head_yaw, hurt, anim_time_sec, day_factor, limb_sw, limb_amt);
            else if (e.mob_type == 52) push_spider(dst, e, p, body_yaw, head_yaw, hurt, limb_sw, limb_amt);
            else if (e.mob_type == 55) push_slime(dst, e, p, body_yaw, hurt, anim_time_sec, false);
            else if (e.mob_type == 58) push_enderman(dst, e, p, body_yaw, head_yaw, hurt, limb_sw, limb_amt);
            else if (e.mob_type == 62) push_slime(dst, e, p, body_yaw, hurt, anim_time_sec, true);
            else if (e.mob_type == 90) push_quadruped(dst, e, p, body_yaw, head_yaw, hurt, limb_sw, limb_amt, 0.96f, 0.68f, 0.66f, 0.96f, 0.68f, 0.66f, 0.38f, 0.60f, 0.50f, 0.88f, true, false, false, false, false);
            else if (e.mob_type == 91) push_quadruped(dst, e, p, body_yaw, head_yaw, hurt, limb_sw, limb_amt, 0.92f, 0.92f, 0.90f, 0.72f, 0.62f, 0.54f, 0.68f, 0.64f, 0.60f, 0.92f, false, false, true, false, false);
            else if (e.mob_type == 92) push_quadruped(dst, e, p, body_yaw, head_yaw, hurt, limb_sw, limb_amt, 0.38f, 0.25f, 0.18f, 0.44f, 0.30f, 0.22f, 0.72f, 0.72f, 0.64f, 1.06f, false, true, false, false, false);
            else if (e.mob_type == 93) push_chicken(dst, e, p, body_yaw, head_yaw, hurt, anim_time_sec, limb_sw, limb_amt);
            else if (e.mob_type == 95) {
                const float wr = snowy ? 0.92f : 0.78f, wg = snowy ? 0.95f : 0.76f, wb = snowy ? 0.98f : 0.74f;
                push_quadruped(dst, e, p, body_yaw, head_yaw, hurt, limb_sw, limb_amt, wr, wg, wb, wr, wg, wb, 0.48f, 0.38f, 0.34f, 0.74f, true, false, false, false, true);
            } else if (e.mob_type == 99) push_iron_golem(dst, e, p, body_yaw, head_yaw, hurt, limb_sw, limb_amt);
            else if (e.mob_type == 100) push_quadruped(dst, e, p, body_yaw, head_yaw, hurt, limb_sw, limb_amt, 0.54f, 0.36f, 0.22f, 0.48f, 0.32f, 0.19f, 0.92f, 0.62f, 0.62f, 1.38f, false, false, false, true, false);
            else if (e.mob_type == 120) push_villager(dst, e, p, body_yaw, head_yaw, hurt, anim_time_sec, limb_sw, limb_amt);
            else {
                const float zh = desert ? 0.22f : (snowy ? 0.10f : 0.0f);
                push_zombie(dst, e, p, body_yaw, head_yaw, std::max(hurt, zh * 0.25f), anim_time_sec, day_factor, limb_sw, limb_amt);
            }
        } else if (is_stand && !e.invisible) {
            push_part(dst, p.x, p.y, p.z, body_yaw, 0.0f, 0.0f, 0.0f,
                      0.0f, e.height * 0.5f, 0.0f, e.half_width * 1.4f, e.height, 0.22f,
                      0, 0, 1, 1, 1, kLayerWhite, body_yaw, 0.0f, 0.0f,
                      0.72f, 0.58f, 0.38f, hurt, kFlagSolidTint);
        } else if (e.kind == Entity::Kind::PROJECTILE) {
            push_part(dst, p.x, p.y, p.z, body_yaw, 0.0f, e.height * 0.5f, 0.0f,
                      0.0f, 0.0f, 0.0f, e.half_width * 2.0f, e.height, e.half_width * 2.0f,
                      0, 0, 1, 1, 1, kLayerWhite, body_yaw, 0.0f, 0.0f,
                      0.30f, 0.90f, 1.00f, 0.0f, kFlagSolidTint);
        }
    }

    if (dropped_items_.size() > 64u) {
        std::sort(dropped_items_.begin(), dropped_items_.end(),
                  [](const DroppedItemDraw& a, const DroppedItemDraw& b) { return a.dist2 < b.dist2; });
        dropped_items_.resize(64u);
    }

    // Partition into [shadow opaque | other opaque | cutout] so Early-Z stays ON for all body/skin/cape/weapon boxes!
    auto split_cutouts = [&](std::vector<EntityPartGPU>& vec) {
        size_t w = 0;
        for (size_t i = 0; i < vec.size(); ++i) {
            if (((vec[i].color_flags >> 28u) & kFlagCutout) != 0u) cutout_staging_.push_back(vec[i]);
            else vec[w++] = vec[i];
        }
        vec.resize(w);
    };
    split_cutouts(shadow_staging_);
    split_cutouts(staging_);

    last_shadow_box_count_ = static_cast<uint32_t>(shadow_staging_.size());
    const uint32_t far_op_count = static_cast<uint32_t>(staging_.size());
    last_opaque_box_count_ = last_shadow_box_count_ + far_op_count;
    const uint32_t cu_count = static_cast<uint32_t>(cutout_staging_.size());
    const uint32_t count = last_opaque_box_count_ + cu_count;
    last_box_count_ = count;
    if (count == 0u) return;

    const uint32_t slot = frame_slot % kInFlight;
    EntityPartGPU* base = ring_ptr_ + static_cast<size_t>(slot) * kMaxBoxes;
    if (last_shadow_box_count_ > 0u) {
        std::memcpy(base, shadow_staging_.data(),
                    static_cast<size_t>(last_shadow_box_count_) * sizeof(EntityPartGPU));
    }
    if (far_op_count > 0u) {
        std::memcpy(base + last_shadow_box_count_, staging_.data(),
                    static_cast<size_t>(far_op_count) * sizeof(EntityPartGPU));
    }
    if (cu_count > 0u) {
        std::memcpy(base + last_opaque_box_count_, cutout_staging_.data(),
                    static_cast<size_t>(cu_count) * sizeof(EntityPartGPU));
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
    const int n_lights = std::clamp(lp.dyn_light_count, 0, 4);
    float pos_r[16]{};
    float cols[16]{};
    if (!use_pvp_prog && n_lights > 0) {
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
    }
    auto bind_pvp_u = [&](const EntPvpLocs& u) {
        gl::glUniformMatrix4fv(u.vp, 1, GL_FALSE, view_proj.m);
        gl::glUniform3f(u.eye, eye.x, eye.y, eye.z);
        gl::glUniform3f(u.sun_dir, lp.sun_dir.x, lp.sun_dir.y, lp.sun_dir.z);
        gl::glUniform3f(u.sun_col, lp.sun_col.x, lp.sun_col.y, lp.sun_col.z);
        gl::glUniform3f(u.sky_zen, lp.sky_zen.x, lp.sky_zen.y, lp.sky_zen.z);
        gl::glUniform3f(u.sky_hor, lp.sky_hor.x, lp.sky_hor.y, lp.sky_hor.z);
        gl::glUniform3f(u.ground_col, lp.ground_col.x, lp.ground_col.y, lp.ground_col.z);
        gl::glUniform2f(u.fog_params, lp.fog_inv, lp.fog_bias);
        if (u.direct_exp >= 0) gl::glUniform1f(u.direct_exp, lp.direct_exp);
    };
    auto bind_ent_u = [&](const EntLocs& u) {
        gl::glUniformMatrix4fv(u.vp, 1, GL_FALSE, view_proj.m);
        gl::glUniformMatrix4fv(u.light_vp, 1, GL_FALSE, lp.light_vp.m);
        gl::glUniform1f(u.shadow_en, (lp.shadows_active && lp.shadow_tex != 0u) ? 1.0f : 0.0f);
        gl::glUniform3f(u.eye, eye.x, eye.y, eye.z);
        gl::glUniform3f(u.sun_dir, lp.sun_dir.x, lp.sun_dir.y, lp.sun_dir.z);
        gl::glUniform3f(u.sun_col, lp.sun_col.x, lp.sun_col.y, lp.sun_col.z);
        gl::glUniform3f(u.sky_zen, lp.sky_zen.x, lp.sky_zen.y, lp.sky_zen.z);
        gl::glUniform3f(u.sky_hor, lp.sky_hor.x, lp.sky_hor.y, lp.sky_hor.z);
        gl::glUniform3f(u.ground_col, lp.ground_col.x, lp.ground_col.y, lp.ground_col.z);
        gl::glUniform2f(u.fog_params, lp.fog_inv, lp.fog_bias);
        gl::glUniform1i(u.dyn_count, n_lights);
        if (n_lights > 0) {
            gl::glUniform4fv(u.dyn_pos_r, 4, pos_r);
            gl::glUniform4fv(u.dyn_col, 4, cols);
        }
        if (u.direct_exp >= 0) gl::glUniform1f(u.direct_exp, lp.direct_exp);
    };

    gl::glBindTextureUnit(0, skin_tex_);
    if (lp.shadows_active && lp.shadow_tex != 0u) {
        gl::glBindTextureUnit(4, lp.shadow_tex);
    }
    gl::glBindVertexArray(vao_);

    const uint32_t base_inst = slot * kMaxBoxes;
    if (last_opaque_box_count_ > 0u) {
        if (use_pvp_prog) { gl::glUseProgram(pvp_program_); bind_pvp_u(pvp_op_u_); }
        else              { gl::glUseProgram(program_); bind_ent_u(ent_op_u_); }
        gl::glDrawElementsInstancedBaseInstance(
            GL_TRIANGLES, 36, GL_UNSIGNED_BYTE, nullptr,
            static_cast<GLsizei>(last_opaque_box_count_), base_inst);
    }
    const uint32_t cu_count = last_box_count_ - last_opaque_box_count_;
    if (cu_count > 0u) {
        if (use_pvp_prog) { gl::glUseProgram(pvp_program_cutout_); bind_pvp_u(pvp_cu_u_); }
        else              { gl::glUseProgram(program_cutout_); bind_ent_u(ent_cu_u_); }
        gl::glDrawElementsInstancedBaseInstance(
            GL_TRIANGLES, 36, GL_UNSIGNED_BYTE, nullptr,
            static_cast<GLsizei>(cu_count), base_inst + last_opaque_box_count_);
    }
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

void EntityRenderer::draw_dropped_items(
    const Mat4& view_proj, const Vec3& eye, const EntityLightParams* light,
    uint32_t item_atlas_tex, const ItemTextureAtlas* item_atlas,
    uint32_t block_albedo_arr, const BlockPalette* pal,
    float anim_time_sec) {
    if (dropped_items_.empty() || !hand_item_prog_ || !hand_item_vao_) return;
    EntityLightParams dl{};
    const EntityLightParams& lp = light ? *light : dl;
    constexpr float kVScale = 512.0f / 640.0f;

    gl::glEnable(GL_DEPTH_TEST);
    gl::glDepthFunc(GL_GREATER);
    gl::glDepthMask(GL_TRUE);
    gl::glUseProgram(hand_item_prog_);
    gl::glUniform3f(hi_sun_dir_, lp.sun_dir.x, lp.sun_dir.y, lp.sun_dir.z);
    gl::glUniform3f(hi_sun_, lp.sun_col.x * 0.72f + 0.28f, lp.sun_col.y * 0.72f + 0.28f, lp.sun_col.z * 0.72f + 0.28f);
    gl::glUniform3f(hi_amb_, (lp.sky_zen.x + lp.sky_hor.x) * 0.42f + 0.14f,
                    (lp.sky_zen.y + lp.sky_hor.y) * 0.42f + 0.14f,
                    (lp.sky_zen.z + lp.sky_hor.z) * 0.42f + 0.14f);
    gl::glUniform1f(hi_time_, anim_time_sec);
    if (hi_direct_exp_ >= 0) gl::glUniform1f(hi_direct_exp_, lp.direct_exp);
    if (hi_fog_params_ >= 0) gl::glUniform2f(hi_fog_params_, lp.fog_inv, lp.fog_bias);
    if (hi_sky_hor_ >= 0) gl::glUniform3f(hi_sky_hor_, lp.sky_hor.x, lp.sky_hor.y, lp.sky_hor.z);
    if (hi_eye_ >= 0) gl::glUniform3f(hi_eye_, eye.x, eye.y, eye.z);
    gl::glBindVertexArray(hand_item_vao_);
    if (item_atlas_tex) gl::glBindTextureUnit(0, item_atlas_tex);
    if (block_albedo_arr) gl::glBindTextureUnit(1, block_albedo_arr);

    const bool pvp_fast = (lp.direct_exp > 0.0f && !lp.shadows_active);
    const float max_drop_d2 = pvp_fast ? 256.0f : 400.0f;  // 16m PvP / 20m standard
    int last_mode = -1;
    int last_slices = -1;
    float last_enc = -1.0f, last_tto = -1.0f;
    float last_tr = -1.0f, last_tg = -1.0f, last_tb = -1.0f;
    for (const DroppedItemDraw& d : dropped_items_) {
        if (d.dist2 > max_drop_d2) continue;
        const int16_t iid = (d.id > 0) ? d.id : 266;  // graceful gold ingot fallback if metadata pending
        const bool is_block = is_3d_block_item(iid) && block_albedo_arr != 0u && pal != nullptr;
        const float bob = std::sin(d.age / 10.0f + d.hover_start) * 0.1f + 0.1f;
        const float spin_deg = (d.age / 20.0f + d.hover_start) * 57.29578f;
        int passes = (d.count > 48) ? 3 : (d.count > 1) ? 2 : 1;
        if (d.dist2 > 36.0f && passes > 2) passes = 2;
        if (pvp_fast && d.dist2 > 64.0f) passes = 1;

        float tr = 1.0f, tg = 1.0f, tb = 1.0f, ta = 1.0f;
        if (d.dye_rgba != 0) unpack_rgba_f(d.dye_rgba, tr, tg, tb, ta);
        else if (iid == 2 || iid == 18 || iid == 31 || iid == 161) { tr = 0.56f; tg = 0.86f; tb = 0.42f; }

        const float enc_v = d.enchanted ? 1.0f : 0.0f;
        const float tto_v = (iid == 2) ? 1.0f : 0.0f;
        if (enc_v != last_enc) { gl::glUniform1f(hi_enc_, enc_v); last_enc = enc_v; }
        if (tto_v != last_tto) { gl::glUniform1f(hi_tint_top_only_, tto_v); last_tto = tto_v; }

        if (is_block) {
            if (tr != last_tr || tg != last_tg || tb != last_tb) {
                gl::glUniform3f(hi_tint_, tr, tg, tb);
                last_tr = tr; last_tg = tg; last_tb = tb;
            }
            const uint16_t bst = static_cast<uint16_t>(((iid & 0xFF) << 4) | (d.damage & 0xF));
            const int layers[6] = {
                static_cast<int>(pal->layer_for_face(bst, 4) == 0xFFFFu ? 0 : pal->layer_for_face(bst, 4)),
                static_cast<int>(pal->layer_for_face(bst, 5) == 0xFFFFu ? 0 : pal->layer_for_face(bst, 5)),
                static_cast<int>(pal->layer_for_face(bst, 0) == 0xFFFFu ? 0 : pal->layer_for_face(bst, 0)),
                static_cast<int>(pal->layer_for_face(bst, 1) == 0xFFFFu ? 0 : pal->layer_for_face(bst, 1)),
                static_cast<int>(pal->layer_for_face(bst, 2) == 0xFFFFu ? 0 : pal->layer_for_face(bst, 2)),
                static_cast<int>(pal->layer_for_face(bst, 3) == 0xFFFFu ? 0 : pal->layer_for_face(bst, 3)),
            };
            if (last_mode != 1) {
                gl::glEnable(GL_CULL_FACE);
                gl::glCullFace(GL_BACK);
                gl::glUniform1i(hi_mode_, 1);
                last_mode = 1;
            }
            gl::glUniform1iv(hi_layers_, 6, layers);
            for (int k = 0; k < passes; ++k) {
                const float ox = (k == 0) ? 0.0f : ((k & 1 ? 1.0f : -1.0f) * 0.055f);
                const float oy = (k == 0) ? 0.0f : ((k & 2 ? 1.0f : -1.0f) * 0.040f);
                const float oz = (k == 0) ? 0.0f : ((k >= 3 ? 1.0f : -1.0f) * 0.055f);
                Mat4 M = mat4_translate(d.pos.x + ox, d.pos.y + bob + 0.16f + oy, d.pos.z + oz);
                M = mat4_mul(M, mat4_rotate_axis_deg(spin_deg, 0.0f, 1.0f, 0.0f));
                M = mat4_mul(M, mat4_scale(0.25f, 0.25f, 0.25f));
                const Mat4 mvp = mat4_mul(view_proj, M);
                float nm[9]; normal_mat3_from_mat4(M, nm);
                gl::glUniformMatrix4fv(hi_mvp_, 1, GL_FALSE, mvp.m);
                gl::glUniformMatrix4fv(hi_model_, 1, GL_FALSE, M.m);
                gl::glUniformMatrix3fv(hi_nmat_, 1, GL_FALSE, nm);
                gl::glDrawArrays(GL_TRIANGLES, 0, 36);
            }
        } else if (item_atlas_tex && item_atlas) {
            const IconUV uv = item_atlas->lookup(iid, d.damage);
            if (uv.tint_fallback && d.dye_rgba == 0) {
                unpack_rgba_f(item_meta_for(iid, d.damage).rgba, tr, tg, tb, ta);
            }
            if (tr != last_tr || tg != last_tg || tb != last_tb) {
                gl::glUniform3f(hi_tint_, tr, tg, tb);
                last_tr = tr; last_tg = tg; last_tb = tb;
            }
            if (last_mode != 0) {
                gl::glDisable(GL_CULL_FACE);
                gl::glUniform1i(hi_mode_, 0);
                last_mode = 0;
            }
            const int ns = (d.dist2 > 100.0f || pvp_fast) ? 1 : 3;
            const int nverts = ns * 6;
            if (hi_slices_ >= 0 && ns != last_slices) { gl::glUniform1i(hi_slices_, ns); last_slices = ns; }
            gl::glUniform4f(hi_uv_, uv.u0, uv.v0 * kVScale, uv.u1, uv.v1 * kVScale);
            for (int k = 0; k < passes; ++k) {
                const float oz = static_cast<float>(k) * 0.045f;
                Mat4 M = mat4_translate(d.pos.x, d.pos.y + bob + 0.25f, d.pos.z);
                M = mat4_mul(M, mat4_rotate_axis_deg(spin_deg, 0.0f, 1.0f, 0.0f));
                M = mat4_mul(M, mat4_translate(0.0f, 0.0f, oz));
                M = mat4_mul(M, mat4_scale(0.50f, 0.50f, 0.50f));
                const Mat4 mvp = mat4_mul(view_proj, M);
                float nm[9]; normal_mat3_from_mat4(M, nm);
                gl::glUniformMatrix4fv(hi_mvp_, 1, GL_FALSE, mvp.m);
                gl::glUniformMatrix4fv(hi_model_, 1, GL_FALSE, M.m);
                gl::glUniformMatrix3fv(hi_nmat_, 1, GL_FALSE, nm);
                gl::glDrawArrays(GL_TRIANGLES, 0, nverts);
            }
        }
    }
    gl::glEnable(GL_CULL_FACE);
}

void EntityRenderer::render_first_person_hand(
    uint32_t win_w, uint32_t win_h,
    const FirstPersonHandState& st,
    uint32_t /*frame_slot*/, const EntityLightParams* light,
    uint32_t item_atlas_tex, const IconUV* held_uv,
    uint32_t block_albedo_arr, const BlockPalette* pal) {
    if (!ring_ptr_ || !skin_tex_) return;

    constexpr float kPi = 3.14159265358979323846f;
    const float sp = std::clamp(st.swing_progress, 0.0f, 1.0f);
    const float equip = std::clamp(st.equip_progress, 0.0f, 1.0f);
    const float bob_x = std::sin(st.walk_bob * 0.5f) * 0.022f - std::clamp(st.sway_yaw, -1.5f, 1.5f) * 0.015f;
    const float bob_y = std::fabs(std::cos(st.walk_bob * 0.5f)) * 0.020f + std::clamp(st.sway_pitch, -1.5f, 1.5f) * 0.015f;

    const float aspect = static_cast<float>(win_w) / static_cast<float>(std::max(1u, win_h));
    const Mat4 proj = mat4_perspective_reversed_z(70.0f * kDegToRad, aspect, 0.05f, 10.0f);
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

    // Exact Mojang 1.7/1.8 rule: render bare Steve arm ONLY when empty-handed!
    if (st.item_id <= 0) {
        if (st.invisible || !hand_item_prog_ || !hand_item_vao_) return;
        const float f  = -0.3f * std::sin(std::sqrt(sp) * kPi);
        const float f1 =  0.4f * std::sin(std::sqrt(sp) * kPi * 2.0f);
        const float f2 = -0.4f * std::sin(sp * kPi);
        Mat4 M = mat4_translate(f + bob_x, f1 - bob_y, f2);
        M = mat4_mul(M, mat4_translate(0.64000005f, -0.6f, -0.71999997f));
        M = mat4_mul(M, mat4_translate(0.0f, equip * -0.6f, 0.0f));
        M = mat4_mul(M, mat4_rotate_axis_deg(45.0f, 0.0f, 1.0f, 0.0f));
        const float f3 = std::sin(sp * sp * kPi);
        const float f4 = std::sin(std::sqrt(sp) * kPi);
        M = mat4_mul(M, mat4_rotate_axis_deg(f4 * 70.0f, 0.0f, 1.0f, 0.0f));
        M = mat4_mul(M, mat4_rotate_axis_deg(f3 * -20.0f, 0.0f, 0.0f, 1.0f));
        M = mat4_mul(M, mat4_translate(-1.0f, 3.6f, 3.5f));
        M = mat4_mul(M, mat4_rotate_axis_deg(120.0f, 0.0f, 0.0f, 1.0f));
        M = mat4_mul(M, mat4_rotate_axis_deg(200.0f, 1.0f, 0.0f, 0.0f));
        M = mat4_mul(M, mat4_rotate_axis_deg(-135.0f, 0.0f, 1.0f, 0.0f));
        M = mat4_mul(M, mat4_translate(5.6f, 0.0f, 0.0f));
        const Mat4 mvp = mat4_mul(proj, M);
        float nm[9]; normal_mat3_from_mat4(M, nm);
        gl::glUseProgram(hand_item_prog_);
        gl::glUniformMatrix4fv(hi_mvp_, 1, GL_FALSE, mvp.m);
        gl::glUniformMatrix4fv(hi_model_, 1, GL_FALSE, M.m);
        gl::glUniformMatrix3fv(hi_nmat_, 1, GL_FALSE, nm);
        gl::glUniform3f(hi_sun_dir_, 0.35f, 0.85f, 0.45f);
        gl::glUniform3f(hi_sun_, lp.sun_col.x * 0.65f + 0.35f, lp.sun_col.y * 0.65f + 0.35f, lp.sun_col.z * 0.65f + 0.35f);
        gl::glUniform3f(hi_amb_, (lp.sky_zen.x + lp.sky_hor.x) * 0.38f + 0.16f,
                        (lp.sky_zen.y + lp.sky_hor.y) * 0.38f + 0.16f,
                        (lp.sky_zen.z + lp.sky_hor.z) * 0.38f + 0.16f);
        gl::glUniform3f(hi_tint_, 1.0f, 1.0f, 1.0f);
        gl::glUniform1f(hi_tint_top_only_, 0.0f);
        gl::glUniform1f(hi_enc_, 0.0f);
        gl::glUniform1f(hi_time_, st.anim_time_sec);
        if (hi_direct_exp_ >= 0) gl::glUniform1f(hi_direct_exp_, lp.direct_exp);
        if (hi_fog_params_ >= 0) gl::glUniform2f(hi_fog_params_, 0.0f, 0.0f);
        if (hi_eye_ >= 0) gl::glUniform3f(hi_eye_, 0.0f, 0.0f, 0.0f);
        if (hi_hurt_ >= 0) gl::glUniform1f(hi_hurt_, st.hurt);
        gl::glBindVertexArray(hand_item_vao_);
        gl::glBindTextureUnit(2, skin_tex_);
        gl::glDisable(GL_CULL_FACE);
        gl::glUniform1i(hi_mode_, 2);
        gl::glDrawArrays(GL_TRIANGLES, 0, 36);
        gl::glUniform1i(hi_mode_, 3);
        gl::glDrawArrays(GL_TRIANGLES, 0, 36);
        gl::glEnable(GL_CULL_FACE);
        return;
    }

    const bool is_block = is_3d_block_item(st.item_id) && block_albedo_arr != 0u && pal != nullptr;
    const bool is_sprite = (!is_block && item_atlas_tex != 0u && held_uv != nullptr);
    if (!hand_item_prog_ || (!is_block && !is_sprite)) return;

    // Exact verbatim MCP-919 ItemRenderer.java + 1.7 Animations matrix stack
    Mat4 M = mat4_translate(bob_x, -bob_y, 0.0f);
    const float use_sw = st.anim_17 ? sp : 0.0f;
    switch (st.use_kind) {
        case ItemUseKind::SWORD_BLOCK:
            M = mat4_mul(M, mat4_translate(0.0f, 0.22f, 0.0f));
            transform_fp_item(M, equip, use_sw, st.hand_scale);
            do_block_transforms(M);
            break;
        case ItemUseKind::FOOD:
        case ItemUseKind::GOLDEN_APPLE:
        case ItemUseKind::DRINK:
            M = mat4_mul(M, mat4_translate(0.18f, 0.16f, 0.0f));
            perform_drinking_transforms(M, std::max(0.0f, st.use_max_ticks - st.use_ticks), st.use_max_ticks);
            transform_fp_item(M, equip, use_sw, st.hand_scale);
            break;
        case ItemUseKind::BOW:
            if (st.anim_17) M = mat4_mul(M, mat4_translate(-0.01f, 0.05f, -0.06f));
            transform_fp_item(M, equip, use_sw, st.hand_scale);
            do_bow_transforms(M, st.use_ticks);
            break;
        default:
            do_item_used_transforms(M, sp);
            transform_fp_item(M, equip, sp, st.hand_scale);
            if (st.item_id == 346 && st.anim_17) {
                M = mat4_mul(M, mat4_translate(0.08f, -0.027f, -0.33f));
                M = mat4_mul(M, mat4_scale(0.93f, 1.0f, 1.0f));
            }
            break;
    }

    // Vanilla 1.8.9 display.firstperson transform
    if (!is_block) {
        M = mat4_mul(M, mat4_translate(0.0f, 0.25f, 0.125f));
        if (st.item_id == 346) {
            M = mat4_mul(M, mat4_rotate_axis_deg(45.0f, 0.0f, 1.0f, 0.0f));
        } else {
            M = mat4_mul(M, mat4_rotate_axis_deg(-135.0f, 0.0f, 1.0f, 0.0f));
        }
        M = mat4_mul(M, mat4_rotate_axis_deg(25.0f, 0.0f, 0.0f, 1.0f));
        M = mat4_mul(M, mat4_scale(0.95f, 0.95f, 0.95f));
    }

    float tr = 1.0f, tg = 1.0f, tb = 1.0f, ta = 1.0f;
    if (st.dye_rgba != 0) unpack_rgba_f(st.dye_rgba, tr, tg, tb, ta);
    else if (st.item_id == 2 || st.item_id == 18 || st.item_id == 31 || st.item_id == 161) {
        tr = 0.56f; tg = 0.86f; tb = 0.42f;
    } else if (held_uv && held_uv->tint_fallback) {
        unpack_rgba_f(item_meta_for(st.item_id, st.damage).rgba, tr, tg, tb, ta);
    }

    const Mat4 mvp = mat4_mul(proj, M);
    float nm[9]; normal_mat3_from_mat4(M, nm);
    gl::glUseProgram(hand_item_prog_);
    gl::glUniformMatrix4fv(hi_mvp_, 1, GL_FALSE, mvp.m);
    gl::glUniformMatrix4fv(hi_model_, 1, GL_FALSE, M.m);
    gl::glUniformMatrix3fv(hi_nmat_, 1, GL_FALSE, nm);
    gl::glUniform3f(hi_sun_dir_, 0.35f, 0.85f, 0.45f);
    gl::glUniform3f(hi_sun_, lp.sun_col.x * 0.65f + 0.35f, lp.sun_col.y * 0.65f + 0.35f, lp.sun_col.z * 0.65f + 0.35f);
    gl::glUniform3f(hi_amb_, (lp.sky_zen.x + lp.sky_hor.x) * 0.38f + 0.16f,
                    (lp.sky_zen.y + lp.sky_hor.y) * 0.38f + 0.16f,
                    (lp.sky_zen.z + lp.sky_hor.z) * 0.38f + 0.16f);
    gl::glUniform3f(hi_tint_, tr, tg, tb);
    gl::glUniform1f(hi_tint_top_only_, (st.item_id == 2) ? 1.0f : 0.0f);
    gl::glUniform1f(hi_enc_, st.enchanted ? 1.0f : 0.0f);
    gl::glUniform1f(hi_time_, st.anim_time_sec);
    if (hi_direct_exp_ >= 0) gl::glUniform1f(hi_direct_exp_, lp.direct_exp);
    if (hi_fog_params_ >= 0) gl::glUniform2f(hi_fog_params_, 0.0f, 0.0f);
    if (hi_eye_ >= 0) gl::glUniform3f(hi_eye_, 0.0f, 0.0f, 0.0f);
    if (hi_hurt_ >= 0) gl::glUniform1f(hi_hurt_, st.hurt);
    gl::glBindVertexArray(hand_item_vao_);

    if (is_block) {
        const uint16_t bst = static_cast<uint16_t>(((st.item_id & 0xFF) << 4) | (st.damage & 0xF));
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
        gl::glBindTextureUnit(1, block_albedo_arr);
        gl::glDrawArrays(GL_TRIANGLES, 0, 36);
    } else {
        constexpr float kVScale = 512.0f / 640.0f;
        gl::glUniform1i(hi_mode_, 0);
        if (hi_slices_ >= 0) gl::glUniform1i(hi_slices_, 7);
        gl::glUniform4f(hi_uv_, held_uv->u0, held_uv->v0 * kVScale, held_uv->u1, held_uv->v1 * kVScale);
        gl::glDisable(GL_CULL_FACE);
        gl::glBindTextureUnit(0, item_atlas_tex);
        gl::glDrawArrays(GL_TRIANGLES, 0, 42);
        gl::glEnable(GL_CULL_FACE);
    }
}

}  // namespace ss
