#include "render/particle_renderer.hpp"
#include "core/disk_cache.hpp"
#include "render/gl_loader.hpp"
#include "render/shader_cache.hpp"
#include "world/zip_png.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace ss {

namespace {

// Upper byte of rgba_flags:
//   bits 24..29 = quantized alpha (0..63 -> 0..1)
//   bits 30..31 = mode: 0=soft disc (smoke/mist/snow), 1=glow additive (ember/firefly/spark),
//                       2=streak (rain), 3=ring/splash (rain ripple / leaf quad)
constexpr size_t kMaxBursts = 1200u;
constexpr uint32_t kModeSoft   = 0u;
constexpr uint32_t kModeGlow   = 1u;
constexpr uint32_t kModeStreak = 2u;
constexpr uint32_t kModeSplash = 3u;

inline uint32_t pack_pr_color(float r, float g, float b, float a, uint32_t mode) {
    const uint32_t r8 = static_cast<uint32_t>(std::clamp(r, 0.0f, 1.0f) * 255.0f + 0.5f);
    const uint32_t g8 = static_cast<uint32_t>(std::clamp(g, 0.0f, 1.0f) * 255.0f + 0.5f);
    const uint32_t b8 = static_cast<uint32_t>(std::clamp(b, 0.0f, 1.0f) * 255.0f + 0.5f);
    const uint32_t a6 = static_cast<uint32_t>(std::clamp(a, 0.0f, 1.0f) * 63.0f + 0.5f);
    return r8 | (g8 << 8u) | (b8 << 16u) | (a6 << 24u) | ((mode & 3u) << 30u);
}

inline uint32_t hash_u32(uint32_t x) {
    x ^= x >> 16u;
    x *= 0x7FEB352Du;
    x ^= x >> 15u;
    x *= 0x846CA68Bu;
    x ^= x >> 16u;
    return x;
}

inline float hash_f01(uint32_t x) {
    return static_cast<float>(hash_u32(x) & 0xFFFFFFu) * (1.0f / 16777216.0f);
}

const char* kParticleVS = R"GLSL(#version 460 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in float aSize;
layout(location = 2) in vec3 aStretch;
layout(location = 3) in uint aRgbaFlags;

uniform mat4 uViewProj;
uniform vec3 uCamRight;
uniform vec3 uCamUp;

layout(location = 0) out vec2 vCorner;
layout(location = 1) flat out vec4 vColor;
layout(location = 2) flat out uint vMode;
layout(location = 3) out vec3 vUV;
layout(location = 4) flat out uint vKind;  // 0 drawn by the shader, 1 sprite, 2 piece of a block

void main() {
    uint vid = uint(gl_VertexID);
    vec2 c = vec2((vid & 1u) != 0u ? 1.0 : -1.0, (vid & 2u) != 0u ? 1.0 : -1.0);
    uint mode = (aRgbaFlags >> 30u) & 3u;
    vec3 wp;
    if (mode == 2u) {
        // Vertical / wind-slanted rain streak billboard
        vec3 side = uCamRight * (aSize * 0.16);
        wp = aPos + side * c.x + aStretch * (c.y * 0.5);
    } else if (mode == 3u) {
        // Flat horizontal splash ring on ground/water
        wp = aPos + vec3(c.x * aSize, 0.0, c.y * aSize);
    } else {
        wp = aPos + (uCamRight * c.x + uCamUp * c.y) * aSize;
    }

    vec3 srgb = vec3(
        float(aRgbaFlags & 0xFFu),
        float((aRgbaFlags >> 8u) & 0xFFu),
        float((aRgbaFlags >> 16u) & 0xFFu)) / 255.0;
    float alpha = float((aRgbaFlags >> 24u) & 0x3Fu) / 63.0;
    vCorner = c;
    vColor = vec4(srgb * srgb, alpha);
    vMode = mode;
    vKind = 0u;
    vUV = vec3(0.0);
    if (mode < 2u) {
        vec2 t = vec2(c.x * 0.5 + 0.5, 0.5 - c.y * 0.5);
        if (aStretch.x > 0.9) {
            int cell = int(aStretch.x + 0.5) - 1;
            int layer = cell / 1024;
            cell -= layer * 1024;
            int n = layer == 0 ? 16 : 4;
            vUV = vec3((vec2(float(cell % n), float(cell / n)) + mix(vec2(0.01), vec2(0.99), t)) / float(n), float(layer));
            vKind = 1u;
        } else if (aStretch.y > 0.9) {
            int k = int(aStretch.z + 0.5);
            vUV = vec3((vec2(float(k & 3), float(k >> 2)) + t) * 0.25, aStretch.y - 1.0);
            vKind = 2u;
        }
    }
    gl_Position = uViewProj * vec4(wp, 1.0);
}
)GLSL";

const char* kParticleFS = R"GLSL(#version 460 core
uniform float uDirectExp;
uniform vec3 uLight;
layout(binding = 0) uniform sampler2DArray uSprites;
layout(binding = 1) uniform sampler2DArray uBlocks;
layout(location = 0) in vec2 vCorner;
layout(location = 1) flat in vec4 vColor;
layout(location = 2) flat in uint vMode;
layout(location = 3) in vec3 vUV;
layout(location = 4) flat in uint vKind;

layout(location = 0) out vec4 fragColor;

vec3 maybeTone(vec3 lit) {
    if (uDirectExp <= 0.0) return lit;
    vec3 x = max(lit * uDirectExp, vec3(0.0));
    vec3 m = clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
    vec3 s = sqrt(m);
    return mix(s, sqrt(s), 0.182);
}

void main() {
    if (vKind != 0u) {
        vec4 t = vKind == 1u ? texture(uSprites, vUV) : texture(uBlocks, vUV);
        if (vKind == 1u) t.rgb *= t.rgb;
        else t.a = t.a < 0.35 ? 0.0 : 1.0;
        float a = t.a * vColor.a;
        if (a < 0.04) discard;
        vec3 light = vMode == 1u ? vec3(1.5) : uLight;
        fragColor = vec4(maybeTone(t.rgb * vColor.rgb * light) * a, a);
        return;
    }
    float d = length(vCorner);
    if (vMode == 0u) {
        float m = smoothstep(1.0, 0.18, d);
        if (m < 0.02) discard;
        float a = vColor.a * m;
        fragColor = vec4(maybeTone(vColor.rgb) * a, a);
    } else if (vMode == 1u) {
        float m = exp(-d * d * 3.8);
        if (m < 0.02) discard;
        fragColor = vec4(maybeTone(vColor.rgb * (vColor.a * m * 3.2)), 0.0);
    } else if (vMode == 2u) {
        float taper = (1.0 - abs(vCorner.x)) * (1.0 - abs(vCorner.y) * 0.45);
        float a = vColor.a * taper;
        if (a < 0.015) discard;
        fragColor = vec4(maybeTone(vColor.rgb) * a, a);
    } else {
        float ring = smoothstep(0.32, 0.0, abs(d - 0.72));
        float a = vColor.a * ring;
        if (a < 0.015) discard;
        fragColor = vec4(maybeTone(vColor.rgb) * a, a);
    }
}
)GLSL";

constexpr uint32_t kSheet = 256, kSheets = 4;

/// particles.png, the experience orbs, the explosion and 16 frames of fire, each scaled to one layer.
std::vector<uint8_t> load_sprites(const std::string& pack_dir, const std::string& jar_path, bool& ok) {
    std::vector<uint8_t> px(static_cast<size_t>(kSheet) * kSheet * 4u * kSheets, 0u);
    std::vector<std::string> archives;
    if (!pack_dir.empty()) archives.push_back(pack_dir + "/Faithful 32x - 1.8.9.zip");
    if (!jar_path.empty()) archives.push_back(jar_path);
    const uint64_t key = fingerprint_files(fnv1a_str("SS_PARTICLES_V2", 14695981039346656037ULL), archives);
    const std::string cache = cache_dir_path() + "/particles_v2.bin";
    std::vector<uint8_t> blob;
    if (read_cache_file(cache, blob) && blob.size() == px.size() + sizeof(key) && std::memcmp(blob.data(), &key, sizeof(key)) == 0) {
        std::memcpy(px.data(), blob.data() + sizeof(key), px.size());
        ok = true;
        return px;
    }
    std::vector<ZipArchive> zips;
    for (const std::string& a : archives) {
        ZipArchive z;
        if (z.open(a)) zips.push_back(std::move(z));
    }
    constexpr const char* kFiles[kSheets] = {"particle/particles", "entity/experience_orb", "entity/explosion", "blocks/fire_layer_0"};
    uint32_t found = 0;
    for (uint32_t l = 0; l < kSheets; ++l) {
        for (const ZipArchive& z : zips) {
            std::vector<uint8_t> png, rgba;
            uint32_t w = 0, h = 0;
            if (!z.read_file(std::string("assets/minecraft/textures/") + kFiles[l] + ".png", png) ||
                !decode_png_rgba(png.data(), png.size(), w, h, rgba) || w == 0 || h == 0) continue;
            if (l == 3u) {
                // A tall strip becomes a 4x4 grid
                constexpr uint32_t t = kSheet / 4u;
                const uint32_t frames = std::max(1u, h / w);
                for (uint32_t f = 0; f < 16u; ++f) {
                    for (uint32_t y = 0; y < t; ++y) {
                        for (uint32_t x = 0; x < t; ++x) {
                            std::memcpy(&px[((static_cast<size_t>(l) * kSheet + (f / 4u) * t + y) * kSheet + (f % 4u) * t + x) * 4u],
                                        &rgba[(static_cast<size_t>((f * frames / 16u) * w + y * w / t) * w + x * w / t) * 4u], 4u);
                        }
                    }
                }
                found |= 1u << l;
                break;
            }
            for (uint32_t y = 0; y < kSheet; ++y) {
                for (uint32_t x = 0; x < kSheet; ++x) {
                    std::memcpy(&px[((static_cast<size_t>(l) * kSheet + y) * kSheet + x) * 4u],
                                &rgba[(static_cast<size_t>(y * h / kSheet) * w + x * w / kSheet) * 4u], 4u);
                }
            }
            found |= 1u << l;
            break;
        }
    }
    ok = (found & 1u) != 0u;
    if (found == (1u << kSheets) - 1u) {
        blob.resize(sizeof(key) + px.size());
        std::memcpy(blob.data(), &key, sizeof(key));
        std::memcpy(blob.data() + sizeof(key), px.data(), px.size());
        atomic_write_file(cache, blob.data(), blob.size());
    }
    return px;
}

}  // namespace

ParticleRenderer::~ParticleRenderer() {
    destroy();
}

bool ParticleRenderer::init(const std::string& pack_dir, const std::string& jar_path) {
    program_ = gl::build_or_load_cached_program("particles_v3", kParticleVS, kParticleFS);
    if (!program_) return false;
    u_vp_loc_ = gl::glGetUniformLocation(program_, "uViewProj");
    u_right_loc_ = gl::glGetUniformLocation(program_, "uCamRight");
    u_up_loc_ = gl::glGetUniformLocation(program_, "uCamUp");
    u_direct_exp_loc_ = gl::glGetUniformLocation(program_, "uDirectExp");
    u_light_loc_ = gl::glGetUniformLocation(program_, "uLight");

    const std::vector<uint8_t> px = load_sprites(pack_dir, jar_path, has_sprites_);
    gl::glCreateTextures(GL_TEXTURE_2D_ARRAY, 1, &sprite_tex_);
    gl::glTextureStorage3D(sprite_tex_, 1, GL_RGBA8, kSheet, kSheet, kSheets);
    gl::glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    gl::glTextureSubImage3D(sprite_tex_, 0, 0, 0, 0, kSheet, kSheet, kSheets, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    gl::glTextureParameteri(sprite_tex_, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    gl::glTextureParameteri(sprite_tex_, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    gl::glTextureParameteri(sprite_tex_, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl::glTextureParameteri(sprite_tex_, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    const GLbitfield flags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
    const GLsizeiptr bytes = static_cast<GLsizeiptr>(kInFlight * kMaxParticles * sizeof(ParticleGPU));
    gl::glCreateBuffers(1, &ring_vbo_);
    gl::glNamedBufferStorage(ring_vbo_, bytes, nullptr, flags);
    ring_ptr_ = static_cast<ParticleGPU*>(gl::glMapNamedBufferRange(ring_vbo_, 0, bytes, flags));
    if (!ring_ptr_) return false;

    gl::glCreateVertexArrays(1, &vao_);
    gl::glVertexArrayVertexBuffer(vao_, 0, ring_vbo_, 0, static_cast<GLsizei>(sizeof(ParticleGPU)));
    gl::glEnableVertexArrayAttrib(vao_, 0);
    gl::glVertexArrayAttribFormat(vao_, 0, 3, GL_FLOAT, GL_FALSE, 0);
    gl::glVertexArrayAttribBinding(vao_, 0, 0);
    gl::glEnableVertexArrayAttrib(vao_, 1);
    gl::glVertexArrayAttribFormat(vao_, 1, 1, GL_FLOAT, GL_FALSE, 12);
    gl::glVertexArrayAttribBinding(vao_, 1, 0);
    gl::glEnableVertexArrayAttrib(vao_, 2);
    gl::glVertexArrayAttribFormat(vao_, 2, 3, GL_FLOAT, GL_FALSE, 16);
    gl::glVertexArrayAttribBinding(vao_, 2, 0);
    gl::glEnableVertexArrayAttrib(vao_, 3);
    gl::glVertexArrayAttribIFormat(vao_, 3, 1, GL_UNSIGNED_INT, 28);
    gl::glVertexArrayAttribBinding(vao_, 3, 0);
    gl::glVertexArrayBindingDivisor(vao_, 0, 1);

    emitters_.reserve(256u);
    bursts_.reserve(256u);
    staging_.reserve(kMaxParticles);
    return true;
}

void ParticleRenderer::destroy() {
    emitters_.clear();
    bursts_.clear();
    staging_.clear();
    if (ring_vbo_) {
        if (ring_ptr_) gl::glUnmapNamedBuffer(ring_vbo_);
        gl::glDeleteBuffers(1, &ring_vbo_);
        ring_vbo_ = 0;
        ring_ptr_ = nullptr;
    }
    if (sprite_tex_) { gl::glDeleteTextures(1, &sprite_tex_); sprite_tex_ = 0; }
    if (vao_) { gl::glDeleteVertexArrays(1, &vao_); vao_ = 0; }
    if (program_) { gl::glDeleteProgram(program_); program_ = 0; }
}

void ParticleRenderer::clear_emitters() {
    emitters_.clear();
}

void ParticleRenderer::begin_scan(const Vec3& center, float radius) {
    scan_center_ = center;
    scan_radius_ = radius;
    scan_found_.clear();
    std::fill(std::begin(scan_count_), std::end(scan_count_), 0);
    scan_column_ = 0;
}

bool ParticleRenderer::scan_step(const ChunkWorld& world) {
    if (scan_column_ < 0) return false;
    const Vec3 center = scan_center_;
    const float radius = scan_radius_;
    const int min_cx = static_cast<int>(std::floor(center.x - radius)) >> 4;
    const int max_cx = static_cast<int>(std::floor(center.x + radius)) >> 4;
    const int min_cz = static_cast<int>(std::floor(center.z - radius)) >> 4;
    const int max_cz = static_cast<int>(std::floor(center.z + radius)) >> 4;
    const int min_sy = std::max(0, static_cast<int>(std::floor(center.y - 24.0f)) >> 4);
    const int max_sy = std::min(15, static_cast<int>(std::floor(center.y + 32.0f)) >> 4);
    const float r2 = radius * radius;
    const int nz = max_cz - min_cz + 1;
    const int cx = min_cx + scan_column_ / nz, cz = min_cz + scan_column_ % nz;
    if (++scan_column_ >= (max_cx - min_cx + 1) * nz) scan_column_ = -1;

    if (const ChunkColumn16* col = world.find_chunk(cx, cz)) {
    for (int sy = min_sy; sy <= max_sy; ++sy) {
        const auto& sec = col->sections[sy];
        if (!sec) continue;
        const int base_x = cx << 4, base_y = sy << 4, base_z = cz << 4;
        for (int ly = 0; ly < 16; ++ly) {
            const int wy = base_y + ly;
            if (wy < 1 || wy > 254) continue;
            const float dy = static_cast<float>(wy) - center.y;
            if (dy < -24.0f || dy > 32.0f) continue;
            for (int lz = 0; lz < 16; ++lz) {
                const int wz = base_z + lz;
                const float dz = static_cast<float>(wz) - center.z;
                for (int lx = 0; lx < 16; ++lx) {
                    const uint16_t st = sec[ChunkColumn16::idx(lx, ly, lz)];
                    if (st == 0u) continue;
                    const int id = st >> 4;
                    if (id != 8 && id != 45 && id != 62 && id != 50 && id != 51 &&
                        id != 10 && id != 11 && id != 18 && id != 161 &&
                        id != 31 && id != 37 && id != 38 && id != 111) {
                        continue;
                    }
                    const int wx = base_x + lx;
                    const float dx = static_cast<float>(wx) - center.x;
                    if (dx * dx + dz * dz > r2) continue;
                    const uint32_t col_h = hash_u32(static_cast<uint32_t>(wx * 73856093 ^ wz * 19349663));
                    if (id == 8 && scan_count_[0] < 18) {
                        const int below = world.get_block_state(wx, wy - 1, wz) >> 4;
                        if (below == 9 || (below != 8 && below != 0)) {
                            scan_found_.push_back({{wx + 0.5f, wy + 0.25f, wz + 0.5f}, 0});
                            ++scan_count_[0];
                        }
                    } else if ((id == 45 || id == 62) && scan_count_[1] < 16) {
                        const int above = world.get_block_state(wx, wy + 1, wz) >> 4;
                        // Bricks smoke only as a free-standing chimney, not as a lobby floor
                        auto brick = [&](int x, int y, int z) { return (world.get_block_state(x, y, z) >> 4) == 45; };
                        const bool chimney = id == 62 || (brick(wx, wy - 1, wz) && brick(wx, wy - 2, wz) && !brick(wx + 2, wy, wz) &&
                                                          !brick(wx - 2, wy, wz) && !brick(wx, wy, wz + 2) && !brick(wx, wy, wz - 2));
                        if (above == 0 && chimney) {
                            scan_found_.push_back({{wx + 0.5f, wy + 1.05f, wz + 0.5f}, 1});
                            ++scan_count_[1];
                        }
                    } else if ((id == 50 || id == 51 || id == 10 || id == 11) && scan_count_[2] < 44) {
                        if (id == 50 || id == 51 || (hash_u32(col_h ^ static_cast<uint32_t>(wy * 131)) % 5u) == 0u) {
                            scan_found_.push_back({{wx + 0.5f, wy + (id == 50 ? 0.65f : (id == 51 ? 0.45f : 0.95f)), wz + 0.5f}, 2});
                            ++scan_count_[2];
                        }
                    } else if ((id == 18 || id == 161) && scan_count_[3] < 40) {
                        if (world.get_block_state(wx, wy - 1, wz) == 0u &&
                            (hash_u32(col_h + static_cast<uint32_t>(wy * 97)) % 19u) == 0u) {
                            scan_found_.push_back({{wx + 0.5f, wy - 0.1f, wz + 0.5f}, 3});
                            ++scan_count_[3];
                        }
                    } else if ((id == 31 || id == 37 || id == 38 || id == 111) && scan_count_[4] < 28) {
                        if ((col_h % 13u) == 0u && world.get_sky_light(wx, wy, wz) >= 11u) {
                            scan_found_.push_back({{wx + 0.5f, wy + 1.2f, wz + 0.5f}, 4});
                            ++scan_count_[4];
                        }
                    }
                }
            }
        }
    }
    }
    if (scan_column_ >= 0) return true;
    emitters_.swap(scan_found_);
    return false;
}

void ParticleRenderer::scan_world(const ChunkWorld& world, const Vec3& center, float radius) {
    begin_scan(center, radius);
    while (scan_step(world)) {}
}

void ParticleRenderer::spawn_burst(const Vec3& pos, int count, float r, float g, float b,
                                   float speed, bool additive) {
    for (int i = 0; i < count && bursts_.size() < kMaxBursts; ++i) {
        rng_state_ = hash_u32(rng_state_ + 0x9E3779B9u + static_cast<uint32_t>(i));
        const float a = static_cast<float>(rng_state_ & 0xFFFFu) / 65536.0f * 6.2831853f;
        const float el = (static_cast<float>((rng_state_ >> 16u) & 0xFFu) / 255.0f) * 1.1f + 0.25f;
        const float sp = speed * (0.45f + 0.75f * hash_f01(rng_state_ ^ 0xA5A5u));
        BurstParticle bp{};
        bp.pos = pos;
        bp.vel = {std::cos(a) * sp, std::sin(el) * sp, std::sin(a) * sp};
        bp.life = 0.0f;
        bp.max_life = 0.28f + 0.32f * hash_f01(rng_state_ ^ 0x3C3Cu);
        bp.size = 0.055f + 0.055f * hash_f01(rng_state_ ^ 0x1234u);
        bp.r = static_cast<uint8_t>(std::clamp(r, 0.0f, 1.0f) * 255.0f);
        bp.g = static_cast<uint8_t>(std::clamp(g, 0.0f, 1.0f) * 255.0f);
        bp.b = static_cast<uint8_t>(std::clamp(b, 0.0f, 1.0f) * 255.0f);
        bp.additive = additive;
        bursts_.push_back(bp);
    }
}

float ParticleRenderer::rnd() {
    rng_state_ = hash_u32(rng_state_ + 0x9E3779B9u);
    return static_cast<float>(rng_state_ & 0xFFFFFFu) * (1.0f / 16777216.0f);
}

float ParticleRenderer::gauss() {
    return std::sqrt(-2.0f * std::log(std::max(1e-6f, rnd()))) * std::cos(6.2831853f * rnd());
}

ParticleRenderer::BurstParticle& ParticleRenderer::push(const Vec3& pos, const Vec3& v, float life_ticks, float size, int cell, const Vec3& rgb) {
    BurstParticle bp{};
    bp.pos = pos;
    bp.vel = v * 20.0f;
    bp.max_life = std::max(1.0f, life_ticks) * 0.05f;
    bp.size = size;
    bp.sprite = has_sprites_ && cell >= 0 ? static_cast<uint16_t>(cell + 1) : uint16_t{0};
    bp.r = static_cast<uint8_t>(std::clamp(rgb.x, 0.0f, 1.0f) * 255.0f);
    bp.g = static_cast<uint8_t>(std::clamp(rgb.y, 0.0f, 1.0f) * 255.0f);
    bp.b = static_cast<uint8_t>(std::clamp(rgb.z, 0.0f, 1.0f) * 255.0f);
    bp.additive = false;
    bp.gravity = 0.0f;
    bp.drag = 0.98f;
    if (bursts_.size() >= kMaxBursts) return dropped_ = bp;
    bursts_.push_back(bp);
    return bursts_.back();
}

void ParticleRenderer::spawn_block_break_debris(const Vec3& pos, const Vec3& color, int count, int texture_layer) {
    for (int i = 0; i < count; ++i) {
        const Vec3 off{(rnd() - 0.5f) * 0.85f, (rnd() - 0.5f) * 0.85f, (rnd() - 0.5f) * 0.85f};
        // EntityDiggingFX: away from the middle, a little upward
        const Vec3 dir = normalize({off.x + (rnd() - 0.5f) * 0.5f, off.y + (rnd() - 0.5f) * 0.5f + 0.05f, off.z + (rnd() - 0.5f) * 0.5f});
        const float speed = 0.06f + 0.10f * rnd(), shade = texture_layer >= 0 ? 0.65f : 0.75f + 0.25f * rnd();
        BurstParticle& p = push(pos + off, {dir.x * speed, dir.y * speed + 0.10f, dir.z * speed}, 4.0f / (rnd() * 0.9f + 0.1f), 0.05f + 0.05f * rnd(), -1, color * shade);
        p.chip_layer = static_cast<int16_t>(texture_layer);
        p.chip = static_cast<uint8_t>(rnd() * 15.99f);
        p.gravity = 1.0f;
        p.collides = true;
        if (texture_layer >= 0) p.size *= 1.1f;
    }
}

void ParticleRenderer::spawn_hit_stars(const Vec3& feet, float width, float height, bool enchanted, int count) {
    for (int i = 0; i < count; ++i) {
        // EntityParticleEmitterFX: from a random spot inside the body, flying outward
        Vec3 d{rnd() * 2.0f - 1.0f, rnd() * 2.0f - 1.0f, rnd() * 2.0f - 1.0f};
        if (dot(d, d) > 1.0f) d = normalize(d);
        const Vec3 at{feet.x + d.x * width * 0.25f, feet.y + height * 0.5f + d.y * height * 0.25f, feet.z + d.z * width * 0.25f};
        const float grey = 0.6f + 0.3f * rnd();
        const Vec3 rgb = enchanted ? Vec3{grey * 0.3f, grey * 0.8f, grey} : Vec3{grey, grey, grey};
        // EntityCrit2FX keeps 40 % of the speed it is given and loses 30 % of that every tick
        BurstParticle& p = push(at, {d.x * 0.4f, (d.y + 0.2f) * 0.4f, d.z * 0.4f}, 6.0f / (rnd() * 0.8f + 0.6f) + 2.0f, 0.075f + 0.075f * rnd(), enchanted ? 66 : 65, rgb);
        p.drag = 0.70f;
        p.gravity = 0.5f;
        p.additive = true;
    }
}

void ParticleRenderer::spawn_vanilla(int id, const Vec3& pos, const Vec3& vel, int data, const Vec3& tint, int texture_layer) {
    constexpr int kExplosion = 2 * 1024;
    const float g = rnd();
    const Vec3 loose{(rnd() - 0.5f) * 0.04f, (rnd() - 0.5f) * 0.04f, (rnd() - 0.5f) * 0.04f};
    auto puff = [&](const Vec3& v, float life, float size, const Vec3& rgb) -> BurstParticle& {
        BurstParticle& p = push(pos, v, life, size, 7, rgb);
        p.frames = 7;
        return p;
    };
    switch (id) {
        case 0: {  // poof
            const float s = 0.7f + 0.3f * g;
            puff({vel.x + loose.x, vel.y + loose.y, vel.z + loose.z}, 16.0f / (rnd() * 0.8f + 0.2f) + 2.0f, 0.1f + 0.1f * rnd(), {s, s, s}).drag = 0.90f;
            return;
        }
        case 1:
        case 2: {
            const int n = id == 1 ? 1 : 10;
            for (int i = 0; i < n; ++i) {
                const float s = 0.4f + 0.6f * rnd(), spread = id == 1 ? 0.0f : 4.0f;
                BurstParticle& p = push({pos.x + (rnd() - 0.5f) * spread, pos.y + (rnd() - 0.5f) * spread, pos.z + (rnd() - 0.5f) * spread}, {}, 6.0f + 4.0f * rnd(), id == 1 ? 1.2f : 1.6f, kExplosion, {s, s, s});
                p.frames = 255;  // counts up through the sheet
                p.additive = true;
            }
            return;
        }
        case 3: {  // firework spark
            BurstParticle& p = push(pos, vel + loose, 48.0f + 12.0f * g, 0.075f, 160 + 7, {1, 1, 1});
            p.frames = 7;
            p.drag = 0.91f;
            p.gravity = 0.1f;
            p.additive = true;
            return;
        }
        case 4: push(pos, {vel.x * 0.2f + loose.x, vel.y * 0.2f + 0.04f, vel.z * 0.2f + loose.z}, 8.0f / (g * 0.8f + 0.2f), 0.05f + 0.03f * rnd(), 32, {1, 1, 1}).drag = 0.85f; return;
        case 5:
        case 6:
        case 39: {  // splash, wake, droplet
            BurstParticle& p = push(pos, {vel.x + loose.x * 3.0f, std::max(vel.y, 0.0f) + 0.06f + 0.08f * rnd(), vel.z + loose.z * 3.0f}, 8.0f / (g * 0.8f + 0.2f), 0.06f + 0.04f * rnd(), 19 + static_cast<int>(rnd() * 3.99f), {1, 1, 1});
            p.gravity = 1.0f;
            p.collides = true;
            return;
        }
        case 9:
        case 10: {
            const float s = 0.6f + 0.3f * g;
            BurstParticle& p = push(pos, vel * 0.4f + loose, 6.0f / (rnd() * 0.8f + 0.6f) + 2.0f, 0.075f + 0.05f * rnd(), id == 9 ? 65 : 66, id == 9 ? Vec3{s, s, s} : Vec3{s * 0.3f, s * 0.8f, s});
            p.drag = 0.70f;
            p.gravity = 0.5f;
            p.additive = true;
            return;
        }
        case 11:
        case 12: {  // smoke
            const float s = 0.3f * g;
            puff({vel.x * 0.1f + loose.x * 0.3f, vel.y * 0.1f + 0.012f, vel.z * 0.1f + loose.z * 0.3f}, 8.0f / (rnd() * 0.8f + 0.2f) * (id == 12 ? 2.5f : 1.0f), (0.05f + 0.05f * rnd()) * (id == 12 ? 2.5f : 1.0f), {s, s, s}).drag = 0.96f;
            return;
        }
        case 13:
        case 14:
        case 15:
        case 16:
        case 17: {  // potion swirls
            Vec3 rgb{1, 1, 1};
            if (id == 15 || id == 16) rgb = vel;  // the speed carries the color
            else if (id == 17) {
                const float s = 0.35f + 0.5f * g;
                rgb = {s, 0.0f, s};
            }
            const Vec3 v = id >= 15 && id <= 16 ? Vec3{loose.x, 0.02f, loose.z} : Vec3{vel.x * 0.1f + loose.x, std::fabs(vel.y) * 0.2f + 0.02f, vel.z * 0.1f + loose.z};
            BurstParticle& p = push(pos, v, 8.0f / (rnd() * 0.8f + 0.2f), 0.06f + 0.05f * rnd(), (id == 14 || id == 17 ? 144 : 128) + 7, rgb);
            p.frames = 7;
            p.drag = 0.96f;
            p.gravity = -0.1f;
            return;
        }
        case 18:
        case 19: {
            BurstParticle& p = push(pos, {}, 64.0f / (g * 0.8f + 0.2f), 0.06f, 112, id == 18 ? Vec3{0.2f, 0.3f, 1.0f} : Vec3{1.0f, 0.3f, 0.1f});
            p.gravity = 0.25f;
            p.collides = true;
            p.additive = id == 19;
            return;
        }
        case 20: push(pos, {loose.x * 0.2f, 0.11f, loose.z * 0.2f}, 16.0f, 0.15f, 81, {1, 1, 1}).drag = 0.86f; return;
        case 21: {
            BurstParticle& p = push(pos, {loose.x * 0.5f, loose.y * 0.5f, loose.z * 0.5f}, 20.0f / (g * 0.8f + 0.2f), 0.05f + 0.04f * rnd(), 82, {1, 1, 1});
            p.drag = 0.99f;
            return;
        }
        case 23: {
            const float h = vel.x;
            auto wave = [&](float o) { return std::max(0.0f, std::sin((h + o) * 6.2831853f) * 0.65f + 0.35f); };
            push(pos, {0, 0.2f, 0}, 6.0f, 0.15f, 64, {wave(0.0f), wave(1.0f / 3.0f), wave(2.0f / 3.0f)}).drag = 0.66f;
            return;
        }
        case 24: {
            const float s = 0.4f + 0.6f * g;
            push(pos, {vel.x * 0.1f + loose.x, vel.y * 0.1f + loose.y, vel.z * 0.1f + loose.z}, 30.0f, 0.05f + 0.05f * rnd(), static_cast<int>(rnd() * 7.99f), {s * 0.9f, s * 0.3f, s}).additive = true;
            return;
        }
        case 25: {
            const float s = 0.4f + 0.6f * g;
            push(pos, {vel.x * 0.03f, 0.02f, vel.z * 0.03f}, 35.0f, 0.05f, 225 + static_cast<int>(rnd() * 25.99f), {s * 0.9f, s * 0.9f, s}).additive = true;
            return;
        }
        case 26: {
            BurstParticle& p = push(pos, vel + loose * 0.3f, 8.0f / (g * 0.8f + 0.2f) + 4.0f, 0.06f + 0.05f * rnd(), 48, {1, 1, 1});
            p.drag = 0.96f;
            p.additive = true;
            return;
        }
        case 27: {
            BurstParticle& p = push(pos, {loose.x * 2.0f, 0.05f + 0.40f * g, loose.z * 2.0f}, 16.0f / (rnd() * 0.8f + 0.2f), 0.10f * (0.4f + rnd()), 49, {1, 1, 1});
            p.gravity = 0.75f;
            p.additive = true;
            p.collides = true;
            return;
        }
        case 29:
        case 31: {  // cloud, snowball
            if (id == 31) {
                push(pos, {loose.x * 4.0f, 0.08f + 0.1f * g, loose.z * 4.0f}, 4.0f / (g * 0.9f + 0.1f), 0.06f, 7, {1, 1, 1}).gravity = 1.0f;
                return;
            }
            const float s = 1.0f - 0.3f * g;
            puff(vel + loose, 8.0f / (rnd() * 0.8f + 0.3f) * 2.5f, 0.19f, {s, s, s}).drag = 0.96f;
            return;
        }
        case 30: {  // redstone: the speed carries the color
            const Vec3 rgb = (vel.x == 0.0f && vel.y == 0.0f && vel.z == 0.0f) ? Vec3{1.0f, 0.0f, 0.0f} : Vec3{vel.x == 0.0f ? 1.0f : vel.x, vel.y, vel.z};
            const float s = 0.6f + 0.4f * g;
            puff(loose * 0.3f, 8.0f / (rnd() * 0.8f + 0.2f), 0.06f + 0.04f * rnd(), rgb * s).drag = 0.96f;
            return;
        }
        case 32: puff(vel + loose, 16.0f / (g * 0.8f + 0.2f), 0.08f, {1, 1, 1}).gravity = 0.75f; return;
        case 33: {
            BurstParticle& p = push(pos, {loose.x * 4.0f, 0.1f + 0.08f * g, loose.z * 4.0f}, 4.0f / (rnd() * 0.9f + 0.1f), 0.06f, -1, {0.47f, 0.77f, 0.38f});
            p.gravity = 1.0f;
            p.collides = true;
            return;
        }
        case 34: push(pos, {loose.x * 0.2f, 0.11f, loose.z * 0.2f}, 16.0f, 0.15f, 80, {1, 1, 1}).drag = 0.86f; return;
        case 36:
        case 37:
        case 38: {
            BurstParticle& p = push(pos, {vel.x + loose.x * 2.0f, vel.y + 0.06f + 0.06f * rnd(), vel.z + loose.z * 2.0f}, 4.0f / (g * 0.9f + 0.1f) + 3.0f, 0.05f + 0.04f * rnd(), -1, tint * (texture_layer >= 0 ? 0.65f : 1.0f));
            p.chip_layer = static_cast<int16_t>(texture_layer);
            p.chip = static_cast<uint8_t>(rnd() * 15.99f);
            p.gravity = 1.0f;
            p.collides = true;
            return;
        }
        default: (void)data; return;
    }
}

void ParticleRenderer::spawn_lightning(const Vec3& ground) {
    if (bolts_.size() < 8u) bolts_.push_back({ground, 0.0f, hash_u32(rng_state_ += 77u)});
}

void ParticleRenderer::add_flame(const Vec3& pos, float size, uint32_t frame) {
    if (!has_sprites_ || orbs_.size() >= 256u) return;
    orbs_.push_back({{pos.x, pos.y, pos.z}, size, {static_cast<float>(3u * 1024u + frame % 16u + 1u), 0.0f, 0.0f}, pack_pr_color(1.0f, 1.0f, 1.0f, 1.0f, kModeGlow)});
}

void ParticleRenderer::add_orb(const Vec3& pos, float size, int value, float age) {
    if (!has_sprites_ || orbs_.size() >= 128u) return;
    // EntityXPOrb.getTextureByXP and RenderXPOrb's shimmer between yellow and green
    constexpr int kSteps[10] = {3, 7, 17, 37, 73, 149, 307, 617, 1237, 2477};
    int icon = 0;
    while (icon < 10 && value >= kSteps[icon]) ++icon;
    const float t = age * 0.5f;
    orbs_.push_back({{pos.x, pos.y, pos.z}, size, {static_cast<float>(1024 + icon + 1), 0.0f, 0.0f},
                     pack_pr_color((std::sin(t) + 1.0f) * 0.5f, 1.0f, (std::sin(t + 4.1887903f) + 1.0f) * 0.1f, 0.85f, kModeGlow)});
}

void ParticleRenderer::spawn_footprint(const Vec3& pos, float yaw_deg, const Vec3& tint) {
    if (bursts_.size() >= kMaxBursts) return;
    (void)yaw_deg;
    BurstParticle bp{};
    bp.pos = {pos.x, pos.y + 0.03f, pos.z};
    bp.vel = {0.0f, 0.0f, 0.0f};
    bp.max_life = 2.6f;
    bp.size = 0.13f;
    bp.r = static_cast<uint8_t>(std::clamp(tint.x, 0.0f, 1.0f) * 255.0f);
    bp.g = static_cast<uint8_t>(std::clamp(tint.y, 0.0f, 1.0f) * 255.0f);
    bp.b = static_cast<uint8_t>(std::clamp(tint.z, 0.0f, 1.0f) * 255.0f);
    bp.additive = false;
    bp.no_gravity = true;
    bursts_.push_back(bp);
}

void ParticleRenderer::spawn_splash_burst(const Vec3& pos, int count) {
    for (int i = 0; i < count; ++i) {
        const Vec3 at{pos.x + (rnd() - 0.5f) * 0.6f, pos.y + 0.1f, pos.z + (rnd() - 0.5f) * 0.6f};
        spawn_vanilla(5, at, {(rnd() - 0.5f) * 0.12f, 0.05f, (rnd() - 0.5f) * 0.12f}, 0, {1, 1, 1}, -1);
        if ((i & 1) == 0) spawn_vanilla(4, at, {}, 0, {1, 1, 1}, -1);
    }
}

void ParticleRenderer::spawn_breath_puff(const Vec3& pos, const Vec3& fwd) {
    if (bursts_.size() >= kMaxBursts) return;
    BurstParticle bp{};
    bp.pos = pos;
    bp.vel = {fwd.x * 0.42f, 0.18f, fwd.z * 0.42f};
    bp.max_life = 0.95f;
    bp.size = 0.14f;
    bp.r = 235; bp.g = 242; bp.b = 252;
    bp.additive = false;
    bp.no_gravity = true;
    bursts_.push_back(bp);
}

void ParticleRenderer::update_and_render(
    const Mat4& view_proj,
    const Vec3& eye,
    const Vec3& cam_right,
    const Vec3& cam_up,
    const ChunkWorld* world,
    const std::string& weather,
    float day_factor,
    int particle_level,
    float dt_sec,
    float time_sec,
    uint32_t frame_slot,
    float wind_x_in,
    float wind_z_in,
    bool underwater,
    float direct_exp) {
    last_count_ = 0;
    staging_.clear();
    if (!ring_ptr_ || particle_level <= 0) return;

    const float dt = std::clamp(dt_sec, 0.0f, 0.1f);
    const float density = (particle_level >= 3) ? 1.0f : ((particle_level == 2) ? 0.5f : 0.20f);

    // 1. Update transient combat bursts
    for (size_t i = 0; i < bursts_.size();) {
        BurstParticle& b = bursts_[i];
        b.life += dt;
        if (b.life >= b.max_life) {
            bursts_[i] = bursts_.back();
            bursts_.pop_back();
            continue;
        }
        if (!b.no_gravity) b.vel.y -= 16.0f * b.gravity * dt;
        if (b.drag < 1.0f) b.vel = b.vel * std::pow(b.drag, dt * 20.0f);
        Vec3 next = b.pos + b.vel * dt;
        if (b.collides && world && b.vel.y < 0.0f) {
            const uint16_t st = world->get_block_state(static_cast<int>(std::floor(next.x)), static_cast<int>(std::floor(next.y)), static_cast<int>(std::floor(next.z)));
            const int id = st >> 4;
            const bool passable = id == 0 || (id >= 8 && id <= 11) || id == 31 || id == 32 || (id >= 37 && id <= 40) || id == 50 || id == 51 || id == 55 || id == 63 || id == 68 || id == 78 || id == 106 || id == 175;
            if (!passable) {
                next.y = b.pos.y;
                b.vel = {b.vel.x * 0.6f, 0.0f, b.vel.z * 0.6f};
            }
        }
        b.pos = next;
        if (staging_.size() < kMaxParticles) {
            const float f = 1.0f - (b.life / b.max_life);
            if (b.sprite != 0u || b.chip_layer >= 0) {
                int cell = b.sprite;
                if (b.frames == 255u) cell += std::min(15, static_cast<int>((1.0f - f) * 16.0f));
                else if (b.frames > 0u) cell -= std::min<int>(b.frames, static_cast<int>((1.0f - f) * static_cast<float>(b.frames + 1)));
                staging_.push_back({{b.pos.x, b.pos.y, b.pos.z}, b.size * std::min(1.0f, 0.45f + f * 2.0f),
                                    {static_cast<float>(cell), static_cast<float>(b.chip_layer + 1), static_cast<float>(b.chip)},
                                    pack_pr_color(b.r / 255.0f, b.g / 255.0f, b.b / 255.0f, 1.0f, b.additive ? kModeGlow : kModeSoft)});
                ++i;
                continue;
            }
            staging_.push_back({
                {b.pos.x, b.pos.y, b.pos.z}, b.size * (0.5f + 0.5f * f),
                {0.0f, 0.0f, 0.0f},
                pack_pr_color(b.r / 255.0f, b.g / 255.0f, b.b / 255.0f, f * 0.92f,
                              b.additive ? kModeGlow : kModeSoft)
            });
        }
        ++i;
    }

    for (const ParticleGPU& o : orbs_) {
        if (staging_.size() < kMaxParticles) staging_.push_back(o);
    }
    orbs_.clear();

    // RenderLightningBolt: a jagged column that flickers, with a brighter core
    for (size_t i = 0; i < bolts_.size();) {
        Bolt& b = bolts_[i];
        b.life += dt;
        if (b.life > 0.45f) {
            bolts_[i] = bolts_.back();
            bolts_.pop_back();
            continue;
        }
        const uint32_t flick = static_cast<uint32_t>(b.life * 18.0f);
        if ((flick & 3u) != 2u) {
            for (uint32_t strand = 0; strand < 2u; ++strand) {
                const uint32_t sd = b.seed + flick / 3u * 977u + strand * 131u;
                Vec3 from = b.ground;
                for (uint32_t k = 0; k < 16u && staging_.size() + 2u < kMaxParticles; ++k) {
                    const Vec3 to{b.ground.x + (hash_f01(sd + k * 3u) - 0.5f) * (4.0f + k * 0.6f), b.ground.y + static_cast<float>(k + 1u) * 8.0f, b.ground.z + (hash_f01(sd + k * 3u + 1u) - 0.5f) * (4.0f + k * 0.6f)};
                    const Vec3 d = to - from, mid = (from + to) * 0.5f;
                    staging_.push_back({{mid.x, mid.y, mid.z}, 3.2f, {d.x, d.y, d.z}, pack_pr_color(0.62f, 0.66f, 1.0f, 0.55f, kModeStreak)});
                    staging_.push_back({{mid.x, mid.y, mid.z}, 1.1f, {d.x, d.y, d.z}, pack_pr_color(1.0f, 1.0f, 1.0f, 1.0f, kModeStreak)});
                    from = to;
                }
            }
        }
        ++i;
    }

    // 2. Ambient world emitters (deterministic cyclic GPU-friendly particles, zero GC/alloc!)
    for (size_t i = 0; i < emitters_.size(); ++i) {
        const Emitter& em = emitters_[i];
        const float dx = em.pos.x - eye.x, dy = em.pos.y - eye.y, dz = em.pos.z - eye.z;
        if (dx * dx + dy * dy + dz * dz > 58.0f * 58.0f) continue;
        const uint32_t seed = static_cast<uint32_t>(i) * 2654435761u;

        if (em.kind == 0) {
            // Waterfall mist plume
            const int n = std::max(1, static_cast<int>(6.0f * density));
            for (int k = 0; k < n && staging_.size() < kMaxParticles; ++k) {
                const uint32_t s = seed ^ static_cast<uint32_t>(k * 97);
                const float ph = std::fmod(time_sec * 0.42f + hash_f01(s), 1.0f);
                const float ox = (hash_f01(s + 1) - 0.5f) * 2.2f + std::sin(ph * 3.14f + k) * 0.45f;
                const float oz = (hash_f01(s + 2) - 0.5f) * 2.2f + std::cos(ph * 2.5f + k) * 0.45f;
                const float oy = ph * 2.1f;
                const float a = std::sin(ph * 3.14159f) * 0.36f;
                staging_.push_back({{em.pos.x + ox, em.pos.y + oy, em.pos.z + oz},
                                    0.42f + ph * 0.65f, {0, 0, 0},
                                    pack_pr_color(0.86f, 0.93f, 0.99f, a, kModeSoft)});
            }
        } else if (em.kind == 1) {
            // Chimney / furnace smoke
            const int n = std::max(1, static_cast<int>(5.0f * density));
            for (int k = 0; k < n && staging_.size() < kMaxParticles; ++k) {
                const uint32_t s = seed ^ static_cast<uint32_t>(k * 131);
                const float ph = std::fmod(time_sec * 0.24f + hash_f01(s), 1.0f);
                const float wind_x = ph * 2.2f * wind_x_in + std::sin(time_sec * 0.7f + k) * 0.25f;
                const float wind_z = ph * 2.2f * wind_z_in;
                const float oy = ph * 5.8f;
                const float a = std::sin(ph * 3.14159f) * 0.34f;
                const float shade = 0.68f + 0.16f * ph;
                staging_.push_back({{em.pos.x + wind_x, em.pos.y + oy, em.pos.z + wind_z},
                                    0.28f + ph * 0.62f, {0, 0, 0},
                                    pack_pr_color(shade, shade, shade + 0.02f, a, kModeSoft)});
            }
        } else if (em.kind == 2) {
            // Torch embers & cave lava sparks
            const int n = std::max(1, static_cast<int>(3.0f * density));
            for (int k = 0; k < n && staging_.size() < kMaxParticles; ++k) {
                const uint32_t s = seed ^ static_cast<uint32_t>(k * 71);
                const float ph = std::fmod(time_sec * 0.68f + hash_f01(s), 1.0f);
                const float ox = (hash_f01(s + 1) - 0.5f) * 0.6f + std::sin(time_sec * 2.2f + s) * 0.18f;
                const float oz = (hash_f01(s + 2) - 0.5f) * 0.6f + std::cos(time_sec * 2.0f + s) * 0.18f;
                const float oy = ph * 1.45f;
                const float a = (1.0f - ph) * 0.88f;
                staging_.push_back({{em.pos.x + ox, em.pos.y + oy, em.pos.z + oz},
                                    0.08f + (1.0f - ph) * 0.06f, {0, 0, 0},
                                    pack_pr_color(1.0f, 0.62f + 0.30f * (1.0f - ph), 0.18f, a, kModeGlow)});
            }
        } else if (em.kind == 3 && particle_level >= 2) {
            // Gently drifting autumn/green leaves under tree canopies
            const uint32_t s = seed ^ 0x55AAu;
            const float ph = std::fmod(time_sec * 0.18f + hash_f01(s), 1.0f);
            const float ox = std::sin(time_sec * 1.1f + s) * 1.4f + ph * 1.8f * wind_x_in;
            const float oz = std::cos(time_sec * 0.9f + s) * 1.1f + ph * 1.8f * wind_z_in;
            const float oy = -ph * 4.5f;
            const float a = std::sin(ph * 3.14159f) * 0.82f;
            const bool warm = (hash_u32(s) & 3u) == 0u;
            if (staging_.size() < kMaxParticles) {
                staging_.push_back({{em.pos.x + ox, em.pos.y + oy, em.pos.z + oz},
                                    0.075f, {0, 0, 0},
                                    pack_pr_color(warm ? 0.82f : 0.34f, warm ? 0.62f : 0.68f, warm ? 0.22f : 0.24f, a, kModeSoft)});
            }
        } else if (em.kind == 4 && day_factor < 0.58f) {
            // Glowing meadow fireflies at dusk & night!
            const float dusk_boost = std::clamp((0.58f - day_factor) / 0.45f, 0.0f, 1.0f);
            const float ox = std::sin(time_sec * 0.72f + i * 1.7f) * 2.1f;
            const float oy = std::sin(time_sec * 1.25f + i * 2.3f) * 0.65f + 0.55f;
            const float oz = std::cos(time_sec * 0.64f + i * 1.3f) * 2.1f;
            const float pulse = 0.45f + 0.55f * std::sin(time_sec * 2.6f + i * 3.1f);
            if (staging_.size() < kMaxParticles) {
                staging_.push_back({{em.pos.x + ox, em.pos.y + oy, em.pos.z + oz},
                                    0.11f, {0, 0, 0},
                                    pack_pr_color(0.76f, 1.0f, 0.32f, dusk_boost * pulse * 0.90f, kModeGlow)});
            }
        }
    }

    // 2b. ENT-06: ambient daytime gliding birds (dark stretched silhouettes circling far above the camera)
    if (particle_level >= 2 && day_factor > 0.45f && weather != "rain" && weather != "snow" && !underwater) {
        const float cx = std::floor(eye.x / 48.0f) * 48.0f + 24.0f;
        const float cz = std::floor(eye.z / 48.0f) * 48.0f + 24.0f;
        const int nb = (particle_level >= 3) ? 5 : 3;
        const float vis = std::clamp((day_factor - 0.45f) / 0.25f, 0.0f, 1.0f);
        for (int b = 0; b < nb && staging_.size() < kMaxParticles; ++b) {
            const uint32_t sd = 0xB1ED0000u + static_cast<uint32_t>(b) * 7919u;
            const float R = 22.0f + 30.0f * hash_f01(sd);
            const float w = (0.10f + 0.07f * hash_f01(sd + 1)) * ((b & 1) ? 1.0f : -1.0f);
            const float ph = hash_f01(sd + 2) * 6.2831853f;
            const float a = time_sec * w + ph;
            const float y = eye.y + 18.0f + 16.0f * hash_f01(sd + 3) + std::sin(time_sec * 0.3f + b) * 1.8f;
            const Vec3 pos{cx + std::cos(a) * R, y, cz + std::sin(a) * R};
            const float tx = -std::sin(a) * (w > 0 ? 1.0f : -1.0f), tz = std::cos(a) * (w > 0 ? 1.0f : -1.0f);
            const float flap = 0.5f + 0.5f * std::sin(time_sec * 5.5f + b * 2.0f);
            staging_.push_back({{pos.x, pos.y, pos.z}, 0.30f + 0.10f * flap, {tx * 0.5f, 0.0f, tz * 0.5f},
                                pack_pr_color(0.06f, 0.06f, 0.07f, 0.85f * vis, kModeSoft)});
        }
    }

    // 3. Camera-wrapped Rain / Snow Weather Volume (culled indoors where sky_light < 12!) + underwater bubbles (WTR-04)
    if (underwater) {
        const int bn = static_cast<int>(28.0f * density);
        for (int i = 0; i < bn && staging_.size() < kMaxParticles; ++i) {
            const uint32_t s = static_cast<uint32_t>(i) * 2654435761u ^ 0x5A5A5A5Au;
            const float ph = std::fmod(time_sec * 0.45f + hash_f01(s), 1.0f);
            const float bx = eye.x + (hash_f01(s + 1) - 0.5f) * 12.0f + std::sin(time_sec * 2.2f + i) * 0.25f;
            const float bz = eye.z + (hash_f01(s + 2) - 0.5f) * 12.0f + std::cos(time_sec * 1.9f + i) * 0.25f;
            const float by = eye.y - 4.0f + ph * 9.0f;
            // Cell 32 is vanilla's bubble. It faces the camera like every other particle.
            staging_.push_back({{bx, by, bz}, 0.045f + 0.03f * hash_f01(s + 3), {has_sprites_ ? 33.0f : 0.0f, 0, 0},
                                pack_pr_color(0.85f, 0.96f, 1.0f, std::min(1.0f, std::sin(ph * 3.14159f) * 1.6f), kModeSoft)});
        }
    }
    const bool is_rain = (weather == "rain");
    const bool is_snow = (weather == "snow");
    if (is_rain || is_snow) {
        const int target_n = static_cast<int>((is_rain ? 820.0f : 560.0f) * density);
        const float box_r = 22.0f;
        const float box_h = 20.0f;
        const float fall_speed = is_rain ? 17.5f : 2.1f;
        const float wind_x = (is_rain ? 2.4f : 0.8f) * wind_x_in;
        const float wind_z = (is_rain ? 2.4f : 0.8f) * wind_z_in;

        for (int i = 0; i < target_n && staging_.size() < kMaxParticles; ++i) {
            const uint32_t s = static_cast<uint32_t>(i) * 1597334677u ^ 0xA341316Cu;
            const float bx = (hash_f01(s + 1) - 0.5f) * 2.0f * box_r;
            const float by = (hash_f01(s + 2) - 0.5f) * box_h;
            const float bz = (hash_f01(s + 3) - 0.5f) * 2.0f * box_r;

            const float sx = std::fmod(bx + time_sec * wind_x + 2000.0f, 2.0f * box_r) - box_r + std::floor(eye.x * 0.5f) * 2.0f;
            const float sz = std::fmod(bz + time_sec * wind_z + 2000.0f, 2.0f * box_r) - box_r + std::floor(eye.z * 0.5f) * 2.0f;
            float sy = eye.y + 10.0f - std::fmod(by + time_sec * fall_speed + 2000.0f, box_h);
            if (is_snow) {
                const float drift = std::sin(time_sec * 1.6f + hash_f01(s + 4) * 6.28f) * 0.55f;
                const float psize = 0.070f + 0.045f * hash_f01(s + 5);
                if (world) {
                    const uint8_t sl = world->get_sky_light(
                        static_cast<int>(std::floor(sx + drift)),
                        static_cast<int>(std::floor(sy)),
                        static_cast<int>(std::floor(sz)));
                    if (sl < 12u) continue;
                }
                staging_.push_back({{sx + drift, sy, sz}, psize, {0, 0, 0},
                                    pack_pr_color(0.96f, 0.98f, 1.0f, 0.86f, kModeSoft)});
            } else {
                const int ix = static_cast<int>(std::floor(sx));
                const int iy = static_cast<int>(std::floor(sy));
                const int iz = static_cast<int>(std::floor(sz));
                if (world) {
                    const uint8_t sl = world->get_sky_light(ix, iy, iz);
                    if (sl < 12u) continue;
                }
                staging_.push_back({{sx, sy, sz}, 0.22f, {wind_x * 0.08f, 1.25f, wind_z * 0.08f},
                                    pack_pr_color(0.80f, 0.88f, 0.98f, 0.66f, kModeStreak)});
                // Periodic splash ripple on surface right under a subset of raindrops
                if (i < 180 && world && staging_.size() < kMaxParticles) {
                    const uint16_t cur = world->get_block_state(ix, iy - 1, iz);
                    const uint16_t at  = world->get_block_state(ix, iy, iz);
                    if (cur != 0u && at == 0u) {
                        staging_.push_back({{sx, static_cast<float>(iy) + 0.04f, sz},
                                            0.34f, {0, 0, 0},
                                            pack_pr_color(0.88f, 0.94f, 1.0f, 0.50f, kModeSplash)});
                    }
                }
            }
        }
    }

    const uint32_t count = static_cast<uint32_t>(staging_.size());
    if (count == 0u) return;
    last_count_ = count;

    const uint32_t slot = frame_slot % kInFlight;
    std::memcpy(ring_ptr_ + static_cast<size_t>(slot) * kMaxParticles,
                staging_.data(),
                static_cast<size_t>(count) * sizeof(ParticleGPU));

    gl::glEnable(GL_DEPTH_TEST);
    gl::glDepthFunc(GL_GREATER);
    gl::glDepthMask(GL_FALSE);
    gl::glDisable(GL_CULL_FACE);
    gl::glEnable(GL_BLEND);
    gl::glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

    gl::glUseProgram(program_);
    gl::glUniformMatrix4fv(u_vp_loc_, 1, GL_FALSE, view_proj.m);
    gl::glUniform3f(u_right_loc_, cam_right.x, cam_right.y, cam_right.z);
    gl::glUniform3f(u_up_loc_, cam_up.x, cam_up.y, cam_up.z);
    if (u_direct_exp_loc_ >= 0) gl::glUniform1f(u_direct_exp_loc_, direct_exp);
    const float lit = 0.30f + 1.25f * std::clamp(day_factor, 0.0f, 1.0f);
    gl::glUniform3f(u_light_loc_, lit, lit, lit * 1.04f);
    if (sprite_tex_) gl::glBindTextureUnit(0, sprite_tex_);
    if (block_array_) gl::glBindTextureUnit(1, block_array_);
    gl::glBindVertexArray(vao_);
    gl::glDrawArraysInstancedBaseInstance(GL_TRIANGLE_STRIP, 0, 4, static_cast<GLsizei>(count),
                                          slot * kMaxParticles);

    gl::glDepthMask(GL_TRUE);
    gl::glDisable(GL_BLEND);
    gl::glEnable(GL_CULL_FACE);
}

}  // namespace ss
