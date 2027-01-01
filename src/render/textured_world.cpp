#include "render/textured_world.hpp"

#include "core/clock.hpp"
#include "core/disk_cache.hpp"
#include "render/gl_loader.hpp"
#include "render/shader_cache.hpp"
#include "world/chunk_mesher.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <sched.h>
#include <sys/resource.h>

namespace ss {

namespace {

#ifndef GL_COMPRESSED_RGBA_S3TC_DXT5_EXT
#define GL_COMPRESSED_RGBA_S3TC_DXT5_EXT 0x83F3
#endif
#ifndef GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT5_EXT
#define GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT5_EXT 0x8C4F
#endif
#ifndef GL_COMPRESSED_RGBA_BPTC_UNORM
#define GL_COMPRESSED_RGBA_BPTC_UNORM 0x8E8C
#endif
#ifndef GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM
#define GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM 0x8E8D
#endif
#ifndef GL_TEXTURE_MAX_ANISOTROPY
#define GL_TEXTURE_MAX_ANISOTROPY 0x84FE
#endif
#ifndef GL_R11F_G11B10F
#define GL_R11F_G11B10F 0x8C3A
#endif
#ifndef GL_CLAMP_TO_BORDER
#define GL_CLAMP_TO_BORDER 0x812D
#endif
#ifndef GL_TEXTURE_BORDER_COLOR
#define GL_TEXTURE_BORDER_COLOR 0x1004
#endif
#ifndef GL_TEXTURE_COMPARE_MODE
#define GL_TEXTURE_COMPARE_MODE 0x884C
#endif
#ifndef GL_TEXTURE_COMPARE_FUNC
#define GL_TEXTURE_COMPARE_FUNC 0x884D
#endif
#ifndef GL_COMPARE_REF_TO_TEXTURE
#define GL_COMPARE_REF_TO_TEXTURE 0x884E
#endif
#ifndef GL_POLYGON_OFFSET_FILL
#define GL_POLYGON_OFFSET_FILL 0x8037
#endif

constexpr float kPi = 3.14159265358979323846f;

// ---- Shadow Depth Shaders ----
const char* kShadowOpaqueVS = R"GLSL(#version 460 core
layout(location = 0) in uvec4 aQ0;
layout(location = 1) in uvec4 aQ1;
layout(location = 2) in uvec4 aQ2;
layout(location = 3) in uvec4 aQ3;
#define aP0 uintBitsToFloat(aQ0.xyz)
#define aLayerFlags aQ0.w
#define aDU uintBitsToFloat(aQ1.xyz)
#define aSkyBlk aQ1.w
#define aDV uintBitsToFloat(aQ2.xyz)
#define aAoTint aQ2.w
#define aUV0 uintBitsToFloat(aQ3.xy)
#define aUVSize uintBitsToFloat(aQ3.zw)

uniform mat4 uLightVP;

void main() {
    uint aoFlip = (aLayerFlags >> 27u) & 1u;
    uint vid = uint(gl_VertexID);
    vec2 c;
    if (aoFlip == 0u) {
        c = vec2(float((vid >> 1u) & 1u), float(vid & 1u));
    } else {
        if (vid == 0u)      c = vec2(1.0, 0.0);
        else if (vid == 1u) c = vec2(0.0, 0.0);
        else if (vid == 2u) c = vec2(1.0, 1.0);
        else                c = vec2(0.0, 1.0);
    }
    vec3 pos = aP0 + aDU * c.x + aDV * c.y;
    if ((aLayerFlags & 0x10000000u) != 0u) {
        vec4 rise = vec4(aUV0, aUVSize);
        pos.y += rise[int(c.x) * 2 + int(c.y)];
    }
    gl_Position = uLightVP * vec4(pos, 1.0);
}
)GLSL";

const char* kShadowEmptyFS = R"GLSL(#version 460 core
void main() {}
)GLSL";

const char* kShadowCutoutVS = R"GLSL(#version 460 core
layout(location = 0) in uvec4 aQ0;
layout(location = 1) in uvec4 aQ1;
layout(location = 2) in uvec4 aQ2;
layout(location = 3) in uvec4 aQ3;
#define aP0 uintBitsToFloat(aQ0.xyz)
#define aLayerFlags aQ0.w
#define aDU uintBitsToFloat(aQ1.xyz)
#define aSkyBlk aQ1.w
#define aDV uintBitsToFloat(aQ2.xyz)
#define aAoTint aQ2.w
#define aUV0 uintBitsToFloat(aQ3.xy)
#define aUVSize uintBitsToFloat(aQ3.zw)

uniform mat4 uLightVP;
uniform float uTime;

layout(location = 0) out vec3 vUVLayer;

void main() {
    uint aoFlip = (aLayerFlags >> 27u) & 1u;
    uint isCross = (aLayerFlags >> 28u) & 1u;
    uint texFlags = (aLayerFlags >> 16u) & 0xFFu;
    uint vid = uint(gl_VertexID);
    vec2 c;
    if (aoFlip == 0u) {
        c = vec2(float((vid >> 1u) & 1u), float(vid & 1u));
    } else {
        if (vid == 0u)      c = vec2(1.0, 0.0);
        else if (vid == 1u) c = vec2(0.0, 0.0);
        else if (vid == 2u) c = vec2(1.0, 1.0);
        else                c = vec2(0.0, 1.0);
    }
    vec3 pos = aP0 + aDU * c.x + aDV * c.y;
    if ((texFlags & 8u) != 0u) {
        float phase = pos.x * 0.43 + pos.z * 0.37 + pos.y * 0.21;
        float sway = sin(uTime * 1.9 + phase) * 0.04;
        float topMask = (isCross != 0u) ? (1.0 - c.y) : 0.25;
        pos.x += sway * topMask;
    }
    vUVLayer = vec3(aUV0 + aUVSize * c, float(aLayerFlags & 0xFFFFu));
    gl_Position = uLightVP * vec4(pos, 1.0);
}
)GLSL";

const char* kShadowCutoutFS = R"GLSL(#version 460 core
layout(binding = 0) uniform sampler2DArray uAlbedoArray;
layout(location = 0) in vec3 vUVLayer;
void main() {
    vec2 uv = clamp(vUVLayer.xy, vec2(0.012), vec2(0.988));
    if (texture(uAlbedoArray, vec3(uv, vUVLayer.z)).a < 0.42) discard;
}
)GLSL";

// ---- Opaque LabPBR Shader (Early-Z, sun shadow 1-tap PCF, 4 dynamic lights, rain puddles, depth cave fog, flipbook anims) ----
const char* kWorldOpaqueVS = R"GLSL(#version 460 core
layout(location = 0) in uvec4 aQ0;
layout(location = 1) in uvec4 aQ1;
layout(location = 2) in uvec4 aQ2;
layout(location = 3) in uvec4 aQ3;
#define aP0 uintBitsToFloat(aQ0.xyz)
#define aLayerFlags aQ0.w
#define aDU uintBitsToFloat(aQ1.xyz)
#define aSkyBlk aQ1.w
#define aDV uintBitsToFloat(aQ2.xyz)
#define aAoTint aQ2.w
#define aUV0 uintBitsToFloat(aQ3.xy)
#define aUVSize uintBitsToFloat(aQ3.zw)

uniform mat4 uViewProj;
uniform mat4 uLightVP;
uniform vec3 uSkyZenith;
uniform vec3 uSkyHorizon;
uniform vec3 uGroundBounce;
layout(location = 30) uniform vec3 uMinLight = vec3(0.014, 0.018, 0.028);
uniform float uTorchFlicker;
uniform float uChunkFade;
uniform float uTime;
uniform float uCloudsEnabled;
uniform float uDayFactor;
uniform float uWetness;
uniform int uAnimCount;
uniform ivec2 uAnimRemap[16];
uniform vec3 uSeasonTint;
uniform int uMoodId;
uniform int uDynLightCount;
uniform int uDynVtxStart;
uniform vec4 uDynLightPosR[4];
uniform vec4 uDynLightCol[4];

layout(binding = 3) uniform sampler2D uCloudTex;

layout(location = 0) out vec3 vPos;
layout(location = 1) out vec3 vUVLayer;
layout(location = 2) out vec3 vAmb;
layout(location = 3) flat out uint vFlags;
layout(location = 4) flat out vec3 vTintLin;
layout(location = 5) flat out vec3 vN;
layout(location = 6) flat out vec3 vT;
layout(location = 7) out vec2 vBlkSun;
layout(location = 8) out vec3 vShadowPos;

const float kD = 0.70710678;
const vec3 kDirN[10] = vec3[10](
    vec3( 1.0, 0.0, 0.0), vec3(-1.0, 0.0, 0.0),
    vec3( 0.0, 1.0, 0.0), vec3( 0.0,-1.0, 0.0),
    vec3( 0.0, 0.0, 1.0), vec3( 0.0, 0.0,-1.0),
    vec3( kD, 0.0, kD),   vec3(-kD, 0.0, kD),
    vec3(-kD, 0.0,-kD),   vec3( kD, 0.0,-kD));
const vec3 kDirT[10] = vec3[10](
    vec3( 0.0, 0.0,-1.0), vec3( 0.0, 0.0, 1.0),
    vec3( 1.0, 0.0, 0.0), vec3( 1.0, 0.0, 0.0),
    vec3( 1.0, 0.0, 0.0), vec3(-1.0, 0.0, 0.0),
    vec3( kD, 0.0,-kD),   vec3( kD, 0.0, kD),
    vec3(-kD, 0.0, kD),   vec3(-kD, 0.0,-kD));

void main() {
    uint aoFlip = (aLayerFlags >> 27u) & 1u;
    uint isBevel = (aLayerFlags >> 30u) & 1u;
    uint dirIdx = (isBevel != 0u) ? (6u + ((aLayerFlags >> 24u) & 3u))
                                  : min((aLayerFlags >> 24u) & 7u, 5u);

    uint vid = uint(gl_VertexID);
    vec2 c;
    int cornerIdx;
    if (aoFlip == 0u) {
        c = vec2(float((vid >> 1u) & 1u), float(vid & 1u));
        cornerIdx = int(vid);
    } else {
        if (vid == 0u)      { c = vec2(1.0, 0.0); cornerIdx = 2; }
        else if (vid == 1u) { c = vec2(0.0, 0.0); cornerIdx = 0; }
        else if (vid == 2u) { c = vec2(1.0, 1.0); cornerIdx = 3; }
        else                { c = vec2(0.0, 1.0); cornerIdx = 1; }
    }

    vec3 pos = aP0 + aDU * c.x + aDV * c.y;
    // Neighboring quads of different sizes share edges but not corners. Growing each quad by a hair hides the gaps.
    pos += (aDU * (inversesqrt(dot(aDU, aDU)) * (c.x * 2.0 - 1.0)) + aDV * (inversesqrt(dot(aDV, aDV)) * (c.y * 2.0 - 1.0)))
         * (0.0004 + 0.00005 * abs((uViewProj * vec4(pos, 1.0)).w));
    pos.y -= (1.0 - uChunkFade) * 0.55;
    bool shaped = (aLayerFlags & 0x10000000u) != 0u;
    vec4 rise = vec4(aUV0, aUVSize);
    int cu2 = cornerIdx & 2, cv1 = cornerIdx & 1;
    if (shaped) pos.y += rise[cornerIdx];

    uint shift = uint(cornerIdx) * 4u;
    float sky = float((aSkyBlk >> shift) & 0xFu);
    float blk = float((aSkyBlk >> (16u + shift)) & 0xFu);
    float ao = mix(0.48, 1.0, float((aAoTint >> (uint(cornerIdx) * 2u)) & 0x3u) / 3.0);
    float skyN = clamp(sky / 15.0, 0.0, 1.0);
    float blkN = clamp(blk / 15.0, 0.0, 1.0);
    float skyLin = skyN * (0.45 + 0.55 * skyN);
    float blkLin = blkN * blkN * (1.0 - 0.75 * uDayFactor * skyLin);  // torches barely show in daylight

    vec3 geomN = kDirN[dirIdx];
    if (shaped && dirIdx == 2u) geomN = normalize(vec3(rise[cv1] - rise[2 + cv1], 1.0, rise[cu2] - rise[cu2 + 1]));
    float hemi = geomN.y * 0.5 + 0.5;
    vec3 coolTint = mix(vec3(1.0), vec3(0.92, 0.96, 1.08), uDayFactor * 0.55);
    vec3 skyAmb = mix(uGroundBounce * 1.05, (uSkyZenith * 0.46 + uSkyHorizon * 0.48) * coolTint, 0.25 + 0.75 * hemi);

    uint baseLayer = aLayerFlags & 0xFFFFu;
    if ((aLayerFlags & 0x80000000u) != 0u) {
        for (int i = 0; i < uAnimCount; ++i) {
            if (int(baseLayer) == uAnimRemap[i].x) {
                baseLayer = uint(uAnimRemap[i].y);
                break;
            }
        }
    }
    uint texFlags = (aLayerFlags >> 16u) & 0xFFu;
    float ambFloor = (uMoodId == 4) ? 0.035 : 0.09;

    float cloudVis = 1.0;
    if (uCloudsEnabled > 0.5 && uDayFactor > 0.1) {
        float cDens = textureLod(uCloudTex, pos.xz * 0.0028 + vec2(uTime * 0.0045, uTime * 0.0018), 1.0).r;
        cloudVis = mix(1.0, 0.65, smoothstep(0.46, 0.78, cDens) * uCloudsEnabled * (1.0 - uWetness * 0.8));
    }

    vPos = pos;
    vec2 uv = !shaped ? aUV0 + aUVSize * c : dirIdx == 2u ? c : vec2(c.x, c.y * (1.0 + rise[cu2] - rise[cu2 + 1]));
    vUVLayer = vec3(uv, float(baseLayer));
    vec3 vtxDyn = vec3(0.0);
    if (uDynLightCount > uDynVtxStart) {
        for (int i = 0; i < 4; ++i) {
            if (i >= uDynVtxStart && i < uDynLightCount) {
                vec3 ld = uDynLightPosR[i].xyz - pos;
                float att = max(0.0, 1.0 - dot(ld, ld) * uDynLightPosR[i].w);
                vtxDyn += uDynLightCol[i].rgb * (att * att * 0.85);
            }
        }
    }
    vAmb = (skyAmb * (ambFloor + (1.0 - ambFloor) * skyLin) + uMinLight) * ao + vtxDyn;
    vBlkSun = vec2(blkLin * uTorchFlicker * 3.1, clamp((skyLin - 0.18) * 1.428571, 0.0, 1.0) * cloudVis);
    vFlags = texFlags;
    vec3 tint = vec3(
        float((aAoTint >> 8u) & 0xFFu),
        float((aAoTint >> 16u) & 0xFFu),
        float((aAoTint >> 24u) & 0xFFu)) / 255.0;
    vec3 tlin = tint * tint;
    if ((texFlags & 2u) != 0u)      vTintLin = tlin * uSeasonTint * 1.95;
    else if ((texFlags & 1u) != 0u) vTintLin = tlin * uSeasonTint * 1.12;
    else                            vTintLin = vec3(1.0);
    vN = geomN;
    vT = kDirT[dirIdx];

    vec4 sc = uLightVP * vec4(pos + geomN * 0.115, 1.0);
    vShadowPos = vec3(sc.xy * 0.5 + 0.5, sc.z);

    gl_Position = uViewProj * vec4(pos, 1.0);
}
)GLSL";

std::string build_world_opaque_fs(bool with_fx) {
    std::string s = R"GLSL(#version 460 core
layout(early_fragment_tests) in;

layout(binding = 0) uniform sampler2DArray uAlbedoArray;
layout(binding = 1) uniform sampler2DArray uNormalArray;
layout(binding = 2) uniform sampler2DArray uSpecArray;
layout(binding = 4) uniform sampler2DShadow uShadowMap;

uniform vec3 uEyePos;
uniform vec3 uSunDir;
uniform vec3 uSunColor;
uniform vec3 uSkyZenith;
uniform vec3 uSkyHorizon;
uniform vec2 uFogParams;
uniform float uTorchFlicker;
uniform float uShadowEnabled;
uniform float uPbrStrength;
uniform float uTime;
uniform float uDirectExp;
)GLSL";
    if (with_fx) {
        s += R"GLSL(
uniform float uWetness;
uniform float uUnderwater;
uniform float uInLava;
uniform int uDynLightCount;
uniform vec4 uDynLightPosR[4];
uniform vec4 uDynLightCol[4];
)GLSL";
    }
    s += R"GLSL(
layout(location = 0) in vec3 vPos;
layout(location = 1) in vec3 vUVLayer;
layout(location = 2) in vec3 vAmb;
layout(location = 3) flat in uint vFlags;
layout(location = 4) flat in vec3 vTintLin;
layout(location = 5) flat in vec3 vN;
layout(location = 6) flat in vec3 vT;
layout(location = 7) in vec2 vBlkSun;
layout(location = 8) in vec3 vShadowPos;

layout(location = 0) out vec4 outColor;
)GLSL";
    if (with_fx) {
        s += R"GLSL(
vec3 evalDynLight(vec4 posR, vec4 col, vec3 wp) {
    vec3 ld = posR.xyz - wp;
    float att = max(0.0, 1.0 - dot(ld, ld) * posR.w);
    return col.rgb * (att * att);
}
)GLSL";
    }
    s += R"GLSL(
void main() {
    uint flags = vFlags;
    vec3 geomN = vN;
    bool isGrassSide = (flags & 2u) != 0u;
    bool isEmissiveFlag = (flags & 4u) != 0u;

    vec3 uvL = vUVLayer;
    vec4 alb = texture(uAlbedoArray, uvL);

    if (isGrassSide) {
        float lum = dot(alb.rgb, vec3(0.299, 0.587, 0.114));
        alb.rgb = mix(alb.rgb, vec3(lum) * vTintLin, clamp(alb.a, 0.0, 1.0));
    } else {
        alb.rgb *= vTintLin;
    }

    vec3 toEye = uEyePos - vPos;
    float dist2 = dot(toEye, toEye);
    float invDist = inversesqrt(max(dist2, 1e-6));
    float dist = dist2 * invDist;
    vec3 V = toEye * invDist;

    vec3 ambient = vAmb;
    vec3 blockCol = vec3(1.0, 0.56, 0.22) * vBlkSun.x;
    float skySun = vBlkSun.y;
    float shadow = 1.0;

    if (uShadowEnabled > 0.5 && dist2 < 529.0 && skySun > 0.02 && dot(geomN, uSunDir) > -0.15) {
        float sh = texture(uShadowMap, vShadowPos);
        float sf = clamp((dist - 17.0) * 0.166667, 0.0, 1.0);
        shadow = mix(sh, 1.0, sf);
    }
    float sunVis = skySun * shadow;

    vec3 N = geomN;
    vec3 specSun = vec3(0.0);
    vec3 envAdd = vec3(0.0);
    vec3 kD = vec3(1.0);
    float sss = 0.0;
    float emissive = isEmissiveFlag ? (uTorchFlicker * 0.55) : 0.0;

    if (uPbrStrength > 0.01 && dist2 < 81.0) {
        vec4 nrmTex = texture(uNormalArray, uvL);
        vec4 spcTex = texture(uSpecArray, uvL);
        float nFade = clamp((9.0 - dist) * 0.2, 0.0, 1.0) * uPbrStrength;
        vec2 tn = (nrmTex.rg * 2.0 - 1.0) * nFade;
        float tz = sqrt(max(0.08, 1.0 - dot(tn, tn)));
        vec3 geomB = cross(geomN, vT);
        N = normalize(vT * tn.x + geomB * tn.y + geomN * tz);
        ambient *= mix(1.0, mix(0.66, 1.0, nrmTex.b), nFade);

        float smoothness = spcTex.r * nFade;
        float roughness = max(0.055, (1.0 - smoothness) * (1.0 - smoothness));
        float f0Byte = spcTex.g;
        float isMetal = clamp((f0Byte - 0.88) * 16.666667, 0.0, 1.0);
        vec3 F0 = mix(vec3(mix(0.035, 0.12, f0Byte)), alb.rgb, isMetal);
        sss = clamp((spcTex.b - 0.26) * 2.564103, 0.0, 1.0);
        sss *= nFade;
        emissive = max(spcTex.a * nFade, emissive);

        float ndlS = max(dot(N, uSunDir), 0.0);
        vec3 H = normalize(uSunDir + V);
        float ndh = max(dot(N, H), 0.0);
        float f1 = 1.0 - max(dot(N, V), 0.02);
        float f2 = f1 * f1;
        float fresnel = f2 * f2 * f1;
        vec3 F = F0 + (1.0 - F0) * fresnel;
        float a2 = roughness * roughness;
        float d = ndh * ndh * (a2 - 1.0) + 1.0;
        float D = a2 / max(d * d, 1e-4) * 0.07;
        specSun = min(F * D * ndlS * sunVis * uSunColor, vec3(6.0));
        kD = (1.0 - isMetal) * (1.0 - F * 0.5);

        float reflStrength = smoothness * smoothness * (0.18 + 0.82 * fresnel) * (0.15 + 0.85 * skySun);
        vec3 R = reflect(-V, N);
        vec3 envSky = mix(uSkyHorizon, uSkyZenith, clamp(R.y * 0.8 + 0.2, 0.0, 1.0));
        envAdd = envSky * F * reflStrength * 1.25;
    }
)GLSL";
    if (with_fx) {
        s += R"GLSL(
    if (uWetness > 0.01 && geomN.y > 0.5 && skySun > 0.25) {
        vec2 pw = abs(fract(vPos.xz * 0.085 + vec2(0.17, 0.41)) - 0.5);
        float puddle = smoothstep(0.32, 0.14, pw.x + pw.y * 0.85);
        float w = uWetness * (0.35 + 0.65 * puddle);
        alb.rgb *= mix(1.0, 0.68, w);
        float f1 = 1.0 - max(V.y, 0.04);
        float f2 = f1 * f1;
        envAdd += mix(uSkyHorizon, uSkyZenith, 0.35) * (0.20 + 0.62 * f2 * f2) * w;
    }

    vec3 dynAdd = vec3(0.0);
    if (uDynLightCount > 0) {
        dynAdd += evalDynLight(uDynLightPosR[0], uDynLightCol[0], vPos);
        if (uDynLightCount > 1) {
            dynAdd += evalDynLight(uDynLightPosR[1], uDynLightCol[1], vPos);
            if (uDynLightCount > 2) {
                dynAdd += evalDynLight(uDynLightPosR[2], uDynLightCol[2], vPos);
                if (uDynLightCount > 3) {
                    dynAdd += evalDynLight(uDynLightPosR[3], uDynLightCol[3], vPos);
                }
            }
        }
    }
    blockCol += dynAdd;
)GLSL";
    }
    s += R"GLSL(
    float ndl = max(dot(N, uSunDir), 0.0);
    float wrapNdl = max(0.0, (dot(N, uSunDir) + 0.45) * 0.689655);
    float vl = max(0.0, dot(V, -uSunDir));
    float backSSS = vl * vl * vl * sss * 0.55;
    vec3 diffuseSun = uSunColor * sunVis * (mix(ndl, wrapNdl, sss * 0.65) + backSSS);

    vec3 lit = alb.rgb * (kD * (ambient + diffuseSun * 1.28 + blockCol)) + specSun + envAdd;
    lit += alb.rgb * emissive * 3.8;
)GLSL";
    if (with_fx) {
        s += R"GLSL(
    if (uInLava > 0.5) {
        lit = mix(lit, vec3(0.85, 0.24, 0.04), clamp(dist * 0.42, 0.0, 0.96));
    } else if (uUnderwater > 0.5) {
        if (geomN.y > 0.5 && skySun > 0.2) {
            float c1 = sin(vPos.x * 1.9 + uTime * 1.8) * sin(vPos.z * 1.7 - uTime * 1.4);
            float c2 = sin((vPos.x + vPos.z) * 1.3 - uTime * 1.2);
            float caust = smoothstep(0.15, 0.85, c1 * 0.65 + c2 * 0.35 + 0.25);
            lit += vec3(0.12, 0.32, 0.40) * (caust * skySun * 0.45);
        }
        lit = mix(lit, vec3(0.04, 0.22, 0.36), clamp(dist * 0.042, 0.0, 0.92));
    } else
)GLSL";
    }
    s += R"GLSL(
    if (uFogParams.x > 0.0) {
        float fogFactor = clamp(dist * uFogParams.x + uFogParams.y, 0.0, 1.0);
        fogFactor = fogFactor * fogFactor * (3.0 - 2.0 * fogFactor);
        float pocket = clamp(vBlkSun.x * 0.28, 0.0, 0.65);
        fogFactor *= (1.0 - pocket);
        float m1 = max(dot(-V, uSunDir), 0.0);
        float m2 = m1 * m1;
        float mie = m2 * m2 * m2 * 0.28;
        vec3 fogCol = mix(uSkyHorizon, uSunColor * 0.95, mie);
        float caveFog = clamp((68.0 - vPos.y) * 0.0018 * dist, 0.0, 0.55) * step(skySun, 0.15) * clamp(1.0 - vBlkSun.x, 0.0, 1.0);
        lit = mix(lit, vec3(0.015, 0.022, 0.040), caveFog);
        lit = mix(lit, fogCol, fogFactor);
    }

    if (uDirectExp > 0.0) {
        vec3 r = inversesqrt(max(lit * uDirectExp, vec3(0.0)) + 0.039);
        lit = clamp(0.974046 + r * (0.167320 + r * (-0.317983 + r * (0.084250 - r * 0.006989))), 0.0, 1.0);
    }

    outColor = vec4(lit, 1.0);
}
)GLSL";
    return s;
}

// ---- Lean vertex shader for opaque blocks ----
// A big map sends about 300,000 of these vertices per frame, which made them the most expensive part of it. Whatever is
// the same for the whole frame (ambient light per side, sun and fog colors, exposure) arrives ready-made in uniforms.
// Bounding box of a section group as one 14-vertex strip, only ever tested against depth
const char* kOccVS = R"GLSL(#version 460 core
uniform mat4 uViewProj;
uniform vec3 uMin;
uniform vec3 uMax;
void main() {
    int b = 1 << gl_VertexID;
    vec3 c = vec3((0x287A & b) != 0, (0x02AF & b) != 0, (0x31E3 & b) != 0);
    gl_Position = uViewProj * vec4(mix(uMin, uMax, c), 1.0);
}
)GLSL";
const char* kOccFS = R"GLSL(#version 460 core
layout(early_fragment_tests) in;
void main() {}
)GLSL";

std::string build_world_opaque_lean_vs(bool with_shadows, bool with_dyn, bool with_pbr = false) {
    std::string s = "#version 460 core\n";
    if (with_pbr) s += "#define WITH_PBR 1\n";
    if (with_shadows) s += "#define WITH_SHADOWS 1\n";
    if (with_dyn) s += "#define WITH_DYN 1\n";
    s += R"GLSL(
layout(location = 0) in uvec4 aQ0;
layout(location = 1) in uvec4 aQ1;
layout(location = 2) in uvec4 aQ2;
layout(location = 3) in uvec4 aQ3;
#define aP0 uintBitsToFloat(aQ0.xyz)
#define aLayerFlags aQ0.w
#define aDU uintBitsToFloat(aQ1.xyz)
#define aSkyBlk aQ1.w
#define aDV uintBitsToFloat(aQ2.xyz)
#define aAoTint aQ2.w
#define aUV0 uintBitsToFloat(aQ3.xy)
#define aUVSize uintBitsToFloat(aQ3.zw)

uniform mat4 uViewProj;
uniform vec3 uEyePos;
uniform vec3 uSunDir;
uniform vec2 uFogParams;
uniform float uChunkFade;
uniform int uAnimCount;
uniform ivec2 uAnimRemap[16];
uniform vec3 uSeasonTint;
uniform vec3 uAmbDown;    // sky and bounce light on a face looking down
uniform vec3 uAmbRise;    // what it gains when it looks up instead
uniform vec4 uAmbBase;    // rgb: constant part, a: share left without any sky light
uniform vec3 uBlockLight;
uniform float uGlow;
uniform float uBlockDay;  // how much daylight outshines torches
uniform vec3 uSunLight;
uniform vec3 uFogColor;
uniform vec3 uFogSun;
#ifdef WITH_SHADOWS
uniform mat4 uShadowMat;
uniform float uTime;
uniform float uCloudAmt;
#endif
#ifdef WITH_DYN
uniform vec4 uDynLightPosR[4];
uniform vec4 uDynLightCol[4];
uniform float uDynExp;
#endif

#ifdef WITH_SHADOWS
layout(location = 0) out vec3 vPos;
layout(location = 1) out vec2 vUV;
layout(location = 2) out vec3 vShadowLight;
layout(location = 3) flat out uint vFlags;
layout(location = 4) flat out vec4 vTintLayer;
layout(location = 5) out float vSun;
layout(location = 6) out vec4 vFogRGBA;
layout(location = 7) out float vShFade;
layout(location = 8) out vec3 vShadowPos;
#ifdef WITH_PBR
uniform float uShadowEnabled;
layout(location = 9) flat out vec3 vN;
layout(location = 10) flat out vec3 vT;
#endif
#else
layout(location = 0) out vec2 vUV;
layout(location = 1) out vec3 vTotalLight;
layout(location = 2) out vec4 vFogRGBA;
layout(location = 3) flat out vec4 vTintLayer;
layout(location = 4) flat out uint vFlags;
#ifdef WITH_DYN
layout(location = 5) out vec3 vPos;
#endif
#endif

void main() {
    uint lf = aLayerFlags;
    // Corner of the strip; the flipped order turns the diagonal so that ambient occlusion interpolates evenly
    uint hi = uint(gl_VertexID) >> 1u, lo = uint(gl_VertexID) & 1u;
    bool flip_ao = (lf & 0x08000000u) != 0u;
    uint cu = flip_ao ? 1u - lo : hi;
    uint cv = flip_ao ? hi : lo;
    vec2 c = vec2(float(cu), float(cv));
    uint corner = cu * 2u + cv;

    vec3 pos = aP0 + aDU * c.x + aDV * c.y;
    pos.y -= (1.0 - uChunkFade) * 0.55;
    // Natural slopes: every corner has its own height, stored where other quads keep their texture coordinates
    bool shaped = (lf & 0x10000000u) != 0u;
    vec4 rise = vec4(aUV0, aUVSize);
    if (shaped) pos.y += rise[corner];

    // Faces 0..5 are +X -X +Y -Y +Z -Z; log bevels use four diagonals
    uint d = (lf >> 24u) & 7u;
    vec3 n;
    if ((lf & 0x40000000u) != 0u) {
        uint q = d & 3u;
        n = vec3((q == 0u || q == 3u) ? 0.70710678 : -0.70710678, 0.0, q < 2u ? 0.70710678 : -0.70710678);
    } else {
        float side = 1.0 - 2.0 * float(d & 1u);
        uint axis = d >> 1u;
        n = vec3(axis == 0u ? side : 0.0, axis == 1u ? side : 0.0, axis >= 2u ? side : 0.0);
    }
    if (shaped && d == 2u) n = normalize(vec3(rise[cv] - rise[2u + cv], 1.0, rise[cu * 2u] - rise[cu * 2u + 1u]));

    uint shift = corner * 4u;
    float sky = float((aSkyBlk >> shift) & 15u) * (1.0 / 15.0);
    float blk = float((aSkyBlk >> (16u + shift)) & 15u) * (1.0 / 15.0);
    float ao = 0.48 + float((aAoTint >> (corner * 2u)) & 3u) * (0.52 / 3.0);
    float skyLin = sky * (0.45 + 0.55 * sky);
    float skySun = clamp(skyLin * 1.428571 - 0.25714278, 0.0, 1.0);

    vec3 light = ((uAmbDown + uAmbRise * (n.y * 0.5 + 0.5)) * (uAmbBase.a + (1.0 - uAmbBase.a) * skyLin) + uAmbBase.rgb) * ao
               + uBlockLight * (blk * blk * (1.0 - uBlockDay * skyLin));
    uint texFlags = (lf >> 16u) & 0xFFu;
    if ((texFlags & 4u) != 0u) light += vec3(uGlow);
#ifdef WITH_PBR
    // The pixels have their own normals, so the angle to the sun is left to them
    float sun = skySun;
    vN = n;
    vT = abs(n.y) > 0.5 ? vec3(1.0, 0.0, 0.0) : vec3(n.z, 0.0, -n.x);
#else
    float sun = skySun * max(dot(n, uSunDir), 0.0);
#endif

#ifdef WITH_DYN
    for (int i = 1; i < 4; ++i) {
        vec3 ld = uDynLightPosR[i].xyz - pos;
        float att = max(0.0, 1.0 - dot(ld, ld) * uDynLightPosR[i].w);
        light += uDynLightCol[i].rgb * (att * att * 0.85 * uDynExp);
    }
#endif

    vec3 toEye = uEyePos - pos;
    float dist2 = dot(toEye, toEye);
    float invDist = inversesqrt(max(dist2, 1e-6));
    float dist = dist2 * invDist;
    float ff = clamp(dist * uFogParams.x + uFogParams.y, 0.0, 1.0);
    ff = ff * ff * (3.0 - 2.0 * ff);
    float m = max(-dot(toEye, uSunDir) * invDist, 0.0);
    m *= m;
    vFogRGBA = vec4(uFogColor + uFogSun * (m * m * m), ff);

    uint layer = lf & 0xFFFFu;
    if ((lf & 0x80000000u) != 0u) {
        for (int i = 0; i < uAnimCount; ++i) {
            if (int(layer) == uAnimRemap[i].x) {
                layer = uint(uAnimRemap[i].y);
                break;
            }
        }
    }
    vUV = !shaped ? aUV0 + aUVSize * c : d == 2u ? c : vec2(c.x, c.y * (1.0 + rise[cu * 2u] - rise[cu * 2u + 1u]));
    vFlags = texFlags;
    vTintLayer = vec4(1.0, 1.0, 1.0, float(layer));
    if ((texFlags & 3u) != 0u) {
        vec3 tint = unpackUnorm4x8(aAoTint).yzw;
        vTintLayer.rgb = tint * tint * uSeasonTint * ((texFlags & 2u) != 0u ? 1.95 : 1.12);
    }

#ifdef WITH_SHADOWS
    vPos = pos;
    vShadowLight = light;
    float fade = 1.0;
    vShadowPos = vec3(0.0);
#ifdef WITH_PBR
    if (sun > 0.001 && uShadowEnabled > 0.5) {
#else
    if (sun > 0.001) {
#endif
        if (uCloudAmt > 0.0) {
            float cw = sin(pos.x * 0.031 + uTime * 0.14) * cos(pos.z * 0.027 + uTime * 0.06)
                     + 0.45 * sin((pos.x + pos.z) * 0.018 - uTime * 0.09);
            sun *= 1.0 - 0.32 * smoothstep(0.15, 0.95, cw) * uCloudAmt;
        }
        fade = clamp((dist - 17.0) * 0.166667, 0.0, 1.0);
        if (fade < 0.999) vShadowPos = (uShadowMat * vec4(pos + n * 0.115, 1.0)).xyz;
    }
    vShFade = fade;
    vSun = sun;
#else
    vTotalLight = light + uSunLight * sun;
#ifdef WITH_DYN
    vPos = pos;
#endif
#endif
    gl_Position = uViewProj * vec4(pos, 1.0);
}
)GLSL";
    return s;
}

std::string build_world_opaque_bal_fs(bool with_dyn, bool direct_tonemap = false) {
    std::string s = "#version 460 core\n";
    if (direct_tonemap) s += "#define DIRECT_TONEMAP 1\n";
    s += R"GLSL(
layout(early_fragment_tests) in;

layout(binding = 0) uniform sampler2DArray uAlbedoArray;
layout(binding = 4) uniform sampler2DShadow uShadowMap;

uniform vec3 uSunLight;
)GLSL";
    if (with_dyn) {
        s += R"GLSL(
uniform int uDynLightCount;
uniform vec4 uDynLightPosR[4];
uniform vec4 uDynLightCol[4];
uniform float uDirectExp;
)GLSL";
    }
    s += R"GLSL(
layout(location = 0) in vec3 vPos;
layout(location = 1) in vec2 vUV;
layout(location = 2) in vec3 vShadowLight;
layout(location = 3) flat in uint vFlags;
layout(location = 4) flat in vec4 vTintLayer;
layout(location = 5) in float vSun;
layout(location = 6) in vec4 vFogRGBA;
layout(location = 7) in float vShFade;
layout(location = 8) in vec3 vShadowPos;

layout(location = 0) out vec4 outColor;
)GLSL";
    if (with_dyn) {
        s += R"GLSL(
vec3 evalDynLight(vec4 posR, vec4 col, vec3 wp) {
    vec3 ld = posR.xyz - wp;
    float att = max(0.0, 1.0 - dot(ld, ld) * posR.w);
    return col.rgb * (att * att);
}
)GLSL";
    }
    s += R"GLSL(
void main() {
    vec4 alb = texture(uAlbedoArray, vec3(vUV, vTintLayer.w));
    if ((vFlags & 2u) != 0u) {
        float lum = dot(alb.rgb, vec3(0.299, 0.587, 0.114));
        alb.rgb = mix(alb.rgb, vec3(lum) * vTintLayer.rgb, clamp(alb.a, 0.0, 1.0));
    } else {
        alb.rgb *= vTintLayer.rgb;
    }
    float shadow = 1.0;
    if (vShFade < 0.999) {
        shadow = mix(texture(uShadowMap, vShadowPos), 1.0, vShFade);
    }
    vec3 totalLight = vShadowLight + uSunLight * (vSun * shadow);
)GLSL";
    if (with_dyn) {
        if (direct_tonemap) {
            s += R"GLSL(
    if (uDynLightCount > 0) {
        totalLight += evalDynLight(uDynLightPosR[0], uDynLightCol[0], vPos) * uDirectExp;
    }
)GLSL";
        } else {
            s += R"GLSL(
    if (uDynLightCount > 0) {
        totalLight += evalDynLight(uDynLightPosR[0], uDynLightCol[0], vPos);
    }
)GLSL";
        }
    }
    s += R"GLSL(
    vec3 lit = mix(alb.rgb * totalLight, vFogRGBA.rgb, vFogRGBA.a);
#ifdef DIRECT_TONEMAP
    vec3 r = inversesqrt(max(lit, vec3(0.0)) + 0.039);
    lit = clamp(0.974046 + r * (0.167320 + r * (-0.317983 + r * (0.084250 - r * 0.006989))), 0.0, 1.0);
#endif
    outColor = vec4(lit, 1.0);
}
)GLSL";
    return s;
}

/// Blocks within reach of the materials: the light of the lean shader, plus normals, roughness and glow from the pack.
/// With `with_dyn` also torches in hands, lava and burning players.
std::string build_world_opaque_pbr_fs(bool direct_tonemap, bool with_dyn) {
    std::string s = "#version 460 core\n";
    if (with_dyn) s += "#define WITH_DYN 1\n";
    if (direct_tonemap) s += "#define DIRECT_TONEMAP 1\n";
    s += R"GLSL(
layout(early_fragment_tests) in;

layout(binding = 0) uniform sampler2DArray uAlbedoArray;
layout(binding = 1) uniform sampler2DArray uNormalArray;
layout(binding = 2) uniform sampler2DArray uSpecArray;
layout(binding = 4) uniform sampler2DShadow uShadowMap;

uniform vec3 uEyePos;
uniform vec3 uSunDir;
uniform vec3 uSunLight;
uniform vec3 uSkyZenith;
uniform vec3 uSkyHorizon;
uniform float uPbrStrength;
uniform float uDynExp;
#ifdef WITH_DYN
uniform int uDynLightCount;
uniform vec4 uDynLightPosR[4];
uniform vec4 uDynLightCol[4];
#endif

layout(location = 0) in vec3 vPos;
layout(location = 1) in vec2 vUV;
layout(location = 2) in vec3 vShadowLight;
layout(location = 3) flat in uint vFlags;
layout(location = 4) flat in vec4 vTintLayer;
layout(location = 5) in float vSun;
layout(location = 6) in vec4 vFogRGBA;
layout(location = 7) in float vShFade;
layout(location = 8) in vec3 vShadowPos;
layout(location = 9) flat in vec3 vN;
layout(location = 10) flat in vec3 vT;

layout(location = 0) out vec4 outColor;

void main() {
    vec3 at = vec3(vUV, vTintLayer.w);
    vec4 alb = texture(uAlbedoArray, at);
    if ((vFlags & 2u) != 0u) {
        float lum = dot(alb.rgb, vec3(0.299, 0.587, 0.114));
        alb.rgb = mix(alb.rgb, vec3(lum) * vTintLayer.rgb, clamp(alb.a, 0.0, 1.0));
    } else {
        alb.rgb *= vTintLayer.rgb;
    }
    float sunVis = vSun;
    if (vShFade < 0.999) sunVis *= mix(texture(uShadowMap, vShadowPos), 1.0, vShFade);

    vec3 blockLight = vShadowLight;
#ifdef WITH_DYN
    for (int i = 0; i < uDynLightCount; ++i) {
        vec3 ld = uDynLightPosR[i].xyz - vPos;
        float att = max(0.0, 1.0 - dot(ld, ld) * uDynLightPosR[i].w);
        blockLight += uDynLightCol[i].rgb * (att * att * uDynExp);
    }
#endif
    vec3 toEye = uEyePos - vPos;
    float dist2 = dot(toEye, toEye);
    vec3 lit;
    if (dist2 < 81.0) {
        float invDist = inversesqrt(max(dist2, 1e-6));
        vec3 V = toEye * invDist;
        vec4 nrmTex = texture(uNormalArray, at);
        vec4 spcTex = texture(uSpecArray, at);
        float nFade = clamp((9.0 - dist2 * invDist) * 0.2, 0.0, 1.0) * uPbrStrength;
        vec2 tn = (nrmTex.rg * 2.0 - 1.0) * nFade;
        vec3 N = normalize(vT * tn.x + cross(vN, vT) * tn.y + vN * sqrt(max(0.08, 1.0 - dot(tn, tn))));
        vec3 light = blockLight * mix(1.0, mix(0.66, 1.0, nrmTex.b), nFade);

        float smoothness = spcTex.r * nFade;
        float roughness = max(0.055, (1.0 - smoothness) * (1.0 - smoothness));
        float isMetal = clamp((spcTex.g - 0.88) * 16.666667, 0.0, 1.0);
        vec3 F0 = mix(vec3(mix(0.035, 0.12, spcTex.g)), alb.rgb, isMetal);
        float sss = clamp((spcTex.b - 0.26) * 2.564103, 0.0, 1.0) * nFade;

        float nl = dot(N, uSunDir), ndl = max(nl, 0.0), nv = dot(N, V);
        float ndh = max(dot(N, normalize(uSunDir + V)), 0.0);
        float f1 = 1.0 - max(nv, 0.02), f2 = f1 * f1, fresnel = f2 * f2 * f1;
        vec3 F = F0 + (1.0 - F0) * fresnel;
        float a2 = roughness * roughness;
        float d = ndh * ndh * (a2 - 1.0) + 1.0;
        vec3 spec = min(F * (a2 / max(d * d, 1e-4) * 0.07 * ndl * sunVis * 0.78125) * uSunLight, vec3(6.0 * uDynExp));
        vec3 kD = (1.0 - isMetal) * (1.0 - F * 0.5);
        float refl = smoothness * smoothness * (0.18 + 0.82 * fresnel) * (0.15 + 0.85 * vSun) * 1.25 * uDynExp;
        float up = 2.0 * nv * N.y - V.y;
        vec3 env = mix(uSkyHorizon, uSkyZenith, clamp(up * 0.8 + 0.2, 0.0, 1.0)) * F * refl;

        float vl = max(0.0, -dot(V, uSunDir));
        float sun = mix(ndl, max(0.0, (nl + 0.45) * 0.689655), sss * 0.65) + vl * vl * vl * sss * 0.55;
        float glow = (vFlags & 4u) != 0u ? 0.0 : spcTex.a * nFade * 3.8 * uDynExp;
        lit = alb.rgb * (kD * (light + uSunLight * (sunVis * sun)) + glow) + spec + env;
    } else {
        lit = alb.rgb * (blockLight + uSunLight * (sunVis * max(dot(vN, uSunDir), 0.0)));
    }
    lit = mix(lit, vFogRGBA.rgb, vFogRGBA.a);
#ifdef DIRECT_TONEMAP
    vec3 r = inversesqrt(max(lit, vec3(0.0)) + 0.039);
    lit = clamp(0.974046 + r * (0.167320 + r * (-0.317983 + r * (0.084250 - r * 0.006989))), 0.0, 1.0);
#endif
    outColor = vec4(lit, 1.0);
}
)GLSL";
    return s;
}

std::string build_world_opaque_pvp_fs(bool direct_tonemap = false, bool with_dyn = false) {
    std::string s = "#version 460 core\n";
    if (direct_tonemap) s += "#define DIRECT_TONEMAP 1\n";
    s += R"GLSL(
layout(early_fragment_tests) in;

layout(binding = 0) uniform sampler2DArray uAlbedoArray;
)GLSL";
    if (with_dyn) {
        s += R"GLSL(
uniform int uDynLightCount;
uniform vec4 uDynLightPosR[4];
uniform vec4 uDynLightCol[4];
uniform float uDirectExp;
)GLSL";
    }
    s += R"GLSL(
layout(location = 0) in vec2 vUV;
layout(location = 1) in vec3 vTotalLight;
layout(location = 2) in vec4 vFogRGBA;
layout(location = 3) flat in vec4 vTintLayer;
layout(location = 4) flat in uint vFlags;
)GLSL";
    if (with_dyn) {
        s += "layout(location = 5) in vec3 vPos;\n";
        s += R"GLSL(
vec3 evalDynLight(vec4 posR, vec4 col, vec3 wp) {
    vec3 ld = posR.xyz - wp;
    float att = max(0.0, 1.0 - dot(ld, ld) * posR.w);
    return col.rgb * (att * att);
}
)GLSL";
    }
    s += R"GLSL(
layout(location = 0) out vec4 outColor;

void main() {
    vec4 alb = texture(uAlbedoArray, vec3(vUV, vTintLayer.w));
    if ((vFlags & 2u) != 0u) {
        float lum = dot(alb.rgb, vec3(0.299, 0.587, 0.114));
        alb.rgb = mix(alb.rgb, vec3(lum) * vTintLayer.rgb, clamp(alb.a, 0.0, 1.0));
    } else {
        alb.rgb *= vTintLayer.rgb;
    }
    vec3 totalLight = vTotalLight;
)GLSL";
    if (with_dyn) {
        if (direct_tonemap) {
            s += R"GLSL(
    if (uDynLightCount > 0) {
        totalLight += evalDynLight(uDynLightPosR[0], uDynLightCol[0], vPos) * uDirectExp;
    }
)GLSL";
        } else {
            s += R"GLSL(
    if (uDynLightCount > 0) {
        totalLight += evalDynLight(uDynLightPosR[0], uDynLightCol[0], vPos);
    }
)GLSL";
        }
    }
    s += R"GLSL(
    vec3 lit = mix(alb.rgb * totalLight, vFogRGBA.rgb, vFogRGBA.a);
#ifdef DIRECT_TONEMAP
    vec3 r = inversesqrt(max(lit, vec3(0.0)) + 0.039);
    lit = clamp(0.974046 + r * (0.167320 + r * (-0.317983 + r * (0.084250 - r * 0.006989))), 0.0, 1.0);
#endif
    outColor = vec4(lit, 1.0);
}
)GLSL";
    return s;
}

// ---- Cutout Foliage & Alpha-Masked Shader (VS-lit, watertight stacked cross sway, optional shadows, DIRECT_TONEMAP) ----
std::string build_world_cutout_vs(bool direct_tonemap, bool with_shadows = true) {
    std::string s = "#version 460 core\n";
    if (direct_tonemap) s += "#define DIRECT_TONEMAP 1\n";
    if (with_shadows) s += "#define WITH_SHADOWS 1\n";
    s += R"GLSL(
layout(location = 0) in uvec4 aQ0;
layout(location = 1) in uvec4 aQ1;
layout(location = 2) in uvec4 aQ2;
layout(location = 3) in uvec4 aQ3;
#define aP0 uintBitsToFloat(aQ0.xyz)
#define aLayerFlags aQ0.w
#define aDU uintBitsToFloat(aQ1.xyz)
#define aSkyBlk aQ1.w
#define aDV uintBitsToFloat(aQ2.xyz)
#define aAoTint aQ2.w
#define aUV0 uintBitsToFloat(aQ3.xy)
#define aUVSize uintBitsToFloat(aQ3.zw)

uniform mat4 uViewProj;
#ifdef WITH_SHADOWS
uniform mat4 uLightVP;
#endif
uniform vec3 uEyePos;
uniform vec3 uSunDir;
uniform vec3 uSunColor;
uniform vec3 uSkyZenith;
uniform vec3 uSkyHorizon;
uniform vec3 uGroundBounce;
layout(location = 30) uniform vec3 uMinLight = vec3(0.014, 0.018, 0.028);
uniform vec2 uFogParams;
uniform float uUnderwater;
uniform float uTime;
uniform float uTorchFlicker;
uniform float uWetness;
uniform float uChunkFade;
uniform float uDayFactor;
uniform int uDynLightCount;
uniform vec4 uDynLightPosR[4];
uniform vec4 uDynLightCol[4];
uniform int uAnimCount;
uniform ivec2 uAnimRemap[16];
uniform vec2 uWindVec;
uniform vec3 uPlayerPos;
uniform vec3 uSeasonTint;
#ifdef DIRECT_TONEMAP
uniform float uDirectExp;
#endif

layout(location = 0) out vec3 vUVLayer;
#ifdef WITH_SHADOWS
layout(location = 1) out vec3 vShadowLight;
layout(location = 2) out vec3 vLightDelta;
layout(location = 3) out vec4 vFogRGBA;
layout(location = 4) flat out uint vFlags;
layout(location = 5) flat out vec3 vTintLin;
layout(location = 6) out float vShFade;
layout(location = 7) out vec3 vShadowPos;
#else
layout(location = 1) out vec3 vTotalLight;
layout(location = 2) out vec4 vFogRGBA;
layout(location = 3) flat out uint vFlags;
layout(location = 4) flat out vec3 vTintLin;
#endif

vec3 evalCutoutDyn(vec4 posR, vec4 col, vec3 wp) {
    vec3 ld = posR.xyz - wp;
    float att = max(0.0, 1.0 - dot(ld, ld) * posR.w);
    return col.rgb * (att * att * 0.72);
}

const vec3 kFaceN[6] = vec3[6](
    vec3( 1.0, 0.0, 0.0), vec3(-1.0, 0.0, 0.0),
    vec3( 0.0, 1.0, 0.0), vec3( 0.0,-1.0, 0.0),
    vec3( 0.0, 0.0, 1.0), vec3( 0.0, 0.0,-1.0));
const vec2 kCorner[8] = vec2[8](
    vec2(0.0, 0.0), vec2(0.0, 1.0), vec2(1.0, 0.0), vec2(1.0, 1.0),
    vec2(1.0, 0.0), vec2(0.0, 0.0), vec2(1.0, 1.0), vec2(0.0, 1.0));
const int kCIdx[8] = int[8](0, 1, 2, 3, 2, 0, 3, 1);

void main() {
    uint aoFlip = (aLayerFlags >> 27u) & 1u;
    uint isCross = (aLayerFlags >> 28u) & 1u;
    uint texFlags = (aLayerFlags >> 16u) & 0xFFu;
    uint dirBits = (aLayerFlags >> 24u) & 7u;
    uint face = min(dirBits, 5u);
    uint stackH = (isCross != 0u) ? dirBits : 0u;

    uint ci = (aoFlip << 2u) | uint(gl_VertexID);
    vec2 c = kCorner[ci];
    int cornerIdx = kCIdx[ci];

    vec3 pos = aP0 + aDU * c.x + aDV * c.y;
    pos.y -= (1.0 - uChunkFade) * 0.55;

    float hRoot = float(stackH) + (1.0 - c.y);
    float rootY = pos.y - hRoot;
    bool isSway = (texFlags & 8u) != 0u;

    if (isSway) {
        float windMul = 1.0 + uWetness * 0.9;
        if (isCross != 0u) {
            float phase = pos.x * 0.43 + pos.z * 0.37 + rootY * 0.21;
            float sway = (sin(uTime * 1.9 + phase) * 0.045 + sin(uTime * 3.7 + phase * 1.7) * 0.015) * windMul;
            float swayMask = hRoot / (1.0 + 0.35 * hRoot);
            pos.x += sway * swayMask * 1.55 * uWindVec.x;
            pos.z += sway * swayMask * 1.55 * uWindVec.y;
            vec2 pd = pos.xz - uPlayerPos.xz;
            float dy = abs(rootY - uPlayerPos.y);
            float pd2 = dot(pd, pd);
            if (pd2 < 1.44 && dy < 1.6 && pd2 > 1e-4) {
                float push = (1.0 - sqrt(pd2) * 0.833333) * min(hRoot, 1.5) * 0.28;
                pos.xz += normalize(pd) * push;
            }
        } else {
            float phase = pos.x * 0.43 + pos.z * 0.37 + pos.y * 0.21;
            float sway = (sin(uTime * 1.9 + phase) * 0.045 + sin(uTime * 3.7 + phase * 1.7) * 0.015) * windMul;
            pos.x += sway * 0.30 * uWindVec.x;
            pos.y += cos(uTime * 2.3 + phase) * 0.012 * windMul;
            pos.z += sway * 0.30 * uWindVec.y;
        }
    }

    uint shift = uint(cornerIdx) * 4u;
    float sky = float((aSkyBlk >> shift) & 0xFu);
    float blk = float((aSkyBlk >> (16u + shift)) & 0xFu);
    float ao = mix(0.48, 1.0, float((aAoTint >> (uint(cornerIdx) * 2u)) & 0x3u) / 3.0);
    if (isCross != 0u) ao *= mix(0.68, 0.96, clamp(hRoot, 0.0, 1.0));
    float skyN = clamp(sky / 15.0, 0.0, 1.0);
    float blkN = clamp(blk / 15.0, 0.0, 1.0);
    float skyLin = skyN * (0.45 + 0.55 * skyN);
    float blkLin = blkN * blkN * (1.0 - 0.75 * uDayFactor * skyLin);  // torches barely show in daylight

    vec3 norm = (isCross != 0u) ? vec3(0.0, 1.0, 0.0) : kFaceN[face];
    float hemi = norm.y * 0.5 + 0.5;
    vec3 coolTint = mix(vec3(1.0), vec3(0.92, 0.96, 1.08), uDayFactor * 0.55);
    vec3 skyAmb = mix(uGroundBounce * 1.05, (uSkyZenith * 0.46 + uSkyHorizon * 0.48) * coolTint, 0.25 + 0.75 * hemi);
    vec3 ambient = (skyAmb * (0.09 + 0.91 * skyLin) + uMinLight) * ao;
    vec3 blockCol = vec3(1.0, 0.56, 0.22) * (blkLin * uTorchFlicker * 3.1);
    vec3 dynAdd = vec3(0.0);
    if (uDynLightCount > 0) {
        dynAdd += evalCutoutDyn(uDynLightPosR[0], uDynLightCol[0], pos);
        if (uDynLightCount > 1) {
            dynAdd += evalCutoutDyn(uDynLightPosR[1], uDynLightCol[1], pos);
            if (uDynLightCount > 2) {
                dynAdd += evalCutoutDyn(uDynLightPosR[2], uDynLightCol[2], pos);
                if (uDynLightCount > 3) {
                    dynAdd += evalCutoutDyn(uDynLightPosR[3], uDynLightCol[3], pos);
                }
            }
        }
    }

    vec3 toEye = uEyePos - pos;
    float dist2 = dot(toEye, toEye);
    float invDist = inversesqrt(max(dist2, 1e-6));
    float dist = dist2 * invDist;
    vec3 V = toEye * invDist;
    float sunVis = clamp((skyLin - 0.18) * 1.428571, 0.0, 1.0);
    float vl = max(0.0, dot(V, -uSunDir));
    float sunTerm;
    if (isCross != 0u) {
        float ndl = max(dot(norm, uSunDir), 0.0);
        sunTerm = ndl * 1.05 + (isSway ? (vl * vl * vl * 0.12) : 0.0);
    } else {
        float wrapNdl = max(0.0, (abs(dot(norm, uSunDir)) * 0.85 + 0.30) * 0.769);
        sunTerm = wrapNdl * 1.05 + (isSway ? (vl * vl * vl * 0.18) : 0.0);
    }

    vec3 shLight = ambient + blockCol + dynAdd;
    vec3 lDelta = uSunColor * (sunVis * sunTerm);
    float ff = 0.0;
    vec3 fogCol = uSkyHorizon;
    if (uUnderwater > 0.5) {
        fogCol = vec3(0.04, 0.22, 0.36);
        ff = clamp(dist * 0.042, 0.0, 0.92);
    } else if (uFogParams.x > 0.0) {
        ff = clamp(dist * uFogParams.x + uFogParams.y, 0.0, 1.0);
        ff = ff * ff * (3.0 - 2.0 * ff);
        float m1 = max(dot(-V, uSunDir), 0.0);
        float m2 = m1 * m1;
        fogCol = mix(uSkyHorizon, uSunColor * 0.95, m2 * m2 * m2 * 0.28);
    }
#ifdef DIRECT_TONEMAP
    shLight *= uDirectExp;
    lDelta *= uDirectExp;
    fogCol *= uDirectExp;
#endif

    uint baseLayer = aLayerFlags & 0xFFFFu;
    if ((aLayerFlags & 0x80000000u) != 0u) {
        for (int i = 0; i < uAnimCount; ++i) {
            if (int(baseLayer) == uAnimRemap[i].x) {
                baseLayer = uint(uAnimRemap[i].y);
                break;
            }
        }
    }
    bool clampTile = (isCross != 0u);

    vUVLayer = vec3(aUV0 + aUVSize * c, float(baseLayer));
    vFogRGBA = vec4(fogCol, ff);
    vFlags = texFlags | (clampTile ? 256u : 0u);
    vec3 tint = vec3(
        float((aAoTint >> 8u) & 0xFFu),
        float((aAoTint >> 16u) & 0xFFu),
        float((aAoTint >> 24u) & 0xFFu)) / 255.0;
    vec3 tlin = tint * tint;
    if ((texFlags & 1u) != 0u) {
        float bmul = (isCross != 0u) ? 1.0 : 1.12;
        vTintLin = tlin * uSeasonTint * bmul;
    } else {
        vTintLin = vec3(1.0);
    }
#ifdef WITH_SHADOWS
    vShadowLight = shLight;
    vLightDelta = lDelta;
    float shFade = (sunVis > 0.02) ? clamp((dist - 17.0) * 0.166667, 0.0, 1.0) : 1.0;
    vShFade = shFade;
    if (shFade < 0.999) {
        vec4 sc = uLightVP * vec4(pos + vec3(0.0, 0.14, 0.0), 1.0);
        vShadowPos = vec3(sc.xy * 0.5 + 0.5, sc.z);
    } else {
        vShadowPos = vec3(0.0);
    }
#else
    vTotalLight = shLight + lDelta;
#endif

    gl_Position = uViewProj * vec4(pos, 1.0);
}
)GLSL";
    return s;
}

std::string build_world_cutout_fs(bool direct_tonemap, bool with_shadows = true) {
    std::string s = "#version 460 core\n";
    if (direct_tonemap) s += "#define DIRECT_TONEMAP 1\n";
    if (with_shadows) s += "#define WITH_SHADOWS 1\n";
    s += R"GLSL(
layout(binding = 0) uniform sampler2DArray uAlbedoArray;
#ifdef WITH_SHADOWS
layout(binding = 4) uniform sampler2DShadow uShadowMap;
uniform float uShadowEnabled;
#endif

layout(location = 0) in vec3 vUVLayer;
#ifdef WITH_SHADOWS
layout(location = 1) in vec3 vShadowLight;
layout(location = 2) in vec3 vLightDelta;
layout(location = 3) in vec4 vFogRGBA;
layout(location = 4) flat in uint vFlags;
layout(location = 5) flat in vec3 vTintLin;
layout(location = 6) in float vShFade;
layout(location = 7) in vec3 vShadowPos;
#else
layout(location = 1) in vec3 vTotalLight;
layout(location = 2) in vec4 vFogRGBA;
layout(location = 3) flat in uint vFlags;
layout(location = 4) flat in vec3 vTintLin;
#endif

layout(location = 0) out vec4 outColor;

void main() {
    vec3 uvL = vUVLayer;
    if ((vFlags & 256u) != 0u) {
        vec2 fw = max(abs(dFdx(uvL.xy)), abs(dFdy(uvL.xy)));
        vec2 margin = clamp(fw * 0.65, vec2(0.014), vec2(0.12));
        uvL.xy = clamp(uvL.xy, margin, vec2(1.0) - margin);
    }
    vec4 alb = texture(uAlbedoArray, uvL);
    if (alb.a < 0.42) discard;

    bool isEmissiveFlag = (vFlags & 4u) != 0u;
    bool isSway = (vFlags & 8u) != 0u;

    alb.rgb *= vTintLin;
    if ((vFlags & 1u) == 0u && !isEmissiveFlag && isSway) {
        if (dot(alb.rgb, vec3(0.299, 0.587, 0.114)) < 0.06) {
            alb.rgb = alb.rgb * 1.45 + vec3(0.025, 0.014, 0.010);
        }
    }

#ifdef WITH_SHADOWS
    float shadow = 1.0;
    if (uShadowEnabled > 0.5 && vShFade < 0.999) {
        shadow = mix(texture(uShadowMap, vShadowPos), 1.0, vShFade);
    }
    vec3 lit = alb.rgb * (vShadowLight + vLightDelta * shadow);
#else
    vec3 lit = alb.rgb * vTotalLight;
#endif
    if (isEmissiveFlag) {
        lit += alb.rgb * (0.85 * 3.8);
    }
    lit = mix(lit, vFogRGBA.rgb, vFogRGBA.a);

#ifdef DIRECT_TONEMAP
    vec3 r = inversesqrt(max(lit, vec3(0.0)) + 0.039);
    lit = clamp(0.974046 + r * (0.167320 + r * (-0.317983 + r * (0.084250 - r * 0.006989))), 0.0, 1.0);
#endif

    outColor = vec4(lit, 1.0);
}
)GLSL";
    return s;
}

// ---- Translucent Water (Beer-Lambert depth + shoreline foam + rushing waterfall) & Connected Glass ----
const char* kWorldTranslucentVS = R"GLSL(#version 460 core
layout(location = 0) in uvec4 aQ0;
layout(location = 1) in uvec4 aQ1;
layout(location = 2) in uvec4 aQ2;
layout(location = 3) in uvec4 aQ3;
#define aP0 uintBitsToFloat(aQ0.xyz)
#define aLayerFlags aQ0.w
#define aDU uintBitsToFloat(aQ1.xyz)
#define aSkyBlk aQ1.w
#define aDV uintBitsToFloat(aQ2.xyz)
#define aAoTint aQ2.w
#define aUV0 uintBitsToFloat(aQ3.xy)
#define aUVSize uintBitsToFloat(aQ3.zw)

uniform mat4 uViewProj;
uniform vec3 uEyePos;
uniform vec3 uSunDir;
uniform vec3 uSunColor;
uniform vec3 uSkyZenith;
uniform vec3 uSkyHorizon;
uniform vec3 uGroundBounce;
layout(location = 30) uniform vec3 uMinLight = vec3(0.014, 0.018, 0.028);
uniform vec2 uFogParams;
uniform float uTime;
uniform float uTorchFlicker;
uniform int uAnimCount;
uniform ivec2 uAnimRemap[16];

layout(location = 0) out vec3 vPos;
layout(location = 1) out vec3 vUVLayer;
layout(location = 2) out vec3 vAmb;
layout(location = 3) flat out vec3 vN;
layout(location = 4) flat out uint vFlags;
layout(location = 5) flat out vec3 vTintLin;
layout(location = 6) out vec2 vBlkSun;
layout(location = 7) out float vWaterDepth;
layout(location = 8) out vec4 vFogRGBA;

const vec3 kFaceN[6] = vec3[6](
    vec3( 1.0, 0.0, 0.0), vec3(-1.0, 0.0, 0.0),
    vec3( 0.0, 1.0, 0.0), vec3( 0.0,-1.0, 0.0),
    vec3( 0.0, 0.0, 1.0), vec3( 0.0, 0.0,-1.0));
const vec2 kCorner[8] = vec2[8](
    vec2(0.0, 0.0), vec2(0.0, 1.0), vec2(1.0, 0.0), vec2(1.0, 1.0),
    vec2(1.0, 0.0), vec2(0.0, 0.0), vec2(1.0, 1.0), vec2(0.0, 1.0));
const int kCIdx[8] = int[8](0, 1, 2, 3, 2, 0, 3, 1);

void main() {
    uint aoFlip = (aLayerFlags >> 27u) & 1u;
    uint isWaterTop = (aLayerFlags >> 29u) & 1u;
    uint texFlags = (aLayerFlags >> 16u) & 0xFFu;
    uint face = min((aLayerFlags >> 24u) & 7u, 5u);

    uint ci = (aoFlip << 2u) | uint(gl_VertexID);
    vec2 c = kCorner[ci];
    int cornerIdx = kCIdx[ci];

    vec3 pos = aP0 + aDU * c.x + aDV * c.y;
    if (isWaterTop != 0u) {
        pos.y += sin(pos.x * 0.41 + pos.z * 0.29 + uTime * 1.15) * 0.011 +
                 sin(pos.x * -0.23 + pos.z * 0.53 - uTime * 0.85) * 0.007;
    }

    uint shift = uint(cornerIdx) * 4u;
    float sky = float((aSkyBlk >> shift) & 0xFu);
    float blk = float((aSkyBlk >> (16u + shift)) & 0xFu);
    float ao = mix(0.48, 1.0, float((aAoTint >> (uint(cornerIdx) * 2u)) & 0x3u) / 3.0);
    float skyN = clamp(sky / 15.0, 0.0, 1.0);
    float blkN = clamp(blk / 15.0, 0.0, 1.0);
    float skyLin = skyN * (0.45 + 0.55 * skyN);
    float blkLin = blkN * blkN;

    vec3 norm = kFaceN[face];
    float hemi = norm.y * 0.5 + 0.5;
    vec3 skyAmb = mix(uGroundBounce * 1.05, uSkyZenith * 0.46 + uSkyHorizon * 0.48, 0.25 + 0.75 * hemi);

    uint baseLayer = aLayerFlags & 0xFFFFu;
    if ((aLayerFlags & 0x80000000u) != 0u) {
        for (int i = 0; i < uAnimCount; ++i) {
            if (int(baseLayer) == uAnimRemap[i].x) {
                baseLayer = uint(uAnimRemap[i].y);
                break;
            }
        }
    }
    vPos = pos;
    vUVLayer = vec3(aUV0 + aUVSize * c, float(baseLayer));
    vAmb = (skyAmb * (0.09 + 0.91 * skyLin) + uMinLight) * ao;
    vBlkSun = vec2(blkLin * uTorchFlicker * 3.1, clamp((skyLin - 0.18) * 1.428571, 0.0, 1.0));
    vWaterDepth = mix(mix(aUV0.x, aUV0.y, c.y), mix(aUVSize.x, aUVSize.y, c.y), c.x);
    vN = norm;
    vFlags = texFlags;
    vec3 tint = vec3(
        float((aAoTint >> 8u) & 0xFFu),
        float((aAoTint >> 16u) & 0xFFu),
        float((aAoTint >> 24u) & 0xFFu)) / 255.0;
    vTintLin = tint * tint;
    float ff = 0.0;
    vec3 fogCol = uSkyHorizon;
    if (uFogParams.x > 0.0) {
        vec3 toEye = uEyePos - pos;
        float dist2 = dot(toEye, toEye);
        float invDist = inversesqrt(max(dist2, 1e-6));
        float dist = dist2 * invDist;
        ff = clamp(dist * uFogParams.x + uFogParams.y, 0.0, 1.0);
        ff = ff * ff * (3.0 - 2.0 * ff);
        float m1 = max(dot(-(toEye * invDist), uSunDir), 0.0);
        float m2 = m1 * m1;
        fogCol = mix(uSkyHorizon, uSunColor * 0.95, m2 * m2 * m2 * 0.28);
    }
    vFogRGBA = vec4(fogCol, ff);

    gl_Position = uViewProj * vec4(pos, 1.0);
}
)GLSL";

std::string build_world_translucent_fs(bool direct_tonemap) {
    std::string s = "#version 460 core\n";
    if (direct_tonemap) s += "#define DIRECT_TONEMAP 1\n";
    s += R"GLSL(
layout(early_fragment_tests) in;

layout(binding = 0) uniform sampler2DArray uAlbedoArray;
layout(binding = 3) uniform sampler2D uWaveTex;

uniform vec3 uEyePos;
uniform vec3 uSunDir;
uniform vec3 uSunColor;
uniform vec3 uSkyZenith;
uniform vec3 uSkyHorizon;
uniform float uTime;
uniform vec2 uWaveCS;
#ifdef DIRECT_TONEMAP
uniform float uDirectExp;
#endif

layout(location = 0) in vec3 vPos;
layout(location = 1) in vec3 vUVLayer;
layout(location = 2) in vec3 vAmb;
layout(location = 3) flat in vec3 vN;
layout(location = 4) flat in uint vFlags;
layout(location = 5) flat in vec3 vTintLin;
layout(location = 6) in vec2 vBlkSun;
layout(location = 7) in float vWaterDepth;
layout(location = 8) in vec4 vFogRGBA;

layout(location = 0) out vec4 outColor;

void main() {
    bool isWater = (vFlags & 16u) != 0u;
    vec3 toEye = uEyePos - vPos;
    float dist2 = dot(toEye, toEye);
    float invDist = inversesqrt(max(dist2, 1e-6));
    float dist = dist2 * invDist;
    vec3 V = toEye * invDist;

    vec3 blockCol = vec3(1.0, 0.56, 0.22) * vBlkSun.x;
    float sunVis = vBlkSun.y;
    vec3 lit;
    float outAlpha;
    if (isWater) {
        // Unified single texture(uWaveTex) fetch for both horizontal water & vertical waterfall cascade!
        bool isVert = abs(vN.y) < 0.5;
        vec2 wUV = isVert
            ? vec2((vPos.x + vPos.z) * 0.22, vPos.y * 0.14 + uTime * (0.02 + 0.40 * vWaterDepth))
            : (vPos.xz * 0.105 + vec2(uTime * 0.015, uTime * 0.009));
        vec4 wRaw = texture(uWaveTex, wUV);
        if (isVert) {
            float rush = 0.15 + 0.85 * vWaterDepth;
            float streaks = smoothstep(0.30, 0.78, wRaw.r * 0.6 + wRaw.b * 0.4) * rush;
            float foamRim = smoothstep(0.56, 0.90, wRaw.g) * rush;
            vec3 waterCol = mix(vec3(0.10, 0.34, 0.58), vec3(0.92, 0.97, 1.0), streaks * 0.68 + foamRim * 0.30);
            lit = waterCol * (vAmb + uSunColor * sunVis * 0.45 + blockCol * 0.35);
            outAlpha = mix(0.68, 0.92, streaks);
        } else {
            vec4 w = wRaw * 2.0 - 1.0;
            float damp = clamp(1.0 - dist * 0.014, 0.16, 1.0);
            vec2 rg = (w.rg * uWaveCS.x + w.ba * uWaveCS.y) * (0.20 * damp);
            vec3 N = normalize(vN + vec3(rg.x, 0.0, rg.y));

            float wd = max(0.0, vWaterDepth);
            vec3 absorb = 1.0 / (1.0 + wd * vec3(0.62, 0.24, 0.10));
            float foam = smoothstep(0.62, 0.06, wd) * smoothstep(-0.08, 0.55, w.r * 0.55 + 0.52);

            float ndl = max(dot(N, uSunDir), 0.0);
            float f1 = 1.0 - max(dot(N, V), 0.02);
            float f2 = f1 * f1;
            vec3 R = reflect(-V, N);
            vec3 tintAbs = mix(vec3(0.008, 0.070, 0.17), vec3(0.030, 0.235, 0.36), absorb.g);
            vec3 deepWater = tintAbs * (vAmb * 1.65 + uSunColor * sunVis * 0.28 + blockCol * 0.22);
            vec3 baseWater = deepWater * (0.92 + 0.16 * w.r) + vTintLin * ((vAmb + uSunColor * (sunVis * ndl * 0.50)) * 0.14);
            float wFres = clamp(0.06 + 0.80 * (f2 * f2), 0.06, 0.84);
            vec3 reflCol = mix(uSkyHorizon * 0.92, uSkyZenith * 1.12, clamp(R.y * 1.2, 0.0, 1.0));
            vec3 H = normalize(uSunDir + V);
            float ndh = max(dot(N, H), 0.0);
            float d = ndh * ndh * (0.013225 - 1.0) + 1.0;
            float sunGlint = (0.00291 / max(d * d, 1e-4)) * ndl * sunVis;
            lit = mix(baseWater, reflCol, wFres) + uSunColor * min(sunGlint, 1.8) + blockCol * 0.10;
            lit = mix(lit, vec3(0.92, 0.96, 1.0) * (vAmb * 1.1 + uSunColor * sunVis * 0.45), foam * 0.74);
            outAlpha = clamp(mix(0.44, 0.92, clamp(1.0 - absorb.b + wFres * 0.52, 0.0, 1.0)) + foam * 0.36, 0.0, 0.94);
        }
    } else {
        vec4 alb = texture(uAlbedoArray, vUVLayer);
        float ndl = max(dot(vN, uSunDir), 0.0);
        float f1 = 1.0 - max(dot(vN, V), 0.02);
        float f2 = f1 * f1;
        vec3 R = reflect(-V, vN);
        vec3 envSky = mix(uSkyHorizon, uSkyZenith, clamp(R.y * 0.8 + 0.2, 0.0, 1.0));
        // The texture decides what is see-through: frames and frost stay solid, clear panes show only the sky's reflection
        float refl = (0.02 + 0.32 * (f2 * f2 * f1)) * sunVis;
        // Colors this pale wash out under the sun, so they get a little more color and a little less light
        alb.rgb = max(mix(vec3(dot(alb.rgb, vec3(0.2126, 0.7152, 0.0722))), alb.rgb, 1.45), vec3(0.0));
        float a = clamp(alb.a * 1.08, 0.0, 1.0);
        vec3 body = alb.rgb * (vAmb + uSunColor * (sunVis * (ndl * 0.42 + 0.10)) + blockCol);
        outAlpha = 1.0 - (1.0 - a) * (1.0 - refl);
        lit = (body * (a * (1.0 - refl)) + envSky * 0.9 * refl) / max(outAlpha, 1e-3);
    }

    lit = mix(lit, vFogRGBA.rgb, vFogRGBA.a);

#ifdef DIRECT_TONEMAP
    vec3 r = inversesqrt(max(lit * uDirectExp, vec3(0.0)) + 0.039);
    lit = clamp(0.974046 + r * (0.167320 + r * (-0.317983 + r * (0.084250 - r * 0.006989))), 0.0, 1.0);
#endif

    outColor = vec4(lit, outAlpha);
}
)GLSL";
    return s;
}

// ---- Octahedral Baked Sky Dome (Luxium sky_bake technique — 6-12x faster sky!) ----
const char* kSkyBakeVS = R"GLSL(#version 460 core
layout(location = 0) out vec2 vUV;
void main() {
    vec2 p = vec2((gl_VertexID == 1) ? 3.0 : -1.0,
                  (gl_VertexID == 2) ? 3.0 : -1.0);
    vUV = p * 0.5 + 0.5;
    gl_Position = vec4(p, 0.0, 1.0);
}
)GLSL";

constexpr GLint kSkyBakeSize = 512;

const char* kSkyBakeFS = R"GLSL(#version 460 core
layout(binding = 3) uniform sampler2D uCloudTex;

uniform vec3 uSunDir;
uniform vec3 uSkyZenith;
uniform vec3 uSkyHorizon;
uniform float uTime;
uniform float uDayFactor;
uniform float uCloudsEnabled;
uniform float uWetness;
uniform int uDimension;
uniform float uUnderwater;
uniform float uInLava;

layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;

vec3 octDecode(vec2 uv) {
    vec2 f = uv * 2.0 - 1.0;
    vec3 n = vec3(f.x, 1.0 - abs(f.x) - abs(f.y), f.y);
    if (n.y < 0.0) {
        vec2 s = vec2(n.x >= 0.0 ? 1.0 : -1.0, n.z >= 0.0 ? 1.0 : -1.0);
        n.xz = (1.0 - abs(n.zx)) * s;
    }
    return normalize(n);
}

void main() {
    vec3 dir = octDecode(vUV);
    if (uInLava > 0.5) { outColor = vec4(0.75, 0.20, 0.03, 1.0); return; }
    if (uUnderwater > 0.5) {
        outColor = vec4(mix(vec3(0.02, 0.14, 0.25), vec3(0.08, 0.34, 0.50), clamp(dir.y * 0.5 + 0.5, 0.0, 1.0)), 1.0);
        return;
    }
    if (uDimension == -1) {
        outColor = vec4(mix(vec3(0.28, 0.04, 0.02), vec3(0.09, 0.015, 0.015), abs(dir.y)), 1.0);
        return;
    }
    if (uDimension == 1) {
        float dy = dir.y - 0.15 * sin(dir.x * 3.0);
        float band = exp(-(dy * dy) * 14.0);
        float eRib = sin(dir.x * 5.2 + dir.z * 3.8 + uTime * 0.35) * 0.5 + 0.5;
        float eCurt = smoothstep(0.05, 0.28, dir.y) * smoothstep(0.85, 0.30, dir.y) * smoothstep(0.35, 0.92, eRib);
        vec3 eAurora = mix(vec3(0.42, 0.16, 0.85), vec3(0.12, 0.62, 0.72), clamp(dir.y * 1.3, 0.0, 1.0));
        vec3 eCol = vec3(0.03, 0.01, 0.06) + vec3(0.16, 0.07, 0.28) * band * (0.5 + 0.5 * sin(dir.x * 5.0 + dir.z * 4.0)) + eAurora * (eCurt * 0.34);
        outColor = vec4(eCol, 1.0);
        return;
    }

    vec3 L = uSunDir;
    float elev = clamp(dir.y, -0.2, 1.0);
    vec3 col = mix(uSkyHorizon, uSkyZenith, sqrt(clamp(elev, 0.0, 1.0)));

    float mH = 0.032 + 0.018 * sin(dir.x * 7.0 + dir.z * 5.0) + 0.011 * cos(dir.x * 17.0 - dir.z * 13.0);
    float mMask = (1.0 - smoothstep(mH - 0.008, mH + 0.008, dir.y)) * smoothstep(-0.02, 0.0, dir.y);
    vec3 mCol = mix(uSkyHorizon * 0.72, uSkyZenith * 0.45 + uSkyHorizon * 0.35, 0.45);
    col = mix(col, mCol, mMask * 0.55);

    float sunDot = max(dot(dir, L), 0.0);
    float s2 = sunDot * sunDot;
    float s3 = s2 * sunDot;
    float s4 = s2 * s2;
    float s5 = s2 * s3;
    float s8 = s4 * s4;
    float s16 = s8 * s8;
    float s32 = s16 * s16;

    float sunClear = 1.0 - uWetness * 0.90;
    float sunsetWarm = smoothstep(0.6, 0.0, abs(L.y)) * (1.0 - smoothstep(0.0, 0.45, elev));
    col += vec3(1.0, 0.46, 0.16) * (s3 * 0.65 * (0.35 + sunsetWarm) * sunClear);
    col += vec3(1.0, 0.85, 0.65) * (s32 * 0.85 * uDayFactor * sunClear);

    if (uDayFactor > 0.1 && sunDot > 0.25 && dir.y > -0.05 && sunClear > 0.2) {
        float shaft = 0.55 + 0.30 * sin((dir.x * 11.0 - dir.z * 9.0) + uTime * 0.20)
                           + 0.15 * cos((dir.x * 21.0 + dir.z * 17.0) - uTime * 0.12);
        col += vec3(1.0, 0.78, 0.46) * (shaft * s4 * 0.16 * (0.28 + sunsetWarm) * sunClear);
    }

    float night = clamp(1.0 - uDayFactor * 1.4, 0.0, 1.0);
    if (night > 0.01 && dir.y > 0.0) {
        float mwDist = abs(dir.x * 0.55 + dir.z * 0.65 - dir.y * 0.52);
        float mw = smoothstep(0.42, 0.0, mwDist) * smoothstep(0.02, 0.22, dir.y);
        col += vec3(0.055, 0.068, 0.13) * mw * night;
        if (dir.y > 0.12) {
            vec2 aUV = vec2(dir.x * 2.4 + dir.z * 1.1, dir.y * 1.8);
            float ribbon = sin(aUV.x * 2.4 + aUV.y * 1.1 + uTime * 0.22);
            float veil = smoothstep(0.42, 0.95, ribbon) * smoothstep(0.12, 0.28, dir.y) * smoothstep(0.88, 0.35, dir.y);
            vec3 aCol = mix(vec3(0.10, 0.82, 0.48), vec3(0.32, 0.46, 0.95), clamp(dir.y * 1.4 - 0.1, 0.0, 1.0));
            col += aCol * (veil * night * 0.24);
        }
        float moonDot = max(dot(dir, -L), 0.0);
        if (moonDot > 0.30 && dir.y > -0.05) {
            float m2 = moonDot * moonDot;
            float m4 = m2 * m2;
            float mShaft = 0.58 + 0.28 * sin((dir.x * 13.0 - dir.z * 11.0) + uTime * 0.16)
                                + 0.14 * cos((dir.x * 23.0 + dir.z * 19.0) - uTime * 0.10);
            col += vec3(0.32, 0.48, 0.82) * (mShaft * m4 * 0.16 * night * sunClear);
        }
    }

    if (uCloudsEnabled > 0.5 && dir.y > 0.02) {
        vec2 p = dir.xz / (dir.y + 0.18) * 0.24;
        vec2 uv1 = p + vec2(uTime * 0.0045, uTime * 0.0018);
        vec4 c1 = texture(uCloudTex, uv1);
        vec2 rp = vec2(p.x * 0.8 - p.y * 0.6, p.x * 0.6 + p.y * 0.8);
        vec2 uv2 = rp * 1.65 + (c1.ra - 0.5) * 0.20 + vec2(uTime * 0.0028, -uTime * 0.0036);
        vec4 c2 = texture(uCloudTex, uv2);
        float cLo = mix(0.43, 0.22, uWetness);
        float cHi = mix(0.77, 0.64, uWetness);
        float density = smoothstep(cLo, cHi, c1.r * 0.62 + c2.r * 0.38 + (c2.a - 0.5) * 0.16);
        float litTop = clamp(0.58 - dot(c1.gb * 2.0 - 1.0, L.xz) * 1.65 + (c2.r - 0.5) * 0.45, 0.0, 1.0);
        float horizonFade = smoothstep(0.02, 0.25, dir.y);
        vec3 shadowCol = mix(uSkyHorizon * 0.76, uSkyZenith * 0.78 + uSkyHorizon * 0.42, 0.35);
        shadowCol = mix(shadowCol, vec3(0.08, 0.10, 0.13) * (0.30 + 0.70 * uDayFactor), uWetness * 0.82);
        vec3 brightCol = vec3(1.0, 0.96, 0.91) * (0.12 + 1.15 * uDayFactor);
        brightCol = mix(brightCol, uSkyHorizon * 0.72, uWetness * 0.78);
        vec3 cloudCol = mix(shadowCol, brightCol, litTop);
        cloudCol += vec3(1.0, 0.50, 0.22) * s5 * 0.62 * (0.18 + sunsetWarm) * sunClear;
        col = mix(col, cloudCol, density * horizonFade * mix(0.84, 0.96, uWetness));
    }
    outColor = vec4(col, 1.0);
}
)GLSL";

std::string build_sky_sample_fs(bool direct_tonemap) {
    std::string s = "#version 460 core\n";
    if (direct_tonemap) s += "#define DIRECT_TONEMAP 1\n";
    s += R"GLSL(
layout(early_fragment_tests) in;
layout(binding = 3) uniform sampler2D uBakedSky;

uniform vec3 uSunDir;
uniform vec3 uMoonRight;
uniform float uTime;
uniform float uTimeOfDay;
uniform float uDayFactor;
uniform float uSunClear;
#ifdef DIRECT_TONEMAP
uniform float uDirectExp;
#endif

layout(location = 0) in vec3 vRayDir;
layout(location = 0) out vec4 outColor;

vec2 octEncode(vec3 n) {
    n /= (abs(n.x) + abs(n.y) + abs(n.z));
    if (n.y < 0.0) {
        vec2 s = vec2(n.x >= 0.0 ? 1.0 : -1.0, n.z >= 0.0 ? 1.0 : -1.0);
        n.xz = (1.0 - abs(n.zx)) * s;
    }
    return n.xz * 0.5 + 0.5;
}

float hash(vec2 p) {
    p = fract(p * vec2(0.1031, 0.1030));
    p += dot(p, p.yx + 33.33);
    return fract((p.x + p.y) * p.x);
}

void main() {
    vec3 dir = normalize(vRayDir);
    vec3 col = texture(uBakedSky, octEncode(dir)).rgb;
    if (uSunClear > 0.01) {
        float sunDot = max(dot(dir, uSunDir), 0.0);
        if (sunDot > 0.9985) {
            col += vec3(11.0, 8.5, 5.8) * smoothstep(0.9988, 0.99945, sunDot) * smoothstep(-0.08, 0.08, uSunDir.y) * uSunClear;
        }
        float night = clamp(1.0 - uDayFactor * 1.4, 0.0, 1.0);
        if (night > 0.01 && dir.y > 0.0) {
            vec3 M = -uSunDir;
            float moonDot = max(dot(dir, M), 0.0);
            if (moonDot > 0.9986) {
                float moonDisk = smoothstep(0.9989, 0.99945, moonDot);
                float phaseIdx = mod(floor(uTimeOfDay / 24000.0), 8.0);
                float phaseAng = phaseIdx * 0.785398;
                float lx = dot(dir - M, uMoonRight) * 32.0;
                float litSide = smoothstep(-0.3, 0.3, lx * cos(phaseAng) + sin(phaseAng) * 0.75 + 0.5);
                col += vec3(1.85, 2.05, 2.55) * moonDisk * night * mix(0.12, 1.0, litSide);
            }
            vec2 starUV = dir.xz / max(dir.y + 0.35, 0.25) * 95.0;
            vec2 cell = floor(starUV);
            float sh = hash(cell);
            if (sh > 0.970) {
                vec2 f = fract(starUV) - 0.5;
                float twinkle = 0.65 + 0.35 * sin(uTime * 2.5 + sh * 100.0);
                col += vec3(1.2, 1.3, 1.65) * smoothstep(0.18, 0.02, length(f)) * night * twinkle * smoothstep(0.02, 0.28, dir.y);
            }
        }
    }
#ifdef DIRECT_TONEMAP
    vec3 r = inversesqrt(max(col * uDirectExp, vec3(0.0)) + 0.039);
    col = clamp(0.974046 + r * (0.167320 + r * (-0.317983 + r * (0.084250 - r * 0.006989))), 0.0, 1.0);
#endif
    outColor = vec4(col, 1.0);
}
)GLSL";
    return s;
}

// ---- Quarter-Res 2-Pass Kawase Bloom (10x faster than glGenerateTextureMipmap!) ----
const char* kBloomExtractFS = R"GLSL(#version 460 core
layout(binding = 0) uniform sampler2D uHDR;
uniform vec2 uInvHdr;
layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;
void main() {
    vec2 h = uInvHdr * 0.5;
    vec3 c = texture(uHDR, vUV + vec2(-h.x, -h.y)).rgb
           + texture(uHDR, vUV + vec2( h.x, -h.y)).rgb
           + texture(uHDR, vUV + vec2(-h.x,  h.y)).rgb
           + texture(uHDR, vUV + vec2( h.x,  h.y)).rgb;
    outColor = vec4(max(c * 0.25 - 1.65, 0.0), 1.0);
}
)GLSL";

const char* kBloomBlurFS = R"GLSL(#version 460 core
layout(binding = 0) uniform sampler2D uSrc;
uniform vec2 uInvBloom;
layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;
void main() {
    vec2 d = uInvBloom * 1.5;
    vec3 c = texture(uSrc, vUV + vec2(-d.x, -d.y)).rgb
           + texture(uSrc, vUV + vec2( d.x, -d.y)).rgb
           + texture(uSrc, vUV + vec2(-d.x,  d.y)).rgb
           + texture(uSrc, vUV + vec2( d.x,  d.y)).rgb;
    outColor = vec4(c * 0.25, 1.0);
}
)GLSL";

// ---- Sky Dome (8 Moon Phases, Milky Way, Aurora, Crepuscular Sun Rays, Nether/End, Clouds Toggle) ----
const char* kSkyVS = R"GLSL(#version 460 core
uniform mat4 uInvVP;
uniform vec3 uEyePos;

layout(location = 0) out vec3 vRayDir;

void main() {
    vec2 p = vec2((gl_VertexID == 1) ? 3.0 : -1.0,
                  (gl_VertexID == 2) ? 3.0 : -1.0);
    vec4 wp = uInvVP * vec4(p, 0.5, 1.0);
    vRayDir = wp.xyz / wp.w - uEyePos;
    gl_Position = vec4(p, 0.0, 1.0);
}
)GLSL";

const char* kSkyFS = R"GLSL(#version 460 core
layout(early_fragment_tests) in;
layout(binding = 3) uniform sampler2D uCloudTex;

uniform vec3 uSunDir;
uniform vec3 uMoonRight;
uniform vec3 uSkyZenith;
uniform vec3 uSkyHorizon;
uniform float uTime;
uniform float uTimeOfDay;
uniform float uDayFactor;
uniform float uCloudsEnabled;
uniform float uWetness;
uniform int uDimension;
uniform float uUnderwater;
uniform float uInLava;
uniform float uDirectExp;

layout(location = 0) in vec3 vRayDir;
layout(location = 0) out vec4 outColor;

float hash(vec2 p) {
    p = fract(p * vec2(0.1031, 0.1030));
    p += dot(p, p.yx + 33.33);
    return fract((p.x + p.y) * p.x);
}

void main() {
    vec3 dir = normalize(vRayDir);
    if (uInLava > 0.5) {
        outColor = vec4(0.75, 0.20, 0.03, 1.0);
        return;
    }
    if (uUnderwater > 0.5) {
        outColor = vec4(mix(vec3(0.02, 0.14, 0.25), vec3(0.08, 0.34, 0.50), clamp(dir.y * 0.5 + 0.5, 0.0, 1.0)), 1.0);
        return;
    }
    if (uDimension == -1) {
        // Nether crimson ember haze
        vec3 nCol = mix(vec3(0.28, 0.04, 0.02), vec3(0.09, 0.015, 0.015), abs(dir.y));
        outColor = vec4(nCol, 1.0);
        return;
    }
    if (uDimension == 1) {
        // End deep violet void nebula with shimmering aurora curtains (ESSENTIALS/Luxium style)
        float dy = dir.y - 0.15 * sin(dir.x * 3.0);
        float band = exp(-(dy * dy) * 14.0);
        float eRib = sin(dir.x * 5.2 + dir.z * 3.8 + uTime * 0.35) * 0.5 + 0.5;
        float eCurt = smoothstep(0.05, 0.28, dir.y) * smoothstep(0.85, 0.30, dir.y) * smoothstep(0.35, 0.92, eRib);
        vec3 eAurora = mix(vec3(0.42, 0.16, 0.85), vec3(0.12, 0.62, 0.72), clamp(dir.y * 1.3, 0.0, 1.0));
        vec3 eCol = vec3(0.03, 0.01, 0.06) + vec3(0.16, 0.07, 0.28) * band * (0.5 + 0.5 * sin(dir.x * 5.0 + dir.z * 4.0)) + eAurora * (eCurt * 0.34);
        outColor = vec4(eCol, 1.0);
        return;
    }

    vec3 L = uSunDir;
    float elev = clamp(dir.y, -0.2, 1.0);
    float grad = sqrt(clamp(elev, 0.0, 1.0));
    vec3 col = mix(uSkyHorizon, uSkyZenith, grad);

    // FOL-07: cheap 2-octave distant mountain silhouette skirt along the horizon
    float mH = 0.032 + 0.018 * sin(dir.x * 7.0 + dir.z * 5.0) + 0.011 * cos(dir.x * 17.0 - dir.z * 13.0);
    float mMask = (1.0 - smoothstep(mH - 0.008, mH + 0.008, dir.y)) * smoothstep(-0.02, 0.0, dir.y);
    vec3 mCol = mix(uSkyHorizon * 0.72, uSkyZenith * 0.45 + uSkyHorizon * 0.35, 0.45);
    col = mix(col, mCol, mMask * 0.55);

    float sunDot = max(dot(dir, L), 0.0);
    float s2 = sunDot * sunDot;
    float s3 = s2 * sunDot;
    float s4 = s2 * s2;
    float s5 = s2 * s3;
    float s8 = s4 * s4;
    float s16 = s8 * s8;
    float s32 = s16 * s16;

    float sunClear = 1.0 - uWetness * 0.90;
    float sunsetWarm = smoothstep(0.6, 0.0, abs(L.y)) * (1.0 - smoothstep(0.0, 0.45, elev));
    col += vec3(1.0, 0.46, 0.16) * (s3 * 0.65 * (0.35 + sunsetWarm) * sunClear);
    col += vec3(1.0, 0.85, 0.65) * (s32 * 0.85 * uDayFactor * sunClear);

    // Crepuscular god-ray shafts fanning from low sun (Luxium multi-frequency modulation)
    if (uDayFactor > 0.1 && sunDot > 0.25 && dir.y > -0.05 && sunClear > 0.2) {
        float shaft = 0.55 + 0.30 * sin((dir.x * 11.0 - dir.z * 9.0) + uTime * 0.20)
                           + 0.15 * cos((dir.x * 21.0 + dir.z * 17.0) - uTime * 0.12);
        col += vec3(1.0, 0.78, 0.46) * (shaft * s4 * 0.16 * (0.28 + sunsetWarm) * sunClear);
    }

    // Sun disk
    float sunDisk = smoothstep(0.9988, 0.99945, sunDot);
    col += vec3(11.0, 8.5, 5.8) * sunDisk * smoothstep(-0.08, 0.08, L.y) * sunClear;

    // Night sky: 8-phase moon, Milky Way nebula band, Northern Aurora ribbons, twinkling stars
    float night = clamp(1.0 - uDayFactor * 1.4, 0.0, 1.0);
    if (night > 0.01 && dir.y > 0.0) {
        // Milky Way diagonal star-dust band
        float mwDist = abs(dir.x * 0.55 + dir.z * 0.65 - dir.y * 0.52);
        float mw = smoothstep(0.42, 0.0, mwDist) * smoothstep(0.02, 0.22, dir.y);
        col += vec3(0.055, 0.068, 0.13) * mw * night;

        // Northern Aurora ribbons (single sin, zero nested trig!)
        if (dir.y > 0.12) {
            vec2 aUV = vec2(dir.x * 2.4 + dir.z * 1.1, dir.y * 1.8);
            float ribbon = sin(aUV.x * 2.4 + aUV.y * 1.1 + uTime * 0.22);
            float veil = smoothstep(0.42, 0.95, ribbon) * smoothstep(0.12, 0.28, dir.y) * smoothstep(0.88, 0.35, dir.y);
            vec3 aCol = mix(vec3(0.10, 0.82, 0.48), vec3(0.32, 0.46, 0.95), clamp(dir.y * 1.4 - 0.1, 0.0, 1.0));
            col += aCol * (veil * night * 0.24);
        }

        // 8-phase moon + cool silver-blue fake moon rays (ESSENTIALS-Shader / Luxium)
        vec3 M = -L;
        float moonDot = max(dot(dir, M), 0.0);
        if (moonDot > 0.30 && dir.y > -0.05) {
            float m2 = moonDot * moonDot;
            float m4 = m2 * m2;
            float mShaft = 0.58 + 0.28 * sin((dir.x * 13.0 - dir.z * 11.0) + uTime * 0.16)
                                + 0.14 * cos((dir.x * 23.0 + dir.z * 19.0) - uTime * 0.10);
            col += vec3(0.32, 0.48, 0.82) * (mShaft * m4 * 0.16 * night * sunClear);
        }
        float moonDisk = smoothstep(0.9989, 0.99945, moonDot);
        if (moonDisk > 0.001) {
            float phaseIdx = mod(floor(uTimeOfDay / 24000.0), 8.0);
            float phaseAng = phaseIdx * 0.785398;
            float lx = dot(dir - M, uMoonRight) * 32.0;
            float litSide = smoothstep(-0.3, 0.3, lx * cos(phaseAng) + sin(phaseAng) * 0.75 + 0.5);
            col += vec3(1.85, 2.05, 2.55) * moonDisk * night * mix(0.12, 1.0, litSide);
        }

        vec2 starUV = dir.xz / max(dir.y + 0.35, 0.25) * 95.0;
        vec2 cell = floor(starUV);
        vec2 f = fract(starUV) - 0.5;
        float sh = hash(cell);
        if (sh > 0.970) {
            float d = length(f);
            float twinkle = 0.65 + 0.35 * sin(uTime * 2.5 + sh * 100.0);
            col += vec3(1.2, 1.3, 1.65) * smoothstep(0.18, 0.02, d) * night * twinkle * smoothstep(0.02, 0.28, dir.y);
        }
    }

    // Organic 2-tap RGBA8 cumulus / overcast storm clouds
    if (uCloudsEnabled > 0.5 && dir.y > 0.02) {
        vec2 p = dir.xz / (dir.y + 0.18) * 0.24;
        vec2 uv1 = p + vec2(uTime * 0.0045, uTime * 0.0018);
        vec4 c1 = texture(uCloudTex, uv1);
        vec2 rp = vec2(p.x * 0.8 - p.y * 0.6, p.x * 0.6 + p.y * 0.8);
        vec2 uv2 = rp * 1.65 + (c1.ra - 0.5) * 0.20 + vec2(uTime * 0.0028, -uTime * 0.0036);
        vec4 c2 = texture(uCloudTex, uv2);
        float cLo = mix(0.43, 0.22, uWetness);
        float cHi = mix(0.77, 0.64, uWetness);
        float density = smoothstep(cLo, cHi, c1.r * 0.62 + c2.r * 0.38 + (c2.a - 0.5) * 0.16);
        float litTop = clamp(0.58 - dot(c1.gb * 2.0 - 1.0, L.xz) * 1.65 + (c2.r - 0.5) * 0.45, 0.0, 1.0);
        float horizonFade = smoothstep(0.02, 0.25, dir.y);
        vec3 shadowCol = mix(uSkyHorizon * 0.76, uSkyZenith * 0.78 + uSkyHorizon * 0.42, 0.35);
        shadowCol = mix(shadowCol, vec3(0.08, 0.10, 0.13) * (0.30 + 0.70 * uDayFactor), uWetness * 0.82);
        vec3 brightCol = vec3(1.0, 0.96, 0.91) * (0.12 + 1.15 * uDayFactor);
        brightCol = mix(brightCol, uSkyHorizon * 0.72, uWetness * 0.78);
        vec3 cloudCol = mix(shadowCol, brightCol, litTop);
        cloudCol += vec3(1.0, 0.50, 0.22) * s5 * 0.62 * (0.18 + sunsetWarm) * sunClear;
        float cOp = mix(0.84, 0.96, uWetness);
        col = mix(col, cloudCol, density * horizonFade * cOp);
    }

    if (uDirectExp > 0.0) {
        vec3 x = max(col * uDirectExp, vec3(0.0));
        vec3 m = clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
        vec3 s = sqrt(m);
        col = mix(s, sqrt(s), 0.182);
    }

    outColor = vec4(col, 1.0);
}
)GLSL";

const char* kSkyDayFS = R"GLSL(#version 460 core
layout(early_fragment_tests) in;
layout(binding = 3) uniform sampler2D uCloudTex;

uniform vec3 uSunDir;
uniform vec3 uSkyZenith;
uniform vec3 uSkyHorizon;
uniform float uTime;
uniform float uDayFactor;
uniform float uCloudsEnabled;
uniform float uWetness;
uniform float uDirectExp;

layout(location = 0) in vec3 vRayDir;
layout(location = 0) out vec4 outColor;

void main() {
    vec3 dir = normalize(vRayDir);
    float grad = sqrt(clamp(dir.y, 0.0, 1.0));
    vec3 col = mix(uSkyHorizon, uSkyZenith, grad);
    float mH = 0.032 + 0.018 * sin(dir.x * 7.0 + dir.z * 5.0) + 0.011 * cos(dir.x * 17.0 - dir.z * 13.0);
    float mMask = (1.0 - smoothstep(mH - 0.008, mH + 0.008, dir.y)) * smoothstep(-0.02, 0.0, dir.y);
    vec3 mCol = mix(uSkyHorizon * 0.72, uSkyZenith * 0.45 + uSkyHorizon * 0.35, 0.45);
    col = mix(col, mCol, mMask * 0.55);
    float sunDot = max(dot(dir, uSunDir), 0.0);
    float s2 = sunDot * sunDot;
    float s4 = s2 * s2;
    float s8 = s4 * s4;
    float s16 = s8 * s8;
    float s32 = s16 * s16;
    float sunClear = 1.0 - uWetness * 0.90;
    col += vec3(1.0, 0.46, 0.16) * (s2 * sunDot * 0.25 * sunClear);
    col += vec3(1.0, 0.85, 0.65) * (s32 * 0.85 * uDayFactor * sunClear);
    col += vec3(11.0, 8.5, 5.8) * smoothstep(0.9988, 0.99945, sunDot) * sunClear;
    if (uCloudsEnabled > 0.5 && dir.y > 0.02) {
        vec2 uv1 = dir.xz / (dir.y + 0.18) * 0.24 + vec2(uTime * 0.0045, uTime * 0.0018);
        vec4 c1 = texture(uCloudTex, uv1);
        float cLo = mix(0.42, 0.22, uWetness);
        float cHi = mix(0.76, 0.62, uWetness);
        float density = smoothstep(cLo, cHi, c1.r);
        float litTop = clamp(0.60 - dot(c1.gb * 2.0 - 1.0, uSunDir.xz) * 1.55, 0.0, 1.0);
        vec3 shadowCol = mix(uSkyHorizon * 0.78, uSkyZenith * 0.72 + uSkyHorizon * 0.40, 0.35);
        shadowCol = mix(shadowCol, vec3(0.08, 0.10, 0.13) * (0.30 + 0.70 * uDayFactor), uWetness * 0.82);
        vec3 brightCol = mix(vec3(1.0, 0.96, 0.91) * (0.12 + 1.15 * uDayFactor), uSkyHorizon * 0.72, uWetness * 0.78);
        vec3 cloudCol = mix(shadowCol, brightCol, litTop);
        col = mix(col, cloudCol, density * smoothstep(0.02, 0.25, dir.y) * mix(0.82, 0.95, uWetness));
    }
    if (uDirectExp > 0.0) {
        vec3 x = max(col * uDirectExp, vec3(0.0));
        vec3 m = clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
        vec3 s = sqrt(m);
        col = s * (1.12 - 0.12 * s);
    }
    outColor = vec4(col, 1.0);
}
)GLSL";

// ---- ACES Filmic Resolve + Mood Color Grading + Vignette ----
const char* kResolveVS = R"GLSL(#version 460 core
layout(location = 0) out vec2 vUV;
void main() {
    vec2 p = vec2((gl_VertexID == 1) ? 3.0 : -1.0,
                  (gl_VertexID == 2) ? 3.0 : -1.0);
    vUV = p * 0.5 + 0.5;
    gl_Position = vec4(p, 0.0, 1.0);
}
)GLSL";

const char* kResolveCommon = R"GLSL(
vec3 toPerceptual(vec3 hdr, float exposure) {
    vec3 x = max(hdr * exposure, vec3(0.0));
    vec3 m = clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
    return sqrt(m);
}

// Exact AMD FSR 1.0 5-tap RCAS sharpening in perceptual [0,1] space (adapted from Fsr.js / FsrRcasF)
vec3 applyRcas(vec3 b, vec3 d, vec3 e, vec3 f, vec3 h, float sharpAmt) {
    if (sharpAmt <= 0.001) return e;
    const float FSR_RCAS_LIMIT = 0.25 - (1.0 / 16.0);
    float bL = b.b * 0.5 + (b.r * 0.5 + b.g);
    float dL = d.b * 0.5 + (d.r * 0.5 + d.g);
    float eL = e.b * 0.5 + (e.r * 0.5 + e.g);
    float fL = f.b * 0.5 + (f.r * 0.5 + f.g);
    float hL = h.b * 0.5 + (h.r * 0.5 + h.g);
    float nz = 0.25 * (bL + dL + fL + hL) - eL;
    float rng = max(max(max(bL, dL), max(eL, fL)), hL) - min(min(min(bL, dL), min(eL, fL)), hL);
    nz = clamp(abs(nz) / max(rng, 1e-6), 0.0, 1.0);
    nz = -0.5 * nz + 1.0;

    vec3 mn = min(min(b, d), min(f, h));
    vec3 mx = max(max(b, d), max(f, h));
    vec3 hitMin = min(mn, e) / max(4.0 * mx, vec3(1e-6));
    vec3 hitMax = (1.0 - max(mx, e)) / min(4.0 * mn - 4.0, vec3(-1e-6));
    vec3 lobeRGB = max(-hitMin, hitMax);
    float lobe = max(-FSR_RCAS_LIMIT, min(max(lobeRGB.r, max(lobeRGB.g, lobeRGB.b)), 0.0)) * sharpAmt * nz;
    return clamp((lobe * (b + d + f + h) + e) / (4.0 * lobe + 1.0), 0.0, 1.0);
}

vec3 saturate3(vec3 c, float k) {
    return clamp(mix(vec3(dot(c, vec3(0.2126, 0.7152, 0.0722))), c, k), 0.0, 1.0);
}

vec3 gradeLifted(vec3 col, int mood, vec2 uv, float hurtVig, float uw, vec2 extraVig) {
    float lum = dot(col, vec3(0.299, 0.587, 0.114));
    vec2 d = uv - 0.5;
    float r2 = dot(d, d);
    if (mood == 1) {
        col = mix(vec3(lum), col, 1.24);
    } else if (mood == 2) {
        col = mix(vec3(lum), col, 1.12);
        col *= mix(vec3(0.92, 0.97, 1.08), vec3(1.07, 1.01, 0.92), smoothstep(0.18, 0.72, lum));
        col *= 1.0 - smoothstep(0.18, 0.68, r2) * 0.22;
    } else if (mood == 3) {
        col = mix(vec3(lum), col, 0.86) * vec3(1.03, 1.00, 0.96) + 0.02;
    } else if (mood == 4) {
        col = mix(vec3(lum), col, 0.55) * vec3(0.84, 0.92, 1.06);
        col *= 1.0 - smoothstep(0.10, 0.55, r2) * 0.52;
    } else if (mood == 5) {   // trailer: punchy teal/orange, soft vignette
        col = mix(vec3(lum), col, 1.18);
        col *= mix(vec3(0.90, 1.00, 1.08), vec3(1.05, 1.01, 0.95), smoothstep(0.15, 0.75, lum));
        col = col * col * (3.0 - 2.0 * col) * 0.35 + col * 0.65;
        col *= 1.0 - smoothstep(0.20, 0.70, r2) * 0.28;
    } else if (mood == 6) {   // winter: cold, slightly desaturated, bright snow
        col = mix(vec3(lum), col, 0.82) * vec3(0.93, 0.99, 1.10) + vec3(0.0, 0.008, 0.02);
    } else if (mood == 7) {   // cozy: warm amber, gentle vignette
        col = mix(vec3(lum), col, 1.05) * vec3(1.05, 1.00, 0.92);
        col *= 1.0 - smoothstep(0.22, 0.72, r2) * 0.20;
    }
    if (uw > 0.5) {
        col = mix(col, col * vec3(0.58, 0.86, 1.06), 0.55);
    }
    float redVig = max(hurtVig, extraVig.x);
    if (redVig > 0.01) {
        col = mix(col, vec3(0.92, 0.08, 0.08), smoothstep(0.08, 0.55, r2) * redVig * 0.65);
    }
    if (extraVig.y > 0.01) {
        col = mix(col, vec3(1.0, 0.42, 0.06), smoothstep(0.12, 0.52, r2) * extraVig.y * 0.55);
    }
    return clamp(col, 0.0, 1.0);
}

vec3 gradeMood(vec3 s, int mood, vec2 uv, float hurtVig, float uw, vec2 extraVig) {
    return gradeLifted(mix(s, sqrt(s), 0.182), mood, uv, hurtVig, uw, extraVig);
}
)GLSL";

// Box corner order shared by the damage overlay and the outline: bit 0 = +X, bit 1 = +Y, bit 2 = +Z
const char* kCrackVS = R"GLSL(#version 460 core
uniform mat4 uVP;
uniform vec3 uLo;
uniform vec3 uHi;
layout(location = 0) out vec3 vPos;
layout(location = 1) flat out int vAxis;
const int I[36] = int[36](1,3,5, 5,3,7,  0,4,2, 2,4,6,  2,6,3, 3,6,7,
                          0,1,4, 4,1,5,  4,5,6, 6,5,7,  0,2,1, 1,2,3);
void main() {
    int c = I[gl_VertexID];
    vec3 t = vec3(float(c & 1), float((c >> 1) & 1), float(c >> 2));
    vPos = mix(uLo, uHi, t);
    vAxis = gl_VertexID / 12;
    gl_Position = uVP * vec4(vPos + (t - 0.5) * 0.004, 1.0);
}
)GLSL";

const char* kCrackFS = R"GLSL(#version 460 core
layout(binding = 0) uniform sampler2DArray uStages;
uniform float uStage;
layout(location = 0) in vec3 vPos;
layout(location = 1) flat in int vAxis;
layout(location = 0) out vec4 outColor;
void main() {
    vec2 uv = (vAxis == 0) ? vec2(vPos.z, -vPos.y) : (vAxis == 1) ? vPos.xz : vec2(vPos.x, -vPos.y);
    vec4 c = texture(uStages, vec3(uv, uStage));
    if (c.a < 0.1) discard;
    outColor = c;
}
)GLSL";

const char* kOutlineVS = R"GLSL(#version 460 core
uniform mat4 uVP;
uniform vec3 uLo;
uniform vec3 uHi;
const int E[60] = int[60](0,1, 2,3, 4,5, 6,7,  0,2, 1,3, 4,6, 5,7,  0,4, 1,5, 2,6, 3,7,
                          1,3,5, 5,3,7,  0,4,2, 2,4,6,  2,6,3, 3,6,7,  0,1,4, 4,1,5,  4,5,6, 6,5,7,  0,2,1, 1,2,3);
void main() {
    int c = E[gl_VertexID];
    gl_Position = uVP * vec4(mix(uLo, uHi, vec3(float(c & 1), float((c >> 1) & 1), float(c >> 2))), 1.0);
}
)GLSL";

const char* kOutlineFS = R"GLSL(#version 460 core
layout(location = 0) out vec4 outColor;
uniform vec4 uColor;
void main() { outColor = uColor; }
)GLSL";

std::string build_resolve_fxaa_fast_fs() {
    return std::string(R"GLSL(#version 460 core
layout(binding = 0) uniform sampler2D uHDR;
uniform vec2 uInvRes;
uniform float uExposure;
uniform float uRcas;
layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;
)GLSL") + kResolveCommon + R"GLSL(
float luma(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }
void main() {
    vec3 pM = toPerceptual(textureLod(uHDR, vUV, 0.0).rgb, uExposure);
    vec3 pN = toPerceptual(textureLod(uHDR, vUV + vec2(0.0, uInvRes.y), 0.0).rgb, uExposure);
    vec3 pS = toPerceptual(textureLod(uHDR, vUV - vec2(0.0, uInvRes.y), 0.0).rgb, uExposure);
    vec3 pE = toPerceptual(textureLod(uHDR, vUV + vec2(uInvRes.x, 0.0), 0.0).rgb, uExposure);
    vec3 pW = toPerceptual(textureLod(uHDR, vUV - vec2(uInvRes.x, 0.0), 0.0).rgb, uExposure);
    float lM = luma(pM), lN = luma(pN), lS = luma(pS), lE = luma(pE), lW = luma(pW);
    float lMin = min(lM, min(min(lN, lS), min(lE, lW)));
    float lMax = max(lM, max(max(lN, lS), max(lE, lW)));
    float range = lMax - lMin;
    vec3 s = applyRcas(pN, pW, pM, pE, pS, uRcas);
    if (range >= max(0.04, lMax * 0.12)) {
        s = mix(s, (pN + pS + pE + pW) * 0.25, clamp((range - 0.04) * 2.0, 0.0, 0.45));
    }
    outColor = vec4(clamp(mix(s, sqrt(s), 0.182), 0.0, 1.0), 1.0);
}
)GLSL";
}

std::string build_resolve_fxaa_fs() {
    return std::string(R"GLSL(#version 460 core
layout(binding = 0) uniform sampler2D uHDR;
layout(binding = 1) uniform sampler2D uDepth;
layout(binding = 2) uniform sampler2D uBloomTex;
uniform vec2 uInvRes;
uniform float uExposure;
uniform int uMood;
uniform float uVignette;
uniform float uUnderwater;
uniform vec2 uExtraVig;
uniform float uRcas;
uniform float uBloomStrength;
uniform vec4 uSunScreen;
uniform float uWetness;
uniform float uTime;
layout(location = 40) uniform float uSaturation;
layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;
)GLSL") + kResolveCommon + R"GLSL(
float luma(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }
vec3 luxiumFlareAndDroplets(vec2 uv, vec4 sunScr, float wetness, float uw, float timeSec) {
    vec3 add = vec3(0.0);
    if (uw > 0.5) return add;
    if (sunScr.z > 0.01) {
        vec2 suv = clamp(sunScr.xy, vec2(0.001), vec2(0.999));
        float skyVis = step(textureLod(uDepth, suv, 0.0).r, 0.0001);
        if (skyVis > 0.5) {
            float aspect = uInvRes.y / max(uInvRes.x, 1e-6);
            vec2 cUV = (uv - 0.5) * vec2(aspect, 1.0);
            vec2 cSun = (sunScr.xy - 0.5) * vec2(aspect, 1.0);
            vec2 uvd = cUV * length(cUV);
            vec2 b1 = uvd + 0.55 * cSun;
            vec2 b2 = mix(cUV, uvd, -0.45) - 0.32 * cSun;
            vec2 stepC = 0.032 * cSun;
            vec3 g;
            g.r = 0.22 / (1.0 + 36.0 * dot(b1, b1)) + max(0.01 - dot(b2, b2) * 0.45, 0.0) * 5.0;
            g.g = 0.20 / (1.0 + 36.0 * dot(b1 + stepC, b1 + stepC)) + max(0.01 - dot(b2 + stepC, b2 + stepC) * 0.45, 0.0) * 4.0;
            g.b = 0.18 / (1.0 + 36.0 * dot(b1 + stepC * 2.0, b1 + stepC * 2.0)) + max(0.01 - dot(b2 + stepC * 2.0, b2 + stepC * 2.0) * 0.45, 0.0) * 3.0;
            vec2 ad = cUV - cSun;
            float streak = exp(-abs(ad.y) * 95.0) * exp(-abs(ad.x) * 3.8) * 0.55;
            vec3 tint = (sunScr.w > 0.5) ? vec3(0.50, 0.70, 1.20) : vec3(1.30, 1.08, 0.86);
            add += (g + vec3(streak)) * tint * (sunScr.z * 0.16);
        }
    }
    if (wetness > 0.35) {
        vec2 dc = uv - 0.5;
        float edge = smoothstep(0.16, 0.48, dot(dc, dc));
        if (edge > 0.01) {
            vec2 cell = floor(vec2(uv.x * 16.0, uv.y * 9.0 + timeSec * 0.55));
            vec2 fp = fract(vec2(uv.x * 16.0, uv.y * 9.0 + timeSec * 0.55)) - 0.5;
            float h = fract(sin(dot(cell, vec2(127.1, 311.7))) * 43758.5453);
            if (h > 0.72) {
                vec2 off = vec2(fract(h * 13.7) - 0.5, fract(h * 29.3) - 0.5) * 0.5;
                float r = length((fp - off) * vec2(1.0, 0.65));
                float spec = smoothstep(0.22, 0.04, r) * smoothstep(0.35, 0.85, wetness) * edge;
                add += vec3(0.22, 0.28, 0.36) * spec * 0.45;
            }
        }
    }
    return add;
}
void main() {
    vec3 pM = toPerceptual(textureLod(uHDR, vUV, 0.0).rgb, uExposure);
    vec3 pN = toPerceptual(textureLod(uHDR, vUV + vec2(0.0, uInvRes.y), 0.0).rgb, uExposure);
    vec3 pS = toPerceptual(textureLod(uHDR, vUV - vec2(0.0, uInvRes.y), 0.0).rgb, uExposure);
    vec3 pE = toPerceptual(textureLod(uHDR, vUV + vec2(uInvRes.x, 0.0), 0.0).rgb, uExposure);
    vec3 pW = toPerceptual(textureLod(uHDR, vUV - vec2(uInvRes.x, 0.0), 0.0).rgb, uExposure);
    float lM = luma(pM), lN = luma(pN), lS = luma(pS), lE = luma(pE), lW = luma(pW);
    float lMin = min(lM, min(min(lN, lS), min(lE, lW)));
    float lMax = max(lM, max(max(lN, lS), max(lE, lW)));
    float range = lMax - lMin;
    vec3 s = applyRcas(pN, pW, pM, pE, pS, uRcas);
    if (range >= max(0.04, lMax * 0.12)) {
        s = mix(s, (pN + pS + pE + pW) * 0.25, clamp((range - 0.04) * 2.0, 0.0, 0.45));
    }
    if (uBloomStrength > 0.0) s += clamp(texture(uBloomTex, vUV).rgb * uExposure, vec3(0.0), vec3(2.5)) * uBloomStrength;
    s += luxiumFlareAndDroplets(vUV, uSunScreen, uWetness, uUnderwater, uTime);
    outColor = vec4(saturate3(gradeMood(s, uMood, vUV, uVignette, uUnderwater, uExtraVig), uSaturation), 1.0);
}
)GLSL";
}

std::string build_resolve_fast_fs() {
    return std::string(R"GLSL(#version 460 core
layout(binding = 0) uniform sampler2D uHDR;
layout(binding = 1) uniform sampler2D uDepth;
layout(binding = 2) uniform sampler2D uBloomTex;
uniform vec2 uInvRes;
uniform float uExposure;
uniform int uMood;
uniform float uVignette;
uniform float uUnderwater;
uniform vec2 uExtraVig;
uniform float uRcas;
uniform float uBloomStrength;
uniform vec4 uSunScreen;
uniform float uWetness;
uniform float uTime;
layout(location = 40) uniform float uSaturation;
layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;
)GLSL") + kResolveCommon + R"GLSL(
vec3 luxiumFlareAndDroplets(vec2 uv, vec4 sunScr, float wetness, float uw, float timeSec) {
    vec3 add = vec3(0.0);
    if (uw > 0.5) return add;
    if (sunScr.z > 0.01) {
        vec2 suv = clamp(sunScr.xy, vec2(0.001), vec2(0.999));
        float skyVis = step(textureLod(uDepth, suv, 0.0).r, 0.0001);
        if (skyVis > 0.5) {
            float aspect = uInvRes.y / max(uInvRes.x, 1e-6);
            vec2 cUV = (uv - 0.5) * vec2(aspect, 1.0);
            vec2 cSun = (sunScr.xy - 0.5) * vec2(aspect, 1.0);
            vec2 uvd = cUV * length(cUV);
            vec2 b1 = uvd + 0.55 * cSun;
            vec2 b2 = mix(cUV, uvd, -0.45) - 0.32 * cSun;
            vec2 stepC = 0.032 * cSun;
            vec3 g;
            g.r = 0.22 / (1.0 + 36.0 * dot(b1, b1)) + max(0.01 - dot(b2, b2) * 0.45, 0.0) * 5.0;
            g.g = 0.20 / (1.0 + 36.0 * dot(b1 + stepC, b1 + stepC)) + max(0.01 - dot(b2 + stepC, b2 + stepC) * 0.45, 0.0) * 4.0;
            g.b = 0.18 / (1.0 + 36.0 * dot(b1 + stepC * 2.0, b1 + stepC * 2.0)) + max(0.01 - dot(b2 + stepC * 2.0, b2 + stepC * 2.0) * 0.45, 0.0) * 3.0;
            vec2 ad = cUV - cSun;
            float streak = exp(-abs(ad.y) * 95.0) * exp(-abs(ad.x) * 3.8) * 0.55;
            vec3 tint = (sunScr.w > 0.5) ? vec3(0.50, 0.70, 1.20) : vec3(1.30, 1.08, 0.86);
            add += (g + vec3(streak)) * tint * (sunScr.z * 0.16);
        }
    }
    if (wetness > 0.35) {
        vec2 dc = uv - 0.5;
        float edge = smoothstep(0.16, 0.48, dot(dc, dc));
        if (edge > 0.01) {
            vec2 cell = floor(vec2(uv.x * 16.0, uv.y * 9.0 + timeSec * 0.55));
            vec2 fp = fract(vec2(uv.x * 16.0, uv.y * 9.0 + timeSec * 0.55)) - 0.5;
            float h = fract(sin(dot(cell, vec2(127.1, 311.7))) * 43758.5453);
            if (h > 0.72) {
                vec2 off = vec2(fract(h * 13.7) - 0.5, fract(h * 29.3) - 0.5) * 0.5;
                float r = length((fp - off) * vec2(1.0, 0.65));
                float spec = smoothstep(0.22, 0.04, r) * smoothstep(0.35, 0.85, wetness) * edge;
                add += vec3(0.22, 0.28, 0.36) * spec * 0.45;
            }
        }
    }
    return add;
}
void main() {
    vec3 s = toPerceptual(textureLod(uHDR, vUV, 0.0).rgb, uExposure);
    if (uRcas > 0.001) {
        vec3 pN = toPerceptual(textureLod(uHDR, vUV + vec2(0.0, uInvRes.y), 0.0).rgb, uExposure);
        vec3 pS = toPerceptual(textureLod(uHDR, vUV - vec2(0.0, uInvRes.y), 0.0).rgb, uExposure);
        vec3 pE = toPerceptual(textureLod(uHDR, vUV + vec2(uInvRes.x, 0.0), 0.0).rgb, uExposure);
        vec3 pW = toPerceptual(textureLod(uHDR, vUV - vec2(uInvRes.x, 0.0), 0.0).rgb, uExposure);
        s = applyRcas(pN, pW, s, pE, pS, uRcas);
    }
    if (uBloomStrength > 0.0) s += clamp(texture(uBloomTex, vUV).rgb * uExposure, vec3(0.0), vec3(2.5)) * uBloomStrength;
    s += luxiumFlareAndDroplets(vUV, uSunScreen, uWetness, uUnderwater, uTime);
    outColor = vec4(saturate3(gradeMood(s, uMood, vUV, uVignette, uUnderwater, uExtraVig), uSaturation), 1.0);
}
)GLSL";
}

// The resolve for full resolution without sharpening, which is what nearly everybody runs. The tone curve runs once per
// pixel, twice with smooth edges, instead of five times.
const char* kResolveLiteVS = R"GLSL(#version 460 core
layout(binding = 1) uniform sampler2D uDepth;
layout(location = 7) uniform vec4 uSun;
layout(location = 0) out vec2 vUV;
layout(location = 1) flat out float vFlare;
void main() {
    vec2 p = vec2((gl_VertexID == 1) ? 3.0 : -1.0,
                  (gl_VertexID == 2) ? 3.0 : -1.0);
    vUV = p * 0.5 + 0.5;
    vFlare = uSun.z > 0.01 && textureLod(uDepth, clamp(uSun.xy, vec2(0.001), vec2(0.999)), 0.0).r <= 0.0001 ? uSun.z * 0.16 : 0.0;
    gl_Position = vec4(p, 0.0, 1.0);
}
)GLSL";

std::string build_resolve_lite_fs(bool fxaa) {
    std::string s = "#version 460 core\n";
    if (fxaa) s += "#define WITH_FXAA 1\n";
    s += R"GLSL(
layout(binding = 0) uniform sampler2D uHDR;
layout(binding = 2) uniform sampler2D uBloomTex;
layout(binding = 5) uniform sampler2D uHistory;
layout(location = 0) uniform vec2 uInvRes;
layout(location = 1) uniform float uExposure;
layout(location = 2) uniform int uMood;
layout(location = 3) uniform vec3 uVig;       // red, fire, under water
layout(location = 4) uniform float uBloom;
layout(location = 5) uniform float uWetness;
layout(location = 6) uniform float uTime;
layout(location = 7) uniform vec4 uSun;
layout(location = 8) uniform float uSaturation;
layout(location = 9) uniform float uKeep;    // motion blur: share of the last picture
layout(location = 0) in vec2 vUV;
layout(location = 1) flat in float vFlare;
layout(location = 0) out vec4 outColor;
)GLSL";
    s += kResolveCommon;
    s += R"GLSL(
// The curve of toPerceptual with the lift of gradeMood in one fit
vec3 tone(vec3 c) {
    vec3 r = inversesqrt(max(c * uExposure, vec3(0.0)) + 0.039);
    return clamp(0.974046 + r * (0.167320 + r * (-0.317983 + r * (0.084250 - r * 0.006989))), 0.0, 1.0);
}
vec3 flare() {
    float aspect = uInvRes.y / max(uInvRes.x, 1e-6);
    vec2 cUV = (vUV - 0.5) * vec2(aspect, 1.0);
    vec2 cSun = (uSun.xy - 0.5) * vec2(aspect, 1.0);
    vec2 uvd = cUV * length(cUV);
    vec2 b1 = uvd + 0.55 * cSun;
    vec2 b2 = mix(cUV, uvd, -0.45) - 0.32 * cSun;
    vec2 stepC = 0.032 * cSun;
    vec3 g;
    g.r = 0.22 / (1.0 + 36.0 * dot(b1, b1)) + max(0.01 - dot(b2, b2) * 0.45, 0.0) * 5.0;
    g.g = 0.20 / (1.0 + 36.0 * dot(b1 + stepC, b1 + stepC)) + max(0.01 - dot(b2 + stepC, b2 + stepC) * 0.45, 0.0) * 4.0;
    g.b = 0.18 / (1.0 + 36.0 * dot(b1 + stepC * 2.0, b1 + stepC * 2.0)) + max(0.01 - dot(b2 + stepC * 2.0, b2 + stepC * 2.0) * 0.45, 0.0) * 3.0;
    vec2 ad = abs(cUV - cSun);
    float streak = exp(-ad.y * 95.0 - ad.x * 3.8) * 0.55;
    return (g + vec3(streak)) * (uSun.w > 0.5 ? vec3(0.50, 0.70, 1.20) : vec3(1.30, 1.08, 0.86));
}
vec3 droplets() {
    vec2 dc = vUV - 0.5;
    float edge = smoothstep(0.16, 0.48, dot(dc, dc));
    if (edge <= 0.01) return vec3(0.0);
    vec2 at = vec2(vUV.x * 16.0, vUV.y * 9.0 + uTime * 0.55), fp = fract(at) - 0.5;
    float h = fract(sin(dot(floor(at), vec2(127.1, 311.7))) * 43758.5453);
    if (h <= 0.72) return vec3(0.0);
    vec2 off = vec2(fract(h * 13.7) - 0.5, fract(h * 29.3) - 0.5) * 0.5;
    float r = length((fp - off) * vec2(1.0, 0.65));
    return vec3(0.22, 0.28, 0.36) * (smoothstep(0.22, 0.04, r) * smoothstep(0.35, 0.85, uWetness) * edge * 0.45);
}
void main() {
#ifdef WITH_FXAA
    // a and b are averages of four pixels each, this one included. Together they show an edge and are the smooth version of it
    vec3 m = textureLod(uHDR, vUV, 0.0).rgb, a = textureLod(uHDR, vUV + uInvRes * 0.5, 0.0).rgb, b = textureLod(uHDR, vUV - uInvRes * 0.5, 0.0).rgb;
    vec3 g = tone(vec3(m.g, a.g, b.g));
    float hi = max(g.x, max(g.y, g.z)), range = 2.0 * (hi - min(g.x, min(g.y, g.z)));
    vec3 s = tone(mix(m, (a + b) * 0.5, range >= max(0.04, hi * 0.12) ? clamp((range - 0.04) * 2.0, 0.0, 0.45) : 0.0));
#else
    vec3 s = tone(textureLod(uHDR, vUV, 0.0).rgb);
#endif
    if (uBloom > 0.0) s += min(textureLod(uBloomTex, vUV, 0.0).rgb * uExposure, vec3(2.5)) * uBloom;
    if (vFlare > 0.0) s += flare() * vFlare;
    if (uWetness > 0.35 && uVig.z < 0.5) s += droplets();
    if (uMood > 1 || uVig.x + uVig.y + uVig.z > 0.01) s = gradeLifted(s, uMood, vUV, uVig.x, uVig.z, vec2(0.0, uVig.y));
    s = saturate3(s, uSaturation);
    if (uKeep > 0.0) s = mix(s, textureLod(uHistory, vUV, 0.0).rgb, uKeep);
    outColor = vec4(s, 1.0);
}
)GLSL";
    return s;
}

std::string build_resolve_blit_fs() {
    return std::string(R"GLSL(#version 460 core
layout(binding = 0) uniform sampler2D uHDR;
uniform float uExposure;
layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;
void main() {
    vec3 r = inversesqrt(max(textureLod(uHDR, vUV, 0.0).rgb * uExposure, vec3(0.0)) + 0.039);
    outColor = vec4(clamp(0.974046 + r * (0.167320 + r * (-0.317983 + r * (0.084250 - r * 0.006989))), 0.0, 1.0), 1.0);
}
)GLSL");
}

// ---- Math helpers ----
inline float vdot(const Vec3& a, const Vec3& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

inline Vec3 vcross(const Vec3& a, const Vec3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

Mat4 build_snapped_light_vp(const Vec3& center, const Vec3& sun_dir, int shadow_res) {
    const float kHalf = (shadow_res <= 512) ? 24.0f : 32.0f;
    const Vec3 f = normalize(Vec3{-sun_dir.x, -sun_dir.y, -sun_dir.z});
    const Vec3 world_up = (std::fabs(f.y) > 0.96f) ? Vec3{0.0f, 0.0f, 1.0f} : Vec3{0.0f, 1.0f, 0.0f};
    const Vec3 s = normalize(vcross(f, world_up));
    const Vec3 u = vcross(s, f);

    const float texel = (2.0f * kHalf) / static_cast<float>(std::max(1, shadow_res));
    const float slx = std::floor(vdot(center, s) / texel) * texel;
    const float sly = std::floor(vdot(center, u) / texel) * texel;
    const float slz = vdot(center, f);
    const Vec3 snapped = s * slx + u * sly + f * slz;
    const Vec3 eye = snapped - f * 64.0f;

    Mat4 view{};
    view.m[0] = s.x; view.m[4] = s.y; view.m[8]  = s.z; view.m[12] = -vdot(s, eye);
    view.m[1] = u.x; view.m[5] = u.y; view.m[9]  = u.z; view.m[13] = -vdot(u, eye);
    view.m[2] = -f.x; view.m[6] = -f.y; view.m[10] = -f.z; view.m[14] = vdot(f, eye);
    view.m[15] = 1.0f;

    Mat4 proj{};
    const float n = 0.0f, far_p = 144.0f;
    proj.m[0] = 1.0f / kHalf;
    proj.m[5] = 1.0f / kHalf;
    proj.m[10] = -1.0f / (far_p - n);
    proj.m[14] = -n / (far_p - n);
    proj.m[15] = 1.0f;
    return mat4_mul(proj, view);
}

struct PaddedWorldView {
    const ChunkWorld::PaddedTexturedSection* sec = nullptr;
    int bx = 0, by = 0, bz = 0;

    uint16_t get_block_state(int wx, int wy, int wz) const {
        const int rx = wx - bx, ry = wy - by, rz = wz - bz;
        if (rx < -1 || rx > 16 || ry < -1 || ry > 16 || rz < -1 || rz > 16) return 0u;
        return sec->blocks[ChunkWorld::PaddedTexturedSection::index(rx + 1, ry + 1, rz + 1)];
    }
    uint8_t get_sky_light(int wx, int wy, int wz) const {
        if (!sec->has_skylight) return 0u;
        const int rx = std::clamp(wx - bx, -1, 16);
        const int ry = std::clamp(wy - by, -1, 16);
        const int rz = std::clamp(wz - bz, -1, 16);
        return sec->sky_light[ChunkWorld::PaddedTexturedSection::index(rx + 1, ry + 1, rz + 1)];
    }
    uint8_t get_block_light(int wx, int wy, int wz) const {
        const int rx = std::clamp(wx - bx, -1, 16);
        const int ry = std::clamp(wy - by, -1, 16);
        const int rz = std::clamp(wz - bz, -1, 16);
        return sec->block_light[ChunkWorld::PaddedTexturedSection::index(rx + 1, ry + 1, rz + 1)];
    }
    uint8_t get_biome(int wx, int wz) const {
        return sec->biome(wx - bx, wz - bz);
    }
};

// ---- Biome tinting (configurable 1x1 / 3x3 / 5x5) ----
void biome_rgb(uint8_t bio, bool is_water, float& r, float& g, float& b) {
    if (is_water) { r = 0.19f; g = 0.56f; b = 0.86f; return; }
    switch (bio) {
        case 4:  r = 0.35f; g = 0.72f; b = 0.22f; break;
        case 5:  r = 0.36f; g = 0.58f; b = 0.38f; break;
        case 7:  r = 0.45f; g = 0.74f; b = 0.34f; break;
        case 27: r = 0.49f; g = 0.73f; b = 0.33f; break;
        default: r = 0.48f; g = 0.79f; b = 0.34f; break;
    }
}

uint32_t sample_biome_tint(const PaddedWorldView& world, int wx, int wz, bool is_water, int rad = 1) {
    float sr = 0, sg = 0, sb = 0;
    const int side = rad * 2 + 1;
    const float inv = 255.0f / static_cast<float>(side * side);
    for (int dz = -rad; dz <= rad; ++dz) {
        for (int dx = -rad; dx <= rad; ++dx) {
            float r, g, b;
            biome_rgb(world.get_biome(wx + dx, wz + dz), is_water, r, g, b);
            sr += r; sg += g; sb += b;
        }
    }
    const auto to8 = [&](float v) -> uint32_t {
        return static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(v * inv)), 0, 255));
    };
    return to8(sr) | (to8(sg) << 8u) | (to8(sb) << 16u);
}

static constexpr int kBucketFace[7] = {
    FACE_POS_X, FACE_POS_Y, FACE_POS_Z,
    FACE_NEG_X, FACE_NEG_Y, FACE_NEG_Z,
    6
};

float compute_bucket_plane(const std::vector<TexturedQuad>& quads, int b) {
    if (quads.empty() || b >= 6) return (b < 3) ? 1e9f : -1e9f;
    const int axis = b % 3;
    const bool is_pos = (b < 3);
    float best = is_pos ? 1e9f : -1e9f;
    for (const TexturedQuad& q : quads) {
        const float v0 = q.p0[axis];
        const float v1 = v0 + q.du[axis];
        const float v2 = v0 + q.dv[axis];
        const float v3 = v1 + q.dv[axis];
        if (is_pos) {
            best = std::min(best, std::min(std::min(v0, v1), std::min(v2, v3)));
        } else {
            best = std::max(best, std::max(std::max(v0, v1), std::max(v2, v3)));
        }
    }
    return best;
}

void compute_section_tight_aabb(const TexturedMeshData& md, int ox, int oy, int oz,
                                float& bx, float& by, float& bz,
                                float& ex, float& ey, float& ez) {
    float mnx = 1e9f, mny = 1e9f, mnz = 1e9f;
    float mxx = -1e9f, mxy = -1e9f, mxz = -1e9f;
    auto scan = [&](const std::vector<TexturedQuad>& qs, bool may_rise = false) {
        for (const TexturedQuad& q : qs) {
            if (may_rise && (q.layer_flags & (1u << 28u)) != 0u) mxy = std::max(mxy, q.p0[1] + 1.0f);
            const float x0 = q.p0[0], y0 = q.p0[1], z0 = q.p0[2];
            const float x1 = x0 + q.du[0], y1 = y0 + q.du[1], z1 = z0 + q.du[2];
            const float x2 = x0 + q.dv[0], y2 = y0 + q.dv[1], z2 = z0 + q.dv[2];
            const float x3 = x1 + q.dv[0], y3 = y1 + q.dv[1], z3 = z1 + q.dv[2];
            mnx = std::min(mnx, std::min(std::min(x0, x1), std::min(x2, x3)));
            mny = std::min(mny, std::min(std::min(y0, y1), std::min(y2, y3)));
            mnz = std::min(mnz, std::min(std::min(z0, z1), std::min(z2, z3)));
            mxx = std::max(mxx, std::max(std::max(x0, x1), std::max(x2, x3)));
            mxy = std::max(mxy, std::max(std::max(y0, y1), std::max(y2, y3)));
            mxz = std::max(mxz, std::max(std::max(z0, z1), std::max(z2, z3)));
        }
    };
    for (int f = 0; f < 7; ++f) scan(md.op_face[f], f == 6);
    scan(md.cutout_culled);
    scan(md.cutout);
    scan(md.flora);
    scan(md.translucent);
    if (mnx > mxx) {
        bx = static_cast<float>(ox) + 8.0f;
        by = static_cast<float>(oy) + 8.0f;
        bz = static_cast<float>(oz) + 8.0f;
        ex = 8.5f; ey = 8.5f; ez = 8.5f;
        return;
    }
    constexpr float kPad = 0.35f;
    mnx -= kPad; mny -= kPad; mnz -= kPad;
    mxx += kPad; mxy += kPad; mxz += kPad;
    bx = (mnx + mxx) * 0.5f; by = (mny + mxy) * 0.5f; bz = (mnz + mxz) * 0.5f;
    ex = (mxx - mnx) * 0.5f; ey = (mxy - mny) * 0.5f; ez = (mxz - mnz) * 0.5f;
}

uint32_t pack_layer_flags(uint16_t layer, uint16_t flags, uint32_t face,
                          bool ao_flip, bool is_cross, bool is_water_top, bool is_bevel = false) {
    return static_cast<uint32_t>(layer) |
           ((static_cast<uint32_t>(flags) & 0xFFu) << 16u) |
           ((face & 0x7u) << 24u) |
           (ao_flip ? (1u << 27u) : 0u) |
           (is_cross ? (1u << 28u) : 0u) |
           (is_water_top ? (1u << 29u) : 0u) |
           (is_bevel ? (1u << 30u) : 0u) |
           (((flags & TEX_FLAG_ANIMATED) != 0u) ? (1u << 31u) : 0u);
}

inline bool is_vertical_log_state(uint16_t st) {
    const int id = st >> 4;
    return (id == 17 || id == 162) && ((st & 12) == 0);
}

/// Corners of an upright log that can be rounded off: bit 0 is +X+Z, then -X+Z, -X-Z and +X-Z. Both sides next to a corner
/// must be open, so a thick trunk of several logs gets round edges on its outside only.
inline uint32_t round_log_corners(const PaddedWorldView& world, const BlockPalette& pal,
                                  uint16_t st, int wx, int wy, int wz, bool simple_mode = false) {
    if (simple_mode || !is_vertical_log_state(st)) return 0u;
    const bool px = !pal.occludes_for_state(world.get_block_state(wx + 1, wy, wz)), nx = !pal.occludes_for_state(world.get_block_state(wx - 1, wy, wz));
    const bool pz = !pal.occludes_for_state(world.get_block_state(wx, wy, wz + 1)), nz = !pal.occludes_for_state(world.get_block_state(wx, wy, wz - 1));
    return (px && pz ? 1u : 0u) | (nx && pz ? 2u : 0u) | (nx && nz ? 4u : 0u) | (px && nz ? 8u : 0u);
}
inline bool is_rounded_log_at(const PaddedWorldView& world, const BlockPalette& pal,
                              uint16_t st, int wx, int wy, int wz, bool simple_mode = false) {
    return round_log_corners(world, pal, st, wx, wy, wz, simple_mode) != 0u;
}

inline uint32_t hash_block(int x, int y, int z) {
    uint32_t h = static_cast<uint32_t>(x) * 374761393u ^
                 static_cast<uint32_t>(y) * 668265263u ^
                 static_cast<uint32_t>(z) * 2147483647u;
    h = (h ^ (h >> 13u)) * 1274126177u;
    return h ^ (h >> 16u);
}

inline bool is_ao_solid(const PaddedWorldView& w, const BlockPalette& pal, int wx, int wy, int wz) {
    return pal.occludes_for_state(w.get_block_state(wx, wy, wz));
}

inline int vertex_ao(bool side1, bool side2, bool corner) {
    if (side1 && side2) return 0;
    return 3 - (side1 ? 1 : 0) - (side2 ? 1 : 0) - (corner ? 1 : 0);
}

// Exact vanilla 1.8.9 useNeighborBrightness: real servers store sky=0,blk=0 inside slabs/stairs/farmland/snow/chests!
inline void sample_effective_light(const PaddedWorldView& w, const BlockPalette& pal,
                                   int wx, int wy, int wz, int& out_sky, int& out_blk) {
    int s = w.get_sky_light(wx, wy, wz);
    int b = w.get_block_light(wx, wy, wz);
    const uint16_t st = w.get_block_state(wx, wy, wz);
    const bool is_partial = (st != 0u) && !pal.occludes_for_state(st);
    if (is_partial) {
        if (!pal.occludes_for_state(w.get_block_state(wx, wy + 1, wz))) {
            s = std::max(s, static_cast<int>(w.get_sky_light(wx, wy + 1, wz)));
            b = std::max(b, static_cast<int>(w.get_block_light(wx, wy + 1, wz)));
        }
    }
    if (s == 0 && b == 0 && (st == 0u || is_partial)) {
        static constexpr int kD6[6][3] = {
            {0, 1, 0}, {1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}, {0, -1, 0}
        };
        for (const auto& d : kD6) {
            const int nx = wx + d[0], ny = wy + d[1], nz = wz + d[2];
            if (!pal.occludes_for_state(w.get_block_state(nx, ny, nz))) {
                s = std::max(s, static_cast<int>(w.get_sky_light(nx, ny, nz)));
                b = std::max(b, static_cast<int>(w.get_block_light(nx, ny, nz)));
            }
        }
    }
    out_sky = s;
    out_blk = b;
}

inline void sample_corner_light(const PaddedWorldView& w, const BlockPalette& pal,
                                int bx, int by, int bz,
                                int sx, int sy, int sz,
                                int nx, int ny, int nz,
                                int& out_sky, int& out_blk, int& out_ao) {
    const int fx = bx + nx, fy = by + ny, fz = bz + nz;
    int px = 0, py = 0, pz = 0, qx = 0, qy = 0, qz = 0;
    if (nx != 0)      { py = sy; qz = sz; }
    else if (ny != 0) { px = sx; qz = sz; }
    else              { px = sx; py = sy; }
    const bool s1 = is_ao_solid(w, pal, fx + px, fy + py, fz + pz);
    const bool s2 = is_ao_solid(w, pal, fx + qx, fy + qy, fz + qz);
    const bool cr = is_ao_solid(w, pal, fx + px + qx, fy + py + qy, fz + pz + qz);
    out_ao = vertex_ao(s1, s2, cr);
    int sum_sky = 0, sum_blk = 0;
    sample_effective_light(w, pal, fx, fy, fz, sum_sky, sum_blk);
    int cnt = 1;
    if (!s1) { int cs = 0, cb = 0; sample_effective_light(w, pal, fx + px, fy + py, fz + pz, cs, cb); sum_sky += cs; sum_blk += cb; ++cnt; }
    if (!s2) { int cs = 0, cb = 0; sample_effective_light(w, pal, fx + qx, fy + qy, fz + qz, cs, cb); sum_sky += cs; sum_blk += cb; ++cnt; }
    if (!(s1 && s2) && !cr) {
        int cs = 0, cb = 0;
        sample_effective_light(w, pal, fx + px + qx, fy + py + qy, fz + pz + qz, cs, cb);
        sum_sky += cs; sum_blk += cb;
        ++cnt;
    }
    out_sky = sum_sky / cnt;
    out_blk = sum_blk / cnt;
}

void emit_box_face(std::vector<TexturedQuad>& dst,
                   float x0, float y0, float z0,
                   float x1, float y1, float z1,
                   uint32_t face, uint16_t layer, uint16_t flags,
                   uint32_t sky_blk, uint32_t ao_tint,
                   float u0, float v0, float du_uv, float dv_uv,
                   bool ao_flip = false, bool is_water_top = false) {
    TexturedQuad q{};
    switch (face) {
        case FACE_POS_X:
            q.p0[0] = x1; q.p0[1] = y1; q.p0[2] = z1;
            q.du[0] = 0;  q.du[1] = 0;  q.du[2] = -(z1 - z0);
            q.dv[0] = 0;  q.dv[1] = -(y1 - y0); q.dv[2] = 0;
            break;
        case FACE_NEG_X:
            q.p0[0] = x0; q.p0[1] = y1; q.p0[2] = z0;
            q.du[0] = 0;  q.du[1] = 0;  q.du[2] = (z1 - z0);
            q.dv[0] = 0;  q.dv[1] = -(y1 - y0); q.dv[2] = 0;
            break;
        case FACE_POS_Z:
            q.p0[0] = x0; q.p0[1] = y1; q.p0[2] = z1;
            q.du[0] = (x1 - x0); q.du[1] = 0; q.du[2] = 0;
            q.dv[0] = 0; q.dv[1] = -(y1 - y0); q.dv[2] = 0;
            break;
        case FACE_NEG_Z:
            q.p0[0] = x1; q.p0[1] = y1; q.p0[2] = z0;
            q.du[0] = -(x1 - x0); q.du[1] = 0; q.du[2] = 0;
            q.dv[0] = 0; q.dv[1] = -(y1 - y0); q.dv[2] = 0;
            break;
        case FACE_POS_Y:
            q.p0[0] = x0; q.p0[1] = y1; q.p0[2] = z0;
            q.du[0] = (x1 - x0); q.du[1] = 0; q.du[2] = 0;
            q.dv[0] = 0; q.dv[1] = 0; q.dv[2] = (z1 - z0);
            break;
        default:
            q.p0[0] = x0; q.p0[1] = y0; q.p0[2] = z1;
            q.du[0] = (x1 - x0); q.du[1] = 0; q.du[2] = 0;
            q.dv[0] = 0; q.dv[1] = 0; q.dv[2] = -(z1 - z0);
            break;
    }
    q.layer_flags = pack_layer_flags(layer, flags, face, ao_flip, false, is_water_top);
    q.sky_blk = sky_blk;
    q.ao_tint = ao_tint;
    q.uv0[0] = u0; q.uv0[1] = v0;
    q.uv_size[0] = du_uv; q.uv_size[1] = dv_uv;
    dst.push_back(q);
}

void emit_full_box(TexturedMeshData& dst_mesh, uint8_t fallback_kind, uint16_t st,
                   float x0, float y0, float z0, float x1, float y1, float z1,
                   const BlockPalette& pal, uint32_t sky_blk, uint32_t ao_tint,
                   bool uv_by_world = true,
                   const PaddedWorldView* cull_world = nullptr, int wx = 0, int wy = 0, int wz = 0,
                   uint8_t skip_face_mask = 0u) {
    // Route sub-boxes by their OWN block state kind (fixes opaque parts of levers/banners/tripwire hooks going to cutout!)
    const uint8_t sub_kind = pal.kind_for_state(st);
    const uint8_t box_kind = (sub_kind != BLK_KIND_AIR) ? sub_kind : fallback_kind;
    const uint8_t self_shape = pal.shape_for_state(st);
    const float sx = x1 - x0, sy = y1 - y0, sz = z1 - z0;
    const bool tall_or_neg = (sx > 1.001f || sy > 1.001f || sz > 1.001f ||
                              (cull_world && y0 < static_cast<float>(wy) - 0.001f));
    const bool world_uv = uv_by_world && !tall_or_neg;
    for (uint32_t f = 0; f < 6u; ++f) {
        if ((skip_face_mask & (1u << f)) != 0u) continue;
        if (cull_world) {
            bool touches = false;
            int nx = wx, ny = wy, nz = wz;
            if (f == FACE_POS_X && x1 >= static_cast<float>(wx + 1) - 0.001f) { touches = true; ++nx; }
            else if (f == FACE_NEG_X && x0 <= static_cast<float>(wx) + 0.001f) { touches = true; --nx; }
            else if (f == FACE_POS_Y && y1 >= static_cast<float>(wy + 1) - 0.001f) { touches = true; ++ny; }
            else if (f == FACE_NEG_Y && y0 <= static_cast<float>(wy) + 0.001f) { touches = true; --ny; }
            else if (f == FACE_POS_Z && z1 >= static_cast<float>(wz + 1) - 0.001f) { touches = true; ++nz; }
            else if (f == FACE_NEG_Z && z0 <= static_cast<float>(wz) + 0.001f) { touches = true; --nz; }
            if (touches) {
                const uint16_t nst = cull_world->get_block_state(nx, ny, nz);
                if (pal.occludes_for_state(nst)) continue;
                if (f != FACE_POS_Y && f != FACE_NEG_Y) {
                    const uint8_t ns = pal.shape_for_state(nst);
                    if (self_shape == SHAPE_SLAB_BOTTOM &&
                        (ns == SHAPE_SLAB_BOTTOM || (ns == SHAPE_STAIR && (nst & 4u) == 0u))) continue;
                    if (self_shape == SHAPE_SLAB_TOP &&
                        (ns == SHAPE_SLAB_TOP || (ns == SHAPE_STAIR && (nst & 4u) != 0u))) continue;
                    if (self_shape == SHAPE_CARPET && ns == SHAPE_CARPET) continue;
                    if (self_shape == SHAPE_SNOW_LAYER && ns == SHAPE_SNOW_LAYER && (nst & 7u) >= (st & 7u)) continue;
                }
            }
        }
        const uint16_t layer = pal.layer_for_face(st, f);
        if (layer == 0xFFFFu) continue;
        const uint16_t fl = pal.flags_for_face(st, f);
        float du = 1.0f, dv = 1.0f, u0 = 0.0f, v0 = 0.0f;
        if (world_uv) {
            if (f == FACE_POS_X || f == FACE_NEG_X) {
                u0 = std::clamp(z0 - std::floor(z0), 0.0f, 1.0f); du = sz;
                v0 = std::clamp(1.0f - (y1 - std::floor(y0)), 0.0f, 1.0f); dv = sy;
            } else if (f == FACE_POS_Z || f == FACE_NEG_Z) {
                u0 = std::clamp(x0 - std::floor(x0), 0.0f, 1.0f); du = sx;
                v0 = std::clamp(1.0f - (y1 - std::floor(y0)), 0.0f, 1.0f); dv = sy;
            } else {
                u0 = std::clamp(x0 - std::floor(x0), 0.0f, 1.0f); du = sx;
                v0 = std::clamp(z0 - std::floor(z0), 0.0f, 1.0f); dv = sz;
            }
        }
        auto& dst = (box_kind == BLK_KIND_CUTOUT) ? dst_mesh.cutout
                  : (box_kind == BLK_KIND_TRANSLUCENT) ? dst_mesh.translucent
                  : dst_mesh.op_face[f];
        emit_box_face(dst, x0, y0, z0, x1, y1, z1, f, layer, fl, sky_blk, ao_tint, u0, v0, du, dv);
    }
}

uint32_t uniform_light_pack(int sky, int blk) {
    const uint32_t s = static_cast<uint32_t>(std::clamp(sky, 0, 15));
    const uint32_t b = static_cast<uint32_t>(std::clamp(blk, 0, 15));
    const uint32_t s4 = s | (s << 4u) | (s << 8u) | (s << 12u);
    const uint32_t b4 = b | (b << 4u) | (b << 8u) | (b << 12u);
    return s4 | (b4 << 16u);
}

uint32_t uniform_ao_tint(int ao, uint32_t tint_rgb) {
    const uint32_t a = static_cast<uint32_t>(std::clamp(ao, 0, 3));
    const uint32_t a4 = a | (a << 2u) | (a << 4u) | (a << 6u);
    return a4 | (tint_rgb << 8u);
}

constexpr float kGlassFrame = 1.0f / 16.0f;  // width of the frame in glass textures

/// Smooth terrain: where natural ground steps up or down by one block, the corners of its surface meet halfway.
/// All blocks around a corner work out the same height for it, so the surface has no gaps.
struct NaturalSlopes {
    const PaddedWorldView& world;
    const BlockPalette& pal;

    static bool earth(uint16_t st) {
        const int id = st >> 4;
        return id == 2 || id == 3 || id == 12 || id == 13 || id == 80 || id == 82 || id == 110;
    }
    /// Nothing above that would show the ground moving away from it. Plants move along.
    bool open(uint16_t st) const { return st == 0u || (pal.shape_for_state(st) == SHAPE_CROSS && (st >> 4) != 30); }
    bool surface(int x, int y, int z) const { return earth(world.get_block_state(x, y, z)) && open(world.get_block_state(x, y + 1, z)); }

    /// How far the corner at (x, z) of the surface on top of block layer y moves, 0 where it stays.
    float corner(int x, int y, int z) const {
        int lo = 1, hi = -1, sum = 0;
        for (int i = 0; i < 4; ++i) {
            const int cx = x - (i & 1), cz = z - (i >> 1);
            const uint16_t here = world.get_block_state(cx, y, cz), above = world.get_block_state(cx, y + 1, cz);
            int level = 0;
            if (earth(above)) {
                if (!open(world.get_block_state(cx, y + 2, cz))) return 0.0f;
                level = 1;
            } else if (!open(above)) return 0.0f;
            else if (earth(here)) level = 0;
            else if (open(here) && earth(world.get_block_state(cx, y - 1, cz))) level = -1;
            else return 0.0f;
            lo = std::min(lo, level);
            hi = std::max(hi, level);
            sum += level;
        }
        return hi - lo > 1 ? 0.0f : static_cast<float>(sum) * 0.25f;
    }
    /// Corners of a block's surface: (x,z), (x,z+1), (x+1,z), (x+1,z+1). False when it stays flat.
    bool shape(int x, int y, int z, float (&h)[4]) const {
        if (!surface(x, y, z)) return false;
        for (int i = 0; i < 4; ++i) h[i] = corner(x + (i >> 1), y, z + (i & 1));
        return h[0] != 0.0f || h[1] != 0.0f || h[2] != 0.0f || h[3] != 0.0f;
    }
    /// What stands on the middle of this block moves by that much.
    float middle(int x, int y, int z) const {
        float h[4];
        return shape(x, y, z, h) ? (h[0] + h[1] + h[2] + h[3]) * 0.25f : 0.0f;
    }
    /// The two corners of a side, left and right as seen from outside. False when neither moves.
    static bool side(const float (&h)[4], uint32_t face, float& left, float& right) {
        switch (face) {
            case FACE_POS_X: left = h[3]; right = h[2]; break;
            case FACE_NEG_X: left = h[0]; right = h[1]; break;
            case FACE_POS_Z: left = h[1]; right = h[3]; break;
            case FACE_NEG_Z: left = h[2]; right = h[0]; break;
            default: return false;
        }
        return left != 0.0f || right != 0.0f;
    }
};

/// An upright log with its free corners cut off, `n` blocks tall.
void emit_round_log(const PaddedWorldView& world, const BlockPalette& pal,
                    uint16_t st, int wx, int wy, int wz, int n, uint32_t corners, TexturedMeshData& out) {
    constexpr float c = 0.27f;
    const float fx = static_cast<float>(wx), fy = static_cast<float>(wy), fz = static_cast<float>(wz);
    const uint16_t bark = pal.layer_for_face(st, FACE_POS_Z), bark_flags = pal.flags_for_face(st, FACE_POS_Z);
    if (bark == 0xFFFFu) return;
    const uint16_t below = world.get_block_state(wx, wy - 1, wz), above = world.get_block_state(wx, wy + n, wz);
    const bool stands = pal.occludes_for_state(below) && !is_vertical_log_state(below);
    auto light_at = [&](int dx, int dy, int dz) {
        return uniform_light_pack(world.get_sky_light(wx + dx, wy + dy, wz + dz), world.get_block_light(wx + dx, wy + dy, wz + dz));
    };
    auto cut = [&](uint32_t i) { return (corners >> i) & 1u ? c : 0.0f; };
    auto upright = [&](float px, float pz, float dx, float dz, float u0, float du, uint32_t dir, bool bevel, uint32_t light) {
        auto& dst = out.op_face[bevel ? 6u : dir];
        // The lowest block is darker where it meets the ground
        const int first = stands ? 1 : 0;
        for (int part = 0; part < 2; ++part) {
            const int y0 = part == 0 ? 0 : first, y1 = part == 0 ? first : n;
            if (y0 == y1) continue;
            TexturedQuad q{};
            q.p0[0] = px; q.p0[1] = fy + static_cast<float>(y1); q.p0[2] = pz;
            q.du[0] = dx; q.du[2] = dz;
            q.dv[1] = -static_cast<float>(y1 - y0);
            q.layer_flags = pack_layer_flags(bark, bark_flags, dir, false, false, false, bevel);
            q.sky_blk = light;
            q.ao_tint = (part == 0 ? 0x77u : 0xFFu) | (0xFFFFFFu << 8u);
            q.uv0[0] = u0; q.uv_size[0] = du; q.uv_size[1] = static_cast<float>(y1 - y0);
            dst.push_back(q);
        }
    };
    const uint32_t lpx = light_at(1, 0, 0), lnx = light_at(-1, 0, 0), lpz = light_at(0, 0, 1), lnz = light_at(0, 0, -1);
    auto open = [&](int dx, int dz) { return !pal.occludes_for_state(world.get_block_state(wx + dx, wy, wz + dz)); };
    // Once around the trunk. The bark runs on across the corners without a seam.
    if (open(0, 1)) upright(fx + cut(1), fz + 1.0f, 1.0f - cut(1) - cut(0), 0.0f, cut(1), 1.0f - cut(1) - cut(0), FACE_POS_Z, false, lpz);
    if (open(1, 0)) upright(fx + 1.0f, fz + 1.0f - cut(0), 0.0f, -(1.0f - cut(0) - cut(3)), cut(0), 1.0f - cut(0) - cut(3), FACE_POS_X, false, lpx);
    if (open(0, -1)) upright(fx + 1.0f - cut(3), fz, -(1.0f - cut(3) - cut(2)), 0.0f, cut(3), 1.0f - cut(3) - cut(2), FACE_NEG_Z, false, lnz);
    if (open(-1, 0)) upright(fx, fz + cut(2), 0.0f, 1.0f - cut(2) - cut(1), cut(2), 1.0f - cut(2) - cut(1), FACE_NEG_X, false, lnx);
    if (corners & 1u) upright(fx + 1.0f - c, fz + 1.0f, c, -c, 1.0f - c, 2.0f * c, 0u, true, lpx);
    if (corners & 2u) upright(fx, fz + 1.0f - c, c, c, 1.0f - c, 2.0f * c, 1u, true, lnx);
    if (corners & 4u) upright(fx + c, fz, -c, c, 1.0f - c, 2.0f * c, 2u, true, lnz);
    if (corners & 8u) upright(fx + 1.0f, fz + c, -c, -c, 1.0f - c, 2.0f * c, 3u, true, lpx);

    for (const bool top : {false, true}) {
        const uint16_t next = top ? above : below;
        const uint32_t face = top ? FACE_POS_Y : FACE_NEG_Y;
        const float y = top ? fy + static_cast<float>(n) : fy;
        if (is_vertical_log_state(next)) {
            // Where this trunk keeps a corner that the next one has cut off, or the other way round, a piece of the cut shows
            const uint32_t others = round_log_corners(world, pal, next, wx, top ? wy + n : wy - 1, wz);
            const uint16_t l = pal.layer_for_face(st, face), fl = pal.flags_for_face(st, face), nl = pal.layer_for_face(next, top ? FACE_NEG_Y : FACE_POS_Y);
            for (uint32_t i = 0; i < 4u; ++i) {
                const bool px = i == 0u || i == 3u, pz = i < 2u, mine = ((corners >> i) & 1u) == 0u, theirs = ((others >> i) & 1u) == 0u;
                const float x0 = px ? 1.0f - c : 0.0f, z0 = pz ? 1.0f - c : 0.0f;
                if (mine && !theirs && l != 0xFFFFu) {
                    emit_box_face(out.op_face[face], fx + x0, top ? y - 1.0f : y, fz + z0, fx + x0 + c, top ? y : y + 1.0f, fz + z0 + c, face, l, fl,
                                  light_at(px ? 1 : -1, top ? n : -1, 0), uniform_ao_tint(2, 0xFFFFFFu), x0, top ? z0 : 1.0f - z0 - c, c, c);
                } else if (!mine && others == 0u && nl != 0xFFFFu) {
                    // A trunk without any cut is an ordinary block and does not know about this one
                    const uint32_t back = top ? FACE_NEG_Y : FACE_POS_Y;
                    emit_box_face(out.op_face[back], fx + x0, top ? y : y - 1.0f, fz + z0, fx + x0 + c, top ? y + 1.0f : y, fz + z0 + c, back, nl, pal.flags_for_face(next, back),
                                  light_at(px ? 1 : -1, top ? n - 1 : 0, 0), uniform_ao_tint(1, 0xFFFFFFu), x0, top ? 1.0f - z0 - c : z0, c, c);
                }
            }
            continue;
        }
        if (pal.occludes_for_state(next)) {
            // That block hides its side behind a full cube, but the cut corners leave it in view
            const uint32_t seen = top ? FACE_NEG_Y : FACE_POS_Y;
            const uint16_t l = pal.layer_for_face(next, seen), fl = pal.flags_for_face(next, seen);
            if (l == 0xFFFFu) continue;
            const uint32_t tint = (fl & TEX_FLAG_BIOME_TINT) != 0u ? sample_biome_tint(world, wx, wz, false, 1) : 0xFFFFFFu;
            emit_box_face(out.op_face[seen], fx, top ? y : y - 1.0f, fz, fx + 1.0f, top ? y + 1.0f : y, fz + 1.0f, seen, l, fl, lpx, uniform_ao_tint(1, tint), 0.0f, 0.0f, 1.0f, 1.0f);
            continue;
        }
        const uint16_t l = pal.layer_for_face(st, face), fl = pal.flags_for_face(st, face);
        if (l == 0xFFFFu) continue;
        const uint32_t light = light_at(0, top ? n : -1, 0), ao = uniform_ao_tint(3, 0xFFFFFFu);
        auto flat = [&](float x0, float z0, float x1, float z1) {
            emit_box_face(out.op_face[face], fx + x0, y - 1.0f + (top ? 0.0f : 1.0f), fz + z0, fx + x1, y + (top ? 0.0f : 1.0f), fz + z1, face, l, fl, light, ao,
                          x0, top ? z0 : 1.0f - z1, x1 - x0, z1 - z0);
        };
        flat(c, 0.0f, 1.0f - c, 1.0f);
        flat(0.0f, c, c, 1.0f - c);
        flat(1.0f - c, c, 1.0f, 1.0f - c);
        for (uint32_t i = 0; i < 4u; ++i) {
            const bool px = i == 0u || i == 3u, pz = i < 2u;
            const float xi = px ? 1.0f - c : c, zi = pz ? 1.0f - c : c, xo = px ? 1.0f : 0.0f, zo = pz ? 1.0f : 0.0f;
            if (((corners >> i) & 1u) == 0u) {
                flat(std::min(xi, xo), std::min(zi, zo), std::max(xi, xo), std::max(zi, zo));
                continue;
            }
            // Bark along the cut and the rings behind it. It lies a hair above the other pieces, which it overlaps.
            const bool forward = (px == pz) == top;
            TexturedQuad q{};
            q.p0[0] = fx + (forward ? xo : xi);
            q.p0[1] = y + (top ? 0.0008f : -0.0008f);
            q.p0[2] = fz + (forward ? zi : zo);
            q.du[0] = forward ? xi - xo : xo - xi;
            q.du[2] = forward ? zo - zi : zi - zo;
            q.dv[0] = (xi - xo) * 0.5f;
            q.dv[2] = (zi - zo) * 0.5f;
            q.layer_flags = pack_layer_flags(l, fl, face, false, false, false);
            q.sky_blk = light;
            q.ao_tint = ao;
            q.uv0[0] = 0.5f - c * 0.70710678f;
            q.uv_size[0] = c * 1.41421356f;
            q.uv_size[1] = c * 0.70710678f;
            out.op_face[face].push_back(q);
        }
    }
}

void compute_face_lighting(const PaddedWorldView& world, const BlockPalette& pal,
                           int wx, int wy, int wz, uint32_t face, uint32_t tint_rgb,
                           uint32_t& out_sky_blk, uint32_t& out_ao_tint, bool& out_flip) {
    static constexpr int kN[6][3] = {
        {1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}
    };
    static constexpr int kS[6][4][3] = {
        {{0, +1, +1}, {0, -1, +1}, {0, +1, -1}, {0, -1, -1}},
        {{0, +1, -1}, {0, -1, -1}, {0, +1, +1}, {0, -1, +1}},
        {{-1, 0, -1}, {-1, 0, +1}, {+1, 0, -1}, {+1, 0, +1}},
        {{-1, 0, +1}, {-1, 0, -1}, {+1, 0, +1}, {+1, 0, -1}},
        {{-1, +1, 0}, {-1, -1, 0}, {+1, +1, 0}, {+1, -1, 0}},
        {{+1, +1, 0}, {+1, -1, 0}, {-1, +1, 0}, {-1, -1, 0}},
    };
    int sky[4]{}, blk[4]{}, ao[4]{};
    for (int i = 0; i < 4; ++i) {
        sample_corner_light(world, pal, wx, wy, wz,
                            kS[face][i][0], kS[face][i][1], kS[face][i][2],
                            kN[face][0], kN[face][1], kN[face][2],
                            sky[i], blk[i], ao[i]);
    }
    uint32_t s_pack = 0, b_pack = 0, a_pack = 0;
    for (int i = 0; i < 4; ++i) {
        s_pack |= (static_cast<uint32_t>(sky[i]) & 0xFu) << (i * 4);
        b_pack |= (static_cast<uint32_t>(blk[i]) & 0xFu) << (i * 4);
        a_pack |= (static_cast<uint32_t>(ao[i]) & 0x3u) << (i * 2);
    }
    out_sky_blk = s_pack | (b_pack << 16u);
    out_ao_tint = a_pack | (tint_rgb << 8u);
    out_flip = (ao[0] + ao[3] > ao[1] + ao[2]);
}

bool cube_face_visible(const PaddedWorldView& world, const BlockPalette& pal,
                       uint16_t self_st, uint8_t self_kind,
                       int nx, int ny, int nz) {
    const uint16_t nst = world.get_block_state(nx, ny, nz);
    const uint8_t nkind = pal.kind_for_state(nst);
    if (nkind == BLK_KIND_AIR) return true;
    if (self_kind == BLK_KIND_OPAQUE) return !pal.occludes_for_state(nst);
    if (self_kind == BLK_KIND_CUTOUT) {
        if (pal.occludes_for_state(nst)) return false;
        const int sid = self_st >> 4, nid = nst >> 4;
        if ((sid == 18 || sid == 161) && (nid == 18 || nid == 161)) return false;
        if (sid == 20 && nid == 20) return false;
        return true;
    }
    if (pal.occludes_for_state(nst)) return false;
    return (nst >> 4) != (self_st >> 4);
}

void downsample_mip(const uint8_t* src, uint32_t sw, uint32_t sh, uint8_t* dst,
                    bool is_srgb, bool is_normal) {
    const uint32_t dw = std::max(1u, sw >> 1u);
    const uint32_t dh = std::max(1u, sh >> 1u);
    auto srgb_to_lin = [](uint8_t v) -> float { return std::pow(v / 255.0f, 2.2f); };
    auto lin_to_srgb = [](float v) -> uint8_t {
        return static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(std::pow(std::clamp(v, 0.0f, 1.0f), 1.0f / 2.2f) * 255.0f)), 0, 255));
    };
    for (uint32_t y = 0; y < dh; ++y) {
        for (uint32_t x = 0; x < dw; ++x) {
            const uint32_t sx0 = std::min(x * 2u, sw - 1u), sx1 = std::min(x * 2u + 1u, sw - 1u);
            const uint32_t sy0 = std::min(y * 2u, sh - 1u), sy1 = std::min(y * 2u + 1u, sh - 1u);
            const uint8_t* p00 = src + (sy0 * sw + sx0) * 4u;
            const uint8_t* p10 = src + (sy0 * sw + sx1) * 4u;
            const uint8_t* p01 = src + (sy1 * sw + sx0) * 4u;
            const uint8_t* p11 = src + (sy1 * sw + sx1) * 4u;
            uint8_t* out = dst + (y * dw + x) * 4u;
            if (is_srgb) {
                for (int c = 0; c < 3; ++c) {
                    out[c] = lin_to_srgb(0.25f * (srgb_to_lin(p00[c]) + srgb_to_lin(p10[c]) +
                                                  srgb_to_lin(p01[c]) + srgb_to_lin(p11[c])));
                }
                out[3] = static_cast<uint8_t>((p00[3] + p10[3] + p01[3] + p11[3] + 2u) >> 2u);
            } else if (is_normal) {
                float nx = 0, ny = 0, nz = 0, ao = 0, h = 0;
                const uint8_t* ps[4] = {p00, p10, p01, p11};
                for (int i = 0; i < 4; ++i) {
                    const float tx = ps[i][0] / 127.5f - 1.0f;
                    const float ty = ps[i][1] / 127.5f - 1.0f;
                    const float tz = std::sqrt(std::max(0.0f, 1.0f - tx * tx - ty * ty));
                    nx += tx; ny += ty; nz += tz; ao += ps[i][2]; h += ps[i][3];
                }
                const float inv = 1.0f / std::max(1e-4f, std::sqrt(nx * nx + ny * ny + nz * nz));
                out[0] = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround((nx * inv * 0.5f + 0.5f) * 255.0f)), 0, 255));
                out[1] = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround((ny * inv * 0.5f + 0.5f) * 255.0f)), 0, 255));
                out[2] = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(ao * 0.25f)), 0, 255));
                out[3] = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(h * 0.25f)), 0, 255));
            } else {
                for (int c = 0; c < 4; ++c) {
                    out[c] = static_cast<uint8_t>((p00[c] + p10[c] + p01[c] + p11[c] + 2u) >> 2u);
                }
            }
        }
    }
}

void compute_sun_and_sky(float time_ticks, int dim, float wetness, float snow_amount,
                         Vec3& sun_dir, Vec3& sun_col,
                         Vec3& sky_zen, Vec3& sky_hor, Vec3& ground_col, float& day_factor) {
    if (dim == -1) {
        sun_dir = {0.0f, 1.0f, 0.0f};
        sun_col = {0.32f, 0.14f, 0.10f};
        sky_zen = {0.14f, 0.025f, 0.022f};
        sky_hor = {0.28f, 0.045f, 0.025f};
        ground_col = {0.14f, 0.03f, 0.015f};
        day_factor = 0.0f;
        return;
    }
    if (dim == 1) {
        sun_dir = {0.2f, 0.9f, -0.3f};
        sun_col = {0.35f, 0.25f, 0.52f};
        sky_zen = {0.03f, 0.012f, 0.06f};
        sky_hor = {0.08f, 0.035f, 0.15f};
        ground_col = {0.03f, 0.02f, 0.05f};
        day_factor = 0.0f;
        return;
    }
    const float t = std::fmod(std::max(0.0f, time_ticks), 24000.0f) / 24000.0f;
    const float ang = t * 2.0f * kPi;
    sun_dir = normalize({std::cos(ang) * 0.68f, std::sin(ang), -0.58f});
    const float h = sun_dir.y;
    day_factor = std::clamp((h + 0.08f) / 0.35f, 0.0f, 1.0f);
    const float sunset = std::clamp(1.0f - std::fabs(h - 0.12f) / 0.30f, 0.0f, 1.0f) *
                         std::clamp((h + 0.15f) / 0.15f, 0.0f, 1.0f);
    if (day_factor > 0.05f) {
        const Vec3 day_zen{0.05f, 0.20f, 0.72f};
        const Vec3 day_hor{0.42f, 0.62f, 0.88f};
        const Vec3 gold_zen{0.11f, 0.16f, 0.42f};
        const Vec3 gold_hor{1.15f, 0.45f, 0.18f};
        const Vec3 night_zen{0.008f, 0.015f, 0.042f};
        const Vec3 night_hor{0.022f, 0.036f, 0.075f};
        Vec3 zen{day_zen.x * (1 - sunset) + gold_zen.x * sunset,
                 day_zen.y * (1 - sunset) + gold_zen.y * sunset,
                 day_zen.z * (1 - sunset) + gold_zen.z * sunset};
        Vec3 hor{day_hor.x * (1 - sunset) + gold_hor.x * sunset,
                 day_hor.y * (1 - sunset) + gold_hor.y * sunset,
                 day_hor.z * (1 - sunset) + gold_hor.z * sunset};
        sky_zen = night_zen * (1 - day_factor) + zen * day_factor;
        sky_hor = night_hor * (1 - day_factor) + hor * day_factor;
        // Strong enough that a sunlit face shows about the pack's own color, not a washed-out one
        const Vec3 day_sun{1.72f, 1.55f, 1.30f};
        const Vec3 gold_sun{2.10f, 0.95f, 0.38f};
        sun_col = (day_sun * (1 - sunset) + gold_sun * sunset) * day_factor;
        ground_col = Vec3{0.14f, 0.13f, 0.10f} * day_factor + Vec3{0.01f, 0.012f, 0.02f};
    } else {
        sky_zen = {0.007f, 0.014f, 0.042f};
        sky_hor = {0.020f, 0.034f, 0.074f};
        sun_dir = normalize(Vec3{-sun_dir.x, std::max(0.25f, -sun_dir.y), -sun_dir.z});
        sun_col = {0.18f, 0.25f, 0.44f};
        ground_col = {0.008f, 0.010f, 0.018f};
    }
    if (wetness > 0.01f) {
        const float w = std::clamp(wetness, 0.0f, 1.0f);
        const float dl = 0.22f + 0.78f * day_factor;
        const Vec3 rain_zen{0.08f * dl, 0.11f * dl, 0.16f * dl};
        const Vec3 rain_hor{0.21f * dl, 0.25f * dl, 0.31f * dl};
        sky_zen = sky_zen * (1.0f - w * 0.85f) + rain_zen * (w * 0.85f);
        sky_hor = sky_hor * (1.0f - w * 0.85f) + rain_hor * (w * 0.85f);
        sun_col = sun_col * (1.0f - w * 0.78f);
        ground_col = Vec3{ground_col.x * 0.82f, ground_col.y * 0.90f, ground_col.z * 1.08f};
    } else if (snow_amount > 0.01f) {
        const float s = std::clamp(snow_amount, 0.0f, 1.0f);
        const float dl = 0.25f + 0.75f * day_factor;
        const Vec3 snow_zen{0.22f * dl, 0.30f * dl, 0.42f * dl};
        const Vec3 snow_hor{0.46f * dl, 0.54f * dl, 0.64f * dl};
        sky_zen = sky_zen * (1.0f - s * 0.52f) + snow_zen * (s * 0.52f);
        sky_hor = sky_hor * (1.0f - s * 0.52f) + snow_hor * (s * 0.52f);
        sun_col = sun_col * (1.0f - s * 0.18f);
    }
}

// SKY-02 / OF-24: selectable pack-style skyboxes applied as gradient re-tints of the procedural dome.
void apply_skybox_mode(int mode, int dim, float day_factor, float time_sec, Vec3& zen, Vec3& hor) {
    if (mode <= 0 || dim != 0) return;
    const float night = 1.0f - day_factor;
    auto mixv = [](const Vec3& a, const Vec3& b, float k) { return a * (1.0f - k) + b * k; };
    if (mode == 1) {         // permanent golden-hour palette
        const float k = 0.78f;
        zen = mixv(zen, Vec3{0.12f, 0.15f, 0.40f} * (0.35f + 0.65f * day_factor), k);
        hor = mixv(hor, Vec3{1.05f, 0.46f, 0.20f} * (0.30f + 0.70f * day_factor), k);
    } else if (mode == 2) {  // aurora: green/teal ribbons breathing over the night zenith
        const float pulse = 0.65f + 0.35f * std::sin(time_sec * 0.35f);
        zen = zen + Vec3{0.010f, 0.085f, 0.050f} * (night * pulse);
        hor = hor + Vec3{0.015f, 0.060f, 0.055f} * (night * pulse);
        zen = mixv(zen, Vec3{0.03f, 0.22f, 0.50f}, 0.12f * day_factor);
    } else if (mode == 3) {  // nebula: violet / magenta night, pinkish dusk
        zen = zen + Vec3{0.085f, 0.020f, 0.130f} * night;
        hor = hor + Vec3{0.140f, 0.030f, 0.105f} * night;
        zen = mixv(zen, Vec3{0.28f, 0.14f, 0.55f}, 0.20f * day_factor);
        hor = mixv(hor, Vec3{0.80f, 0.52f, 0.78f}, 0.16f * day_factor);
    }
}

void emit_tilted_box(std::vector<TexturedQuad>& dst,
                     float bx, float by, float bz, float tilt_x, float tilt_z,
                     float hw, float height, uint16_t layer, uint16_t flags,
                     uint32_t sky_blk, uint32_t ao_tint) {
    // 4 upright side quads + glowing top cap using exact vanilla torch.png UV crop (7/16..9/16 x 6/16..16/16)
    const float x0 = bx - hw, x1 = bx + hw, z0 = bz - hw, z1 = bz + hw;
    const float tx0 = x0 + tilt_x, tx1 = x1 + tilt_x, tz0 = z0 + tilt_z, tz1 = z1 + tilt_z;
    const float yt = by + height;
    auto push_q = [&](float ax, float ay, float az, float ux, float uy, float uz, float vx, float vy, float vz,
                      uint32_t face, float u0, float v0, float du, float dv) {
        TexturedQuad q{};
        q.p0[0] = ax; q.p0[1] = ay; q.p0[2] = az;
        q.du[0] = ux; q.du[1] = uy; q.du[2] = uz;
        q.dv[0] = vx; q.dv[1] = vy; q.dv[2] = vz;
        q.layer_flags = pack_layer_flags(layer, flags, face, false, false, false);
        q.sky_blk = sky_blk; q.ao_tint = ao_tint;
        q.uv0[0] = u0; q.uv0[1] = v0; q.uv_size[0] = du; q.uv_size[1] = dv;
        dst.push_back(q);
    };
    push_q(tx0, yt, tz1, tx1 - tx0, 0, 0, x0 - tx0, by - yt, z1 - tz1, FACE_POS_Z, 0.4375f, 0.375f, 0.125f, 0.615f);
    push_q(tx1, yt, tz0, tx0 - tx1, 0, 0, x1 - tx1, by - yt, z0 - tz0, FACE_NEG_Z, 0.4375f, 0.375f, 0.125f, 0.615f);
    push_q(tx1, yt, tz1, 0, 0, tz0 - tz1, x1 - tx1, by - yt, z1 - tz1, FACE_POS_X, 0.4375f, 0.375f, 0.125f, 0.615f);
    push_q(tx0, yt, tz0, 0, 0, tz1 - tz0, x0 - tx0, by - yt, z0 - tz0, FACE_NEG_X, 0.4375f, 0.375f, 0.125f, 0.615f);
    push_q(tx0, yt, tz0, tx1 - tx0, 0, 0, 0, 0, tz1 - tz0, FACE_POS_Y, 0.4375f, 0.375f, 0.125f, 0.125f);
}

}  // namespace

bool load_ss2pack_meta(const std::string& path, BlockPalette& pal, Ss2PackMeta& out_meta) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) {
        std::fprintf(stderr, "[ss2pack] Cannot open %s\n", path.c_str());
        return false;
    }
    struct Header { char magic[4]; uint32_t version; uint32_t tile_res; uint32_t layer_count; } hdr{};
    if (std::fread(&hdr, 1, sizeof(hdr), f) != sizeof(hdr) ||
        std::memcmp(hdr.magic, "SS2P", 4) != 0 || (hdr.version != 1u && hdr.version != 2u) ||
        hdr.tile_res < 16u || hdr.tile_res > 1024u || hdr.layer_count == 0u || hdr.layer_count > 1024u) {
        std::fclose(f);
        std::fprintf(stderr, "[ss2pack] Invalid header in %s\n", path.c_str());
        return false;
    }
    pal.enable_full_visuals();
    for (int st = 0; st < 4096; ++st) {
        for (int face = 0; face < 6; ++face) {
            uint16_t pair[2]{0xFFFFu, 0u};
            if (std::fread(pair, 1, sizeof(pair), f) != sizeof(pair)) {
                std::fclose(f);
                return false;
            }
            pal.face_layer[st][face] = pair[0];
            pal.face_flags[st][face] = pair[1];
        }
    }
    out_meta.anims.clear();
    if (hdr.version == 2u) {
        uint32_t anim_count = 0;
        if (std::fread(&anim_count, 1, 4, f) != 4 || anim_count > 64u) {
            std::fclose(f);
            return false;
        }
        for (uint32_t i = 0; i < anim_count; ++i) {
            uint16_t rec[4]{};
            if (std::fread(rec, 1, sizeof(rec), f) != sizeof(rec)) {
                std::fclose(f);
                return false;
            }
            if (i < 16u && rec[1] >= 2u && rec[0] + rec[1] <= hdr.layer_count) {
                out_meta.anims.push_back({rec[0], rec[1], std::max<uint16_t>(1u, rec[2]), rec[3]});
            }
        }
    }
    const long off = std::ftell(f);
    out_meta.tile_res = hdr.tile_res;
    out_meta.layer_count = hdr.layer_count;
    out_meta.pixel_data_offset = (off > 0) ? static_cast<size_t>(off) : (16u + 4096u * 6u * 4u);
    out_meta.path = path;

    // Pre-flag animated layers (bit 8 -> aLayerFlags bit 31) so 99.9% of vertices skip the remap loop!
    for (int st = 0; st < 4096; ++st) {
        for (int face = 0; face < 6; ++face) {
            const uint16_t lyr = pal.face_layer[st][face];
            if (lyr == 0xFFFFu) continue;
            for (const PackAnimInfo& ai : out_meta.anims) {
                if (lyr == ai.base_layer) {
                    pal.face_flags[st][face] |= TEX_FLAG_ANIMATED;
                    break;
                }
            }
        }
    }

    // Pre-analyze unique biome-tinted layers once at load time (eliminates per-pixel sat min/max branches!)
    std::vector<uint8_t> checked_layer(hdr.layer_count, 0u);
    std::vector<uint8_t> precolored_green(hdr.layer_count, 0u);
    const size_t tile_bytes = static_cast<size_t>(hdr.tile_res) * static_cast<size_t>(hdr.tile_res) * 4u;
    std::vector<uint8_t> tile_px;
    for (int st = 0; st < 4096; ++st) {
        for (int face = 0; face < 6; ++face) {
            const uint16_t fl = pal.face_flags[st][face];
            const uint16_t lyr = pal.face_layer[st][face];
            if (lyr == 0xFFFFu || lyr >= hdr.layer_count) continue;
            if ((fl & TEX_FLAG_BIOME_TINT) == 0u || (fl & TEX_FLAG_GRASS_SIDE_OVERLAY) != 0u || (fl & TEX_FLAG_WATER) != 0u) continue;
            if (!checked_layer[lyr]) {
                checked_layer[lyr] = 1u;
                tile_px.resize(tile_bytes);
                const long pos = static_cast<long>(out_meta.pixel_data_offset + static_cast<size_t>(lyr) * 3u * tile_bytes);
                if (std::fseek(f, pos, SEEK_SET) == 0 && std::fread(tile_px.data(), 1, tile_bytes, f) == tile_bytes) {
                    double sum_sat = 0.0, sum_r = 0.0, sum_g = 0.0;
                    uint64_t opaque_n = 0;
                    for (size_t i = 0; i < tile_bytes; i += 4u) {
                        if (tile_px[i + 3] < 128u) continue;
                        const double r = tile_px[i + 0] / 255.0;
                        const double g = tile_px[i + 1] / 255.0;
                        const double b = tile_px[i + 2] / 255.0;
                        sum_sat += std::max(r, std::max(g, b)) - std::min(r, std::min(g, b));
                        sum_r += r; sum_g += g;
                        ++opaque_n;
                    }
                    if (opaque_n > 0u) {
                        const double inv = 1.0 / static_cast<double>(opaque_n);
                        if (sum_sat * inv >= 0.08 && (sum_g * inv) >= (sum_r * inv) * 1.15) {
                            precolored_green[lyr] = 1u;
                        }
                    }
                }
            }
            if (precolored_green[lyr]) {
                pal.face_flags[st][face] &= static_cast<uint16_t>(~TEX_FLAG_BIOME_TINT);
            }
        }
    }
    std::fclose(f);
    std::printf("[ss2pack] Loaded v%u %ux%ux%u (%zu flipbook anims)\n",
                hdr.version, hdr.tile_res, hdr.tile_res, hdr.layer_count, out_meta.anims.size());
    return true;
}

uint32_t mul_rgb_packed(uint32_t rgb, float mr, float mg, float mb) {
    const uint32_t r = static_cast<uint32_t>(std::clamp(static_cast<float>((rgb >> 16) & 0xFFu) * mr, 0.0f, 255.0f));
    const uint32_t g = static_cast<uint32_t>(std::clamp(static_cast<float>((rgb >> 8) & 0xFFu) * mg, 0.0f, 255.0f));
    const uint32_t b = static_cast<uint32_t>(std::clamp(static_cast<float>(rgb & 0xFFu) * mb, 0.0f, 255.0f));
    return (r << 16) | (g << 8) | b;
}

// LGT-04: CPU-side colored local light tint from non-torch emissive neighbors (redstone, portal, sea lantern, beacon).
void apply_colored_block_light_tint(const PaddedWorldView& world, int wx, int wy, int wz, uint32_t& tint) {
    if (world.get_block_light(wx, wy, wz) == 0u) return;
    static constexpr int kDirs[7][3] = {{0,0,0},{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
    float ar = 0.0f, ag = 0.0f, ab = 0.0f;
    int hits = 0;
    for (const auto& d : kDirs) {
        const uint16_t nbid = static_cast<uint16_t>(world.get_block_state(wx + d[0], wy + d[1], wz + d[2]) >> 4);
        if (nbid == 0u || nbid == 50u || nbid == 89u || nbid == 51u || nbid == 10u || nbid == 11u) continue;
        const BlockMaterialInfo& m = material_for_block(nbid);
        if (m.light_r + m.light_g + m.light_b > 0.1f) {
            ar += m.light_r; ag += m.light_g; ab += m.light_b;
            ++hits;
        }
    }
    if (hits > 0) {
        const float inv = 1.0f / static_cast<float>(hits);
        const float tr = 0.70f + 0.30f * std::clamp(ar * inv * 1.15f, 0.2f, 1.3f);
        const float tg = 0.70f + 0.30f * std::clamp(ag * inv * 1.15f, 0.2f, 1.3f);
        const float tb = 0.70f + 0.30f * std::clamp(ab * inv * 1.15f, 0.2f, 1.3f);
        tint = mul_rgb_packed(tint, tr, tg, tb);
    }
}

void build_textured_section_mesh_padded(
    const ChunkWorld::PaddedTexturedSection& sec,
    int32_t cx, int32_t sy, int32_t cz,
    const BlockPalette& pal,
    TexturedMeshData& out,
    const TexturedMeshOptions& opts) {
    out.clear();
    const int base_x = cx << 4, base_y = sy << 4, base_z = cz << 4;
    const PaddedWorldView world{&sec, base_x, base_y, base_z};
    const int bio_rad = std::clamp(opts.biome_blend, 0, 2);

    const NaturalSlopes slopes{world, pal};

    auto pick_face_dst = [&](uint8_t kind, uint32_t face, uint16_t st) -> std::vector<TexturedQuad>& {
        if (kind == BLK_KIND_CUTOUT) {
            const int bid = st >> 4;
            if (bid == 18 || bid == 161 || bid == 52) return out.cutout_culled;
            return out.cutout;
        }
        if (kind == BLK_KIND_TRANSLUCENT) return out.translucent;
        return out.op_face[face];
    };

    struct MaskKey {
        uint16_t layer = 0xFFFFu;
        uint16_t flags = 0;
        uint32_t sky_blk = 0;
        uint32_t ao_tint = 0;
        uint16_t bid = 0;
        bool ao_flip = false;
        uint8_t joined = 0;  // glass: sides where the same glass goes on, by texture: left, right, top, bottom
        bool operator==(const MaskKey& o) const {
            return joined == o.joined && layer == o.layer && flags == o.flags && sky_blk == o.sky_blk &&
                   ao_tint == o.ao_tint && ao_flip == o.ao_flip && bid == o.bid;
        }
    };
    static constexpr int kN[6][3] = {
        {1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}
    };

    // 1. Greedy-mesh all 6 faces of SHAPE_CUBE opaque/cutout/translucent blocks
    for (uint32_t face = 0; face < 6u; ++face) {
        const int nx = kN[face][0], ny = kN[face][1], nz = kN[face][2];
        for (int s = 0; s < 16; ++s) {
            MaskKey mask[256]{};
            uint8_t kinds[256]{};
            bool any = false;
            for (int v = 0; v < 16; ++v) {
                for (int u = 0; u < 16; ++u) {
                    int lx = 0, ly = 0, lz = 0;
                    if (face == FACE_POS_X || face == FACE_NEG_X)      { lx = s; ly = v; lz = u; }
                    else if (face == FACE_POS_Y || face == FACE_NEG_Y) { lx = u; ly = s; lz = v; }
                    else                                               { lx = u; ly = v; lz = s; }
                    const uint16_t st = sec.block(lx, ly, lz);
                    if (st == 0u || pal.shape_for_state(st) != SHAPE_CUBE) continue;
                    const int bid = st >> 4;
                    uint8_t kind = pal.kind_for_state(st);
                    if (opts.opaque_ice && bid == 79) kind = BLK_KIND_OPAQUE;
                    if (kind == BLK_KIND_AIR) continue;
                    const int wx = base_x + lx, wy = base_y + ly, wz = base_z + lz;
                    if (is_rounded_log_at(world, pal, st, wx, wy, wz, opts.simple_block_entities)) continue;
                    uint16_t layer = pal.layer_for_face(st, face);
                    if (layer == 0xFFFFu) continue;
                    if (!cube_face_visible(world, pal, st, kind, wx + nx, wy + ny, wz + nz)) continue;
                    if (opts.smooth_terrain && face != FACE_NEG_Y && NaturalSlopes::earth(st)) {
                        float h[4], left = 0.0f, right = 0.0f;
                        if (slopes.shape(wx, wy, wz, h) && (face == FACE_POS_Y || NaturalSlopes::side(h, face, left, right))) continue;
                    }

                    uint16_t fl = pal.flags_for_face(st, face);
                    // Connected Grass, Podzol & Mycelium (BetterGrassify)
                    if (opts.ctm && face != FACE_POS_Y && face != FACE_NEG_Y &&
                        (bid == 2 || bid == 110 || st == ((3u << 4) | 2u))) {
                        const uint16_t diag = world.get_block_state(wx + nx, wy - 1, wz + nz);
                        if ((diag >> 4) == bid && (bid != 3 || (diag & 0xF) == 2)) {
                            const uint16_t top_layer = pal.layer_for_face(st, FACE_POS_Y);
                            if (top_layer != 0xFFFFu) {
                                layer = top_layer;
                                fl = pal.flags_for_face(st, FACE_POS_Y);
                            }
                        }
                    }
                    uint32_t tint = 0xFFFFFFu;
                    if ((fl & (TEX_FLAG_BIOME_TINT | TEX_FLAG_GRASS_SIDE_OVERLAY)) != 0u) {
                        tint = sample_biome_tint(world, wx, wz, (fl & TEX_FLAG_WATER) != 0u, bio_rad);
                    }
                    // The shader only reads the tint of tinted faces. Any other color here would just stop quads from merging.
                    if ((fl & (TEX_FLAG_BIOME_TINT | TEX_FLAG_GRASS_SIDE_OVERLAY)) != 0u) apply_colored_block_light_tint(world, wx, wy, wz, tint);
                    else tint = 0xFFFFFFu;
                    MaskKey mk{};
                    mk.layer = layer;
                    mk.flags = fl;
                    mk.bid = (kind == BLK_KIND_CUTOUT) ? static_cast<uint16_t>(bid) : 0u;
                    if (opts.ctm && (bid == 20 || bid == 95)) {
                        // Direction of the texture's right and down on each side
                        static constexpr int kRight[6][3] = {{0, 0, -1}, {0, 0, 1}, {1, 0, 0}, {1, 0, 0}, {1, 0, 0}, {-1, 0, 0}};
                        static constexpr int kDown[6][3] = {{0, -1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}, {0, -1, 0}, {0, -1, 0}};
                        auto same = [&](const int (&d)[3], int s) { return world.get_block_state(wx + d[0] * s, wy + d[1] * s, wz + d[2] * s) == st; };
                        mk.joined = static_cast<uint8_t>(0x10u | (same(kRight[face], -1) ? 1u : 0u) | (same(kRight[face], 1) ? 2u : 0u) |
                                                         (same(kDown[face], -1) ? 4u : 0u) | (same(kDown[face], 1) ? 8u : 0u));
                    }
                    compute_face_lighting(world, pal, wx, wy, wz, face, tint, mk.sky_blk, mk.ao_tint, mk.ao_flip);
                    const int idx = v * 16 + u;
                    mask[idx] = mk;
                    kinds[idx] = kind;
                    any = true;
                }
            }
            if (!any) continue;
            // A cell whose plane is hidden behind a solid cube may lie under any quad without being seen, so quads can run
            // across such cells to reach the next visible one. Looked up only when a quad gets there.
            uint8_t hidden[256]{};  // 0 = not looked up, 1 = no, 2 = yes
            auto is_hidden = [&](int i) {
                if (hidden[i] == 0u) {
                    const int cu = i & 15, cv = i >> 4;
                    int x = cu, y = cv, z = s;
                    if (face == FACE_POS_X || face == FACE_NEG_X) { x = s; z = cu; }
                    else if (face == FACE_POS_Y || face == FACE_NEG_Y) { y = s; z = cv; }
                    x += base_x + nx;
                    y += base_y + ny;
                    z += base_z + nz;
                    const uint16_t f = world.get_block_state(x, y, z);
                    const bool solid = f != 0u && pal.shape_for_state(f) == SHAPE_CUBE && pal.kind_for_state(f) == BLK_KIND_OPAQUE &&
                                       !is_rounded_log_at(world, pal, f, x, y, z, opts.simple_block_entities);
                    hidden[i] = solid ? 2u : 1u;
                }
                return hidden[i] == 2u;
            };
            for (int v = 0; v < 16; ++v) {
                for (int u = 0; u < 16; ) {
                    const int i0 = v * 16 + u;
                    if (kinds[i0] == BLK_KIND_AIR) { ++u; continue; }
                    const MaskKey& key = mask[i0];
                    const uint8_t kind = kinds[i0];
                    // Lossless directional edge-constant greedy meshing (exact bit-for-bit AO & light match!)
                    // Corner bits: 0=(u0,v0), 1=(u0,v1), 2=(u1,v0), 3=(u1,v1)
                    const bool u_const = ((key.sky_blk & 0x00FF00FFu) == ((key.sky_blk >> 8u) & 0x00FF00FFu)) &&
                                         ((key.ao_tint & 0x0Fu) == ((key.ao_tint >> 4u) & 0x0Fu));
                    const bool v_const = ((key.sky_blk & 0x0F0F0F0Fu) == ((key.sky_blk >> 4u) & 0x0F0F0F0Fu)) &&
                                         ((key.ao_tint & 0x33u) == ((key.ao_tint >> 2u) & 0x33u));
                    int w = 1, h = 1;
                    // The middle of stained glass is one color and may be stretched. Clear glass has streaks, and a frame must not repeat
                    const bool glass = key.joined != 0u, plain = kind == BLK_KIND_TRANSLUCENT;
                    const bool merge_u = u_const && (!glass || (plain && (key.joined & 3u) == 3u));
                    const bool merge_v = v_const && (!glass || (plain && (key.joined & 12u) == 12u));
                    // 0 = stop, 1 = hidden, 2 = the same face again
                    auto fits = [&](int i) {
                        if (kinds[i] == kind && mask[i] == key) return 2;
                        return (kind == BLK_KIND_OPAQUE && kinds[i] == BLK_KIND_AIR && is_hidden(i)) ? 1 : 0;
                    };
                    if (merge_u) {
                        for (int k = 1; u + k < 16; ++k) {
                            const int f = fits(i0 + k);
                            if (f == 0) break;
                            if (f == 2) w = k + 1;
                        }
                    }
                    if (merge_v) {
                        for (int k = 1; v + k < 16; ++k) {
                            int row = 1;
                            for (int j = 0; j < w && row != 0; ++j) {
                                const int f = fits(i0 + k * 16 + j);
                                row = (f == 0) ? 0 : std::max(row, f);
                            }
                            if (row == 0) break;
                            if (row == 2) h = k + 1;
                        }
                    }
                    int lx0 = 0, ly0 = 0, lz0 = 0, lx1 = 0, ly1 = 0, lz1 = 0;
                    if (face == FACE_POS_X || face == FACE_NEG_X) {
                        lx0 = s; lx1 = s + 1; ly0 = v; ly1 = v + h; lz0 = u; lz1 = u + w;
                    } else if (face == FACE_POS_Y || face == FACE_NEG_Y) {
                        lx0 = u; lx1 = u + w; ly0 = s; ly1 = s + 1; lz0 = v; lz1 = v + h;
                    } else {
                        lx0 = u; lx1 = u + w; ly0 = v; ly1 = v + h; lz0 = s; lz1 = s + 1;
                    }
                    float u0 = 0.0f, v0 = 0.0f, du = static_cast<float>(w), dv = static_cast<float>(h);
                    if (glass) {
                        u0 = (key.joined & 1u) != 0u ? kGlassFrame : 0.0f;
                        v0 = (key.joined & 4u) != 0u ? kGlassFrame : 0.0f;
                        du = ((key.joined & 2u) != 0u ? 1.0f - kGlassFrame : 1.0f) - u0;
                        dv = ((key.joined & 8u) != 0u ? 1.0f - kGlassFrame : 1.0f) - v0;
                    }
                    emit_box_face(
                        pick_face_dst(kind, face, static_cast<uint16_t>(key.bid << 4)),
                        static_cast<float>(base_x + lx0), static_cast<float>(base_y + ly0), static_cast<float>(base_z + lz0),
                        static_cast<float>(base_x + lx1), static_cast<float>(base_y + ly1), static_cast<float>(base_z + lz1),
                        face, key.layer, key.flags, key.sky_blk, key.ao_tint,
                        u0, v0, du, dv, key.ao_flip, false);
                    for (int dy = 0; dy < h; ++dy)
                        for (int dx = 0; dx < w; ++dx)
                            kinds[(v + dy) * 16 + u + dx] = BLK_KIND_AIR;
                    u += w;
                }
            }
        }
    }

    // 1b. Non-blocky native geometry: 3D round logs, bushy multi-plane leaves, meadow tufts
    const uint16_t short_grass_layer = pal.layer_for_face((31u << 4) | 1u, FACE_POS_Z);
    const uint16_t short_grass_flags = pal.flags_for_face((31u << 4) | 1u, FACE_POS_Z);
    const uint16_t snow_layer = pal.layer_for_face((78u << 4), FACE_POS_Y);
    const uint16_t snow_flags = pal.flags_for_face((78u << 4), FACE_POS_Y);
    for (int ly = 0; ly < 16; ++ly) {
        const int wy = base_y + ly;
        for (int lz = 0; lz < 16; ++lz) {
            const int wz = base_z + lz;
            for (int lx = 0; lx < 16; ++lx) {
                const int wx = base_x + lx;
                const uint16_t st = sec.block(lx, ly, lz);
                if (st == 0u) continue;
                const int bid = st >> 4;
                if (const uint32_t corners = round_log_corners(world, pal, st, wx, wy, wz, opts.simple_block_entities)) {
                    // A trunk is drawn in one piece as long as it looks the same all the way up
                    auto same = [&](int y) {
                        if (sec.block(lx, y, lz) != st || round_log_corners(world, pal, st, wx, base_y + y, wz) != corners) return false;
                        for (const auto& d : {std::array<int, 2>{1, 0}, std::array<int, 2>{-1, 0}, std::array<int, 2>{0, 1}, std::array<int, 2>{0, -1}}) {
                            const int nx = wx + d[0], nz = wz + d[1];
                            if (world.get_sky_light(nx, base_y + y, nz) != world.get_sky_light(nx, wy, nz) || world.get_block_light(nx, base_y + y, nz) != world.get_block_light(nx, wy, nz)) return false;
                            if (pal.occludes_for_state(world.get_block_state(nx, base_y + y, nz)) != pal.occludes_for_state(world.get_block_state(nx, wy, nz))) return false;
                        }
                        return true;
                    };
                    int start = ly, end = ly + 1;
                    while (start > 0 && same(start - 1)) --start;
                    if (start != ly) continue;
                    while (end < 16 && same(end)) ++end;
                    emit_round_log(world, pal, st, wx, wy, wz, end - ly, corners, out);
                } else if (opts.emit_extra_flora && (bid == 18 || bid == 161)) {
                    bool exposed = false;
                    for (int d = 0; d < 6; ++d) {
                        const uint16_t nst = world.get_block_state(wx + kN[d][0], wy + kN[d][1], wz + kN[d][2]);
                        const int nid = nst >> 4;
                        if (!pal.occludes_for_state(nst) && nid != 18 && nid != 161) { exposed = true; break; }
                    }
                    if (exposed) {
                        const uint16_t lyr = pal.layer_for_face(st, FACE_POS_Z);
                        if (lyr != 0xFFFFu) {
                            const uint16_t lfl = static_cast<uint16_t>(pal.flags_for_face(st, FACE_POS_Z) | TEX_FLAG_WIND_SWAY);
                            const uint32_t h = hash_block(wx, wy, wz);
                            const float ang = static_cast<float>(h & 0xFFu) * (6.2831853f / 256.0f);
                            const float ca = std::cos(ang) * 0.72f, sa = std::sin(ang) * 0.72f;
                            const float cxf = static_cast<float>(wx) + 0.5f + ((static_cast<float>((h >> 8u) & 0xFu) / 15.0f) - 0.5f) * 0.14f;
                            const float cyf = static_cast<float>(wy) + 0.5f + ((static_cast<float>((h >> 12u) & 0xFu) / 15.0f) - 0.5f) * 0.12f;
                            const float czf = static_cast<float>(wz) + 0.5f + ((static_cast<float>((h >> 16u) & 0xFu) / 15.0f) - 0.5f) * 0.14f;
                            const float half_h = 0.72f;
                            const uint32_t lt = uniform_light_pack(world.get_sky_light(wx, wy, wz), world.get_block_light(wx, wy, wz));
                            const uint32_t at = uniform_ao_tint(3, sample_biome_tint(world, wx, wz, false, bio_rad));
                            TexturedQuad qc{};
                            qc.p0[0] = cxf - ca; qc.p0[1] = cyf + half_h; qc.p0[2] = czf - sa;
                            qc.du[0] = ca * 2.0f; qc.du[1] = 0.0f; qc.du[2] = sa * 2.0f;
                            qc.dv[0] = 0.0f; qc.dv[1] = -half_h * 2.0f; qc.dv[2] = 0.0f;
                            qc.layer_flags = pack_layer_flags(lyr, lfl, FACE_POS_Z, false, true, false);
                            qc.sky_blk = lt; qc.ao_tint = at;
                            qc.uv0[0] = 0.0f; qc.uv0[1] = 0.0f; qc.uv_size[0] = 1.0f; qc.uv_size[1] = 1.0f;
                            out.flora.push_back(qc);
                        }
                    }
                } else if (opts.emit_extra_flora && (bid == 2 || bid == 3) && world.get_block_state(wx, wy + 1, wz) == 0u) {
                    const uint32_t h = hash_block(wx, wy, wz);
                    // FOL-04: sparse fallen leaf litter & moss tufts beneath nearby tree canopies
                    if ((h & 7u) == 0u) {
                        bool under_canopy = false;
                        for (int cy = 2; cy <= 6; ++cy) {
                            const int cid = world.get_block_state(wx, wy + cy, wz) >> 4;
                            if (cid == 18 || cid == 161) { under_canopy = true; break; }
                        }
                        if (under_canopy) {
                            const uint16_t lit_l = pal.layer_for_face(st, FACE_POS_Y);
                            if (lit_l != 0xFFFFu) {
                                const uint32_t lit_rgb = ((h >> 8u) & 1u) ? 0xB89854u : 0x6E8F46u;
                                const float ox = (static_cast<float>((h >> 10u) & 0xFu) / 15.0f - 0.5f) * 0.35f;
                                const float oz = (static_cast<float>((h >> 14u) & 0xFu) / 15.0f - 0.5f) * 0.35f;
                                const float sz = 0.22f + static_cast<float>((h >> 18u) & 7u) * 0.025f;
                                TexturedQuad ql{};
                                ql.p0[0] = static_cast<float>(wx) + 0.5f + ox - sz;
                                ql.p0[1] = static_cast<float>(wy + 1) + 0.015f + (opts.smooth_terrain ? slopes.middle(wx, wy, wz) : 0.0f);
                                ql.p0[2] = static_cast<float>(wz) + 0.5f + oz - sz;
                                ql.du[0] = sz * 2.0f; ql.dv[2] = sz * 2.0f;
                                ql.layer_flags = pack_layer_flags(lit_l, 0u, FACE_POS_Y, false, false, false);
                                ql.sky_blk = uniform_light_pack(world.get_sky_light(wx, wy + 1, wz), world.get_block_light(wx, wy + 1, wz));
                                ql.ao_tint = uniform_ao_tint(2, lit_rgb);
                                ql.uv0[0] = 0.15f; ql.uv0[1] = 0.15f; ql.uv_size[0] = 0.4f; ql.uv_size[1] = 0.4f;
                                out.flora.push_back(ql);
                            }
                        }
                    }
                    if (bid == 2 && short_grass_layer != 0xFFFFu) {
                    const bool is_edge =
                        (world.get_block_state(wx + 1, wy, wz) == 0u) ||
                        (world.get_block_state(wx - 1, wy, wz) == 0u) ||
                        (world.get_block_state(wx, wy, wz + 1) == 0u) ||
                        (world.get_block_state(wx, wy, wz - 1) == 0u);
                    if ((is_edge && (h & 3u) == 0u) || (h % 11u) == 0u) {
                        const float fx = static_cast<float>(wx), fy = static_cast<float>(wy + 1) + (opts.smooth_terrain ? slopes.middle(wx, wy, wz) : 0.0f), fz = static_cast<float>(wz);
                        const float ang = static_cast<float>(h & 0xFFu) * (6.2831853f / 256.0f);
                        const float ca = std::cos(ang) * 0.36f, sa = std::sin(ang) * 0.36f;
                        const float cxf = fx + 0.5f + ((static_cast<float>((h >> 8u) & 0xFu) / 15.0f) - 0.5f) * 0.20f;
                        const float czf = fz + 0.5f + ((static_cast<float>((h >> 12u) & 0xFu) / 15.0f) - 0.5f) * 0.20f;
                        const float th = 0.34f + static_cast<float>((h >> 16u) & 0xFu) * 0.008f;
                        const uint32_t lf = pack_layer_flags(short_grass_layer, short_grass_flags, FACE_POS_Z, false, true, false);
                        const uint32_t lt = uniform_light_pack(world.get_sky_light(wx, wy + 1, wz), world.get_block_light(wx, wy + 1, wz));
                        const uint32_t at = uniform_ao_tint(3, sample_biome_tint(world, wx, wz, false, bio_rad));
                        TexturedQuad q1{};
                        q1.p0[0] = cxf - ca; q1.p0[1] = fy + th; q1.p0[2] = czf - sa;
                        q1.du[0] = ca * 2.0f; q1.du[1] = 0.0f; q1.du[2] = sa * 2.0f;
                        q1.dv[0] = 0.0f; q1.dv[1] = -th; q1.dv[2] = 0.0f;
                        q1.layer_flags = lf; q1.sky_blk = lt; q1.ao_tint = at;
                        q1.uv0[0] = 0.0f; q1.uv0[1] = 0.0f; q1.uv_size[0] = 1.0f; q1.uv_size[1] = 1.0f;
                        out.flora.push_back(q1);
                    }
                    }
                }
                float h[4];
                if (opts.smooth_terrain && NaturalSlopes::earth(st) && slopes.shape(wx, wy, wz, h)) {
                    const float fx = static_cast<float>(wx), fy = static_cast<float>(wy), fz = static_cast<float>(wz);
                    for (uint32_t face : {FACE_POS_Y, FACE_POS_X, FACE_NEG_X, FACE_POS_Z, FACE_NEG_Z}) {
                        const uint16_t layer = pal.layer_for_face(st, face), fl = pal.flags_for_face(st, face);
                        if (layer == 0xFFFFu) continue;
                        float rise[4];  // by corner of the quad: top left, bottom left, top right, bottom right
                        if (face == FACE_POS_Y) {
                            std::copy(h, h + 4, rise);
                        } else {
                            float left = 0.0f, right = 0.0f;
                            if (!NaturalSlopes::side(h, face, left, right) || (left != 0.0f && right != 0.0f)) continue;
                            if (!cube_face_visible(world, pal, st, BLK_KIND_OPAQUE, wx + kN[face][0], wy, wz + kN[face][2])) continue;
                            // One end stays up: a triangle is left of this side
                            rise[0] = left;
                            rise[1] = left != 0.0f ? 1.0f + left : 0.0f;
                            rise[2] = right;
                            rise[3] = right != 0.0f ? 1.0f + right : 0.0f;
                        }
                        uint32_t tint = 0xFFFFFFu;
                        if ((fl & (TEX_FLAG_BIOME_TINT | TEX_FLAG_GRASS_SIDE_OVERLAY)) != 0u) {
                            tint = sample_biome_tint(world, wx, wz, false, bio_rad);
                            apply_colored_block_light_tint(world, wx, wy, wz, tint);
                        }
                        uint32_t light = 0, ao = 0;
                        bool flip = false;
                        compute_face_lighting(world, pal, wx, wy, wz, face, tint, light, ao, flip);
                        if (face == FACE_POS_Y) {
                            // No dark line where the ground goes on upward
                            for (uint32_t c = 0; c < 4u; ++c) {
                                if (h[c] != 0.0f) ao |= 3u << (c * 2u);
                            }
                            flip = std::fabs(h[0] - h[3]) < std::fabs(h[1] - h[2]);
                        }
                        emit_box_face(out.op_face[6], fx, fy, fz, fx + 1.0f, fy + 1.0f, fz + 1.0f, face, layer, fl, light, ao, rise[0], rise[1], rise[2], rise[3], flip, false);
                        out.op_face[6].back().layer_flags |= 1u << 28u;
                    }
                }
            }
        }
    }

    // 2. Non-cube rich shapes: water, cross flora, slabs, stairs, tilted torches, fences, panes, carpets, snow layers, lily pads + Better Snow
    for (int ly = 0; ly < 16; ++ly) {
        const int wy = base_y + ly;
        for (int lz = 0; lz < 16; ++lz) {
            const int wz = base_z + lz;
            for (int lx = 0; lx < 16; ++lx) {
                const int wx = base_x + lx;
                const uint16_t st = sec.block(lx, ly, lz);
                if (st == 0u) continue;
                const uint8_t shape = pal.shape_for_state(st);
                if (shape == SHAPE_CUBE) continue;
                const uint8_t kind = pal.kind_for_state(st);
                if (kind == BLK_KIND_AIR) continue;
                const int meta = st & 0xF;
                const uint16_t base_layer = pal.layer_for_face(st, FACE_POS_Z);
                if (base_layer == 0xFFFFu) continue;
                const uint16_t fl = pal.flags_for_face(st, FACE_POS_Z);
                const float fx = static_cast<float>(wx), fy = static_cast<float>(wy), fz = static_cast<float>(wz);
                int sky = 0, blk = 0;
                sample_effective_light(world, pal, wx, wy, wz, sky, blk);
                const uint32_t tint = ((fl & TEX_FLAG_BIOME_TINT) != 0u)
                    ? sample_biome_tint(world, wx, wz, (fl & TEX_FLAG_WATER) != 0u, bio_rad)
                    : 0xFFFFFFu;
                const uint32_t lp = uniform_light_pack(sky, blk);
                const uint32_t at = uniform_ao_tint(3, tint);

                // OptiFine Better Snow: thin snow mat beneath flowers/grass/fences bordering snow blocks
                if (opts.better_snow && snow_layer != 0xFFFFu && (shape == SHAPE_CROSS || shape == SHAPE_FENCE)) {
                    const uint16_t below = world.get_block_state(wx, wy - 1, wz);
                    if (pal.occludes_for_state(below)) {
                        bool adj_snow = false;
                        for (int d = 0; d < 4; ++d) {
                            const int nbid = world.get_block_state(wx + kN[d == 0 ? 0 : d == 1 ? 1 : d == 2 ? 4 : 5][0],
                                                                   wy,
                                                                   wz + kN[d == 0 ? 0 : d == 1 ? 1 : d == 2 ? 4 : 5][2]) >> 4;
                            if (nbid == 78 || nbid == 80) { adj_snow = true; break; }
                        }
                        if (adj_snow) {
                            emit_box_face(out.op_face[FACE_POS_Y], fx, fy, fz, fx + 1.0f, fy + 0.10f, fz + 1.0f,
                                          FACE_POS_Y, snow_layer, snow_flags, lp, uniform_ao_tint(3, 0xFFFFFFu), 0, 0, 1, 1);
                        }
                    }
                }

                switch (shape) {
                    case SHAPE_WATER: {
                        const uint16_t above = world.get_block_state(wx, wy + 1, wz);
                        const bool air_above = ((above >> 4) != 8 && (above >> 4) != 9);
                        const float top_y = air_above ? (fy + 0.875f) : (fy + 1.0f);
                        auto water_corner_depth = [&](int vx, int vz) -> float {
                            float sum = 0.0f;
                            bool near_cascade = false;
                            for (int dz = -1; dz <= 0; ++dz) {
                                for (int dx = -1; dx <= 0; ++dx) {
                                    const int cx = vx + dx, cz = vz + dz;
                                    const int top_id = world.get_block_state(cx, wy + 1, cz) >> 4;
                                    if (top_id == 8) near_cascade = true;
                                    const int cur_id = world.get_block_state(cx, wy, cz) >> 4;
                                    if (cur_id != 8 && cur_id != 9) continue;
                                    int d = 0;
                                    for (int dy = 0; dy < 8; ++dy) {
                                        const int id = world.get_block_state(cx, wy - dy, cz) >> 4;
                                        if (id == 8 || id == 9) ++d;
                                        else break;
                                    }
                                    sum += static_cast<float>(d);
                                }
                            }
                            const float avg = sum * 0.25f;
                            return near_cascade ? std::min(avg, 0.18f) : avg;
                        };
                        // Only falling water rushes down its sides
                        const float rush = (st >> 4) == 8 && (st & 8u) != 0u ? 1.0f : 0.0f;
                        for (uint32_t f = 0; f < 6u; ++f) {
                            const int nx = wx + kN[f][0], ny = wy + kN[f][1], nz = wz + kN[f][2];
                            const uint16_t nst = world.get_block_state(nx, ny, nz);
                            if ((nst >> 4) == 8 || (nst >> 4) == 9) continue;
                            // BlockLiquid.shouldSideBeRendered: no water wall behind clear ice
                            if (f != FACE_POS_Y && (nst >> 4) == 79) continue;
                            if (f == FACE_NEG_Y && pal.occludes_for_state(nst)) continue;
                            if (f != FACE_POS_Y && pal.occludes_for_state(nst)) continue;
                            const uint32_t wlp = uniform_light_pack(world.get_sky_light(nx, ny, nz), world.get_block_light(nx, ny, nz));
                            if (f == FACE_POS_Y) {
                                const float d00 = water_corner_depth(wx, wz);
                                const float d01 = water_corner_depth(wx, wz + 1);
                                const float d10 = water_corner_depth(wx + 1, wz);
                                const float d11 = water_corner_depth(wx + 1, wz + 1);
                                emit_box_face(pick_face_dst(kind, f, st), fx, fy, fz, fx + 1.0f, top_y, fz + 1.0f,
                                              f, pal.layer_for_face(st, f), pal.flags_for_face(st, f),
                                              wlp, at, d00, d01, d10, d11, false, air_above);
                            } else {
                                emit_box_face(pick_face_dst(kind, f, st), fx, fy, fz, fx + 1.0f, top_y, fz + 1.0f,
                                              f, pal.layer_for_face(st, f), pal.flags_for_face(st, f),
                                              lp, at, rush, rush, rush, rush, false, false);
                            }
                        }
                        break;
                    }
                    case SHAPE_CROSS: {
                        const int bid = st >> 4;
                        const bool is_stacked = (bid == 83 || bid == 175);
                        const bool is_crop = (bid == 59 || bid == 141 || bid == 142 || bid == 115 || bid == 104 || bid == 105);
                        uint16_t cross_layer = base_layer;
                        uint16_t cross_fl = fl;
                        uint32_t cross_at = at;
                        if (bid == 175) {
                            int sub = meta & 7;
                            const bool is_top = (meta & 8) != 0;
                            if (is_top && wy > 0) {
                                const uint16_t below_st = world.get_block_state(wx, wy - 1, wz);
                                if ((below_st >> 4) == 175) sub = below_st & 7;
                            }
                            const uint16_t dp_st = static_cast<uint16_t>((175u << 4) | (is_top ? 8u : 0u) | static_cast<uint16_t>(sub & 7));
                            const uint16_t dl = pal.layer_for_face(dp_st, FACE_POS_Z);
                            if (dl != 0xFFFFu) {
                                cross_layer = dl;
                                cross_fl = pal.flags_for_face(dp_st, FACE_POS_Z);
                                const uint32_t dtint = ((cross_fl & TEX_FLAG_BIOME_TINT) != 0u)
                                    ? sample_biome_tint(world, wx, wz, false, bio_rad)
                                    : 0xFFFFFFu;
                                cross_at = uniform_ao_tint(3, dtint);
                            }
                        }
                        const uint32_t h = hash_block(wx, is_stacked ? 0 : wy, wz);
                        const float jit = (is_crop || is_stacked) ? 0.0f : 0.22f;
                        const float jx = (static_cast<float>(h & 0xFFu) / 255.0f - 0.5f) * jit;
                        const float jz = (static_cast<float>((h >> 8u) & 0xFFu) / 255.0f - 0.5f) * jit;
                        const float pad = is_stacked ? 0.1464f : 0.15f;
                        const float cx0 = fx + pad + jx, cx1 = fx + (1.0f - pad) + jx;
                        const float cz0 = fz + pad + jz, cz1 = fz + (1.0f - pad) + jz;
                        const float h_var = (is_crop || is_stacked) ? 1.0f : (0.84f + static_cast<float>((h >> 16u) & 0xFFu) / 255.0f * 0.30f);
                        const float tilt_x = (is_crop || is_stacked) ? 0.0f : ((static_cast<float>((h >> 24u) & 0xFu) / 15.0f - 0.5f) * 0.10f);
                        const float tilt_z = (is_crop || is_stacked) ? 0.0f : ((static_cast<float>((h >> 28u) & 0xFu) / 15.0f - 0.5f) * 0.10f);
                        int ground = wy - 1;
                        if (is_stacked && (world.get_block_state(wx, ground, wz) >> 4) == bid) --ground;
                        const float fy = static_cast<float>(wy) + (opts.smooth_terrain ? slopes.middle(wx, ground, wz) : 0.0f);
                        const float y_top = (is_stacked) ? (fy + 1.0f) : (fy + 0.92f * h_var);
                        uint32_t stack_h = 0u;
                        if (is_stacked) {
                            for (int k = 1; k <= 7; ++k) {
                                if ((world.get_block_state(wx, wy - k, wz) >> 4) == bid) ++stack_h;
                                else break;
                            }
                        }
                        const uint32_t lf = pack_layer_flags(cross_layer, cross_fl, stack_h, false, true, false);
                        // Route small ground clutter to distance-culled out.flora; keep sugar cane, double plants & crops in out.cutout
                        const bool is_small_flora = (bid == 31 || bid == 32 || bid == 37 || bid == 38 || bid == 39 || bid == 40);
                        auto& dst = is_small_flora ? out.flora : out.cutout;
                        TexturedQuad q1{};
                        q1.p0[0] = cx0 + tilt_x; q1.p0[1] = y_top; q1.p0[2] = cz0 + tilt_z;
                        q1.du[0] = cx1 - cx0; q1.du[1] = 0; q1.du[2] = cz1 - cz0;
                        q1.dv[0] = -tilt_x; q1.dv[1] = -(y_top - fy); q1.dv[2] = -tilt_z;
                        q1.layer_flags = lf; q1.sky_blk = lp; q1.ao_tint = cross_at;
                        q1.uv0[0] = 0; q1.uv0[1] = 0; q1.uv_size[0] = 1; q1.uv_size[1] = 1;
                        dst.push_back(q1);
                        TexturedQuad q2{};
                        q2.p0[0] = cx1 + tilt_x; q2.p0[1] = y_top; q2.p0[2] = cz0 + tilt_z;
                        q2.du[0] = cx0 - cx1; q2.du[1] = 0; q2.du[2] = cz1 - cz0;
                        q2.dv[0] = -tilt_x; q2.dv[1] = -(y_top - fy); q2.dv[2] = -tilt_z;
                        q2.layer_flags = lf; q2.sky_blk = lp; q2.ao_tint = cross_at;
                        q2.uv0[0] = 0; q2.uv0[1] = 0; q2.uv_size[0] = 1; q2.uv_size[1] = 1;
                        dst.push_back(q2);
                        break;
                    }
                    case SHAPE_SLAB_BOTTOM:
                        emit_full_box(out, kind, st, fx, fy, fz, fx + 1.0f, fy + 0.5f, fz + 1.0f, pal, lp, at, true, &world, wx, wy, wz);
                        break;
                    case SHAPE_SLAB_TOP:
                        emit_full_box(out, kind, st, fx, fy + 0.5f, fz, fx + 1.0f, fy + 1.0f, fz + 1.0f, pal, lp, at, true, &world, wx, wy, wz);
                        break;
                    case SHAPE_STAIR: {
                        const bool upside_down = (meta & 4) != 0;
                        const int dir = meta & 3;
                        const float by0 = upside_down ? (fy + 0.5f) : fy;
                        const float by1 = upside_down ? (fy + 1.0f) : (fy + 0.5f);
                        const float uy0 = upside_down ? fy : (fy + 0.5f);
                        const float uy1 = upside_down ? (fy + 0.5f) : (fy + 1.0f);
                        emit_full_box(out, kind, st, fx, by0, fz, fx + 1.0f, by1, fz + 1.0f, pal, lp, at, true, &world, wx, wy, wz);

                        // Quadrant mask: bit0=NW(-X,-Z), bit1=NE(+X,-Z), bit2=SW(-X,+Z), bit3=SE(+X,+Z)
                        auto dir_mask = [](int d) -> uint8_t {
                            if (d == 0) return 0xAu;  // +X: NE|SE
                            if (d == 1) return 0x5u;  // -X: NW|SW
                            if (d == 2) return 0xCu;  // +Z: SW|SE
                            return 0x3u;              // -Z: NW|NE
                        };
                        auto dir_dx = [](int d) -> int { return d == 0 ? 1 : (d == 1 ? -1 : 0); };
                        auto dir_dz = [](int d) -> int { return d == 2 ? 1 : (d == 3 ? -1 : 0); };
                        auto is_perp = [](int a, int b) -> bool { return (a < 2) != (b < 2); };

                        uint8_t qmask = dir_mask(dir);
                        const uint16_t back_st = world.get_block_state(wx + dir_dx(dir), wy, wz + dir_dz(dir));
                        const uint16_t front_st = world.get_block_state(wx - dir_dx(dir), wy, wz - dir_dz(dir));
                        if (pal.shape_for_state(back_st) == SHAPE_STAIR &&
                            (((back_st & 4) != 0) == upside_down) &&
                            is_perp(dir, back_st & 3)) {
                            qmask = static_cast<uint8_t>(qmask & dir_mask(back_st & 3));
                        } else if (pal.shape_for_state(front_st) == SHAPE_STAIR &&
                                   (((front_st & 4) != 0) == upside_down) &&
                                   is_perp(dir, front_st & 3)) {
                            qmask = static_cast<uint8_t>(qmask | dir_mask(front_st & 3));
                        }

                        const uint8_t u_skip = static_cast<uint8_t>(1u << (upside_down ? FACE_POS_Y : FACE_NEG_Y));
                        if (qmask == 0xAu)      emit_full_box(out, kind, st, fx + 0.5f, uy0, fz, fx + 1.0f, uy1, fz + 1.0f, pal, lp, at, true, &world, wx, wy, wz, u_skip);
                        else if (qmask == 0x5u) emit_full_box(out, kind, st, fx, uy0, fz, fx + 0.5f, uy1, fz + 1.0f, pal, lp, at, true, &world, wx, wy, wz, u_skip);
                        else if (qmask == 0xCu) emit_full_box(out, kind, st, fx, uy0, fz + 0.5f, fx + 1.0f, uy1, fz + 1.0f, pal, lp, at, true, &world, wx, wy, wz, u_skip);
                        else if (qmask == 0x3u) emit_full_box(out, kind, st, fx, uy0, fz, fx + 1.0f, uy1, fz + 0.5f, pal, lp, at, true, &world, wx, wy, wz, u_skip);
                        else {
                            if (qmask & 1u) emit_full_box(out, kind, st, fx, uy0, fz, fx + 0.5f, uy1, fz + 0.5f, pal, lp, at, true, &world, wx, wy, wz, u_skip);
                            if (qmask & 2u) emit_full_box(out, kind, st, fx + 0.5f, uy0, fz, fx + 1.0f, uy1, fz + 0.5f, pal, lp, at, true, &world, wx, wy, wz, u_skip);
                            if (qmask & 4u) emit_full_box(out, kind, st, fx, uy0, fz + 0.5f, fx + 0.5f, uy1, fz + 1.0f, pal, lp, at, true, &world, wx, wy, wz, u_skip);
                            if (qmask & 8u) emit_full_box(out, kind, st, fx + 0.5f, uy0, fz + 0.5f, fx + 1.0f, uy1, fz + 1.0f, pal, lp, at, true, &world, wx, wy, wz, u_skip);
                        }
                        break;
                    }
                    case SHAPE_TORCH: {
                        // Floor & tilted wall-mounted torches (MOD-05) with exact vanilla 7/16..9/16 x 6/16..16/16 UV crop
                        const int bid = st >> 4;
                        const bool lit = (bid != 75);
                        const uint32_t tlp = lit ? uniform_light_pack(15, 15) : lp;
                        const uint16_t tfl = static_cast<uint16_t>(lit ? (fl | TEX_FLAG_EMISSIVE) : (fl & ~TEX_FLAG_EMISSIVE));
                        if (meta == 1)      emit_tilted_box(out.cutout, fx + 0.08f, fy + 0.20f, fz + 0.5f, 0.20f, 0.0f, 0.0625f, 0.625f, base_layer, tfl, tlp, at);
                        else if (meta == 2) emit_tilted_box(out.cutout, fx + 0.92f, fy + 0.20f, fz + 0.5f, -0.20f, 0.0f, 0.0625f, 0.625f, base_layer, tfl, tlp, at);
                        else if (meta == 3) emit_tilted_box(out.cutout, fx + 0.5f, fy + 0.20f, fz + 0.08f, 0.0f, 0.20f, 0.0625f, 0.625f, base_layer, tfl, tlp, at);
                        else if (meta == 4) emit_tilted_box(out.cutout, fx + 0.5f, fy + 0.20f, fz + 0.92f, 0.0f, -0.20f, 0.0625f, 0.625f, base_layer, tfl, tlp, at);
                        else                emit_tilted_box(out.cutout, fx + 0.5f, fy, fz + 0.5f, 0.0f, 0.0f, 0.0625f, 0.625f, base_layer, tfl, tlp, at);
                        break;
                    }
                    case SHAPE_FENCE: {
                        emit_full_box(out, kind, st, fx + 0.375f, fy, fz + 0.375f, fx + 0.625f, fy + 1.0f, fz + 0.625f, pal, lp, at, true, &world, wx, wy, wz);
                        auto conn = [&](int dx, int dz) -> bool {
                            const uint16_t nst = world.get_block_state(wx + dx, wy, wz + dz);
                            const uint8_t ns = pal.shape_for_state(nst);
                            return ns == SHAPE_FENCE || ns == SHAPE_FENCE_GATE || pal.occludes_for_state(nst);
                        };
                        if (conn(1, 0)) {
                            emit_full_box(out, kind, st, fx + 0.625f, fy + 0.75f, fz + 0.4375f, fx + 1.0f, fy + 0.9375f, fz + 0.5625f, pal, lp, at, true, &world, wx, wy, wz, static_cast<uint8_t>(1u << FACE_NEG_X));
                            emit_full_box(out, kind, st, fx + 0.625f, fy + 0.375f, fz + 0.4375f, fx + 1.0f, fy + 0.5625f, fz + 0.5625f, pal, lp, at, true, &world, wx, wy, wz, static_cast<uint8_t>(1u << FACE_NEG_X));
                        }
                        if (conn(-1, 0)) {
                            emit_full_box(out, kind, st, fx, fy + 0.75f, fz + 0.4375f, fx + 0.375f, fy + 0.9375f, fz + 0.5625f, pal, lp, at, true, &world, wx, wy, wz, static_cast<uint8_t>(1u << FACE_POS_X));
                            emit_full_box(out, kind, st, fx, fy + 0.375f, fz + 0.4375f, fx + 0.375f, fy + 0.5625f, fz + 0.5625f, pal, lp, at, true, &world, wx, wy, wz, static_cast<uint8_t>(1u << FACE_POS_X));
                        }
                        if (conn(0, 1)) {
                            emit_full_box(out, kind, st, fx + 0.4375f, fy + 0.75f, fz + 0.625f, fx + 0.5625f, fy + 0.9375f, fz + 1.0f, pal, lp, at, true, &world, wx, wy, wz, static_cast<uint8_t>(1u << FACE_NEG_Z));
                            emit_full_box(out, kind, st, fx + 0.4375f, fy + 0.375f, fz + 0.625f, fx + 0.5625f, fy + 0.5625f, fz + 1.0f, pal, lp, at, true, &world, wx, wy, wz, static_cast<uint8_t>(1u << FACE_NEG_Z));
                        }
                        if (conn(0, -1)) {
                            emit_full_box(out, kind, st, fx + 0.4375f, fy + 0.75f, fz, fx + 0.5625f, fy + 0.9375f, fz + 0.375f, pal, lp, at, true, &world, wx, wy, wz, static_cast<uint8_t>(1u << FACE_POS_Z));
                            emit_full_box(out, kind, st, fx + 0.4375f, fy + 0.375f, fz, fx + 0.5625f, fy + 0.5625f, fz + 0.375f, pal, lp, at, true, &world, wx, wy, wz, static_cast<uint8_t>(1u << FACE_POS_Z));
                        }
                        break;
                    }
                    case SHAPE_WALL: {
                        emit_full_box(out, kind, st, fx + 0.25f, fy, fz + 0.25f, fx + 0.75f, fy + 1.0f, fz + 0.75f, pal, lp, at, true, &world, wx, wy, wz);
                        auto wconn = [&](int dx, int dz) -> bool {
                            const uint16_t nst = world.get_block_state(wx + dx, wy, wz + dz);
                            const uint8_t ns = pal.shape_for_state(nst);
                            return ns == SHAPE_WALL || ns == SHAPE_FENCE_GATE || pal.occludes_for_state(nst);
                        };
                        if (wconn(1, 0))  emit_full_box(out, kind, st, fx + 0.75f, fy, fz + 0.3125f, fx + 1.0f, fy + 0.8125f, fz + 0.6875f, pal, lp, at, true, &world, wx, wy, wz, static_cast<uint8_t>(1u << FACE_NEG_X));
                        if (wconn(-1, 0)) emit_full_box(out, kind, st, fx, fy, fz + 0.3125f, fx + 0.25f, fy + 0.8125f, fz + 0.6875f, pal, lp, at, true, &world, wx, wy, wz, static_cast<uint8_t>(1u << FACE_POS_X));
                        if (wconn(0, 1))  emit_full_box(out, kind, st, fx + 0.3125f, fy, fz + 0.75f, fx + 0.6875f, fy + 0.8125f, fz + 1.0f, pal, lp, at, true, &world, wx, wy, wz, static_cast<uint8_t>(1u << FACE_NEG_Z));
                        if (wconn(0, -1)) emit_full_box(out, kind, st, fx + 0.3125f, fy, fz, fx + 0.6875f, fy + 0.8125f, fz + 0.25f, pal, lp, at, true, &world, wx, wy, wz, static_cast<uint8_t>(1u << FACE_POS_Z));
                        break;
                    }
                    case SHAPE_FENCE_GATE: {
                        const bool open = (meta & 4) != 0;
                        const bool z_axis = (meta & 1) != 0;
                        if (!z_axis) {
                            emit_full_box(out, kind, st, fx, fy + 0.3125f, fz + 0.4375f, fx + 0.125f, fy + 1.0f, fz + 0.5625f, pal, lp, at, true, &world, wx, wy, wz);
                            emit_full_box(out, kind, st, fx + 0.875f, fy + 0.3125f, fz + 0.4375f, fx + 1.0f, fy + 1.0f, fz + 0.5625f, pal, lp, at, true, &world, wx, wy, wz);
                            if (!open) {
                                emit_full_box(out, kind, st, fx + 0.125f, fy + 0.375f, fz + 0.4375f, fx + 0.875f, fy + 0.5625f, fz + 0.5625f, pal, lp, at, true, &world, wx, wy, wz);
                                emit_full_box(out, kind, st, fx + 0.125f, fy + 0.75f, fz + 0.4375f, fx + 0.875f, fy + 0.9375f, fz + 0.5625f, pal, lp, at, true, &world, wx, wy, wz);
                                emit_full_box(out, kind, st, fx + 0.4375f, fy + 0.5625f, fz + 0.4375f, fx + 0.5625f, fy + 0.75f, fz + 0.5625f, pal, lp, at, true, &world, wx, wy, wz);
                            } else {
                                const float dz = ((meta & 2) == 0) ? 0.4375f : 0.0625f;
                                emit_full_box(out, kind, st, fx, fy + 0.375f, fz + dz, fx + 0.125f, fy + 0.9375f, fz + dz + 0.4375f, pal, lp, at, true, &world, wx, wy, wz);
                                emit_full_box(out, kind, st, fx + 0.875f, fy + 0.375f, fz + dz, fx + 1.0f, fy + 0.9375f, fz + dz + 0.4375f, pal, lp, at, true, &world, wx, wy, wz);
                            }
                        } else {
                            emit_full_box(out, kind, st, fx + 0.4375f, fy + 0.3125f, fz, fx + 0.5625f, fy + 1.0f, fz + 0.125f, pal, lp, at, true, &world, wx, wy, wz);
                            emit_full_box(out, kind, st, fx + 0.4375f, fy + 0.3125f, fz + 0.875f, fx + 0.5625f, fy + 1.0f, fz + 1.0f, pal, lp, at, true, &world, wx, wy, wz);
                            if (!open) {
                                emit_full_box(out, kind, st, fx + 0.4375f, fy + 0.375f, fz + 0.125f, fx + 0.5625f, fy + 0.5625f, fz + 0.875f, pal, lp, at, true, &world, wx, wy, wz);
                                emit_full_box(out, kind, st, fx + 0.4375f, fy + 0.75f, fz + 0.125f, fx + 0.5625f, fy + 0.9375f, fz + 0.875f, pal, lp, at, true, &world, wx, wy, wz);
                                emit_full_box(out, kind, st, fx + 0.4375f, fy + 0.5625f, fz + 0.4375f, fx + 0.5625f, fy + 0.75f, fz + 0.5625f, pal, lp, at, true, &world, wx, wy, wz);
                            } else {
                                const float dx = ((meta & 2) == 0) ? 0.0625f : 0.4375f;
                                emit_full_box(out, kind, st, fx + dx, fy + 0.375f, fz, fx + dx + 0.4375f, fy + 0.9375f, fz + 0.125f, pal, lp, at, true, &world, wx, wy, wz);
                                emit_full_box(out, kind, st, fx + dx, fy + 0.375f, fz + 0.875f, fx + dx + 0.4375f, fy + 0.9375f, fz + 1.0f, pal, lp, at, true, &world, wx, wy, wz);
                            }
                        }
                        break;
                    }
                    case SHAPE_PANE: {
                        auto pconn = [&](int dx, int dz) -> bool {
                            const uint16_t nst = world.get_block_state(wx + dx, wy, wz + dz);
                            return pal.shape_for_state(nst) == SHAPE_PANE || pal.occludes_for_state(nst);
                        };
                        const bool glass = opts.ctm && ((st >> 4) == 102 || (st >> 4) == 160);
                        auto goes_on = [&](int dx, int dy, int dz) { return glass && world.get_block_state(wx + dx, wy + dy, wz + dz) == st; };
                        const bool up = goes_on(0, 1, 0), down = goes_on(0, -1, 0);
                        const uint8_t stacked = static_cast<uint8_t>((up ? 1u << FACE_POS_Y : 0u) | (down ? 1u << FACE_NEG_Y : 0u));
                        std::vector<TexturedQuad>& made = kind == BLK_KIND_TRANSLUCENT ? out.translucent : out.cutout;
                        const size_t first = made.size();
                        const bool px = pconn(1, 0), nx = pconn(-1, 0);
                        const bool pz = pconn(0, 1), nz = pconn(0, -1);
                        if (!px && !nx && !pz && !nz) {
                            emit_full_box(out, kind, st, fx + 0.4375f, fy, fz, fx + 0.5625f, fy + 1.0f, fz + 1.0f, pal, lp, at, true, &world, wx, wy, wz, stacked);
                            emit_full_box(out, kind, st, fx, fy, fz + 0.4375f, fx + 1.0f, fy + 1.0f, fz + 0.5625f, pal, lp, at, true, &world, wx, wy, wz, stacked);
                        } else {
                            emit_full_box(out, kind, st, fx + 0.4375f, fy, fz + 0.4375f, fx + 0.5625f, fy + 1.0f, fz + 0.5625f, pal, lp, at, true, &world, wx, wy, wz, stacked);
                            if (px) emit_full_box(out, kind, st, fx + 0.5625f, fy, fz + 0.4375f, fx + 1.0f, fy + 1.0f, fz + 0.5625f, pal, lp, at, true, &world, wx, wy, wz, static_cast<uint8_t>(stacked | 1u << FACE_NEG_X));
                            if (nx) emit_full_box(out, kind, st, fx, fy, fz + 0.4375f, fx + 0.4375f, fy + 1.0f, fz + 0.5625f, pal, lp, at, true, &world, wx, wy, wz, static_cast<uint8_t>(stacked | 1u << FACE_POS_X));
                            if (pz) emit_full_box(out, kind, st, fx + 0.4375f, fy, fz + 0.5625f, fx + 0.5625f, fy + 1.0f, fz + 1.0f, pal, lp, at, true, &world, wx, wy, wz, static_cast<uint8_t>(stacked | 1u << FACE_NEG_Z));
                            if (nz) emit_full_box(out, kind, st, fx + 0.4375f, fy, fz, fx + 0.5625f, fy + 1.0f, fz + 0.4375f, pal, lp, at, true, &world, wx, wy, wz, static_cast<uint8_t>(stacked | 1u << FACE_POS_Z));
                        }
                        // Panes that go on next door lose their frame there
                        for (size_t q = first; glass && q < made.size(); ++q) {
                            TexturedQuad& p = made[q];
                            const uint32_t face = (p.layer_flags >> 24u) & 7u;
                            if (face == FACE_POS_Y || face == FACE_NEG_Y) continue;
                            const int rx = face == FACE_POS_Z ? 1 : face == FACE_NEG_Z ? -1 : 0, rz = face == FACE_POS_X ? -1 : face == FACE_NEG_X ? 1 : 0;
                            auto trim = [](float& from, float& size, bool start, bool end) {
                                const float a = start ? std::max(from, kGlassFrame) : from, b = end ? std::min(from + size, 1.0f - kGlassFrame) : from + size;
                                from = a;
                                size = b - a;
                            };
                            trim(p.uv0[0], p.uv_size[0], goes_on(-rx, 0, -rz), goes_on(rx, 0, rz));
                            trim(p.uv0[1], p.uv_size[1], up, down);
                        }
                        break;
                    }
                    case SHAPE_LADDER: {
                        // Single crisp cutout quad (cu_prog_ disables culling -> visible from both sides, zero z-fighting!)
                        // MC 1.8.9 ladder meta: 2=attached to +Z wall, 3=-Z wall, 4=+X wall, 5=-X wall
                        const float t = 0.05f;
                        if (meta == 3)      emit_box_face(out.cutout, fx, fy, fz, fx + 1.0f, fy + 1.0f, fz + t, FACE_POS_Z, base_layer, fl, lp, at, 0, 0, 1, 1);
                        else if (meta == 4) emit_box_face(out.cutout, fx + 1.0f - t, fy, fz, fx + 1.0f, fy + 1.0f, fz + 1.0f, FACE_NEG_X, base_layer, fl, lp, at, 0, 0, 1, 1);
                        else if (meta == 5) emit_box_face(out.cutout, fx, fy, fz, fx + t, fy + 1.0f, fz + 1.0f, FACE_POS_X, base_layer, fl, lp, at, 0, 0, 1, 1);
                        else                emit_box_face(out.cutout, fx, fy, fz + 1.0f - t, fx + 1.0f, fy + 1.0f, fz + 1.0f, FACE_NEG_Z, base_layer, fl, lp, at, 0, 0, 1, 1);
                        break;
                    }
                    case SHAPE_RAIL: {
                        const float y_low = fy + 0.0625f;
                        const float y_high = fy + 1.0625f;
                        TexturedQuad q{};
                        q.layer_flags = pack_layer_flags(base_layer, fl, FACE_POS_Y, false, false, false);
                        q.sky_blk = lp; q.ao_tint = at;
                        q.uv0[0] = 0; q.uv0[1] = 0; q.uv_size[0] = 1; q.uv_size[1] = 1;
                        const int rm = meta & 0xF;
                        if (rm == 1) { // flat E-W (rotate UV 90 deg so rails run along X)
                            q.p0[0] = fx; q.p0[1] = y_low; q.p0[2] = fz + 1.0f;
                            q.du[0] = 0.0f; q.du[1] = 0.0f; q.du[2] = -1.0f;
                            q.dv[0] = 1.0f; q.dv[1] = 0.0f; q.dv[2] = 0.0f;
                        } else if (rm == 2) { // ascending east (+X)
                            q.p0[0] = fx; q.p0[1] = y_low; q.p0[2] = fz + 1.0f;
                            q.du[0] = 0.0f; q.du[1] = 0.0f; q.du[2] = -1.0f;
                            q.dv[0] = 1.0f; q.dv[1] = y_high - y_low; q.dv[2] = 0.0f;
                        } else if (rm == 3) { // ascending west (-X)
                            q.p0[0] = fx; q.p0[1] = y_high; q.p0[2] = fz + 1.0f;
                            q.du[0] = 0.0f; q.du[1] = 0.0f; q.du[2] = -1.0f;
                            q.dv[0] = 1.0f; q.dv[1] = y_low - y_high; q.dv[2] = 0.0f;
                        } else if (rm == 4) { // ascending north (-Z)
                            q.p0[0] = fx; q.p0[1] = y_high; q.p0[2] = fz;
                            q.du[0] = 1.0f; q.du[1] = 0.0f; q.du[2] = 0.0f;
                            q.dv[0] = 0.0f; q.dv[1] = y_low - y_high; q.dv[2] = 1.0f;
                        } else if (rm == 5) { // ascending south (+Z)
                            q.p0[0] = fx; q.p0[1] = y_low; q.p0[2] = fz;
                            q.du[0] = 1.0f; q.du[1] = 0.0f; q.du[2] = 0.0f;
                            q.dv[0] = 0.0f; q.dv[1] = y_high - y_low; q.dv[2] = 1.0f;
                        } else if (rm == 7) { // curved SW
                            q.p0[0] = fx + 1.0f; q.p0[1] = y_low; q.p0[2] = fz;
                            q.du[0] = 0.0f; q.du[1] = 0.0f; q.du[2] = 1.0f;
                            q.dv[0] = -1.0f; q.dv[1] = 0.0f; q.dv[2] = 0.0f;
                        } else if (rm == 8) { // curved NW
                            q.p0[0] = fx + 1.0f; q.p0[1] = y_low; q.p0[2] = fz + 1.0f;
                            q.du[0] = -1.0f; q.du[1] = 0.0f; q.du[2] = 0.0f;
                            q.dv[0] = 0.0f; q.dv[1] = 0.0f; q.dv[2] = -1.0f;
                        } else if (rm == 9) { // curved NE
                            q.p0[0] = fx; q.p0[1] = y_low; q.p0[2] = fz + 1.0f;
                            q.du[0] = 0.0f; q.du[1] = 0.0f; q.du[2] = -1.0f;
                            q.dv[0] = 1.0f; q.dv[1] = 0.0f; q.dv[2] = 0.0f;
                        } else { // rm==0 (flat N-S) or rm==6 (curved SE)
                            q.p0[0] = fx; q.p0[1] = y_low; q.p0[2] = fz;
                            q.du[0] = 1.0f; q.du[1] = 0.0f; q.du[2] = 0.0f;
                            q.dv[0] = 0.0f; q.dv[1] = 0.0f; q.dv[2] = 1.0f;
                        }
                        out.cutout.push_back(q);
                        break;
                    }
                    case SHAPE_DOOR: {
                        // Match collision.cpp exact MC 1.8.9 facing + hinge_right logic
                        int lower_meta = meta;
                        int upper_meta = 0;
                        if ((meta & 8) != 0) {
                            upper_meta = meta;
                            if (wy > 0) lower_meta = world.get_block_state(wx, wy - 1, wz) & 0xFu;
                        } else if (wy < 255) {
                            upper_meta = world.get_block_state(wx, wy + 1, wz) & 0xFu;
                        }
                        const int facing = lower_meta & 3;
                        const bool is_open = (lower_meta & 4) != 0;
                        const bool hinge_right = (upper_meta & 1) != 0;
                        const float d = 0.1875f;
                        if (!is_open) {
                            if (facing == 0)      emit_full_box(out, kind, st, fx, fy, fz, fx + d, fy + 1.0f, fz + 1.0f, pal, lp, at, true, &world, wx, wy, wz);
                            else if (facing == 1) emit_full_box(out, kind, st, fx, fy, fz, fx + 1.0f, fy + 1.0f, fz + d, pal, lp, at, true, &world, wx, wy, wz);
                            else if (facing == 2) emit_full_box(out, kind, st, fx + 1.0f - d, fy, fz, fx + 1.0f, fy + 1.0f, fz + 1.0f, pal, lp, at, true, &world, wx, wy, wz);
                            else                  emit_full_box(out, kind, st, fx, fy, fz + 1.0f - d, fx + 1.0f, fy + 1.0f, fz + 1.0f, pal, lp, at, true, &world, wx, wy, wz);
                        } else {
                            if (facing == 0) {
                                if (!hinge_right) emit_full_box(out, kind, st, fx, fy, fz, fx + 1.0f, fy + 1.0f, fz + d, pal, lp, at, true, &world, wx, wy, wz);
                                else              emit_full_box(out, kind, st, fx, fy, fz + 1.0f - d, fx + 1.0f, fy + 1.0f, fz + 1.0f, pal, lp, at, true, &world, wx, wy, wz);
                            } else if (facing == 1) {
                                if (!hinge_right) emit_full_box(out, kind, st, fx + 1.0f - d, fy, fz, fx + 1.0f, fy + 1.0f, fz + 1.0f, pal, lp, at, true, &world, wx, wy, wz);
                                else              emit_full_box(out, kind, st, fx, fy, fz, fx + d, fy + 1.0f, fz + 1.0f, pal, lp, at, true, &world, wx, wy, wz);
                            } else if (facing == 2) {
                                if (!hinge_right) emit_full_box(out, kind, st, fx, fy, fz + 1.0f - d, fx + 1.0f, fy + 1.0f, fz + 1.0f, pal, lp, at, true, &world, wx, wy, wz);
                                else              emit_full_box(out, kind, st, fx, fy, fz, fx + 1.0f, fy + 1.0f, fz + d, pal, lp, at, true, &world, wx, wy, wz);
                            } else {
                                if (!hinge_right) emit_full_box(out, kind, st, fx, fy, fz, fx + d, fy + 1.0f, fz + 1.0f, pal, lp, at, true, &world, wx, wy, wz);
                                else              emit_full_box(out, kind, st, fx + 1.0f - d, fy, fz, fx + 1.0f, fy + 1.0f, fz + 1.0f, pal, lp, at, true, &world, wx, wy, wz);
                            }
                        }
                        break;
                    }
                    case SHAPE_TRAPDOOR: {
                        const bool open = (meta & 4) != 0;
                        const bool top = (meta & 8) != 0;
                        const float d = 0.1875f;
                        if (!open) {
                            if (top) emit_full_box(out, kind, st, fx, fy + 1.0f - d, fz, fx + 1.0f, fy + 1.0f, fz + 1.0f, pal, lp, at, true, &world, wx, wy, wz);
                            else     emit_full_box(out, kind, st, fx, fy, fz, fx + 1.0f, fy + d, fz + 1.0f, pal, lp, at, true, &world, wx, wy, wz);
                        } else {
                            const int f = meta & 3;
                            if (f == 0)      emit_full_box(out, kind, st, fx, fy, fz + 1.0f - d, fx + 1.0f, fy + 1.0f, fz + 1.0f, pal, lp, at, true, &world, wx, wy, wz);
                            else if (f == 1) emit_full_box(out, kind, st, fx, fy, fz, fx + 1.0f, fy + 1.0f, fz + d, pal, lp, at, true, &world, wx, wy, wz);
                            else if (f == 2) emit_full_box(out, kind, st, fx + 1.0f - d, fy, fz, fx + 1.0f, fy + 1.0f, fz + 1.0f, pal, lp, at, true, &world, wx, wy, wz);
                            else             emit_full_box(out, kind, st, fx, fy, fz, fx + d, fy + 1.0f, fz + 1.0f, pal, lp, at, true, &world, wx, wy, wz);
                        }
                        break;
                    }
                    case SHAPE_VINE: {
                        // MC 1.8.9 vine meta bitmask: 1=south(+Z), 2=west(-X), 4=north(-Z), 8=east(+X)
                        const float t = 0.05f;
                        if (meta & 1) emit_box_face(out.cutout, fx, fy, fz + 1.0f - t, fx + 1.0f, fy + 1.0f, fz + 1.0f, FACE_NEG_Z, base_layer, fl, lp, at, 0, 0, 1, 1);
                        if (meta & 2) emit_box_face(out.cutout, fx, fy, fz, fx + t, fy + 1.0f, fz + 1.0f, FACE_POS_X, base_layer, fl, lp, at, 0, 0, 1, 1);
                        if (meta & 4) emit_box_face(out.cutout, fx, fy, fz, fx + 1.0f, fy + 1.0f, fz + t, FACE_POS_Z, base_layer, fl, lp, at, 0, 0, 1, 1);
                        if (meta & 8) emit_box_face(out.cutout, fx + 1.0f - t, fy, fz, fx + 1.0f, fy + 1.0f, fz + 1.0f, FACE_NEG_X, base_layer, fl, lp, at, 0, 0, 1, 1);
                        if (meta == 0) emit_box_face(out.cutout, fx, fy + 0.95f, fz, fx + 1.0f, fy + 1.0f, fz + 1.0f, FACE_NEG_Y, base_layer, fl, lp, at, 0, 0, 1, 1);
                        break;
                    }
                    case SHAPE_CACTUS:
                        emit_full_box(out, kind, st, fx + 0.0625f, fy, fz + 0.0625f, fx + 0.9375f, fy + 1.0f, fz + 0.9375f, pal, lp, at, true, &world, wx, wy, wz);
                        break;
                    case SHAPE_FARMLAND:
                        emit_full_box(out, kind, st, fx, fy, fz, fx + 1.0f, fy + 0.9375f, fz + 1.0f, pal, lp, at, true, &world, wx, wy, wz);
                        break;
                    case SHAPE_CHEST: {
                        if (meta & 8) break;  // not a real one: the lid is moving, and the entity renderer draws this chest
                        const uint16_t top_l = pal.layer_for_face(st, FACE_POS_Y);
                        const uint16_t front_l = pal.layer_for_face(st, FACE_POS_Z);
                        const uint16_t side_l = pal.layer_for_face(st, FACE_POS_X);
                        const uint32_t front_face = (meta == 2) ? FACE_NEG_Z : (meta == 4) ? FACE_NEG_X : (meta == 5) ? FACE_POS_X : FACE_POS_Z;
                        const float x0 = fx + 0.0625f, x1 = fx + 0.9375f, z0 = fz + 0.0625f, z1 = fz + 0.9375f, y1 = fy + 0.875f;
                        for (uint32_t f = 0; f < 6u; ++f) {
                            if (f == FACE_NEG_Y && pal.occludes_for_state(world.get_block_state(wx, wy - 1, wz))) continue;
                            const uint16_t lyr = (f == FACE_POS_Y || f == FACE_NEG_Y) ? top_l : (f == front_face ? front_l : side_l);
                            if (lyr == 0xFFFFu) continue;
                            emit_box_face(out.op_face[f], x0, fy, z0, x1, y1, z1, f, lyr, pal.flags_for_face(st, f), lp, at, 0, 0, 1, 1);
                        }
                        if (!opts.simple_block_entities) {
                            const uint32_t latch_at = uniform_ao_tint(3, 0xD8D8D8u);
                            const uint16_t iron_st = (st >> 4) == 130 ? (41u << 4) : (42u << 4);
                            if (front_face == FACE_POS_Z)      emit_full_box(out, BLK_KIND_OPAQUE, iron_st, fx + 0.4375f, fy + 0.4375f, z1, fx + 0.5625f, fy + 0.6875f, z1 + 0.0625f, pal, lp, latch_at, false);
                            else if (front_face == FACE_NEG_Z) emit_full_box(out, BLK_KIND_OPAQUE, iron_st, fx + 0.4375f, fy + 0.4375f, z0 - 0.0625f, fx + 0.5625f, fy + 0.6875f, z0, pal, lp, latch_at, false);
                            else if (front_face == FACE_POS_X) emit_full_box(out, BLK_KIND_OPAQUE, iron_st, x1, fy + 0.4375f, fz + 0.4375f, x1 + 0.0625f, fy + 0.6875f, fz + 0.5625f, pal, lp, latch_at, false);
                            else                               emit_full_box(out, BLK_KIND_OPAQUE, iron_st, x0 - 0.0625f, fy + 0.4375f, fz + 0.4375f, x0, fy + 0.6875f, fz + 0.5625f, pal, lp, latch_at, false);
                        }
                        break;
                    }
                    case SHAPE_BED:
                        emit_full_box(out, kind, st, fx, fy + 0.1875f, fz, fx + 1.0f, fy + 0.5625f, fz + 1.0f, pal, lp, at, true, &world, wx, wy, wz);
                        emit_full_box(out, kind, (5u << 4), fx, fy, fz, fx + 0.1875f, fy + 0.1875f, fz + 0.1875f, pal, lp, uniform_ao_tint(3, 0xFFFFFFu), true, &world, wx, wy, wz);
                        emit_full_box(out, kind, (5u << 4), fx + 0.8125f, fy, fz, fx + 1.0f, fy + 0.1875f, fz + 0.1875f, pal, lp, uniform_ao_tint(3, 0xFFFFFFu), true, &world, wx, wy, wz);
                        emit_full_box(out, kind, (5u << 4), fx, fy, fz + 0.8125f, fx + 0.1875f, fy + 0.1875f, fz + 1.0f, pal, lp, uniform_ao_tint(3, 0xFFFFFFu), true, &world, wx, wy, wz);
                        emit_full_box(out, kind, (5u << 4), fx + 0.8125f, fy, fz + 0.8125f, fx + 1.0f, fy + 0.1875f, fz + 1.0f, pal, lp, uniform_ao_tint(3, 0xFFFFFFu), true, &world, wx, wy, wz);
                        break;
                    case SHAPE_FIRE: {
                        const uint16_t f0 = pal.layer_for_face(st, FACE_POS_Z);
                        const uint16_t f1_raw = pal.layer_for_face(st, FACE_POS_Y);
                        const uint16_t f1 = (f1_raw != 0xFFFFu) ? f1_raw : f0;
                        const uint32_t flp = uniform_light_pack(15, 15);
                        const uint16_t ffl = static_cast<uint16_t>(fl | TEX_FLAG_EMISSIVE | TEX_FLAG_WIND_SWAY);
                        const uint32_t fat = uniform_ao_tint(3, 0xFFFFFFu);
                        auto push_flame = [&](float ax, float ay, float az, float ux, float uy, float uz,
                                              float vx, float vy, float vz, uint16_t lyr) {
                            TexturedQuad q{};
                            q.p0[0] = ax; q.p0[1] = ay; q.p0[2] = az;
                            q.du[0] = ux; q.du[1] = uy; q.du[2] = uz;
                            q.dv[0] = vx; q.dv[1] = vy; q.dv[2] = vz;
                            q.layer_flags = pack_layer_flags(lyr, ffl, FACE_POS_Z, false, true, false);
                            q.sky_blk = flp; q.ao_tint = fat;
                            q.uv0[0] = 0.0f; q.uv0[1] = 0.0f; q.uv_size[0] = 1.0f; q.uv_size[1] = 1.0f;
                            out.cutout.push_back(q);
                        };
                        push_flame(fx + 0.08f, fy + 1.15f, fz + 0.22f, 0.84f, 0, 0, 0, -1.15f, -0.20f, f0);
                        push_flame(fx + 0.92f, fy + 1.15f, fz + 0.78f, -0.84f, 0, 0, 0, -1.15f, 0.20f, f0);
                        push_flame(fx + 0.22f, fy + 1.15f, fz + 0.92f, 0, 0, -0.84f, -0.20f, -1.15f, 0, f1);
                        push_flame(fx + 0.78f, fy + 1.15f, fz + 0.08f, 0, 0, 0.84f, 0.20f, -1.15f, 0, f1);
                        push_flame(fx + 0.14f, fy + 1.05f, fz + 0.14f, 0.72f, 0, 0.72f, 0, -1.05f, 0, f1);
                        push_flame(fx + 0.86f, fy + 1.05f, fz + 0.14f, -0.72f, 0, 0.72f, 0, -1.05f, 0, f0);
                        break;
                    }
                    case SHAPE_SIGN: {
                        const int bid = st >> 4;
                        if (bid == 63) {
                            emit_full_box(out, kind, st, fx + 0.4375f, fy, fz + 0.4375f, fx + 0.5625f, fy + 0.5625f, fz + 0.5625f, pal, lp, at);
                            const bool ew = (((meta + 2) & 4) != 0);
                            if (ew) emit_full_box(out, kind, st, fx + 0.4375f, fy + 0.5625f, fz + 0.0625f, fx + 0.5625f, fy + 1.0625f, fz + 0.9375f, pal, lp, at);
                            else    emit_full_box(out, kind, st, fx + 0.0625f, fy + 0.5625f, fz + 0.4375f, fx + 0.9375f, fy + 1.0625f, fz + 0.5625f, pal, lp, at);
                        } else {
                            if (meta == 3)      emit_full_box(out, kind, st, fx + 0.0625f, fy + 0.25f, fz, fx + 0.9375f, fy + 0.75f, fz + 0.08f, pal, lp, at);
                            else if (meta == 4) emit_full_box(out, kind, st, fx + 0.92f, fy + 0.25f, fz + 0.0625f, fx + 1.0f, fy + 0.75f, fz + 0.9375f, pal, lp, at);
                            else if (meta == 5) emit_full_box(out, kind, st, fx, fy + 0.25f, fz + 0.0625f, fx + 0.08f, fy + 0.75f, fz + 0.9375f, pal, lp, at);
                            else                emit_full_box(out, kind, st, fx + 0.0625f, fy + 0.25f, fz + 0.92f, fx + 0.9375f, fy + 0.75f, fz + 1.0f, pal, lp, at);
                        }
                        break;
                    }
                    case SHAPE_BANNER: {
                        const int bid = st >> 4;
                        if (bid == 176) {
                            emit_full_box(out, kind, (5u << 4), fx + 0.45f, fy, fz + 0.45f, fx + 0.55f, fy + 1.75f, fz + 0.55f, pal, lp, at);
                            emit_full_box(out, kind, st, fx + 0.125f, fy + 0.25f, fz + 0.48f, fx + 0.875f, fy + 1.65f, fz + 0.56f, pal, lp, at);
                        } else {
                            if (meta == 3)      emit_full_box(out, kind, st, fx + 0.125f, fy - 0.5f, fz, fx + 0.875f, fy + 0.95f, fz + 0.08f, pal, lp, at);
                            else if (meta == 4) emit_full_box(out, kind, st, fx + 0.92f, fy - 0.5f, fz + 0.125f, fx + 1.0f, fy + 0.95f, fz + 0.875f, pal, lp, at);
                            else if (meta == 5) emit_full_box(out, kind, st, fx, fy - 0.5f, fz + 0.125f, fx + 0.08f, fy + 0.95f, fz + 0.875f, pal, lp, at);
                            else                emit_full_box(out, kind, st, fx + 0.125f, fy - 0.5f, fz + 0.92f, fx + 0.875f, fy + 0.95f, fz + 1.0f, pal, lp, at);
                        }
                        break;
                    }
                    case SHAPE_POT: {
                        emit_full_box(out, kind, st, fx + 0.3125f, fy, fz + 0.3125f, fx + 0.6875f, fy + 0.375f, fz + 0.6875f, pal, lp, at, false);
                        if (!opts.simple_block_entities && meta > 0) {
                            const uint16_t fl_st = static_cast<uint16_t>(38u << 4);
                            const uint16_t fl_l = pal.layer_for_face(fl_st, FACE_POS_Z);
                            if (fl_l != 0xFFFFu) {
                                const uint16_t fl_f = pal.flags_for_face(fl_st, FACE_POS_Z);
                                const uint32_t lf = pack_layer_flags(fl_l, fl_f, FACE_POS_Z, false, true, false);
                                const uint32_t fl_at = uniform_ao_tint(3, 0xFFFFFFu);
                                const float cx0 = fx + 0.26f, cx1 = fx + 0.74f;
                                const float cz0 = fz + 0.26f, cz1 = fz + 0.74f;
                                const float yb = fy + 0.32f, yt = fy + 0.88f;
                                TexturedQuad q1{};
                                q1.p0[0] = cx0; q1.p0[1] = yt; q1.p0[2] = cz0;
                                q1.du[0] = cx1 - cx0; q1.du[2] = cz1 - cz0;
                                q1.dv[1] = -(yt - yb);
                                q1.layer_flags = lf; q1.sky_blk = lp; q1.ao_tint = fl_at;
                                q1.uv0[0] = 0; q1.uv0[1] = 0; q1.uv_size[0] = 1; q1.uv_size[1] = 1;
                                out.cutout.push_back(q1);
                                TexturedQuad q2{};
                                q2.p0[0] = cx1; q2.p0[1] = yt; q2.p0[2] = cz0;
                                q2.du[0] = cx0 - cx1; q2.du[2] = cz1 - cz0;
                                q2.dv[1] = -(yt - yb);
                                q2.layer_flags = lf; q2.sky_blk = lp; q2.ao_tint = fl_at;
                                q2.uv0[0] = 0; q2.uv0[1] = 0; q2.uv_size[0] = 1; q2.uv_size[1] = 1;
                                out.cutout.push_back(q2);
                            }
                        }
                        break;
                    }
                    case SHAPE_LEVER: {
                        const int dir = meta & 7;
                        emit_full_box(out, kind, (4u << 4), fx + 0.34f, fy, fz + 0.34f, fx + 0.66f, fy + 0.1875f, fz + 0.66f, pal, lp, at);
                        emit_full_box(out, kind, (5u << 4), fx + 0.4375f, fy + 0.125f, fz + (dir & 1 ? 0.375f : 0.4375f),
                                      fx + 0.5625f, fy + 0.625f, fz + (dir & 1 ? 0.50f : 0.5625f), pal, lp, at);
                        break;
                    }
                    case SHAPE_TRIPWIRE_HOOK: {
                        const int dir = meta & 3;
                        if (dir == 0)      emit_full_box(out, kind, (5u << 4), fx + 0.375f, fy + 0.0625f, fz, fx + 0.625f, fy + 0.625f, fz + 0.1875f, pal, lp, at);
                        else if (dir == 1) emit_full_box(out, kind, (5u << 4), fx + 0.8125f, fy + 0.0625f, fz + 0.375f, fx + 1.0f, fy + 0.625f, fz + 0.625f, pal, lp, at);
                        else if (dir == 2) emit_full_box(out, kind, (5u << 4), fx + 0.375f, fy + 0.0625f, fz + 0.8125f, fx + 0.625f, fy + 0.625f, fz + 1.0f, pal, lp, at);
                        else               emit_full_box(out, kind, (5u << 4), fx, fy + 0.0625f, fz + 0.375f, fx + 0.1875f, fy + 0.625f, fz + 0.625f, pal, lp, at);
                        break;
                    }
                    case SHAPE_PISTON_HEAD: {
                        const int dir = meta & 7;
                        if (dir == 0) {
                            emit_full_box(out, kind, st, fx, fy, fz, fx + 1.0f, fy + 0.25f, fz + 1.0f, pal, lp, at);
                            emit_full_box(out, kind, st, fx + 0.375f, fy + 0.25f, fz + 0.375f, fx + 0.625f, fy + 1.0f, fz + 0.625f, pal, lp, at);
                        } else if (dir == 2) {
                            emit_full_box(out, kind, st, fx, fy, fz, fx + 1.0f, fy + 1.0f, fz + 0.25f, pal, lp, at);
                            emit_full_box(out, kind, st, fx + 0.375f, fy + 0.375f, fz + 0.25f, fx + 0.625f, fy + 0.625f, fz + 1.0f, pal, lp, at);
                        } else if (dir == 3) {
                            emit_full_box(out, kind, st, fx, fy, fz + 0.75f, fx + 1.0f, fy + 1.0f, fz + 1.0f, pal, lp, at);
                            emit_full_box(out, kind, st, fx + 0.375f, fy + 0.375f, fz, fx + 0.625f, fy + 0.625f, fz + 0.75f, pal, lp, at);
                        } else if (dir == 4) {
                            emit_full_box(out, kind, st, fx, fy, fz, fx + 0.25f, fy + 1.0f, fz + 1.0f, pal, lp, at);
                            emit_full_box(out, kind, st, fx + 0.25f, fy + 0.375f, fz + 0.375f, fx + 1.0f, fy + 0.625f, fz + 0.625f, pal, lp, at);
                        } else if (dir == 5) {
                            emit_full_box(out, kind, st, fx + 0.75f, fy, fz, fx + 1.0f, fy + 1.0f, fz + 1.0f, pal, lp, at);
                            emit_full_box(out, kind, st, fx, fy + 0.375f, fz + 0.375f, fx + 0.75f, fy + 0.625f, fz + 0.625f, pal, lp, at);
                        } else {
                            emit_full_box(out, kind, st, fx, fy + 0.75f, fz, fx + 1.0f, fy + 1.0f, fz + 1.0f, pal, lp, at);
                            emit_full_box(out, kind, st, fx + 0.375f, fy, fz + 0.375f, fx + 0.625f, fy + 0.75f, fz + 0.625f, pal, lp, at);
                        }
                        break;
                    }
                    case SHAPE_SOUL_SAND:
                        emit_full_box(out, kind, st, fx, fy, fz, fx + 1.0f, fy + 0.875f, fz + 1.0f, pal, lp, at);
                        break;
                    case SHAPE_BREWING_STAND: {
                        if (opts.simple_block_entities) {
                            emit_full_box(out, kind, st, fx + 0.25f, fy, fz + 0.25f, fx + 0.75f, fy + 0.875f, fz + 0.75f, pal, lp, at);
                            break;
                        }
                        const uint16_t base_l = pal.layer_for_face(st, FACE_POS_Y);
                        const uint16_t stand_l = pal.layer_for_face(st, FACE_POS_Z);
                        emit_box_face(out.op_face[FACE_POS_Y], fx + 0.0625f, fy, fz + 0.0625f, fx + 0.9375f, fy + 0.125f, fz + 0.9375f,
                                      FACE_POS_Y, base_l, 0u, lp, at, 0, 0, 1, 1);
                        const uint32_t lf = pack_layer_flags(stand_l, pal.flags_for_face(st, FACE_POS_Z), FACE_POS_Z, false, true, false);
                        TexturedQuad q1{}, q2{};
                        q1.p0[0] = fx + 0.15f; q1.p0[1] = fy + 0.94f; q1.p0[2] = fz + 0.15f;
                        q1.du[0] = 0.70f; q1.du[1] = 0; q1.du[2] = 0.70f;
                        q1.dv[0] = 0; q1.dv[1] = -0.94f; q1.dv[2] = 0;
                        q1.layer_flags = lf; q1.sky_blk = lp; q1.ao_tint = at;
                        q1.uv0[0] = 0; q1.uv0[1] = 0; q1.uv_size[0] = 1; q1.uv_size[1] = 1;
                        q2 = q1; q2.p0[0] = fx + 0.85f; q2.du[0] = -0.70f;
                        out.cutout.push_back(q1);
                        out.cutout.push_back(q2);
                        break;
                    }
                    case SHAPE_CAULDRON: {
                        const float t = 0.125f;
                        emit_full_box(out, kind, st, fx, fy, fz, fx + 1.0f, fy + 0.25f, fz + 1.0f, pal, lp, at);
                        emit_full_box(out, kind, st, fx, fy + 0.25f, fz, fx + t, fy + 1.0f, fz + 1.0f, pal, lp, at);
                        emit_full_box(out, kind, st, fx + 1.0f - t, fy + 0.25f, fz, fx + 1.0f, fy + 1.0f, fz + 1.0f, pal, lp, at);
                        emit_full_box(out, kind, st, fx + t, fy + 0.25f, fz, fx + 1.0f - t, fy + 1.0f, fz + t, pal, lp, at);
                        emit_full_box(out, kind, st, fx + t, fy + 0.25f, fz + 1.0f - t, fx + 1.0f - t, fy + 1.0f, fz + 1.0f, pal, lp, at);
                        if ((meta & 3) > 0) {
                            const float wy_l = fy + 0.375f + static_cast<float>((meta & 3) - 1) * 0.1875f;
                            const uint16_t wl = pal.layer_for_face((9u << 4), FACE_POS_Y);
                            if (wl != 0xFFFFu) {
                                emit_box_face(out.translucent, fx + t, fy + 0.25f, fz + t, fx + 1.0f - t, wy_l, fz + 1.0f - t,
                                              FACE_POS_Y, wl, TEX_FLAG_TRANSLUCENT | TEX_FLAG_WATER | TEX_FLAG_BIOME_TINT,
                                              lp, uniform_ao_tint(3, sample_biome_tint(world, wx, wz, true, bio_rad)), 0.8f, 0.8f, 0.8f, 0.8f, false, false);
                            }
                        }
                        break;
                    }
                    case SHAPE_END_PORTAL:
                        emit_box_face(out.op_face[FACE_POS_Y], fx, fy + 0.25f, fz, fx + 1.0f, fy + 0.75f, fz + 1.0f,
                                      FACE_POS_Y, base_layer, TEX_FLAG_EMISSIVE, uniform_light_pack(15, 15), uniform_ao_tint(3, 0x0A0E1Cu), 0, 0, 1, 1);
                        break;
                    case SHAPE_END_PORTAL_FRAME: {
                        emit_full_box(out, kind, st, fx, fy, fz, fx + 1.0f, fy + 0.8125f, fz + 1.0f, pal, lp, at);
                        if ((meta & 4) != 0) {
                            const uint16_t eye_l = pal.layer_for_face(st, FACE_NEG_Y);
                            if (eye_l != 0xFFFFu) {
                                for (uint32_t f = 0; f < 6u; ++f) {
                                    emit_box_face(out.op_face[f], fx + 0.25f, fy + 0.8125f, fz + 0.25f, fx + 0.75f, fy + 1.0f, fz + 0.75f,
                                                  f, eye_l, 0u, lp, at, 0, 0, 1, 1);
                                }
                            }
                        }
                        break;
                    }
                    case SHAPE_DRAGON_EGG:
                        emit_full_box(out, kind, st, fx + 0.125f, fy, fz + 0.125f, fx + 0.875f, fy + 0.1875f, fz + 0.875f, pal, lp, at, false);
                        emit_full_box(out, kind, st, fx + 0.0625f, fy + 0.1875f, fz + 0.0625f, fx + 0.9375f, fy + 0.5625f, fz + 0.9375f, pal, lp, at, false);
                        emit_full_box(out, kind, st, fx + 0.1875f, fy + 0.5625f, fz + 0.1875f, fx + 0.8125f, fy + 0.8125f, fz + 0.8125f, pal, lp, at, false);
                        emit_full_box(out, kind, st, fx + 0.3125f, fy + 0.8125f, fz + 0.3125f, fx + 0.6875f, fy + 1.0f, fz + 0.6875f, pal, lp, at, false);
                        break;
                    case SHAPE_COCOA: {
                        const int stage = std::min(2, (meta >> 2) & 3);
                        const float sz = (stage == 0) ? 0.25f : (stage == 1 ? 0.375f : 0.50f);
                        const float h = sz + 0.0625f;
                        const float half = sz * 0.5f;
                        const int dir = meta & 3;
                        const float y1 = fy + 0.75f, y0 = y1 - h;
                        if (dir == 0)      emit_full_box(out, kind, st, fx + 0.5f - half, y0, fz + 0.9375f - sz, fx + 0.5f + half, y1, fz + 0.9375f, pal, lp, at, false);
                        else if (dir == 1) emit_full_box(out, kind, st, fx + 0.0625f, y0, fz + 0.5f - half, fx + 0.0625f + sz, y1, fz + 0.5f + half, pal, lp, at, false);
                        else if (dir == 2) emit_full_box(out, kind, st, fx + 0.5f - half, y0, fz + 0.0625f, fx + 0.5f + half, y1, fz + 0.0625f + sz, pal, lp, at, false);
                        else               emit_full_box(out, kind, st, fx + 0.9375f - sz, y0, fz + 0.5f - half, fx + 0.9375f, y1, fz + 0.5f + half, pal, lp, at, false);
                        break;
                    }
                    case SHAPE_BEACON: {
                        const uint16_t core_l = pal.layer_for_face(st, FACE_POS_Y);
                        const uint16_t base_l = pal.layer_for_face(st, FACE_NEG_Y);
                        const uint16_t glass_l = pal.layer_for_face(st, FACE_POS_Z);
                        const uint32_t glow_lp = uniform_light_pack(15, 15);
                        for (uint32_t f = 0; f < 6u; ++f) {
                            emit_box_face(out.op_face[f], fx + 0.125f, fy, fz + 0.125f, fx + 0.875f, fy + 0.1875f, fz + 0.875f, f, base_l, 0u, lp, at, 0, 0, 1, 1);
                            emit_box_face(out.op_face[f], fx + 0.1875f, fy + 0.1875f, fz + 0.1875f, fx + 0.8125f, fy + 0.8125f, fz + 0.8125f, f, core_l, TEX_FLAG_EMISSIVE, glow_lp, uniform_ao_tint(3, 0xFFFFFFu), 0, 0, 1, 1);
                            emit_box_face(out.cutout, fx, fy, fz, fx + 1.0f, fy + 1.0f, fz + 1.0f, f, glass_l, TEX_FLAG_CUTOUT, glow_lp, uniform_ao_tint(3, 0xFFFFFFu), 0, 0, 1, 1);
                        }
                        break;
                    }
                    case SHAPE_SKULL: {
                        if (!opts.skull_blocks) break;  // EntityRenderer draws them with their skins
                        const uint16_t top_l = pal.layer_for_face(st, FACE_POS_Y);
                        const uint16_t front_l = pal.layer_for_face(st, FACE_POS_Z);
                        const uint16_t side_l = pal.layer_for_face(st, FACE_POS_X);
                        float x0 = fx + 0.25f, x1 = fx + 0.75f, y0 = fy, y1 = fy + 0.5f, z0 = fz + 0.25f, z1 = fz + 0.75f;
                        uint32_t ff = FACE_POS_Z;
                        if (meta == 2)      { z0 = fz + 0.5f; z1 = fz + 1.0f; y0 = fy + 0.25f; y1 = fy + 0.75f; ff = FACE_NEG_Z; }
                        else if (meta == 3) { z0 = fz;        z1 = fz + 0.5f; y0 = fy + 0.25f; y1 = fy + 0.75f; ff = FACE_POS_Z; }
                        else if (meta == 4) { x0 = fx + 0.5f; x1 = fx + 1.0f; y0 = fy + 0.25f; y1 = fy + 0.75f; ff = FACE_NEG_X; }
                        else if (meta == 5) { x0 = fx;        x1 = fx + 0.5f; y0 = fy + 0.25f; y1 = fy + 0.75f; ff = FACE_POS_X; }
                        for (uint32_t f = 0; f < 6u; ++f) {
                            const uint16_t lyr = (f == FACE_POS_Y || f == FACE_NEG_Y) ? top_l : (f == ff ? front_l : side_l);
                            emit_box_face(out.op_face[f], x0, y0, z0, x1, y1, z1, f, lyr, 0u, lp, at, 0, 0, 1, 1);
                        }
                        break;
                    }
                    case SHAPE_PRESSURE_PLATE: {
                        const int bid = st >> 4;
                        if (bid == 55 || bid == 132) {
                            emit_box_face(out.cutout, fx, fy, fz, fx + 1.0f, fy + 0.02f, fz + 1.0f, FACE_POS_Y, base_layer, fl, lp, at, 0, 0, 1, 1);
                        } else {
                            emit_full_box(out, kind, st, fx + 0.0625f, fy, fz + 0.0625f, fx + 0.9375f, fy + 0.0625f, fz + 0.9375f, pal, lp, at, true, &world, wx, wy, wz);
                        }
                        break;
                    }
                    case SHAPE_BUTTON: {
                        const int bf = meta & 7;
                        if (bf == 1)      emit_full_box(out, kind, st, fx, fy + 0.375f, fz + 0.3125f, fx + 0.125f, fy + 0.625f, fz + 0.6875f, pal, lp, at, true, &world, wx, wy, wz);
                        else if (bf == 2) emit_full_box(out, kind, st, fx + 0.875f, fy + 0.375f, fz + 0.3125f, fx + 1.0f, fy + 0.625f, fz + 0.6875f, pal, lp, at, true, &world, wx, wy, wz);
                        else if (bf == 3) emit_full_box(out, kind, st, fx + 0.3125f, fy + 0.375f, fz, fx + 0.6875f, fy + 0.625f, fz + 0.125f, pal, lp, at, true, &world, wx, wy, wz);
                        else if (bf == 4) emit_full_box(out, kind, st, fx + 0.3125f, fy + 0.375f, fz + 0.875f, fx + 0.6875f, fy + 0.625f, fz + 1.0f, pal, lp, at, true, &world, wx, wy, wz);
                        else if (bf == 0) emit_full_box(out, kind, st, fx + 0.3125f, fy + 0.875f, fz + 0.375f, fx + 0.6875f, fy + 1.0f, fz + 0.625f, pal, lp, at, true, &world, wx, wy, wz);
                        else              emit_full_box(out, kind, st, fx + 0.3125f, fy, fz + 0.375f, fx + 0.6875f, fy + 0.125f, fz + 0.625f, pal, lp, at, true, &world, wx, wy, wz);
                        break;
                    }
                    case SHAPE_ENCHANT_TABLE:
                        emit_full_box(out, kind, st, fx, fy, fz, fx + 1.0f, fy + 0.75f, fz + 1.0f, pal, lp, at, true, &world, wx, wy, wz);
                        break;
                    case SHAPE_CAKE: {
                        const float left = static_cast<float>(1 + (meta & 7) * 2) / 16.0f;
                        emit_full_box(out, kind, st, fx + std::min(left, 0.875f), fy, fz + 0.0625f, fx + 0.9375f, fy + 0.5f, fz + 0.9375f, pal, lp, at, true, &world, wx, wy, wz);
                        break;
                    }
                    case SHAPE_LOW_SLAB: {
                        const int bid = st >> 4;
                        const float h = (bid == 151 || bid == 178) ? 0.375f : 0.125f;
                        emit_full_box(out, kind, st, fx, fy, fz, fx + 1.0f, fy + h, fz + 1.0f, pal, lp, at, true, &world, wx, wy, wz);
                        break;
                    }
                    case SHAPE_ANVIL: {
                        if (opts.simple_block_entities) {
                            emit_full_box(out, kind, st, fx + 0.125f, fy, fz + 0.125f, fx + 0.875f, fy + 1.0f, fz + 0.875f, pal, lp, at, true, &world, wx, wy, wz);
                            break;
                        }
                        if ((meta & 1) == 0) {
                            emit_full_box(out, kind, st, fx + 0.125f, fy, fz + 0.125f, fx + 0.875f, fy + 0.25f, fz + 0.875f, pal, lp, at, true, &world, wx, wy, wz);
                            emit_full_box(out, kind, st, fx + 0.25f, fy + 0.25f, fz + 0.1875f, fx + 0.75f, fy + 0.625f, fz + 0.8125f, pal, lp, at, true, &world, wx, wy, wz);
                            emit_full_box(out, kind, st, fx + 0.1875f, fy + 0.625f, fz, fx + 0.8125f, fy + 1.0f, fz + 1.0f, pal, lp, at, true, &world, wx, wy, wz);
                        } else {
                            emit_full_box(out, kind, st, fx + 0.125f, fy, fz + 0.125f, fx + 0.875f, fy + 0.25f, fz + 0.875f, pal, lp, at, true, &world, wx, wy, wz);
                            emit_full_box(out, kind, st, fx + 0.1875f, fy + 0.25f, fz + 0.25f, fx + 0.8125f, fy + 0.625f, fz + 0.75f, pal, lp, at, true, &world, wx, wy, wz);
                            emit_full_box(out, kind, st, fx, fy + 0.625f, fz + 0.1875f, fx + 1.0f, fy + 1.0f, fz + 0.8125f, pal, lp, at, true, &world, wx, wy, wz);
                        }
                        break;
                    }
                    case SHAPE_HOPPER:
                        emit_full_box(out, kind, st, fx, fy + 0.625f, fz, fx + 1.0f, fy + 1.0f, fz + 1.0f, pal, lp, at, true, &world, wx, wy, wz);
                        emit_full_box(out, kind, st, fx + 0.25f, fy + 0.25f, fz + 0.25f, fx + 0.75f, fy + 0.625f, fz + 0.75f, pal, lp, at, true, &world, wx, wy, wz);
                        emit_full_box(out, kind, st, fx + 0.375f, fy, fz + 0.375f, fx + 0.625f, fy + 0.25f, fz + 0.625f, pal, lp, at, true, &world, wx, wy, wz);
                        break;
                    case SHAPE_CARPET:
                        emit_full_box(out, kind, st, fx, fy, fz, fx + 1.0f, fy + 0.0625f, fz + 1.0f, pal, lp, at, true, &world, wx, wy, wz);
                        break;
                    case SHAPE_SNOW_LAYER: {
                        const float h = static_cast<float>((meta & 7) + 1) / 8.0f;
                        emit_full_box(out, kind, st, fx, fy, fz, fx + 1.0f, fy + h, fz + 1.0f, pal, lp, at, true, &world, wx, wy, wz);
                        break;
                    }
                    case SHAPE_LILY:
                        emit_box_face(pick_face_dst(kind, FACE_POS_Y, st), fx, fy, fz, fx + 1.0f, fy + 0.02f, fz + 1.0f,
                                      FACE_POS_Y, base_layer, fl, lp, at, 0, 0, 1, 1);
                        break;
                    default:
                        break;
                }
            }
        }
    }
    out.vis_mask = compute_section_visibility_padded(sec.blocks, pal);

    // Neighboring quads of different sizes share edges but not corners, which leaves hairline gaps. Growing every opaque
    // quad by 0.7 mm closes them without any work in the shaders.
    for (auto& faces : out.op_face) {
        for (TexturedQuad& q : faces) {
            for (float* e : {q.du, q.dv}) {
                const float len = std::sqrt(e[0] * e[0] + e[1] * e[1] + e[2] * e[2]);
                if (len < 1e-4f) continue;
                const float k = 0.0007f / len;
                for (int i = 0; i < 3; ++i) {
                    q.p0[i] -= e[i] * k;
                    e[i] += e[i] * 2.0f * k;
                }
            }
        }
    }
}

void build_textured_section_mesh(
    const ChunkWorld& world,
    int32_t cx, int32_t sy, int32_t cz,
    const BlockPalette& pal,
    TexturedMeshData& out,
    const TexturedMeshOptions& opts) {
    out.clear();
    const ChunkColumn16* col = world.find_chunk(cx, cz);
    if (!col || !col->sections[sy]) return;
    ChunkWorld::PaddedTexturedSection snap;
    world.build_padded_textured_snapshot(cx, sy, cz, snap);
    build_textured_section_mesh_padded(snap, cx, sy, cz, pal, out, opts);
}

TexturedMesherPool::~TexturedMesherPool() { stop(); }

void TexturedMesherPool::start(const BlockPalette* palette, size_t num_threads) {
    stop();
    palette_ = palette;
    stop_flag_.store(false, std::memory_order_release);
    workers_.reserve(num_threads);
    for (size_t i = 0; i < num_threads; ++i) {
        workers_.emplace_back(&TexturedMesherPool::worker_loop, this, i);
    }
}

void TexturedMesherPool::stop() {
    stop_flag_.store(true, std::memory_order_release);
    job_cv_.notify_all();
    for (auto& th : workers_) {
        if (th.joinable()) th.join();
    }
    workers_.clear();
    clear_queues();
}

void TexturedMesherPool::clear_queues() {
    {
        std::lock_guard<std::mutex> lk(job_mu_);
        job_queue_.clear();
        urgent_queue_.clear();
    }
    {
        std::lock_guard<std::mutex> lk(done_mu_);
        done_queue_.clear();
    }
}

void TexturedMesherPool::enqueue(ChunkWorld::DirtyTexturedSnapshot&& snap, const TexturedMeshOptions& opts) {
    {
        std::lock_guard<std::mutex> lk(job_mu_);
        if (snap.urgent) {
            // The waiting job for this section would only build what has just become outdated
            std::erase_if(job_queue_, [&](const Job& j) { return j.snap.key == snap.key; });
            std::erase_if(urgent_queue_, [&](const Job& j) { return j.snap.key == snap.key; });
            urgent_queue_.push_back({std::move(snap), opts});
        } else {
            job_queue_.push_back({std::move(snap), opts});
        }
    }
    job_cv_.notify_all();
}

void TexturedMesherPool::drain_completed(size_t max_count, std::vector<CompletedTexturedMesh>& out) {
    out.clear();
    std::lock_guard<std::mutex> lk(done_mu_);
    while (!done_queue_.empty() && out.size() < max_count) {
        out.push_back(std::move(done_queue_.front()));
        done_queue_.pop_front();
    }
}

bool TexturedMesherPool::try_pop_completed(CompletedTexturedMesh& out) {
    std::lock_guard<std::mutex> lk(done_mu_);
    if (done_queue_.empty()) return false;
    out = std::move(done_queue_.front());
    done_queue_.pop_front();
    return true;
}

size_t TexturedMesherPool::pending_jobs() const {
    std::lock_guard<std::mutex> lk(job_mu_);
    return job_queue_.size() + urgent_queue_.size();
}

namespace {

uint64_t hash_mesh(const TexturedMeshData& md) {
    uint64_t h = 0x9E3779B97F4A7C15ULL ^ md.vis_mask;
    auto add = [&](const std::vector<TexturedQuad>& v) {
        h = (h ^ v.size()) * 0xBF58476D1CE4E5B9ULL;
        const auto* p = reinterpret_cast<const uint8_t*>(v.data());
        for (size_t n = v.size() * sizeof(TexturedQuad); n >= 8u; n -= 8u, p += 8) {
            uint64_t w;
            std::memcpy(&w, p, 8u);
            h = (h ^ w) * 0x94D049BB133111EBULL;
            h ^= h >> 31u;
        }
    };
    static_assert(sizeof(TexturedQuad) % 8u == 0u);
    for (const auto& f : md.op_face) add(f);
    add(md.cutout_culled);
    add(md.cutout);
    add(md.flora);
    add(md.translucent);
    return h;
}

}  // namespace

void TexturedMesherPool::worker_loop(size_t index) {
    setpriority(PRIO_PROCESS, 0, 10);
#ifdef SCHED_BATCH
    {
        struct sched_param sp{};
        sched_setscheduler(0, SCHED_BATCH, &sp);
    }
#endif
    while (true) {
        Job job;
        {
            std::unique_lock<std::mutex> lk(job_mu_);
            job_cv_.wait(lk, [&]() {
                // The second worker only helps with a backlog. In normal play one leaves more of the 6 watts to the GPU.
                return stop_flag_.load(std::memory_order_acquire) || !urgent_queue_.empty() || job_queue_.size() > (index == 0 ? 0u : 3u);
            });
            if (stop_flag_.load(std::memory_order_acquire)) break;
            std::deque<Job>& q = urgent_queue_.empty() ? job_queue_ : urgent_queue_;
            job = std::move(q.front());
            q.pop_front();
        }
        CompletedTexturedMesh done;
        done.key = job.snap.key;
        done.generation = job.snap.generation;
        done.seq = job.snap.seq;
        build_textured_section_mesh_padded(job.snap.padded, job.snap.key.cx, job.snap.key.sy, job.snap.key.cz,
                                           *palette_, done.data, job.opts);
        done.hash = hash_mesh(done.data);
        {
            std::lock_guard<std::mutex> lk(done_mu_);
            done_queue_.push_back(std::move(done));
        }
    }
}

TexturedWorldRenderer::~TexturedWorldRenderer() { destroy(); }

bool TexturedWorldRenderer::create_shaders() {
    auto load_wu = [](uint32_t prog, WorldUniforms& u) {
        u.vp = gl::glGetUniformLocation(prog, "uViewProj");
        u.light_vp = gl::glGetUniformLocation(prog, "uLightVP");
        u.eye = gl::glGetUniformLocation(prog, "uEyePos");
        u.sun_dir = gl::glGetUniformLocation(prog, "uSunDir");
        u.sun_col = gl::glGetUniformLocation(prog, "uSunColor");
        u.sky_zen = gl::glGetUniformLocation(prog, "uSkyZenith");
        u.sky_hor = gl::glGetUniformLocation(prog, "uSkyHorizon");
        u.ground_col = gl::glGetUniformLocation(prog, "uGroundBounce");
        u.time = gl::glGetUniformLocation(prog, "uTime");
        u.fog_params = gl::glGetUniformLocation(prog, "uFogParams");
        u.torch_flicker = gl::glGetUniformLocation(prog, "uTorchFlicker");
        u.shadow_en = gl::glGetUniformLocation(prog, "uShadowEnabled");
        u.wetness = gl::glGetUniformLocation(prog, "uWetness");
        u.underwater = gl::glGetUniformLocation(prog, "uUnderwater");
        u.in_lava = gl::glGetUniformLocation(prog, "uInLava");
        u.fog_en = gl::glGetUniformLocation(prog, "uFogEnabled");
        u.depth_params = gl::glGetUniformLocation(prog, "uDepthParams");
        u.chunk_fade = gl::glGetUniformLocation(prog, "uChunkFade");
        u.dyn_count = gl::glGetUniformLocation(prog, "uDynLightCount");
        u.dyn_vtx_start = gl::glGetUniformLocation(prog, "uDynVtxStart");
        u.dyn_pos_r = gl::glGetUniformLocation(prog, "uDynLightPosR");
        u.dyn_col = gl::glGetUniformLocation(prog, "uDynLightCol");
        u.anim_count = gl::glGetUniformLocation(prog, "uAnimCount");
        u.anim_remap = gl::glGetUniformLocation(prog, "uAnimRemap");
        u.wind_vec = gl::glGetUniformLocation(prog, "uWindVec");
        u.player_pos = gl::glGetUniformLocation(prog, "uPlayerPos");
        u.season_tint = gl::glGetUniformLocation(prog, "uSeasonTint");
        u.pbr_strength = gl::glGetUniformLocation(prog, "uPbrStrength");
        u.mood_id = gl::glGetUniformLocation(prog, "uMoodId");
        u.direct_exp = gl::glGetUniformLocation(prog, "uDirectExp");
        u.clouds_en = gl::glGetUniformLocation(prog, "uCloudsEnabled");
        u.day_factor = gl::glGetUniformLocation(prog, "uDayFactor");
        u.amb_down = gl::glGetUniformLocation(prog, "uAmbDown");
        u.amb_rise = gl::glGetUniformLocation(prog, "uAmbRise");
        u.amb_base = gl::glGetUniformLocation(prog, "uAmbBase");
        u.block_light = gl::glGetUniformLocation(prog, "uBlockLight");
        u.glow = gl::glGetUniformLocation(prog, "uGlow");
        u.block_day = gl::glGetUniformLocation(prog, "uBlockDay");
        u.sun_light = gl::glGetUniformLocation(prog, "uSunLight");
        u.fog_color = gl::glGetUniformLocation(prog, "uFogColor");
        u.fog_sun = gl::glGetUniformLocation(prog, "uFogSun");
        u.shadow_mat = gl::glGetUniformLocation(prog, "uShadowMat");
        u.cloud_amt = gl::glGetUniformLocation(prog, "uCloudAmt");
        u.dyn_exp = gl::glGetUniformLocation(prog, "uDynExp");
    };

    const std::string op_pbr_vs = build_world_opaque_lean_vs(true, false, true);
    for (int v = 0; v < 4; ++v) {
        static constexpr const char* kNames[4] = {"tworld_op_pbr_v2", "tworld_op_pbr_dir_v2", "tworld_op_pbr_dyn_v2", "tworld_op_pbr_dyn_dir_v2"};
        const std::string fs = build_world_opaque_pbr_fs((v & 1) != 0, (v & 2) != 0);
        op_pbr_prog_[v] = gl::build_or_load_cached_program(kNames[v], op_pbr_vs.c_str(), fs.c_str());
        if (!op_pbr_prog_[v]) return false;
        load_wu(op_pbr_prog_[v], op_pbr_u_[v]);
    }

    const std::string op_fx = build_world_opaque_fs(true);
    op_fx_prog_ = gl::build_or_load_cached_program("tworld_op_fx_v16", kWorldOpaqueVS, op_fx.c_str());
    if (!op_fx_prog_) return false;
    load_wu(op_fx_prog_, op_fx_u_);

    const std::string op_lean_vs_hdr = build_world_opaque_lean_vs(true, false);
    const std::string op_lean_vs_dir = build_world_opaque_lean_vs(true, false);
    const std::string op_bal_dyn_vs = build_world_opaque_lean_vs(true, true);
    const std::string op_pvp_vs_hdr = build_world_opaque_lean_vs(false, false);
    const std::string op_pvp_vs_dir = build_world_opaque_lean_vs(false, false);

    const std::string op_bal = build_world_opaque_bal_fs(false, false);
    op_bal_prog_ = gl::build_or_load_cached_program("tworld_op_bal_v6", op_lean_vs_hdr.c_str(), op_bal.c_str());
    if (!op_bal_prog_) return false;
    load_wu(op_bal_prog_, op_bal_u_);

    const std::string op_bal_dir = build_world_opaque_bal_fs(false, true);
    op_bal_direct_prog_ = gl::build_or_load_cached_program("tworld_op_bal_dir_v3", op_lean_vs_dir.c_str(), op_bal_dir.c_str());
    if (!op_bal_direct_prog_) return false;
    load_wu(op_bal_direct_prog_, op_bal_dir_u_);

    const std::string op_bal_dyn = build_world_opaque_bal_fs(true, false);
    op_bal_dyn_prog_ = gl::build_or_load_cached_program("tworld_op_bal_dyn_v9", op_bal_dyn_vs.c_str(), op_bal_dyn.c_str());
    if (!op_bal_dyn_prog_) return false;
    load_wu(op_bal_dyn_prog_, op_bal_dyn_u_);

    const std::string op_bal_dyn_dir = build_world_opaque_bal_fs(true, true);
    op_bal_dyn_direct_prog_ = gl::build_or_load_cached_program("tworld_op_bal_dyn_dir_v3", op_bal_dyn_vs.c_str(), op_bal_dyn_dir.c_str());
    if (!op_bal_dyn_direct_prog_) return false;
    load_wu(op_bal_dyn_direct_prog_, op_bal_dyn_dir_u_);

    const std::string op_pvp = build_world_opaque_pvp_fs(false, false);
    op_pvp_prog_ = gl::build_or_load_cached_program("tworld_op_pvp_v6", op_pvp_vs_hdr.c_str(), op_pvp.c_str());
    if (!op_pvp_prog_) return false;
    load_wu(op_pvp_prog_, op_pvp_u_);

    const std::string op_pvp_dir = build_world_opaque_pvp_fs(true, false);
    op_pvp_direct_prog_ = gl::build_or_load_cached_program("tworld_op_pvp_dir_v3", op_pvp_vs_dir.c_str(), op_pvp_dir.c_str());
    if (!op_pvp_direct_prog_) return false;
    load_wu(op_pvp_direct_prog_, op_pvp_dir_u_);

    const std::string op_pvp_dyn_vs_hdr = build_world_opaque_lean_vs(false, true);
    const std::string op_pvp_dyn_vs_dir = build_world_opaque_lean_vs(false, true);
    const std::string op_pvp_dyn = build_world_opaque_pvp_fs(false, true);
    op_pvp_dyn_prog_ = gl::build_or_load_cached_program("tworld_op_pvp_dyn_v2", op_pvp_dyn_vs_hdr.c_str(), op_pvp_dyn.c_str());
    if (!op_pvp_dyn_prog_) return false;
    load_wu(op_pvp_dyn_prog_, op_pvp_dyn_u_);

    const std::string op_pvp_dyn_dir = build_world_opaque_pvp_fs(true, true);
    op_pvp_dyn_direct_prog_ = gl::build_or_load_cached_program("tworld_op_pvp_dyn_dir_v2", op_pvp_dyn_vs_dir.c_str(), op_pvp_dyn_dir.c_str());
    if (!op_pvp_dyn_direct_prog_) return false;
    load_wu(op_pvp_dyn_direct_prog_, op_pvp_dyn_dir_u_);

    const std::string cu_vs_hdr = build_world_cutout_vs(false, true);
    const std::string cu_fs_hdr = build_world_cutout_fs(false, true);
    const std::string cu_vs_dir = build_world_cutout_vs(true, true);
    const std::string cu_fs_dir = build_world_cutout_fs(true, true);
    cu_prog_ = gl::build_or_load_cached_program("tworld_cu_v15", cu_vs_hdr.c_str(), cu_fs_hdr.c_str());
    if (!cu_prog_) return false;
    load_wu(cu_prog_, cu_u_);
    cu_direct_prog_ = gl::build_or_load_cached_program("tworld_cu_dir_v2", cu_vs_dir.c_str(), cu_fs_dir.c_str());
    if (!cu_direct_prog_) return false;
    load_wu(cu_direct_prog_, cu_dir_u_);

    const std::string cu_pvp_vs_hdr = build_world_cutout_vs(false, false);
    const std::string cu_pvp_fs_hdr = build_world_cutout_fs(false, false);
    const std::string cu_pvp_vs_dir = build_world_cutout_vs(true, false);
    const std::string cu_pvp_fs_dir = build_world_cutout_fs(true, false);
    cu_pvp_prog_ = gl::build_or_load_cached_program("tworld_cu_pvp_v1", cu_pvp_vs_hdr.c_str(), cu_pvp_fs_hdr.c_str());
    if (!cu_pvp_prog_) return false;
    load_wu(cu_pvp_prog_, cu_pvp_u_);
    cu_pvp_direct_prog_ = gl::build_or_load_cached_program("tworld_cu_pvp_dir_v1", cu_pvp_vs_dir.c_str(), cu_pvp_fs_dir.c_str());
    if (!cu_pvp_direct_prog_) return false;
    load_wu(cu_pvp_direct_prog_, cu_pvp_dir_u_);

    const std::string tr_fs_hdr = build_world_translucent_fs(false);
    const std::string tr_fs_dir = build_world_translucent_fs(true);
    tr_prog_ = gl::build_or_load_cached_program("tworld_tr_v15", kWorldTranslucentVS, tr_fs_hdr.c_str());
    if (!tr_prog_) return false;
    load_wu(tr_prog_, tr_u_);
    tr_u_wave_cs_ = gl::glGetUniformLocation(tr_prog_, "uWaveCS");
    tr_direct_prog_ = gl::build_or_load_cached_program("tworld_tr_dir_v2", kWorldTranslucentVS, tr_fs_dir.c_str());
    if (!tr_direct_prog_) return false;
    load_wu(tr_direct_prog_, tr_dir_u_);
    tr_dir_u_wave_cs_ = gl::glGetUniformLocation(tr_direct_prog_, "uWaveCS");

    occ_prog_ = gl::build_or_load_cached_program("tworld_occ_v1", kOccVS, kOccFS);
    if (!occ_prog_) return false;
    occ_u_vp_ = gl::glGetUniformLocation(occ_prog_, "uViewProj");
    occ_u_min_ = gl::glGetUniformLocation(occ_prog_, "uMin");
    occ_u_max_ = gl::glGetUniformLocation(occ_prog_, "uMax");

    sky_bake_prog_ = gl::build_or_load_cached_program("tworld_sky_bake_v1", kSkyBakeVS, kSkyBakeFS);
    if (!sky_bake_prog_) return false;
    sb_u_sun_dir_ = gl::glGetUniformLocation(sky_bake_prog_, "uSunDir");
    sb_u_zen_ = gl::glGetUniformLocation(sky_bake_prog_, "uSkyZenith");
    sb_u_hor_ = gl::glGetUniformLocation(sky_bake_prog_, "uSkyHorizon");
    sb_u_time_ = gl::glGetUniformLocation(sky_bake_prog_, "uTime");
    sb_u_day_ = gl::glGetUniformLocation(sky_bake_prog_, "uDayFactor");
    sb_u_clouds_ = gl::glGetUniformLocation(sky_bake_prog_, "uCloudsEnabled");
    sb_u_wetness_ = gl::glGetUniformLocation(sky_bake_prog_, "uWetness");
    sb_u_dim_ = gl::glGetUniformLocation(sky_bake_prog_, "uDimension");
    sb_u_uw_ = gl::glGetUniformLocation(sky_bake_prog_, "uUnderwater");
    sb_u_lava_ = gl::glGetUniformLocation(sky_bake_prog_, "uInLava");

    const std::string sky_s_hdr = build_sky_sample_fs(false);
    sky_sample_prog_ = gl::build_or_load_cached_program("tworld_sky_sample_v1", kSkyVS, sky_s_hdr.c_str());
    const std::string sky_s_dir = build_sky_sample_fs(true);
    sky_sample_direct_prog_ = gl::build_or_load_cached_program("tworld_sky_sample_dir_v2", kSkyVS, sky_s_dir.c_str());
    if (!sky_sample_prog_ || !sky_sample_direct_prog_) return false;
    auto load_ss = [](uint32_t prog, SkySampleLocs& u) {
        u.inv_vp = gl::glGetUniformLocation(prog, "uInvVP");
        u.eye = gl::glGetUniformLocation(prog, "uEyePos");
        u.sun_dir = gl::glGetUniformLocation(prog, "uSunDir");
        u.moon_right = gl::glGetUniformLocation(prog, "uMoonRight");
        u.time = gl::glGetUniformLocation(prog, "uTime");
        u.tod = gl::glGetUniformLocation(prog, "uTimeOfDay");
        u.day = gl::glGetUniformLocation(prog, "uDayFactor");
        u.sun_clear = gl::glGetUniformLocation(prog, "uSunClear");
        u.direct_exp = gl::glGetUniformLocation(prog, "uDirectExp");
    };
    load_ss(sky_sample_prog_, ss_u_);
    load_ss(sky_sample_direct_prog_, ss_dir_u_);

    bloom_ext_prog_ = gl::build_or_load_cached_program("tworld_bloom_ext_v2", kResolveVS, kBloomExtractFS);
    bloom_blur_prog_ = gl::build_or_load_cached_program("tworld_bloom_blur_v1", kResolveVS, kBloomBlurFS);
    if (!bloom_ext_prog_ || !bloom_blur_prog_) return false;
    bl_ext_inv_hdr_ = gl::glGetUniformLocation(bloom_ext_prog_, "uInvHdr");
    bl_blur_inv_bloom_ = gl::glGetUniformLocation(bloom_blur_prog_, "uInvBloom");

    shadow_op_prog_ = gl::build_or_load_cached_program("tworld_shadow_op_v2", kShadowOpaqueVS, kShadowEmptyFS);
    if (!shadow_op_prog_) return false;
    sh_op_vp_ = gl::glGetUniformLocation(shadow_op_prog_, "uLightVP");

    shadow_cu_prog_ = gl::build_or_load_cached_program("tworld_shadow_cu_v2", kShadowCutoutVS, kShadowCutoutFS);
    if (!shadow_cu_prog_) return false;
    sh_cu_vp_ = gl::glGetUniformLocation(shadow_cu_prog_, "uLightVP");
    sh_cu_time_ = gl::glGetUniformLocation(shadow_cu_prog_, "uTime");

    sky_prog_ = gl::build_or_load_cached_program("tworld_sky_v12", kSkyVS, kSkyFS);
    if (!sky_prog_) return false;
    s_u_inv_vp_ = gl::glGetUniformLocation(sky_prog_, "uInvVP");
    s_u_eye_ = gl::glGetUniformLocation(sky_prog_, "uEyePos");
    s_u_sun_dir_ = gl::glGetUniformLocation(sky_prog_, "uSunDir");
    s_u_moon_right_ = gl::glGetUniformLocation(sky_prog_, "uMoonRight");
    s_u_time_ = gl::glGetUniformLocation(sky_prog_, "uTime");
    s_u_tod_ = gl::glGetUniformLocation(sky_prog_, "uTimeOfDay");
    s_u_zen_ = gl::glGetUniformLocation(sky_prog_, "uSkyZenith");
    s_u_hor_ = gl::glGetUniformLocation(sky_prog_, "uSkyHorizon");
    s_u_day_ = gl::glGetUniformLocation(sky_prog_, "uDayFactor");
    s_u_clouds_ = gl::glGetUniformLocation(sky_prog_, "uCloudsEnabled");
    s_u_wetness_ = gl::glGetUniformLocation(sky_prog_, "uWetness");
    s_u_dim_ = gl::glGetUniformLocation(sky_prog_, "uDimension");
    s_u_underwater_ = gl::glGetUniformLocation(sky_prog_, "uUnderwater");
    s_u_in_lava_ = gl::glGetUniformLocation(sky_prog_, "uInLava");
    s_u_direct_exp_ = gl::glGetUniformLocation(sky_prog_, "uDirectExp");

    sky_day_prog_ = gl::build_or_load_cached_program("tworld_sky_day_v5", kSkyVS, kSkyDayFS);
    if (!sky_day_prog_) return false;
    s_d_inv_vp_ = gl::glGetUniformLocation(sky_day_prog_, "uInvVP");
    s_d_eye_ = gl::glGetUniformLocation(sky_day_prog_, "uEyePos");
    s_d_sun_dir_ = gl::glGetUniformLocation(sky_day_prog_, "uSunDir");
    s_d_zen_ = gl::glGetUniformLocation(sky_day_prog_, "uSkyZenith");
    s_d_hor_ = gl::glGetUniformLocation(sky_day_prog_, "uSkyHorizon");
    s_d_time_ = gl::glGetUniformLocation(sky_day_prog_, "uTime");
    s_d_day_ = gl::glGetUniformLocation(sky_day_prog_, "uDayFactor");
    s_d_clouds_ = gl::glGetUniformLocation(sky_day_prog_, "uCloudsEnabled");
    s_d_wetness_ = gl::glGetUniformLocation(sky_day_prog_, "uWetness");
    s_d_direct_exp_ = gl::glGetUniformLocation(sky_day_prog_, "uDirectExp");

    const std::string res_fxaa_fast = build_resolve_fxaa_fast_fs();
    resolve_fxaa_prog_ = gl::build_or_load_cached_program("tworld_resolve_fxaa_v9", kResolveVS, res_fxaa_fast.c_str());
    if (!resolve_fxaa_prog_) return false;
    r_fxaa_inv_res_ = gl::glGetUniformLocation(resolve_fxaa_prog_, "uInvRes");
    r_fxaa_exposure_ = gl::glGetUniformLocation(resolve_fxaa_prog_, "uExposure");
    r_fxaa_rcas_ = gl::glGetUniformLocation(resolve_fxaa_prog_, "uRcas");

    const std::string res_fxaa_mood = build_resolve_fxaa_fs();
    resolve_fxaa_mood_prog_ = gl::build_or_load_cached_program("tworld_resolve_fxaa_mood_v14", kResolveVS, res_fxaa_mood.c_str());
    if (!resolve_fxaa_mood_prog_) return false;
    r_fxaa_m_inv_res_ = gl::glGetUniformLocation(resolve_fxaa_mood_prog_, "uInvRes");
    r_fxaa_m_exposure_ = gl::glGetUniformLocation(resolve_fxaa_mood_prog_, "uExposure");
    r_fxaa_m_mood_ = gl::glGetUniformLocation(resolve_fxaa_mood_prog_, "uMood");
    r_fxaa_m_vig_ = gl::glGetUniformLocation(resolve_fxaa_mood_prog_, "uVignette");
    r_fxaa_m_uw_ = gl::glGetUniformLocation(resolve_fxaa_mood_prog_, "uUnderwater");
    r_fxaa_m_extra_ = gl::glGetUniformLocation(resolve_fxaa_mood_prog_, "uExtraVig");
    r_fxaa_m_rcas_ = gl::glGetUniformLocation(resolve_fxaa_mood_prog_, "uRcas");
    r_fxaa_m_bloom_ = gl::glGetUniformLocation(resolve_fxaa_mood_prog_, "uBloomStrength");
    r_fxaa_m_sun_ = gl::glGetUniformLocation(resolve_fxaa_mood_prog_, "uSunScreen");
    r_fxaa_m_wetness_ = gl::glGetUniformLocation(resolve_fxaa_mood_prog_, "uWetness");
    r_fxaa_m_time_ = gl::glGetUniformLocation(resolve_fxaa_mood_prog_, "uTime");

    const std::string res_fast = build_resolve_fast_fs();
    resolve_fast_prog_ = gl::build_or_load_cached_program("tworld_resolve_fast_v13", kResolveVS, res_fast.c_str());
    if (!resolve_fast_prog_) return false;
    r_fast_inv_res_ = gl::glGetUniformLocation(resolve_fast_prog_, "uInvRes");
    r_fast_exposure_ = gl::glGetUniformLocation(resolve_fast_prog_, "uExposure");
    r_fast_mood_ = gl::glGetUniformLocation(resolve_fast_prog_, "uMood");
    r_fast_vig_ = gl::glGetUniformLocation(resolve_fast_prog_, "uVignette");
    r_fast_uw_ = gl::glGetUniformLocation(resolve_fast_prog_, "uUnderwater");
    r_fast_extra_ = gl::glGetUniformLocation(resolve_fast_prog_, "uExtraVig");
    r_fast_rcas_ = gl::glGetUniformLocation(resolve_fast_prog_, "uRcas");
    r_fast_bloom_ = gl::glGetUniformLocation(resolve_fast_prog_, "uBloomStrength");
    r_fast_sun_ = gl::glGetUniformLocation(resolve_fast_prog_, "uSunScreen");
    r_fast_wetness_ = gl::glGetUniformLocation(resolve_fast_prog_, "uWetness");
    r_fast_time_ = gl::glGetUniformLocation(resolve_fast_prog_, "uTime");

    const std::string res_blit = build_resolve_blit_fs();
    resolve_blit_prog_ = gl::build_or_load_cached_program("tworld_resolve_blit_v2", kResolveVS, res_blit.c_str());
    if (!resolve_blit_prog_) return false;
    r_blit_exposure_ = gl::glGetUniformLocation(resolve_blit_prog_, "uExposure");

    for (const bool fxaa : {false, true}) {
        const std::string fs = build_resolve_lite_fs(fxaa);
        resolve_lite_prog_[fxaa] = gl::build_or_load_cached_program(fxaa ? "tworld_resolve_lite_fxaa_v2" : "tworld_resolve_lite_v2", kResolveLiteVS, fs.c_str());
        if (!resolve_lite_prog_[fxaa]) return false;
    }

    crack_prog_ = gl::build_or_load_cached_program("tworld_crack_v2", kCrackVS, kCrackFS);
    if (crack_prog_) {
        crack_u_vp_ = gl::glGetUniformLocation(crack_prog_, "uVP");
        crack_u_lo_ = gl::glGetUniformLocation(crack_prog_, "uLo");
        crack_u_hi_ = gl::glGetUniformLocation(crack_prog_, "uHi");
        crack_u_stage_ = gl::glGetUniformLocation(crack_prog_, "uStage");
    }
    outline_prog_ = gl::build_or_load_cached_program("tworld_outline_v2", kOutlineVS, kOutlineFS);
    if (outline_prog_) {
        outline_u_vp_ = gl::glGetUniformLocation(outline_prog_, "uVP");
        outline_u_lo_ = gl::glGetUniformLocation(outline_prog_, "uLo");
        outline_u_hi_ = gl::glGetUniformLocation(outline_prog_, "uHi");
        outline_u_color_ = gl::glGetUniformLocation(outline_prog_, "uColor");
    }
    return true;
}

bool TexturedWorldRenderer::create_hdr_fbo() {
    destroy_hdr_fbo();
    hdr_w_ = std::max(160u, static_cast<uint32_t>(std::lround(static_cast<float>(win_w_) * hdr_scale_)));
    hdr_h_ = std::max(120u, static_cast<uint32_t>(std::lround(static_cast<float>(win_h_) * hdr_scale_)));
    gl::glCreateFramebuffers(1, &hdr_fbo_);
    gl::glCreateTextures(GL_TEXTURE_2D, 1, &hdr_color_tex_);
    gl::glTextureStorage2D(hdr_color_tex_, 1, GL_R11F_G11B10F,
                           static_cast<GLsizei>(hdr_w_), static_cast<GLsizei>(hdr_h_));
    gl::glTextureParameteri(hdr_color_tex_, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    gl::glTextureParameteri(hdr_color_tex_, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    gl::glTextureParameteri(hdr_color_tex_, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl::glTextureParameteri(hdr_color_tex_, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    gl::glCreateTextures(GL_TEXTURE_2D, 1, &hdr_depth_tex_);
    gl::glTextureStorage2D(hdr_depth_tex_, 1, GL_DEPTH_COMPONENT24,
                           static_cast<GLsizei>(hdr_w_), static_cast<GLsizei>(hdr_h_));
    gl::glNamedFramebufferTexture(hdr_fbo_, GL_COLOR_ATTACHMENT0, hdr_color_tex_, 0);
    gl::glNamedFramebufferTexture(hdr_fbo_, GL_DEPTH_ATTACHMENT, hdr_depth_tex_, 0);
    if (gl::glCheckNamedFramebufferStatus(hdr_fbo_, GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        std::fprintf(stderr, "[tworld] HDR FBO incomplete\n");
        destroy_hdr_fbo();
        return false;
    }

    // Quarter-res ping-pong Kawase bloom FBOs (~0.35 ms vs 4.4 ms glGenerateTextureMipmap!)
    bloom_w_ = std::max(64u, hdr_w_ / 4u);
    bloom_h_ = std::max(48u, hdr_h_ / 4u);
    auto mk_bloom = [&](uint32_t& fbo, uint32_t& tex) {
        gl::glCreateFramebuffers(1, &fbo);
        gl::glCreateTextures(GL_TEXTURE_2D, 1, &tex);
        gl::glTextureStorage2D(tex, 1, GL_R11F_G11B10F, static_cast<GLsizei>(bloom_w_), static_cast<GLsizei>(bloom_h_));
        gl::glTextureParameteri(tex, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        gl::glTextureParameteri(tex, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        gl::glTextureParameteri(tex, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        gl::glTextureParameteri(tex, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        gl::glNamedFramebufferTexture(fbo, GL_COLOR_ATTACHMENT0, tex, 0);
        return gl::glCheckNamedFramebufferStatus(fbo, GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    };
    if (!mk_bloom(bloom_fbo_a_, bloom_tex_a_) || !mk_bloom(bloom_fbo_b_, bloom_tex_b_)) {
        std::fprintf(stderr, "[tworld] Bloom FBO incomplete\n");
        destroy_hdr_fbo();
        return false;
    }
    return true;
}

void TexturedWorldRenderer::destroy_hdr_fbo() {
    if (bloom_fbo_a_) { gl::glDeleteFramebuffers(1, &bloom_fbo_a_); bloom_fbo_a_ = 0; }
    if (bloom_tex_a_) { gl::glDeleteTextures(1, &bloom_tex_a_); bloom_tex_a_ = 0; }
    if (bloom_fbo_b_) { gl::glDeleteFramebuffers(1, &bloom_fbo_b_); bloom_fbo_b_ = 0; }
    if (bloom_tex_b_) { gl::glDeleteTextures(1, &bloom_tex_b_); bloom_tex_b_ = 0; }
    if (hdr_fbo_) { gl::glDeleteFramebuffers(1, &hdr_fbo_); hdr_fbo_ = 0; }
    if (hdr_color_tex_) { gl::glDeleteTextures(1, &hdr_color_tex_); hdr_color_tex_ = 0; }
    if (hdr_depth_tex_) { gl::glDeleteTextures(1, &hdr_depth_tex_); hdr_depth_tex_ = 0; }
}

bool TexturedWorldRenderer::create_shadow_fbos(int res) {
    destroy_shadow_fbos();
    shadow_res_ = res;
    shadow_world_dirty_ = true;
    shadow_valid_ = false;
    if (res <= 0) return true;
    const GLfloat border[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    auto mk = [&](uint32_t& fbo, uint32_t& tex) {
        gl::glCreateFramebuffers(1, &fbo);
        gl::glCreateTextures(GL_TEXTURE_2D, 1, &tex);
        gl::glTextureStorage2D(tex, 1, GL_DEPTH_COMPONENT16, res, res);
        gl::glTextureParameteri(tex, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        gl::glTextureParameteri(tex, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        gl::glTextureParameteri(tex, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER);
        gl::glTextureParameteri(tex, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER);
        gl::glTextureParameterfv(tex, GL_TEXTURE_BORDER_COLOR, border);
        gl::glTextureParameteri(tex, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
        gl::glTextureParameteri(tex, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
        gl::glNamedFramebufferTexture(fbo, GL_DEPTH_ATTACHMENT, tex, 0);
        gl::glNamedFramebufferDrawBuffers(fbo, 0, nullptr);
        return gl::glCheckNamedFramebufferStatus(fbo, GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    };
    if (!mk(world_shadow_fbo_, world_shadow_tex_) || !mk(shadow_fbo_, shadow_tex_)) {
        destroy_shadow_fbos();
        return false;
    }
    return true;
}

void TexturedWorldRenderer::destroy_shadow_fbos() {
    if (world_shadow_fbo_) { gl::glDeleteFramebuffers(1, &world_shadow_fbo_); world_shadow_fbo_ = 0; }
    if (world_shadow_tex_) { gl::glDeleteTextures(1, &world_shadow_tex_); world_shadow_tex_ = 0; }
    if (shadow_fbo_) { gl::glDeleteFramebuffers(1, &shadow_fbo_); shadow_fbo_ = 0; }
    if (shadow_tex_) { gl::glDeleteTextures(1, &shadow_tex_); shadow_tex_ = 0; }
    active_shadow_tex_ = 0;
    shadow_valid_ = false;
}

void TexturedWorldRenderer::set_shadow_res(int shadow_res) {
    if (shadow_res == shadow_res_) return;
    create_shadow_fbos(shadow_res);
}

void TexturedWorldRenderer::create_procedural_textures() {
    constexpr int N = 256;
    auto hash2 = [](int x, int y, uint32_t seed) -> float {
        uint32_t h = static_cast<uint32_t>(x) * 374761393u +
                     static_cast<uint32_t>(y) * 668265263u + seed * 1442695041u;
        h = (h ^ (h >> 13u)) * 1274126177u;
        h ^= (h >> 16u);
        return static_cast<float>(h & 0xFFFFu) / 65535.0f;
    };
    auto tile_noise = [&](float u, float v, int period, uint32_t seed) -> float {
        const float px = u * static_cast<float>(period), py = v * static_cast<float>(period);
        const int ix = static_cast<int>(std::floor(px)), iy = static_cast<int>(std::floor(py));
        float fx = px - static_cast<float>(ix), fy = py - static_cast<float>(iy);
        fx = fx * fx * (3.0f - 2.0f * fx);
        fy = fy * fy * (3.0f - 2.0f * fy);
        const int mask = period - 1;
        const int x0 = ix & mask, x1 = (ix + 1) & mask, y0 = iy & mask, y1 = (iy + 1) & mask;
        const float a = hash2(x0, y0, seed), b = hash2(x1, y0, seed);
        const float c = hash2(x0, y1, seed), d = hash2(x1, y1, seed);
        return (a + (b - a) * fx) + ((c + (d - c) * fx) - (a + (b - a) * fx)) * fy;
    };

    std::vector<float> r_buf(static_cast<size_t>(N) * N), a_buf(static_cast<size_t>(N) * N);
    for (int y = 0; y < N; ++y) {
        const float v = static_cast<float>(y) / static_cast<float>(N);
        for (int x = 0; x < N; ++x) {
            const float u = static_cast<float>(x) / static_cast<float>(N);
            const size_t i = static_cast<size_t>(y) * N + x;
            r_buf[i] = tile_noise(u, v, 4, 11u) * 0.50f + tile_noise(u, v, 8, 23u) * 0.27f +
                       tile_noise(u, v, 16, 37u) * 0.14f + tile_noise(u, v, 32, 53u) * 0.09f;
            a_buf[i] = tile_noise(u + 0.37f, v + 0.19f, 4, 71u) * 0.48f + tile_noise(u + 0.13f, v + 0.61f, 8, 89u) * 0.28f +
                       tile_noise(u, v, 16, 107u) * 0.15f + tile_noise(u, v, 32, 131u) * 0.09f;
        }
    }
    auto to_u8 = [](float v) -> uint8_t {
        return static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(v * 255.0f)), 0, 255));
    };
    std::vector<uint8_t> cloud_px(static_cast<size_t>(N) * N * 4u);
    for (int y = 0; y < N; ++y) {
        const int ym = (y - 2) & (N - 1), yp = (y + 2) & (N - 1);
        for (int x = 0; x < N; ++x) {
            const int xm = (x - 2) & (N - 1), xp = (x + 2) & (N - 1);
            const size_t i = static_cast<size_t>(y) * N + x;
            cloud_px[i * 4u + 0] = to_u8(r_buf[i]);
            cloud_px[i * 4u + 1] = to_u8((r_buf[static_cast<size_t>(y) * N + xp] - r_buf[static_cast<size_t>(y) * N + xm]) * 1.8f + 0.5f);
            cloud_px[i * 4u + 2] = to_u8((r_buf[static_cast<size_t>(yp) * N + x] - r_buf[static_cast<size_t>(ym) * N + x]) * 1.8f + 0.5f);
            cloud_px[i * 4u + 3] = to_u8(a_buf[i]);
        }
    }
    gl::glCreateTextures(GL_TEXTURE_2D, 1, &cloud_tex_);
    gl::glTextureStorage2D(cloud_tex_, 6, GL_RGBA8, N, N);
    gl::glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    gl::glTextureSubImage2D(cloud_tex_, 0, 0, 0, N, N, GL_RGBA, GL_UNSIGNED_BYTE, cloud_px.data());
    gl::glGenerateTextureMipmap(cloud_tex_);
    gl::glTextureParameteri(cloud_tex_, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    gl::glTextureParameteri(cloud_tex_, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    gl::glTextureParameteri(cloud_tex_, GL_TEXTURE_WRAP_S, GL_REPEAT);
    gl::glTextureParameteri(cloud_tex_, GL_TEXTURE_WRAP_T, GL_REPEAT);

    struct Wave { float kx, kz, amp, phase; };
    static constexpr Wave kWavesA[6] = {
        { 2.0f,  1.0f, 0.28f, 0.40f}, {-1.0f,  3.0f, 0.22f, 1.70f}, { 3.0f, -2.0f, 0.18f, 2.90f},
        { 5.0f,  2.0f, 0.13f, 0.85f}, {-3.0f,  5.0f, 0.10f, 4.10f}, { 7.0f, -4.0f, 0.07f, 5.20f},
    };
    static constexpr Wave kWavesB[6] = {
        { 1.0f,  2.0f, 0.26f, 1.10f}, {-3.0f,  1.0f, 0.22f, 2.40f}, { 2.0f,  3.0f, 0.18f, 0.30f},
        {-2.0f,  5.0f, 0.13f, 3.70f}, { 5.0f, -3.0f, 0.10f, 4.80f}, {-4.0f,  7.0f, 0.07f, 1.90f},
    };
    std::vector<uint8_t> wave_px(static_cast<size_t>(N) * N * 4u);
    constexpr float kTwoPi = 6.28318530718f;
    for (int y = 0; y < N; ++y) {
        const float v = static_cast<float>(y) / static_cast<float>(N);
        for (int x = 0; x < N; ++x) {
            const float u = static_cast<float>(x) / static_cast<float>(N);
            float gax = 0.0f, gaz = 0.0f, gbx = 0.0f, gbz = 0.0f;
            for (const Wave& w : kWavesA) {
                const float c = std::cos(kTwoPi * (w.kx * u + w.kz * v) + w.phase) * w.amp;
                gax += c * (w.kx * 0.22f); gaz += c * (w.kz * 0.22f);
            }
            for (const Wave& w : kWavesB) {
                const float c = std::cos(kTwoPi * (w.kx * u + w.kz * v) + w.phase) * w.amp;
                gbx += c * (w.kx * 0.22f); gbz += c * (w.kz * 0.22f);
            }
            const size_t idx = (static_cast<size_t>(y) * N + x) * 4u;
            wave_px[idx + 0] = to_u8(0.5f + gax * 0.42f);
            wave_px[idx + 1] = to_u8(0.5f + gaz * 0.42f);
            wave_px[idx + 2] = to_u8(0.5f + gbx * 0.42f);
            wave_px[idx + 3] = to_u8(0.5f + gbz * 0.42f);
        }
    }
    gl::glCreateTextures(GL_TEXTURE_2D, 1, &wave_tex_);
    gl::glTextureStorage2D(wave_tex_, 6, GL_RGBA8, N, N);
    gl::glTextureSubImage2D(wave_tex_, 0, 0, 0, N, N, GL_RGBA, GL_UNSIGNED_BYTE, wave_px.data());
    gl::glGenerateTextureMipmap(wave_tex_);
    gl::glTextureParameteri(wave_tex_, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    gl::glTextureParameteri(wave_tex_, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    gl::glTextureParameteri(wave_tex_, GL_TEXTURE_WRAP_S, GL_REPEAT);
    gl::glTextureParameteri(wave_tex_, GL_TEXTURE_WRAP_T, GL_REPEAT);
    gl::glTextureParameterf(wave_tex_, GL_TEXTURE_MAX_ANISOTROPY, 2.0f);
}

bool TexturedWorldRenderer::upload_pack_textures(const std::string& tex_compress) {
    const uint32_t res = pack_meta_.tile_res, layers = pack_meta_.layer_count;
    GLenum alb_fmt = GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT5_EXT;
    GLenum lin_fmt = GL_COMPRESSED_RGBA_S3TC_DXT5_EXT;
    bool is_compressed = true;
    if (tex_compress == "bc7") {
        alb_fmt = GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM;
        lin_fmt = GL_COMPRESSED_RGBA_BPTC_UNORM;
        tex_format_name_ = "bc7";
    } else if (tex_compress == "none") {
        alb_fmt = GL_SRGB8_ALPHA8; lin_fmt = GL_RGBA8;
        is_compressed = false; tex_format_name_ = "rgba8";
    } else {
        tex_format_name_ = "dxt5";
    }

    uint32_t mip_levels = 1, s = res;
    while (s > 4u) { s >>= 1u; ++mip_levels; }

    auto setup_arr = [&](uint32_t& tex, GLenum fmt, GLint min_filter, float max_aniso) {
        gl::glCreateTextures(GL_TEXTURE_2D_ARRAY, 1, &tex);
        gl::glTextureStorage3D(tex, static_cast<GLsizei>(mip_levels), fmt,
                               static_cast<GLsizei>(res), static_cast<GLsizei>(res), static_cast<GLsizei>(layers));
        gl::glTextureParameteri(tex, GL_TEXTURE_MAX_LEVEL, static_cast<GLint>(mip_levels - 1u));
        gl::glTextureParameteri(tex, GL_TEXTURE_MIN_FILTER, min_filter);
        gl::glTextureParameteri(tex, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        gl::glTextureParameteri(tex, GL_TEXTURE_WRAP_S, GL_REPEAT);
        gl::glTextureParameteri(tex, GL_TEXTURE_WRAP_T, GL_REPEAT);
        gl::glTextureParameterf(tex, GL_TEXTURE_MAX_ANISOTROPY, max_aniso);
    };
    setup_arr(albedo_arr_, alb_fmt, GL_LINEAR_MIPMAP_NEAREST, 2.0f);
    setup_arr(normal_arr_, lin_fmt, GL_LINEAR_MIPMAP_NEAREST, 1.0f);
    setup_arr(spec_arr_, lin_fmt, GL_LINEAR_MIPMAP_NEAREST, 1.0f);

    uint64_t hkey = fnv1a_str("SS2_GPUTEX_V2", 14695981039346656037ULL);
    hkey = fnv1a_str(tex_format_name_.c_str(), hkey);
    if (const int v = static_cast<int>(std::lround(vibrance_ * 100.0f)); v > 0) hkey = fnv1a_str(("vibrance" + std::to_string(v)).c_str(), hkey);
    hkey = fingerprint_files(hkey, {pack_meta_.path});
    char cname[64];
    std::snprintf(cname, sizeof(cname), "/gpu_tex_%016llx.bin", static_cast<unsigned long long>(hkey));
    const std::string cpath = cache_dir_path() + cname;

    const uint32_t tex_ids[3] = {albedo_arr_, normal_arr_, spec_arr_};
    const GLenum tex_fmts[3] = {alb_fmt, lin_fmt, lin_fmt};
    if (is_compressed) {
        if (FILE* cf = std::fopen(cpath.c_str(), "rb")) {
            uint32_t hdr[4]{};
            if (std::fread(hdr, 1, sizeof(hdr), cf) == sizeof(hdr) &&
                hdr[0] == 0x53324754u && hdr[1] == res && hdr[2] == layers && hdr[3] == mip_levels) {
                bool ok = true;
                std::vector<uint8_t> lvl_buf;
                for (int t = 0; t < 3 && ok; ++t) {
                    for (uint32_t lvl = 0; lvl < mip_levels && ok; ++lvl) {
                        uint32_t lw = 0, lh = 0, sz = 0;
                        if (std::fread(&lw, 4, 1, cf) != 1 || std::fread(&lh, 4, 1, cf) != 1 ||
                            std::fread(&sz, 4, 1, cf) != 1 || sz == 0 || sz > 256u * 1024u * 1024u) {
                            ok = false; break;
                        }
                        lvl_buf.resize(sz);
                        if (std::fread(lvl_buf.data(), 1, sz, cf) != sz) { ok = false; break; }
                        gl::glCompressedTextureSubImage3D(
                            tex_ids[t], static_cast<GLint>(lvl), 0, 0, 0,
                            static_cast<GLsizei>(lw), static_cast<GLsizei>(lh), static_cast<GLsizei>(layers),
                            tex_fmts[t], static_cast<GLsizei>(sz), lvl_buf.data());
                    }
                }
                std::fclose(cf);
                if (ok) {
                    std::printf("[tworld] Warm-loaded compressed GPU tex cache (%s %ux%ux%u)\n",
                                tex_format_name_.c_str(), res, res, layers);
                    return true;
                }
            } else {
                std::fclose(cf);
            }
        }
    }

    FILE* f = std::fopen(pack_meta_.path.c_str(), "rb");
    if (!f) return false;
    std::fseek(f, static_cast<long>(pack_meta_.pixel_data_offset), SEEK_SET);
    const size_t base_bytes = static_cast<size_t>(res) * static_cast<size_t>(res) * 4u;
    std::vector<uint8_t> buf_a(base_bytes), buf_b(base_bytes);

    auto upload_layer_mips = [&](uint32_t tex, uint32_t layer, bool is_srgb, bool is_normal) {
        gl::glTextureSubImage3D(tex, 0, 0, 0, static_cast<GLint>(layer),
                                static_cast<GLsizei>(res), static_cast<GLsizei>(res), 1,
                                GL_RGBA, GL_UNSIGNED_BYTE, buf_a.data());
        uint32_t cur_w = res, cur_h = res;
        uint8_t* src = buf_a.data();
        uint8_t* dst = buf_b.data();
        for (uint32_t lvl = 1; lvl < mip_levels; ++lvl) {
            const uint32_t nw = std::max(1u, cur_w >> 1u), nh = std::max(1u, cur_h >> 1u);
            downsample_mip(src, cur_w, cur_h, dst, is_srgb, is_normal);
            gl::glTextureSubImage3D(tex, static_cast<GLint>(lvl), 0, 0, static_cast<GLint>(layer),
                                    static_cast<GLsizei>(nw), static_cast<GLsizei>(nh), 1,
                                    GL_RGBA, GL_UNSIGNED_BYTE, dst);
            std::swap(src, dst);
            cur_w = nw; cur_h = nh;
        }
    };

    gl::glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    for (uint32_t l = 0; l < layers; ++l) {
        if (std::fread(buf_a.data(), 1, base_bytes, f) != base_bytes) break;
        if (vibrance_ > 0.005f) {
            // Strong colors stay, pale ones move away from grey. Done once here, so no frame pays for it.
            for (size_t i = 0; i < base_bytes; i += 4u) {
                uint8_t* px = &buf_a[i];
                const float r = px[0], g = px[1], b = px[2], grey = 0.2126f * r + 0.7152f * g + 0.0722f * b;
                const float sat = (std::max({r, g, b}) - std::min({r, g, b})) / 255.0f, k = 1.0f + 0.6f * vibrance_ * (1.0f - sat);
                px[0] = static_cast<uint8_t>(std::clamp(grey + (r - grey) * k, 0.0f, 255.0f) + 0.5f);
                px[1] = static_cast<uint8_t>(std::clamp(grey + (g - grey) * k, 0.0f, 255.0f) + 0.5f);
                px[2] = static_cast<uint8_t>(std::clamp(grey + (b - grey) * k, 0.0f, 255.0f) + 0.5f);
            }
        }
        upload_layer_mips(albedo_arr_, l, true, false);
        if (std::fread(buf_a.data(), 1, base_bytes, f) != base_bytes) break;
        upload_layer_mips(normal_arr_, l, false, true);
        if (std::fread(buf_a.data(), 1, base_bytes, f) != base_bytes) break;
        upload_layer_mips(spec_arr_, l, false, false);
    }
    std::fclose(f);

    if (is_compressed) {
        const std::string tmp = cpath + ".tmp";
        if (FILE* cf = std::fopen(tmp.c_str(), "wb")) {
            const uint32_t hdr[4] = {0x53324754u, res, layers, mip_levels};
            std::fwrite(hdr, 1, sizeof(hdr), cf);
            bool ok = true;
            std::vector<uint8_t> lvl_buf;
            for (int t = 0; t < 3 && ok; ++t) {
                for (uint32_t lvl = 0; lvl < mip_levels && ok; ++lvl) {
                    GLint lw = 0, lh = 0, sz = 0;
                    gl::glGetTextureLevelParameteriv(tex_ids[t], static_cast<GLint>(lvl), GL_TEXTURE_WIDTH, &lw);
                    gl::glGetTextureLevelParameteriv(tex_ids[t], static_cast<GLint>(lvl), GL_TEXTURE_HEIGHT, &lh);
                    gl::glGetTextureLevelParameteriv(tex_ids[t], static_cast<GLint>(lvl), GL_TEXTURE_COMPRESSED_IMAGE_SIZE, &sz);
                    if (sz <= 0 || sz > 256 * 1024 * 1024) { ok = false; break; }
                    lvl_buf.resize(static_cast<size_t>(sz));
                    gl::glGetCompressedTextureImage(tex_ids[t], static_cast<GLint>(lvl), sz, lvl_buf.data());
                    const uint32_t ulw = static_cast<uint32_t>(lw), ulh = static_cast<uint32_t>(lh), usz = static_cast<uint32_t>(sz);
                    std::fwrite(&ulw, 4, 1, cf); std::fwrite(&ulh, 4, 1, cf); std::fwrite(&usz, 4, 1, cf);
                    if (std::fwrite(lvl_buf.data(), 1, usz, cf) != usz) ok = false;
                }
            }
            std::fclose(cf);
            if (ok) {
                std::rename(tmp.c_str(), cpath.c_str());
                std::printf("[tworld] Built & cached compressed GPU textures (%s %ux%ux%u)\n",
                            tex_format_name_.c_str(), res, res, layers);
            } else {
                std::remove(tmp.c_str());
            }
        }
    }
    return true;
}

bool TexturedWorldRenderer::init_common(uint32_t win_w, uint32_t win_h, const std::string& pack_path,
                                        const std::string& tex_compress, BlockPalette& pal,
                                        int shadow_res, bool streaming) {
    win_w_ = std::max(1u, win_w);
    win_h_ = std::max(1u, win_h);
    streaming_ = streaming;
    if (!load_ss2pack_meta(pack_path, pal, pack_meta_)) return false;
    if (!create_shaders()) return false;
    if (!create_hdr_fbo()) return false;
    if (!create_shadow_fbos(shadow_res)) return false;
    // Octahedral 256x256 R11F_G11B10F sky bake FBO (fits in UHD 605 L3 cache!)
    gl::glCreateFramebuffers(1, &sky_bake_fbo_);
    gl::glCreateTextures(GL_TEXTURE_2D, 1, &sky_bake_tex_);
    gl::glTextureStorage2D(sky_bake_tex_, 1, GL_R11F_G11B10F, kSkyBakeSize, kSkyBakeSize);
    gl::glTextureParameteri(sky_bake_tex_, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    gl::glTextureParameteri(sky_bake_tex_, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    gl::glTextureParameteri(sky_bake_tex_, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl::glTextureParameteri(sky_bake_tex_, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    gl::glNamedFramebufferTexture(sky_bake_fbo_, GL_COLOR_ATTACHMENT0, sky_bake_tex_, 0);
    sky_bake_valid_ = false;
    create_procedural_textures();
    if (!upload_pack_textures(tex_compress)) return false;

    gl::glCreateVertexArrays(1, &dummy_vao_);
    gl::glCreateVertexArrays(1, &quad_vao_);
    // The 64 byte quad arrives as four 16 byte attributes: vertex fetch cost grows with their number, not their size
    for (GLuint i = 0; i < 4u; ++i) {
        gl::glEnableVertexArrayAttrib(quad_vao_, i);
        gl::glVertexArrayAttribIFormat(quad_vao_, i, 4, GL_UNSIGNED_INT, i * 16u);
        gl::glVertexArrayAttribBinding(quad_vao_, i, 0);
    }
    gl::glVertexArrayBindingDivisor(quad_vao_, 0, 1);

    if (streaming_) {
        auto mk_dyn = [](uint32_t& vbo, uint32_t& cap, uint32_t pool_cap) {
            cap = pool_cap;
            gl::glCreateBuffers(1, &vbo);
            gl::glNamedBufferStorage(vbo, static_cast<GLsizeiptr>(cap) * sizeof(TexturedQuad), nullptr, GL_DYNAMIC_STORAGE_BIT);
        };
        mk_dyn(op_vbo_, op_cap_, op_pool_.capacity());
        mk_dyn(cuc_vbo_, cuc_cap_, cuc_pool_.capacity());
        mk_dyn(cu_vbo_, cu_cap_, cu_pool_.capacity());
        mk_dyn(fl_vbo_, fl_cap_, fl_pool_.capacity());
        mk_dyn(tr_vbo_, tr_cap_, tr_pool_.capacity());
    }

    // Persistent coherent-mapped MDI command buffer (3 frame slots * kMaxMdiCmds commands)
    const GLsizeiptr mdi_bytes = static_cast<GLsizeiptr>(kMdiSlots * kMaxMdiCmds) * static_cast<GLsizeiptr>(sizeof(DrawArraysIndirectCommand));
    gl::glCreateBuffers(1, &mdi_vbo_);
    const GLbitfield mdi_flags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
    gl::glNamedBufferStorage(mdi_vbo_, mdi_bytes, nullptr, mdi_flags);
    mdi_ptr_ = static_cast<DrawArraysIndirectCommand*>(gl::glMapNamedBufferRange(mdi_vbo_, 0, mdi_bytes, mdi_flags));

    gl::glGenQueries(1, &gpu_query_);
    for (auto& ring : occ_queries_) gl::glGenQueries(static_cast<GLsizei>(kOccQueries), ring);
    gl::glClipControl(GL_LOWER_LEFT, GL_ZERO_TO_ONE);
    gl::glDisable(GL_DITHER);
    return true;
}

bool TexturedWorldRenderer::init(uint32_t win_w, uint32_t win_h, const std::string& pack_path,
                                 const std::string& tex_compress, BlockPalette& pal, int shadow_res) {
    return init_common(win_w, win_h, pack_path, tex_compress, pal, shadow_res, false);
}

bool TexturedWorldRenderer::init_streaming(uint32_t win_w, uint32_t win_h, const std::string& pack_path,
                                           const std::string& tex_compress, BlockPalette& pal, int shadow_res) {
    return init_common(win_w, win_h, pack_path, tex_compress, pal, shadow_res, true);
}

void TexturedWorldRenderer::resize(uint32_t win_w, uint32_t win_h) {
    if (win_w == win_w_ && win_h == win_h_) return;
    win_w_ = std::max(1u, win_w);
    win_h_ = std::max(1u, win_h);
    create_hdr_fbo();
}

void TexturedWorldRenderer::wait_slot(uint32_t slot) {
    slot %= kMdiSlots;
    mdi_slot_ = slot;
    mdi_cursor_ = slot * kMaxMdiCmds;
    if (fences_[slot]) {
        gl::glClientWaitSync(static_cast<GLsync>(fences_[slot]), GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000ULL);
        gl::glDeleteSync(static_cast<GLsync>(fences_[slot]));
        fences_[slot] = nullptr;
    }
}

void TexturedWorldRenderer::mark_frame_complete(uint32_t slot) {
    slot %= kMdiSlots;
    if (fences_[slot]) {
        gl::glDeleteSync(static_cast<GLsync>(fences_[slot]));
    }
    fences_[slot] = gl::glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
}

void TexturedWorldRenderer::link_neighbors(uint32_t idx) {
    static constexpr int kD[6][3] = {
        {1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}
    };
    TexturedSectionMesh& sm = sections_[idx];
    for (int d = 0; d < 6; ++d) {
        const SectionKey nk{sm.key.cx + kD[d][0], sm.key.sy + kD[d][1], sm.key.cz + kD[d][2]};
        auto it = section_map_.find(nk);
        if (it != section_map_.end()) {
            const uint32_t nb = it->second;
            sm.neighbors[d] = static_cast<int32_t>(nb);
            sections_[nb].neighbors[d ^ 1] = static_cast<int32_t>(idx);
        } else {
            sm.neighbors[d] = -1;
        }
    }
}

void TexturedWorldRenderer::unlink_neighbors(uint32_t idx) {
    TexturedSectionMesh& sm = sections_[idx];
    for (int d = 0; d < 6; ++d) {
        const int32_t nb = sm.neighbors[d];
        if (nb >= 0 && static_cast<size_t>(nb) < sections_.size()) {
            sections_[static_cast<size_t>(nb)].neighbors[d ^ 1] = -1;
        }
        sm.neighbors[d] = -1;
    }
}

void TexturedWorldRenderer::free_section_allocs(TexturedSectionMesh& sm) {
    uint64_t old_q = sm.cuc_count + sm.cu_count + sm.fl_count + sm.tr_count;
    for (int f = 0; f < 7; ++f) {
        old_q += sm.op_count[f];
        sm.op_first[f] = 0;
        sm.op_count[f] = 0;
    }
    if (sm.op_alloc.valid()) op_pool_.free(sm.op_alloc);
    if (sm.cuc_alloc.valid()) cuc_pool_.free(sm.cuc_alloc);
    if (sm.cu_alloc.valid()) cu_pool_.free(sm.cu_alloc);
    if (sm.fl_alloc.valid()) fl_pool_.free(sm.fl_alloc);
    if (sm.tr_alloc.valid()) tr_pool_.free(sm.tr_alloc);
    sm.op_alloc = {}; sm.cuc_alloc = {}; sm.cu_alloc = {}; sm.fl_alloc = {}; sm.tr_alloc = {};
    sm.cuc_first = sm.cuc_count = 0;
    sm.cu_first = sm.cu_count = 0;
    sm.fl_first = sm.fl_count = 0;
    sm.tr_first = sm.tr_count = 0;
    if (total_quads_ >= old_q) total_quads_ -= old_q; else total_quads_ = 0;
}

bool TexturedWorldRenderer::use_direct_pvp(const TexturedFrameParams& p) const {
    return !p.fxaa && !p.rcas_sharpen && !p.bloom_enabled &&
           p.render_scale >= 0.99f && p.mood_id == 0 && std::fabs(p.saturation - 1.0f) <= 0.005f &&
           !p.underwater && !p.in_lava &&
           p.hurt_vignette <= 0.01f && p.low_hp_vignette <= 0.01f && p.on_fire_vignette <= 0.01f &&
           op_pvp_prog_ != 0u;
}

void TexturedWorldRenderer::upload_world_from_chunks(const ChunkWorld& world, const BlockPalette& pal,
                                                     const TexturedMeshOptions& opts) {
    std::vector<TexturedQuad> all_op, all_cuc, all_cu, all_fl, all_tr;
    sections_.clear();
    section_map_.clear();
    occ_map_.clear();
    occ_groups_.clear();
    for (auto& pending : occ_pending_) pending.clear();
    free_sections_.clear();
    live_section_count_ = 0;

    TexturedMeshData md;
    ChunkWorld::PaddedTexturedSection snap;
    for (const auto& [coord, col] : world.all_chunks()) {
        for (int sy = 0; sy < 16; ++sy) {
            TexturedSectionMesh sm{};
            sm.key = {coord.cx, sy, coord.cz};
            sm.ox = coord.cx * 16; sm.oy = sy * 16; sm.oz = coord.cz * 16;
            sm.bx = static_cast<float>(sm.ox) + 8.0f;
            sm.by = static_cast<float>(sm.oy) + 8.0f;
            sm.bz = static_cast<float>(sm.oz) + 8.0f;
            sm.ex = 8.5f; sm.ey = 8.5f; sm.ez = 8.5f;
            sm.spawn_sec = -10.0f;
            sm.occ_group = occ_group_for(sm.key);
            sm.alive = true;
            if (!col.sections[sy]) {
                sm.is_air_only = true;
                sm.vis_mask = 0xFFFFFFFFFULL;
                const uint32_t idx = static_cast<uint32_t>(sections_.size());
                section_map_[sm.key] = idx;
                sections_.push_back(sm);
                continue;
            }
            world.build_padded_textured_snapshot(coord.cx, sy, coord.cz, snap);
            build_textured_section_mesh_padded(snap, coord.cx, sy, coord.cz, pal, md, opts);
            sm.vis_mask = md.vis_mask;
            sm.is_air_only = md.empty();
            if (!sm.is_air_only) {
                compute_section_tight_aabb(md, sm.ox, sm.oy, sm.oz, sm.bx, sm.by, sm.bz, sm.ex, sm.ey, sm.ez);
            }

            for (int b = 0; b < 7; ++b) {
                const int f = kBucketFace[b];
                sm.op_first[b] = static_cast<uint32_t>(all_op.size());
                sm.op_count[b] = static_cast<uint32_t>(md.op_face[f].size());
                if (b < 6) sm.op_plane[b] = compute_bucket_plane(md.op_face[f], b);
                all_op.insert(all_op.end(), md.op_face[f].begin(), md.op_face[f].end());
            }
            sm.cuc_first = static_cast<uint32_t>(all_cuc.size());
            sm.cuc_count = static_cast<uint32_t>(md.cutout_culled.size());
            all_cuc.insert(all_cuc.end(), md.cutout_culled.begin(), md.cutout_culled.end());
            sm.cu_first = static_cast<uint32_t>(all_cu.size());
            sm.cu_count = static_cast<uint32_t>(md.cutout.size());
            all_cu.insert(all_cu.end(), md.cutout.begin(), md.cutout.end());
            sm.fl_first = static_cast<uint32_t>(all_fl.size());
            sm.fl_count = static_cast<uint32_t>(md.flora.size());
            all_fl.insert(all_fl.end(), md.flora.begin(), md.flora.end());
            sm.tr_first = static_cast<uint32_t>(all_tr.size());
            sm.tr_count = static_cast<uint32_t>(md.translucent.size());
            all_tr.insert(all_tr.end(), md.translucent.begin(), md.translucent.end());
            const uint32_t idx = static_cast<uint32_t>(sections_.size());
            section_map_[sm.key] = idx;
            sections_.push_back(sm);
            if (!sm.is_air_only) ++live_section_count_;
        }
    }
    for (uint32_t i = 0; i < static_cast<uint32_t>(sections_.size()); ++i) {
        link_neighbors(i);
    }

    auto upload_vbo = [&](uint32_t& vbo, uint32_t& cap, const std::vector<TexturedQuad>& src) {
        if (vbo) { gl::glDeleteBuffers(1, &vbo); vbo = 0; }
        cap = static_cast<uint32_t>(src.size());
        if (cap == 0u) return;
        gl::glCreateBuffers(1, &vbo);
        gl::glNamedBufferStorage(vbo, static_cast<GLsizeiptr>(cap) * sizeof(TexturedQuad), src.data(), 0);
    };
    upload_vbo(op_vbo_, op_cap_, all_op);
    upload_vbo(cuc_vbo_, cuc_cap_, all_cuc);
    upload_vbo(cu_vbo_, cu_cap_, all_cu);
    upload_vbo(fl_vbo_, fl_cap_, all_fl);
    upload_vbo(tr_vbo_, tr_cap_, all_tr);
    op_count_ = op_cap_; cuc_count_ = cuc_cap_; cu_count_ = cu_cap_; fl_count_ = fl_cap_; tr_count_ = tr_cap_;
    total_quads_ = static_cast<uint64_t>(op_count_) + cuc_count_ + cu_count_ + fl_count_ + tr_count_;
    shadow_world_dirty_ = true;
    std::printf("[tworld] Uploaded %u sections | op=%u cuc=%u cu=%u fl=%u tr=%u (total=%llu quads)\n",
                live_section_count_, op_count_, cuc_count_, cu_count_, fl_count_, tr_count_,
                static_cast<unsigned long long>(total_quads_));
}

bool TexturedWorldRenderer::ensure_pool_alloc(uint32_t& vbo, uint32_t& cap, RangePool& pool,
                                              uint32_t count, QuadAlloc& out_a) {
    out_a = pool.alloc(count);
    if (out_a.valid()) return true;

    const uint32_t old_cap = cap;
    const uint32_t grow_by = std::max(count, std::max(131072u, old_cap / 2u));
    const uint32_t new_cap = old_cap + grow_by;
    uint32_t new_vbo = 0;
    gl::glCreateBuffers(1, &new_vbo);
    gl::glNamedBufferStorage(new_vbo, static_cast<GLsizeiptr>(new_cap) * sizeof(TexturedQuad),
                             nullptr, GL_DYNAMIC_STORAGE_BIT);
    if (vbo && old_cap > 0u) {
        gl::glCopyNamedBufferSubData(vbo, new_vbo, 0, 0,
                                     static_cast<GLsizeiptr>(old_cap) * sizeof(TexturedQuad));
        gl::glDeleteBuffers(1, &vbo);
    }
    vbo = new_vbo;
    cap = new_cap;
    pool.grow(new_cap);
    std::fprintf(stderr, "[tworld] Grew streaming VBO %u -> %u quads\n", old_cap, new_cap);
    out_a = pool.alloc(count);
    if (!out_a.valid()) {
        pool.note_failure();
        std::fprintf(stderr, "[tworld] ERROR: streaming VBO alloc failed for %u quads (cap=%u used=%u)\n",
                     count, cap, pool.used_quads());
        return false;
    }
    return true;
}

void TexturedWorldRenderer::upsert_empty_air_section(const SectionKey& key) {
    if (!streaming_) return;
    auto it = section_map_.find(key);
    if (it != section_map_.end()) {
        TexturedSectionMesh& sm = sections_[it->second];
        if (!sm.is_air_only) {
            free_section_allocs(sm);
            if (live_section_count_ > 0) --live_section_count_;
        }
        sm.is_air_only = true;
        sm.vis_mask = 0xFFFFFFFFFULL;
        sm.alive = true;
        return;
    }
    uint32_t idx = 0;
    if (!free_sections_.empty()) {
        idx = free_sections_.back();
        free_sections_.pop_back();
    } else {
        idx = static_cast<uint32_t>(sections_.size());
        sections_.emplace_back();
    }
    TexturedSectionMesh& sm = sections_[idx];
    sm = TexturedSectionMesh{};
    sm.key = key;
    sm.ox = key.cx * 16; sm.oy = key.sy * 16; sm.oz = key.cz * 16;
    sm.bx = static_cast<float>(sm.ox) + 8.0f;
    sm.by = static_cast<float>(sm.oy) + 8.0f;
    sm.bz = static_cast<float>(sm.oz) + 8.0f;
    sm.ex = 8.5f; sm.ey = 8.5f; sm.ez = 8.5f;
    sm.vis_mask = 0xFFFFFFFFFULL;
    sm.is_air_only = true;
    sm.alive = true;
    section_map_[key] = idx;
    link_neighbors(idx);
}

void TexturedWorldRenderer::upsert_section(const SectionKey& key, const TexturedMeshData& md, float now_sec, uint64_t hash) {
    if (!streaming_) return;
    if (hash != 0u) {
        if (const auto same = section_map_.find(key); same != section_map_.end()) {
            TexturedSectionMesh& sm = sections_[same->second];
            // A neighbor changed but nothing in here did: keep the buffers and the shadow map
            if (sm.alive && !sm.is_air_only && sm.mesh_hash == hash) return;
        }
    }
    if (md.empty()) {
        upsert_empty_air_section(key);
        return;
    }

    uint32_t idx = 0;
    bool is_new = false;
    auto it = section_map_.find(key);
    if (it != section_map_.end()) {
        idx = it->second;
        TexturedSectionMesh& old = sections_[idx];
        if (old.is_air_only) {
            is_new = true;
            ++live_section_count_;
        }
        free_section_allocs(old);
    } else {
        is_new = true;
        if (!free_sections_.empty()) {
            idx = free_sections_.back();
            free_sections_.pop_back();
        } else {
            idx = static_cast<uint32_t>(sections_.size());
            sections_.emplace_back();
        }
        section_map_[key] = idx;
        ++live_section_count_;
    }

    TexturedSectionMesh& sm = sections_[idx];
    sm.key = key;
    sm.ox = key.cx * 16; sm.oy = key.sy * 16; sm.oz = key.cz * 16;
    compute_section_tight_aabb(md, sm.ox, sm.oy, sm.oz, sm.bx, sm.by, sm.bz, sm.ex, sm.ey, sm.ez);
    sm.vis_mask = md.vis_mask;
    sm.is_air_only = false;
    sm.alive = true;
    sm.mesh_hash = hash;
    sm.spawn_sec = is_new ? now_sec : -10.0f;
    sm.occ_group = occ_group_for(key);
    if (is_new) link_neighbors(idx);

    // Pack all 7 opaque face buckets in octant-coalesced order [+X,+Y,+Z,-X,-Y,-Z,bevel] with tight cull planes!
    uint32_t op_total = 0;
    for (int f = 0; f < 7; ++f) op_total += static_cast<uint32_t>(md.op_face[f].size());
    for (int b = 0; b < 6; ++b) sm.op_plane[b] = (b < 3) ? 1e9f : -1e9f;
    if (op_total > 0u && ensure_pool_alloc(op_vbo_, op_cap_, op_pool_, op_total, sm.op_alloc)) {
        uint32_t cursor = sm.op_alloc.offset;
        for (int b = 0; b < 7; ++b) {
            const int f = kBucketFace[b];
            const uint32_t n = static_cast<uint32_t>(md.op_face[f].size());
            sm.op_first[b] = cursor;
            sm.op_count[b] = n;
            if (b < 6) sm.op_plane[b] = compute_bucket_plane(md.op_face[f], b);
            if (n > 0u) {
                gl::glNamedBufferSubData(op_vbo_, static_cast<GLintptr>(cursor) * sizeof(TexturedQuad),
                                         static_cast<GLsizeiptr>(n) * sizeof(TexturedQuad), md.op_face[f].data());
                cursor += n;
                total_quads_ += n;
            }
        }
    }

    auto upload_slice = [&](uint32_t& vbo, uint32_t& cap, RangePool& pool,
                            const std::vector<TexturedQuad>& src,
                            QuadAlloc& out_a, uint32_t& out_first, uint32_t& out_cnt) {
        out_a = {}; out_first = 0; out_cnt = 0;
        if (src.empty()) return;
        const uint32_t n = static_cast<uint32_t>(src.size());
        if (!ensure_pool_alloc(vbo, cap, pool, n, out_a)) return;
        gl::glNamedBufferSubData(vbo, static_cast<GLintptr>(out_a.offset) * sizeof(TexturedQuad),
                                 static_cast<GLsizeiptr>(n) * sizeof(TexturedQuad), src.data());
        out_first = out_a.offset; out_cnt = n;
        total_quads_ += n;
    };

    upload_slice(cuc_vbo_, cuc_cap_, cuc_pool_, md.cutout_culled, sm.cuc_alloc, sm.cuc_first, sm.cuc_count);
    upload_slice(cu_vbo_, cu_cap_, cu_pool_, md.cutout, sm.cu_alloc, sm.cu_first, sm.cu_count);
    upload_slice(fl_vbo_, fl_cap_, fl_pool_, md.flora, sm.fl_alloc, sm.fl_first, sm.fl_count);
    upload_slice(tr_vbo_, tr_cap_, tr_pool_, md.translucent, sm.tr_alloc, sm.tr_first, sm.tr_count);
    op_count_ = op_pool_.used_quads();
    cuc_count_ = cuc_pool_.used_quads();
    cu_count_ = cu_pool_.used_quads();
    fl_count_ = fl_pool_.used_quads();
    tr_count_ = tr_pool_.used_quads();
    const float sdx = sm.bx - last_shadow_eye_.x;
    const float sdy = sm.by - last_shadow_eye_.y;
    const float sdz = sm.bz - last_shadow_eye_.z;
    if (!shadow_valid_ || (sdx * sdx + sdy * sdy + sdz * sdz < 3600.0f)) {
        shadow_world_dirty_ = true;
    }
}

void TexturedWorldRenderer::remove_section(const SectionKey& key) {
    if (!streaming_) return;
    auto it = section_map_.find(key);
    if (it == section_map_.end()) return;
    const uint32_t idx = it->second;
    section_map_.erase(it);
    unlink_neighbors(idx);
    TexturedSectionMesh& sm = sections_[idx];
    const bool was_live = !sm.is_air_only;
    free_section_allocs(sm);
    sm.alive = false;
    sm.is_air_only = false;
    if (was_live && live_section_count_ > 0) --live_section_count_;
    free_sections_.push_back(idx);
    shadow_world_dirty_ = true;
}

void TexturedWorldRenderer::clear_sections() {
    if (!streaming_) return;
    sections_.clear();
    section_map_.clear();
    occ_map_.clear();
    occ_groups_.clear();
    for (auto& pending : occ_pending_) pending.clear();
    free_sections_.clear();
    op_pool_.reset(); cuc_pool_.reset(); cu_pool_.reset(); fl_pool_.reset(); tr_pool_.reset();
    op_count_ = cuc_count_ = cu_count_ = fl_count_ = tr_count_ = 0;
    total_quads_ = 0; live_section_count_ = 0;
    shadow_world_dirty_ = true;
}

void TexturedWorldRenderer::update_world_shadow(const TexturedFrameParams& p, const Vec3& sun_dir,
                                                TexturedRenderStats& stats) {
    if (shadow_res_ <= 0 || !world_shadow_fbo_ || !shadow_fbo_) return;
    const float dx = p.eye.x - last_shadow_eye_.x;
    const float dy = p.eye.y - last_shadow_eye_.y;
    const float dz = p.eye.z - last_shadow_eye_.z;
    const float sun_dot = vdot(sun_dir, last_shadow_sun_);
    const bool cam_moved = (dx * dx + dy * dy + dz * dz > 36.0f) || (sun_dot < 0.9990f);
    const float dirty_interval = (shadow_res_ <= 512) ? 1.5f : 1.0f;
    const bool dirty_ready = shadow_world_dirty_ && ((p.time_sec - last_shadow_rebuild_sec_) >= dirty_interval || p.time_sec < last_shadow_rebuild_sec_);
    const bool need_rebuild = !shadow_valid_ || cam_moved || dirty_ready;
    if (!need_rebuild) return;

    light_vp_ = build_snapped_light_vp(p.eye, sun_dir, shadow_res_);
    last_shadow_eye_ = p.eye;
    last_shadow_sun_ = sun_dir;
    last_shadow_rebuild_sec_ = p.time_sec;
    shadow_world_dirty_ = false;
    shadow_valid_ = true;
    stats.shadow_rebuilt = true;

    gl::glBindFramebuffer(GL_FRAMEBUFFER, world_shadow_fbo_);
    gl::glViewport(0, 0, shadow_res_, shadow_res_);
    const float clear_d = 1.0f;
    gl::glDepthMask(GL_TRUE);
    gl::glClearBufferfv(GL_DEPTH, 0, &clear_d);
    gl::glEnable(GL_DEPTH_TEST);
    gl::glDepthFunc(GL_LESS);
    gl::glEnable(GL_POLYGON_OFFSET_FILL);
    gl::glPolygonOffset(1.4f, 1.8f);
    gl::glDisable(GL_CULL_FACE);
    gl::glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);

    const Frustum lfr = Frustum::from_view_proj(light_vp_);
    gl::glBindVertexArray(quad_vao_);
    if (op_vbo_ && op_count_ > 0u && mdi_ptr_) {
        gl::glUseProgram(shadow_op_prog_);
        gl::glUniformMatrix4fv(sh_op_vp_, 1, GL_FALSE, light_vp_.m);
        gl::glVertexArrayVertexBuffer(quad_vao_, 0, op_vbo_, 0, static_cast<GLsizei>(sizeof(TexturedQuad)));
        const uint32_t slot_end = (mdi_slot_ + 1u) * kMaxMdiCmds;
        const uint32_t cmd_start = mdi_cursor_;
        const bool sh_vis[7] = {
            sun_dir.x > -0.05f, sun_dir.y > -0.05f, sun_dir.z > -0.05f,
            -sun_dir.x > -0.05f, -sun_dir.y > -0.05f, -sun_dir.z > -0.05f, true,
        };
        for (const TexturedSectionMesh& sm : sections_) {
            if (!sm.alive || sm.is_air_only) continue;
            const float sdx = sm.bx - p.eye.x, sdy = sm.by - p.eye.y, sdz = sm.bz - p.eye.z;
            if (sdx * sdx + sdy * sdy + sdz * sdz > 2304.0f) continue;
            if (!lfr.aabb_center_extent_visible(sm.bx, sm.by, sm.bz, sm.ex, sm.ey, sm.ez)) continue;
            uint32_t run_first = 0, run_cnt = 0;
            for (int f = 0; f < 7; ++f) {
                if (!sh_vis[f] || sm.op_count[f] == 0u) continue;
                if (run_cnt > 0u && run_first + run_cnt == sm.op_first[f]) {
                    run_cnt += sm.op_count[f];
                } else {
                    if (run_cnt > 0u && mdi_cursor_ < slot_end) {
                        mdi_ptr_[mdi_cursor_++] = {4u, run_cnt, 0u, run_first};
                    }
                    run_first = sm.op_first[f];
                    run_cnt = sm.op_count[f];
                }
            }
            if (run_cnt > 0u && mdi_cursor_ < slot_end) {
                mdi_ptr_[mdi_cursor_++] = {4u, run_cnt, 0u, run_first};
            }
        }
        const uint32_t cmd_cnt = mdi_cursor_ - cmd_start;
        if (cmd_cnt > 0u) {
            gl::glBindBuffer(GL_DRAW_INDIRECT_BUFFER, mdi_vbo_);
            gl::glMultiDrawArraysIndirect(
                GL_TRIANGLE_STRIP,
                reinterpret_cast<const void*>(static_cast<uintptr_t>(cmd_start) * sizeof(DrawArraysIndirectCommand)),
                static_cast<GLsizei>(cmd_cnt), 0);
        }
    }
    // Skip alpha-tested cutout shadow pass at <=512 for big integrated-GPU savings!
    if (shadow_res_ > 512 && cu_vbo_ && cu_count_ > 0u && mdi_ptr_) {
        gl::glBindTextureUnit(0, albedo_arr_);
        gl::glUseProgram(shadow_cu_prog_);
        gl::glUniformMatrix4fv(sh_cu_vp_, 1, GL_FALSE, light_vp_.m);
        gl::glUniform1f(sh_cu_time_, p.time_sec);
        gl::glVertexArrayVertexBuffer(quad_vao_, 0, cu_vbo_, 0, static_cast<GLsizei>(sizeof(TexturedQuad)));
        const uint32_t slot_end = (mdi_slot_ + 1u) * kMaxMdiCmds;
        const uint32_t cmd_start = mdi_cursor_;
        for (const TexturedSectionMesh& sm : sections_) {
            if (!sm.alive || sm.cu_count == 0u) continue;
            const float sdx = sm.bx - p.eye.x, sdy = sm.by - p.eye.y, sdz = sm.bz - p.eye.z;
            if (sdx * sdx + sdy * sdy + sdz * sdz > 2304.0f) continue;
            if (!lfr.aabb_center_extent_visible(sm.bx, sm.by, sm.bz, sm.ex, sm.ey, sm.ez)) continue;
            if (mdi_cursor_ < slot_end) mdi_ptr_[mdi_cursor_++] = {4u, sm.cu_count, 0u, sm.cu_first};
        }
        const uint32_t cmd_cnt = mdi_cursor_ - cmd_start;
        if (cmd_cnt > 0u) {
            gl::glBindBuffer(GL_DRAW_INDIRECT_BUFFER, mdi_vbo_);
            gl::glMultiDrawArraysIndirect(
                GL_TRIANGLE_STRIP,
                reinterpret_cast<const void*>(static_cast<uintptr_t>(cmd_start) * sizeof(DrawArraysIndirectCommand)),
                static_cast<GLsizei>(cmd_cnt), 0);
        }
    }
    gl::glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    gl::glDisable(GL_POLYGON_OFFSET_FILL);
    gl::glDepthFunc(GL_GEQUAL);
    gl::glEnable(GL_CULL_FACE);
}

bool TexturedWorldRenderer::prepare_shadows(const TexturedFrameParams& p,
                                            bool will_draw_entity_shadows,
                                            Mat4& out_light_vp) {
    set_shadow_res(p.shadow_res);
    Vec3 sun_dir, sun_col, sky_zen, sky_hor, ground_col;
    float day_factor = 1.0f;
    compute_sun_and_sky(p.time_of_day, p.dimension, p.wetness, p.snow_amount,
                        sun_dir, sun_col, sky_zen, sky_hor, ground_col, day_factor);
    apply_skybox_mode(p.skybox_mode, p.dimension, day_factor, p.time_sec, sky_zen, sky_hor);
    const float fog_inv = p.fog_enabled ? (1.0f / std::max(1.0f, p.render_dist_blocks * 0.78f)) : 0.0f;
    const float fog_bias = p.fog_enabled ? (-0.62f / 0.78f) : 0.0f;
    const float torch_flicker = 0.95f + 0.05f * std::sin(p.time_sec * 6.8f);
    const bool shadows_active = (shadow_res_ > 0 && p.dimension == 0 && day_factor > 0.08f && !p.underwater);

    last_light_.sun_dir = sun_dir;
    last_light_.sun_col = sun_col;
    last_light_.sky_zen = sky_zen;
    last_light_.sky_hor = sky_hor;
    last_light_.ground_col = ground_col;
    last_light_.fog_inv = fog_inv;
    last_light_.fog_bias = fog_bias;
    last_light_.torch_flicker = torch_flicker;
    last_light_.day_factor = day_factor;
    last_light_.shadows_active = shadows_active;
    last_light_.wetness = p.wetness;
    last_light_.underwater = p.underwater;
    last_light_.dyn_light_count = std::clamp(p.dyn_light_count, 0, 4);
    for (int i = 0; i < last_light_.dyn_light_count; ++i) last_light_.dyn_lights[i] = p.dyn_lights[i];
    shadow_prepared_ = true;

    if (!shadows_active || !world_shadow_fbo_ || !world_shadow_tex_) {
        active_shadow_tex_ = 0;
        return false;
    }

    TexturedRenderStats dummy{};
    update_world_shadow(p, sun_dir, dummy);
    last_light_.light_vp = light_vp_;

    const bool ent_slice = (shadow_res_ <= 512) ? ((frame_idx_ & 3u) == 0u) : ((frame_idx_ & 1u) == 0u);
    const bool do_ent_blit = will_draw_entity_shadows && shadow_fbo_ && shadow_tex_ &&
                             (ent_slice || active_shadow_tex_ != shadow_tex_ || dummy.shadow_rebuilt);
    if (do_ent_blit) {
        gl::glBlitNamedFramebuffer(world_shadow_fbo_, shadow_fbo_,
                                   0, 0, shadow_res_, shadow_res_,
                                   0, 0, shadow_res_, shadow_res_,
                                   GL_DEPTH_BUFFER_BIT, GL_NEAREST);
        active_shadow_tex_ = shadow_tex_;
        out_light_vp = light_vp_;
        gl::glBindFramebuffer(GL_FRAMEBUFFER, shadow_fbo_);
        gl::glViewport(0, 0, shadow_res_, shadow_res_);
        gl::glDepthMask(GL_TRUE);
        gl::glEnable(GL_DEPTH_TEST);
        gl::glDepthFunc(GL_LESS);
        gl::glEnable(GL_POLYGON_OFFSET_FILL);
        gl::glPolygonOffset(1.4f, 1.8f);
        gl::glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
        return true;
    }

    if (will_draw_entity_shadows && shadow_tex_ && active_shadow_tex_ == shadow_tex_ && !dummy.shadow_rebuilt) {
        return false;
    }
    // Zero shadow FBO blit when no entity shadows need stamping!
    active_shadow_tex_ = world_shadow_tex_;
    return false;
}

bool TexturedWorldRenderer::begin_entity_shadow_pass(Mat4& out_light_vp) {
    if (!last_light_.shadows_active || !shadow_fbo_ || shadow_res_ <= 0) return false;
    out_light_vp = light_vp_;
    gl::glBindFramebuffer(GL_FRAMEBUFFER, shadow_fbo_);
    gl::glViewport(0, 0, shadow_res_, shadow_res_);
    gl::glDepthMask(GL_TRUE);
    gl::glEnable(GL_DEPTH_TEST);
    gl::glDepthFunc(GL_LESS);
    gl::glEnable(GL_POLYGON_OFFSET_FILL);
    gl::glPolygonOffset(1.4f, 1.8f);
    gl::glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    return true;
}

void TexturedWorldRenderer::end_entity_shadow_pass() {
    gl::glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    gl::glDisable(GL_POLYGON_OFFSET_FILL);
    gl::glDepthFunc(GL_GEQUAL);
    gl::glBindFramebuffer(GL_FRAMEBUFFER, direct_pvp_active_ ? last_target_fbo_ : hdr_fbo_);
    if (direct_pvp_active_) gl::glViewport(0, 0, static_cast<GLsizei>(win_w_), static_cast<GLsizei>(win_h_));
    else gl::glViewport(0, 0, static_cast<GLsizei>(hdr_w_), static_cast<GLsizei>(hdr_h_));
}

uint32_t TexturedWorldRenderer::occ_group_for(const SectionKey& key) {
    const SectionKey g{key.cx >> 1, key.sy >> 1, key.cz >> 1};
    const auto [it, fresh] = occ_map_.try_emplace(g, static_cast<uint32_t>(occ_groups_.size()));
    if (fresh) occ_groups_.emplace_back();
    return it->second;
}

void TexturedWorldRenderer::occ_split_visible(const TexturedFrameParams& p, bool enabled) {
    ++occ_frame_;
    occ_draw_count_ = 0;
    occ_retest_.clear();
    occ_frame_groups_.clear();

    // What the tests of a few frames ago said; the GPU is long done with them
    const uint32_t ring = static_cast<uint32_t>(occ_frame_ % kOccLag);
    for (size_t i = 0; i < occ_pending_[ring].size(); ++i) {
        GLint ready = 0;
        gl::glGetQueryObjectiv(occ_queries_[ring][i], GL_QUERY_RESULT_AVAILABLE, &ready);
        GLuint64 any = 1;
        if (ready) gl::glGetQueryObjectui64v(occ_queries_[ring][i], GL_QUERY_RESULT, &any);
        if (occ_pending_[ring][i] < occ_groups_.size()) occ_groups_[occ_pending_[ring][i]].hidden = (any == 0u);
    }
    occ_pending_[ring].clear();
    if (!enabled || !p.occlusion_culling || !mdi_ptr_) return;

    for (const uint32_t idx : vis_secs_) {
        const TexturedSectionMesh& sm = sections_[idx];
        OccGroup& g = occ_groups_[sm.occ_group];
        const Vec3 mn{sm.bx - sm.ex, sm.by - sm.ey, sm.bz - sm.ez}, mx{sm.bx + sm.ex, sm.by + sm.ey, sm.bz + sm.ez};
        if (g.frame != occ_frame_) {
            g.frame = occ_frame_;
            g.mn = mn;
            g.mx = mx;
            g.quads = 0;
            g.draw = -1;
            g.keep_visible = false;
            occ_frame_groups_.push_back(sm.occ_group);
        } else {
            g.mn = {std::min(g.mn.x, mn.x), std::min(g.mn.y, mn.y), std::min(g.mn.z, mn.z)};
            g.mx = {std::max(g.mx.x, mx.x), std::max(g.mx.y, mx.y), std::max(g.mx.z, mx.z)};
        }
        for (const uint32_t n : sm.op_count) g.quads += n;
        g.quads += sm.cuc_count + sm.cu_count + sm.tr_count;
        // Sections with their own shader state this frame stay on the normal path
        if (sm.spawn_sec > -1.0f) g.keep_visible = true;
        for (int i = 0; i < last_light_.dyn_light_count && !g.keep_visible; ++i) {
            const DynamicLight& l = p.dyn_lights[i];
            const float dx = l.pos.x - std::clamp(l.pos.x, mn.x, mx.x), dy = l.pos.y - std::clamp(l.pos.y, mn.y, mx.y),
                        dz = l.pos.z - std::clamp(l.pos.z, mn.z, mx.z);
            g.keep_visible = dx * dx + dy * dy + dz * dz <= l.radius * l.radius;
        }
    }
    bool any_hidden = false;
    for (const uint32_t gi : occ_frame_groups_) {
        OccGroup& g = occ_groups_[gi];
        const float dx = p.eye.x - std::clamp(p.eye.x, g.mn.x, g.mx.x), dy = p.eye.y - std::clamp(p.eye.y, g.mn.y, g.mx.y),
                    dz = p.eye.z - std::clamp(p.eye.z, g.mn.z, g.mx.z);
        // Within 24 blocks a box is rarely hidden, and short flora and relief shading live there
        if (g.keep_visible || g.quads < kOccMinQuads || dx * dx + dy * dy + dz * dz < 576.0f) continue;
        if (occ_draw_count_ + occ_retest_.size() >= kOccQueries) break;
        if (g.hidden) {
            if (occ_draws_.size() <= occ_draw_count_) occ_draws_.emplace_back();
            OccDraw& d = occ_draws_[occ_draw_count_];
            d.group = gi;
            d.secs.clear();
            g.draw = static_cast<int32_t>(occ_draw_count_++);
            any_hidden = true;
        } else if ((occ_frame_ + gi * 5u) % 12u == 0u) {
            occ_retest_.push_back(gi);
        }
    }
    if (!any_hidden) return;
    size_t w = 0;
    for (const uint32_t idx : vis_secs_) {
        const int32_t draw = occ_groups_[sections_[idx].occ_group].draw;
        if (draw >= 0) occ_draws_[static_cast<size_t>(draw)].secs.push_back(idx);
        else vis_secs_[w++] = idx;
    }
    vis_secs_.resize(w);
}

void TexturedWorldRenderer::occ_test_boxes(const TexturedFrameParams& p) {
    if (occ_draw_count_ == 0u && occ_retest_.empty()) return;
    const uint32_t ring = static_cast<uint32_t>(occ_frame_ % kOccLag);
    gl::glUseProgram(occ_prog_);
    gl::glUniformMatrix4fv(occ_u_vp_, 1, GL_FALSE, p.view_proj.m);
    gl::glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    gl::glDepthMask(GL_FALSE);
    gl::glDisable(GL_CULL_FACE);
    gl::glBindVertexArray(dummy_vao_);
    auto test = [&](uint32_t gi) {
        const OccGroup& g = occ_groups_[gi];
        const uint32_t q = occ_queries_[ring][occ_pending_[ring].size()];
        occ_pending_[ring].push_back(gi);
        // Swaying plants and waves reach a little past their mesh
        gl::glUniform3f(occ_u_min_, g.mn.x - 0.3f, g.mn.y - 0.3f, g.mn.z - 0.3f);
        gl::glUniform3f(occ_u_max_, g.mx.x + 0.3f, g.mx.y + 0.3f, g.mx.z + 0.3f);
        gl::glBeginQuery(GL_ANY_SAMPLES_PASSED_CONSERVATIVE, q);
        gl::glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 14, 1);
        gl::glEndQuery(GL_ANY_SAMPLES_PASSED_CONSERVATIVE);
        return q;
    };
    for (uint32_t i = 0; i < occ_draw_count_; ++i) occ_draws_[i].query = test(occ_draws_[i].group);
    for (const uint32_t gi : occ_retest_) test(gi);
    gl::glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    gl::glDepthMask(GL_TRUE);
    gl::glEnable(GL_CULL_FACE);
    gl::glBindVertexArray(quad_vao_);
}

template <typename Push>
void TexturedWorldRenderer::occ_draw_hidden(uint32_t vbo, TexturedRenderStats& stats, Push&& push) {
    if (occ_draw_count_ == 0u || !vbo) return;
    gl::glVertexArrayVertexBuffer(quad_vao_, 0, vbo, 0, static_cast<GLsizei>(sizeof(TexturedQuad)));
    for (uint32_t i = 0; i < occ_draw_count_; ++i) {
        const uint32_t start = mdi_cursor_;
        for (const uint32_t idx : occ_draws_[i].secs) push(sections_[idx]);
        const uint32_t n = mdi_cursor_ - start;
        if (n == 0u) continue;
        gl::glBeginConditionalRender(occ_draws_[i].query, GL_QUERY_WAIT);
        gl::glMultiDrawArraysIndirect(GL_TRIANGLE_STRIP,
                                      reinterpret_cast<const void*>(static_cast<uintptr_t>(start) * sizeof(DrawArraysIndirectCommand)),
                                      static_cast<GLsizei>(n), 0);
        gl::glEndConditionalRender();
        ++stats.draw_calls;
    }
}

TexturedRenderStats TexturedWorldRenderer::begin_hdr_pass(const TexturedFrameParams& p) {
    TexturedRenderStats stats{};
    const uint64_t t0 = now_ns();
    last_frustum_ = Frustum::from_view_proj(p.view_proj);
    set_shadow_res(p.shadow_res);

    if (query_pending_ && (frame_idx_ - query_start_frame_ >= 4u)) {
        GLint avail = 0;
        gl::glGetQueryObjectiv(gpu_query_, GL_QUERY_RESULT_AVAILABLE, &avail);
        if (avail) {
            GLuint64 ns = 0;
            gl::glGetQueryObjectui64v(gpu_query_, GL_QUERY_RESULT, &ns);
            stats.gpu_elapsed_ns = static_cast<uint64_t>(ns);
            query_pending_ = false;
        }
    }
    if (!query_pending_ && (frame_idx_ & 63u) == 0u) {
        gl::glBeginQuery(GL_TIME_ELAPSED, gpu_query_);
        query_active_ = true;
        query_start_frame_ = frame_idx_;
    }

    if (!shadow_prepared_) {
        Vec3 sun_dir, sun_col, sky_zen, sky_hor, ground_col;
        float day_factor = 1.0f;
        compute_sun_and_sky(p.time_of_day, p.dimension, p.wetness, p.snow_amount,
                            sun_dir, sun_col, sky_zen, sky_hor, ground_col, day_factor);
    apply_skybox_mode(p.skybox_mode, p.dimension, day_factor, p.time_sec, sky_zen, sky_hor);
        const float fog_inv = p.fog_enabled ? (1.0f / std::max(1.0f, p.render_dist_blocks * 0.78f)) : 0.0f;
        const float fog_bias = p.fog_enabled ? (-0.62f / 0.78f) : 0.0f;
        const float torch_flicker = 0.95f + 0.05f * std::sin(p.time_sec * 6.8f);
        const bool shadows_active = (shadow_res_ > 0 && p.dimension == 0 && day_factor > 0.08f && !p.underwater);

        if (shadows_active) {
            update_world_shadow(p, sun_dir, stats);
            active_shadow_tex_ = world_shadow_tex_;
        } else {
            active_shadow_tex_ = 0;
        }

        last_light_.sun_dir = sun_dir;
        last_light_.sun_col = sun_col;
        last_light_.sky_zen = sky_zen;
        last_light_.sky_hor = sky_hor;
        last_light_.ground_col = ground_col;
        last_light_.fog_inv = fog_inv;
        last_light_.fog_bias = fog_bias;
        last_light_.torch_flicker = torch_flicker;
        last_light_.day_factor = day_factor;
        last_light_.light_vp = light_vp_;
        last_light_.shadows_active = shadows_active;
        last_light_.wetness = p.wetness;
        last_light_.underwater = p.underwater;
        last_light_.dyn_light_count = std::clamp(p.dyn_light_count, 0, 4);
        for (int i = 0; i < last_light_.dyn_light_count; ++i) last_light_.dyn_lights[i] = p.dyn_lights[i];
    }
    shadow_prepared_ = false;

    const Vec3 sun_dir = last_light_.sun_dir, sun_col = last_light_.sun_col;
    const Vec3 sky_zen = last_light_.sky_zen, sky_hor = last_light_.sky_hor, ground_col = last_light_.ground_col;
    const float fog_inv = last_light_.fog_inv, fog_bias = last_light_.fog_bias;
    const float torch_flicker = last_light_.torch_flicker;
    const float day_factor = last_light_.day_factor;
    const bool shadows_active = last_light_.shadows_active && active_shadow_tex_ != 0u;

    float dyn_pr[16]{}, dyn_c[16]{};
    for (int i = 0; i < last_light_.dyn_light_count; ++i) {
        const DynamicLight& dl = p.dyn_lights[i];
        dyn_pr[i * 4 + 0] = dl.pos.x; dyn_pr[i * 4 + 1] = dl.pos.y; dyn_pr[i * 4 + 2] = dl.pos.z;
        dyn_pr[i * 4 + 3] = 1.0f / std::max(0.25f, dl.radius * dl.radius);
        dyn_c[i * 4 + 0] = dl.color.x * dl.intensity; dyn_c[i * 4 + 1] = dl.color.y * dl.intensity;
        dyn_c[i * 4 + 2] = dl.color.z * dl.intensity; dyn_c[i * 4 + 3] = 1.0f;
    }

    const float want_scale = std::clamp(p.render_scale, 0.5f, 1.0f);
    if (std::fabs(want_scale - hdr_scale_) > 0.01f) {
        hdr_scale_ = want_scale;
        create_hdr_fbo();
    }
    direct_pvp_active_ = use_direct_pvp(p);
    const float target_exp = (1.24f * (1.0f - day_factor) + 0.72f * day_factor) * p.exposure_bias;
    adapted_exposure_ += (target_exp - adapted_exposure_) * 0.08f;
    direct_exposure_ = std::clamp(adapted_exposure_, 0.65f, 1.38f);
    const float direct_exp_u = direct_pvp_active_ ? direct_exposure_ : 0.0f;

    std::memset(anim_remap_, 0, sizeof(anim_remap_));
    n_anim_ = static_cast<int>(std::min<size_t>(pack_meta_.anims.size(), 16u));
    const double mc_ticks = static_cast<double>(p.time_sec) * 20.0;
    for (int i = 0; i < n_anim_; ++i) {
        const PackAnimInfo& ai = pack_meta_.anims[i];
        const int step = static_cast<int>(std::floor(mc_ticks / static_cast<double>(std::max<uint16_t>(1u, ai.frametime_ticks))));
        int fi = 0;
        if ((ai.flags & 1u) != 0u && ai.frame_count > 1u) {
            const int cycle = (ai.frame_count - 1) * 2;
            const int m = step % cycle;
            fi = (m < ai.frame_count) ? m : (cycle - m);
        } else {
            fi = step % std::max<int>(1, ai.frame_count);
        }
        anim_remap_[i * 2 + 0] = static_cast<int32_t>(ai.base_layer);
        anim_remap_[i * 2 + 1] = static_cast<int32_t>(ai.base_layer + fi);
    }

    // The sky dome is redrawn whole when something changes, otherwise one strip per frame. The clouds drift too slowly
    // for the strips to show, and no single frame pays for all of it.
    if (sky_bake_fbo_ && sky_bake_tex_ && sky_bake_prog_) {
        const bool changed = !sky_bake_valid_ ||
            last_bake_dim_ != p.dimension ||
            last_bake_skybox_ != p.skybox_mode ||
            last_bake_clouds_ != p.clouds_enabled ||
            last_bake_uw_ != p.underwater ||
            last_bake_lava_ != p.in_lava ||
            std::fabs(p.time_of_day - last_bake_tod_) > 300.0f ||
            std::fabs(p.wetness - last_bake_wet_) > 0.01f ||
            std::fabs(p.snow_amount - last_bake_snow_) > 0.01f;
        {
            gl::glBindFramebuffer(GL_FRAMEBUFFER, sky_bake_fbo_);
            gl::glViewport(0, 0, kSkyBakeSize, kSkyBakeSize);
            if (!changed) {
                constexpr GLint kStrip = kSkyBakeSize / 16;
                gl::glEnable(GL_SCISSOR_TEST);
                gl::glScissor(0, static_cast<GLint>(frame_idx_ % 16u) * kStrip, kSkyBakeSize, kStrip);
            }
            gl::glDisable(GL_DEPTH_TEST);
            gl::glDisable(GL_CULL_FACE);
            gl::glDisable(GL_BLEND);
            gl::glBindTextureUnit(3, cloud_tex_);
            gl::glUseProgram(sky_bake_prog_);
            gl::glUniform3f(sb_u_sun_dir_, sun_dir.x, sun_dir.y, sun_dir.z);
            gl::glUniform3f(sb_u_zen_, sky_zen.x, sky_zen.y, sky_zen.z);
            gl::glUniform3f(sb_u_hor_, sky_hor.x, sky_hor.y, sky_hor.z);
            gl::glUniform1f(sb_u_time_, p.time_sec);
            gl::glUniform1f(sb_u_day_, day_factor);
            gl::glUniform1f(sb_u_clouds_, p.clouds_enabled ? 1.0f : 0.0f);
            gl::glUniform1f(sb_u_wetness_, p.wetness);
            gl::glUniform1i(sb_u_dim_, p.dimension);
            gl::glUniform1f(sb_u_uw_, p.underwater ? 1.0f : 0.0f);
            gl::glUniform1f(sb_u_lava_, p.in_lava ? 1.0f : 0.0f);
            gl::glBindVertexArray(dummy_vao_);
            gl::glDrawArrays(GL_TRIANGLES, 0, 3);
            if (!changed) gl::glDisable(GL_SCISSOR_TEST);
            sky_bake_valid_ = true;
            last_bake_dim_ = p.dimension;
            last_bake_skybox_ = p.skybox_mode;
            last_bake_clouds_ = p.clouds_enabled;
            last_bake_uw_ = p.underwater;
            last_bake_lava_ = p.in_lava;
            if (changed) last_bake_tod_ = p.time_of_day;
            last_bake_wet_ = p.wetness;
            last_bake_snow_ = p.snow_amount;
        }
    }

    // Dynamic anisotropy: 1.0x in PvP/Balanced (faster floors), 2.0x in High/Ultra
    const float want_aniso = p.pbr_maps ? 2.0f : 1.0f;
    if (albedo_arr_ && want_aniso != albedo_aniso_) {
        gl::glTextureParameterf(albedo_arr_, GL_TEXTURE_MAX_ANISOTROPY, want_aniso);
        albedo_aniso_ = want_aniso;
    }

    if (direct_pvp_active_) {
        gl::glBindFramebuffer(GL_FRAMEBUFFER, last_target_fbo_);
        gl::glViewport(0, 0, static_cast<GLsizei>(win_w_), static_cast<GLsizei>(win_h_));
    } else {
        gl::glBindFramebuffer(GL_FRAMEBUFFER, hdr_fbo_);
        gl::glViewport(0, 0, static_cast<GLsizei>(hdr_w_), static_cast<GLsizei>(hdr_h_));
    }
    const float clear_depth = 0.0f;
    gl::glDepthMask(GL_TRUE);
    if (p.dimension != 0) {
        const float clear_col[4] = {sky_hor.x, sky_hor.y, sky_hor.z, 1.0f};
        gl::glClearBufferfv(GL_COLOR, 0, clear_col);
    }
    gl::glClearBufferfv(GL_DEPTH, 0, &clear_depth);

    gl::glEnable(GL_DEPTH_TEST);
    gl::glDepthFunc(GL_GEQUAL);
    gl::glDisable(GL_BLEND);
    gl::glEnable(GL_CULL_FACE);
    gl::glCullFace(GL_BACK);
    gl::glFrontFace(GL_CCW);

    if (first_draws_) {
        first_draws_();
        gl::glDepthFunc(GL_GEQUAL);
        gl::glDepthMask(GL_TRUE);
    }
    gl::glBindTextureUnit(0, albedo_arr_);
    gl::glBindTextureUnit(1, normal_arr_);
    gl::glBindTextureUnit(2, spec_arr_);
    gl::glBindTextureUnit(3, cloud_tex_);
    if (active_shadow_tex_) gl::glBindTextureUnit(4, active_shadow_tex_);

    // Per-frame lighting terms of the lean vertex shader, exposure included
    const float lean_exp = direct_exp_u > 0.0f ? direct_exp_u : 1.0f;
    const float cool = day_factor * 0.55f;
    const Vec3 lean_ground = ground_col * 1.05f;
    const Vec3 lean_sky{(sky_zen.x * 0.46f + sky_hor.x * 0.48f) * (1.0f - 0.08f * cool),
                        (sky_zen.y * 0.46f + sky_hor.y * 0.48f) * (1.0f - 0.04f * cool),
                        (sky_zen.z * 0.46f + sky_hor.z * 0.48f) * (1.0f + 0.08f * cool)};
    const Vec3 lean_span = lean_sky + lean_ground * -1.0f;
    const Vec3 amb_down = (lean_ground + lean_span * 0.25f) * lean_exp;
    const Vec3 amb_rise = lean_span * (0.75f * lean_exp);
    const Vec3 sun_light = sun_col * (1.28f * lean_exp);
    const Vec3 fog_color = sky_hor * lean_exp;
    const Vec3 fog_sun = (sun_col * 0.95f + sky_hor * -1.0f) * (0.28f * lean_exp);
    Mat4 shadow_bias = mat4_translate(0.5f, 0.5f, 0.0f);
    shadow_bias = mat4_mul(shadow_bias, mat4_scale(0.5f, 0.5f, 1.0f));
    const Mat4 shadow_mat = mat4_mul(shadow_bias, light_vp_);
    const float cloud_amt = (p.clouds_enabled && day_factor > 0.1f) ? 1.0f - p.wetness * 0.8f : 0.0f;

    auto bind_world_uniforms = [&](const WorldUniforms& u) {
        if (u.amb_down >= 0) {
            gl::glUniform3f(u.amb_down, amb_down.x, amb_down.y, amb_down.z);
            gl::glUniform3f(u.amb_rise, amb_rise.x, amb_rise.y, amb_rise.z);
            const float extra = min_light_ * min_light_ * 1.1f;  // the brightness setting
            gl::glUniform4f(u.amb_base, (0.014f + extra) * lean_exp, (0.018f + extra) * lean_exp, (0.028f + extra) * lean_exp, p.mood_id == 4 ? 0.035f : 0.09f);
            const float bl = torch_flicker * 3.1f * lean_exp;
            gl::glUniform3f(u.block_light, bl, bl * 0.56f, bl * 0.22f);
            gl::glUniform1f(u.glow, torch_flicker * 2.09f * lean_exp);
            gl::glUniform1f(u.block_day, 0.75f * day_factor);
            gl::glUniform3f(u.sun_light, sun_light.x, sun_light.y, sun_light.z);
            gl::glUniform3f(u.fog_color, fog_color.x, fog_color.y, fog_color.z);
            gl::glUniform3f(u.fog_sun, fog_sun.x, fog_sun.y, fog_sun.z);
            if (u.shadow_mat >= 0) gl::glUniformMatrix4fv(u.shadow_mat, 1, GL_FALSE, shadow_mat.m);
            if (u.cloud_amt >= 0) gl::glUniform1f(u.cloud_amt, cloud_amt);
            if (u.dyn_exp >= 0) gl::glUniform1f(u.dyn_exp, lean_exp);
        }
        gl::glUniformMatrix4fv(u.vp, 1, GL_FALSE, p.view_proj.m);
        if (u.light_vp >= 0) gl::glUniformMatrix4fv(u.light_vp, 1, GL_FALSE, light_vp_.m);
        gl::glUniform3f(u.eye, p.eye.x, p.eye.y, p.eye.z);
        gl::glUniform3f(u.sun_dir, sun_dir.x, sun_dir.y, sun_dir.z);
        gl::glUniform3f(u.sun_col, sun_col.x, sun_col.y, sun_col.z);
        gl::glUniform3f(u.sky_zen, sky_zen.x, sky_zen.y, sky_zen.z);
        gl::glUniform3f(u.sky_hor, sky_hor.x, sky_hor.y, sky_hor.z);
        gl::glUniform3f(u.ground_col, ground_col.x, ground_col.y, ground_col.z);
        if (u.time >= 0) gl::glUniform1f(u.time, p.time_sec);
        gl::glUniform2f(u.fog_params, fog_inv, fog_bias);
        gl::glUniform1f(u.torch_flicker, torch_flicker);
        if (u.shadow_en >= 0) gl::glUniform1f(u.shadow_en, shadows_active ? 1.0f : 0.0f);
        if (u.wetness >= 0) gl::glUniform1f(u.wetness, p.wetness);
        if (u.underwater >= 0) gl::glUniform1f(u.underwater, p.underwater ? 1.0f : 0.0f);
        if (u.in_lava >= 0) gl::glUniform1f(u.in_lava, p.in_lava ? 1.0f : 0.0f);
        if (u.fog_en >= 0) gl::glUniform1f(u.fog_en, p.fog_enabled ? 1.0f : 0.0f);
        if (u.chunk_fade >= 0) gl::glUniform1f(u.chunk_fade, 1.0f);
        if (u.dyn_count >= 0) gl::glUniform1i(u.dyn_count, last_light_.dyn_light_count);
        if (u.dyn_vtx_start >= 0) gl::glUniform1i(u.dyn_vtx_start, 4);
        if (u.dyn_pos_r >= 0 && last_light_.dyn_light_count > 0) gl::glUniform4fv(u.dyn_pos_r, 4, dyn_pr);
        if (u.dyn_col >= 0 && last_light_.dyn_light_count > 0) gl::glUniform4fv(u.dyn_col, 4, dyn_c);
        if (u.anim_count >= 0) gl::glUniform1i(u.anim_count, n_anim_);
        if (u.anim_remap >= 0 && n_anim_ > 0) gl::glUniform2iv(u.anim_remap, n_anim_, anim_remap_);
        if (u.wind_vec >= 0) gl::glUniform2f(u.wind_vec, p.wind_x, p.wind_z);
        if (u.player_pos >= 0) gl::glUniform3f(u.player_pos, p.player_pos.x, p.player_pos.y, p.player_pos.z);
        if (u.season_tint >= 0) gl::glUniform3f(u.season_tint, p.season_tint.x, p.season_tint.y, p.season_tint.z);
        if (u.pbr_strength >= 0) gl::glUniform1f(u.pbr_strength, p.pbr_maps ? p.pbr_strength : 0.0f);
        if (u.mood_id >= 0) gl::glUniform1i(u.mood_id, p.mood_id);
        if (u.direct_exp >= 0) gl::glUniform1f(u.direct_exp, direct_exp_u);
        if (u.clouds_en >= 0) gl::glUniform1f(u.clouds_en, p.clouds_enabled ? 1.0f : 0.0f);
        if (u.day_factor >= 0) gl::glUniform1f(u.day_factor, day_factor);
    };

    // BFS portal occlusion culling + spherical cylinder culling (ported from SlipperSteve WorldRenderer!)
    const bool use_sphere = p.spherical_culling && p.render_dist_blocks > 8.0f;
    const float max_hr = p.render_dist_blocks + 16.0f;
    const float max_hr2 = max_hr * max_hr;
    const float max_vd = max_hr;

    vis_secs_.clear();
    vis_secs_.reserve(sections_.size());
    bool used_bfs = false;
    if (p.occlusion_culling && !section_map_.empty()) {
        const SectionKey cam_key{
            static_cast<int32_t>(std::floor(p.eye.x)) >> 4,
            static_cast<int32_t>(std::floor(p.eye.y)) >> 4,
            static_cast<int32_t>(std::floor(p.eye.z)) >> 4};
        auto it = section_map_.find(cam_key);
        if (it != section_map_.end()) {
            used_bfs = true;
            if (bfs_visited_.size() < sections_.size()) bfs_visited_.resize(sections_.size(), 0u);
            std::memset(bfs_visited_.data(), 0, sections_.size());
            bfs_queue_.clear();
            const uint32_t start_idx = it->second;
            bfs_visited_[start_idx] = 1u;
            bfs_queue_.push_back({start_idx, 0xFFu, 0u});
            size_t qh = 0;
            while (qh < bfs_queue_.size()) {
                const BfsNode cur = bfs_queue_[qh++];
                const TexturedSectionMesh& sm = sections_[cur.idx];
                if (sm.alive && !sm.is_air_only &&
                    last_frustum_.aabb_center_extent_visible(sm.bx, sm.by, sm.bz, sm.ex, sm.ey, sm.ez)) {
                    vis_secs_.push_back(cur.idx);
                }
                for (uint8_t d = 0; d < 6u; ++d) {
                    if ((cur.forbid_mask & (1u << d)) != 0u) continue;
                    if (cur.enter_face != 0xFFu && ((sm.vis_mask >> (cur.enter_face * 6u + d)) & 1ULL) == 0ULL) continue;
                    const int32_t nb_i = sm.neighbors[d];
                    if (nb_i < 0) continue;
                    const uint32_t nb = static_cast<uint32_t>(nb_i);
                    if (bfs_visited_[nb]) continue;
                    const TexturedSectionMesh& ns = sections_[nb];
                    if (!ns.alive) continue;
                    if (use_sphere) {
                        const float hdx = ns.bx - p.eye.x, hdz = ns.bz - p.eye.z;
                        if (hdx * hdx + hdz * hdz > max_hr2 || std::fabs(ns.by - p.eye.y) > max_vd) continue;
                    }
                    if (!last_frustum_.aabb_center_extent_visible(ns.bx, ns.by, ns.bz, ns.ex, ns.ey, ns.ez)) continue;
                    bfs_visited_[nb] = 1u;
                    const uint8_t opp = d ^ 1u;
                    bfs_queue_.push_back({nb, opp, static_cast<uint8_t>(cur.forbid_mask | (1u << opp))});
                }
            }
        }
    }
    if (!used_bfs) {
        for (uint32_t i = 0; i < static_cast<uint32_t>(sections_.size()); ++i) {
            const TexturedSectionMesh& sm = sections_[i];
            if (!sm.alive || sm.is_air_only) continue;
            if (use_sphere) {
                const float hdx = sm.bx - p.eye.x, hdz = sm.bz - p.eye.z;
                if (hdx * hdx + hdz * hdz > max_hr2 || std::fabs(sm.by - p.eye.y) > max_vd) continue;
            }
            if (last_frustum_.aabb_center_extent_visible(sm.bx, sm.by, sm.bz, sm.ex, sm.ey, sm.ez)) {
                vis_secs_.push_back(i);
            }
        }
    }

    // O(N) 64-bucket front-to-back counting sort maximizes Intel HiZ Early-Z rejection!
    if (vis_secs_.size() > 1u) {
        const float max_d2 = std::max(64.0f, (p.render_dist_blocks + 32.0f) * (p.render_dist_blocks + 32.0f));
        const float inv_max_d2 = 63.0f / max_d2;
        uint32_t counts[64]{};
        for (uint32_t idx : vis_secs_) {
            const TexturedSectionMesh& sm = sections_[idx];
            const float dx = sm.bx - p.eye.x, dy = sm.by - p.eye.y, dz = sm.bz - p.eye.z;
            const int b = std::clamp(static_cast<int>((dx * dx + dy * dy + dz * dz) * inv_max_d2), 0, 63);
            ++counts[b];
        }
        uint32_t offs[64]{};
        uint32_t sum = 0;
        for (int b = 0; b < 64; ++b) { offs[b] = sum; sum += counts[b]; }
        vis_sort_tmp_.resize(vis_secs_.size());
        for (uint32_t idx : vis_secs_) {
            const TexturedSectionMesh& sm = sections_[idx];
            const float dx = sm.bx - p.eye.x, dy = sm.by - p.eye.y, dz = sm.bz - p.eye.z;
            const int b = std::clamp(static_cast<int>((dx * dx + dy * dy + dz * dz) * inv_max_d2), 0, 63);
            vis_sort_tmp_[offs[b]++] = idx;
        }
        vis_secs_.swap(vis_sort_tmp_);
    }

    auto sec_hits_dyn_light = [&](const TexturedSectionMesh& sm, int max_lights) -> bool {
        const int lim = std::min(last_light_.dyn_light_count, max_lights);
        if (lim <= 0) return false;
        for (int i = 0; i < lim; ++i) {
            const DynamicLight& dl = p.dyn_lights[i];
            const float cx = std::clamp(dl.pos.x, static_cast<float>(sm.ox), static_cast<float>(sm.ox + 16));
            const float cy = std::clamp(dl.pos.y, static_cast<float>(sm.oy), static_cast<float>(sm.oy + 16));
            const float cz = std::clamp(dl.pos.z, static_cast<float>(sm.oz), static_cast<float>(sm.oz + 16));
            const float dx = dl.pos.x - cx, dy = dl.pos.y - cy, dz = dl.pos.z - cz;
            if (dx * dx + dy * dy + dz * dz <= dl.radius * dl.radius) return true;
        }
        return false;
    };

    occ_split_visible(p, !(p.wetness > 0.01f || p.underwater || p.in_lava));

    const uint32_t slot_end = (mdi_slot_ + 1u) * kMaxMdiCmds;
    auto push_op_cmds = [&](const TexturedSectionMesh& sm, uint64_t& q_acc) {
        const bool vis_f[7] = {
            p.eye.x > sm.op_plane[0], p.eye.y > sm.op_plane[1], p.eye.z > sm.op_plane[2],
            p.eye.x < sm.op_plane[3], p.eye.y < sm.op_plane[4], p.eye.z < sm.op_plane[5],
            true,
        };
        uint32_t run_first = 0, run_cnt = 0;
        for (int b = 0; b < 7; ++b) {
            if (!vis_f[b] || sm.op_count[b] == 0u) continue;
            if (run_cnt > 0u && run_first + run_cnt == sm.op_first[b]) {
                run_cnt += sm.op_count[b];
            } else {
                if (run_cnt > 0u && mdi_cursor_ < slot_end) {
                    mdi_ptr_[mdi_cursor_++] = {4u, run_cnt, 0u, run_first};
                    q_acc += run_cnt;
                }
                run_first = sm.op_first[b];
                run_cnt = sm.op_count[b];
            }
        }
        if (run_cnt > 0u && mdi_cursor_ < slot_end) {
            mdi_ptr_[mdi_cursor_++] = {4u, run_cnt, 0u, run_first};
            q_acc += run_cnt;
        }
    };

    gl::glBindVertexArray(quad_vao_);
    if (mdi_vbo_) gl::glBindBuffer(GL_DRAW_INDIRECT_BUFFER, mdi_vbo_);

    if (op_vbo_ && op_count_ > 0u && mdi_ptr_) {
        const bool global_op_fx = (p.wetness > 0.01f || p.underwater || p.in_lava);
        const bool pvp_lean = !shadows_active && op_pvp_prog_ != 0u;
        const uint32_t lean_prog = pvp_lean
            ? (direct_pvp_active_ && op_pvp_direct_prog_ ? op_pvp_direct_prog_ : op_pvp_prog_)
            : (direct_pvp_active_ && op_bal_direct_prog_ ? op_bal_direct_prog_ : op_bal_prog_);
        const WorldUniforms& lean_u = (lean_prog == op_pvp_direct_prog_) ? op_pvp_dir_u_
                                    : (lean_prog == op_pvp_prog_)        ? op_pvp_u_
                                    : (lean_prog == op_bal_direct_prog_) ? op_bal_dir_u_
                                    : op_bal_u_;
        const bool use_bal_dyn = (!p.pbr_maps && !global_op_fx && op_bal_dyn_prog_ != 0u);
        const int px_dyn_cap = use_bal_dyn ? 1 : 4;
        op_fx_secs_.clear();
        op_pbr_secs_.clear();
        op_fade_secs_.clear();

        // 1 MDI call for all distant/non-PBR lean opaque sections!
        const uint32_t lean_start = mdi_cursor_;
        uint64_t lean_q = 0;
        for (uint32_t idx : vis_secs_) {
            TexturedSectionMesh& sm = sections_[idx];
            if (sm.spawn_sec > -1.0f) {
                const float fade = std::clamp((p.time_sec - sm.spawn_sec) / 0.35f, 0.0f, 1.0f);
                if (fade >= 1.0f) sm.spawn_sec = -10.0f;
                else { op_fade_secs_.push_back(idx); continue; }
            }
            if (global_op_fx || sec_hits_dyn_light(sm, px_dyn_cap)) {
                op_fx_secs_.push_back(idx);
                continue;
            }
            if (p.pbr_maps) {
                // The materials fade out at 9 blocks, so only sections that come closer than that need the expensive shader
                const float sdx = std::max(std::fabs(sm.bx - p.eye.x) - 8.0f, 0.0f), sdy = std::max(std::fabs(sm.by - p.eye.y) - 8.0f, 0.0f),
                            sdz = std::max(std::fabs(sm.bz - p.eye.z) - 8.0f, 0.0f);
                if (sdx * sdx + sdy * sdy + sdz * sdz <= 81.0f) {
                    op_pbr_secs_.push_back(idx);
                    continue;
                }
            }
            push_op_cmds(sm, lean_q);
        }
        const uint32_t lean_cnt = mdi_cursor_ - lean_start;
        // 1 MDI call ONLY for the sections within reach of the materials
        if (!op_pbr_secs_.empty()) {
            const uint32_t ps = mdi_cursor_;
            uint64_t pq = 0;
            for (uint32_t idx : op_pbr_secs_) push_op_cmds(sections_[idx], pq);
            const uint32_t pc = mdi_cursor_ - ps;
            if (pc > 0u) {
                const bool direct = direct_pvp_active_;
                gl::glUseProgram(op_pbr_prog_[direct]);
                bind_world_uniforms(op_pbr_u_[direct]);
                gl::glVertexArrayVertexBuffer(quad_vao_, 0, op_vbo_, 0, static_cast<GLsizei>(sizeof(TexturedQuad)));
                gl::glMultiDrawArraysIndirect(
                    GL_TRIANGLE_STRIP,
                    reinterpret_cast<const void*>(static_cast<uintptr_t>(ps) * sizeof(DrawArraysIndirectCommand)),
                    static_cast<GLsizei>(pc), 0);
                ++stats.draw_calls; stats.quads_drawn += pq;
            }
        }

        // 1 MDI call ONLY for opaque sections intersecting dynamic lights (or all if rain/underwater)!
        if (!op_fx_secs_.empty()) {
            const uint32_t fx_start = mdi_cursor_;
            uint64_t fx_q = 0;
            for (uint32_t idx : op_fx_secs_) push_op_cmds(sections_[idx], fx_q);
            const uint32_t fx_cnt = mdi_cursor_ - fx_start;
            if (fx_cnt > 0u) {
                uint32_t fx_prog = op_fx_prog_;
                const WorldUniforms* fx_u = &op_fx_u_;
                if (p.pbr_maps && !global_op_fx) {
                    const int v = 2 + (direct_pvp_active_ ? 1 : 0);
                    fx_prog = op_pbr_prog_[v];
                    fx_u = &op_pbr_u_[v];
                } else if (use_bal_dyn) {
                    if (pvp_lean && op_pvp_dyn_prog_) {
                        const bool d = direct_pvp_active_ && op_pvp_dyn_direct_prog_ != 0u;
                        fx_prog = d ? op_pvp_dyn_direct_prog_ : op_pvp_dyn_prog_;
                        fx_u = d ? &op_pvp_dyn_dir_u_ : &op_pvp_dyn_u_;
                    } else {
                        const bool d = direct_pvp_active_ && op_bal_dyn_direct_prog_ != 0u;
                        fx_prog = d ? op_bal_dyn_direct_prog_ : op_bal_dyn_prog_;
                        fx_u = d ? &op_bal_dyn_dir_u_ : &op_bal_dyn_u_;
                    }
                }
                gl::glUseProgram(fx_prog);
                bind_world_uniforms(*fx_u);
                if (use_bal_dyn && fx_u->dyn_vtx_start >= 0) gl::glUniform1i(fx_u->dyn_vtx_start, 1);
                gl::glVertexArrayVertexBuffer(quad_vao_, 0, op_vbo_, 0, static_cast<GLsizei>(sizeof(TexturedQuad)));
                gl::glMultiDrawArraysIndirect(
                    GL_TRIANGLE_STRIP,
                    reinterpret_cast<const void*>(static_cast<uintptr_t>(fx_start) * sizeof(DrawArraysIndirectCommand)),
                    static_cast<GLsizei>(fx_cnt), 0);
                ++stats.draw_calls; stats.quads_drawn += fx_q;
            }
        }

        // Last, because everything above is closer: what it covers is never shaded
        if (lean_cnt > 0u) {
            gl::glUseProgram(lean_prog);
            bind_world_uniforms(lean_u);
            if (!pvp_lean && lean_u.dyn_vtx_start >= 0) gl::glUniform1i(lean_u.dyn_vtx_start, 1);
            gl::glVertexArrayVertexBuffer(quad_vao_, 0, op_vbo_, 0, static_cast<GLsizei>(sizeof(TexturedQuad)));
            gl::glMultiDrawArraysIndirect(
                GL_TRIANGLE_STRIP,
                reinterpret_cast<const void*>(static_cast<uintptr_t>(lean_start) * sizeof(DrawArraysIndirectCommand)),
                static_cast<GLsizei>(lean_cnt), 0);
            ++stats.draw_calls; stats.quads_drawn += lean_q;
        }

        // Fallback loop only for briefly fading-in newly streamed sections (<0.35s)
        if (!op_fade_secs_.empty()) {
            gl::glUseProgram(lean_prog);
            const WorldUniforms& ou = lean_u;
            bind_world_uniforms(ou);
            gl::glVertexArrayVertexBuffer(quad_vao_, 0, op_vbo_, 0, static_cast<GLsizei>(sizeof(TexturedQuad)));
            for (uint32_t idx : op_fade_secs_) {
                const TexturedSectionMesh& sm = sections_[idx];
                const float fade = std::clamp((p.time_sec - sm.spawn_sec) / 0.35f, 0.0f, 1.0f);
                if (ou.chunk_fade >= 0) gl::glUniform1f(ou.chunk_fade, fade);
                const bool vis_f[7] = {
                    p.eye.x > sm.op_plane[0], p.eye.y > sm.op_plane[1], p.eye.z > sm.op_plane[2],
                    p.eye.x < sm.op_plane[3], p.eye.y < sm.op_plane[4], p.eye.z < sm.op_plane[5], true,
                };
                for (int b = 0; b < 7; ++b) {
                    if (!vis_f[b] || sm.op_count[b] == 0u) continue;
                    gl::glDrawArraysInstancedBaseInstance(GL_TRIANGLE_STRIP, 0, 4, static_cast<GLsizei>(sm.op_count[b]), sm.op_first[b]);
                    ++stats.draw_calls; stats.quads_drawn += sm.op_count[b];
                }
            }
        }

        occ_test_boxes(p);
        if (occ_draw_count_ > 0u) {
            gl::glUseProgram(lean_prog);
            bind_world_uniforms(lean_u);
            if (!pvp_lean && lean_u.dyn_vtx_start >= 0) gl::glUniform1i(lean_u.dyn_vtx_start, 1);
            occ_draw_hidden(op_vbo_, stats, [&](const TexturedSectionMesh& sm) { push_op_cmds(sm, stats.quads_hidden); });
        }
    } else {
        occ_draw_count_ = 0;
    }

    // Cutout passes: culled leaves/spawner (GL_CULL_FACE ON — halves overdraw!) + double-sided plants + <=20m flora
    if ((cuc_vbo_ && cuc_count_ > 0u) || (cu_vbo_ && cu_count_ > 0u) || (fl_vbo_ && fl_count_ > 0u)) {
        const bool cu_dir = direct_pvp_active_ && cu_direct_prog_ != 0u;
        const bool cu_nosh = !shadows_active && cu_pvp_prog_ != 0u;
        const uint32_t cp = cu_nosh ? (cu_dir && cu_pvp_direct_prog_ ? cu_pvp_direct_prog_ : cu_pvp_prog_)
                                    : (cu_dir ? cu_direct_prog_ : cu_prog_);
        const WorldUniforms& cuu = cu_nosh ? (cp == cu_pvp_direct_prog_ ? cu_pvp_dir_u_ : cu_pvp_u_)
                                           : (cu_dir ? cu_dir_u_ : cu_u_);
        gl::glUseProgram(cp);
        bind_world_uniforms(cuu);
        if (cuc_vbo_ && cuc_count_ > 0u && mdi_ptr_) {
            gl::glEnable(GL_CULL_FACE);
            gl::glCullFace(GL_BACK);
            const uint32_t cs = mdi_cursor_;
            uint64_t cq = 0;
            for (uint32_t idx : vis_secs_) {
                const TexturedSectionMesh& sm = sections_[idx];
                if (sm.cuc_count == 0u || mdi_cursor_ >= slot_end) continue;
                mdi_ptr_[mdi_cursor_++] = {4u, sm.cuc_count, 0u, sm.cuc_first};
                cq += sm.cuc_count;
            }
            const uint32_t cc = mdi_cursor_ - cs;
            if (cc > 0u) {
                gl::glVertexArrayVertexBuffer(quad_vao_, 0, cuc_vbo_, 0, static_cast<GLsizei>(sizeof(TexturedQuad)));
                gl::glMultiDrawArraysIndirect(
                    GL_TRIANGLE_STRIP,
                    reinterpret_cast<const void*>(static_cast<uintptr_t>(cs) * sizeof(DrawArraysIndirectCommand)),
                    static_cast<GLsizei>(cc), 0);
                ++stats.draw_calls; stats.quads_drawn += cq;
            }
            occ_draw_hidden(cuc_vbo_, stats, [&](const TexturedSectionMesh& sm) {
                if (sm.cuc_count > 0u && mdi_cursor_ < slot_end) mdi_ptr_[mdi_cursor_++] = {4u, sm.cuc_count, 0u, sm.cuc_first};
            });
        }
        gl::glDisable(GL_CULL_FACE);
        if (cu_vbo_ && cu_count_ > 0u && mdi_ptr_) {
            const uint32_t cs = mdi_cursor_;
            uint64_t cq = 0;
            for (uint32_t idx : vis_secs_) {
                const TexturedSectionMesh& sm = sections_[idx];
                if (sm.cu_count == 0u || mdi_cursor_ >= slot_end) continue;
                mdi_ptr_[mdi_cursor_++] = {4u, sm.cu_count, 0u, sm.cu_first};
                cq += sm.cu_count;
            }
            const uint32_t cc = mdi_cursor_ - cs;
            if (cc > 0u) {
                gl::glVertexArrayVertexBuffer(quad_vao_, 0, cu_vbo_, 0, static_cast<GLsizei>(sizeof(TexturedQuad)));
                gl::glMultiDrawArraysIndirect(
                    GL_TRIANGLE_STRIP,
                    reinterpret_cast<const void*>(static_cast<uintptr_t>(cs) * sizeof(DrawArraysIndirectCommand)),
                    static_cast<GLsizei>(cc), 0);
                ++stats.draw_calls; stats.quads_drawn += cq;
            }
            occ_draw_hidden(cu_vbo_, stats, [&](const TexturedSectionMesh& sm) {
                if (sm.cu_count > 0u && mdi_cursor_ < slot_end) mdi_ptr_[mdi_cursor_++] = {4u, sm.cu_count, 0u, sm.cu_first};
            });
        }
        if (fl_vbo_ && fl_count_ > 0u && mdi_ptr_) {
            const uint32_t cs = mdi_cursor_;
            uint64_t cq = 0;
            for (uint32_t idx : vis_secs_) {
                const TexturedSectionMesh& sm = sections_[idx];
                if (sm.fl_count == 0u || mdi_cursor_ >= slot_end) continue;
                const float dx = sm.bx - p.eye.x, dy = sm.by - p.eye.y, dz = sm.bz - p.eye.z;
                if (dx * dx + dy * dy + dz * dz > 400.0f) continue;  // 20m flora cutoff
                mdi_ptr_[mdi_cursor_++] = {4u, sm.fl_count, 0u, sm.fl_first};
                cq += sm.fl_count;
            }
            const uint32_t cc = mdi_cursor_ - cs;
            if (cc > 0u) {
                gl::glVertexArrayVertexBuffer(quad_vao_, 0, fl_vbo_, 0, static_cast<GLsizei>(sizeof(TexturedQuad)));
                gl::glMultiDrawArraysIndirect(
                    GL_TRIANGLE_STRIP,
                    reinterpret_cast<const void*>(static_cast<uintptr_t>(cs) * sizeof(DrawArraysIndirectCommand)),
                    static_cast<GLsizei>(cc), 0);
                ++stats.draw_calls; stats.quads_drawn += cq;
            }
        }
    }

    // View rays from the rotation alone. The camera's position must not play a role: unprojecting a point near the eye and
    // subtracting the eye again shook the sky with every step, and would do so far away from the middle of the map, too.
    const float* vm = p.view_proj.m;
    const Vec3 row_x{vm[0], vm[4], vm[8]}, row_y{vm[1], vm[5], vm[9]}, row_w{vm[3], vm[7], vm[11]};
    const Vec3 ray_x = vcross(row_y, row_w), ray_y = vcross(row_w, row_x), ray_z = vcross(row_x, row_y);
    if (const float det = vdot(row_x, ray_x); std::fabs(det) > 1e-9f) {
        Mat4 inv_vp{};
        const Vec3 cols[4] = {ray_x, ray_y, {0.0f, 0.0f, 0.0f}, ray_z};
        for (int c = 0; c < 4; ++c) {
            inv_vp.m[c * 4 + 0] = cols[c].x / det;
            inv_vp.m[c * 4 + 1] = cols[c].y / det;
            inv_vp.m[c * 4 + 2] = cols[c].z / det;
        }
        inv_vp.m[15] = 1.0f;
        gl::glDepthMask(GL_FALSE);
        gl::glDisable(GL_CULL_FACE);
        if (sky_bake_valid_ && sky_bake_tex_ && sky_sample_prog_) {
            gl::glBindTextureUnit(3, sky_bake_tex_);
            const bool use_dir = direct_pvp_active_ && sky_sample_direct_prog_ != 0u;
            const uint32_t sp = use_dir ? sky_sample_direct_prog_ : sky_sample_prog_;
            const SkySampleLocs& su = use_dir ? ss_dir_u_ : ss_u_;
            gl::glUseProgram(sp);
            gl::glUniformMatrix4fv(su.inv_vp, 1, GL_FALSE, inv_vp.m);
            gl::glUniform3f(su.eye, 0.0f, 0.0f, 0.0f);
            gl::glUniform3f(su.sun_dir, sun_dir.x, sun_dir.y, sun_dir.z);
            if (su.moon_right >= 0) {
                const Vec3 m_dir{-sun_dir.x, -sun_dir.y, -sun_dir.z};
                const Vec3 mr = normalize(vcross({0.0f, 1.0f, 0.0f}, m_dir) + Vec3{1e-4f, 0.0f, 0.0f});
                gl::glUniform3f(su.moon_right, mr.x, mr.y, mr.z);
            }
            gl::glUniform1f(su.time, p.time_sec);
            gl::glUniform1f(su.tod, p.time_of_day);
            gl::glUniform1f(su.day, day_factor);
            const float sun_clear = (p.dimension == 0 && !p.underwater && !p.in_lava) ? (1.0f - p.wetness * 0.90f) : 0.0f;
            gl::glUniform1f(su.sun_clear, sun_clear);
            if (su.direct_exp >= 0) gl::glUniform1f(su.direct_exp, direct_exp_u);
        } else {
            gl::glBindTextureUnit(3, cloud_tex_);
            gl::glUseProgram(sky_prog_);
            gl::glUniformMatrix4fv(s_u_inv_vp_, 1, GL_FALSE, inv_vp.m);
            gl::glUniform3f(s_u_eye_, 0.0f, 0.0f, 0.0f);
            gl::glUniform3f(s_u_sun_dir_, sun_dir.x, sun_dir.y, sun_dir.z);
            if (s_u_moon_right_ >= 0) {
                const Vec3 m_dir{-sun_dir.x, -sun_dir.y, -sun_dir.z};
                const Vec3 mr = normalize(vcross({0.0f, 1.0f, 0.0f}, m_dir) + Vec3{1e-4f, 0.0f, 0.0f});
                gl::glUniform3f(s_u_moon_right_, mr.x, mr.y, mr.z);
            }
            gl::glUniform3f(s_u_zen_, sky_zen.x, sky_zen.y, sky_zen.z);
            gl::glUniform3f(s_u_hor_, sky_hor.x, sky_hor.y, sky_hor.z);
            gl::glUniform1f(s_u_time_, p.time_sec);
            gl::glUniform1f(s_u_tod_, p.time_of_day);
            gl::glUniform1f(s_u_day_, day_factor);
            gl::glUniform1f(s_u_clouds_, p.clouds_enabled ? 1.0f : 0.0f);
            if (s_u_wetness_ >= 0) gl::glUniform1f(s_u_wetness_, p.wetness);
            gl::glUniform1i(s_u_dim_, p.dimension);
            gl::glUniform1f(s_u_underwater_, p.underwater ? 1.0f : 0.0f);
            if (s_u_in_lava_ >= 0) gl::glUniform1f(s_u_in_lava_, p.in_lava ? 1.0f : 0.0f);
            if (s_u_direct_exp_ >= 0) gl::glUniform1f(s_u_direct_exp_, direct_exp_u);
        }
        gl::glBindVertexArray(dummy_vao_);
        gl::glDrawArraysInstanced(GL_TRIANGLES, 0, 3, 1);
        ++stats.draw_calls;
    }

    gl::glDepthMask(GL_TRUE);
    gl::glEnable(GL_CULL_FACE);
    stats.visible_sections = static_cast<uint32_t>(vis_secs_.size());
    stats.cpu_submit_ns = now_ns() - t0;
    return stats;
}

void TexturedWorldRenderer::draw_translucent_pass(const TexturedFrameParams& p,
                                                  TexturedRenderStats& stats) {
    const uint64_t t0 = now_ns();
    const Vec3 sun_dir = last_light_.sun_dir, sun_col = last_light_.sun_col;
    const Vec3 sky_zen = last_light_.sky_zen, sky_hor = last_light_.sky_hor, ground_col = last_light_.ground_col;
    const float fog_inv = last_light_.fog_inv, fog_bias = last_light_.fog_bias, torch_flicker = last_light_.torch_flicker;

    // 4. Translucent pass: vertex-interpolated Beer-Lambert water + foam + waterfall + glass (1 MDI draw!)
    gl::glBindFramebuffer(GL_FRAMEBUFFER, direct_pvp_active_ ? last_target_fbo_ : hdr_fbo_);
    if (tr_vbo_ && tr_count_ > 0u && mdi_ptr_) {
        gl::glEnable(GL_BLEND);
        gl::glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        gl::glDepthMask(GL_FALSE);
        gl::glEnable(GL_CULL_FACE);
        gl::glCullFace(GL_BACK);
        gl::glBindTextureUnit(0, albedo_arr_);
        gl::glBindTextureUnit(3, wave_tex_);
        const bool tr_dir = direct_pvp_active_ && tr_direct_prog_ != 0u;
        const WorldUniforms& tu = tr_dir ? tr_dir_u_ : tr_u_;
        const int32_t tu_wave_cs = tr_dir ? tr_dir_u_wave_cs_ : tr_u_wave_cs_;
        gl::glUseProgram(tr_dir ? tr_direct_prog_ : tr_prog_);
        gl::glUniformMatrix4fv(tu.vp, 1, GL_FALSE, p.view_proj.m);
        gl::glUniform3f(tu.eye, p.eye.x, p.eye.y, p.eye.z);
        gl::glUniform3f(tu.sun_dir, sun_dir.x, sun_dir.y, sun_dir.z);
        gl::glUniform3f(tu.sun_col, sun_col.x, sun_col.y, sun_col.z);
        gl::glUniform3f(tu.sky_zen, sky_zen.x, sky_zen.y, sky_zen.z);
        gl::glUniform3f(tu.sky_hor, sky_hor.x, sky_hor.y, sky_hor.z);
        gl::glUniform3f(tu.ground_col, ground_col.x, ground_col.y, ground_col.z);
        gl::glUniform1f(tu.time, p.time_sec);
        if (tu_wave_cs >= 0) {
            gl::glUniform2f(tu_wave_cs, std::cos(p.time_sec * 0.65f), std::sin(p.time_sec * 0.65f));
        }
        gl::glUniform2f(tu.fog_params, fog_inv, fog_bias);
        gl::glUniform1f(tu.torch_flicker, torch_flicker);
        if (tu.direct_exp >= 0) gl::glUniform1f(tu.direct_exp, direct_pvp_active_ ? direct_exposure_ : 0.0f);
        if (tu.anim_count >= 0) {
            gl::glUniform1i(tu.anim_count, n_anim_);
            if (n_anim_ > 0) gl::glUniform2iv(tu.anim_remap, n_anim_, anim_remap_);
        }
        const uint32_t slot_end = (mdi_slot_ + 1u) * kMaxMdiCmds;
        const uint32_t ts = mdi_cursor_;
        uint64_t tq = 0;
        for (uint32_t idx : vis_secs_) {
            const TexturedSectionMesh& sm = sections_[idx];
            if (sm.tr_count == 0u || mdi_cursor_ >= slot_end) continue;
            mdi_ptr_[mdi_cursor_++] = {4u, sm.tr_count, 0u, sm.tr_first};
            tq += sm.tr_count;
        }
        const uint32_t tc = mdi_cursor_ - ts;
        if (tc > 0u) {
            gl::glBindVertexArray(quad_vao_);
            gl::glBindBuffer(GL_DRAW_INDIRECT_BUFFER, mdi_vbo_);
            gl::glVertexArrayVertexBuffer(quad_vao_, 0, tr_vbo_, 0, static_cast<GLsizei>(sizeof(TexturedQuad)));
            gl::glMultiDrawArraysIndirect(
                GL_TRIANGLE_STRIP,
                reinterpret_cast<const void*>(static_cast<uintptr_t>(ts) * sizeof(DrawArraysIndirectCommand)),
                static_cast<GLsizei>(tc), 0);
            ++stats.draw_calls; stats.quads_drawn += tq;
        }
        if (occ_draw_count_ > 0u) {
            gl::glBindVertexArray(quad_vao_);
            gl::glBindBuffer(GL_DRAW_INDIRECT_BUFFER, mdi_vbo_);
            occ_draw_hidden(tr_vbo_, stats, [&](const TexturedSectionMesh& sm) {
                if (sm.tr_count > 0u && mdi_cursor_ < slot_end) mdi_ptr_[mdi_cursor_++] = {4u, sm.tr_count, 0u, sm.tr_first};
            });
        }
        gl::glDisable(GL_BLEND);
        gl::glDepthMask(GL_TRUE);
    }
    draw_block_overlays(p, stats);
    stats.cpu_submit_ns += (now_ns() - t0);
}

void TexturedWorldRenderer::set_min_light(float brightness) {
    if (brightness == min_light_) return;
    min_light_ = brightness;
    const float add = brightness * brightness * 1.1f;
    for (uint32_t prog : {op_fx_prog_, op_bal_prog_, op_bal_direct_prog_, op_bal_dyn_prog_, op_bal_dyn_direct_prog_, op_pvp_prog_, op_pvp_direct_prog_,
                          op_pvp_dyn_prog_, op_pvp_dyn_direct_prog_, cu_prog_, cu_direct_prog_, cu_pvp_prog_, cu_pvp_direct_prog_, tr_prog_, tr_direct_prog_}) {
        if (!prog || gl::glGetUniformLocation(prog, "uMinLight") < 0) continue;
        gl::glUseProgram(prog);
        gl::glUniform3f(30, 0.014f + add, 0.018f + add, 0.028f + add);
    }
}

void TexturedWorldRenderer::upload_destroy_stages(const std::vector<uint8_t>& rgba, uint32_t res) {
    if (res == 0u || rgba.size() != static_cast<size_t>(res) * res * 40u) return;
    if (crack_tex_) gl::glDeleteTextures(1, &crack_tex_);
    gl::glCreateTextures(GL_TEXTURE_2D_ARRAY, 1, &crack_tex_);
    gl::glTextureStorage3D(crack_tex_, 1, GL_RGBA8, static_cast<GLsizei>(res), static_cast<GLsizei>(res), 10);
    gl::glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    gl::glTextureSubImage3D(crack_tex_, 0, 0, 0, 0, static_cast<GLsizei>(res), static_cast<GLsizei>(res), 10,
                            GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    gl::glTextureParameteri(crack_tex_, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    gl::glTextureParameteri(crack_tex_, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    gl::glTextureParameteri(crack_tex_, GL_TEXTURE_WRAP_S, GL_REPEAT);
    gl::glTextureParameteri(crack_tex_, GL_TEXTURE_WRAP_T, GL_REPEAT);
}

void TexturedWorldRenderer::draw_block_overlays(const TexturedFrameParams& p, TexturedRenderStats& stats) {
    const bool crack = crack_prog_ && crack_tex_ && crack_progress_ > 0.0f && !crack_shape_.empty();
    const bool outline = outline_prog_ && outline_active_ && (outline_style_.line_alpha > 0.0f || outline_style_.fill_alpha > 0.0f);
    if (!crack && !outline && other_cracks_.empty()) return;

    gl::glEnable(GL_DEPTH_TEST);
    gl::glDepthFunc(GL_GEQUAL);
    gl::glDepthMask(GL_FALSE);
    gl::glEnable(GL_BLEND);
    gl::glBindVertexArray(dummy_vao_);
    if (crack || (!other_cracks_.empty() && crack_prog_ && crack_tex_)) {
        // RenderGlobal.preRenderDamagedBlocks: result = 2 * overlay * block
        gl::glBlendFunc(GL_DST_COLOR, GL_SRC_COLOR);
        gl::glEnable(GL_CULL_FACE);
        gl::glCullFace(GL_BACK);
        gl::glBindTextureUnit(0, crack_tex_);
        gl::glUseProgram(crack_prog_);
        gl::glUniformMatrix4fv(crack_u_vp_, 1, GL_FALSE, p.view_proj.m);
        auto draw_shape = [&](const SmallBoxList& shape, int stage) {
            gl::glUniform1f(crack_u_stage_, static_cast<float>(std::clamp(stage, 0, 9)));
            for (const AABB& b : shape) {
                gl::glUniform3f(crack_u_lo_, static_cast<float>(b.min_x), static_cast<float>(b.min_y), static_cast<float>(b.min_z));
                gl::glUniform3f(crack_u_hi_, static_cast<float>(b.max_x), static_cast<float>(b.max_y), static_cast<float>(b.max_z));
                gl::glDrawArrays(GL_TRIANGLES, 0, 36);
                ++stats.draw_calls;
            }
        };
        if (crack) draw_shape(crack_shape_, static_cast<int>(crack_progress_ * 10.0f) - 1);
        for (const auto& [shape, stage] : other_cracks_) draw_shape(shape, stage);
    }
    if (outline) {
        constexpr double kGrow = 0.0020000000949949026;
        gl::glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        gl::glLineWidth(outline_style_.width);
        gl::glUseProgram(outline_prog_);
        gl::glUniformMatrix4fv(outline_u_vp_, 1, GL_FALSE, p.view_proj.m);
        const AABB& b = outline_box_;
        gl::glUniform3f(outline_u_lo_, static_cast<float>(b.min_x - kGrow), static_cast<float>(b.min_y - kGrow), static_cast<float>(b.min_z - kGrow));
        gl::glUniform3f(outline_u_hi_, static_cast<float>(b.max_x + kGrow), static_cast<float>(b.max_y + kGrow), static_cast<float>(b.max_z + kGrow));
        const Vec3 c = outline_style_.color;
        if (outline_style_.line_alpha > 0.0f) {
            gl::glUniform4f(outline_u_color_, c.x, c.y, c.z, outline_style_.line_alpha);
            gl::glDrawArrays(GL_LINES, 0, 24);
            ++stats.draw_calls;
        }
        if (outline_style_.fill_alpha > 0.0f) {
            gl::glUniform4f(outline_u_color_, c.x, c.y, c.z, outline_style_.fill_alpha);
            gl::glEnable(GL_CULL_FACE);
            gl::glCullFace(GL_BACK);
            gl::glDrawArrays(GL_TRIANGLES, 24, 36);
            ++stats.draw_calls;
        }
    }
    gl::glDisable(GL_BLEND);
    gl::glDepthMask(GL_TRUE);
}

void TexturedWorldRenderer::resolve_hdr(const TexturedFrameParams& p,
                                        TexturedRenderStats& stats,
                                        uint32_t target_fbo) {
    const uint64_t t0 = now_ns();
    trail_applied_ = false;
    if (direct_pvp_active_) {
        gl::glBindFramebuffer(GL_FRAMEBUFFER, target_fbo);
        gl::glViewport(0, 0, static_cast<GLsizei>(win_w_), static_cast<GLsizei>(win_h_));
        if (query_active_) {
            gl::glEndQuery(GL_TIME_ELAPSED);
            query_active_ = false;
            query_pending_ = true;
        }
        ++frame_idx_;
        stats.cpu_submit_ns += (now_ns() - t0);
        return;
    }

    // 5. Quarter-res 2-pass Kawase bloom (~0.35 ms) -> HDR resolve + mood + RCAS + optional FXAA
    gl::glDisable(GL_DEPTH_TEST);
    gl::glDisable(GL_CULL_FACE);
    const float inv_w = 1.0f / static_cast<float>(hdr_w_);
    const float inv_h = 1.0f / static_cast<float>(hdr_h_);
    const bool use_bloom = p.bloom_enabled && bloom_fbo_a_ && bloom_fbo_b_ && bloom_ext_prog_ && bloom_blur_prog_;
    gl::glBindVertexArray(dummy_vao_);
    if (use_bloom) {
        gl::glBindFramebuffer(GL_FRAMEBUFFER, bloom_fbo_a_);
        gl::glViewport(0, 0, static_cast<GLsizei>(bloom_w_), static_cast<GLsizei>(bloom_h_));
        gl::glBindTextureUnit(0, hdr_color_tex_);
        gl::glUseProgram(bloom_ext_prog_);
        if (bl_ext_inv_hdr_ >= 0) gl::glUniform2f(bl_ext_inv_hdr_, inv_w, inv_h);
        gl::glDrawArrays(GL_TRIANGLES, 0, 3);

        gl::glBindFramebuffer(GL_FRAMEBUFFER, bloom_fbo_b_);
        gl::glBindTextureUnit(0, bloom_tex_a_);
        gl::glUseProgram(bloom_blur_prog_);
        if (bl_blur_inv_bloom_ >= 0) gl::glUniform2f(bl_blur_inv_bloom_, 1.0f / static_cast<float>(bloom_w_), 1.0f / static_cast<float>(bloom_h_));
        gl::glDrawArrays(GL_TRIANGLES, 0, 3);

        const GLenum bl_att = GL_COLOR_ATTACHMENT0;
        if (gl::glInvalidateNamedFramebufferData) gl::glInvalidateNamedFramebufferData(bloom_fbo_a_, 1, &bl_att);
        stats.draw_calls += 2;
    }

    gl::glBindFramebuffer(GL_FRAMEBUFFER, target_fbo);
    gl::glViewport(0, 0, static_cast<GLsizei>(win_w_), static_cast<GLsizei>(win_h_));
    gl::glBindTextureUnit(0, hdr_color_tex_);
    gl::glBindTextureUnit(1, hdr_depth_tex_);
    if (use_bloom) gl::glBindTextureUnit(2, bloom_tex_b_);
    const float exposure = std::clamp(adapted_exposure_, 0.65f, 1.38f);
    const float rcas = p.rcas_sharpen ? std::clamp(p.rcas_strength, 0.0f, 1.0f) : 0.0f;
    const float bloom_k = use_bloom ? 0.14f : 0.0f;

    // Project sun/moon for Luxium anamorphic lens flare (depth-occluded against Reversed-Z hdr_depth_tex_)
    float sun_sx = 0.5f, sun_sy = 0.5f, sun_fade = 0.0f, sun_moon = 0.0f;
    if (p.dimension == 0 && !p.underwater && !p.in_lava && p.bloom_enabled) {
        const bool is_moon = (last_light_.day_factor <= 0.1f);
        const Vec3 dir = is_moon ? Vec3{-last_light_.sun_dir.x, -last_light_.sun_dir.y, -last_light_.sun_dir.z} : last_light_.sun_dir;
        const Vec3 tp{p.eye.x + dir.x * 100.0f, p.eye.y + dir.y * 100.0f, p.eye.z + dir.z * 100.0f};
        const float* m = p.view_proj.m;
        const float cx = m[0]*tp.x + m[4]*tp.y + m[8]*tp.z + m[12];
        const float cy = m[1]*tp.x + m[5]*tp.y + m[9]*tp.z + m[13];
        const float cw = m[3]*tp.x + m[7]*tp.y + m[11]*tp.z + m[15];
        if (cw > 0.01f) {
            sun_sx = (cx / cw) * 0.5f + 0.5f;
            sun_sy = (cy / cw) * 0.5f + 0.5f;
            const float fx = std::clamp(1.0f - std::max(0.0f, std::fabs(sun_sx - 0.5f) - 0.35f) * 4.0f, 0.0f, 1.0f);
            const float fy = std::clamp(1.0f - std::max(0.0f, std::fabs(sun_sy - 0.5f) - 0.35f) * 4.0f, 0.0f, 1.0f);
            sun_fade = fx * fy * std::clamp(1.0f - p.wetness, 0.0f, 1.0f) * (is_moon ? 0.55f : 1.0f);
            sun_moon = is_moon ? 1.0f : 0.0f;
        }
    }
    const bool need_mood = (p.mood_id != 0 || p.hurt_vignette > 0.01f || p.low_hp_vignette > 0.01f ||
                            p.on_fire_vignette > 0.01f || p.underwater || p.in_lava || p.bloom_enabled ||
                            p.wetness > 0.35f || sun_fade > 0.01f || std::fabs(p.saturation - 1.0f) > 0.005f);
    if (hdr_w_ == win_w_ && hdr_h_ == win_h_ && rcas <= 0.001f && (need_mood || p.fxaa)) {
        // Mood 1 is nothing but more saturation, so it joins the player's own setting
        gl::glUseProgram(resolve_lite_prog_[p.fxaa]);
        gl::glUniform2f(0, inv_w, inv_h);
        gl::glUniform1f(1, exposure);
        gl::glUniform1i(2, p.mood_id == 1 ? 0 : p.mood_id);
        gl::glUniform3f(3, std::max(p.hurt_vignette, p.low_hp_vignette), p.on_fire_vignette, p.underwater ? 1.0f : 0.0f);
        gl::glUniform1f(4, bloom_k);
        gl::glUniform1f(5, p.wetness);
        gl::glUniform1f(6, p.time_sec);
        gl::glUniform4f(7, sun_sx, sun_sy, sun_fade, sun_moon);
        gl::glUniform1f(8, p.saturation * (p.mood_id == 1 ? 1.24f : 1.0f));
        gl::glUniform1f(9, p.trail_tex ? p.trail_keep : 0.0f);
        if (p.trail_tex) gl::glBindTextureUnit(5, p.trail_tex);
        trail_applied_ = p.trail_tex != 0u;
    } else if (p.fxaa) {
        if (need_mood) {
            gl::glUseProgram(resolve_fxaa_mood_prog_);
            gl::glUniform2f(r_fxaa_m_inv_res_, inv_w, inv_h);
            gl::glUniform1f(r_fxaa_m_exposure_, exposure);
            gl::glUniform1f(40, p.saturation);
            gl::glUniform1i(r_fxaa_m_mood_, p.mood_id);
            gl::glUniform1f(r_fxaa_m_vig_, p.hurt_vignette);
            gl::glUniform1f(r_fxaa_m_uw_, p.underwater ? 1.0f : 0.0f);
            if (r_fxaa_m_extra_ >= 0) gl::glUniform2f(r_fxaa_m_extra_, p.low_hp_vignette, p.on_fire_vignette);
            if (r_fxaa_m_rcas_ >= 0) gl::glUniform1f(r_fxaa_m_rcas_, rcas);
            if (r_fxaa_m_bloom_ >= 0) gl::glUniform1f(r_fxaa_m_bloom_, bloom_k);
            if (r_fxaa_m_sun_ >= 0) gl::glUniform4f(r_fxaa_m_sun_, sun_sx, sun_sy, sun_fade, sun_moon);
            if (r_fxaa_m_wetness_ >= 0) gl::glUniform1f(r_fxaa_m_wetness_, p.wetness);
            if (r_fxaa_m_time_ >= 0) gl::glUniform1f(r_fxaa_m_time_, p.time_sec);
        } else {
            gl::glUseProgram(resolve_fxaa_prog_);
            gl::glUniform2f(r_fxaa_inv_res_, inv_w, inv_h);
            gl::glUniform1f(r_fxaa_exposure_, exposure);
            if (r_fxaa_rcas_ >= 0) gl::glUniform1f(r_fxaa_rcas_, rcas);
        }
    } else {
        if (!need_mood && rcas <= 0.001f && resolve_blit_prog_ != 0u) {
            gl::glUseProgram(resolve_blit_prog_);
            if (r_blit_exposure_ >= 0) gl::glUniform1f(r_blit_exposure_, exposure);
        } else {
            gl::glUseProgram(resolve_fast_prog_);
            if (r_fast_inv_res_ >= 0) gl::glUniform2f(r_fast_inv_res_, inv_w, inv_h);
            gl::glUniform1f(r_fast_exposure_, exposure);
            gl::glUniform1f(40, p.saturation);
            gl::glUniform1i(r_fast_mood_, p.mood_id);
            gl::glUniform1f(r_fast_vig_, p.hurt_vignette);
            gl::glUniform1f(r_fast_uw_, p.underwater ? 1.0f : 0.0f);
            if (r_fast_extra_ >= 0) gl::glUniform2f(r_fast_extra_, p.low_hp_vignette, p.on_fire_vignette);
            if (r_fast_rcas_ >= 0) gl::glUniform1f(r_fast_rcas_, rcas);
            if (r_fast_bloom_ >= 0) gl::glUniform1f(r_fast_bloom_, bloom_k);
            if (r_fast_sun_ >= 0) gl::glUniform4f(r_fast_sun_, sun_sx, sun_sy, sun_fade, sun_moon);
            if (r_fast_wetness_ >= 0) gl::glUniform1f(r_fast_wetness_, p.wetness);
            if (r_fast_time_ >= 0) gl::glUniform1f(r_fast_time_, p.time_sec);
        }
    }
    gl::glBindVertexArray(dummy_vao_);
    gl::glDrawArraysInstanced(GL_TRIANGLES, 0, 3, 1);
    ++stats.draw_calls;

    // Discard dead HDR/bloom/depth surfaces so Intel tile cache skips flushing to DRAM (upstream SlipperSteve trick!)
    if (gl::glInvalidateNamedFramebufferData) {
        const GLenum hdr_att[2] = {GL_COLOR_ATTACHMENT0, GL_DEPTH_ATTACHMENT};
        gl::glInvalidateNamedFramebufferData(hdr_fbo_, 2, hdr_att);
        if (use_bloom) {
            const GLenum bl_att = GL_COLOR_ATTACHMENT0;
            gl::glInvalidateNamedFramebufferData(bloom_fbo_b_, 1, &bl_att);
        }
    }

    if (query_active_) {
        gl::glEndQuery(GL_TIME_ELAPSED);
        query_active_ = false;
        query_pending_ = true;
    }
    ++frame_idx_;
    stats.cpu_submit_ns += (now_ns() - t0);
}

void TexturedWorldRenderer::end_hdr_and_resolve(const TexturedFrameParams& p,
                                                TexturedRenderStats& stats,
                                                uint32_t target_fbo) {
    draw_translucent_pass(p, stats);
    resolve_hdr(p, stats, target_fbo);
}

void TexturedWorldRenderer::destroy() {
    for (uint32_t i = 0; i < kMdiSlots; ++i) {
        if (fences_[i]) { gl::glDeleteSync(static_cast<GLsync>(fences_[i])); fences_[i] = nullptr; }
    }
    if (mdi_vbo_) {
        if (mdi_ptr_) { gl::glUnmapNamedBuffer(mdi_vbo_); mdi_ptr_ = nullptr; }
        gl::glDeleteBuffers(1, &mdi_vbo_); mdi_vbo_ = 0;
    }
    if (query_active_) { gl::glEndQuery(GL_TIME_ELAPSED); query_active_ = false; }
    if (gpu_query_) { gl::glDeleteQueries(1, &gpu_query_); gpu_query_ = 0; }
    for (auto& ring : occ_queries_) {
        if (ring[0]) gl::glDeleteQueries(static_cast<GLsizei>(kOccQueries), ring);
        std::fill(std::begin(ring), std::end(ring), 0u);
    }
    if (occ_prog_) { gl::glDeleteProgram(occ_prog_); occ_prog_ = 0; }
    if (op_vbo_) { gl::glDeleteBuffers(1, &op_vbo_); op_vbo_ = 0; }
    if (cuc_vbo_) { gl::glDeleteBuffers(1, &cuc_vbo_); cuc_vbo_ = 0; }
    if (cu_vbo_) { gl::glDeleteBuffers(1, &cu_vbo_); cu_vbo_ = 0; }
    if (fl_vbo_) { gl::glDeleteBuffers(1, &fl_vbo_); fl_vbo_ = 0; }
    if (tr_vbo_) { gl::glDeleteBuffers(1, &tr_vbo_); tr_vbo_ = 0; }
    if (quad_vao_) { gl::glDeleteVertexArrays(1, &quad_vao_); quad_vao_ = 0; }
    if (dummy_vao_) { gl::glDeleteVertexArrays(1, &dummy_vao_); dummy_vao_ = 0; }
    if (albedo_arr_) { gl::glDeleteTextures(1, &albedo_arr_); albedo_arr_ = 0; }
    if (normal_arr_) { gl::glDeleteTextures(1, &normal_arr_); normal_arr_ = 0; }
    if (spec_arr_) { gl::glDeleteTextures(1, &spec_arr_); spec_arr_ = 0; }
    if (cloud_tex_) { gl::glDeleteTextures(1, &cloud_tex_); cloud_tex_ = 0; }
    if (wave_tex_) { gl::glDeleteTextures(1, &wave_tex_); wave_tex_ = 0; }
    if (sky_bake_fbo_) { gl::glDeleteFramebuffers(1, &sky_bake_fbo_); sky_bake_fbo_ = 0; }
    if (sky_bake_tex_) { gl::glDeleteTextures(1, &sky_bake_tex_); sky_bake_tex_ = 0; }
    sky_bake_valid_ = false;
    destroy_shadow_fbos();
    destroy_hdr_fbo();
    for (uint32_t& prog : op_pbr_prog_) {
        if (prog) gl::glDeleteProgram(prog);
        prog = 0;
    }
    if (op_fx_prog_) { gl::glDeleteProgram(op_fx_prog_); op_fx_prog_ = 0; }
    if (op_bal_prog_) { gl::glDeleteProgram(op_bal_prog_); op_bal_prog_ = 0; }
    if (op_bal_direct_prog_) { gl::glDeleteProgram(op_bal_direct_prog_); op_bal_direct_prog_ = 0; }
    if (op_bal_dyn_prog_) { gl::glDeleteProgram(op_bal_dyn_prog_); op_bal_dyn_prog_ = 0; }
    if (op_bal_dyn_direct_prog_) { gl::glDeleteProgram(op_bal_dyn_direct_prog_); op_bal_dyn_direct_prog_ = 0; }
    if (op_pvp_prog_) { gl::glDeleteProgram(op_pvp_prog_); op_pvp_prog_ = 0; }
    if (op_pvp_direct_prog_) { gl::glDeleteProgram(op_pvp_direct_prog_); op_pvp_direct_prog_ = 0; }
    if (op_pvp_dyn_prog_) { gl::glDeleteProgram(op_pvp_dyn_prog_); op_pvp_dyn_prog_ = 0; }
    if (op_pvp_dyn_direct_prog_) { gl::glDeleteProgram(op_pvp_dyn_direct_prog_); op_pvp_dyn_direct_prog_ = 0; }
    if (cu_prog_) { gl::glDeleteProgram(cu_prog_); cu_prog_ = 0; }
    if (cu_direct_prog_) { gl::glDeleteProgram(cu_direct_prog_); cu_direct_prog_ = 0; }
    if (cu_pvp_prog_) { gl::glDeleteProgram(cu_pvp_prog_); cu_pvp_prog_ = 0; }
    if (cu_pvp_direct_prog_) { gl::glDeleteProgram(cu_pvp_direct_prog_); cu_pvp_direct_prog_ = 0; }
    if (tr_prog_) { gl::glDeleteProgram(tr_prog_); tr_prog_ = 0; }
    if (tr_direct_prog_) { gl::glDeleteProgram(tr_direct_prog_); tr_direct_prog_ = 0; }
    if (sky_prog_) { gl::glDeleteProgram(sky_prog_); sky_prog_ = 0; }
    if (sky_day_prog_) { gl::glDeleteProgram(sky_day_prog_); sky_day_prog_ = 0; }
    if (sky_bake_prog_) { gl::glDeleteProgram(sky_bake_prog_); sky_bake_prog_ = 0; }
    if (sky_sample_prog_) { gl::glDeleteProgram(sky_sample_prog_); sky_sample_prog_ = 0; }
    if (sky_sample_direct_prog_) { gl::glDeleteProgram(sky_sample_direct_prog_); sky_sample_direct_prog_ = 0; }
    if (bloom_ext_prog_) { gl::glDeleteProgram(bloom_ext_prog_); bloom_ext_prog_ = 0; }
    if (bloom_blur_prog_) { gl::glDeleteProgram(bloom_blur_prog_); bloom_blur_prog_ = 0; }
    if (shadow_op_prog_) { gl::glDeleteProgram(shadow_op_prog_); shadow_op_prog_ = 0; }
    if (shadow_cu_prog_) { gl::glDeleteProgram(shadow_cu_prog_); shadow_cu_prog_ = 0; }
    if (resolve_fxaa_prog_) { gl::glDeleteProgram(resolve_fxaa_prog_); resolve_fxaa_prog_ = 0; }
    if (resolve_fxaa_mood_prog_) { gl::glDeleteProgram(resolve_fxaa_mood_prog_); resolve_fxaa_mood_prog_ = 0; }
    for (uint32_t& prog : resolve_lite_prog_) {
        if (prog) gl::glDeleteProgram(prog);
        prog = 0;
    }
    if (resolve_fast_prog_) { gl::glDeleteProgram(resolve_fast_prog_); resolve_fast_prog_ = 0; }
    if (resolve_blit_prog_) { gl::glDeleteProgram(resolve_blit_prog_); resolve_blit_prog_ = 0; }
    if (crack_prog_) { gl::glDeleteProgram(crack_prog_); crack_prog_ = 0; }
    if (outline_prog_) { gl::glDeleteProgram(outline_prog_); outline_prog_ = 0; }
    if (crack_tex_) { gl::glDeleteTextures(1, &crack_tex_); crack_tex_ = 0; }
}

}  // namespace ss
