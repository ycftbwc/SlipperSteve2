#include "render/textured_world.hpp"

#include "core/clock.hpp"
#include "core/disk_cache.hpp"
#include "render/gl_loader.hpp"
#include "render/shader_cache.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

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

constexpr float kPi = 3.14159265358979323846f;

const char* kWorldOpaqueVS = R"GLSL(#version 460 core
layout(location = 0) in vec3 aP0;
layout(location = 1) in uint aLayerFlags;
layout(location = 2) in vec3 aDU;
layout(location = 3) in uint aSkyBlk;
layout(location = 4) in vec3 aDV;
layout(location = 5) in uint aAoTint;
layout(location = 6) in vec2 aUV0;
layout(location = 7) in vec2 aUVSize;

uniform mat4 uViewProj;
uniform vec3 uSkyZenith;
uniform vec3 uSkyHorizon;
uniform vec3 uGroundBounce;
uniform float uTorchFlicker;

layout(location = 0) out vec3 vPos;
layout(location = 1) out vec3 vUVLayer;
layout(location = 2) out vec3 vAmb;
layout(location = 3) flat out uint vFlags;
layout(location = 4) flat out vec3 vTintLin;
layout(location = 5) flat out vec3 vN;
layout(location = 6) flat out vec3 vT;
layout(location = 7) out vec2 vBlkSun;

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
    // Strip order keeps CCW outward winding (dv x du = +N) for both diagonals!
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

    uint shift = uint(cornerIdx) * 4u;
    float sky = float((aSkyBlk >> shift) & 0xFu);
    float blk = float((aSkyBlk >> (16u + shift)) & 0xFu);
    float ao = mix(0.48, 1.0, float((aAoTint >> (uint(cornerIdx) * 2u)) & 0x3u) / 3.0);
    float skyN = clamp(sky / 15.0, 0.0, 1.0);
    float blkN = clamp(blk / 15.0, 0.0, 1.0);
    float skyLin = skyN * (0.45 + 0.55 * skyN);
    float blkLin = blkN * blkN;

    vec3 geomN = kDirN[dirIdx];
    float hemi = geomN.y * 0.5 + 0.5;
    vec3 skyAmb = mix(uGroundBounce * 1.75, uSkyZenith * 1.05 + uSkyHorizon * 0.92, 0.28 + 0.72 * hemi);

    vPos = pos;
    vUVLayer = vec3(aUV0 + aUVSize * c, float(aLayerFlags & 0xFFFFu));
    vAmb = (skyAmb * (0.22 + 0.78 * skyLin) + vec3(0.032, 0.038, 0.052)) * ao;
    vBlkSun = vec2(blkLin * uTorchFlicker * 3.1, clamp((skyLin - 0.18) * 1.428571, 0.0, 1.0));
    vFlags = (aLayerFlags >> 16u) & 0xFFu;
    vec3 tint = vec3(
        float((aAoTint >> 8u) & 0xFFu),
        float((aAoTint >> 16u) & 0xFFu),
        float((aAoTint >> 24u) & 0xFFu)) / 255.0;
    vTintLin = tint * tint;
    vN = geomN;
    vT = kDirT[dirIdx];

    gl_Position = uViewProj * vec4(pos, 1.0);
}
)GLSL";

const char* kWorldOpaqueFS = R"GLSL(#version 460 core
layout(early_fragment_tests) in;

layout(binding = 0) uniform sampler2DArray uAlbedoArray;
layout(binding = 1) uniform sampler2DArray uNormalArray;
layout(binding = 2) uniform sampler2DArray uSpecArray;

uniform vec3 uEyePos;
uniform vec3 uSunDir;
uniform vec3 uSunColor;
uniform vec3 uSkyZenith;
uniform vec3 uSkyHorizon;
uniform vec2 uFogParams;

layout(location = 0) in vec3 vPos;
layout(location = 1) in vec3 vUVLayer;
layout(location = 2) in vec3 vAmb;
layout(location = 3) flat in uint vFlags;
layout(location = 4) flat in vec3 vTintLin;
layout(location = 5) flat in vec3 vN;
layout(location = 6) flat in vec3 vT;
layout(location = 7) in vec2 vBlkSun;

layout(location = 0) out vec4 outColor;

void main() {
    uint flags = vFlags;
    vec3 geomN = vN;
    bool isBiome = (flags & 1u) != 0u;
    bool isGrassSide = (flags & 2u) != 0u;
    bool isEmissiveFlag = (flags & 4u) != 0u;

    vec4 alb = texture(uAlbedoArray, vUVLayer);

    // Smart biome tinting (avoids double-tinting packs that pre-color grass/leaves green)
    if (isGrassSide) {
        float lum = dot(alb.rgb, vec3(0.299, 0.587, 0.114));
        float m = clamp(alb.a, 0.0, 1.0);
        alb.rgb = mix(alb.rgb, vec3(lum) * vTintLin * 1.95, m);
    } else if (isBiome) {
        float sat = max(max(alb.r, alb.g), alb.b) - min(min(alb.r, alb.g), alb.b);
        if (sat < 0.08) {
            alb.rgb *= vTintLin * 1.35;
        } else if (alb.g < alb.r * 1.15) {
            alb.rgb *= mix(vec3(1.0), vTintLin * 1.35, 0.55);
        }
    }

    vec3 toEye = uEyePos - vPos;
    float dist2 = dot(toEye, toEye);
    float invDist = inversesqrt(max(dist2, 1e-6));
    float dist = dist2 * invDist;
    vec3 V = toEye * invDist;

    vec3 ambient = vAmb;
    vec3 blockCol = vec3(1.0, 0.56, 0.22) * vBlkSun.x;
    float sunVis = vBlkSun.y;

    vec3 N = geomN;
    vec3 specSun = vec3(0.0);
    vec3 envAdd = vec3(0.0);
    vec3 kD = vec3(1.0);
    float sss = 0.0;
    float emissive = isEmissiveFlag ? 0.55 : 0.0;

    if (dist2 < 196.0) {
        vec4 nrmTex = texture(uNormalArray, vUVLayer);
        vec4 spcTex = texture(uSpecArray, vUVLayer);
        float nFade = clamp(1.0 - (dist - 5.0) * 0.111111, 0.0, 1.0);
        vec2 tn = (nrmTex.rg * 2.0 - 1.0) * nFade;
        float tz = sqrt(max(0.08, 1.0 - dot(tn, tn)));
        vec3 geomB = cross(geomN, vT);
        N = normalize(vT * tn.x + geomB * tn.y + geomN * tz);
        ambient *= mix(0.66, 1.0, nrmTex.b);

        float smoothness = spcTex.r;
        float roughness = max(0.055, (1.0 - smoothness) * (1.0 - smoothness));
        float f0Byte = spcTex.g;
        float isMetal = clamp((f0Byte - 0.88) * 16.666667, 0.0, 1.0);
        vec3 F0 = mix(vec3(mix(0.035, 0.12, f0Byte)), alb.rgb, isMetal);
        sss = clamp((spcTex.b - 0.26) * 2.564103, 0.0, 1.0);
        emissive = max(spcTex.a, isEmissiveFlag ? 0.38 : 0.0);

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

        float reflStrength = smoothness * smoothness * (0.18 + 0.82 * fresnel) * (0.15 + 0.85 * sunVis);
        vec3 R = reflect(-V, N);
        vec3 envSky = mix(uSkyHorizon, uSkyZenith, clamp(R.y * 0.8 + 0.2, 0.0, 1.0));
        envAdd = envSky * F * reflStrength * 1.25;
    }

    float ndl = max(dot(N, uSunDir), 0.0);
    float wrapNdl = max(0.0, (dot(N, uSunDir) + 0.45) * 0.689655);
    float vl = max(0.0, dot(V, -uSunDir));
    float backSSS = vl * vl * vl * sss * 0.55;
    vec3 diffuseSun = uSunColor * sunVis * (mix(ndl, wrapNdl, sss * 0.65) + backSSS);

    vec3 lit = alb.rgb * (kD * (ambient + diffuseSun * 1.15 + blockCol)) + specSun + envAdd;
    lit += alb.rgb * emissive * 3.8;

    float fogFactor = clamp(dist * uFogParams.x + uFogParams.y, 0.0, 1.0);
    fogFactor = fogFactor * fogFactor * (3.0 - 2.0 * fogFactor);
    float m1 = max(dot(-V, uSunDir), 0.0);
    float m2 = m1 * m1;
    float mie = m2 * m2 * m2 * 0.28;
    vec3 fogCol = mix(uSkyHorizon, uSunColor * 0.95, mie);
    lit = mix(lit, fogCol, fogFactor);

    outColor = vec4(lit, 1.0);
}
)GLSL";

const char* kWorldCutoutVS = R"GLSL(#version 460 core
layout(location = 0) in vec3 aP0;
layout(location = 1) in uint aLayerFlags;
layout(location = 2) in vec3 aDU;
layout(location = 3) in uint aSkyBlk;
layout(location = 4) in vec3 aDV;
layout(location = 5) in uint aAoTint;
layout(location = 6) in vec2 aUV0;
layout(location = 7) in vec2 aUVSize;

uniform mat4 uViewProj;
uniform vec3 uSkyZenith;
uniform vec3 uSkyHorizon;
uniform vec3 uGroundBounce;
uniform float uTime;
uniform float uTorchFlicker;

layout(location = 0) out vec3 vPos;
layout(location = 1) out vec3 vUVLayer;
layout(location = 2) out vec3 vAmbBlk;
layout(location = 3) flat out vec3 vN;
layout(location = 4) flat out uint vFlags;
layout(location = 5) flat out vec3 vTintLin;
layout(location = 6) out float vSunVis;

const vec3 kFaceN[6] = vec3[6](
    vec3( 1.0, 0.0, 0.0), vec3(-1.0, 0.0, 0.0),
    vec3( 0.0, 1.0, 0.0), vec3( 0.0,-1.0, 0.0),
    vec3( 0.0, 0.0, 1.0), vec3( 0.0, 0.0,-1.0));

void main() {
    uint aoFlip = (aLayerFlags >> 27u) & 1u;
    uint isCross = (aLayerFlags >> 28u) & 1u;
    uint texFlags = (aLayerFlags >> 16u) & 0xFFu;
    uint face = min((aLayerFlags >> 24u) & 7u, 5u);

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

    // Gentle wind sway on foliage/flowers/leaves
    if ((texFlags & 8u) != 0u) {
        float phase = pos.x * 0.43 + pos.z * 0.37 + pos.y * 0.21;
        float sway = sin(uTime * 1.9 + phase) * 0.045 + sin(uTime * 3.7 + phase * 1.7) * 0.015;
        if (isCross != 0u) {
            float topMask = (1.0 - c.y);  // v=0 is top edge
            pos.x += sway * topMask * 1.6;
            pos.z += sway * topMask * 1.1;
        } else {
            pos.x += sway * 0.32;
            pos.y += cos(uTime * 2.3 + phase) * 0.012;
            pos.z += sway * 0.24;
        }
    }

    uint shift = uint(cornerIdx) * 4u;
    float sky = float((aSkyBlk >> shift) & 0xFu);
    float blk = float((aSkyBlk >> (16u + shift)) & 0xFu);
    float ao = mix(0.48, 1.0, float((aAoTint >> (uint(cornerIdx) * 2u)) & 0x3u) / 3.0);
    float skyN = clamp(sky / 15.0, 0.0, 1.0);
    float blkN = clamp(blk / 15.0, 0.0, 1.0);
    float skyLin = skyN * (0.45 + 0.55 * skyN);
    float blkLin = blkN * blkN;

    vec3 norm = (isCross != 0u) ? vec3(0.0, 1.0, 0.0) : kFaceN[face];
    float hemi = norm.y * 0.5 + 0.5;
    vec3 skyAmb = mix(uGroundBounce * 1.75, uSkyZenith * 1.05 + uSkyHorizon * 0.92, 0.28 + 0.72 * hemi);
    vec3 ambient = (skyAmb * (0.22 + 0.78 * skyLin) + vec3(0.032, 0.038, 0.052)) * ao;
    vec3 blockCol = vec3(1.0, 0.56, 0.22) * (blkLin * uTorchFlicker * 3.1);

    vPos = pos;
    vUVLayer = vec3(aUV0 + aUVSize * c, float(aLayerFlags & 0xFFFFu));
    vAmbBlk = ambient + blockCol;
    vSunVis = clamp((skyLin - 0.18) * 1.428571, 0.0, 1.0);
    vN = norm;
    vFlags = texFlags;
    vec3 tint = vec3(
        float((aAoTint >> 8u) & 0xFFu),
        float((aAoTint >> 16u) & 0xFFu),
        float((aAoTint >> 24u) & 0xFFu)) / 255.0;
    vTintLin = tint * tint;

    gl_Position = uViewProj * vec4(pos, 1.0);
}
)GLSL";

const char* kWorldCutoutFS = R"GLSL(#version 460 core
layout(binding = 0) uniform sampler2DArray uAlbedoArray;

uniform vec3 uEyePos;
uniform vec3 uSunDir;
uniform vec3 uSunColor;
uniform vec3 uSkyHorizon;
uniform vec2 uFogParams;

layout(location = 0) in vec3 vPos;
layout(location = 1) in vec3 vUVLayer;
layout(location = 2) in vec3 vAmbBlk;
layout(location = 3) flat in vec3 vN;
layout(location = 4) flat in uint vFlags;
layout(location = 5) flat in vec3 vTintLin;
layout(location = 6) in float vSunVis;

layout(location = 0) out vec4 outColor;

void main() {
    vec4 alb = texture(uAlbedoArray, vUVLayer);
    if (alb.a < 0.42) discard;

    bool isBiome = (vFlags & 1u) != 0u;
    bool isEmissiveFlag = (vFlags & 4u) != 0u;
    bool isSway = (vFlags & 8u) != 0u;

    if (isBiome) {
        float sat = max(max(alb.r, alb.g), alb.b) - min(min(alb.r, alb.g), alb.b);
        if (sat < 0.08) {
            alb.rgb *= vTintLin * 1.35;
        } else if (alb.g < alb.r * 1.15) {
            alb.rgb *= mix(vec3(1.0), vTintLin * 1.35, 0.55);
        }
    } else if (!isEmissiveFlag && isSway) {
        if (dot(alb.rgb, vec3(0.299, 0.587, 0.114)) < 0.06) {
            alb.rgb = alb.rgb * 1.45 + vec3(0.025, 0.014, 0.010);
        }
    }

    vec3 toEye = uEyePos - vPos;
    float dist2 = dot(toEye, toEye);
    float invDist = inversesqrt(max(dist2, 1e-6));
    float dist = dist2 * invDist;
    vec3 V = toEye * invDist;

    vec3 N = gl_FrontFacing ? vN : -vN;
    float wrapNdl = max(0.0, (dot(N, uSunDir) + 0.45) * 0.689655);
    float vl = max(0.0, dot(V, -uSunDir));
    float backSSS = isSway ? (vl * vl * vl * 0.35) : 0.0;
    vec3 diffuseSun = uSunColor * vSunVis * (wrapNdl + backSSS);

    vec3 lit = alb.rgb * (vAmbBlk + diffuseSun * 1.15);
    if (isEmissiveFlag) {
        lit += alb.rgb * (0.85 * 3.8);
    }

    float fogFactor = clamp(dist * uFogParams.x + uFogParams.y, 0.0, 1.0);
    fogFactor = fogFactor * fogFactor * (3.0 - 2.0 * fogFactor);
    float m1 = max(dot(-V, uSunDir), 0.0);
    float m2 = m1 * m1;
    float mie = m2 * m2 * m2 * 0.28;
    vec3 fogCol = mix(uSkyHorizon, uSunColor * 0.95, mie);
    lit = mix(lit, fogCol, fogFactor);

    outColor = vec4(lit, 1.0);
}
)GLSL";

const char* kWorldTranslucentVS = R"GLSL(#version 460 core
layout(location = 0) in vec3 aP0;
layout(location = 1) in uint aLayerFlags;
layout(location = 2) in vec3 aDU;
layout(location = 3) in uint aSkyBlk;
layout(location = 4) in vec3 aDV;
layout(location = 5) in uint aAoTint;
layout(location = 6) in vec2 aUV0;
layout(location = 7) in vec2 aUVSize;

uniform mat4 uViewProj;
uniform vec3 uSkyZenith;
uniform vec3 uSkyHorizon;
uniform vec3 uGroundBounce;
uniform float uTime;
uniform float uTorchFlicker;

layout(location = 0) out vec3 vPos;
layout(location = 1) out vec3 vUVLayer;
layout(location = 2) out vec3 vAmb;
layout(location = 3) flat out vec3 vN;
layout(location = 4) flat out uint vFlags;
layout(location = 5) flat out vec3 vTintLin;
layout(location = 6) out vec2 vBlkSun;

const vec3 kFaceN[6] = vec3[6](
    vec3( 1.0, 0.0, 0.0), vec3(-1.0, 0.0, 0.0),
    vec3( 0.0, 1.0, 0.0), vec3( 0.0,-1.0, 0.0),
    vec3( 0.0, 0.0, 1.0), vec3( 0.0, 0.0,-1.0));

void main() {
    uint aoFlip = (aLayerFlags >> 27u) & 1u;
    uint isWaterTop = (aLayerFlags >> 29u) & 1u;
    uint texFlags = (aLayerFlags >> 16u) & 0xFFu;
    uint face = min((aLayerFlags >> 24u) & 7u, 5u);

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
    vec3 skyAmb = mix(uGroundBounce * 1.75, uSkyZenith * 1.05 + uSkyHorizon * 0.92, 0.28 + 0.72 * hemi);

    vPos = pos;
    vUVLayer = vec3(aUV0 + aUVSize * c, float(aLayerFlags & 0xFFFFu));
    vAmb = (skyAmb * (0.22 + 0.78 * skyLin) + vec3(0.032, 0.038, 0.052)) * ao;
    vBlkSun = vec2(blkLin * uTorchFlicker * 3.1, clamp((skyLin - 0.18) * 1.428571, 0.0, 1.0));
    vN = norm;
    vFlags = texFlags;
    vec3 tint = vec3(
        float((aAoTint >> 8u) & 0xFFu),
        float((aAoTint >> 16u) & 0xFFu),
        float((aAoTint >> 24u) & 0xFFu)) / 255.0;
    vTintLin = tint * tint;

    gl_Position = uViewProj * vec4(pos, 1.0);
}
)GLSL";

const char* kWorldTranslucentFS = R"GLSL(#version 460 core
layout(early_fragment_tests) in;

layout(binding = 0) uniform sampler2DArray uAlbedoArray;
layout(binding = 3) uniform sampler2D uWaveTex;

uniform vec3 uEyePos;
uniform vec3 uSunDir;
uniform vec3 uSunColor;
uniform vec3 uSkyZenith;
uniform vec3 uSkyHorizon;
uniform float uTime;
uniform vec2 uFogParams;

layout(location = 0) in vec3 vPos;
layout(location = 1) in vec3 vUVLayer;
layout(location = 2) in vec3 vAmb;
layout(location = 3) flat in vec3 vN;
layout(location = 4) flat in uint vFlags;
layout(location = 5) flat in vec3 vTintLin;
layout(location = 6) in vec2 vBlkSun;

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
        vec4 w = texture(uWaveTex, vPos.xz * 0.105 + vec2(uTime * 0.015, uTime * 0.009)) * 2.0 - 1.0;
        float damp = clamp(1.0 - dist * 0.014, 0.16, 1.0);
        float wt = uTime * 0.65;
        vec2 rg = (w.rg * cos(wt) + w.ba * sin(wt)) * (0.20 * damp);
        vec3 N = normalize(vN + vec3(rg.x, 0.0, rg.y));
        float ndl = max(dot(N, uSunDir), 0.0);
        vec3 diffuseSun = uSunColor * sunVis * ndl;
        float f1 = 1.0 - max(dot(N, V), 0.02);
        float f2 = f1 * f1;
        vec3 R = reflect(-V, N);
        vec3 deepWater = vec3(0.02, 0.13, 0.25) * (0.36 + 0.64 * sunVis) + blockCol * 0.20;
        vec3 baseWater = deepWater * (0.90 + 0.20 * w.r) + vTintLin * ((vAmb + diffuseSun * 0.55) * 0.14);
        float wFres = clamp(0.08 + 0.68 * (f2 * f2), 0.08, 0.76);
        vec3 reflCol = mix(uSkyHorizon * 0.92, uSkyZenith * 1.12, clamp(R.y * 1.2, 0.0, 1.0));
        vec3 H = normalize(uSunDir + V);
        float ndh = max(dot(N, H), 0.0);
        float d = ndh * ndh * (0.013225 - 1.0) + 1.0;
        float sunGlint = (0.00291 / max(d * d, 1e-4)) * ndl * sunVis;
        lit = mix(baseWater, reflCol, wFres) + uSunColor * min(sunGlint, 1.8) + blockCol * 0.12;
        outAlpha = mix(0.60, 0.84, wFres);
    } else {
        vec4 alb = texture(uAlbedoArray, vUVLayer);
        vec3 N = vN;
        float ndl = max(dot(N, uSunDir), 0.0);
        vec3 diffuseSun = uSunColor * sunVis * ndl;
        float f1 = 1.0 - max(dot(N, V), 0.02);
        float f2 = f1 * f1;
        float fresnel = f2 * f2 * f1;
        vec3 R = reflect(-V, N);
        vec3 envSky = mix(uSkyHorizon, uSkyZenith, clamp(R.y * 0.8 + 0.2, 0.0, 1.0));
        lit = mix(alb.rgb * (vAmb + diffuseSun * 0.8 + blockCol), envSky * 0.82, 0.14 + 0.42 * fresnel);
        outAlpha = 0.22;
    }

    float fogFactor = clamp(dist * uFogParams.x + uFogParams.y, 0.0, 1.0);
    fogFactor = fogFactor * fogFactor * (3.0 - 2.0 * fogFactor);
    float m1 = max(dot(-V, uSunDir), 0.0);
    float m2 = m1 * m1;
    float mie = m2 * m2 * m2 * 0.28;
    vec3 fogCol = mix(uSkyHorizon, uSunColor * 0.95, mie);
    lit = mix(lit, fogCol, fogFactor);

    outColor = vec4(lit, outAlpha);
}
)GLSL";

const char* kSkyVS = R"GLSL(#version 460 core
uniform mat4 uInvVP;
uniform vec3 uEyePos;

layout(location = 0) out vec3 vRayDir;

void main() {
    vec2 p = vec2((gl_VertexID == 1) ? 3.0 : -1.0,
                  (gl_VertexID == 2) ? 3.0 : -1.0);
    vec4 wp = uInvVP * vec4(p, 0.5, 1.0);
    vRayDir = wp.xyz / wp.w - uEyePos;
    gl_Position = vec4(p, 0.0, 1.0);  // Reversed-Z far plane
}
)GLSL";

const char* kSkyFS = R"GLSL(#version 460 core
layout(binding = 3) uniform sampler2D uCloudTex;

uniform vec3 uSunDir;
uniform vec3 uSkyZenith;
uniform vec3 uSkyHorizon;
uniform float uTime;
uniform float uDayFactor;

layout(location = 0) in vec3 vRayDir;
layout(location = 0) out vec4 outColor;

float hash(vec2 p) {
    p = fract(p * vec2(0.1031, 0.1030));
    p += dot(p, p.yx + 33.33);
    return fract((p.x + p.y) * p.x);
}

void main() {
    vec3 dir = normalize(vRayDir);
    vec3 L = uSunDir;
    float elev = clamp(dir.y, -0.2, 1.0);
    float grad = sqrt(clamp(elev, 0.0, 1.0));
    vec3 col = mix(uSkyHorizon, uSkyZenith, grad);

    // Warm Mie horizon glow near sun (zero pow())
    float sunDot = max(dot(dir, L), 0.0);
    float s2 = sunDot * sunDot;
    float s3 = s2 * sunDot;
    float s4 = s2 * s2;
    float s5 = s2 * s3;
    float s8 = s4 * s4;
    float s16 = s8 * s8;
    float s32 = s16 * s16;

    float sunsetWarm = smoothstep(0.6, 0.0, abs(L.y)) * (1.0 - smoothstep(0.0, 0.45, elev));
    col += vec3(1.0, 0.46, 0.16) * (s3 * 0.65 * (0.35 + sunsetWarm));
    col += vec3(1.0, 0.85, 0.65) * (s32 * 0.85 * uDayFactor);

    // Sun disk
    float sunDisk = smoothstep(0.9988, 0.99945, sunDot);
    col += vec3(11.0, 8.5, 5.8) * sunDisk * smoothstep(-0.08, 0.08, L.y);

    // Moon disk & twinkling night stars
    float night = clamp(1.0 - uDayFactor * 1.4, 0.0, 1.0);
    if (night > 0.01 && dir.y > 0.0) {
        float moonDot = max(dot(dir, -L), 0.0);
        float moonDisk = smoothstep(0.9991, 0.9995, moonDot);
        col += vec3(1.8, 2.0, 2.5) * moonDisk * night;
        vec2 starUV = dir.xz / max(dir.y + 0.35, 0.25) * 95.0;
        vec2 cell = floor(starUV);
        vec2 f = fract(starUV) - 0.5;
        float sh = hash(cell);
        if (sh > 0.972) {
            float d = length(f);
            float twinkle = 0.65 + 0.35 * sin(uTime * 2.5 + sh * 100.0);
            col += vec3(1.2, 1.3, 1.6) * smoothstep(0.18, 0.02, d) * night * twinkle * smoothstep(0.02, 0.28, dir.y);
        }
    }

    // Organic rotated multi-octave domain-warped cumulus clouds (2-tap RGBA8 uCloudTex with baked gradients)
    if (dir.y > 0.02) {
        vec2 p = dir.xz / (dir.y + 0.18) * 0.24;
        vec2 uv1 = p + vec2(uTime * 0.0045, uTime * 0.0018);
        vec4 c1 = texture(uCloudTex, uv1);
        vec2 rp = vec2(p.x * 0.8 - p.y * 0.6, p.x * 0.6 + p.y * 0.8);
        vec2 uv2 = rp * 1.65 + (c1.ra - 0.5) * 0.20 + vec2(uTime * 0.0028, -uTime * 0.0036);
        vec4 c2 = texture(uCloudTex, uv2);
        float density = smoothstep(0.43, 0.77, c1.r * 0.62 + c2.r * 0.38 + (c2.a - 0.5) * 0.16);
        float litTop = clamp(0.58 - dot(c1.gb * 2.0 - 1.0, L.xz) * 1.65 + (c2.r - 0.5) * 0.45, 0.0, 1.0);
        float horizonFade = smoothstep(0.02, 0.25, dir.y);
        vec3 shadowCol = mix(uSkyHorizon * 0.76, uSkyZenith * 0.78 + uSkyHorizon * 0.42, 0.35);
        vec3 brightCol = vec3(1.0, 0.96, 0.91) * (0.12 + 1.15 * uDayFactor);
        vec3 cloudCol = mix(shadowCol, brightCol, litTop);
        cloudCol += vec3(1.0, 0.50, 0.22) * s5 * 0.62 * (0.18 + sunsetWarm);
        col = mix(col, cloudCol, density * horizonFade * 0.84);
    }

    outColor = vec4(col, 1.0);
}
)GLSL";

const char* kResolveVS = R"GLSL(#version 460 core
layout(location = 0) out vec2 vUV;
void main() {
    vec2 p = vec2((gl_VertexID == 1) ? 3.0 : -1.0,
                  (gl_VertexID == 2) ? 3.0 : -1.0);
    vUV = p * 0.5 + 0.5;
    gl_Position = vec4(p, 0.0, 1.0);
}
)GLSL";

const char* kResolveFxaaFS = R"GLSL(#version 460 core
layout(binding = 0) uniform sampler2D uHDR;
uniform vec2 uInvRes;
uniform float uExposure;

layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;

vec3 toneMap(vec3 hdr) {
    vec3 x = max(hdr * uExposure, vec3(0.0));
    vec3 m = clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
    vec3 s = sqrt(m);
    return mix(s, sqrt(s), 0.182);
}

float luma(vec3 c) {
    return dot(c, vec3(0.299, 0.587, 0.114));
}

void main() {
    vec3 hM = textureLod(uHDR, vUV, 0.0).rgb;
    vec3 hN = textureLod(uHDR, vUV + vec2(0.0, uInvRes.y), 0.0).rgb;
    vec3 hS = textureLod(uHDR, vUV - vec2(0.0, uInvRes.y), 0.0).rgb;
    vec3 hE = textureLod(uHDR, vUV + vec2(uInvRes.x, 0.0), 0.0).rgb;
    vec3 hW = textureLod(uHDR, vUV - vec2(uInvRes.x, 0.0), 0.0).rgb;
    float lM = luma(hM); lM = lM / (1.0 + lM);
    float lN = luma(hN); lN = lN / (1.0 + lN);
    float lS = luma(hS); lS = lS / (1.0 + lS);
    float lE = luma(hE); lE = lE / (1.0 + lE);
    float lW = luma(hW); lW = lW / (1.0 + lW);
    float lMin = min(lM, min(min(lN, lS), min(lE, lW)));
    float lMax = max(lM, max(max(lN, lS), max(lE, lW)));
    float range = lMax - lMin;
    vec3 outHdr = hM;
    if (range >= max(0.04, lMax * 0.12)) {
        vec3 avg = (hN + hS + hE + hW) * 0.25;
        float blend = clamp((range - 0.04) * 2.0, 0.0, 0.5);
        outHdr = mix(hM, avg, blend);
    }
    outColor = vec4(toneMap(outHdr), 1.0);
}
)GLSL";

const char* kResolveFastFS = R"GLSL(#version 460 core
layout(binding = 0) uniform sampler2D uHDR;
uniform float uExposure;

layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;

vec3 toneMap(vec3 hdr) {
    vec3 x = max(hdr * uExposure, vec3(0.0));
    vec3 m = clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
    vec3 s = sqrt(m);
    return mix(s, sqrt(s), 0.182);
}

void main() {
    outColor = vec4(toneMap(textureLod(uHDR, vUV, 0.0).rgb), 1.0);
}
)GLSL";

// ---- Matrix inverse helper (for sky dome ray reconstruction) ----
bool invert_mat4(const Mat4& m, Mat4& out) {
    const float* a = m.m;
    float inv[16];
    inv[0] = a[5]*a[10]*a[15] - a[5]*a[11]*a[14] - a[9]*a[6]*a[15] + a[9]*a[7]*a[14] + a[13]*a[6]*a[11] - a[13]*a[7]*a[10];
    inv[4] = -a[4]*a[10]*a[15] + a[4]*a[11]*a[14] + a[8]*a[6]*a[15] - a[8]*a[7]*a[14] - a[12]*a[6]*a[11] + a[12]*a[7]*a[10];
    inv[8] = a[4]*a[9]*a[15] - a[4]*a[11]*a[13] - a[8]*a[5]*a[15] + a[8]*a[7]*a[13] + a[12]*a[5]*a[11] - a[12]*a[7]*a[9];
    inv[12] = -a[4]*a[9]*a[14] + a[4]*a[10]*a[13] + a[8]*a[5]*a[14] - a[8]*a[6]*a[13] - a[12]*a[5]*a[10] + a[12]*a[6]*a[9];
    inv[1] = -a[1]*a[10]*a[15] + a[1]*a[11]*a[14] + a[9]*a[2]*a[15] - a[9]*a[3]*a[14] - a[13]*a[2]*a[11] + a[13]*a[3]*a[10];
    inv[5] = a[0]*a[10]*a[15] - a[0]*a[11]*a[14] - a[8]*a[2]*a[15] + a[8]*a[3]*a[14] + a[12]*a[2]*a[11] - a[12]*a[3]*a[10];
    inv[9] = -a[0]*a[9]*a[15] + a[0]*a[11]*a[13] + a[8]*a[1]*a[15] - a[8]*a[3]*a[13] - a[12]*a[1]*a[11] + a[12]*a[3]*a[9];
    inv[13] = a[0]*a[9]*a[14] - a[0]*a[10]*a[13] - a[8]*a[1]*a[14] + a[8]*a[2]*a[13] + a[12]*a[1]*a[10] - a[12]*a[2]*a[9];
    inv[2] = a[1]*a[6]*a[15] - a[1]*a[7]*a[14] - a[5]*a[2]*a[15] + a[5]*a[3]*a[14] + a[13]*a[2]*a[7] - a[13]*a[3]*a[6];
    inv[6] = -a[0]*a[6]*a[15] + a[0]*a[7]*a[14] + a[4]*a[2]*a[15] - a[4]*a[3]*a[14] - a[12]*a[2]*a[7] + a[12]*a[3]*a[6];
    inv[10] = a[0]*a[5]*a[15] - a[0]*a[7]*a[13] - a[4]*a[1]*a[15] + a[4]*a[3]*a[13] + a[12]*a[1]*a[7] - a[12]*a[3]*a[5];
    inv[14] = -a[0]*a[5]*a[14] + a[0]*a[6]*a[13] + a[4]*a[1]*a[14] - a[4]*a[2]*a[13] - a[12]*a[1]*a[6] + a[12]*a[2]*a[5];
    inv[3] = -a[1]*a[6]*a[11] + a[1]*a[7]*a[10] + a[5]*a[2]*a[11] - a[5]*a[3]*a[10] - a[9]*a[2]*a[7] + a[9]*a[3]*a[6];
    inv[7] = a[0]*a[6]*a[11] - a[0]*a[7]*a[10] - a[4]*a[2]*a[11] + a[4]*a[3]*a[10] + a[8]*a[2]*a[7] - a[8]*a[3]*a[6];
    inv[11] = -a[0]*a[5]*a[11] + a[0]*a[7]*a[9] + a[4]*a[1]*a[11] - a[4]*a[3]*a[9] - a[8]*a[1]*a[7] + a[8]*a[3]*a[5];
    inv[15] = a[0]*a[5]*a[10] - a[0]*a[6]*a[9] - a[4]*a[1]*a[10] + a[4]*a[2]*a[9] + a[8]*a[1]*a[6] - a[8]*a[2]*a[5];
    float det = a[0]*inv[0] + a[1]*inv[4] + a[2]*inv[8] + a[3]*inv[12];
    if (std::fabs(det) < 1e-12f) return false;
    const float idet = 1.0f / det;
    for (int i = 0; i < 16; ++i) out.m[i] = inv[i] * idet;
    return true;
}

// ---- Biome tinting (3x3 blended) ----
void biome_rgb(uint8_t bio, bool is_water, float& r, float& g, float& b) {
    if (is_water) {
        r = 0.19f; g = 0.56f; b = 0.86f;
        return;
    }
    switch (bio) {
        case 4:  r = 0.35f; g = 0.72f; b = 0.22f; break;  // Forest
        case 5:  r = 0.36f; g = 0.58f; b = 0.38f; break;  // Taiga
        case 7:  r = 0.45f; g = 0.74f; b = 0.34f; break;  // River
        case 27: r = 0.49f; g = 0.73f; b = 0.33f; break;  // Birch
        default: r = 0.48f; g = 0.79f; b = 0.34f; break;  // Plains
    }
}

uint32_t sample_biome_tint(const ChunkWorld& world, int wx, int wz, bool is_water) {
    float sr = 0, sg = 0, sb = 0;
    for (int dz = -1; dz <= 1; ++dz) {
        for (int dx = -1; dx <= 1; ++dx) {
            float r, g, b;
            biome_rgb(world.get_biome(wx + dx, wz + dz), is_water, r, g, b);
            sr += r; sg += g; sb += b;
        }
    }
    const auto to8 = [](float v) -> uint32_t {
        return static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(v * (255.0f / 9.0f))), 0, 255));
    };
    return to8(sr) | (to8(sg) << 8u) | (to8(sb) << 16u);
}

uint32_t pack_layer_flags(uint16_t layer, uint16_t flags, uint32_t face,
                          bool ao_flip, bool is_cross, bool is_water_top, bool is_bevel = false) {
    return static_cast<uint32_t>(layer) |
           ((static_cast<uint32_t>(flags) & 0xFFu) << 16u) |
           ((face & 0x7u) << 24u) |
           (ao_flip ? (1u << 27u) : 0u) |
           (is_cross ? (1u << 28u) : 0u) |
           (is_water_top ? (1u << 29u) : 0u) |
           (is_bevel ? (1u << 30u) : 0u);
}

inline bool is_vertical_log_state(uint16_t st) {
    const int id = st >> 4;
    return (id == 17 || id == 162) && ((st & 12) == 0);
}

inline bool is_rounded_log_at(const ChunkWorld& world, const BlockPalette& pal,
                              uint16_t st, int wx, int wy, int wz) {
    if (!is_vertical_log_state(st)) return false;
    return !pal.occludes_for_state(world.get_block_state(wx + 1, wy, wz)) &&
           !pal.occludes_for_state(world.get_block_state(wx - 1, wy, wz)) &&
           !pal.occludes_for_state(world.get_block_state(wx, wy, wz + 1)) &&
           !pal.occludes_for_state(world.get_block_state(wx, wy, wz - 1));
}

inline uint32_t hash_block(int x, int y, int z) {
    uint32_t h = static_cast<uint32_t>(x) * 374761393u ^
                 static_cast<uint32_t>(y) * 668265263u ^
                 static_cast<uint32_t>(z) * 2147483647u;
    h = (h ^ (h >> 13u)) * 1274126177u;
    return h ^ (h >> 16u);
}

inline bool is_ao_solid(const ChunkWorld& w, const BlockPalette& pal, int wx, int wy, int wz) {
    const uint16_t st = w.get_block_state(wx, wy, wz);
    return pal.occludes_for_state(st);
}

inline int vertex_ao(bool side1, bool side2, bool corner) {
    if (side1 && side2) return 0;
    return 3 - (side1 ? 1 : 0) - (side2 ? 1 : 0) - (corner ? 1 : 0);
}

inline void sample_corner_light(const ChunkWorld& w, const BlockPalette& pal,
                                int bx, int by, int bz,
                                int sx, int sy, int sz,
                                int nx, int ny, int nz,
                                int& out_sky, int& out_blk, int& out_ao) {
    // 4 samples around the corner on the exposed plane (base + normal)
    const int fx = bx + nx, fy = by + ny, fz = bz + nz;
    int px = 0, py = 0, pz = 0, qx = 0, qy = 0, qz = 0;
    if (nx != 0)      { py = sy; qz = sz; }
    else if (ny != 0) { px = sx; qz = sz; }
    else              { px = sx; py = sy; }

    const bool s1 = is_ao_solid(w, pal, fx + px, fy + py, fz + pz);
    const bool s2 = is_ao_solid(w, pal, fx + qx, fy + qy, fz + qz);
    const bool cr = is_ao_solid(w, pal, fx + px + qx, fy + py + qy, fz + pz + qz);
    out_ao = vertex_ao(s1, s2, cr);

    int sum_sky = w.get_sky_light(fx, fy, fz);
    int sum_blk = w.get_block_light(fx, fy, fz);
    int cnt = 1;
    if (!s1) { sum_sky += w.get_sky_light(fx + px, fy + py, fz + pz); sum_blk += w.get_block_light(fx + px, fy + py, fz + pz); ++cnt; }
    if (!s2) { sum_sky += w.get_sky_light(fx + qx, fy + qy, fz + qz); sum_blk += w.get_block_light(fx + qx, fy + qy, fz + qz); ++cnt; }
    if (!(s1 && s2) && !cr) {
        sum_sky += w.get_sky_light(fx + px + qx, fy + py + qy, fz + pz + qz);
        sum_blk += w.get_block_light(fx + px + qx, fy + py + qy, fz + pz + qz);
        ++cnt;
    }
    out_sky = sum_sky / cnt;
    out_blk = sum_blk / cnt;
}

// Emits a single right-handed CCW face for an axis-aligned box [x0..x1, y0..y1, z0..z1] inside world coords.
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
        default:  // FACE_NEG_Y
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

void emit_full_box(TexturedMeshData& dst_mesh, uint8_t kind, uint16_t st,
                   float x0, float y0, float z0, float x1, float y1, float z1,
                   const BlockPalette& pal, uint32_t sky_blk, uint32_t ao_tint, bool uv_by_world = true) {
    for (uint32_t f = 0; f < 6u; ++f) {
        const uint16_t layer = pal.layer_for_face(st, f);
        if (layer == 0xFFFFu) continue;
        const uint16_t fl = pal.flags_for_face(st, f);
        float du = 1.0f, dv = 1.0f, u0 = 0.0f, v0 = 0.0f;
        if (uv_by_world) {
            if (f == FACE_POS_X || f == FACE_NEG_X) {
                u0 = z0 - std::floor(z0); du = (z1 - z0);
                v0 = 1.0f - (y1 - std::floor(y0)); dv = (y1 - y0);
            } else if (f == FACE_POS_Z || f == FACE_NEG_Z) {
                u0 = x0 - std::floor(x0); du = (x1 - x0);
                v0 = 1.0f - (y1 - std::floor(y0)); dv = (y1 - y0);
            } else {
                u0 = x0 - std::floor(x0); du = (x1 - x0);
                v0 = z0 - std::floor(z0); dv = (z1 - z0);
            }
        }
        auto& dst = (kind == BLK_KIND_CUTOUT) ? dst_mesh.cutout
                  : (kind == BLK_KIND_TRANSLUCENT) ? dst_mesh.translucent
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

// Emits a watertight 3D octagonal chamfered vertical log (c=0.22) with 45° bevel normals & continuous bark UV.
void emit_octagonal_log(const ChunkWorld& world, const BlockPalette& pal,
                        uint16_t st, int wx, int wy, int wz, TexturedMeshData& out) {
    const float fx = static_cast<float>(wx);
    const float fy = static_cast<float>(wy);
    const float fz = static_cast<float>(wz);
    constexpr float c = 0.22f;
    const float x0 = fx, x1 = fx + 1.0f, z0 = fz, z1 = fz + 1.0f;
    const float xa = fx + c, xb = fx + 1.0f - c;
    const float za = fz + c, zb = fz + 1.0f - c;
    const uint16_t side_layer = pal.layer_for_face(st, FACE_POS_Z);
    const uint16_t side_flags = pal.flags_for_face(st, FACE_POS_Z);
    if (side_layer == 0xFFFFu) return;

    const float flat_w = 1.0f - 2.0f * c;
    const float bev_w = c * 1.41421356f;
    const float inv_perim = 1.0f / (4.0f * flat_w + 4.0f * bev_w);

    auto light_at = [&](int nx, int ny, int nz) -> uint32_t {
        return uniform_light_pack(world.get_sky_light(wx + nx, wy + ny, wz + nz),
                                  world.get_block_light(wx + nx, wy + ny, wz + nz));
    };
    const uint32_t at = uniform_ao_tint(3, 0xFFFFFFu);
    const uint32_t lp_px = light_at(1, 0, 0), lp_nx = light_at(-1, 0, 0);
    const uint32_t lp_pz = light_at(0, 0, 1), lp_nz = light_at(0, 0, -1);

    struct Seg {
        float px, pz, dux, duz, w;
        uint32_t dir_bits;
        bool is_bevel;
        uint32_t bucket;
        uint32_t lp;
    };
    const Seg segs[8] = {
        {x1, zb,    0.0f, -flat_w, flat_w, FACE_POS_X, false, 0, lp_px},  // +X
        {xb, z1,       c,      -c,  bev_w,         0u,  true, 6, lp_px},  // +X,+Z (dir 6)
        {xa, z1,  flat_w,    0.0f, flat_w, FACE_POS_Z, false, 4, lp_pz},  // +Z
        {x0, zb,       c,       c,  bev_w,         1u,  true, 6, lp_nx},  // -X,+Z (dir 7)
        {x0, za,    0.0f,  flat_w, flat_w, FACE_NEG_X, false, 1, lp_nx},  // -X
        {xa, z0,      -c,       c,  bev_w,         2u,  true, 6, lp_nz},  // -X,-Z (dir 8)
        {xb, z0, -flat_w,    0.0f, flat_w, FACE_NEG_Z, false, 5, lp_nz},  // -Z
        {x1, za,      -c,      -c,  bev_w,         3u,  true, 6, lp_px},  // +X,-Z (dir 9)
    };
    float u_run = 0.0f;
    for (int i = 0; i < 8; ++i) {
        const Seg& s = segs[i];
        TexturedQuad q{};
        q.p0[0] = s.px; q.p0[1] = fy + 1.0f; q.p0[2] = s.pz;
        q.du[0] = s.dux; q.du[1] = 0.0f; q.du[2] = s.duz;
        q.dv[0] = 0.0f; q.dv[1] = -1.0f; q.dv[2] = 0.0f;
        q.layer_flags = pack_layer_flags(side_layer, side_flags, s.dir_bits, false, false, false, s.is_bevel);
        q.sky_blk = s.lp;
        q.ao_tint = at;
        const float du_uv = s.w * inv_perim;
        q.uv0[0] = u_run; q.uv0[1] = 0.0f;
        q.uv_size[0] = du_uv; q.uv_size[1] = 1.0f;
        out.op_face[s.bucket].push_back(q);
        u_run += du_uv;
    }

    // Watertight octagonal top & bottom caps when not joined to another vertical log
    const uint16_t top_st = world.get_block_state(wx, wy + 1, wz);
    if (!is_vertical_log_state(top_st) && !pal.occludes_for_state(top_st)) {
        const uint16_t tl = pal.layer_for_face(st, FACE_POS_Y);
        const uint16_t tf = pal.flags_for_face(st, FACE_POS_Y);
        if (tl != 0xFFFFu) {
            const uint32_t tlp = light_at(0, 1, 0);
            emit_box_face(out.op_face[FACE_POS_Y], xa, fy, z0, xb, fy + 1.0f, z1, FACE_POS_Y, tl, tf, tlp, at, c, 0.0f, flat_w, 1.0f);
            emit_box_face(out.op_face[FACE_POS_Y], x0, fy, za, xa, fy + 1.0f, zb, FACE_POS_Y, tl, tf, tlp, at, 0.0f, c, c, flat_w);
            emit_box_face(out.op_face[FACE_POS_Y], xb, fy, za, x1, fy + 1.0f, zb, FACE_POS_Y, tl, tf, tlp, at, 1.0f - c, c, c, flat_w);
        }
    }
    const uint16_t bot_st = world.get_block_state(wx, wy - 1, wz);
    if (!is_vertical_log_state(bot_st) && !pal.occludes_for_state(bot_st)) {
        const uint16_t bl = pal.layer_for_face(st, FACE_NEG_Y);
        const uint16_t bf = pal.flags_for_face(st, FACE_NEG_Y);
        if (bl != 0xFFFFu) {
            const uint32_t blp = light_at(0, -1, 0);
            emit_box_face(out.op_face[FACE_NEG_Y], xa, fy, z0, xb, fy + 1.0f, z1, FACE_NEG_Y, bl, bf, blp, at, c, 0.0f, flat_w, 1.0f);
            emit_box_face(out.op_face[FACE_NEG_Y], x0, fy, za, xa, fy + 1.0f, zb, FACE_NEG_Y, bl, bf, blp, at, 0.0f, c, c, flat_w);
            emit_box_face(out.op_face[FACE_NEG_Y], xb, fy, za, x1, fy + 1.0f, zb, FACE_NEG_Y, bl, bf, blp, at, 1.0f - c, c, c, flat_w);
        }
    }
}

// Compute 4-corner smooth AO, SkyLight, BlockLight for one face of voxel (wx, wy, wz)
void compute_face_lighting(const ChunkWorld& world, const BlockPalette& pal,
                           int wx, int wy, int wz, uint32_t face, uint32_t tint_rgb,
                           uint32_t& out_sky_blk, uint32_t& out_ao_tint, bool& out_flip) {
    static constexpr int kN[6][3] = {
        {1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}
    };
    // Corner signs matching emit_box_face: 0=(0,0), 1=(0,1), 2=(1,0), 3=(1,1)
    static constexpr int kS[6][4][3] = {
        // +X: u=-Z, v=-Y
        {{0, +1, +1}, {0, -1, +1}, {0, +1, -1}, {0, -1, -1}},
        // -X: u=+Z, v=-Y
        {{0, +1, -1}, {0, -1, -1}, {0, +1, +1}, {0, -1, +1}},
        // +Y: u=+X, v=+Z
        {{-1, 0, -1}, {-1, 0, +1}, {+1, 0, -1}, {+1, 0, +1}},
        // -Y: u=+X, v=-Z
        {{-1, 0, +1}, {-1, 0, -1}, {+1, 0, +1}, {+1, 0, -1}},
        // +Z: u=+X, v=-Y
        {{-1, +1, 0}, {-1, -1, 0}, {+1, +1, 0}, {+1, -1, 0}},
        // -Z: u=-X, v=-Y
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

bool cube_face_visible(const ChunkWorld& world, const BlockPalette& pal,
                       uint16_t self_st, uint8_t self_kind,
                       int nx, int ny, int nz) {
    const uint16_t nst = world.get_block_state(nx, ny, nz);
    const uint8_t nkind = pal.kind_for_state(nst);
    if (nkind == BLK_KIND_AIR) return true;
    if (self_kind == BLK_KIND_OPAQUE) {
        return !pal.occludes_for_state(nst);
    }
    if (self_kind == BLK_KIND_CUTOUT) {
        if (pal.occludes_for_state(nst)) return false;
        const int sid = self_st >> 4;
        const int nid = nst >> 4;
        // Cull shared interior faces inside thick leaf canopies (preserves outer bushy silhouette, ~5x faster!)
        if ((sid == 18 || sid == 161) && (nid == 18 || nid == 161)) return false;
        if (sid == 20 && nid == 20) return false;
        return true;
    }
    // Translucent (water, stained glass, ice)
    if (pal.occludes_for_state(nst)) return false;
    return (nst >> 4) != (self_st >> 4);
}

// Fast CPU mipmap downsampler (sRGB-correct for albedo, unit-normal renormalized for normal)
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
            const uint32_t sx0 = std::min(x * 2u, sw - 1u);
            const uint32_t sx1 = std::min(x * 2u + 1u, sw - 1u);
            const uint32_t sy0 = std::min(y * 2u, sh - 1u);
            const uint32_t sy1 = std::min(y * 2u + 1u, sh - 1u);
            const uint8_t* p00 = src + (sy0 * sw + sx0) * 4u;
            const uint8_t* p10 = src + (sy0 * sw + sx1) * 4u;
            const uint8_t* p01 = src + (sy1 * sw + sx0) * 4u;
            const uint8_t* p11 = src + (sy1 * sw + sx1) * 4u;
            uint8_t* out = dst + (y * dw + x) * 4u;
            if (is_srgb) {
                for (int c = 0; c < 3; ++c) {
                    const float avg = 0.25f * (srgb_to_lin(p00[c]) + srgb_to_lin(p10[c]) +
                                               srgb_to_lin(p01[c]) + srgb_to_lin(p11[c]));
                    out[c] = lin_to_srgb(avg);
                }
                out[3] = static_cast<uint8_t>((p00[3] + p10[3] + p01[3] + p11[3] + 2u) >> 2u);
            } else if (is_normal) {
                float nx = 0, ny = 0, nz = 0, ao = 0, h = 0;
                const uint8_t* ps[4] = {p00, p10, p01, p11};
                for (int i = 0; i < 4; ++i) {
                    const float tx = ps[i][0] / 127.5f - 1.0f;
                    const float ty = ps[i][1] / 127.5f - 1.0f;
                    const float tz = std::sqrt(std::max(0.0f, 1.0f - tx * tx - ty * ty));
                    nx += tx; ny += ty; nz += tz;
                    ao += ps[i][2]; h += ps[i][3];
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

void compute_sun_and_sky(float time_ticks, Vec3& sun_dir, Vec3& sun_col,
                         Vec3& sky_zen, Vec3& sky_hor, Vec3& ground_col, float& day_factor) {
    // MC ticks: 0=sunrise(6am), 6000=noon, 12000=sunset, 18000=midnight
    const float t = std::fmod(std::max(0.0f, time_ticks), 24000.0f) / 24000.0f;
    const float ang = t * 2.0f * kPi;
    // Flattering 3/4 front-raking sun azimuth lighting both +X and -Z cottage/cliff faces
    sun_dir = normalize({std::cos(ang) * 0.68f, std::sin(ang), -0.58f});
    const float h = sun_dir.y;
    day_factor = std::clamp((h + 0.08f) / 0.35f, 0.0f, 1.0f);
    const float sunset = std::clamp(1.0f - std::fabs(h - 0.12f) / 0.30f, 0.0f, 1.0f) *
                         std::clamp((h + 0.15f) / 0.15f, 0.0f, 1.0f);

    if (day_factor > 0.05f) {
        // Blend vivid crisp daylight with golden sunrise/sunset
        const Vec3 day_zen{0.05f, 0.20f, 0.72f};
        const Vec3 day_hor{0.42f, 0.62f, 0.88f};
        const Vec3 gold_zen{0.11f, 0.16f, 0.42f};
        const Vec3 gold_hor{1.15f, 0.45f, 0.18f};
        const Vec3 night_zen{0.008f, 0.015f, 0.042f};
        const Vec3 night_hor{0.022f, 0.036f, 0.075f};

        Vec3 zen{
            day_zen.x * (1 - sunset) + gold_zen.x * sunset,
            day_zen.y * (1 - sunset) + gold_zen.y * sunset,
            day_zen.z * (1 - sunset) + gold_zen.z * sunset,
        };
        Vec3 hor{
            day_hor.x * (1 - sunset) + gold_hor.x * sunset,
            day_hor.y * (1 - sunset) + gold_hor.y * sunset,
            day_hor.z * (1 - sunset) + gold_hor.z * sunset,
        };
        sky_zen = night_zen * (1 - day_factor) + zen * day_factor;
        sky_hor = night_hor * (1 - day_factor) + hor * day_factor;

        const Vec3 day_sun{2.35f, 2.20f, 1.95f};
        const Vec3 gold_sun{2.60f, 1.15f, 0.45f};
        sun_col = (day_sun * (1 - sunset) + gold_sun * sunset) * day_factor;
        ground_col = Vec3{0.14f, 0.13f, 0.10f} * day_factor + Vec3{0.01f, 0.012f, 0.02f};
    } else {
        // Cool moonlit night
        sky_zen = {0.007f, 0.014f, 0.042f};
        sky_hor = {0.020f, 0.034f, 0.074f};
        sun_dir = normalize(Vec3{-sun_dir.x, std::max(0.25f, -sun_dir.y), -sun_dir.z});
        sun_col = {0.18f, 0.25f, 0.44f};
        ground_col = {0.008f, 0.010f, 0.018f};
    }
}

}  // namespace

bool load_ss2pack_meta(const std::string& path, BlockPalette& pal, Ss2PackMeta& out_meta) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) {
        std::fprintf(stderr, "[ss2pack] Cannot open %s\n", path.c_str());
        return false;
    }
    struct Header {
        char magic[4];
        uint32_t version;
        uint32_t tile_res;
        uint32_t layer_count;
    } hdr{};
    if (std::fread(&hdr, 1, sizeof(hdr), f) != sizeof(hdr) ||
        std::memcmp(hdr.magic, "SS2P", 4) != 0 || hdr.version != 1u ||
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
    std::fclose(f);
    out_meta.tile_res = hdr.tile_res;
    out_meta.layer_count = hdr.layer_count;
    out_meta.path = path;
    return true;
}

void build_textured_section_mesh(
    const ChunkWorld& world,
    int32_t cx, int32_t sy, int32_t cz,
    const BlockPalette& pal,
    TexturedMeshData& out) {
    const ChunkColumn16* col = world.find_chunk(cx, cz);
    if (!col || !col->sections[sy]) return;
    const int base_x = cx << 4;
    const int base_y = sy << 4;
    const int base_z = cz << 4;

    auto pick_face_dst = [&](uint8_t kind, uint32_t face) -> std::vector<TexturedQuad>& {
        if (kind == BLK_KIND_CUTOUT) return out.cutout;
        if (kind == BLK_KIND_TRANSLUCENT) return out.translucent;
        return out.op_face[face];
    };

    // Simple 2D greedy mask for cube faces per slice
    struct MaskKey {
        uint16_t layer = 0xFFFFu;
        uint16_t flags = 0;
        uint32_t sky_blk = 0;
        uint32_t ao_tint = 0;
        bool ao_flip = false;
        bool operator==(const MaskKey& o) const {
            return layer == o.layer && flags == o.flags && sky_blk == o.sky_blk &&
                   ao_tint == o.ao_tint && ao_flip == o.ao_flip;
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
                    const uint16_t st = col->get_state(lx, base_y + ly, lz);
                    if (st == 0u) continue;
                    if (pal.shape_for_state(st) != SHAPE_CUBE) continue;
                    const uint8_t kind = pal.kind_for_state(st);
                    if (kind == BLK_KIND_AIR) continue;
                    const int wx = base_x + lx, wy = base_y + ly, wz = base_z + lz;
                    if (is_rounded_log_at(world, pal, st, wx, wy, wz)) continue;
                    uint16_t layer = pal.layer_for_face(st, face);
                    if (layer == 0xFFFFu) continue;
                    if (face == FACE_NEG_Y && wy <= 48 && world.get_block_state(wx, wy - 1, wz) == 0u) continue;
                    if (!cube_face_visible(world, pal, st, kind, wx + nx, wy + ny, wz + nz)) continue;

                    uint16_t fl = pal.flags_for_face(st, face);
                    // Connected Grass (BetterGrassify): grass side meeting grass below uses grassy top texture
                    if ((st >> 4) == 2 && face != FACE_POS_Y && face != FACE_NEG_Y &&
                        (world.get_block_state(wx + nx, wy - 1, wz + nz) >> 4) == 2) {
                        const uint16_t top_layer = pal.layer_for_face(st, FACE_POS_Y);
                        if (top_layer != 0xFFFFu) {
                            layer = top_layer;
                            fl = pal.flags_for_face(st, FACE_POS_Y);
                        }
                    }
                    uint32_t tint = 0xFFFFFFu;
                    if ((fl & (TEX_FLAG_BIOME_TINT | TEX_FLAG_GRASS_SIDE_OVERLAY)) != 0u) {
                        tint = sample_biome_tint(world, wx, wz, (fl & TEX_FLAG_WATER) != 0u);
                    }
                    MaskKey mk{};
                    mk.layer = layer;
                    mk.flags = fl;
                    compute_face_lighting(world, pal, wx, wy, wz, face, tint, mk.sky_blk, mk.ao_tint, mk.ao_flip);
                    const int idx = v * 16 + u;
                    mask[idx] = mk;
                    kinds[idx] = kind;
                    any = true;
                }
            }
            if (!any) continue;
            for (int v = 0; v < 16; ++v) {
                for (int u = 0; u < 16; ) {
                    const int i0 = v * 16 + u;
                    if (kinds[i0] == BLK_KIND_AIR) { ++u; continue; }
                    const MaskKey& key = mask[i0];
                    const uint8_t kind = kinds[i0];
                    // Don't greedy-merge faces whose corners have varying AO/light (avoids diagonal stretching)
                    const uint32_t s0 = key.sky_blk & 0xFu;
                    const uint32_t b0 = (key.sky_blk >> 16u) & 0xFu;
                    const uint32_t a0 = key.ao_tint & 0x3u;
                    const bool uniform_corner =
                        (key.sky_blk == ((s0 | (s0 << 4) | (s0 << 8) | (s0 << 12)) | ((b0 | (b0 << 4) | (b0 << 8) | (b0 << 12)) << 16))) &&
                        ((key.ao_tint & 0xFFu) == (a0 | (a0 << 2) | (a0 << 4) | (a0 << 6)));
                    int w = 1, h = 1;
                    if (uniform_corner) {
                        while (u + w < 16 && kinds[i0 + w] == kind && mask[i0 + w] == key) ++w;
                        bool grow = true;
                        while (v + h < 16 && grow) {
                            for (int k = 0; k < w; ++k) {
                                const int ik = (v + h) * 16 + u + k;
                                if (kinds[ik] != kind || !(mask[ik] == key)) { grow = false; break; }
                            }
                            if (grow) ++h;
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
                    emit_box_face(
                        pick_face_dst(kind, face),
                        static_cast<float>(base_x + lx0), static_cast<float>(base_y + ly0), static_cast<float>(base_z + lz0),
                        static_cast<float>(base_x + lx1), static_cast<float>(base_y + ly1), static_cast<float>(base_z + lz1),
                        face, key.layer, key.flags, key.sky_blk, key.ao_tint,
                        0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), key.ao_flip, false);
                    for (int dy = 0; dy < h; ++dy) {
                        for (int dx = 0; dx < w; ++dx) {
                            kinds[(v + dy) * 16 + u + dx] = BLK_KIND_AIR;
                        }
                    }
                    u += w;
                }
            }
        }
    }

    // 1b. Non-blocky native geometry: 3D octagonal logs, bushy multi-plane leaves, short-grass meadow tufts
    const uint16_t short_grass_layer = pal.layer_for_face((31u << 4) | 1u, FACE_POS_Z);
    const uint16_t short_grass_flags = pal.flags_for_face((31u << 4) | 1u, FACE_POS_Z);
    for (int ly = 0; ly < 16; ++ly) {
        const int wy = base_y + ly;
        for (int lz = 0; lz < 16; ++lz) {
            const int wz = base_z + lz;
            for (int lx = 0; lx < 16; ++lx) {
                const int wx = base_x + lx;
                const uint16_t st = col->get_state(lx, wy, lz);
                if (st == 0u) continue;
                const int bid = st >> 4;
                if (is_rounded_log_at(world, pal, st, wx, wy, wz)) {
                    emit_octagonal_log(world, pal, st, wx, wy, wz, out);
                } else if (bid == 18 || bid == 161) {
                    // Better Leaves: exposed outer leaves emit 1 deterministic angled overflowing cross-card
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
                            const float ca = std::cos(ang) * 0.72f;
                            const float sa = std::sin(ang) * 0.72f;
                            const float cx = static_cast<float>(wx) + 0.5f + ((static_cast<float>((h >> 8u) & 0xFu) / 15.0f) - 0.5f) * 0.14f;
                            const float cy = static_cast<float>(wy) + 0.5f + ((static_cast<float>((h >> 12u) & 0xFu) / 15.0f) - 0.5f) * 0.12f;
                            const float cz = static_cast<float>(wz) + 0.5f + ((static_cast<float>((h >> 16u) & 0xFu) / 15.0f) - 0.5f) * 0.14f;
                            const float half_h = 0.72f;
                            const uint32_t lt = uniform_light_pack(world.get_sky_light(wx, wy, wz), world.get_block_light(wx, wy, wz));
                            const uint32_t at = uniform_ao_tint(3, sample_biome_tint(world, wx, wz, false));
                            TexturedQuad qc{};
                            qc.p0[0] = cx - ca; qc.p0[1] = cy + half_h; qc.p0[2] = cz - sa;
                            qc.du[0] = ca * 2.0f; qc.du[1] = 0.0f; qc.du[2] = sa * 2.0f;
                            qc.dv[0] = 0.0f; qc.dv[1] = -half_h * 2.0f; qc.dv[2] = 0.0f;
                            qc.layer_flags = pack_layer_flags(lyr, lfl, FACE_POS_Z, false, true, false);
                            qc.sky_blk = lt; qc.ao_tint = at;
                            qc.uv0[0] = 0.0f; qc.uv0[1] = 0.0f; qc.uv_size[0] = 1.0f; qc.uv_size[1] = 1.0f;
                            out.flora.push_back(qc);
                        }
                    }
                } else if (bid == 2 && short_grass_layer != 0xFFFFu &&
                           world.get_block_state(wx, wy + 1, wz) == 0u) {
                    const uint32_t h = hash_block(wx, wy, wz);
                    const bool is_edge =
                        (world.get_block_state(wx + 1, wy, wz) == 0u) ||
                        (world.get_block_state(wx - 1, wy, wz) == 0u) ||
                        (world.get_block_state(wx, wy, wz + 1) == 0u) ||
                        (world.get_block_state(wx, wy, wz - 1) == 0u);
                    if ((is_edge && (h & 1u) == 0u) || (h % 7u) == 0u) {
                        const float fx = static_cast<float>(wx);
                        const float fy = static_cast<float>(wy + 1);
                        const float fz = static_cast<float>(wz);
                        const float ang = static_cast<float>(h & 0xFFu) * (6.2831853f / 256.0f);
                        const float ca = std::cos(ang) * 0.36f;
                        const float sa = std::sin(ang) * 0.36f;
                        const float cx = fx + 0.5f + ((static_cast<float>((h >> 8u) & 0xFu) / 15.0f) - 0.5f) * 0.20f;
                        const float cz = fz + 0.5f + ((static_cast<float>((h >> 12u) & 0xFu) / 15.0f) - 0.5f) * 0.20f;
                        const float th = 0.34f + static_cast<float>((h >> 16u) & 0xFu) * 0.008f;
                        const uint32_t lf = pack_layer_flags(short_grass_layer, short_grass_flags, FACE_POS_Z, false, true, false);
                        const uint32_t lt = uniform_light_pack(world.get_sky_light(wx, wy + 1, wz), world.get_block_light(wx, wy + 1, wz));
                        const uint32_t at = uniform_ao_tint(3, sample_biome_tint(world, wx, wz, false));
                        TexturedQuad q1{};
                        q1.p0[0] = cx - ca; q1.p0[1] = fy + th; q1.p0[2] = cz - sa;
                        q1.du[0] = ca * 2.0f; q1.du[1] = 0.0f; q1.du[2] = sa * 2.0f;
                        q1.dv[0] = 0.0f; q1.dv[1] = -th; q1.dv[2] = 0.0f;
                        q1.layer_flags = lf; q1.sky_blk = lt; q1.ao_tint = at;
                        q1.uv0[0] = 0.0f; q1.uv0[1] = 0.0f; q1.uv_size[0] = 1.0f; q1.uv_size[1] = 1.0f;
                        out.flora.push_back(q1);
                    }
                }
            }
        }
    }

    // 2. Non-cube rich shapes: water, cross flora, slabs, stairs, torches, fences, panes, carpets, snow layers, lily pads
    for (int ly = 0; ly < 16; ++ly) {
        const int wy = base_y + ly;
        for (int lz = 0; lz < 16; ++lz) {
            const int wz = base_z + lz;
            for (int lx = 0; lx < 16; ++lx) {
                const int wx = base_x + lx;
                const uint16_t st = col->get_state(lx, wy, lz);
                if (st == 0u) continue;
                const uint8_t shape = pal.shape_for_state(st);
                if (shape == SHAPE_CUBE) continue;
                const uint8_t kind = pal.kind_for_state(st);
                if (kind == BLK_KIND_AIR) continue;
                const int meta = st & 0xF;
                const uint16_t base_layer = pal.layer_for_face(st, FACE_POS_Z);
                if (base_layer == 0xFFFFu) continue;
                const uint16_t fl = pal.flags_for_face(st, FACE_POS_Z);
                const float fx = static_cast<float>(wx);
                const float fy = static_cast<float>(wy);
                const float fz = static_cast<float>(wz);
                const int sky = world.get_sky_light(wx, wy, wz);
                const int blk = world.get_block_light(wx, wy, wz);
                const uint32_t tint = ((fl & TEX_FLAG_BIOME_TINT) != 0u)
                    ? sample_biome_tint(world, wx, wz, (fl & TEX_FLAG_WATER) != 0u)
                    : 0xFFFFFFu;
                const uint32_t lp = uniform_light_pack(sky, blk);
                const uint32_t at = uniform_ao_tint(3, tint);

                switch (shape) {
                    case SHAPE_WATER: {
                        const uint16_t above = world.get_block_state(wx, wy + 1, wz);
                        const bool air_above = ((above >> 4) != 8 && (above >> 4) != 9);
                        const float top_y = air_above ? (fy + 0.875f) : (fy + 1.0f);
                        for (uint32_t f = 0; f < 6u; ++f) {
                            const int nx = wx + kN[f][0], ny = wy + kN[f][1], nz = wz + kN[f][2];
                            const uint16_t nst = world.get_block_state(nx, ny, nz);
                            if ((nst >> 4) == 8 || (nst >> 4) == 9) continue;
                            if (f == FACE_NEG_Y && nst != 0u) continue;
                            if (f != FACE_POS_Y && pal.occludes_for_state(nst)) continue;
                            const uint32_t wlp = uniform_light_pack(world.get_sky_light(nx, ny, nz), world.get_block_light(nx, ny, nz));
                            emit_box_face(pick_face_dst(kind, f), fx, fy, fz, fx + 1.0f, top_y, fz + 1.0f,
                                          f, pal.layer_for_face(st, f), pal.flags_for_face(st, f),
                                          (f == FACE_POS_Y) ? wlp : lp, at,
                                          0.0f, 0.0f, 1.0f, 1.0f, false, (f == FACE_POS_Y) && air_above);
                        }
                        break;
                    }
                    case SHAPE_CROSS: {
                        const uint32_t h = hash_block(wx, wy, wz);
                        const float jx = (static_cast<float>(h & 0xFFu) / 255.0f - 0.5f) * 0.22f;
                        const float jz = (static_cast<float>((h >> 8u) & 0xFFu) / 255.0f - 0.5f) * 0.22f;
                        const float cx0 = fx + 0.15f + jx, cx1 = fx + 0.85f + jx;
                        const float cz0 = fz + 0.15f + jz, cz1 = fz + 0.85f + jz;
                        const float y_top = ((st >> 4) == 175) ? (fy + 1.0f) : (fy + 0.92f);
                        const uint32_t lf = pack_layer_flags(base_layer, fl, FACE_POS_Z, false, true, false);
                        TexturedQuad q1{};
                        q1.p0[0] = cx0; q1.p0[1] = y_top; q1.p0[2] = cz0;
                        q1.du[0] = cx1 - cx0; q1.du[1] = 0; q1.du[2] = cz1 - cz0;
                        q1.dv[0] = 0; q1.dv[1] = -(y_top - fy); q1.dv[2] = 0;
                        q1.layer_flags = lf; q1.sky_blk = lp; q1.ao_tint = at;
                        q1.uv0[0] = 0; q1.uv0[1] = 0; q1.uv_size[0] = 1; q1.uv_size[1] = 1;
                        out.flora.push_back(q1);
                        TexturedQuad q2{};
                        q2.p0[0] = cx1; q2.p0[1] = y_top; q2.p0[2] = cz0;
                        q2.du[0] = cx0 - cx1; q2.du[1] = 0; q2.du[2] = cz1 - cz0;
                        q2.dv[0] = 0; q2.dv[1] = -(y_top - fy); q2.dv[2] = 0;
                        q2.layer_flags = lf; q2.sky_blk = lp; q2.ao_tint = at;
                        q2.uv0[0] = 0; q2.uv0[1] = 0; q2.uv_size[0] = 1; q2.uv_size[1] = 1;
                        out.flora.push_back(q2);
                        break;
                    }
                    case SHAPE_SLAB_BOTTOM:
                        emit_full_box(out, kind, st, fx, fy, fz, fx + 1.0f, fy + 0.5f, fz + 1.0f, pal, lp, at);
                        break;
                    case SHAPE_SLAB_TOP:
                        emit_full_box(out, kind, st, fx, fy + 0.5f, fz, fx + 1.0f, fy + 1.0f, fz + 1.0f, pal, lp, at);
                        break;
                    case SHAPE_STAIR: {
                        const bool upside_down = (meta & 4) != 0;
                        const int dir = meta & 3;  // 0:+X, 1:-X, 2:+Z, 3:-Z
                        if (!upside_down) {
                            emit_full_box(out, kind, st, fx, fy, fz, fx + 1.0f, fy + 0.5f, fz + 1.0f, pal, lp, at);
                            if (dir == 0)      emit_full_box(out, kind, st, fx + 0.5f, fy + 0.5f, fz, fx + 1.0f, fy + 1.0f, fz + 1.0f, pal, lp, at);
                            else if (dir == 1) emit_full_box(out, kind, st, fx, fy + 0.5f, fz, fx + 0.5f, fy + 1.0f, fz + 1.0f, pal, lp, at);
                            else if (dir == 2) emit_full_box(out, kind, st, fx, fy + 0.5f, fz + 0.5f, fx + 1.0f, fy + 1.0f, fz + 1.0f, pal, lp, at);
                            else               emit_full_box(out, kind, st, fx, fy + 0.5f, fz, fx + 1.0f, fy + 1.0f, fz + 0.5f, pal, lp, at);
                        } else {
                            emit_full_box(out, kind, st, fx, fy + 0.5f, fz, fx + 1.0f, fy + 1.0f, fz + 1.0f, pal, lp, at);
                            if (dir == 0)      emit_full_box(out, kind, st, fx + 0.5f, fy, fz, fx + 1.0f, fy + 0.5f, fz + 1.0f, pal, lp, at);
                            else if (dir == 1) emit_full_box(out, kind, st, fx, fy, fz, fx + 0.5f, fy + 0.5f, fz + 1.0f, pal, lp, at);
                            else if (dir == 2) emit_full_box(out, kind, st, fx, fy, fz + 0.5f, fx + 1.0f, fy + 0.5f, fz + 1.0f, pal, lp, at);
                            else               emit_full_box(out, kind, st, fx, fy, fz, fx + 1.0f, fy + 0.5f, fz + 0.5f, pal, lp, at);
                        }
                        break;
                    }
                    case SHAPE_TORCH: {
                        const uint32_t tlp = uniform_light_pack(15, 15);
                        emit_full_box(out, kind, st, fx + 0.4375f, fy, fz + 0.4375f,
                                      fx + 0.5625f, fy + 0.625f, fz + 0.5625f, pal, tlp, at, false);
                        break;
                    }
                    case SHAPE_FENCE: {
                        emit_full_box(out, kind, st, fx + 0.375f, fy, fz + 0.375f,
                                      fx + 0.625f, fy + 1.0f, fz + 0.625f, pal, lp, at);
                        auto conn = [&](int dx, int dz) -> bool {
                            const uint16_t nst = world.get_block_state(wx + dx, wy, wz + dz);
                            return pal.shape_for_state(nst) == SHAPE_FENCE || pal.occludes_for_state(nst);
                        };
                        if (conn(1, 0)) {
                            emit_full_box(out, kind, st, fx + 0.625f, fy + 0.75f, fz + 0.4375f, fx + 1.0f, fy + 0.9375f, fz + 0.5625f, pal, lp, at);
                            emit_full_box(out, kind, st, fx + 0.625f, fy + 0.375f, fz + 0.4375f, fx + 1.0f, fy + 0.5625f, fz + 0.5625f, pal, lp, at);
                        }
                        if (conn(-1, 0)) {
                            emit_full_box(out, kind, st, fx, fy + 0.75f, fz + 0.4375f, fx + 0.375f, fy + 0.9375f, fz + 0.5625f, pal, lp, at);
                            emit_full_box(out, kind, st, fx, fy + 0.375f, fz + 0.4375f, fx + 0.375f, fy + 0.5625f, fz + 0.5625f, pal, lp, at);
                        }
                        if (conn(0, 1)) {
                            emit_full_box(out, kind, st, fx + 0.4375f, fy + 0.75f, fz + 0.625f, fx + 0.5625f, fy + 0.9375f, fz + 1.0f, pal, lp, at);
                            emit_full_box(out, kind, st, fx + 0.4375f, fy + 0.375f, fz + 0.625f, fx + 0.5625f, fy + 0.5625f, fz + 1.0f, pal, lp, at);
                        }
                        if (conn(0, -1)) {
                            emit_full_box(out, kind, st, fx + 0.4375f, fy + 0.75f, fz, fx + 0.5625f, fy + 0.9375f, fz + 0.375f, pal, lp, at);
                            emit_full_box(out, kind, st, fx + 0.4375f, fy + 0.375f, fz, fx + 0.5625f, fy + 0.5625f, fz + 0.375f, pal, lp, at);
                        }
                        break;
                    }
                    case SHAPE_PANE: {
                        emit_full_box(out, kind, st, fx + 0.4375f, fy, fz, fx + 0.5625f, fy + 1.0f, fz + 1.0f, pal, lp, at);
                        break;
                    }
                    case SHAPE_CARPET:
                        emit_full_box(out, kind, st, fx, fy, fz, fx + 1.0f, fy + 0.0625f, fz + 1.0f, pal, lp, at);
                        break;
                    case SHAPE_SNOW_LAYER: {
                        const float h = static_cast<float>((meta & 7) + 1) / 8.0f;
                        emit_full_box(out, kind, st, fx, fy, fz, fx + 1.0f, fy + h, fz + 1.0f, pal, lp, at);
                        break;
                    }
                    case SHAPE_LILY:
                        emit_box_face(pick_face_dst(kind, FACE_POS_Y), fx, fy, fz, fx + 1.0f, fy + 0.02f, fz + 1.0f,
                                      FACE_POS_Y, base_layer, fl, lp, at, 0, 0, 1, 1);
                        break;
                    default:
                        break;
                }
            }
        }
    }
}

TexturedWorldRenderer::~TexturedWorldRenderer() {
    destroy();
}

bool TexturedWorldRenderer::create_shaders() {
    auto load_wu = [](uint32_t prog, WorldUniforms& u) {
        u.vp = gl::glGetUniformLocation(prog, "uViewProj");
        u.eye = gl::glGetUniformLocation(prog, "uEyePos");
        u.sun_dir = gl::glGetUniformLocation(prog, "uSunDir");
        u.sun_col = gl::glGetUniformLocation(prog, "uSunColor");
        u.sky_zen = gl::glGetUniformLocation(prog, "uSkyZenith");
        u.sky_hor = gl::glGetUniformLocation(prog, "uSkyHorizon");
        u.ground_col = gl::glGetUniformLocation(prog, "uGroundBounce");
        u.time = gl::glGetUniformLocation(prog, "uTime");
        u.fog_params = gl::glGetUniformLocation(prog, "uFogParams");
        u.torch_flicker = gl::glGetUniformLocation(prog, "uTorchFlicker");
    };

    op_prog_ = gl::build_or_load_cached_program("tworld_op_v6", kWorldOpaqueVS, kWorldOpaqueFS);
    if (!op_prog_) return false;
    load_wu(op_prog_, op_u_);

    cu_prog_ = gl::build_or_load_cached_program("tworld_cu_v4", kWorldCutoutVS, kWorldCutoutFS);
    if (!cu_prog_) return false;
    load_wu(cu_prog_, cu_u_);

    tr_prog_ = gl::build_or_load_cached_program("tworld_tr_v6", kWorldTranslucentVS, kWorldTranslucentFS);
    if (!tr_prog_) return false;
    load_wu(tr_prog_, tr_u_);

    sky_prog_ = gl::build_or_load_cached_program("tworld_sky_v5", kSkyVS, kSkyFS);
    if (!sky_prog_) return false;
    s_u_inv_vp_ = gl::glGetUniformLocation(sky_prog_, "uInvVP");
    s_u_eye_ = gl::glGetUniformLocation(sky_prog_, "uEyePos");
    s_u_sun_dir_ = gl::glGetUniformLocation(sky_prog_, "uSunDir");
    s_u_time_ = gl::glGetUniformLocation(sky_prog_, "uTime");
    s_u_zen_ = gl::glGetUniformLocation(sky_prog_, "uSkyZenith");
    s_u_hor_ = gl::glGetUniformLocation(sky_prog_, "uSkyHorizon");
    s_u_day_ = gl::glGetUniformLocation(sky_prog_, "uDayFactor");

    resolve_fxaa_prog_ = gl::build_or_load_cached_program("tworld_resolve_fxaa_v2", kResolveVS, kResolveFxaaFS);
    if (!resolve_fxaa_prog_) return false;
    r_fxaa_inv_res_ = gl::glGetUniformLocation(resolve_fxaa_prog_, "uInvRes");
    r_fxaa_exposure_ = gl::glGetUniformLocation(resolve_fxaa_prog_, "uExposure");

    resolve_fast_prog_ = gl::build_or_load_cached_program("tworld_resolve_fast_v2", kResolveVS, kResolveFastFS);
    if (!resolve_fast_prog_) return false;
    r_fast_exposure_ = gl::glGetUniformLocation(resolve_fast_prog_, "uExposure");
    return true;
}

bool TexturedWorldRenderer::create_hdr_fbo() {
    destroy_hdr_fbo();
    gl::glCreateFramebuffers(1, &hdr_fbo_);
    gl::glCreateTextures(GL_TEXTURE_2D, 1, &hdr_color_tex_);
    gl::glTextureStorage2D(hdr_color_tex_, 1, GL_R11F_G11B10F,
                           static_cast<GLsizei>(win_w_), static_cast<GLsizei>(win_h_));
    gl::glTextureParameteri(hdr_color_tex_, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    gl::glTextureParameteri(hdr_color_tex_, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    gl::glTextureParameteri(hdr_color_tex_, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl::glTextureParameteri(hdr_color_tex_, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    gl::glCreateTextures(GL_TEXTURE_2D, 1, &hdr_depth_tex_);
    gl::glTextureStorage2D(hdr_depth_tex_, 1, GL_DEPTH_COMPONENT24,
                           static_cast<GLsizei>(win_w_), static_cast<GLsizei>(win_h_));
    gl::glNamedFramebufferTexture(hdr_fbo_, GL_COLOR_ATTACHMENT0, hdr_color_tex_, 0);
    gl::glNamedFramebufferTexture(hdr_fbo_, GL_DEPTH_ATTACHMENT, hdr_depth_tex_, 0);
    const GLenum st = gl::glCheckNamedFramebufferStatus(hdr_fbo_, GL_FRAMEBUFFER);
    if (st != GL_FRAMEBUFFER_COMPLETE) {
        std::fprintf(stderr, "[tworld] HDR FBO incomplete: 0x%x\n", st);
        destroy_hdr_fbo();
        return false;
    }
    return true;
}

void TexturedWorldRenderer::destroy_hdr_fbo() {
    if (hdr_fbo_) { gl::glDeleteFramebuffers(1, &hdr_fbo_); hdr_fbo_ = 0; }
    if (hdr_color_tex_) { gl::glDeleteTextures(1, &hdr_color_tex_); hdr_color_tex_ = 0; }
    if (hdr_depth_tex_) { gl::glDeleteTextures(1, &hdr_depth_tex_); hdr_depth_tex_ = 0; }
}

bool TexturedWorldRenderer::upload_pack_textures(const std::string& tex_compress) {
    const uint32_t res = pack_meta_.tile_res;
    const uint32_t layers = pack_meta_.layer_count;
    GLenum alb_fmt = GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT5_EXT;
    GLenum lin_fmt = GL_COMPRESSED_RGBA_S3TC_DXT5_EXT;
    bool is_compressed = true;
    if (tex_compress == "bc7") {
        alb_fmt = GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM;
        lin_fmt = GL_COMPRESSED_RGBA_BPTC_UNORM;
        tex_format_name_ = "bc7";
    } else if (tex_compress == "none") {
        alb_fmt = GL_SRGB8_ALPHA8;
        lin_fmt = GL_RGBA8;
        is_compressed = false;
        tex_format_name_ = "rgba8";
    } else {
        tex_format_name_ = "dxt5";
    }

    // Mip count stops at >= 4x4 for clean block compression
    uint32_t mip_levels = 1;
    uint32_t s = res;
    while (s > 4u) { s >>= 1u; ++mip_levels; }

    auto setup_arr = [&](uint32_t& tex, GLenum fmt, GLint min_filter, float max_aniso) {
        gl::glCreateTextures(GL_TEXTURE_2D_ARRAY, 1, &tex);
        gl::glTextureStorage3D(tex, static_cast<GLsizei>(mip_levels), fmt,
                               static_cast<GLsizei>(res), static_cast<GLsizei>(res),
                               static_cast<GLsizei>(layers));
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

    // Check warm compressed GPU texture cache
    uint64_t hkey = fnv1a_str("SS2_GPUTEX_V1", 14695981039346656037ULL);
    hkey = fnv1a_str(tex_format_name_.c_str(), hkey);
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

    // Stream layer-by-layer from .ss2pack (minimal CPU RAM even at 512x512!)
    FILE* f = std::fopen(pack_meta_.path.c_str(), "rb");
    if (!f) return false;
    const long table_end = 16L + 4096L * 6L * 4L;
    std::fseek(f, table_end, SEEK_SET);

    const size_t base_bytes = static_cast<size_t>(res) * static_cast<size_t>(res) * 4u;
    std::vector<uint8_t> buf_a(base_bytes);
    std::vector<uint8_t> buf_b(base_bytes);

    auto upload_layer_mips = [&](uint32_t tex, uint32_t layer, bool is_srgb, bool is_normal) {
        gl::glTextureSubImage3D(tex, 0, 0, 0, static_cast<GLint>(layer),
                                static_cast<GLsizei>(res), static_cast<GLsizei>(res), 1,
                                GL_RGBA, GL_UNSIGNED_BYTE, buf_a.data());
        uint32_t cur_w = res, cur_h = res;
        uint8_t* src = buf_a.data();
        uint8_t* dst = buf_b.data();
        for (uint32_t lvl = 1; lvl < mip_levels; ++lvl) {
            const uint32_t nw = std::max(1u, cur_w >> 1u);
            const uint32_t nh = std::max(1u, cur_h >> 1u);
            downsample_mip(src, cur_w, cur_h, dst, is_srgb, is_normal);
            gl::glTextureSubImage3D(tex, static_cast<GLint>(lvl), 0, 0, static_cast<GLint>(layer),
                                    static_cast<GLsizei>(nw), static_cast<GLsizei>(nh), 1,
                                    GL_RGBA, GL_UNSIGNED_BYTE, dst);
            std::swap(src, dst);
            cur_w = nw;
            cur_h = nh;
        }
    };

    gl::glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    for (uint32_t l = 0; l < layers; ++l) {
        if (std::fread(buf_a.data(), 1, base_bytes, f) != base_bytes) break;
        upload_layer_mips(albedo_arr_, l, true, false);
        if (std::fread(buf_a.data(), 1, base_bytes, f) != base_bytes) break;
        upload_layer_mips(normal_arr_, l, false, true);
        if (std::fread(buf_a.data(), 1, base_bytes, f) != base_bytes) break;
        upload_layer_mips(spec_arr_, l, false, false);
    }
    std::fclose(f);

    // Save compressed GPU cache atomically (1 mip level at a time to stay well within 3.6 GiB RAM)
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
                    const uint32_t ulw = static_cast<uint32_t>(lw);
                    const uint32_t ulh = static_cast<uint32_t>(lh);
                    const uint32_t usz = static_cast<uint32_t>(sz);
                    std::fwrite(&ulw, 4, 1, cf);
                    std::fwrite(&ulh, 4, 1, cf);
                    std::fwrite(&usz, 4, 1, cf);
                    if (std::fwrite(lvl_buf.data(), 1, usz, cf) != usz) { ok = false; }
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
        const float px = u * static_cast<float>(period);
        const float py = v * static_cast<float>(period);
        const int ix = static_cast<int>(std::floor(px));
        const int iy = static_cast<int>(std::floor(py));
        float fx = px - static_cast<float>(ix);
        float fy = py - static_cast<float>(iy);
        fx = fx * fx * (3.0f - 2.0f * fx);
        fy = fy * fy * (3.0f - 2.0f * fy);
        const int mask = period - 1;
        const int x0 = ix & mask, x1 = (ix + 1) & mask;
        const int y0 = iy & mask, y1 = (iy + 1) & mask;
        const float a = hash2(x0, y0, seed);
        const float b = hash2(x1, y0, seed);
        const float c = hash2(x0, y1, seed);
        const float d = hash2(x1, y1, seed);
        return (a + (b - a) * fx) + ((c + (d - c) * fx) - (a + (b - a) * fx)) * fy;
    };

    // 1. Seamless 256x256 RGBA8 cumulus cloud texture (R=density, GB=finite-diff gradient, A=warp fBM)
    std::vector<float> r_buf(static_cast<size_t>(N) * N);
    std::vector<float> a_buf(static_cast<size_t>(N) * N);
    for (int y = 0; y < N; ++y) {
        const float v = static_cast<float>(y) / static_cast<float>(N);
        for (int x = 0; x < N; ++x) {
            const float u = static_cast<float>(x) / static_cast<float>(N);
            const size_t i = static_cast<size_t>(y) * N + x;
            r_buf[i] = tile_noise(u, v, 4, 11u) * 0.50f +
                       tile_noise(u, v, 8, 23u) * 0.27f +
                       tile_noise(u, v, 16, 37u) * 0.14f +
                       tile_noise(u, v, 32, 53u) * 0.09f;
            a_buf[i] = tile_noise(u + 0.37f, v + 0.19f, 4, 71u) * 0.48f +
                       tile_noise(u + 0.13f, v + 0.61f, 8, 89u) * 0.28f +
                       tile_noise(u, v, 16, 107u) * 0.15f +
                       tile_noise(u, v, 32, 131u) * 0.09f;
        }
    }
    auto to_u8 = [](float v) -> uint8_t {
        return static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(v * 255.0f)), 0, 255));
    };
    std::vector<uint8_t> cloud_px(static_cast<size_t>(N) * N * 4u);
    for (int y = 0; y < N; ++y) {
        const int ym = (y - 2) & (N - 1);
        const int yp = (y + 2) & (N - 1);
        for (int x = 0; x < N; ++x) {
            const int xm = (x - 2) & (N - 1);
            const int xp = (x + 2) & (N - 1);
            const size_t i = static_cast<size_t>(y) * N + x;
            const float gx = (r_buf[static_cast<size_t>(y) * N + xp] - r_buf[static_cast<size_t>(y) * N + xm]) * 1.8f + 0.5f;
            const float gy = (r_buf[static_cast<size_t>(yp) * N + x] - r_buf[static_cast<size_t>(ym) * N + x]) * 1.8f + 0.5f;
            cloud_px[i * 4u + 0] = to_u8(r_buf[i]);
            cloud_px[i * 4u + 1] = to_u8(gx);
            cloud_px[i * 4u + 2] = to_u8(gy);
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

    // 2. Seamless 256x256 RGBA8 12-wave morphing non-orthogonal organic wave normal texture (RG=field A, BA=field B)
    struct Wave { float kx, kz, amp, phase; };
    static constexpr Wave kWavesA[6] = {
        { 2.0f,  1.0f, 0.28f, 0.40f},
        {-1.0f,  3.0f, 0.22f, 1.70f},
        { 3.0f, -2.0f, 0.18f, 2.90f},
        { 5.0f,  2.0f, 0.13f, 0.85f},
        {-3.0f,  5.0f, 0.10f, 4.10f},
        { 7.0f, -4.0f, 0.07f, 5.20f},
    };
    static constexpr Wave kWavesB[6] = {
        { 1.0f,  2.0f, 0.26f, 1.10f},
        {-3.0f,  1.0f, 0.22f, 2.40f},
        { 2.0f,  3.0f, 0.18f, 0.30f},
        {-2.0f,  5.0f, 0.13f, 3.70f},
        { 5.0f, -3.0f, 0.10f, 4.80f},
        {-4.0f,  7.0f, 0.07f, 1.90f},
    };
    std::vector<uint8_t> wave_px(static_cast<size_t>(N) * N * 4u);
    constexpr float kTwoPi = 6.28318530718f;
    for (int y = 0; y < N; ++y) {
        const float v = static_cast<float>(y) / static_cast<float>(N);
        for (int x = 0; x < N; ++x) {
            const float u = static_cast<float>(x) / static_cast<float>(N);
            float gax = 0.0f, gaz = 0.0f, gbx = 0.0f, gbz = 0.0f;
            for (const Wave& w : kWavesA) {
                const float ph = kTwoPi * (w.kx * u + w.kz * v) + w.phase;
                const float c = std::cos(ph) * w.amp;
                gax += c * (w.kx * 0.22f);
                gaz += c * (w.kz * 0.22f);
            }
            for (const Wave& w : kWavesB) {
                const float ph = kTwoPi * (w.kx * u + w.kz * v) + w.phase;
                const float c = std::cos(ph) * w.amp;
                gbx += c * (w.kx * 0.22f);
                gbz += c * (w.kz * 0.22f);
            }
            const size_t idx = (static_cast<size_t>(y) * N + x) * 4u;
            wave_px[idx + 0] = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround((0.5f + gax * 0.42f) * 255.0f)), 0, 255));
            wave_px[idx + 1] = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround((0.5f + gaz * 0.42f) * 255.0f)), 0, 255));
            wave_px[idx + 2] = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround((0.5f + gbx * 0.42f) * 255.0f)), 0, 255));
            wave_px[idx + 3] = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround((0.5f + gbz * 0.42f) * 255.0f)), 0, 255));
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

bool TexturedWorldRenderer::init(uint32_t win_w, uint32_t win_h, const std::string& pack_path,
                                 const std::string& tex_compress, BlockPalette& pal) {
    win_w_ = win_w;
    win_h_ = win_h;
    if (!load_ss2pack_meta(pack_path, pal, pack_meta_)) return false;
    if (!create_shaders()) return false;
    if (!create_hdr_fbo()) return false;
    create_procedural_textures();
    if (!upload_pack_textures(tex_compress)) return false;

    gl::glCreateVertexArrays(1, &dummy_vao_);
    gl::glCreateVertexArrays(1, &quad_vao_);
    // TexturedQuad = 64 bytes
    gl::glEnableVertexArrayAttrib(quad_vao_, 0);
    gl::glVertexArrayAttribFormat(quad_vao_, 0, 3, GL_FLOAT, GL_FALSE, 0);
    gl::glVertexArrayAttribBinding(quad_vao_, 0, 0);

    gl::glEnableVertexArrayAttrib(quad_vao_, 1);
    gl::glVertexArrayAttribIFormat(quad_vao_, 1, 1, GL_UNSIGNED_INT, 12);
    gl::glVertexArrayAttribBinding(quad_vao_, 1, 0);

    gl::glEnableVertexArrayAttrib(quad_vao_, 2);
    gl::glVertexArrayAttribFormat(quad_vao_, 2, 3, GL_FLOAT, GL_FALSE, 16);
    gl::glVertexArrayAttribBinding(quad_vao_, 2, 0);

    gl::glEnableVertexArrayAttrib(quad_vao_, 3);
    gl::glVertexArrayAttribIFormat(quad_vao_, 3, 1, GL_UNSIGNED_INT, 28);
    gl::glVertexArrayAttribBinding(quad_vao_, 3, 0);

    gl::glEnableVertexArrayAttrib(quad_vao_, 4);
    gl::glVertexArrayAttribFormat(quad_vao_, 4, 3, GL_FLOAT, GL_FALSE, 32);
    gl::glVertexArrayAttribBinding(quad_vao_, 4, 0);

    gl::glEnableVertexArrayAttrib(quad_vao_, 5);
    gl::glVertexArrayAttribIFormat(quad_vao_, 5, 1, GL_UNSIGNED_INT, 44);
    gl::glVertexArrayAttribBinding(quad_vao_, 5, 0);

    gl::glEnableVertexArrayAttrib(quad_vao_, 6);
    gl::glVertexArrayAttribFormat(quad_vao_, 6, 2, GL_FLOAT, GL_FALSE, 48);
    gl::glVertexArrayAttribBinding(quad_vao_, 6, 0);

    gl::glEnableVertexArrayAttrib(quad_vao_, 7);
    gl::glVertexArrayAttribFormat(quad_vao_, 7, 2, GL_FLOAT, GL_FALSE, 56);
    gl::glVertexArrayAttribBinding(quad_vao_, 7, 0);

    gl::glVertexArrayBindingDivisor(quad_vao_, 0, 1);

    gl::glGenQueries(1, &gpu_query_);
    gl::glClipControl(GL_LOWER_LEFT, GL_ZERO_TO_ONE);
    gl::glDisable(GL_DITHER);
    return true;
}

void TexturedWorldRenderer::resize(uint32_t win_w, uint32_t win_h) {
    if (win_w == win_w_ && win_h == win_h_) return;
    win_w_ = std::max(1u, win_w);
    win_h_ = std::max(1u, win_h);
    create_hdr_fbo();
}

void TexturedWorldRenderer::upload_world_from_chunks(const ChunkWorld& world, const BlockPalette& pal) {
    std::vector<TexturedQuad> all_op, all_cu, all_fl, all_tr;
    sections_.clear();

    for (const auto& [coord, col] : world.all_chunks()) {
        for (int sy = 0; sy < 16; ++sy) {
            if (!col.sections[sy]) continue;
            TexturedMeshData md;
            build_textured_section_mesh(world, coord.cx, sy, coord.cz, pal, md);
            bool any_op = false;
            for (int f = 0; f < 7; ++f) any_op = any_op || !md.op_face[f].empty();
            if (!any_op && md.cutout.empty() && md.flora.empty() && md.translucent.empty()) continue;

            TexturedSectionMesh sm{};
            sm.key = {coord.cx, sy, coord.cz};
            sm.ox = coord.cx * 16;
            sm.oy = sy * 16;
            sm.oz = coord.cz * 16;
            sm.bx = static_cast<float>(sm.ox) + 8.0f;
            sm.by = static_cast<float>(sm.oy) + 8.0f;
            sm.bz = static_cast<float>(sm.oz) + 8.0f;
            sm.ex = 8.5f; sm.ey = 8.5f; sm.ez = 8.5f;

            for (int f = 0; f < 7; ++f) {
                sm.op_first[f] = static_cast<uint32_t>(all_op.size());
                sm.op_count[f] = static_cast<uint32_t>(md.op_face[f].size());
                all_op.insert(all_op.end(), md.op_face[f].begin(), md.op_face[f].end());
            }

            sm.cu_first = static_cast<uint32_t>(all_cu.size());
            sm.cu_count = static_cast<uint32_t>(md.cutout.size());
            all_cu.insert(all_cu.end(), md.cutout.begin(), md.cutout.end());

            sm.fl_first = static_cast<uint32_t>(all_fl.size());
            sm.fl_count = static_cast<uint32_t>(md.flora.size());
            all_fl.insert(all_fl.end(), md.flora.begin(), md.flora.end());

            sm.tr_first = static_cast<uint32_t>(all_tr.size());
            sm.tr_count = static_cast<uint32_t>(md.translucent.size());
            all_tr.insert(all_tr.end(), md.translucent.begin(), md.translucent.end());

            sections_.push_back(sm);
        }
    }

    auto upload_vbo = [&](uint32_t& vbo, uint32_t& cap, const std::vector<TexturedQuad>& src) {
        if (vbo) { gl::glDeleteBuffers(1, &vbo); vbo = 0; }
        cap = static_cast<uint32_t>(src.size());
        if (cap == 0u) return;
        gl::glCreateBuffers(1, &vbo);
        gl::glNamedBufferStorage(vbo, static_cast<GLsizeiptr>(cap) * sizeof(TexturedQuad), src.data(), 0);
    };
    upload_vbo(op_vbo_, op_cap_, all_op);
    upload_vbo(cu_vbo_, cu_cap_, all_cu);
    upload_vbo(fl_vbo_, fl_cap_, all_fl);
    upload_vbo(tr_vbo_, tr_cap_, all_tr);
    op_count_ = op_cap_;
    cu_count_ = cu_cap_;
    fl_count_ = fl_cap_;
    tr_count_ = tr_cap_;
    total_quads_ = static_cast<uint64_t>(op_count_) + cu_count_ + fl_count_ + tr_count_;
    std::printf("[tworld] Uploaded %zu sections | op=%u cu=%u fl=%u tr=%u (total=%llu quads)\n",
                sections_.size(), op_count_, cu_count_, fl_count_, tr_count_,
                static_cast<unsigned long long>(total_quads_));
}

TexturedRenderStats TexturedWorldRenderer::begin_hdr_pass(const TexturedFrameParams& p) {
    TexturedRenderStats stats{};
    const uint64_t t0 = now_ns();
    last_frustum_ = Frustum::from_view_proj(p.view_proj);

    if (query_pending_) {
        GLint avail = 0;
        gl::glGetQueryObjectiv(gpu_query_, GL_QUERY_RESULT_AVAILABLE, &avail);
        if (avail) {
            GLuint64 ns = 0;
            gl::glGetQueryObjectui64v(gpu_query_, GL_QUERY_RESULT, &ns);
            stats.gpu_elapsed_ns = static_cast<uint64_t>(ns);
            query_pending_ = false;
        }
    }
    if (!query_pending_ && (frame_idx_ & 15u) == 0u) {
        gl::glBeginQuery(GL_TIME_ELAPSED, gpu_query_);
        query_active_ = true;
    }

    Vec3 sun_dir, sun_col, sky_zen, sky_hor, ground_col;
    float day_factor = 1.0f;
    compute_sun_and_sky(p.time_of_day, sun_dir, sun_col, sky_zen, sky_hor, ground_col, day_factor);
    const float fog_inv = 1.0f / std::max(1.0f, p.render_dist_blocks * 0.78f);
    const float fog_bias = -0.62f / 0.78f;
    const float torch_flicker = 0.95f + 0.05f * std::sin(p.time_sec * 6.8f);
    last_light_ = {sun_dir, sun_col, sky_zen, sky_hor, ground_col, fog_inv, fog_bias, torch_flicker, day_factor};

    gl::glBindFramebuffer(GL_FRAMEBUFFER, hdr_fbo_);
    gl::glViewport(0, 0, static_cast<GLsizei>(win_w_), static_cast<GLsizei>(win_h_));
    const float clear_col[4] = {sky_hor.x, sky_hor.y, sky_hor.z, 1.0f};
    const float clear_depth = 0.0f;
    gl::glDepthMask(GL_TRUE);
    gl::glClearBufferfv(GL_COLOR, 0, clear_col);
    gl::glClearBufferfv(GL_DEPTH, 0, &clear_depth);

    gl::glEnable(GL_DEPTH_TEST);
    gl::glDepthFunc(GL_GEQUAL);
    gl::glDisable(GL_BLEND);
    gl::glEnable(GL_CULL_FACE);
    gl::glCullFace(GL_BACK);
    gl::glFrontFace(GL_CCW);

    gl::glBindTextureUnit(0, albedo_arr_);
    gl::glBindTextureUnit(1, normal_arr_);
    gl::glBindTextureUnit(2, spec_arr_);

    auto bind_world_uniforms = [&](const WorldUniforms& u) {
        gl::glUniformMatrix4fv(u.vp, 1, GL_FALSE, p.view_proj.m);
        gl::glUniform3f(u.eye, p.eye.x, p.eye.y, p.eye.z);
        gl::glUniform3f(u.sun_dir, sun_dir.x, sun_dir.y, sun_dir.z);
        gl::glUniform3f(u.sun_col, sun_col.x, sun_col.y, sun_col.z);
        gl::glUniform3f(u.sky_zen, sky_zen.x, sky_zen.y, sky_zen.z);
        gl::glUniform3f(u.sky_hor, sky_hor.x, sky_hor.y, sky_hor.z);
        gl::glUniform3f(u.ground_col, ground_col.x, ground_col.y, ground_col.z);
        if (u.time >= 0) gl::glUniform1f(u.time, p.time_sec);
        gl::glUniform2f(u.fog_params, fog_inv, fog_bias);
        gl::glUniform1f(u.torch_flicker, torch_flicker);
    };

    gl::glBindVertexArray(quad_vao_);

    // Build per-section frustum-culled list sorted front-to-back for Gen9 HiZ early-Z rejection
    vis_secs_.clear();
    vis_secs_.reserve(sections_.size());
    for (uint32_t i = 0; i < static_cast<uint32_t>(sections_.size()); ++i) {
        const TexturedSectionMesh& sm = sections_[i];
        if (last_frustum_.aabb_center_extent_visible(sm.bx, sm.by, sm.bz, sm.ex, sm.ey, sm.ez)) {
            vis_secs_.push_back(i);
        }
    }
    std::sort(vis_secs_.begin(), vis_secs_.end(), [&](uint32_t a, uint32_t b) {
        const TexturedSectionMesh& sa = sections_[a];
        const TexturedSectionMesh& sb = sections_[b];
        const float dax = sa.bx - p.eye.x, day = sa.by - p.eye.y, daz = sa.bz - p.eye.z;
        const float dbx = sb.bx - p.eye.x, dby = sb.by - p.eye.y, dbz = sb.bz - p.eye.z;
        return (dax * dax + day * day + daz * daz) < (dbx * dbx + dby * dby + dbz * dbz);
    });

    // 1. Opaque pass (early-Z LabPBR, frustum-culled front-to-back, exact 6-dir CPU backface culling)
    if (op_vbo_ && op_count_ > 0u) {
        gl::glUseProgram(op_prog_);
        bind_world_uniforms(op_u_);
        gl::glVertexArrayVertexBuffer(quad_vao_, 0, op_vbo_, 0, static_cast<GLsizei>(sizeof(TexturedQuad)));
        for (uint32_t idx : vis_secs_) {
            const TexturedSectionMesh& sm = sections_[idx];
            const bool vis_f[7] = {
                p.eye.x > static_cast<float>(sm.ox),       // FACE_POS_X (0)
                p.eye.x < static_cast<float>(sm.ox + 16),  // FACE_NEG_X (1)
                p.eye.y > static_cast<float>(sm.oy),       // FACE_POS_Y (2)
                p.eye.y < static_cast<float>(sm.oy + 16),  // FACE_NEG_Y (3)
                p.eye.z > static_cast<float>(sm.oz),       // FACE_POS_Z (4)
                p.eye.z < static_cast<float>(sm.oz + 16),  // FACE_NEG_Z (5)
                true,                                      // Diagonal bevels (6, HW backface-culled)
            };
            for (int f = 0; f < 7; ++f) {
                if (!vis_f[f] || sm.op_count[f] == 0u) continue;
                gl::glDrawArraysInstancedBaseInstance(
                    GL_TRIANGLE_STRIP, 0, 4, static_cast<GLsizei>(sm.op_count[f]), sm.op_first[f]);
                ++stats.draw_calls;
                stats.quads_drawn += sm.op_count[f];
            }
        }
    }

    // 2. Cutout + Flora pass (lean 1-texture albedo-only; far sub-pixel flora culled >64m)
    if ((cu_vbo_ && cu_count_ > 0u) || (fl_vbo_ && fl_count_ > 0u)) {
        gl::glDisable(GL_CULL_FACE);
        gl::glUseProgram(cu_prog_);
        bind_world_uniforms(cu_u_);
        if (cu_vbo_ && cu_count_ > 0u) {
            gl::glVertexArrayVertexBuffer(quad_vao_, 0, cu_vbo_, 0, static_cast<GLsizei>(sizeof(TexturedQuad)));
            for (uint32_t idx : vis_secs_) {
                const TexturedSectionMesh& sm = sections_[idx];
                if (sm.cu_count == 0u) continue;
                gl::glDrawArraysInstancedBaseInstance(
                    GL_TRIANGLE_STRIP, 0, 4, static_cast<GLsizei>(sm.cu_count), sm.cu_first);
                ++stats.draw_calls;
                stats.quads_drawn += sm.cu_count;
            }
        }
        if (fl_vbo_ && fl_count_ > 0u) {
            gl::glVertexArrayVertexBuffer(quad_vao_, 0, fl_vbo_, 0, static_cast<GLsizei>(sizeof(TexturedQuad)));
            for (uint32_t idx : vis_secs_) {
                const TexturedSectionMesh& sm = sections_[idx];
                if (sm.fl_count == 0u) continue;
                const float dx = sm.bx - p.eye.x;
                const float dy = sm.by - p.eye.y;
                const float dz = sm.bz - p.eye.z;
                if (dx * dx + dy * dy + dz * dz > 1936.0f) continue;
                gl::glDrawArraysInstancedBaseInstance(
                    GL_TRIANGLE_STRIP, 0, 4, static_cast<GLsizei>(sm.fl_count), sm.fl_first);
                ++stats.draw_calls;
                stats.quads_drawn += sm.fl_count;
            }
        }
    }

    // 3. Atmospheric Sky Dome at Reversed-Z 0.0 (only shades empty sky pixels!)
    Mat4 inv_vp{};
    if (invert_mat4(p.view_proj, inv_vp)) {
        gl::glDepthMask(GL_FALSE);
        gl::glDisable(GL_CULL_FACE);
        gl::glBindTextureUnit(3, cloud_tex_);
        gl::glUseProgram(sky_prog_);
        gl::glUniformMatrix4fv(s_u_inv_vp_, 1, GL_FALSE, inv_vp.m);
        gl::glUniform3f(s_u_eye_, p.eye.x, p.eye.y, p.eye.z);
        gl::glUniform3f(s_u_sun_dir_, sun_dir.x, sun_dir.y, sun_dir.z);
        gl::glUniform3f(s_u_zen_, sky_zen.x, sky_zen.y, sky_zen.z);
        gl::glUniform3f(s_u_hor_, sky_hor.x, sky_hor.y, sky_hor.z);
        gl::glUniform1f(s_u_time_, p.time_sec);
        gl::glUniform1f(s_u_day_, day_factor);
        gl::glBindVertexArray(dummy_vao_);
        gl::glDrawArraysInstanced(GL_TRIANGLES, 0, 3, 1);
        ++stats.draw_calls;
    }

    // Leave HDR FBO + depth write ready for EntityRenderer
    gl::glDepthMask(GL_TRUE);
    gl::glEnable(GL_CULL_FACE);
    stats.visible_sections = static_cast<uint32_t>(vis_secs_.size());
    stats.cpu_submit_ns = now_ns() - t0;
    return stats;
}

void TexturedWorldRenderer::end_hdr_and_resolve(const TexturedFrameParams& p,
                                                TexturedRenderStats& stats,
                                                uint32_t target_fbo) {
    const uint64_t t0 = now_ns();
    Vec3 sun_dir, sun_col, sky_zen, sky_hor, ground_col;
    float day_factor = 1.0f;
    compute_sun_and_sky(p.time_of_day, sun_dir, sun_col, sky_zen, sky_hor, ground_col, day_factor);
    const float fog_inv = 1.0f / std::max(1.0f, p.render_dist_blocks * 0.78f);
    const float fog_bias = -0.62f / 0.78f;
    const float torch_flicker = 0.95f + 0.05f * std::sin(p.time_sec * 6.8f);

    // 4. Translucent pass (water, ice, clear/stained glass — early-Z, 1-texture, backface culled)
    gl::glBindFramebuffer(GL_FRAMEBUFFER, hdr_fbo_);
    if (tr_vbo_ && tr_count_ > 0u) {
        gl::glEnable(GL_BLEND);
        gl::glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        gl::glDepthMask(GL_FALSE);
        gl::glEnable(GL_CULL_FACE);
        gl::glCullFace(GL_BACK);
        gl::glBindTextureUnit(0, albedo_arr_);
        gl::glBindTextureUnit(3, wave_tex_);
        gl::glUseProgram(tr_prog_);
        gl::glUniformMatrix4fv(tr_u_.vp, 1, GL_FALSE, p.view_proj.m);
        gl::glUniform3f(tr_u_.eye, p.eye.x, p.eye.y, p.eye.z);
        gl::glUniform3f(tr_u_.sun_dir, sun_dir.x, sun_dir.y, sun_dir.z);
        gl::glUniform3f(tr_u_.sun_col, sun_col.x, sun_col.y, sun_col.z);
        gl::glUniform3f(tr_u_.sky_zen, sky_zen.x, sky_zen.y, sky_zen.z);
        gl::glUniform3f(tr_u_.sky_hor, sky_hor.x, sky_hor.y, sky_hor.z);
        gl::glUniform3f(tr_u_.ground_col, ground_col.x, ground_col.y, ground_col.z);
        gl::glUniform1f(tr_u_.time, p.time_sec);
        gl::glUniform2f(tr_u_.fog_params, fog_inv, fog_bias);
        gl::glUniform1f(tr_u_.torch_flicker, torch_flicker);
        gl::glBindVertexArray(quad_vao_);
        gl::glVertexArrayVertexBuffer(quad_vao_, 0, tr_vbo_, 0, static_cast<GLsizei>(sizeof(TexturedQuad)));
        for (uint32_t idx : vis_secs_) {
            const TexturedSectionMesh& sm = sections_[idx];
            if (sm.tr_count == 0u) continue;
            gl::glDrawArraysInstancedBaseInstance(
                GL_TRIANGLE_STRIP, 0, 4, static_cast<GLsizei>(sm.tr_count), sm.tr_first);
            ++stats.draw_calls;
            stats.quads_drawn += sm.tr_count;
        }
        gl::glDisable(GL_BLEND);
        gl::glDepthMask(GL_TRUE);
    }

    // 5. HDR -> fast zero-pow ACES Filmic + optional FXAA resolve -> target_fbo
    gl::glBindFramebuffer(GL_FRAMEBUFFER, target_fbo);
    gl::glViewport(0, 0, static_cast<GLsizei>(win_w_), static_cast<GLsizei>(win_h_));
    gl::glDisable(GL_DEPTH_TEST);
    gl::glDisable(GL_CULL_FACE);
    gl::glBindTextureUnit(0, hdr_color_tex_);
    const float exposure = 1.22f * (1.0f - day_factor) + 0.63f * day_factor;
    if (p.fxaa) {
        gl::glUseProgram(resolve_fxaa_prog_);
        gl::glUniform2f(r_fxaa_inv_res_, 1.0f / static_cast<float>(win_w_), 1.0f / static_cast<float>(win_h_));
        gl::glUniform1f(r_fxaa_exposure_, exposure);
    } else {
        gl::glUseProgram(resolve_fast_prog_);
        gl::glUniform1f(r_fast_exposure_, exposure);
    }
    gl::glBindVertexArray(dummy_vao_);
    gl::glDrawArraysInstanced(GL_TRIANGLES, 0, 3, 1);
    ++stats.draw_calls;

    if (query_active_) {
        gl::glEndQuery(GL_TIME_ELAPSED);
        query_active_ = false;
        query_pending_ = true;
    }
    ++frame_idx_;
    stats.cpu_submit_ns += (now_ns() - t0);
}

void TexturedWorldRenderer::destroy() {
    if (query_active_) { gl::glEndQuery(GL_TIME_ELAPSED); query_active_ = false; }
    if (gpu_query_) { gl::glDeleteQueries(1, &gpu_query_); gpu_query_ = 0; }
    if (op_vbo_) { gl::glDeleteBuffers(1, &op_vbo_); op_vbo_ = 0; }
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
    destroy_hdr_fbo();
    if (op_prog_) { gl::glDeleteProgram(op_prog_); op_prog_ = 0; }
    if (cu_prog_) { gl::glDeleteProgram(cu_prog_); cu_prog_ = 0; }
    if (tr_prog_) { gl::glDeleteProgram(tr_prog_); tr_prog_ = 0; }
    if (sky_prog_) { gl::glDeleteProgram(sky_prog_); sky_prog_ = 0; }
    if (resolve_fxaa_prog_) { gl::glDeleteProgram(resolve_fxaa_prog_); resolve_fxaa_prog_ = 0; }
    if (resolve_fast_prog_) { gl::glDeleteProgram(resolve_fast_prog_); resolve_fast_prog_ = 0; }
}

}  // namespace ss
