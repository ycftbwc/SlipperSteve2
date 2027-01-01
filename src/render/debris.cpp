#include "render/debris.hpp"

#include "render/gl_loader.hpp"
#include "render/shader_cache.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace ss {

namespace {

const char* kVS = R"GLSL(#version 460 core
layout(location = 0) in vec4 aPosLight;
layout(location = 1) in vec4 aHalfLayer;
layout(location = 2) in vec4 aRot;
layout(location = 3) in vec4 aUV;
layout(location = 4) in vec4 aTint;
uniform mat4 uViewProj;
uniform vec3 uEye;
uniform vec3 uSun;
uniform vec3 uAmbient;
layout(location = 0) out vec3 vUV;
layout(location = 1) flat out vec3 vLit;
const vec3 N[6] = vec3[6](vec3(0,0,1), vec3(0,0,-1), vec3(1,0,0), vec3(-1,0,0), vec3(0,1,0), vec3(0,-1,0));
const vec3 U[6] = vec3[6](vec3(1,0,0), vec3(-1,0,0), vec3(0,0,-1), vec3(0,0,1), vec3(1,0,0), vec3(1,0,0));
const vec3 V[6] = vec3[6](vec3(0,1,0), vec3(0,1,0), vec3(0,1,0), vec3(0,1,0), vec3(0,0,-1), vec3(0,0,1));
const vec2 Q[6] = vec2[6](vec2(0,0), vec2(1,0), vec2(1,1), vec2(0,0), vec2(1,1), vec2(0,1));
vec3 turn(vec3 p, vec4 q) { return p + 2.0 * cross(q.xyz, cross(q.xyz, p) + q.w * p); }
void main() {
    // The three sides that face the camera
    vec3 cam = turn(uEye - aPosLight.xyz, vec4(-aRot.xyz, aRot.w));
    int f = (gl_VertexID / 6) * 2;
    if (dot(cam, N[f]) < 0.0) f += 1;
    vec2 q = Q[gl_VertexID % 6];
    vec3 p = (N[f] + U[f] * (q.x * 2.0 - 1.0) + V[f] * (q.y * 2.0 - 1.0)) * aHalfLayer.xyz;
    vec3 n = turn(N[f], aRot);
    vUV = vec3(aUV.xy + vec2(q.x, 1.0 - q.y) * aUV.z, aHalfLayer.w);
    float sun = max(0.0, (dot(n, normalize(vec3(0.36, 0.89, 0.27))) + 0.25) * 0.8);
    vLit = aHalfLayer.w < 0.0 ? aTint.rgb : aTint.rgb * (uAmbient + uSun * sun) * aPosLight.w;
    gl_Position = uViewProj * vec4(aPosLight.xyz + turn(p, aRot), 1.0);
}
)GLSL";

const char* kFS = R"GLSL(#version 460 core
layout(binding = 0) uniform sampler2DArray uBlocks;
uniform float uDirectExp;
layout(location = 0) in vec3 vUV;
layout(location = 1) flat in vec3 vLit;
layout(location = 0) out vec4 outColor;
void main() {
    vec3 lit = vLit;
    if (vUV.z >= 0.0) {
        vec4 t = texture(uBlocks, vUV);
        if (t.a < 0.35) discard;
        lit *= t.rgb;
    }
    if (uDirectExp > 0.0) {
        vec3 r = inversesqrt(max(lit * uDirectExp, vec3(0.0)) + 0.039);
        lit = clamp(0.974046 + r * (0.167320 + r * (-0.317983 + r * (0.084250 - r * 0.006989))), 0.0, 1.0);
    }
    outColor = vec4(lit, 1.0);
}
)GLSL";

}  // namespace

bool DebrisRenderer::init() {
    if (prog_ || failed_) return !failed_;
    prog_ = gl::build_or_load_cached_program("debris_v1", kVS, kFS);
    if (!prog_) {
        failed_ = true;
        return false;
    }
    u_vp_ = gl::glGetUniformLocation(prog_, "uViewProj");
    u_eye_ = gl::glGetUniformLocation(prog_, "uEye");
    u_sun_ = gl::glGetUniformLocation(prog_, "uSun");
    u_amb_ = gl::glGetUniformLocation(prog_, "uAmbient");
    u_exp_ = gl::glGetUniformLocation(prog_, "uDirectExp");
    gl::glCreateBuffers(1, &vbo_);
    gl::glNamedBufferStorage(vbo_, static_cast<GLsizeiptr>(kSlots * (kMaxPieces + kMaxDots) * sizeof(Instance)), nullptr, GL_DYNAMIC_STORAGE_BIT);
    gl::glCreateVertexArrays(1, &vao_);
    gl::glVertexArrayVertexBuffer(vao_, 0, vbo_, 0, static_cast<GLsizei>(sizeof(Instance)));
    for (GLuint i = 0; i < 5u; ++i) {
        gl::glEnableVertexArrayAttrib(vao_, i);
        gl::glVertexArrayAttribFormat(vao_, i, 4, GL_FLOAT, GL_FALSE, i * 16u);
        gl::glVertexArrayAttribBinding(vao_, i, 0);
    }
    gl::glVertexArrayBindingDivisor(vao_, 0, 1);
    return true;
}

void DebrisRenderer::destroy() {
    if (vbo_) gl::glDeleteBuffers(1, &vbo_);
    if (vao_) gl::glDeleteVertexArrays(1, &vao_);
    if (prog_) gl::glDeleteProgram(prog_);
    vbo_ = vao_ = prog_ = 0;
}

void DebrisRenderer::shatter(int x, int y, int z, int layer, const Vec3& tint, float light, const Vec3& push) {
    std::uniform_real_distribution<float> r01(0.0f, 1.0f);
    auto rnd = [&] { return r01(rng_) * 2.0f - 1.0f; };
    // Three by three by three cells; some stay together as bigger lumps and some crumble away
    constexpr int kCells = 3;
    if (pieces_.size() + 20u > kMaxPieces) pieces_.erase(pieces_.begin(), pieces_.begin() + 20);
    for (int i = 0; i < kCells * kCells * kCells && pieces_.size() < kMaxPieces; ++i) {
        if (r01(rng_) < 0.36f) continue;
        const Vec3 cell{(static_cast<float>(i % kCells) + 0.5f) / kCells, (static_cast<float>(i / kCells % kCells) + 0.5f) / kCells, (static_cast<float>(i / (kCells * kCells)) + 0.5f) / kCells};
        Piece p;
        p.half = 0.055f + 0.075f * r01(rng_);
        p.pos = Vec3{static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)} + cell;
        const Vec3 out = cell - Vec3{0.5f, 0.5f, 0.5f};
        p.vel = out * 2.4f + push + Vec3{rnd() * 0.7f, 1.3f + r01(rng_) * 1.5f, rnd() * 0.7f};
        for (float& s : p.spin) s = rnd() * 9.0f;
        p.u = std::min(cell.x - 1.0f / 6.0f, 1.0f - 2.0f * p.half);
        p.v = std::min(1.0f - cell.y - 1.0f / 6.0f, 1.0f - 2.0f * p.half);
        p.layer = layer;
        p.tint = tint;
        p.light = light;
        p.life = 2.6f + 1.8f * r01(rng_);
        pieces_.push_back(p);
    }
}

void DebrisRenderer::step(float dt, const ChunkWorld& world) {
    if (pieces_.empty()) return;
    dt = std::clamp(dt, 0.0f, 0.05f);
    std::vector<AABB> boxes;
    auto solid = [&](const Vec3& at, float h) {
        const double d = static_cast<double>(h);
        boxes.clear();
        collect_colliding_boxes(world, AABB{at.x - d, at.y - d, at.z - d, at.x + d, at.y + d, at.z + d}, boxes);
        return !boxes.empty();
    };
    for (Piece& p : pieces_) {
        p.age += dt;
        if (p.resting) {
            // The block below may have gone in the meantime
            if (static_cast<int>(p.age * 4.0f) != static_cast<int>((p.age - dt) * 4.0f) && !solid({p.pos.x, p.pos.y - 0.04f, p.pos.z}, p.half)) p.resting = false;
            continue;
        }
        p.vel.y -= 17.0f * dt;
        const float h = p.half;
        Vec3 next = p.pos;
        next.y += p.vel.y * dt;
        bool floor = false;
        if (solid(next, h)) {
            floor = p.vel.y < 0.0f;
            const float hard = std::fabs(p.vel.y);
            p.vel.y = hard > 1.4f ? -p.vel.y * 0.34f : 0.0f;
            next.y = p.pos.y;
        }
        const float keep = floor ? std::exp(-7.0f * dt) : std::exp(-0.4f * dt);
        p.vel.x *= keep;
        p.vel.z *= keep;
        next.x += p.vel.x * dt;
        if (solid(next, h)) {
            next.x = p.pos.x;
            p.vel.x *= -0.3f;
        }
        next.z += p.vel.z * dt;
        if (solid(next, h)) {
            next.z = p.pos.z;
            p.vel.z *= -0.3f;
        }
        p.pos = next;
        if (floor) {
            // On the ground it rolls as fast as it slides
            p.spin[0] = p.vel.z / h * 0.8f;
            p.spin[2] = -p.vel.x / h * 0.8f;
            p.spin[1] *= keep;
        }
        // Small turn around the spin axis
        const float q[4] = {p.rot[0], p.rot[1], p.rot[2], p.rot[3]}, hx = p.spin[0] * dt * 0.5f, hy = p.spin[1] * dt * 0.5f, hz = p.spin[2] * dt * 0.5f;
        p.rot[0] = q[0] + hx * q[3] + hy * q[2] - hz * q[1];
        p.rot[1] = q[1] + hy * q[3] + hz * q[0] - hx * q[2];
        p.rot[2] = q[2] + hz * q[3] + hx * q[1] - hy * q[0];
        p.rot[3] = q[3] - hx * q[0] - hy * q[1] - hz * q[2];
        const float inv = 1.0f / std::sqrt(p.rot[0] * p.rot[0] + p.rot[1] * p.rot[1] + p.rot[2] * p.rot[2] + p.rot[3] * p.rot[3]);
        for (float& c : p.rot) c *= inv;
        if (floor && p.vel.x * p.vel.x + p.vel.z * p.vel.z < 0.02f && p.vel.y == 0.0f) p.resting = true;
    }
    std::erase_if(pieces_, [](const Piece& p) { return p.age >= p.life || p.pos.y < -20.0f; });
}

void DebrisRenderer::dot(const Vec3& at, const Vec3& half, const Vec3& color) {
    if (staging_.size() < kMaxDots) staging_.push_back({{at.x, at.y, at.z}, 1.0f, {half.x, half.y, half.z}, -1.0f, {0, 0, 0, 1}, {0, 0}, 0.0f, 0.0f, {color.x, color.y, color.z, 1.0f}});
}

void DebrisRenderer::draw(const Mat4& view_proj, const Vec3& eye, uint32_t block_array, const Vec3& sun, const Vec3& ambient, float direct_exp) {
    for (const Piece& p : pieces_) {
        const Vec3 d = p.pos - eye;
        if (d.x * d.x + d.y * d.y + d.z * d.z > 40.0f * 40.0f) continue;
        // They shrink away at the end instead of blinking out
        const float h = p.half * std::min(1.0f, (p.life - p.age) * 2.5f);
        staging_.push_back({{p.pos.x, p.pos.y - (p.half - h), p.pos.z}, p.light, {h, h, h}, static_cast<float>(p.layer), {p.rot[0], p.rot[1], p.rot[2], p.rot[3]},
                            {std::max(p.u, 0.0f), std::max(p.v, 0.0f)}, 2.0f * p.half, 0.0f, {p.tint.x, p.tint.y, p.tint.z, 1.0f}});
    }
    if (staging_.empty() || !init()) {
        staging_.clear();
        return;
    }
    slot_ = (slot_ + 1u) % kSlots;
    const size_t first = slot_ * (kMaxPieces + kMaxDots), n = std::min(staging_.size(), kMaxPieces + kMaxDots);
    gl::glNamedBufferSubData(vbo_, static_cast<GLintptr>(first * sizeof(Instance)), static_cast<GLsizeiptr>(n * sizeof(Instance)), staging_.data());
    gl::glEnable(GL_DEPTH_TEST);
    gl::glDepthFunc(GL_GREATER);
    gl::glDepthMask(GL_TRUE);
    gl::glDisable(GL_BLEND);
    gl::glDisable(GL_CULL_FACE);
    gl::glUseProgram(prog_);
    gl::glUniformMatrix4fv(u_vp_, 1, GL_FALSE, view_proj.m);
    gl::glUniform3f(u_eye_, eye.x, eye.y, eye.z);
    gl::glUniform3f(u_sun_, sun.x, sun.y, sun.z);
    gl::glUniform3f(u_amb_, ambient.x, ambient.y, ambient.z);
    gl::glUniform1f(u_exp_, direct_exp);
    gl::glBindTextureUnit(0, block_array);
    gl::glBindVertexArray(vao_);
    gl::glDrawArraysInstancedBaseInstance(GL_TRIANGLES, 0, 18, static_cast<GLsizei>(n), static_cast<GLuint>(first));
    gl::glEnable(GL_CULL_FACE);
    staging_.clear();
}

}  // namespace ss
