#include "render/world_text.hpp"

#include "render/gl_loader.hpp"
#include "render/shader_cache.hpp"

#include <algorithm>
#include <cstddef>

namespace ss {

namespace {

const char* kVS = R"GLSL(#version 460 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec2 aUV;
layout(location = 2) in vec4 aColor;
layout(location = 3) in float aLayer;
uniform mat4 uViewProj;
layout(location = 0) out vec3 vUV;
layout(location = 1) flat out vec4 vColor;
void main() {
    vUV = vec3(aUV, aLayer);
    vColor = aColor;
    gl_Position = uViewProj * vec4(aPos, 1.0);
}
)GLSL";

const char* kFS = R"GLSL(#version 460 core
layout(binding = 0) uniform sampler2D uFont;
layout(binding = 1) uniform sampler2DArray uMaps;
uniform float uDirectExp;
uniform vec3 uLight;
layout(location = 0) in vec3 vUV;
layout(location = 1) flat in vec4 vColor;
layout(location = 0) out vec4 outColor;
void main() {
    vec4 t = vUV.z < 0.0 ? texture(uFont, vUV.xy) : texture(uMaps, vUV);
    if (t.a * vColor.a < 0.3) discard;
    vec3 c = t.rgb * vColor.rgb;
    if (vUV.z >= 0.0) {
        // Pictures keep the exact colors the server painted. Without the tone curve in here they get its inverse.
        if (uDirectExp <= 0.0) c = c * c * 1.15 / max(vec3(1.06) - c * 0.55, vec3(0.3));
        outColor = vec4(c, 1.0);
        return;
    }
    c = c * c * uLight;
    if (uDirectExp > 0.0) {
        vec3 r = inversesqrt(c * uDirectExp + 0.039);
        c = clamp(0.974046 + r * (0.167320 + r * (-0.317983 + r * (0.084250 - r * 0.006989))), 0.0, 1.0);
    }
    outColor = vec4(c, 1.0);
}
)GLSL";

/// MapColor.mapColorArray
constexpr uint32_t kMapColors[36] = {0x000000, 0x7FB238, 0xF7E9A3, 0xA7A7A7, 0xFF0000, 0xA0A0FF, 0xA7A7A7, 0x007C00, 0xFFFFFF, 0xA4A8B8, 0x976D4D, 0x707070,
                                     0x4040FF, 0x8F7748, 0xFFFCF5, 0xD87F33, 0xB24CD8, 0x6699D8, 0xE5E533, 0x7FCC19, 0xF27FA5, 0x4C4C4C, 0x999999, 0x4C7F99,
                                     0x7F3FB2, 0x334CB2, 0x664C33, 0x667F33, 0x993333, 0x191919, 0xFAEE4D, 0x5CDBD5, 0x4A80FF, 0x00D93A, 0x815631, 0x700200};

}  // namespace

bool WorldText::init() {
    prog_ = gl::build_or_load_cached_program("world_text_v2", kVS, kFS);
    if (!prog_) return false;
    u_vp_ = gl::glGetUniformLocation(prog_, "uViewProj");
    u_exp_ = gl::glGetUniformLocation(prog_, "uDirectExp");
    u_light_ = gl::glGetUniformLocation(prog_, "uLight");

    constexpr uint32_t kQuads = kMaxSignQuads + kMaxMapQuads * 3u;
    std::vector<uint32_t> idx;
    idx.reserve(kMaxSignQuads * 6u);
    for (uint32_t q = 0; q < kMaxSignQuads; ++q) {
        for (uint32_t k : {0u, 1u, 2u, 0u, 2u, 3u}) idx.push_back(q * 4u + k);
    }
    gl::glCreateBuffers(1, &ibo_);
    gl::glNamedBufferStorage(ibo_, static_cast<GLsizeiptr>(idx.size() * sizeof(uint32_t)), idx.data(), 0);
    gl::glCreateBuffers(1, &vbo_);
    gl::glNamedBufferStorage(vbo_, static_cast<GLsizeiptr>(kQuads * 4u * sizeof(Vertex)), nullptr, GL_DYNAMIC_STORAGE_BIT);

    gl::glCreateVertexArrays(1, &vao_);
    gl::glVertexArrayVertexBuffer(vao_, 0, vbo_, 0, static_cast<GLsizei>(sizeof(Vertex)));
    gl::glVertexArrayElementBuffer(vao_, ibo_);
    struct Attr {
        GLuint at;
        GLint n;
        GLenum type;
        GLboolean norm;
        size_t offset;
    };
    for (const Attr& a : {Attr{0, 3, GL_FLOAT, GL_FALSE, offsetof(Vertex, pos)}, Attr{1, 2, GL_FLOAT, GL_FALSE, offsetof(Vertex, uv)},
                          Attr{2, 4, GL_UNSIGNED_BYTE, GL_TRUE, offsetof(Vertex, rgba)}, Attr{3, 1, GL_FLOAT, GL_FALSE, offsetof(Vertex, layer)}}) {
        gl::glEnableVertexArrayAttrib(vao_, a.at);
        gl::glVertexArrayAttribFormat(vao_, a.at, a.n, a.type, a.norm, static_cast<GLuint>(a.offset));
        gl::glVertexArrayAttribBinding(vao_, a.at, 0);
    }
    return true;
}

void WorldText::destroy() {
    if (map_tex_) gl::glDeleteTextures(1, &map_tex_);
    if (vbo_) gl::glDeleteBuffers(1, &vbo_);
    if (ibo_) gl::glDeleteBuffers(1, &ibo_);
    if (vao_) gl::glDeleteVertexArrays(1, &vao_);
    if (prog_) gl::glDeleteProgram(prog_);
    map_tex_ = vbo_ = ibo_ = vao_ = prog_ = 0;
    map_layer_.clear();
    map_cap_ = 0;
    sign_quads_ = 0;
}

void WorldText::quad(std::vector<Vertex>& out, const Vec3& p, const Vec3& r, const Vec3& d, const float (&uv)[4], uint32_t rgba, float layer) {
    // Counter-clockwise seen from the front: top left, bottom left, bottom right, top right
    const Vec3 at[4] = {p, p + d, p + d + r, p + r};
    const float u[4] = {uv[0], uv[0], uv[2], uv[2]}, v[4] = {uv[1], uv[3], uv[3], uv[1]};
    for (int i = 0; i < 4; ++i) out.push_back({{at[i].x, at[i].y, at[i].z}, {u[i], v[i]}, rgba, layer});
}

void WorldText::begin_signs() { signs_.clear(); }

void WorldText::sign_line(HudRenderer& hud, const Vec3& origin, const Vec3& right, const Vec3& down, std::string_view text, uint32_t rgba, float light) {
    float x = hud.text_width(text) * -0.5f;
    auto lit = [&](uint32_t c) {
        uint32_t o = c & 0xFF000000u;
        for (uint32_t sh = 0; sh < 24u; sh += 8u) o |= static_cast<uint32_t>(static_cast<float>((c >> sh) & 0xFFu) * light) << sh;
        return o;
    };
    McStyle st;
    uint32_t color = lit(rgba);
    for (size_t i = 0; i < text.size() && signs_.size() + 8u <= kMaxSignQuads * 4u;) {
        char code = 0;
        if (const size_t n = mc_control_len(text, i, &code)) {
            if (code) {
                st.apply(code);
                color = rgba;
                if (st.color >= 0) {
                    const uint32_t c = kMcTextColors[st.color];
                    color = 0xFF000000u | ((c & 0xFFu) << 16) | (c & 0xFF00u) | (c >> 16);
                }
                color = lit(color);
            }
            i += n;
            continue;
        }
        const GuiAssets::Glyph g = hud.gui_mut().glyph(GuiAssets::next_code_point(text, i), 16.0f);
        if (g.w > 0.0f) {
            const float u0 = static_cast<float>(g.cell.x) / HudRenderer::kAtlasW, v0 = static_cast<float>(HudRenderer::kGuiY + g.cell.y) / HudRenderer::kAtlasH;
            const float uv[4] = {u0, v0, u0 + static_cast<float>(g.cell.w) / HudRenderer::kAtlasW, v0 + static_cast<float>(g.cell.h) / HudRenderer::kAtlasH};
            for (int pass = 0; pass < (st.bold ? 2 : 1); ++pass) quad(signs_, origin + right * (x + static_cast<float>(pass)), right * g.w, down * 8.0f, uv, color, -1.0f);
        }
        x += g.advance + (st.bold ? 1.0f : 0.0f);
    }
}

void WorldText::end_signs() {
    sign_quads_ = static_cast<uint32_t>(signs_.size() / 4u);
    if (sign_quads_ > 0u && vbo_) gl::glNamedBufferSubData(vbo_, 0, static_cast<GLsizeiptr>(signs_.size() * sizeof(Vertex)), signs_.data());
}

void WorldText::upload_map(int32_t id, uint32_t version, const std::vector<uint8_t>& colors) {
    if (colors.size() < 128u * 128u) return;
    ++clock_;
    auto it = map_layer_.find(id);
    if (it != map_layer_.end()) {
        it->second.used = clock_;
        if (it->second.version == version) return;
    } else {
        Layer l{static_cast<uint32_t>(map_layer_.size()), version, clock_};
        if (map_layer_.size() >= kMapLayers) {
            auto oldest = std::min_element(map_layer_.begin(), map_layer_.end(), [](const auto& a, const auto& b) { return a.second.used < b.second.used; });
            l.index = oldest->second.index;
            map_layer_.erase(oldest);
        } else if (l.index >= map_cap_) {
            grow_maps();
        }
        it = map_layer_.emplace(id, l).first;
    }
    it->second.version = version;
    scratch_.resize(128u * 128u * 4u);
    constexpr uint32_t kShade[4] = {180, 220, 255, 135};
    for (size_t i = 0; i < 128u * 128u; ++i) {
        const uint32_t c = colors[i] / 4u < 36u ? kMapColors[colors[i] / 4u] : 0u, s = kShade[colors[i] & 3u];
        scratch_[i * 4u] = static_cast<uint8_t>(((c >> 16) & 0xFFu) * s / 255u);
        scratch_[i * 4u + 1u] = static_cast<uint8_t>(((c >> 8) & 0xFFu) * s / 255u);
        scratch_[i * 4u + 2u] = static_cast<uint8_t>((c & 0xFFu) * s / 255u);
        scratch_[i * 4u + 3u] = colors[i] < 4u ? 0u : 255u;
    }
    gl::glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    // Smaller copies for far away, or a wall of pictures flickers while walking
    const GLint layer = static_cast<GLint>(it->second.index);
    uint32_t n = 128u;
    for (GLint mip = 0; mip < kMapMips; ++mip) {
        gl::glTextureSubImage3D(map_tex_, mip, 0, 0, layer, static_cast<GLsizei>(n), static_cast<GLsizei>(n), 1, GL_RGBA, GL_UNSIGNED_BYTE, scratch_.data());
        const uint32_t h = n / 2u;
        for (uint32_t y = 0; y < h; ++y) {
            for (uint32_t x = 0; x < h; ++x) {
                for (uint32_t c = 0; c < 4u; ++c) {
                    const auto px = [&](uint32_t a, uint32_t b) { return static_cast<uint32_t>(scratch_[((y * 2u + b) * n + x * 2u + a) * 4u + c]); };
                    scratch_[(y * h + x) * 4u + c] = static_cast<uint8_t>((px(0, 0) + px(1, 0) + px(0, 1) + px(1, 1) + 2u) / 4u);
                }
            }
        }
        n = h;
    }
}

/// Twice as many layers, with what is already there.
void WorldText::grow_maps() {
    const uint32_t cap = map_cap_ == 0u ? 64u : std::min(map_cap_ * 2u, kMapLayers);
    uint32_t tex = 0;
    gl::glCreateTextures(GL_TEXTURE_2D_ARRAY, 1, &tex);
    gl::glTextureStorage3D(tex, kMapMips, GL_RGBA8, 128, 128, static_cast<GLsizei>(cap));
    gl::glTextureParameteri(tex, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    gl::glTextureParameteri(tex, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    gl::glTextureParameteri(tex, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl::glTextureParameteri(tex, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    if (map_tex_) {
        for (GLint mip = 0; mip < kMapMips; ++mip) {
            gl::glCopyImageSubData(map_tex_, GL_TEXTURE_2D_ARRAY, mip, 0, 0, 0, tex, GL_TEXTURE_2D_ARRAY, mip, 0, 0, 0, 128 >> mip, 128 >> mip, static_cast<GLsizei>(map_cap_));
        }
        gl::glDeleteTextures(1, &map_tex_);
    }
    map_tex_ = tex;
    map_cap_ = cap;
}

void WorldText::push_map(int32_t id, const Vec3& corner, const Vec3& right, const Vec3& down, float light) {
    const auto it = map_layer_.find(id);
    if (it == map_layer_.end() || maps_.size() + 4u > kMaxMapQuads * 4u) return;
    const uint32_t g = static_cast<uint32_t>(std::clamp(light, 0.0f, 1.0f) * 255.0f);
    quad(maps_, corner, right, down, {0.0f, 0.0f, 1.0f, 1.0f}, 0xFF000000u | g | (g << 8) | (g << 16), static_cast<float>(it->second.index));
}

void WorldText::draw(const Mat4& vp, uint32_t first, uint32_t quads, float direct_exp, const Vec3& light) {
    gl::glEnable(GL_DEPTH_TEST);
    gl::glDepthFunc(GL_GREATER);
    gl::glDepthMask(GL_FALSE);
    gl::glDisable(GL_BLEND);
    gl::glDisable(GL_CULL_FACE);
    gl::glUseProgram(prog_);
    gl::glUniformMatrix4fv(u_vp_, 1, GL_FALSE, vp.m);
    gl::glUniform1f(u_exp_, direct_exp);
    gl::glUniform3f(u_light_, light.x, light.y, light.z);
    gl::glBindVertexArray(vao_);
    gl::glDrawElementsInstancedBaseVertexBaseInstance(GL_TRIANGLES, static_cast<GLsizei>(quads * 6u), GL_UNSIGNED_INT, nullptr, 1, static_cast<GLint>(first * 4u), 0u);
    gl::glDepthMask(GL_TRUE);
    gl::glEnable(GL_CULL_FACE);
}

void WorldText::draw_signs(const Mat4& vp, uint32_t atlas_tex, float day, float direct_exp) {
    if (sign_quads_ == 0u || !prog_) return;
    gl::glBindTextureUnit(0, atlas_tex);
    if (map_tex_) gl::glBindTextureUnit(1, map_tex_);
    const float l = 0.25f + 1.45f * std::clamp(day, 0.0f, 1.0f);
    draw(vp, 0u, sign_quads_, direct_exp, {l, l, l});
}

void WorldText::draw_maps(const Mat4& vp, float direct_exp) {
    if (maps_.empty() || !prog_ || !map_tex_) return;
    map_slot_ = (map_slot_ + 1u) % 3u;
    const uint32_t first = kMaxSignQuads + map_slot_ * kMaxMapQuads;
    gl::glNamedBufferSubData(vbo_, static_cast<GLintptr>(static_cast<size_t>(first) * 4u * sizeof(Vertex)), static_cast<GLsizeiptr>(maps_.size() * sizeof(Vertex)), maps_.data());
    gl::glBindTextureUnit(1, map_tex_);
    draw(vp, first, static_cast<uint32_t>(maps_.size() / 4u), direct_exp, {1.5f, 1.5f, 1.5f});
    maps_.clear();
}

}  // namespace ss
