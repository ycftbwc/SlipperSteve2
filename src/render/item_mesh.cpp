#include "render/item_mesh.hpp"

#include "game/inventory.hpp"
#include "render/entity_renderer.hpp"
#include "render/gl_loader.hpp"
#include "render/hud_renderer.hpp"
#include "render/shader_cache.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>

namespace ss {

namespace {

const char* kVS = R"GLSL(#version 460 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec2 aUV;
layout(location = 2) in vec4 aNormFace;
layout(location = 3) in vec4 aRow0;
layout(location = 4) in vec4 aRow1;
layout(location = 5) in vec4 aRow2;
layout(location = 6) in vec4 aUvRect;
layout(location = 7) in vec4 aColor;
layout(location = 8) in uvec4 aFlagsLayers;

uniform mat4 uViewProj;

layout(location = 0) out vec3 vUV;
layout(location = 1) out vec3 vWorld;
layout(location = 2) flat out vec3 vNormal;
layout(location = 3) flat out vec4 vTint;
layout(location = 4) flat out uint vFlags;

void main() {
    vec4 p = vec4(aPos, 1.0);
    vWorld = vec3(dot(aRow0, p), dot(aRow1, p), dot(aRow2, p));
    vec3 n = aNormFace.xyz;
    vNormal = normalize(vec3(dot(aRow0.xyz, n), dot(aRow1.xyz, n), dot(aRow2.xyz, n)));
    vFlags = aFlagsLayers.x;
    int face = int(aNormFace.w * 127.0 + 0.5);
    vTint = aColor;
    if ((vFlags & 512u) != 0u) {
        uint pair = face < 2 ? aFlagsLayers.y : face < 4 ? aFlagsLayers.z : aFlagsLayers.w;
        vUV = vec3(aUV, float((face & 1) != 0 ? pair >> 16 : pair & 0xFFFFu));
        if ((vFlags & 1024u) != 0u) {
            if (face == 5) vTint.rgb = vec3(1.0);
            if (face < 4) vFlags |= 2048u;
        }
    } else {
        vUV = vec3(aUvRect.xy + aUV * aUvRect.zw, 0.0);
    }
    gl_Position = uViewProj * vec4(vWorld, 1.0);
}
)GLSL";

const char* kFS = R"GLSL(#version 460 core
layout(binding = 0) uniform sampler2D uItemAtlas;
layout(binding = 1) uniform sampler2DArray uBlockArray;
uniform vec3 uEye;
uniform vec3 uSunDir;
uniform vec3 uSunColor;
uniform vec3 uAmbient;
uniform float uTime;
uniform float uDirectExp;
uniform vec2 uFogParams;
uniform vec3 uSkyHorizon;
uniform vec4 uHit;
uniform vec3 uGlint;
layout(location = 21) uniform float uSaturation;

layout(location = 0) in vec3 vUV;
layout(location = 1) in vec3 vWorld;
layout(location = 2) flat in vec3 vNormal;
layout(location = 3) flat in vec4 vTint;
layout(location = 4) flat in uint vFlags;
layout(location = 0) out vec4 fragColor;

void main() {
    vec4 tex;
    if ((vFlags & 512u) != 0u) {
        tex = texture(uBlockArray, vUV);
    } else {
        tex = texture(uItemAtlas, vUV.xy);
        tex.rgb *= tex.rgb;
    }
    // Solid blocks ignore alpha: on a grass side it marks where the grass color goes, not holes
    if (tex.a < 0.35 && (vFlags & (512u | 4096u)) != 512u) discard;
    vec3 col = tex.rgb * vTint.rgb * vTint.rgb;
    if ((vFlags & 2048u) != 0u) col = mix(tex.rgb, dot(tex.rgb, vec3(0.299, 0.587, 0.114)) * 1.95 * vTint.rgb * vTint.rgb, tex.a);
    float ndl = max(0.0, (dot(vNormal, uSunDir) + 0.35) * 0.74);
    vec3 lit = col * (uAmbient + uSunColor * ndl * 0.85) * vTint.a;
    lit = mix(lit, uHit.rgb, float(vFlags & 255u) * (uHit.a * 0.8 / 255.0));
    if ((vFlags & 256u) != 0u) {
        float g = sin((vWorld.x + vWorld.y * 1.7 + vWorld.z) * 9.0 - uTime * 3.0) * 0.5 + 0.5;
        lit += uGlint * (g * g * 0.40);
    }
    float ff = clamp(length(uEye - vWorld) * uFogParams.x + uFogParams.y, 0.0, 1.0);
    lit = mix(lit, uSkyHorizon, ff * ff * (3.0 - 2.0 * ff));
    if (uDirectExp > 0.0) {
        vec3 r = inversesqrt(max(lit * uDirectExp, vec3(0.0)) + 0.039);
        lit = clamp(0.974046 + r * (0.167320 + r * (-0.317983 + r * (0.084250 - r * 0.006989))), 0.0, 1.0);
        lit = clamp(mix(vec3(dot(lit, vec3(0.2126, 0.7152, 0.0722))), lit, uSaturation), 0.0, 1.0);
    }
    fragColor = vec4(lit, 1.0);
}
)GLSL";

constexpr float kHalfDepth = 0.5f / 16.0f;

void push_quad(std::vector<ItemMeshRenderer::Vertex>& out, const Vec3 (&p)[4], const float (&uv)[4][2], const Vec3& n, uint8_t face) {
    for (int i = 0; i < 4; ++i) {
        ItemMeshRenderer::Vertex v{};
        v.pos[0] = p[i].x;
        v.pos[1] = p[i].y;
        v.pos[2] = p[i].z;
        for (int k = 0; k < 2; ++k) v.uv[k] = static_cast<uint16_t>(std::clamp(uv[i][k], 0.0f, 1.0f) * 65535.0f + 0.5f);
        v.normal[0] = static_cast<int8_t>(n.x * 127.0f);
        v.normal[1] = static_cast<int8_t>(n.y * 127.0f);
        v.normal[2] = static_cast<int8_t>(n.z * 127.0f);
        v.face = face;
        out.push_back(v);
    }
}

void build_cube(std::vector<ItemMeshRenderer::Vertex>& out) {
    constexpr float h = 0.5f;
    constexpr float uv[4][2] = {{0, 1}, {1, 1}, {1, 0}, {0, 0}};
    // Order +Z -Z +X -X +Y -Y, each counter-clockwise from its lower left corner
    push_quad(out, {{-h, -h, h}, {h, -h, h}, {h, h, h}, {-h, h, h}}, uv, {0, 0, 1}, 0);
    push_quad(out, {{h, -h, -h}, {-h, -h, -h}, {-h, h, -h}, {h, h, -h}}, uv, {0, 0, -1}, 1);
    push_quad(out, {{h, -h, h}, {h, -h, -h}, {h, h, -h}, {h, h, h}}, uv, {1, 0, 0}, 2);
    push_quad(out, {{-h, -h, -h}, {-h, -h, h}, {-h, h, h}, {-h, h, -h}}, uv, {-1, 0, 0}, 3);
    push_quad(out, {{-h, h, h}, {h, h, h}, {h, h, -h}, {-h, h, -h}}, uv, {0, 1, 0}, 4);
    push_quad(out, {{-h, -h, -h}, {h, -h, -h}, {h, -h, h}, {-h, -h, h}}, uv, {0, -1, 0}, 5);
}

}  // namespace

bool ItemMeshRenderer::is_block_model(int16_t id) {
    if (id < 1 || id > 255) return false;
    switch (id) {
        case 6: case 26: case 27: case 28: case 30: case 31: case 32: case 34: case 36: case 37: case 38: case 39: case 40:
        case 50: case 51: case 55: case 59: case 63: case 64: case 65: case 66: case 68: case 69: case 71: case 75: case 76:
        case 83: case 90: case 92: case 93: case 94: case 101: case 102: case 104: case 105: case 106: case 111: case 115:
        case 117: case 118: case 119: case 127: case 131: case 132: case 140: case 141: case 142: case 144: case 149: case 150:
        case 157: case 160: case 175: case 176: case 177: case 193: case 194: case 195: case 196: case 197:
            return false;
        default: return true;
    }
}

void ItemMeshRenderer::build_sprite(const uint8_t* rgba, uint32_t stride, uint32_t size, uint32_t cell, std::vector<Vertex>& out) {
    const int step = static_cast<int>(std::max(cell, 1u));
    const int n = static_cast<int>(size) / step;
    const float px = 1.0f / static_cast<float>(n);
    // A coarse cell is solid once half of its pixels are
    std::vector<uint8_t> mask(static_cast<size_t>(n) * static_cast<size_t>(n));
    if (cell > 0u) {
        for (int y = 0; y < n; ++y) {
            for (int x = 0; x < n; ++x) {
                int hits = 0;
                for (int k = 0; k < step * step; ++k) {
                    const size_t sx = static_cast<size_t>(x * step + k % step), sy = static_cast<size_t>(y * step + k / step);
                    hits += rgba[(sy * stride + sx) * 4u + 3u] >= 90u;
                }
                mask[static_cast<size_t>(y * n + x)] = hits * 2 >= step * step;
            }
        }
    }
    auto solid = [&](int x, int y) { return x >= 0 && y >= 0 && x < n && y < n && mask[static_cast<size_t>(y * n + x)] != 0u; };
    constexpr float z = kHalfDepth;
    // A hair inside the icon, so rounding at the border never samples its neighbor in the atlas
    constexpr float a0 = 0.002f, a1 = 1.0f - a0;
    push_quad(out, {{-0.5f, -0.5f, z}, {0.5f, -0.5f, z}, {0.5f, 0.5f, z}, {-0.5f, 0.5f, z}},
              {{a0, a1}, {a1, a1}, {a1, a0}, {a0, a0}}, {0, 0, 1}, 0);
    push_quad(out, {{0.5f, -0.5f, -z}, {-0.5f, -0.5f, -z}, {-0.5f, 0.5f, -z}, {0.5f, 0.5f, -z}},
              {{a1, a1}, {a0, a1}, {a0, a0}, {a1, a0}}, {0, 0, -1}, 1);

    if (cell == 0u) return;
    // Side faces: one quad per run of outline pixels, colored by the pixel it belongs to
    for (int line = 0; line < n; ++line) {
        for (int side = 0; side < 4; ++side) {
            const int dx = side == 0 ? 1 : side == 1 ? -1 : 0, dy = side == 2 ? -1 : side == 3 ? 1 : 0;
            const bool vertical = dx != 0;
            for (int i = 0; i < n;) {
                auto edge = [&](int k) {
                    const int x = vertical ? line : k, y = vertical ? k : line;
                    return solid(x, y) && !solid(x + dx, y + dy);
                };
                if (!edge(i)) {
                    ++i;
                    continue;
                }
                const int start = i;
                while (i < n && edge(i)) ++i;
                const float a = static_cast<float>(start) * px, b = static_cast<float>(i) * px;
                const float mid = (static_cast<float>(line) + 0.5f) * px;
                if (vertical) {
                    const float x = (static_cast<float>(line) + (dx > 0 ? 1.0f : 0.0f)) * px - 0.5f;
                    const float y0 = 0.5f - b, y1 = 0.5f - a, s = static_cast<float>(dx);
                    push_quad(out, {{x, y0, z * s}, {x, y0, -z * s}, {x, y1, -z * s}, {x, y1, z * s}},
                              {{mid, b}, {mid, b}, {mid, a}, {mid, a}}, {s, 0, 0}, 0);
                } else {
                    const float y = 0.5f - (static_cast<float>(line) + (dy > 0 ? 1.0f : 0.0f)) * px;
                    const float x0 = a - 0.5f, x1 = b - 0.5f, s = static_cast<float>(-dy);
                    push_quad(out, {{x0, y, z * s}, {x1, y, z * s}, {x1, y, -z * s}, {x0, y, -z * s}},
                              {{a, mid}, {b, mid}, {b, mid}, {a, mid}}, {0, s, 0}, 0);
                }
            }
        }
    }
}

bool ItemMeshRenderer::init() {
    program_ = gl::build_or_load_cached_program("item_mesh_v2", kVS, kFS);
    if (!program_) return false;
    u_vp_ = gl::glGetUniformLocation(program_, "uViewProj");
    u_eye_ = gl::glGetUniformLocation(program_, "uEye");
    u_sun_dir_ = gl::glGetUniformLocation(program_, "uSunDir");
    u_sun_ = gl::glGetUniformLocation(program_, "uSunColor");
    u_amb_ = gl::glGetUniformLocation(program_, "uAmbient");
    u_time_ = gl::glGetUniformLocation(program_, "uTime");
    u_hit_ = gl::glGetUniformLocation(program_, "uHit");
    u_glint_ = gl::glGetUniformLocation(program_, "uGlint");
    u_exp_ = gl::glGetUniformLocation(program_, "uDirectExp");
    u_fog_ = gl::glGetUniformLocation(program_, "uFogParams");
    u_sky_ = gl::glGetUniformLocation(program_, "uSkyHorizon");

    gl::glCreateBuffers(1, &vbo_);
    gl::glNamedBufferStorage(vbo_, static_cast<GLsizeiptr>(kMaxVertices * sizeof(Vertex)), nullptr, GL_DYNAMIC_STORAGE_BIT);
    std::vector<uint16_t> idx;
    idx.reserve(kMaxMeshQuads * 6u);
    for (uint32_t q = 0; q < kMaxMeshQuads; ++q) {
        for (const uint32_t c : {0u, 1u, 2u, 0u, 2u, 3u}) idx.push_back(static_cast<uint16_t>(q * 4u + c));
    }
    gl::glCreateBuffers(1, &ibo_);
    gl::glNamedBufferStorage(ibo_, static_cast<GLsizeiptr>(idx.size() * sizeof(uint16_t)), idx.data(), 0);
    const GLbitfield flags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
    const GLsizeiptr bytes = static_cast<GLsizeiptr>(kSlots * kMaxInstances * sizeof(Instance));
    gl::glCreateBuffers(1, &inst_vbo_);
    gl::glNamedBufferStorage(inst_vbo_, bytes, nullptr, flags);
    inst_ptr_ = static_cast<Instance*>(gl::glMapNamedBufferRange(inst_vbo_, 0, bytes, flags));
    if (!inst_ptr_) return false;

    gl::glCreateVertexArrays(1, &vao_);
    gl::glVertexArrayVertexBuffer(vao_, 0, vbo_, 0, static_cast<GLsizei>(sizeof(Vertex)));
    gl::glVertexArrayVertexBuffer(vao_, 1, inst_vbo_, 0, static_cast<GLsizei>(sizeof(Instance)));
    gl::glVertexArrayBindingDivisor(vao_, 1, 1);
    gl::glVertexArrayElementBuffer(vao_, ibo_);
    auto attrib = [&](GLuint loc, GLuint binding, GLint n, GLenum type, GLboolean norm, size_t off) {
        gl::glEnableVertexArrayAttrib(vao_, loc);
        gl::glVertexArrayAttribFormat(vao_, loc, n, type, norm, static_cast<GLuint>(off));
        gl::glVertexArrayAttribBinding(vao_, loc, binding);
    };
    attrib(0, 0, 3, GL_FLOAT, GL_FALSE, offsetof(Vertex, pos));
    attrib(1, 0, 2, GL_UNSIGNED_SHORT, GL_TRUE, offsetof(Vertex, uv));
    attrib(2, 0, 4, GL_BYTE, GL_TRUE, offsetof(Vertex, normal));
    for (GLuint i = 0; i < 3; ++i) attrib(3 + i, 1, 4, GL_FLOAT, GL_FALSE, offsetof(Instance, m) + i * 16u);
    attrib(6, 1, 4, GL_FLOAT, GL_FALSE, offsetof(Instance, uv));
    attrib(7, 1, 4, GL_UNSIGNED_BYTE, GL_TRUE, offsetof(Instance, color));
    gl::glEnableVertexArrayAttrib(vao_, 8);
    gl::glVertexArrayAttribIFormat(vao_, 8, 4, GL_UNSIGNED_INT, static_cast<GLuint>(offsetof(Instance, flags)));
    gl::glVertexArrayAttribBinding(vao_, 8, 1);
    return true;
}

void ItemMeshRenderer::destroy() {
    if (inst_vbo_ && inst_ptr_) gl::glUnmapNamedBuffer(inst_vbo_);
    inst_ptr_ = nullptr;
    for (uint32_t* b : {&vbo_, &ibo_, &inst_vbo_}) {
        if (*b) gl::glDeleteBuffers(1, b);
        *b = 0;
    }
    if (vao_) gl::glDeleteVertexArrays(1, &vao_);
    if (program_) gl::glDeleteProgram(program_);
    vao_ = program_ = 0;
    meshes_.clear();
    vertex_end_ = 0;
}

void ItemMeshRenderer::set_atlas(const ItemTextureAtlas* atlas, uint32_t atlas_tex, uint32_t block_array) {
    atlas_ = atlas;
    atlas_tex_ = atlas_tex;
    block_array_ = block_array;
}

const ItemMeshRenderer::Mesh* ItemMeshRenderer::mesh_for(uint32_t key) {
    if (const auto it = meshes_.find(key); it != meshes_.end()) return &it->second;
    scratch_.clear();
    if (key == kBlockKey) {
        build_cube(scratch_);
    } else {
        constexpr uint32_t t = ItemTextureAtlas::kTile;
        constexpr uint32_t kCell[4] = {1u, 2u, 4u, 0u};
        const uint32_t tile = key & ((1u << kLodShift) - 1u);
        const uint32_t x = (tile % ItemTextureAtlas::kCols) * t, y = (tile / ItemTextureAtlas::kCols) * t;
        build_sprite(&atlas_->pixels[(static_cast<size_t>(y) * ItemTextureAtlas::kAtlasW + x) * 4u], ItemTextureAtlas::kAtlasW, t, kCell[key >> kLodShift], scratch_);
    }
    const uint32_t n = static_cast<uint32_t>(scratch_.size());
    if (vertex_end_ + n > kMaxVertices || n > kMaxMeshQuads * 4u) return nullptr;
    gl::glNamedBufferSubData(vbo_, static_cast<GLintptr>(vertex_end_ * sizeof(Vertex)), static_cast<GLsizeiptr>(n * sizeof(Vertex)), scratch_.data());
    const Mesh m{vertex_end_, n / 4u * 6u};
    vertex_end_ += n;
    return &meshes_.emplace(key, m).first->second;
}

void ItemMeshRenderer::add(const Mat4& model, int16_t id, int16_t damage, std::string_view name, const BlockPalette* pal, Style style) {
    if (id <= 0 || !atlas_ || !program_ || queue_.size() >= kMaxInstances) return;
    Queued q{};
    Instance& in = q.inst;
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 4; ++c) in.m[r * 4 + c] = model.m[c * 4 + r];
    }
    uint32_t rgb = style.rgb;
    in.flags = static_cast<uint32_t>(std::clamp(style.hurt, 0.0f, 1.0f) * 255.0f) | (style.enchanted ? 256u : 0u);
    if (pal && block_array_ && is_block_model(id)) {
        q.mesh_key = kBlockKey;
        const bool cutout = id == 18 || id == 161 || id == 20 || id == 95 || id == 52;
        in.flags |= 512u | (style.tint_top_only ? 1024u : 0u) | (cutout ? 4096u : 0u);
        const uint16_t st = static_cast<uint16_t>(((id & 0xFF) << 4) | (damage & 0xF));
        constexpr uint32_t kFace[6] = {4, 5, 0, 1, 2, 3};
        for (int f = 0; f < 6; ++f) {
            const uint16_t l = pal->layer_for_face(st, kFace[f]);
            in.layer[f] = (l == 0xFFFFu) ? 0u : l;
        }
    } else {
        const IconUV uv = atlas_->lookup_named(id, damage, name);
        const uint32_t col = static_cast<uint32_t>(uv.u0 * static_cast<float>(ItemTextureAtlas::kCols) + 0.01f);
        const uint32_t row = static_cast<uint32_t>(uv.v0 * static_cast<float>(ItemTextureAtlas::kRows) + 0.01f);
        q.mesh_key = row * ItemTextureAtlas::kCols + col;
        in.uv[0] = static_cast<float>(col) / static_cast<float>(ItemTextureAtlas::kCols);
        in.uv[1] = static_cast<float>(row) / static_cast<float>(ItemTextureAtlas::kRows) * HudRenderer::kItemVScale;
        in.uv[2] = 1.0f / static_cast<float>(ItemTextureAtlas::kCols);
        in.uv[3] = HudRenderer::kItemVScale / static_cast<float>(ItemTextureAtlas::kRows);
        if (uv.tint_fallback && rgb == 0xFFFFFFu) rgb = item_meta_for(id, damage).rgba & 0xFFFFFFu;
    }
    in.color = ((rgb >> 16) & 0xFFu) | (rgb & 0xFF00u) | ((rgb & 0xFFu) << 16) |
               (static_cast<uint32_t>(std::clamp(style.light, 0.0f, 1.0f) * 255.0f + 0.5f) << 24);
    queue_.push_back(q);
}

void ItemMeshRenderer::flush(const Mat4& view_proj, const Vec3& eye, const EntityLightParams& lp, bool first_person, float time_sec) {
    if (queue_.empty()) return;
    if (!first_person) {
        for (Queued& q : queue_) {
            if (q.mesh_key == kBlockKey) continue;
            const float dx = q.inst.m[3] - eye.x, dy = q.inst.m[7] - eye.y, dz = q.inst.m[11] - eye.z;
            q.mesh_key |= lod_for(dx * dx + dy * dy + dz * dz) << kLodShift;
        }
    }
    std::sort(queue_.begin(), queue_.end(), [](const Queued& a, const Queued& b) { return a.mesh_key < b.mesh_key; });
    slot_ = (slot_ + 1u) % kSlots;
    const uint32_t base = slot_ * kMaxInstances;
    for (size_t i = 0; i < queue_.size(); ++i) inst_ptr_[base + i] = queue_[i].inst;

    gl::glEnable(GL_DEPTH_TEST);
    gl::glDepthFunc(GL_GREATER);
    gl::glDepthMask(GL_TRUE);
    gl::glDisable(GL_BLEND);
    gl::glEnable(GL_CULL_FACE);
    gl::glCullFace(GL_BACK);
    gl::glUseProgram(program_);
    gl::glUniformMatrix4fv(u_vp_, 1, GL_FALSE, view_proj.m);
    gl::glUniform3f(u_eye_, eye.x, eye.y, eye.z);
    // The hand lives in view space, so its light comes from a fixed direction over the shoulder
    const Vec3 dir = first_person ? Vec3{0.3422f, 0.8311f, 0.4400f} : lp.sun_dir;
    gl::glUniform3f(u_sun_dir_, dir.x, dir.y, dir.z);
    gl::glUniform3f(u_sun_, lp.sun_col.x * 0.70f + 0.30f, lp.sun_col.y * 0.70f + 0.30f, lp.sun_col.z * 0.70f + 0.30f);
    // Vanilla lights items with white light. Only a hint of the sky's blue stays, a full dose turns gold green
    const Vec3 amb{(lp.sky_zen.x + lp.sky_hor.x) * 0.40f + 0.15f, (lp.sky_zen.y + lp.sky_hor.y) * 0.40f + 0.15f,
                   (lp.sky_zen.z + lp.sky_hor.z) * 0.40f + 0.15f};
    const float grey = amb.x * 0.30f + amb.y * 0.59f + amb.z * 0.11f;
    gl::glUniform3f(u_amb_, grey + (amb.x - grey) * 0.15f, grey + (amb.y - grey) * 0.15f, grey + (amb.z - grey) * 0.15f);
    gl::glUniform1f(u_time_, time_sec);
    gl::glUniform4f(u_hit_, hit_color_.x * 1.15f, hit_color_.y * 1.15f, hit_color_.z * 1.15f, hit_strength_);
    gl::glUniform3f(u_glint_, glint_.x, glint_.y, glint_.z);
    gl::glUniform1f(u_exp_, lp.direct_exp);
    gl::glUniform1f(21, lp.saturation);
    if (first_person) gl::glUniform2f(u_fog_, 0.0f, 0.0f);
    else gl::glUniform2f(u_fog_, lp.fog_inv, lp.fog_bias);
    gl::glUniform3f(u_sky_, lp.sky_hor.x, lp.sky_hor.y, lp.sky_hor.z);
    gl::glBindTextureUnit(0, atlas_tex_);
    gl::glBindTextureUnit(1, block_array_);
    gl::glBindVertexArray(vao_);

    for (size_t i = 0; i < queue_.size();) {
        size_t j = i + 1;
        while (j < queue_.size() && queue_[j].mesh_key == queue_[i].mesh_key) ++j;
        if (const Mesh* m = mesh_for(queue_[i].mesh_key)) {
            gl::glDrawElementsInstancedBaseVertexBaseInstance(GL_TRIANGLES, static_cast<GLsizei>(m->count), GL_UNSIGNED_SHORT, nullptr,
                                                              static_cast<GLsizei>(j - i), static_cast<GLint>(m->first), base + static_cast<uint32_t>(i));
        }
        i = j;
    }
    queue_.clear();
}

}  // namespace ss
