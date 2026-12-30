#include "render/particle_renderer.hpp"
#include "render/gl_loader.hpp"
#include "render/shader_cache.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace ss {

namespace {

// Upper byte of rgba_flags:
//   bits 24..29 = quantized alpha (0..63 -> 0..1)
//   bits 30..31 = mode: 0=soft disc (smoke/mist/snow), 1=glow additive (ember/firefly/spark),
//                       2=streak (rain), 3=ring/splash (rain ripple / leaf quad)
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
    gl_Position = uViewProj * vec4(wp, 1.0);
}
)GLSL";

const char* kParticleFS = R"GLSL(#version 460 core
uniform float uDirectExp;
layout(location = 0) in vec2 vCorner;
layout(location = 1) flat in vec4 vColor;
layout(location = 2) flat in uint vMode;

layout(location = 0) out vec4 fragColor;

vec3 maybeTone(vec3 lit) {
    if (uDirectExp <= 0.0) return lit;
    vec3 x = max(lit * uDirectExp, vec3(0.0));
    vec3 m = clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
    vec3 s = sqrt(m);
    return mix(s, sqrt(s), 0.182);
}

void main() {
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

}  // namespace

ParticleRenderer::~ParticleRenderer() {
    destroy();
}

bool ParticleRenderer::init() {
    program_ = gl::build_or_load_cached_program("particles_v2", kParticleVS, kParticleFS);
    if (!program_) return false;
    u_vp_loc_ = gl::glGetUniformLocation(program_, "uViewProj");
    u_right_loc_ = gl::glGetUniformLocation(program_, "uCamRight");
    u_up_loc_ = gl::glGetUniformLocation(program_, "uCamUp");
    u_direct_exp_loc_ = gl::glGetUniformLocation(program_, "uDirectExp");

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
    for (int i = 0; i < count && bursts_.size() < 256u; ++i) {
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

void ParticleRenderer::spawn_block_break_debris(const Vec3& pos, const Vec3& color, int count) {
    for (int i = 0; i < count && bursts_.size() < 256u; ++i) {
        rng_state_ = hash_u32(rng_state_ + 0x7F4A7C15u + static_cast<uint32_t>(i));
        const float a = static_cast<float>(rng_state_ & 0xFFFFu) / 65536.0f * 6.2831853f;
        const float sp = 1.0f + 1.6f * hash_f01(rng_state_ ^ 0x5A5Au);
        BurstParticle bp{};
        bp.pos = {pos.x + (hash_f01(rng_state_ ^ 0x11u) - 0.5f) * 0.7f,
                  pos.y + (hash_f01(rng_state_ ^ 0x22u) - 0.5f) * 0.7f,
                  pos.z + (hash_f01(rng_state_ ^ 0x33u) - 0.5f) * 0.7f};
        bp.vel = {std::cos(a) * sp, 1.2f + 1.4f * hash_f01(rng_state_ ^ 0x44u), std::sin(a) * sp};
        bp.max_life = 0.5f + 0.4f * hash_f01(rng_state_ ^ 0x55u);
        bp.size = 0.05f + 0.045f * hash_f01(rng_state_ ^ 0x66u);
        const float shade = 0.75f + 0.25f * hash_f01(rng_state_ ^ 0x77u);
        bp.r = static_cast<uint8_t>(std::clamp(color.x * shade, 0.0f, 1.0f) * 255.0f);
        bp.g = static_cast<uint8_t>(std::clamp(color.y * shade, 0.0f, 1.0f) * 255.0f);
        bp.b = static_cast<uint8_t>(std::clamp(color.z * shade, 0.0f, 1.0f) * 255.0f);
        bp.additive = false;
        bursts_.push_back(bp);
    }
}

void ParticleRenderer::spawn_footprint(const Vec3& pos, float yaw_deg, const Vec3& tint) {
    if (bursts_.size() >= 256u) return;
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
    spawn_burst({pos.x, pos.y + 0.15f, pos.z}, count, 0.72f, 0.88f, 1.0f, 3.0f, false);
}

void ParticleRenderer::spawn_breath_puff(const Vec3& pos, const Vec3& fwd) {
    if (bursts_.size() >= 256u) return;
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
        if (!b.no_gravity) b.vel.y -= 9.5f * dt;
        b.pos = b.pos + b.vel * dt;
        if (staging_.size() < kMaxParticles) {
            const float f = 1.0f - (b.life / b.max_life);
            staging_.push_back({
                {b.pos.x, b.pos.y, b.pos.z}, b.size * (0.5f + 0.5f * f),
                {0.0f, 0.0f, 0.0f},
                pack_pr_color(b.r / 255.0f, b.g / 255.0f, b.b / 255.0f, f * 0.92f,
                              b.additive ? kModeGlow : kModeSoft)
            });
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
            staging_.push_back({{bx, by, bz}, 0.055f + 0.03f * hash_f01(s + 3), {0, 0, 0},
                                pack_pr_color(0.75f, 0.94f, 1.0f, std::sin(ph * 3.14159f) * 0.72f, kModeSplash)});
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
    gl::glBindVertexArray(vao_);
    gl::glDrawArraysInstancedBaseInstance(GL_TRIANGLE_STRIP, 0, 4, static_cast<GLsizei>(count),
                                          slot * kMaxParticles);

    gl::glDepthMask(GL_TRUE);
    gl::glDisable(GL_BLEND);
    gl::glEnable(GL_CULL_FACE);
}

}  // namespace ss
