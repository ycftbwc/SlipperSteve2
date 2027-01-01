#include "render/entity_renderer.hpp"
#include "core/disk_cache.hpp"
#include "game/combat.hpp"
#include "game/inventory.hpp"
#include "render/gl_loader.hpp"
#include "render/hud_renderer.hpp"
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

// ModelPlayer's right arm alone: 4x12x4 pixels (3 wide on slim skins) plus the sleeve as a second instance
const char* kArmVS = R"GLSL(#version 460 core
uniform mat4 uMVP;
uniform mat3 uNormalMat;
uniform float uSlim;
layout(location = 0) out vec2 vUV;
layout(location = 1) flat out vec3 vNormal;
layout(location = 2) flat out int vSleeve;

const vec3 N[6] = vec3[6](vec3(0,0,1), vec3(0,0,-1), vec3(1,0,0), vec3(-1,0,0), vec3(0,1,0), vec3(0,-1,0));
const vec3 U[6] = vec3[6](vec3(1,0,0), vec3(-1,0,0), vec3(0,0,-1), vec3(0,0,1), vec3(1,0,0), vec3(1,0,0));
const vec3 V[6] = vec3[6](vec3(0,1,0), vec3(0,1,0), vec3(0,1,0), vec3(0,1,0), vec3(0,0,-1), vec3(0,0,1));
const vec2 Q[6] = vec2[6](vec2(0,0), vec2(1,0), vec2(1,1), vec2(0,0), vec2(1,1), vec2(0,1));

void main() {
    int f = gl_VertexID / 6;
    vec2 q = Q[gl_VertexID % 6];
    vSleeve = gl_InstanceID;
    float w = 4.0 - uSlim;
    vec3 p = N[f] * 0.5 + U[f] * (q.x - 0.5) + V[f] * (q.y - 0.5);
    vec3 size = vec3(w, 12.0, 4.0) + (vSleeve == 1 ? 0.5 : 0.0);
    // Model space is upside down: Y down, front at -Z
    vec3 local = vec3(-1.0 + 0.5 * uSlim, 4.0, 0.0) + p * size * vec3(1.0, -1.0, -1.0);

    vec2 o = vec2(40.0, vSleeve == 1 ? 32.0 : 16.0);
    vec2 at, span;
    if (f == 0)      { at = vec2(4.0, 4.0);           span = vec2(w, 12.0); }
    else if (f == 1) { at = vec2(8.0 + w, 4.0);       span = vec2(w, 12.0); }
    else if (f == 2) { at = vec2(4.0 + w, 4.0);       span = vec2(4.0, 12.0); }
    else if (f == 3) { at = vec2(0.0, 4.0);           span = vec2(4.0, 12.0); }
    else if (f == 4) { at = vec2(4.0, 0.0);           span = vec2(w, 4.0); }
    else             { at = vec2(4.0 + w, 0.0);       span = vec2(w, 4.0); }
    vec2 c = mix(vec2(0.004), vec2(0.996), vec2(q.x, 1.0 - q.y));
    vUV = (o + at + span * c) / 64.0;
    vNormal = normalize(uNormalMat * (N[f] * vec3(1.0, -1.0, -1.0)));
    gl_Position = uMVP * vec4(local / 16.0, 1.0);
}
)GLSL";

const char* kArmFS = R"GLSL(#version 460 core
layout(binding = 2) uniform sampler2DArray uSkins;
uniform float uLayer;
uniform vec3 uSunColor;
uniform vec3 uAmbient;
uniform float uDirectExp;
uniform float uHurt;
layout(location = 21) uniform float uSaturation;
layout(location = 20) uniform vec4 uHit;
layout(location = 0) in vec2 vUV;
layout(location = 1) flat in vec3 vNormal;
layout(location = 2) flat in int vSleeve;
layout(location = 0) out vec4 fragColor;
void main() {
    vec4 tex = textureLod(uSkins, vec3(vUV, uLayer), 0.0);
    if (vSleeve == 1 && tex.a < 0.5) discard;
    float ndl = max(0.0, (dot(vNormal, vec3(0.3422, 0.8311, 0.4400)) + 0.35) * 0.74);
    vec3 lit = tex.rgb * (uAmbient + uSunColor * ndl * 0.85);
    lit = mix(lit, uHit.rgb, uHurt * uHit.a * 0.8);
    if (uDirectExp > 0.0) {
        vec3 r = inversesqrt(max(lit * uDirectExp, vec3(0.0)) + 0.039);
        lit = clamp(0.974046 + r * (0.167320 + r * (-0.317983 + r * (0.084250 - r * 0.006989))), 0.0, 1.0);
        lit = clamp(mix(vec3(dot(lit, vec3(0.2126, 0.7152, 0.0722))), lit, uSaturation), 0.0, 1.0);
    }
    fragColor = vec4(lit, 1.0);
}
)GLSL";

const char* kEntityShadowVS = R"GLSL(
#version 460 core
layout(location = 0) in vec3 aPivot;
layout(location = 2) in vec3 aOffset;
layout(location = 4) in vec3 aSize;
layout(location = 5) in vec3 aRot;
layout(location = 6) in vec3 aVertPos;

uniform mat4 uLightVP;

vec3 rotatePart(vec3 p, vec3 q) {
    float w = sqrt(max(0.0, 1.0 - dot(q, q)));
    return p + 2.0 * cross(q, cross(q, p) + w * p);
}

void main() {
    vec3 local = aVertPos * aSize + aOffset;
    vec3 wp = aPivot + rotatePart(local, aRot);
    gl_Position = uLightVP * vec4(wp, 1.0);
}
)GLSL";

const char* kEntityShadowFS = R"GLSL(#version 460 core
void main() {}
)GLSL";

// Sides of a box in the order of SkinCubeVert::face_id. An axis owns two of them, vertices 0..11 cover one side per axis.
const char* kBoxFacesGLSL = R"GLSL(
const vec3 kFaceN[6] = vec3[6](vec3(0,0,1), vec3(0,0,-1), vec3(1,0,0), vec3(-1,0,0), vec3(0,1,0), vec3(0,-1,0));
const vec3 kFaceU[6] = vec3[6](vec3(1,0,0), vec3(-1,0,0), vec3(0,0,-1), vec3(0,0,1), vec3(1,0,0), vec3(1,0,0));
const vec3 kFaceV[6] = vec3[6](vec3(0,1,0), vec3(0,1,0), vec3(0,1,0), vec3(0,1,0), vec3(0,0,-1), vec3(0,0,1));
const vec2 kFaceCorner[4] = vec2[4](vec2(0,1), vec2(1,1), vec2(1,0), vec2(0,0));
)GLSL";

std::string build_entity_vs(bool direct_tonemap) {
    std::string s = "#version 460 core\n";
    if (direct_tonemap) s += "#define DIRECT_TONEMAP 1\n";
    s += R"GLSL(
layout(location = 0) in vec3 aPivot;
layout(location = 1) in uint aUvWhd;
layout(location = 2) in vec3 aOffset;
layout(location = 3) in uint aColorFlags;
layout(location = 4) in vec3 aSize;
layout(location = 5) in vec3 aRot;
layout(location = 10) in uint aExtra;
)GLSL";
    s += kBoxFacesGLSL;
    s += R"GLSL(
uniform mat4 uViewProj;
uniform mat4 uLightVP;
uniform vec3 uEyePos;
uniform vec3 uSunDir;
uniform vec3 uSunColor;
uniform vec3 uSkyZenith;
uniform vec3 uSkyHorizon;
uniform vec3 uGroundBounce;
layout(location = 30) uniform vec3 uMinLight = vec3(0.018, 0.022, 0.032);
uniform vec2 uFogParams;
uniform int uDynLightCount;
uniform vec4 uDynLightPosR[4];
uniform vec4 uDynLightCol[4];
#ifdef DIRECT_TONEMAP
uniform float uDirectExp;
#endif

layout(location = 0) out vec3 vUVLayer;
layout(location = 1) flat out vec3 vTintLin;
layout(location = 2) flat out float vHurt;
layout(location = 3) flat out uint vFlags;
layout(location = 4) out vec3 vShadowLight;
layout(location = 5) out vec3 vLightDelta;
layout(location = 6) out vec4 vFogRGBA;
layout(location = 7) out float vRim;
layout(location = 8) out float vShFade;
layout(location = 9) out vec3 vShadowPos;

vec3 rotatePart(vec3 p, vec3 q, float dir) {
    float w = sqrt(max(0.0, 1.0 - dot(q, q))) * dir;
    return p + 2.0 * cross(q, cross(q, p) + w * p);
}

vec3 evalEntityDyn(vec4 posR, vec4 col, vec3 wp) {
    vec3 toL = posR.xyz - wp;
    float att = max(0.0, 1.0 - dot(toL, toL) * posR.w);
    return col.rgb * (att * att * col.w);
}

void main() {
    uint flags = (aColorFlags >> 28u) & 0xFu;
    // Only three sides of a box can face the camera, so only those are drawn
    vec3 toCam = rotatePart(uEyePos - aPivot, aRot, -1.0) - aOffset;
    uint aFaceId = uint(gl_VertexID >> 2) * 2u;
    if (dot(toCam, kFaceN[aFaceId]) < 0.0) aFaceId += 1u;
    vec2 aCorner = kFaceCorner[gl_VertexID & 3];
    vec3 vert = kFaceN[aFaceId] * 0.5 + kFaceU[aFaceId] * (aCorner.x - 0.5) + kFaceV[aFaceId] * (0.5 - aCorner.y);
    vec3 wp = aPivot + rotatePart(vert * aSize + aOffset, aRot, 1.0);
    vec3 wn = rotatePart(kFaceN[aFaceId], aRot, 1.0);

    uint u = (aUvWhd & 0x3Fu) | ((aExtra >> 2u) & 64u);
    uint v = ((aUvWhd >> 6u) & 0x3Fu) | ((aExtra >> 3u) & 64u);
    uint w = (aUvWhd >> 12u) & 0x1Fu;
    uint h = (aUvWhd >> 17u) & 0x1Fu;
    uint d = (aUvWhd >> 22u) & 0x1Fu;
    uint layer = ((aUvWhd >> 27u) & 0x1Fu) + (aExtra & 0xFFu);

    float u0, v0, us, vs;
    if (aFaceId == 0u)      { u0 = float(u + d);         v0 = float(v + d); us = float(w); vs = float(h); }
    else if (aFaceId == 1u) { u0 = float(u + 2u*d + w);  v0 = float(v + d); us = float(w); vs = float(h); }
    else if (aFaceId == 2u) { u0 = float(u + d + w);     v0 = float(v + d); us = float(d); vs = float(h); }
    else if (aFaceId == 3u) { u0 = float(u);             v0 = float(v + d); us = float(d); vs = float(h); }
    else if (aFaceId == 4u) { u0 = float(u + d);         v0 = float(v);     us = float(w); vs = float(d); }
    else                    { u0 = float(u + d + w);     v0 = float(v);     us = float(w); vs = float(d); }
    if ((aExtra & 2048u) != 0u) {
        // Raised pixels: every side shows the texels along its own edge
        u0 = float(u); v0 = float(v); us = float(w); vs = float(h);
        if (aFaceId == 2u) { u0 += us - 1.0; us = 1.0; }
        else if (aFaceId == 3u) us = 1.0;
        else if (aFaceId == 4u) vs = 1.0;
        else if (aFaceId == 5u) { v0 += vs - 1.0; vs = 1.0; }
    }
    // Halves of a bent limb: the joint shows the row of skin next to it, and the hand keeps its own palm
    if ((aExtra & 4096u) != 0u) {
        if (aFaceId == 4u) { v0 = float(v + d); vs = 1.0; }
        else if (aFaceId == 5u) v0 -= 5.0;
    } else if ((aExtra & 8192u) != 0u && aFaceId == 5u) {
        u0 = float(u + d); v0 = float(v + d + h) - 1.0; vs = 1.0;
    }

    vec2 c = aCorner;
    if ((flags & 2u) != 0u) c.x = 1.0 - c.x;
    c = mix(vec2(0.002), vec2(0.998), c);
    vec2 uv = (vec2(u0, v0) + vec2(us, vs) * c) * ((aExtra & 1024u) != 0u ? 1.0 / 128.0 : 1.0 / 64.0);

    vec3 tint = vec3(
        float(aColorFlags & 0xFFu),
        float((aColorFlags >> 8u) & 0xFFu),
        float((aColorFlags >> 16u) & 0xFFu)) / 255.0;
    float hurt = float((aColorFlags >> 24u) & 0xFu) / 15.0;

    float hemi = wn.y * 0.5 + 0.5;
    vec3 skyAmb = mix(uGroundBounce * 1.05, uSkyZenith * 0.46 + uSkyHorizon * 0.48, 0.25 + 0.75 * hemi);
    float wrapNdl = max(0.0, (dot(wn, uSunDir) + 0.16) * 0.862);
    vec3 dynGlow = vec3(0.0);
    if (uDynLightCount > 0) {
        dynGlow += evalEntityDyn(uDynLightPosR[0], uDynLightCol[0], wp);
        if (uDynLightCount > 1) {
            dynGlow += evalEntityDyn(uDynLightPosR[1], uDynLightCol[1], wp);
            if (uDynLightCount > 2) {
                dynGlow += evalEntityDyn(uDynLightPosR[2], uDynLightCol[2], wp);
                if (uDynLightCount > 3) {
                    dynGlow += evalEntityDyn(uDynLightPosR[3], uDynLightCol[3], wp);
                }
            }
        }
    }

    vec3 toEye = uEyePos - wp;
    float dist2 = dot(toEye, toEye);
    float invDist = inversesqrt(max(dist2, 1e-6));
    float dist = dist2 * invDist;
    vec3 V = toEye * invDist;
    float rf = 1.0 - max(dot(wn, V), 0.0);

    float ff = 0.0;
    vec3 fogCol = uSkyHorizon;
    if (uFogParams.x > 0.0) {
        ff = clamp(dist * uFogParams.x + uFogParams.y, 0.0, 1.0);
        ff = ff * ff * (3.0 - 2.0 * ff);
        float m1 = max(dot(-V, uSunDir), 0.0);
        float m2 = m1 * m1;
        fogCol = mix(uSkyHorizon, uSunColor * 0.95, m2 * m2 * m2 * 0.28);
    }

    vec3 shLight = skyAmb * 0.82 + uMinLight + dynGlow;
    vec3 lDelta = uSunColor * (wrapNdl * 1.05);
    float shFade = (dist2 < 961.0) ? clamp((dist - 25.0) * 0.166667, 0.0, 1.0) : 1.0;
#ifdef DIRECT_TONEMAP
    shLight *= uDirectExp;
    lDelta *= uDirectExp;
    fogCol *= uDirectExp;
#endif

    vUVLayer = vec3(uv, float(layer));
    vTintLin = tint * tint;
    vHurt = hurt;
    vFlags = flags;
    vShadowLight = shLight;
    vLightDelta = lDelta;
    vFogRGBA = vec4(fogCol, ff);
    vRim = rf * rf * rf * hurt;
    vShFade = shFade;
    if (shFade < 0.999) {
        vec4 sc = uLightVP * vec4(wp + wn * 0.06, 1.0);
        vShadowPos = vec3(sc.xy * 0.5 + 0.5, sc.z);
    } else {
        vShadowPos = vec3(0.0);
    }
    gl_Position = uViewProj * vec4(wp, 1.0);
    if ((aExtra & 16384u) != 0u) gl_Position = vec4(2.0, 2.0, 2.0, 1.0);  // only there for its shadow
}
)GLSL";
    return s;
}

std::string build_entity_fs(bool cutout, bool direct_tonemap) {
    std::string s = "#version 460 core\n";
    if (direct_tonemap) s += "#define DIRECT_TONEMAP 1\n";
    if (!cutout) s += "layout(early_fragment_tests) in;\n";
    s += R"GLSL(
layout(binding = 0) uniform sampler2DArray uSkinArray;
layout(location = 20) uniform vec4 uHit;
layout(binding = 4) uniform sampler2DShadow uShadowMap;

uniform float uShadowEnabled;

layout(location = 0) in vec3 vUVLayer;
layout(location = 1) flat in vec3 vTintLin;
layout(location = 2) flat in float vHurt;
layout(location = 3) flat in uint vFlags;
layout(location = 4) in vec3 vShadowLight;
layout(location = 5) in vec3 vLightDelta;
layout(location = 6) in vec4 vFogRGBA;
layout(location = 7) in float vRim;
layout(location = 8) in float vShFade;
layout(location = 9) in vec3 vShadowPos;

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

    vec3 lit;
    if ((vFlags & 8u) != 0u) {
        lit = col * 2.2;
    } else {
        float shadowVis = 1.0;
        if (uShadowEnabled > 0.5 && vShFade < 0.999) {
            float sh = texture(uShadowMap, vShadowPos);
            shadowVis = mix(sh, 1.0, vShFade * 0.85 + 0.15);
        }
        lit = col * (vShadowLight + vLightDelta * shadowVis);
        lit = mix(lit, uHit.rgb, vHurt * uHit.a) + uHit.rgb * (vRim * uHit.a * 1.8);
        lit = mix(lit, vFogRGBA.rgb, vFogRGBA.a);
    }

#ifdef DIRECT_TONEMAP
    vec3 r = inversesqrt(max(lit, vec3(0.0)) + 0.039);
    lit = clamp(0.974046 + r * (0.167320 + r * (-0.317983 + r * (0.084250 - r * 0.006989))), 0.0, 1.0);
#endif

    fragColor = vec4(lit, 1.0);
}
)GLSL";
    return s;
}

std::string build_entity_pvp_vs(bool direct_tonemap) {
    std::string s = "#version 460 core\n";
    if (direct_tonemap) s += "#define DIRECT_TONEMAP 1\n";
    s += R"GLSL(
layout(location = 0) in vec3 aPivot;
layout(location = 1) in uint aUvWhd;
layout(location = 2) in vec3 aOffset;
layout(location = 3) in uint aColorFlags;
layout(location = 4) in vec3 aSize;
layout(location = 5) in vec3 aRot;
layout(location = 10) in uint aExtra;
)GLSL";
    s += kBoxFacesGLSL;
    s += R"GLSL(
uniform mat4 uViewProj;
uniform vec3 uEyePos;
uniform vec3 uSunDir;
uniform vec3 uSunColor;
uniform vec3 uSkyZenith;
uniform vec3 uSkyHorizon;
uniform vec3 uGroundBounce;
layout(location = 30) uniform vec3 uMinLight = vec3(0.018, 0.022, 0.032);
uniform vec2 uFogParams;
uniform int uDynLightCount;
uniform vec4 uDynLightPosR[4];
uniform vec4 uDynLightCol[4];
#ifdef DIRECT_TONEMAP
uniform float uDirectExp;
#endif

layout(location = 0) out vec3 vUVLayer;
layout(location = 1) flat out vec3 vTintLin;
layout(location = 2) flat out float vHurt;
layout(location = 3) flat out uint vFlags;
layout(location = 4) out vec3 vLitMul;
layout(location = 5) out vec4 vFogRGBA;
layout(location = 6) out float vRim;

vec3 rotatePart(vec3 p, vec3 q, float dir) {
    float w = sqrt(max(0.0, 1.0 - dot(q, q))) * dir;
    return p + 2.0 * cross(q, cross(q, p) + w * p);
}

vec3 evalEntityDyn(vec4 posR, vec4 col, vec3 wp) {
    vec3 toL = posR.xyz - wp;
    float att = max(0.0, 1.0 - dot(toL, toL) * posR.w);
    return col.rgb * (att * att * col.w);
}

void main() {
    uint flags = (aColorFlags >> 28u) & 0xFu;
    // Only three sides of a box can face the camera, so only those are drawn
    vec3 toCam = rotatePart(uEyePos - aPivot, aRot, -1.0) - aOffset;
    uint aFaceId = uint(gl_VertexID >> 2) * 2u;
    if (dot(toCam, kFaceN[aFaceId]) < 0.0) aFaceId += 1u;
    vec2 aCorner = kFaceCorner[gl_VertexID & 3];
    vec3 vert = kFaceN[aFaceId] * 0.5 + kFaceU[aFaceId] * (aCorner.x - 0.5) + kFaceV[aFaceId] * (0.5 - aCorner.y);
    vec3 wp = aPivot + rotatePart(vert * aSize + aOffset, aRot, 1.0);
    vec3 wn = rotatePart(kFaceN[aFaceId], aRot, 1.0);

    uint u = (aUvWhd & 0x3Fu) | ((aExtra >> 2u) & 64u);
    uint v = ((aUvWhd >> 6u) & 0x3Fu) | ((aExtra >> 3u) & 64u);
    uint w = (aUvWhd >> 12u) & 0x1Fu;
    uint h = (aUvWhd >> 17u) & 0x1Fu;
    uint d = (aUvWhd >> 22u) & 0x1Fu;
    uint layer = ((aUvWhd >> 27u) & 0x1Fu) + (aExtra & 0xFFu);

    float u0, v0, us, vs;
    if (aFaceId == 0u)      { u0 = float(u + d);         v0 = float(v + d); us = float(w); vs = float(h); }
    else if (aFaceId == 1u) { u0 = float(u + 2u*d + w);  v0 = float(v + d); us = float(w); vs = float(h); }
    else if (aFaceId == 2u) { u0 = float(u + d + w);     v0 = float(v + d); us = float(d); vs = float(h); }
    else if (aFaceId == 3u) { u0 = float(u);             v0 = float(v + d); us = float(d); vs = float(h); }
    else if (aFaceId == 4u) { u0 = float(u + d);         v0 = float(v);     us = float(w); vs = float(d); }
    else                    { u0 = float(u + d + w);     v0 = float(v);     us = float(w); vs = float(d); }
    if ((aExtra & 2048u) != 0u) {
        // Raised pixels: every side shows the texels along its own edge
        u0 = float(u); v0 = float(v); us = float(w); vs = float(h);
        if (aFaceId == 2u) { u0 += us - 1.0; us = 1.0; }
        else if (aFaceId == 3u) us = 1.0;
        else if (aFaceId == 4u) vs = 1.0;
        else if (aFaceId == 5u) { v0 += vs - 1.0; vs = 1.0; }
    }
    // Halves of a bent limb: the joint shows the row of skin next to it, and the hand keeps its own palm
    if ((aExtra & 4096u) != 0u) {
        if (aFaceId == 4u) { v0 = float(v + d); vs = 1.0; }
        else if (aFaceId == 5u) v0 -= 5.0;
    } else if ((aExtra & 8192u) != 0u && aFaceId == 5u) {
        u0 = float(u + d); v0 = float(v + d + h) - 1.0; vs = 1.0;
    }

    vec2 c = aCorner;
    if ((flags & 2u) != 0u) c.x = 1.0 - c.x;
    c = mix(vec2(0.002), vec2(0.998), c);
    vec2 uv = (vec2(u0, v0) + vec2(us, vs) * c) * ((aExtra & 1024u) != 0u ? 1.0 / 128.0 : 1.0 / 64.0);

    vec3 tint = vec3(
        float(aColorFlags & 0xFFu),
        float((aColorFlags >> 8u) & 0xFFu),
        float((aColorFlags >> 16u) & 0xFFu)) / 255.0;
    float hurt = float((aColorFlags >> 24u) & 0xFu) / 15.0;

    float hemi = wn.y * 0.5 + 0.5;
    vec3 skyAmb = mix(uGroundBounce * 1.05, uSkyZenith * 0.46 + uSkyHorizon * 0.48, 0.25 + 0.75 * hemi);
    float wrapNdl = max(0.0, (dot(wn, uSunDir) + 0.16) * 0.862);
    vec3 dynGlow = vec3(0.0);
    if (uDynLightCount > 0) {
        dynGlow += evalEntityDyn(uDynLightPosR[0], uDynLightCol[0], wp);
        if (uDynLightCount > 1) {
            dynGlow += evalEntityDyn(uDynLightPosR[1], uDynLightCol[1], wp);
            if (uDynLightCount > 2) {
                dynGlow += evalEntityDyn(uDynLightPosR[2], uDynLightCol[2], wp);
                if (uDynLightCount > 3) {
                    dynGlow += evalEntityDyn(uDynLightPosR[3], uDynLightCol[3], wp);
                }
            }
        }
    }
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

    vec3 litMul = skyAmb * 0.82 + uMinLight + dynGlow + uSunColor * wrapNdl * 1.05;
    vec3 fogCol = uSkyHorizon;
#ifdef DIRECT_TONEMAP
    litMul *= uDirectExp;
    fogCol *= uDirectExp;
#endif

    vUVLayer = vec3(uv, float(layer));
    vTintLin = tint * tint;
    vHurt = hurt;
    vFlags = flags;
    vLitMul = litMul;
    vFogRGBA = vec4(fogCol, ff);
    vRim = rf * rf * rf * hurt;
    gl_Position = uViewProj * vec4(wp, 1.0);
    if ((aExtra & 16384u) != 0u) gl_Position = vec4(2.0, 2.0, 2.0, 1.0);  // only there for its shadow
}
)GLSL";
    return s;
}

std::string build_entity_pvp_fs(bool cutout, bool direct_tonemap) {
    std::string s = "#version 460 core\n";
    if (direct_tonemap) s += "#define DIRECT_TONEMAP 1\n";
    if (!cutout) s += "layout(early_fragment_tests) in;\n";
    s += R"GLSL(
layout(binding = 0) uniform sampler2DArray uSkinArray;
layout(location = 20) uniform vec4 uHit;

layout(location = 0) in vec3 vUVLayer;
layout(location = 1) flat in vec3 vTintLin;
layout(location = 2) flat in float vHurt;
layout(location = 3) flat in uint vFlags;
layout(location = 4) in vec3 vLitMul;
layout(location = 5) in vec4 vFogRGBA;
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
    lit = mix(lit, uHit.rgb, vHurt * uHit.a) + uHit.rgb * (vRim * uHit.a * 1.8);
    lit = mix(lit, vFogRGBA.rgb, vFogRGBA.a);
#ifdef DIRECT_TONEMAP
    vec3 r = inversesqrt(max(lit, vec3(0.0)) + 0.039);
    lit = clamp(0.974046 + r * (0.167320 + r * (-0.317983 + r * (0.084250 - r * 0.006989))), 0.0, 1.0);
#endif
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

/// All six sides for the shadow map. The first 18 are also the three camera-facing sides of the color passes.
constexpr uint8_t kCubeIndices[36] = {
     0, 1, 2,   0, 2, 3,
     4, 5, 6,   4, 6, 7,
     8, 9,10,   8,10,11,
    12,13,14,  12,14,15,
    16,17,18,  16,18,19,
    20,21,22,  20,22,23
};
constexpr GLsizei kFacingIndices = 18;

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

}  // namespace

EntityRenderer::~EntityRenderer() {
    destroy();
}

uint32_t EntityRenderer::texture_layer(const std::string& hash, bool cape) {
    if (hash.empty()) return 0u;
    SkinSlot* oldest = nullptr;
    for (SkinSlot& s : skin_slots_) {
        if (s.state != SkinSlot::FREE && s.hash == hash) {
            s.last_used = skin_frame_;
            return s.state == SkinSlot::READY ? LAYER_DYNAMIC + static_cast<uint32_t>(&s - skin_slots_) : 0u;
        }
        if (!oldest || s.last_used < oldest->last_used) oldest = &s;
    }
    // Never steal a slot that was on screen moments ago, the two owners would keep evicting each other
    if (oldest->state != SkinSlot::FREE && oldest->last_used + 300u > skin_frame_) return 0u;
    *oldest = {hash, SkinSlot::PENDING, skin_frame_};
    skin_store_.request(hash, cape);
    return 0u;
}

void EntityRenderer::upload_finished_skins() {
    SkinStore::Image im;
    if (!skin_store_.poll(im)) return;
    for (SkinSlot& s : skin_slots_) {
        if (s.state != SkinSlot::PENDING || s.hash != im.hash) continue;
        s.state = im.rgba.empty() ? SkinSlot::FAILED : SkinSlot::READY;
        if (im.rgba.empty()) return;
        SkinDepth& depth = skin_depth_[LAYER_DYNAMIC + static_cast<uint32_t>(&s - skin_slots_)];
        depth = {};
        for (uint32_t y = 0; y < 64u; ++y) {
            for (uint32_t x = 0; x < 64u; ++x) {
                if (im.rgba[(static_cast<size_t>(y) * 64u + x) * 4u + 3u] >= 128u) depth.alpha.row[y] |= 1ull << x;
            }
        }
        std::vector<uint8_t> px(static_cast<size_t>(kEntityTexSize) * kEntityTexSize * 4u);
        for (uint32_t y = 0; y < kEntityTexSize; ++y) {
            for (uint32_t x = 0; x < kEntityTexSize; ++x) {
                std::memcpy(&px[(static_cast<size_t>(y) * kEntityTexSize + x) * 4u], &im.rgba[(static_cast<size_t>(y / 2u) * 64u + x / 2u) * 4u], 4u);
            }
        }
        gl::glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        gl::glTextureSubImage3D(skin_tex_, 0, 0, 0, static_cast<GLint>(LAYER_DYNAMIC + static_cast<uint32_t>(&s - skin_slots_)),
                                kEntityTexSize, kEntityTexSize, 1, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        return;
    }
}

const std::vector<SkinRelief>* EntityRenderer::relief_for(uint32_t layer, bool slim) {
    SkinDepth& d = skin_depth_[layer];
    if (!d.built || d.slim != slim) {
        d.relief = build_skin_relief(d.alpha, slim);
        d.built = true;
        d.slim = slim;
    }
    return &d.relief;
}

void EntityRenderer::set_looks(const EntityLooks& l) {
    looks_ = l;
    const float hit[4] = {l.hit_color.x * 1.15f, l.hit_color.y * 1.15f, l.hit_color.z * 1.15f, l.hit_strength};
    if (std::memcmp(hit, sent_hit_, sizeof(hit)) != 0) {
        std::memcpy(sent_hit_, hit, sizeof(hit));
        for (uint32_t prog : {program_, program_cutout_, program_direct_, program_cutout_direct_, pvp_program_, pvp_program_cutout_, pvp_program_direct_, pvp_program_cutout_direct_, arm_prog_}) {
            gl::glUseProgram(prog);
            gl::glUniform4fv(20, 1, hit);
        }
    }
    items_.set_look(l.hit_color, l.hit_strength, l.glint);
    if (l.brightness != sent_brightness_) {
        sent_brightness_ = l.brightness;
        const float add = l.brightness * l.brightness * 1.1f;
        for (uint32_t prog : {program_, program_cutout_, program_direct_, program_cutout_direct_, pvp_program_, pvp_program_cutout_, pvp_program_direct_, pvp_program_cutout_direct_}) {
            gl::glUseProgram(prog);
            gl::glUniform3f(30, 0.018f + add, 0.022f + add, 0.032f + add);
        }
    }
}

bool EntityRenderer::init(const std::string& pack_dir, const std::string& jar_path) {
    const std::string ent_vs_hdr = build_entity_vs(false);
    const std::string ent_vs_dir = build_entity_vs(true);
    const std::string ent_op_fs = build_entity_fs(false, false);
    const std::string ent_cu_fs = build_entity_fs(true, false);
    const std::string ent_op_fs_dir = build_entity_fs(false, true);
    const std::string ent_cu_fs_dir = build_entity_fs(true, true);
    const std::string pvp_vs_hdr = build_entity_pvp_vs(false);
    const std::string pvp_vs_dir = build_entity_pvp_vs(true);
    const std::string pvp_op_fs = build_entity_pvp_fs(false, false);
    const std::string pvp_cu_fs = build_entity_pvp_fs(true, false);
    const std::string pvp_op_fs_dir = build_entity_pvp_fs(false, true);
    const std::string pvp_cu_fs_dir = build_entity_pvp_fs(true, true);
    program_ = gl::build_or_load_cached_program("entity_bal_op_v6", ent_vs_hdr.c_str(), ent_op_fs.c_str());
    program_cutout_ = gl::build_or_load_cached_program("entity_bal_cu_v6", ent_vs_hdr.c_str(), ent_cu_fs.c_str());
    program_direct_ = gl::build_or_load_cached_program("entity_bal_op_dir_v4", ent_vs_dir.c_str(), ent_op_fs_dir.c_str());
    program_cutout_direct_ = gl::build_or_load_cached_program("entity_bal_cu_dir_v4", ent_vs_dir.c_str(), ent_cu_fs_dir.c_str());
    if (!program_ || !program_cutout_ || !program_direct_ || !program_cutout_direct_) return false;
    pvp_program_ = gl::build_or_load_cached_program("entity_pvp_op_v6", pvp_vs_hdr.c_str(), pvp_op_fs.c_str());
    pvp_program_cutout_ = gl::build_or_load_cached_program("entity_pvp_cu_v6", pvp_vs_hdr.c_str(), pvp_cu_fs.c_str());
    pvp_program_direct_ = gl::build_or_load_cached_program("entity_pvp_op_dir_v4", pvp_vs_dir.c_str(), pvp_op_fs_dir.c_str());
    pvp_program_cutout_direct_ = gl::build_or_load_cached_program("entity_pvp_cu_dir_v4", pvp_vs_dir.c_str(), pvp_cu_fs_dir.c_str());
    if (!pvp_program_ || !pvp_program_cutout_ || !pvp_program_direct_ || !pvp_program_cutout_direct_) return false;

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
        u.dyn_count = gl::glGetUniformLocation(prog, "uDynLightCount");
        u.dyn_pos_r = gl::glGetUniformLocation(prog, "uDynLightPosR");
        u.dyn_col = gl::glGetUniformLocation(prog, "uDynLightCol");
        u.direct_exp = gl::glGetUniformLocation(prog, "uDirectExp");
    };
    load_ent_locs(program_, ent_op_u_);
    load_ent_locs(program_cutout_, ent_cu_u_);
    load_ent_locs(program_direct_, ent_op_dir_u_);
    load_ent_locs(program_cutout_direct_, ent_cu_dir_u_);
    load_pvp_locs(pvp_program_, pvp_op_u_);
    load_pvp_locs(pvp_program_cutout_, pvp_cu_u_);
    load_pvp_locs(pvp_program_direct_, pvp_op_dir_u_);
    load_pvp_locs(pvp_program_cutout_direct_, pvp_cu_dir_u_);
    shadow_program_ = gl::build_or_load_cached_program("entity_shadow_v1", kEntityShadowVS, kEntityShadowFS);
    if (!shadow_program_) return false;
    arm_prog_ = gl::build_or_load_cached_program("entity_arm_v2", kArmVS, kArmFS);
    if (!arm_prog_) return false;
    arm_u_mvp_ = gl::glGetUniformLocation(arm_prog_, "uMVP");
    arm_u_nmat_ = gl::glGetUniformLocation(arm_prog_, "uNormalMat");
    arm_u_layer_ = gl::glGetUniformLocation(arm_prog_, "uLayer");
    arm_u_slim_ = gl::glGetUniformLocation(arm_prog_, "uSlim");
    arm_u_sun_ = gl::glGetUniformLocation(arm_prog_, "uSunColor");
    arm_u_amb_ = gl::glGetUniformLocation(arm_prog_, "uAmbient");
    arm_u_exp_ = gl::glGetUniformLocation(arm_prog_, "uDirectExp");
    arm_u_hurt_ = gl::glGetUniformLocation(arm_prog_, "uHurt");
    gl::glCreateVertexArrays(1, &arm_vao_);
    if (!items_.init()) return false;
    u_sh_light_vp_loc_ = gl::glGetUniformLocation(shadow_program_, "uLightVP");

    const std::vector<uint8_t> tex = load_entity_textures(pack_dir, jar_path);
    for (const uint32_t layer : {LAYER_STEVE, LAYER_ALEX}) {
        for (uint32_t y = 0; y < 64u; ++y) {
            for (uint32_t x = 0; x < 64u; ++x) {
                const size_t at = (static_cast<size_t>(layer) * kEntityTexSize * kEntityTexSize + static_cast<size_t>(y) * 2u * kEntityTexSize + x * 2u) * 4u + 3u;
                if (tex[at] >= 128u) skin_depth_[layer].alpha.row[y] |= 1ull << x;
            }
        }
    }
    gl::glCreateTextures(GL_TEXTURE_2D_ARRAY, 1, &skin_tex_);
    gl::glTextureStorage3D(skin_tex_, 1, GL_SRGB8_ALPHA8, kEntityTexSize, kEntityTexSize, kEntityLayers);
    gl::glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    gl::glTextureSubImage3D(skin_tex_, 0, 0, 0, 0, kEntityTexSize, kEntityTexSize, LAYER_DYNAMIC, GL_RGBA, GL_UNSIGNED_BYTE, tex.data());
    gl::glTextureParameteri(skin_tex_, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    gl::glTextureParameteri(skin_tex_, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    gl::glTextureParameteri(skin_tex_, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl::glTextureParameteri(skin_tex_, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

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
    gl::glEnableVertexArrayAttrib(vao_, 10);
    gl::glVertexArrayAttribIFormat(vao_, 10, 1, GL_UNSIGNED_INT, 56);
    gl::glVertexArrayAttribBinding(vao_, 10, 0);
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
    visible_nametags_.reserve(48u);
    return true;
}

void EntityRenderer::destroy() {
    staging_.clear();
    shadow_staging_.clear();
    cutout_staging_.clear();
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
    if (arm_vao_) { gl::glDeleteVertexArrays(1, &arm_vao_); arm_vao_ = 0; }
    items_.destroy();
    if (skin_tex_) { gl::glDeleteTextures(1, &skin_tex_); skin_tex_ = 0; }
    if (arm_prog_) { gl::glDeleteProgram(arm_prog_); arm_prog_ = 0; }
    if (shadow_program_) { gl::glDeleteProgram(shadow_program_); shadow_program_ = 0; }
    if (pvp_program_cutout_direct_) { gl::glDeleteProgram(pvp_program_cutout_direct_); pvp_program_cutout_direct_ = 0; }
    if (pvp_program_direct_) { gl::glDeleteProgram(pvp_program_direct_); pvp_program_direct_ = 0; }
    if (pvp_program_cutout_) { gl::glDeleteProgram(pvp_program_cutout_); pvp_program_cutout_ = 0; }
    if (pvp_program_) { gl::glDeleteProgram(pvp_program_); pvp_program_ = 0; }
    if (program_cutout_direct_) { gl::glDeleteProgram(program_cutout_direct_); program_cutout_direct_ = 0; }
    if (program_direct_) { gl::glDeleteProgram(program_direct_); program_direct_ = 0; }
    if (program_cutout_) { gl::glDeleteProgram(program_cutout_); program_cutout_ = 0; }
    if (program_) { gl::glDeleteProgram(program_); program_ = 0; }
}

void EntityRenderer::prepare_entities(
    const Frustum* frustum, const Vec3& eye,
    EntityManager& entities, double alpha,
    int32_t self_eid, uint32_t frame_slot,
    const ChunkWorld* world, const BlockPalette* pal,
    bool entity_culling, int render_distance,
    float anim_time_sec, bool capes_enabled,
    bool fresh_moves, const Entity* self_override, OwnBody own_body) {
    last_box_count_ = 0;
    last_opaque_box_count_ = 0;
    last_shadow_box_count_ = 0;
    staging_.clear();
    shadow_staging_.clear();
    cutout_staging_.clear();
    detail_staging_.clear();
    dropped_.clear();
    visible_nametags_.clear();
    tag_candidates_.clear();
    if (!ring_ptr_ || !skin_tex_) return;
    ++skin_frame_;
    upload_finished_skins();

    const float player_max_d = std::max(64.0f, static_cast<float>(render_distance) * 16.0f + 8.0f);
    const float player_max_d2 = player_max_d * player_max_d;
    constexpr float kMobMaxD2 = 48.0f * 48.0f;
    constexpr float kSmallMaxD2 = 32.0f * 32.0f;
    constexpr float kTagPlayerD2 = 32.0f * 32.0f;
    constexpr float kTagOtherD2 = 24.0f * 24.0f;
    constexpr float kShadowMaxD2 = 24.0f * 24.0f;
    const bool crowded = entities.entities.size() > 64u;
    const float lod1_d2 = crowded ? 14.0f * 14.0f : 24.0f * 24.0f;
    const float lod2_d2 = crowded ? 36.0f * 36.0f : 52.0f * 52.0f;
    const size_t max_tags = crowded ? 32u : 48u;
    int shadow_ents = 0;
    const float partial = static_cast<float>(alpha);

    auto model_input = [&](const Entity& e, const Vec3& p) {
        EntityModelInput in;
        in.e = &e;
        in.pos = p;
        in.body_yaw = e.interpolated_body_yaw(alpha) * kDegToRad;
        in.head_yaw = e.interpolated_head_yaw(alpha) * kDegToRad;
        in.limb_speed = std::clamp(Entity::lerp_field(e.prev_limb_swing_amount, e.limb_swing_amount, alpha), 0.0f, 1.0f);
        in.limb_swing = Entity::lerp_field(e.prev_limb_swing, e.limb_swing, alpha);
        in.swing = e.interpolated_swing_progress(alpha);
        in.sneak = Entity::lerp_field(e.prev_anim_sneak, e.anim_sneak, alpha);
        in.sprint = Entity::lerp_field(e.prev_anim_sprint, e.anim_sprint, alpha);
        in.age = static_cast<float>(e.age_ticks) + partial;
        in.hurt = e.dead ? 0.6f : std::clamp((static_cast<float>(e.hurt_ticks) - partial) / 10.0f, 0.0f, 1.0f);
        // RendererLivingEntity.rotateCorpse
        if (e.dead) in.death = std::min(1.0f, std::sqrt(std::max(0.0f, (static_cast<float>(e.death_ticks) + partial - 1.0f) / 20.0f * 1.6f)));
        in.eye = eye;
        in.mobends = looks_.mobends;
        in.fresh_moves = fresh_moves && (!e.dead || looks_.mobends);
        if (e.dead) in.dying = std::min(1.0f, (static_cast<float>(e.death_ticks) + partial) / 17.0f);
        in.joints = looks_.joints;
        in.motion = BodyMotion::mix(e.prev_motion, e.motion, partial);
        if (e.equipment_id[4] == 397 && e.equipment_damage[4] == 3 && !e.skull_skin.empty()) {
            if (const uint32_t l = texture_layer(e.skull_skin, false)) in.skull_layer = l;
        }
        if (world) {
            const int bx = static_cast<int>(std::floor(p.x)), bz = static_cast<int>(std::floor(p.z));
            const int by = static_cast<int>(std::floor(p.y + std::max(0.1f, e.height * 0.85f)));
            // Sky light is relative to the time of day, which the sun and sky colors already carry
            const float level = static_cast<float>(std::max(world->get_sky_light(bx, by, bz), world->get_block_light(bx, by, bz))) / 15.0f;
            in.light = std::max(0.06f + 0.94f * level * level, looks_.brightness);
            if (e.kind == Entity::Kind::PLAYER && !e.on_ground) {
                const uint16_t id = world->get_block_state(bx, static_cast<int>(std::floor(p.y)), bz) >> 4;
                in.climbing = id == 65 || id == 106;
            }
        }
        if (e.on_fire) in.light = 1.0f;
        if (e.kind == Entity::Kind::PLAYER) {
            in.skin_layer = texture_layer(e.textures.skin, false);
            if (in.skin_layer != 0u) {
                in.slim = e.textures.slim;
            } else {
                // DefaultPlayerSkin: UUID.hashCode() picks Steve or Alex
                uint32_t h = 0;
                for (int i = 0; i < 16; i += 4) h ^= static_cast<uint32_t>(e.uuid[i + 3]);
                in.slim = (h & 1u) != 0u;
                in.skin_layer = in.slim ? LAYER_ALEX : LAYER_STEVE;
            }
            if (capes_enabled) in.cape_layer = texture_layer(e.textures.cape, true);
        }
        return in;
    };

    if (self_override) {
        EntityModelInput in = model_input(*self_override, self_override->interpolated_pos(alpha));
        in.own_body = own_body != OwnBody::None;
        in.own_right_arm = own_body == OwnBody::BothArms;
        if (looks_.skin_layers_3d) {
            in.relief = relief_for(in.skin_layer, in.slim);
            in.detail = &detail_staging_;
        }
        push_entity_model(in, shadow_staging_, &items_, pal);
        ++shadow_ents;
    }

    // A skin can be a hundred little boxes, so only the nearest few players get them
    float relief_d2 = crowded ? 30.0f : 144.0f;
    if (looks_.skin_layers_3d) {
        const size_t kRaised = crowded ? 5 : 8;
        near_.clear();
        for (const auto& [eid, e] : entities.entities) {
            if (e.kind != Entity::Kind::PLAYER || eid == self_eid) continue;
            const float dx = static_cast<float>(e.pos_x) - eye.x, dy = static_cast<float>(e.pos_y) - eye.y, dz = static_cast<float>(e.pos_z) - eye.z;
            if (const float d2 = dx * dx + dy * dy + dz * dz; d2 < relief_d2) near_.push_back(d2);
        }
        if (near_.size() > kRaised) {
            std::nth_element(near_.begin(), near_.begin() + static_cast<ptrdiff_t>(kRaised), near_.end());
            relief_d2 = near_[kRaised];
        }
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
            !e.dead &&
            ((is_player && !e.invisible && d2 <= kTagPlayerD2) ||
             (is_stand && !e.name.empty() && d2 <= kTagOtherD2) ||
             (is_mob && !e.invisible && !e.name.empty() && d2 <= kTagOtherD2));
        const bool has_any_eq = std::any_of(std::begin(e.equipment_id), std::end(e.equipment_id), [](int16_t id) { return id > 0; });
        const bool draws = !e.invisible || has_any_eq;
        if (!draws && !may_tag) continue;
        if (e.xp_value > 0) continue;  // a particle sprite

        if (e.kind == Entity::Kind::ITEM) {
            if (d2 <= kSmallMaxD2 && (!frustum || frustum->aabb_visible(p.x - 0.4f, p.y - 0.1f, p.z - 0.4f, p.x + 0.4f, p.y + 0.85f, p.z + 0.4f))) {
                dropped_.push_back({d2, &e});
            }
            continue;
        }

        const float max_d2 = is_player ? player_max_d2 : (is_mob ? kMobMaxD2 : kSmallMaxD2);
        if (d2 > max_d2) continue;
        // Marker stands have no size, but what they wear does
        const float pad = std::max(e.half_width, 0.5f) + 0.5f;
        const float top = is_stand ? 2.0f : e.height;
        if (frustum && !frustum->aabb_visible(p.x - pad, p.y - 0.1f, p.z - pad, p.x + pad, p.y + top + 0.5f, p.z + pad)) continue;
        if (entity_culling && world && pal && !check_entity_occluded_cached(e, eye, alpha, *world, *pal)) continue;

        // Holograms carry the information in a lobby, so they win over player names at the same distance
        if (may_tag) tag_candidates_.push_back({is_stand ? d2 * 0.25f : d2, &e});
        if (!draws || shadow_staging_.size() + staging_.size() + 48u >= kMaxBoxes) continue;

        EntityModelInput in = model_input(e, p);
        in.lod = (d2 > lod2_d2) ? 2 : ((d2 > lod1_d2) ? 1 : 0);
        // Knees and elbows double the boxes of a limb, and from further away nobody sees them
        if (crowded && d2 > 81.0f) in.joints = false;
        if (e.kind == Entity::Kind::PROJECTILE || e.kind == Entity::Kind::OTHER) in.head_yaw = std::atan2(dx, -dz);
        if (is_player && looks_.skin_layers_3d && d2 < relief_d2 && detail_staging_.size() < kMaxDetail) {
            in.relief = relief_for(in.skin_layer, in.slim);
            in.detail = &detail_staging_;
        }
        // At most 12 shadow casters near the camera
        const bool casts_shadow = !e.dead && !e.invisible && d2 <= kShadowMaxD2 && shadow_ents < 12 && shadow_staging_.size() + 24u < 256u;
        if (casts_shadow) ++shadow_ents;
        push_entity_model(in, casts_shadow ? shadow_staging_ : staging_, &items_, pal);
    }

    // Nearest first, so a crowd never costs the players next to you their tags
    const size_t tags = std::min(tag_candidates_.size(), max_tags);
    std::partial_sort(tag_candidates_.begin(), tag_candidates_.begin() + static_cast<ptrdiff_t>(tags), tag_candidates_.end(),
                      [](const auto& a, const auto& b) { return a.first < b.first; });
    for (size_t i = 0; i < tags; ++i) visible_nametags_.push_back(tag_candidates_[i].second);

    // RenderEntityItem: bobbing and spinning, a few copies for a stack
    const size_t drops = std::min(dropped_.size(), kMaxDroppedItems);
    std::partial_sort(dropped_.begin(), dropped_.begin() + static_cast<ptrdiff_t>(drops), dropped_.end(),
                      [](const auto& a, const auto& b) { return a.first < b.first; });
    for (size_t i = 0; i < drops; ++i) {
        const Entity& e = *dropped_[i].second;
        if (e.dropped_item_id <= 0) continue;
        const EntityModelInput in = model_input(e, e.interpolated_pos(alpha));
        const bool block = ItemMeshRenderer::is_block_model(e.dropped_item_id);
        const bool flat = looks_.item_physics;
        if (e.dropped_item_id == 397 && staging_.size() + 2u < kMaxBoxes) {
            uint32_t layer = LAYER_STEVE;
            if (e.dropped_item_damage == 3 && !e.skull_skin.empty()) {
                if (const uint32_t l = texture_layer(e.skull_skin, false)) layer = l;
            }
            const float bob = flat ? 0.0f : std::sin(in.age / 10.0f + e.hover_start) * 0.1f + 0.1f;
            push_skull({in.pos.x, in.pos.y + bob, in.pos.z}, flat ? e.hover_start : in.age / 20.0f + e.hover_start, 0.5f, in.light,
                       static_cast<uint8_t>(e.dropped_item_damage), layer, staging_);
            continue;
        }
        const float size = block ? 0.25f : 0.5f;
        Mat4 m;
        if (flat) {
            // Tumbling through the air, then flat on its side. Every item lands at its own angle.
            const float spin = Entity::lerp_field(e.prev_tumble, e.tumble, alpha);
            const float turned = e.hover_start / kDegToRad;
            m = mat4_translate(in.pos.x, in.pos.y + (e.resting ? (block ? 0.125f : 0.018f) : 0.125f), in.pos.z);
            m = mat4_mul(m, mat4_rotate_axis_deg(turned, 0.0f, 1.0f, 0.0f));
            if (!e.resting) m = mat4_mul(m, mat4_rotate_axis_deg(spin, 1.0f, 0.0f, block ? 0.6f : 0.25f));
            if (!block) m = mat4_mul(m, mat4_rotate_axis_deg(-90.0f, 1.0f, 0.0f, 0.0f));
        } else {
            const float bob = std::sin(in.age / 10.0f + e.hover_start) * 0.1f + 0.1f;
            m = mat4_translate(in.pos.x, in.pos.y + bob + 0.25f, in.pos.z);
            m = mat4_mul(m, mat4_rotate_axis_deg((in.age / 20.0f + e.hover_start) / kDegToRad, 0.0f, 1.0f, 0.0f));
        }
        ItemMeshRenderer::Style st;
        st.light = in.light;
        st.enchanted = e.dropped_item_enchanted;
        if (e.dropped_item_rgba != 0u) st.rgb = e.dropped_item_rgba & 0xFFFFFFu;
        else if (e.dropped_item_id == 2 || e.dropped_item_id == 18 || e.dropped_item_id == 161) st.rgb = 0x91BD59u;
        st.tint_top_only = e.dropped_item_id == 2;
        const int copies = e.dropped_item_count > 48 ? 5 : e.dropped_item_count > 32 ? 4 : e.dropped_item_count > 16 ? 3 : e.dropped_item_count > 1 ? 2 : 1;
        for (int k = 0; k < copies; ++k) {
            const float f = static_cast<float>(k);
            Mat4 c;
            if (flat && block) {
                // A little pile
                c = mat4_translate(std::sin(f * 2.4f) * 0.11f * (k ? 1.0f : 0.0f), k >= 3 ? 0.25f : 0.0f, std::cos(f * 2.4f) * 0.11f * (k ? 1.0f : 0.0f));
                c = mat4_mul(c, mat4_rotate_axis_deg(f * 37.0f, 0.0f, 1.0f, 0.0f));
            } else if (flat) {
                c = mat4_translate(std::sin(f * 2.4f) * 0.06f * (k ? 1.0f : 0.0f), std::cos(f * 2.4f) * 0.06f * (k ? 1.0f : 0.0f), f * 0.032f);
                c = mat4_mul(c, mat4_rotate_axis_deg(f * 31.0f, 0.0f, 0.0f, 1.0f));
            } else {
                c = block ? mat4_translate(std::sin(f * 2.4f) * 0.07f * (k ? 1.0f : 0.0f), std::sin(f * 4.1f) * 0.05f, std::cos(f * 2.4f) * 0.07f * (k ? 1.0f : 0.0f))
                          : mat4_translate(0.0f, 0.0f, (f - static_cast<float>(copies - 1) * 0.5f) * 0.046875f);
            }
            c = mat4_mul(m, mat4_mul(c, mat4_scale(size, size, size)));
            items_.add(c, e.dropped_item_id, e.dropped_item_damage, {}, pal, st);
        }
    }

    auto block_light = [&](const Vec3& p) {
        if (!world) return 1.0f;
        const int bx = static_cast<int>(std::floor(p.x)), by = static_cast<int>(std::floor(p.y + 0.1f)), bz = static_cast<int>(std::floor(p.z));
        const float level = static_cast<float>(std::max(world->get_sky_light(bx, by, bz), world->get_block_light(bx, by, bz))) / 15.0f;
        return 0.06f + 0.94f * level * level;
    };
    for (const WorldLid& l : world_lids_) {
        if (staging_.size() + shadow_staging_.size() + 3u >= kMaxBoxes) break;
        if (frustum && !frustum->aabb_visible(l.pos.x - 0.5f, l.pos.y, l.pos.z - 0.5f, l.pos.x + 0.5f, l.pos.y + 1.5f, l.pos.z + 0.5f)) continue;
        push_open_chest(l.pos, l.yaw, block_light(l.pos), l.open, LAYER_CHEST + std::min(l.kind, 2u), staging_);
    }
    for (const WorldSkull& k : world_skulls_) {
        const float dx = k.pos.x - eye.x, dy = k.pos.y - eye.y, dz = k.pos.z - eye.z;
        if (dx * dx + dy * dy + dz * dz > 48.0f * 48.0f || staging_.size() + shadow_staging_.size() + 2u >= kMaxBoxes) continue;
        if (frustum && !frustum->aabb_visible(k.pos.x - 0.3f, k.pos.y, k.pos.z - 0.3f, k.pos.x + 0.3f, k.pos.y + 0.55f, k.pos.z + 0.3f)) continue;
        uint32_t layer = LAYER_STEVE;
        if (k.type == 3 && !k.skin.empty()) {
            if (const uint32_t l = texture_layer(k.skin, false)) layer = l;
        }
        const float light = block_light(k.pos);
        push_skull(k.pos, k.yaw, 1.0f, light, k.type, layer, staging_);
    }
    if (!detail_staging_.empty() && staging_.size() + shadow_staging_.size() + cutout_staging_.size() + detail_staging_.size() < kMaxBoxes) {
        staging_.insert(staging_.end(), detail_staging_.begin(), detail_staging_.end());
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

    const bool use_pvp_prog = (!lp.shadows_active || lp.shadow_tex == 0u) && pvp_program_ != 0u;
    const bool use_dir = (lp.direct_exp > 0.0f);
    const int n_lights = std::clamp(lp.dyn_light_count, 0, 4);
    float pos_r[16]{};
    float cols[16]{};
    if (n_lights > 0) {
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
        if (u.dyn_count >= 0) gl::glUniform1i(u.dyn_count, n_lights);
        if (n_lights > 0 && u.dyn_pos_r >= 0) {
            gl::glUniform4fv(u.dyn_pos_r, 4, pos_r);
            gl::glUniform4fv(u.dyn_col, 4, cols);
        }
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

    const uint32_t base_inst = slot * kMaxBoxes + draw_offset_;
    // Armor and outer skin layers first: they cover most of a body, which then fails the depth test before shading
    const uint32_t cu_count = last_box_count_ - last_opaque_box_count_;
    if (cu_count > 0u) {
        if (use_pvp_prog) {
            gl::glUseProgram(use_dir ? pvp_program_cutout_direct_ : pvp_program_cutout_);
            bind_pvp_u(use_dir ? pvp_cu_dir_u_ : pvp_cu_u_);
        } else {
            gl::glUseProgram(use_dir ? program_cutout_direct_ : program_cutout_);
            bind_ent_u(use_dir ? ent_cu_dir_u_ : ent_cu_u_);
        }
        gl::glDrawElementsInstancedBaseInstance(
            GL_TRIANGLES, kFacingIndices, GL_UNSIGNED_BYTE, nullptr,
            static_cast<GLsizei>(cu_count), base_inst + last_opaque_box_count_);
    }
    if (last_opaque_box_count_ > 0u) {
        if (use_pvp_prog) {
            gl::glUseProgram(use_dir ? pvp_program_direct_ : pvp_program_);
            bind_pvp_u(use_dir ? pvp_op_dir_u_ : pvp_op_u_);
        } else {
            gl::glUseProgram(use_dir ? program_direct_ : program_);
            bind_ent_u(use_dir ? ent_op_dir_u_ : ent_op_u_);
        }
        gl::glDrawElementsInstancedBaseInstance(
            GL_TRIANGLES, kFacingIndices, GL_UNSIGNED_BYTE, nullptr,
            static_cast<GLsizei>(last_opaque_box_count_), base_inst);
    }
}

void EntityRenderer::render(
    const Mat4& view_proj, const Frustum& frustum, const Vec3& eye,
    EntityManager& entities, double alpha, bool /*blobbies*/,
    int32_t self_eid, uint32_t frame_slot,
    const ChunkWorld* world, const BlockPalette* pal,
    bool entity_culling, int render_distance,
    const EntityLightParams* light, float anim_time_sec) {
    prepare_entities(&frustum, eye, entities, alpha, self_eid, frame_slot,
                     world, pal, entity_culling, render_distance, anim_time_sec, light ? light->capes_enabled : true);
    draw_prepared(view_proj, eye, frame_slot, light);
    draw_items(view_proj, eye, light ? *light : EntityLightParams{}, anim_time_sec);
}

void EntityRenderer::draw_portrait(const Mat4& view_proj, const Entity& e, float body_yaw, float head_yaw, uint32_t frame_slot,
                                   const EntityLightParams& light, const BlockPalette* pal, float anim_time_sec) {
    if (!ring_ptr_ || !skin_tex_) return;
    EntityModelInput in;
    in.e = &e;
    in.body_yaw = body_yaw;
    in.head_yaw = head_yaw;
    in.age = anim_time_sec * 20.0f;
    in.motion = e.motion;
    in.fresh_moves = in.mobends = looks_.mobends;
    in.joints = looks_.joints;
    in.skin_layer = texture_layer(e.textures.skin, false);
    in.slim = in.skin_layer != 0u && e.textures.slim;
    if (in.skin_layer == 0u) in.skin_layer = LAYER_STEVE;
    in.cape_layer = texture_layer(e.textures.cape, true);
    in.eye = {0.0f, 1.0f, 1000.0f};
    if (e.equipment_id[4] == 397 && e.equipment_damage[4] == 3 && !e.skull_skin.empty()) {
        if (const uint32_t l = texture_layer(e.skull_skin, false)) in.skull_layer = l;
    }
    std::vector<EntityPartGPU> parts, detail;
    if (looks_.skin_layers_3d) {
        in.relief = relief_for(in.skin_layer, in.slim);
        in.detail = &detail;
    }
    push_entity_model(in, parts, &items_, pal);
    parts.insert(parts.end(), detail.begin(), detail.end());
    std::stable_partition(parts.begin(), parts.end(), [](const EntityPartGPU& p) { return ((p.color_flags >> 28u) & kFlagCutout) == 0u; });
    const uint32_t count = static_cast<uint32_t>(parts.size());
    if (last_box_count_ + count <= kMaxBoxes) {
        const uint32_t opaque = static_cast<uint32_t>(std::count_if(parts.begin(), parts.end(), [](const EntityPartGPU& p) { return ((p.color_flags >> 28u) & kFlagCutout) == 0u; }));
        draw_offset_ = last_box_count_;
        std::memcpy(ring_ptr_ + static_cast<size_t>(frame_slot % kInFlight) * kMaxBoxes + draw_offset_, parts.data(), count * sizeof(EntityPartGPU));
        const uint32_t keep_all = last_box_count_, keep_opaque = last_opaque_box_count_;
        last_box_count_ = count;
        last_opaque_box_count_ = opaque;
        draw_prepared(view_proj, {0.0f, 1.0f, 1000.0f}, frame_slot, &light);
        last_box_count_ = keep_all;
        last_opaque_box_count_ = keep_opaque;
        draw_offset_ = 0u;
    }
    items_.flush(view_proj, {0.0f, 1.0f, 8.0f}, light, true, anim_time_sec);
}

void EntityRenderer::draw_items(const Mat4& view_proj, const Vec3& eye, const EntityLightParams& light, float anim_time_sec) {
    items_.flush(view_proj, eye, light, false, anim_time_sec);
}

void EntityRenderer::render_first_person_hand(uint32_t win_w, uint32_t win_h, const FirstPersonHandState& st,
                                              const EntityLightParams& lp, const BlockPalette* pal) {
    if (!ring_ptr_ || !skin_tex_ || (st.item_id <= 0 && st.invisible)) return;

    constexpr float kPi = 3.14159265358979323846f;
    const float sp = std::clamp(st.swing_progress, 0.0f, 1.0f);
    const float equip = std::clamp(st.equip_progress, 0.0f, 1.0f);
    const float bob_x = std::sin(st.walk_bob * 0.5f) * 0.022f - std::clamp(st.sway_yaw, -1.5f, 1.5f) * 0.015f;
    const float bob_y = std::fabs(std::cos(st.walk_bob * 0.5f)) * 0.020f + std::clamp(st.sway_pitch, -1.5f, 1.5f) * 0.015f;
    const float aspect = static_cast<float>(win_w) / static_cast<float>(std::max(1u, win_h));
    const Mat4 proj = mat4_perspective_reversed_z(70.0f * kDegToRad, aspect, 0.05f, 10.0f);

    const float zero_depth = 0.0f;
    gl::glDisable(GL_BLEND);
    gl::glDepthMask(GL_TRUE);
    gl::glClearBufferfv(GL_DEPTH, 0, &zero_depth);
    gl::glEnable(GL_DEPTH_TEST);
    gl::glDepthFunc(GL_GREATER);
    gl::glEnable(GL_CULL_FACE);
    gl::glCullFace(GL_BACK);
    gl::glFrontFace(GL_CCW);

    if (st.item_id <= 0) {
        // ItemRenderer.renderPlayerArm
        const float root = std::sqrt(sp);
        Mat4 M = mat4_translate(-0.3f * std::sin(root * kPi) + bob_x, 0.4f * std::sin(root * kPi * 2.0f) - bob_y, -0.4f * std::sin(sp * kPi));
        M = mat4_mul(M, mat4_translate(0.64000005f, -0.6f - equip * 0.6f, -0.71999997f));
        M = mat4_mul(M, mat4_rotate_axis_deg(45.0f, 0.0f, 1.0f, 0.0f));
        M = mat4_mul(M, mat4_rotate_axis_deg(std::sin(root * kPi) * 70.0f, 0.0f, 1.0f, 0.0f));
        M = mat4_mul(M, mat4_rotate_axis_deg(std::sin(sp * sp * kPi) * -20.0f, 0.0f, 0.0f, 1.0f));
        M = mat4_mul(M, mat4_translate(-1.0f, 3.6f, 3.5f));
        M = mat4_mul(M, mat4_rotate_axis_deg(120.0f, 0.0f, 0.0f, 1.0f));
        M = mat4_mul(M, mat4_rotate_axis_deg(200.0f, 1.0f, 0.0f, 0.0f));
        M = mat4_mul(M, mat4_rotate_axis_deg(-135.0f, 0.0f, 1.0f, 0.0f));
        M = mat4_mul(M, mat4_translate(5.6f, 0.0f, 0.0f));
        // RenderPlayer.renderRightArm: the model's own shoulder and resting angle
        M = mat4_mul(M, mat4_translate(-5.0f / 16.0f, 2.0f / 16.0f, 0.0f));
        M = mat4_mul(M, mat4_rotate_axis_deg(0.1f / kDegToRad, 0.0f, 0.0f, 1.0f));

        uint32_t layer = texture_layer(st.textures.skin, false);
        const bool slim = layer != 0u && st.textures.slim;
        const Mat4 mvp = mat4_mul(proj, M);
        float nm[9];
        normal_mat3_from_mat4(M, nm);
        gl::glUseProgram(arm_prog_);
        gl::glUniformMatrix4fv(arm_u_mvp_, 1, GL_FALSE, mvp.m);
        gl::glUniformMatrix3fv(arm_u_nmat_, 1, GL_FALSE, nm);
        gl::glUniform1f(arm_u_layer_, static_cast<float>(layer));
        gl::glUniform1f(arm_u_slim_, slim ? 1.0f : 0.0f);
        gl::glUniform3f(arm_u_sun_, (lp.sun_col.x * 0.70f + 0.30f) * st.light, (lp.sun_col.y * 0.70f + 0.30f) * st.light, (lp.sun_col.z * 0.70f + 0.30f) * st.light);
        gl::glUniform3f(arm_u_amb_, ((lp.sky_zen.x + lp.sky_hor.x) * 0.40f + 0.15f) * st.light, ((lp.sky_zen.y + lp.sky_hor.y) * 0.40f + 0.15f) * st.light,
                        ((lp.sky_zen.z + lp.sky_hor.z) * 0.40f + 0.15f) * st.light);
        gl::glUniform1f(arm_u_exp_, lp.direct_exp);
        gl::glUniform1f(21, lp.saturation);
        gl::glUniform1f(arm_u_hurt_, st.hurt);
        gl::glBindTextureUnit(2, skin_tex_);
        gl::glBindVertexArray(arm_vao_);
        gl::glDrawArraysInstanced(GL_TRIANGLES, 0, 36, 2);
        return;
    }

    // ItemRenderer.renderItemInFirstPerson. With 1.7 animations the swing also plays while an item is in use.
    Mat4 M = mat4_translate(bob_x + st.offset.x, -bob_y + st.offset.y, st.offset.z);
    const float use_sw = st.anim_17 ? sp : 0.0f;
    switch (st.use_kind) {
        case ItemUseKind::SWORD_BLOCK:
            transform_fp_item(M, equip, use_sw, st.hand_scale);
            do_block_transforms(M);
            break;
        case ItemUseKind::FOOD:
        case ItemUseKind::GOLDEN_APPLE:
        case ItemUseKind::DRINK:
            perform_drinking_transforms(M, std::max(0.0f, st.use_max_ticks - st.use_ticks), st.use_max_ticks);
            transform_fp_item(M, equip, use_sw, st.hand_scale);
            break;
        case ItemUseKind::BOW:
            transform_fp_item(M, equip, use_sw, st.hand_scale);
            do_bow_transforms(M, st.use_ticks);
            break;
        default:
            do_item_used_transforms(M, sp);
            transform_fp_item(M, equip, sp, st.hand_scale);
            break;
    }
    ItemMeshRenderer::Style style;
    style.light = st.light;
    style.hurt = st.hurt;
    style.enchanted = st.enchanted;
    style.tint_top_only = st.item_id == 2;
    if (st.dye_rgba != 0u) style.rgb = st.dye_rgba & 0xFFFFFFu;
    else if (st.item_id == 2 || st.item_id == 18 || st.item_id == 161) style.rgb = 0x91BD59u;
    const int16_t damage = st.use_kind == ItemUseKind::BOW ? ItemTextureAtlas::drawn_bow_damage(st.damage, st.use_ticks) : st.damage;
    items_.add(mat4_mul(M, first_person_item_transform(st.item_id)), st.item_id, damage, st.item_name, pal, style);
    items_.flush(proj, Vec3{}, lp, true, st.anim_time_sec);
}

}  // namespace ss
