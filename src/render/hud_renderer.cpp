#include "render/hud_renderer.hpp"
#include "render/gl_loader.hpp"
#include "render/shader_cache.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace ss {

namespace {

// Public-domain 8x8 font for ASCII 0x20..0x7E, used when no resource pack font is found. Bit 0 is the left pixel.
constexpr uint8_t kFont8x8[95][8] = {
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, // ' '
    {0x18,0x3C,0x3C,0x18,0x18,0x00,0x18,0x00}, // '!'
    {0x36,0x36,0x00,0x00,0x00,0x00,0x00,0x00}, // '"'
    {0x36,0x36,0x7F,0x36,0x7F,0x36,0x36,0x00}, // '#'
    {0x0C,0x3E,0x03,0x1E,0x30,0x1F,0x0C,0x00}, // '$'
    {0x00,0x63,0x33,0x18,0x0C,0x66,0x63,0x00}, // '%'
    {0x1C,0x36,0x1C,0x6E,0x3B,0x33,0x6E,0x00}, // '&'
    {0x06,0x06,0x03,0x00,0x00,0x00,0x00,0x00}, // '\''
    {0x18,0x0C,0x06,0x06,0x06,0x0C,0x18,0x00}, // '('
    {0x06,0x0C,0x18,0x18,0x18,0x0C,0x06,0x00}, // ')'
    {0x00,0x66,0x3C,0xFF,0x3C,0x66,0x00,0x00}, // '*'
    {0x00,0x0C,0x0C,0x3F,0x0C,0x0C,0x00,0x00}, // '+'
    {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C,0x06}, // ','
    {0x00,0x00,0x00,0x3F,0x00,0x00,0x00,0x00}, // '-'
    {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C,0x00}, // '.'
    {0x60,0x30,0x18,0x0C,0x06,0x03,0x01,0x00}, // '/'
    {0x3E,0x63,0x73,0x7B,0x6F,0x67,0x3E,0x00}, // '0'
    {0x0C,0x0E,0x0C,0x0C,0x0C,0x0C,0x3F,0x00}, // '1'
    {0x1E,0x33,0x30,0x1C,0x06,0x33,0x3F,0x00}, // '2'
    {0x1E,0x33,0x30,0x1C,0x30,0x33,0x1E,0x00}, // '3'
    {0x38,0x3C,0x36,0x33,0x7F,0x30,0x78,0x00}, // '4'
    {0x3F,0x03,0x1F,0x30,0x30,0x33,0x1E,0x00}, // '5'
    {0x1C,0x06,0x03,0x1F,0x33,0x33,0x1E,0x00}, // '6'
    {0x3F,0x33,0x30,0x18,0x0C,0x0C,0x0C,0x00}, // '7'
    {0x1E,0x33,0x33,0x1E,0x33,0x33,0x1E,0x00}, // '8'
    {0x1E,0x33,0x33,0x3E,0x30,0x18,0x0E,0x00}, // '9'
    {0x00,0x0C,0x0C,0x00,0x00,0x0C,0x0C,0x00}, // ':'
    {0x00,0x0C,0x0C,0x00,0x00,0x0C,0x0C,0x06}, // ';'
    {0x18,0x0C,0x06,0x03,0x06,0x0C,0x18,0x00}, // '<'
    {0x00,0x00,0x3F,0x00,0x00,0x3F,0x00,0x00}, // '='
    {0x06,0x0C,0x18,0x30,0x18,0x0C,0x06,0x00}, // '>'
    {0x1E,0x33,0x30,0x18,0x0C,0x00,0x0C,0x00}, // '?'
    {0x3E,0x63,0x7B,0x7B,0x7B,0x03,0x1E,0x00}, // '@'
    {0x0C,0x1E,0x33,0x33,0x3F,0x33,0x33,0x00}, // 'A'
    {0x3F,0x66,0x66,0x3E,0x66,0x66,0x3F,0x00}, // 'B'
    {0x3C,0x66,0x03,0x03,0x03,0x66,0x3C,0x00}, // 'C'
    {0x1F,0x36,0x66,0x66,0x66,0x36,0x1F,0x00}, // 'D'
    {0x7F,0x46,0x16,0x1E,0x16,0x46,0x7F,0x00}, // 'E'
    {0x7F,0x46,0x16,0x1E,0x16,0x06,0x0F,0x00}, // 'F'
    {0x3C,0x66,0x03,0x03,0x73,0x66,0x7C,0x00}, // 'G'
    {0x33,0x33,0x33,0x3F,0x33,0x33,0x33,0x00}, // 'H'
    {0x1E,0x0C,0x0C,0x0C,0x0C,0x0C,0x1E,0x00}, // 'I'
    {0x78,0x30,0x30,0x30,0x33,0x33,0x1E,0x00}, // 'J'
    {0x67,0x66,0x36,0x1E,0x36,0x66,0x67,0x00}, // 'K'
    {0x0F,0x06,0x06,0x06,0x46,0x66,0x7F,0x00}, // 'L'
    {0x63,0x77,0x7F,0x7F,0x6B,0x63,0x63,0x00}, // 'M'
    {0x63,0x67,0x6F,0x7B,0x73,0x63,0x63,0x00}, // 'N'
    {0x1C,0x36,0x63,0x63,0x63,0x36,0x1C,0x00}, // 'O'
    {0x3F,0x66,0x66,0x3E,0x06,0x06,0x0F,0x00}, // 'P'
    {0x1E,0x33,0x33,0x33,0x3B,0x1E,0x38,0x00}, // 'Q'
    {0x3F,0x66,0x66,0x3E,0x36,0x66,0x67,0x00}, // 'R'
    {0x1E,0x33,0x07,0x0E,0x38,0x33,0x1E,0x00}, // 'S'
    {0x3F,0x2D,0x0C,0x0C,0x0C,0x0C,0x1E,0x00}, // 'T'
    {0x33,0x33,0x33,0x33,0x33,0x33,0x3F,0x00}, // 'U'
    {0x33,0x33,0x33,0x33,0x33,0x1E,0x0C,0x00}, // 'V'
    {0x63,0x63,0x63,0x6B,0x7F,0x77,0x63,0x00}, // 'W'
    {0x63,0x63,0x36,0x1C,0x1C,0x36,0x63,0x00}, // 'X'
    {0x33,0x33,0x33,0x1E,0x0C,0x0C,0x1E,0x00}, // 'Y'
    {0x7F,0x63,0x31,0x18,0x4C,0x66,0x7F,0x00}, // 'Z'
    {0x1E,0x06,0x06,0x06,0x06,0x06,0x1E,0x00}, // '['
    {0x03,0x06,0x0C,0x18,0x30,0x60,0x40,0x00}, // '\\'
    {0x1E,0x18,0x18,0x18,0x18,0x18,0x1E,0x00}, // ']'
    {0x08,0x1C,0x36,0x63,0x00,0x00,0x00,0x00}, // '^'
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xFF}, // '_'
    {0x0C,0x0C,0x18,0x00,0x00,0x00,0x00,0x00}, // '`'
    {0x00,0x00,0x1E,0x30,0x3E,0x33,0x6E,0x00}, // 'a'
    {0x07,0x06,0x06,0x3E,0x66,0x66,0x3B,0x00}, // 'b'
    {0x00,0x00,0x1E,0x33,0x03,0x33,0x1E,0x00}, // 'c'
    {0x38,0x30,0x30,0x3E,0x33,0x33,0x6E,0x00}, // 'd'
    {0x00,0x00,0x1E,0x33,0x3F,0x03,0x1E,0x00}, // 'e'
    {0x1C,0x36,0x06,0x0F,0x06,0x06,0x0F,0x00}, // 'f'
    {0x00,0x00,0x6E,0x33,0x33,0x3E,0x30,0x1F}, // 'g'
    {0x07,0x06,0x36,0x6E,0x66,0x66,0x67,0x00}, // 'h'
    {0x0C,0x00,0x0E,0x0C,0x0C,0x0C,0x1E,0x00}, // 'i'
    {0x30,0x00,0x30,0x30,0x30,0x33,0x33,0x1E}, // 'j'
    {0x07,0x06,0x66,0x36,0x1E,0x36,0x67,0x00}, // 'k'
    {0x0E,0x0C,0x0C,0x0C,0x0C,0x0C,0x1E,0x00}, // 'l'
    {0x00,0x00,0x33,0x7F,0x7F,0x6B,0x63,0x00}, // 'm'
    {0x00,0x00,0x1F,0x33,0x33,0x33,0x33,0x00}, // 'n'
    {0x00,0x00,0x1E,0x33,0x33,0x33,0x1E,0x00}, // 'o'
    {0x00,0x00,0x3B,0x66,0x66,0x3E,0x06,0x0F}, // 'p'
    {0x00,0x00,0x6E,0x33,0x33,0x3E,0x30,0x78}, // 'q'
    {0x00,0x00,0x3B,0x6E,0x66,0x06,0x0F,0x00}, // 'r'
    {0x00,0x00,0x3E,0x03,0x1E,0x30,0x1F,0x00}, // 's'
    {0x08,0x0C,0x3E,0x0C,0x0C,0x2C,0x18,0x00}, // 't'
    {0x00,0x00,0x33,0x33,0x33,0x33,0x6E,0x00}, // 'u'
    {0x00,0x00,0x33,0x33,0x33,0x1E,0x0C,0x00}, // 'v'
    {0x00,0x00,0x63,0x6B,0x7F,0x7F,0x36,0x00}, // 'w'
    {0x00,0x00,0x63,0x36,0x1C,0x36,0x63,0x00}, // 'x'
    {0x00,0x00,0x33,0x33,0x33,0x3E,0x30,0x1F}, // 'y'
    {0x00,0x00,0x3F,0x19,0x0C,0x26,0x3F,0x00}, // 'z'
    {0x38,0x0C,0x0C,0x07,0x0C,0x0C,0x38,0x00}, // '{'
    {0x18,0x18,0x18,0x00,0x18,0x18,0x18,0x00}, // '|'
    {0x07,0x0C,0x0C,0x38,0x0C,0x0C,0x07,0x00}, // '}'
    {0x6E,0x3B,0x00,0x00,0x00,0x00,0x00,0x00}, // '~'
};

const char* kHudVS = R"GLSL(#version 460 core
layout(location = 0) in vec4 aRect;
layout(location = 1) in uvec2 aUV;
layout(location = 2) in vec4 aColor;
uniform vec2 uScreen;
layout(location = 0) flat out vec4 vColor;
layout(location = 1) out vec2 vUV;

void main() {
    vec2 corner = vec2(float(gl_VertexID & 1), float((gl_VertexID >> 1) & 1));
    vec2 px = aRect.xy + corner * aRect.zw;
    gl_Position = vec4(px * uScreen + vec2(-1.0, 1.0), 0.0, 1.0);
    vUV = mix(unpackUnorm2x16(aUV.x), unpackUnorm2x16(aUV.y), corner);
    vColor = aColor;
}
)GLSL";

const char* kHudFS = R"GLSL(#version 460 core
layout(binding = 1) uniform sampler2D uHudAtlas;
layout(location = 0) flat in vec4 vColor;
layout(location = 1) in vec2 vUV;
layout(location = 0) out vec4 outColor;

void main() {
    outColor = texture(uHudAtlas, vUV) * vColor;
}
)GLSL";

inline uint32_t pack_unorm2x16(float a, float b) {
    const uint32_t ua = static_cast<uint32_t>(std::clamp(a, 0.0f, 1.0f) * 65535.0f + 0.5f);
    const uint32_t ub = static_cast<uint32_t>(std::clamp(b, 0.0f, 1.0f) * 65535.0f + 0.5f);
    return (ua & 0xFFFFu) | ((ub & 0xFFFFu) << 16u);
}

inline uint32_t atlas_uv(float x, float y) {
    return pack_unorm2x16(x / static_cast<float>(HudRenderer::kAtlasW), (static_cast<float>(HudRenderer::kGuiY) + y) / static_cast<float>(HudRenderer::kAtlasH));
}

constexpr const char* kCursorBmp[17] = {
    "#           ",
    "##          ",
    "#.#         ",
    "#..#        ",
    "#...#       ",
    "#....#      ",
    "#.....#     ",
    "#......#    ",
    "#.......#   ",
    "#........#  ",
    "#.....##### ",
    "#..#..#     ",
    "#.# #..#    ",
    "##  #..#    ",
    "#    #..#   ",
    "     #..#   ",
    "      ##    ",
};

uint64_t hash_bytes_fast(const void* data, size_t nbytes) {
    uint64_t h = 0x9E3779B97F4A7C15ULL ^ static_cast<uint64_t>(nbytes);
    const auto* p = static_cast<const uint8_t*>(data);
    while (nbytes >= 8u) {
        uint64_t w = 0;
        std::memcpy(&w, p, 8u);
        h ^= w;
        h *= 0xBF58476D1CE4E5B9ULL;
        h ^= (h >> 31u);
        p += 8u;
        nbytes -= 8u;
    }
    if (nbytes > 0u) {
        uint64_t w = 0;
        std::memcpy(&w, p, nbytes);
        h ^= w;
        h *= 0x94D049BB133111EBULL;
        h ^= (h >> 31u);
    }
    return h;
}

}  // namespace

HudRenderer::~HudRenderer() {
    destroy();
}

bool HudRenderer::init(const std::string& pack_dir, const std::string& jar_path) {
    program_ = gl::build_or_load_cached_program("hud_v4", kHudVS, kHudFS);
    if (!program_) return false;
    u_screen_loc_ = gl::glGetUniformLocation(program_, "uScreen");

    const GLbitfield flags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
    const GLsizeiptr bytes = static_cast<GLsizeiptr>(kHudSlots * kMaxQuads * sizeof(HudQuad));
    gl::glCreateBuffers(1, &ring_vbo_);
    gl::glNamedBufferStorage(ring_vbo_, bytes, nullptr, flags);
    ring_ptr_ = static_cast<HudQuad*>(gl::glMapNamedBufferRange(ring_vbo_, 0, bytes, flags));
    if (!ring_ptr_) return false;

    gl::glCreateVertexArrays(1, &vao_);
    gl::glVertexArrayVertexBuffer(vao_, 0, ring_vbo_, 0, static_cast<GLsizei>(sizeof(HudQuad)));
    gl::glEnableVertexArrayAttrib(vao_, 0);
    gl::glVertexArrayAttribFormat(vao_, 0, 4, GL_FLOAT, GL_FALSE, 0);
    gl::glVertexArrayAttribBinding(vao_, 0, 0);
    gl::glEnableVertexArrayAttrib(vao_, 1);
    gl::glVertexArrayAttribIFormat(vao_, 1, 2, GL_UNSIGNED_INT, 16);
    gl::glVertexArrayAttribBinding(vao_, 1, 0);
    gl::glEnableVertexArrayAttrib(vao_, 2);
    gl::glVertexArrayAttribFormat(vao_, 2, 4, GL_UNSIGNED_BYTE, GL_TRUE, 24);
    gl::glVertexArrayAttribBinding(vao_, 2, 0);
    gl::glVertexArrayBindingDivisor(vao_, 0, 1);

    staging_.reserve(1024u);
    last_uploaded_.reserve(1024u);

    // One atlas: item icons on top, then fonts, HUD sprites, a white texel and the cursor. Everything but the icons is
    // drawn 1:1, so only shrunk icons ever reach the mip levels.
    gui_.load(pack_dir, jar_path, kFont8x8);
    constexpr uint32_t kWhiteX = 2, kWhiteY = 130, kCursorX = 16, kCursorY = 132;
    auto texel = [&](uint32_t x, uint32_t y, uint8_t v) {
        uint8_t* d = &gui_.pixels[(static_cast<size_t>(y) * GuiAssets::kW + x) * 4u];
        d[0] = d[1] = d[2] = v;
        d[3] = 255u;
    };
    texel(kWhiteX, kWhiteY, 255u);
    for (uint32_t r = 0; r < 17u; ++r) {
        for (uint32_t c = 0; c < 12u; ++c) {
            if (kCursorBmp[r][c] != ' ') texel(kCursorX + c, kCursorY + r, kCursorBmp[r][c] == '#' ? 0u : 255u);
        }
    }
    white_uv_ = atlas_uv(static_cast<float>(kWhiteX) + 0.5f, static_cast<float>(kWhiteY) + 0.5f);
    cursor_uv0_ = atlas_uv(kCursorX, kCursorY);
    cursor_uv1_ = atlas_uv(kCursorX + 12u, kCursorY + 17u);

    gl::glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    gl::glCreateTextures(GL_TEXTURE_2D, 1, &atlas_tex_);
    gl::glTextureStorage2D(atlas_tex_, 3, GL_RGBA8, kAtlasW, kAtlasH);
    gl::glTextureSubImage2D(atlas_tex_, 0, 0, kGuiY, GuiAssets::kW, GuiAssets::kH, GL_RGBA, GL_UNSIGNED_BYTE, gui_.pixels.data());
    gui_.dirty.clear();
    gl::glTextureParameteri(atlas_tex_, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);  // linear would blend in the neighboring icons
    gl::glTextureParameteri(atlas_tex_, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    gl::glTextureParameteri(atlas_tex_, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl::glTextureParameteri(atlas_tex_, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    gl::glBindTextureUnit(1, atlas_tex_);
    gl::glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    return true;
}

void HudRenderer::destroy() {
    if (ring_vbo_) {
        if (ring_ptr_) gl::glUnmapNamedBuffer(ring_vbo_);
        gl::glDeleteBuffers(1, &ring_vbo_);
        ring_vbo_ = 0;
        ring_ptr_ = nullptr;
    }
    staging_.clear();
    last_uploaded_.clear();
    cached_count_ = 0;
    cached_hash_ = 0;
    last_quad_count_ = 0;
    if (atlas_fbo_) {
        gl::glDeleteFramebuffers(1, &atlas_fbo_);
        atlas_fbo_ = 0;
    }
    if (atlas_tex_) {
        gl::glDeleteTextures(1, &atlas_tex_);
        atlas_tex_ = 0;
    }
    if (vao_) {
        gl::glDeleteVertexArrays(1, &vao_);
        vao_ = 0;
    }
    if (program_) {
        gl::glDeleteProgram(program_);
        program_ = 0;
    }
}

void HudRenderer::begin_frame(uint32_t) {
    staging_.clear();
    fade_ = 1.0f;
}

void HudRenderer::upload_item_atlas(const uint8_t* rgba) {
    if (!atlas_tex_ || !rgba) return;
    gl::glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    gl::glTextureSubImage2D(atlas_tex_, 0, 0, 0, kAtlasW, kGuiY, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    gl::glGenerateTextureMipmap(atlas_tex_);
}

void HudRenderer::push_rect(float x, float y, float w, float h, uint32_t rgba) {
    if (staging_.size() >= kMaxQuads || fade_ <= 0.0f) return;
    if (fade_ < 1.0f) rgba = faded(rgba);
    staging_.push_back({
        x, y, w, h, white_uv_, white_uv_,
        static_cast<uint8_t>(rgba & 0xFFu),
        static_cast<uint8_t>((rgba >> 8u) & 0xFFu),
        static_cast<uint8_t>((rgba >> 16u) & 0xFFu),
        static_cast<uint8_t>((rgba >> 24u) & 0xFFu)
    });
}

void HudRenderer::push_textured_rect(
    float x, float y, float w, float h,
    float u0, float v0, float u1, float v1, uint32_t rgba) {
    if (staging_.size() >= kMaxQuads || fade_ <= 0.0f) return;
    if (fade_ < 1.0f) rgba = faded(rgba);
    staging_.push_back({
        x, y, w, h,
        pack_unorm2x16(u0, v0 * kItemVScale),
        pack_unorm2x16(u1, v1 * kItemVScale),
        static_cast<uint8_t>(rgba & 0xFFu),
        static_cast<uint8_t>((rgba >> 8u) & 0xFFu),
        static_cast<uint8_t>((rgba >> 16u) & 0xFFu),
        static_cast<uint8_t>((rgba >> 24u) & 0xFFu)
    });
}

void HudRenderer::push_atlas_rect(float x, float y, float w, float h, const GuiAssets::Rect& r, uint32_t rgba) {
    if (staging_.size() >= kMaxQuads || fade_ <= 0.0f) return;
    if (fade_ < 1.0f) rgba = faded(rgba);
    staging_.push_back({
        x, y, w, h, atlas_uv(r.x, r.y),
        atlas_uv(static_cast<float>(r.x + r.w), static_cast<float>(r.y + r.h)),
        static_cast<uint8_t>(rgba & 0xFFu),
        static_cast<uint8_t>((rgba >> 8u) & 0xFFu),
        static_cast<uint8_t>((rgba >> 16u) & 0xFFu),
        static_cast<uint8_t>((rgba >> 24u) & 0xFFu)
    });
}

void HudRenderer::push_sprite(GuiAssets::Sprite s, float x, float y, uint32_t gui_scale, float fraction, uint32_t rgba) {
    GuiAssets::Rect r = gui_.sprite(s, std::clamp(gui_scale, 1u, GuiAssets::kMaxGuiScale));
    r.w = static_cast<uint16_t>(static_cast<float>(r.w) * std::clamp(fraction, 0.0f, 1.0f) + 0.5f);
    if (r.w > 0u) push_atlas_rect(x, y, r.w, r.h, r, rgba);
}

float HudRenderer::text_width(std::string_view text, float scale) {
    float w = 0.0f, best = 0.0f;
    McStyle st;
    for (size_t i = 0; i < text.size();) {
        char code = 0;
        if (const size_t n = mc_control_len(text, i, &code)) {
            if (code) st.apply(code);
            i += n;
            continue;
        }
        const uint32_t cp = GuiAssets::next_code_point(text, i);
        if (cp == '\n') {
            best = std::max(best, w);
            w = 0.0f;
        } else {
            w += gui_.advance(cp) + (st.bold ? 1.0f : 0.0f);
        }
    }
    return std::max(best, w) * scale;
}

void HudRenderer::wrap_text(std::string_view text, float max_w, float scale, std::vector<std::string>& out, std::string_view indent) {
    mc_wrap(text, max_w / scale, [&](std::string_view ch, bool bold) {
        size_t i = 0;
        return gui_.advance(GuiAssets::next_code_point(ch, i)) + (bold ? 1.0f : 0.0f);
    }, out, indent);
}

void HudRenderer::push_glyphs(float x, float y, float scale, uint32_t rgba, std::string_view text, bool shadow_pass) {
    const float em = 8.0f * scale;
    float cx = x;
    McStyle st;
    uint32_t color = rgba, seed = static_cast<uint32_t>(tick_) * 2654435761u;
    auto darker = [&](uint32_t c) { return shadow_pass ? ((c & 0xFF000000u) | ((c & 0xFCFCFCu) >> 2u)) : c; };
    color = darker(rgba);
    for (size_t i = 0; i < text.size();) {
        char code = 0;
        if (const size_t n = mc_control_len(text, i, &code)) {
            if (code) {
                st.apply(code);
                color = rgba;
                if (st.color >= 0) {
                    const uint32_t c = kMcTextColors[st.color];
                    color = (rgba & 0xFF000000u) | ((c & 0xFFu) << 16) | (c & 0xFF00u) | (c >> 16);
                }
                color = darker(color);
            }
            i += n;
            continue;
        }
        uint32_t cp = GuiAssets::next_code_point(text, i);
        if (cp == '\n') {
            cx = x;
            y += em + 2.0f;
            continue;
        }
        if (st.obfuscated && cp != ' ') {
            const float want = gui_.advance(cp);
            for (int k = 0; k < 12; ++k) {
                seed = seed * 1664525u + 1013904223u;
                const uint32_t c = 0x21u + (seed >> 16) % 94u;
                if (gui_.advance(c) == want) {
                    cp = c;
                    break;
                }
            }
        }
        const GuiAssets::Glyph g = gui_.glyph(cp, em);
        if (g.w > 0.0f) {
            for (int pass = 0; pass < (st.bold ? 2 : 1); ++pass) {
                const float gx = cx + static_cast<float>(pass) * scale;
                if (!st.italic) {
                    push_atlas_rect(gx, y, g.w * scale, em, g.cell, color);
                    continue;
                }
                for (uint32_t k = 0; k < 4u; ++k) {
                    GuiAssets::Rect part = g.cell;
                    part.h = static_cast<uint16_t>(g.cell.h / 4u);
                    part.y = static_cast<uint16_t>(part.y + part.h * k);
                    push_atlas_rect(gx + std::round((0.75f - 0.5f * static_cast<float>(k)) * scale), y + em * 0.25f * static_cast<float>(k),
                                    g.w * scale, em * 0.25f, part, color);
                }
            }
        }
        const float adv = (g.advance + (st.bold ? 1.0f : 0.0f)) * scale;
        const float line = std::max(1.0f, std::round(scale));
        if (st.strike) push_rect(cx, y + std::floor(3.5f * scale), adv, line, color);
        if (st.underline) push_rect(cx - line, y + em, adv + line, line, color);
        cx += adv;
    }
}

void HudRenderer::push_text(float x, float y, float scale, uint32_t rgba, std::string_view text, bool shadow) {
    // Vanilla drop shadow: one GUI pixel down-right in a quarter of the color. Dark text gets none.
    const uint32_t lum = (rgba & 0xFFu) + ((rgba >> 8u) & 0xFFu) + ((rgba >> 16u) & 0xFFu);
    if (shadow && lum > 120u && staging_.size() + text.size() * 2u < kMaxQuads) {
        const float off = std::max(1.0f, std::round(scale));
        push_glyphs(x + off, y + off, scale, rgba, text, true);
    }
    push_glyphs(x, y, scale, rgba, text, false);
}

void HudRenderer::push_border(float x, float y, float w, float h, float t, uint32_t rgba) {
    push_rect(x, y, w, t, rgba);
    push_rect(x, y + h - t, w, t, rgba);
    push_rect(x, y + t, t, h - 2.0f * t, rgba);
    push_rect(x + w - t, y + t, t, h - 2.0f * t, rgba);
}

void HudRenderer::push_gradient(float x, float y, float w, float h, uint32_t top, uint32_t bottom) {
    constexpr int kBands = 16;
    float y0 = y;
    for (int i = 0; i < kBands; ++i) {
        const float y1 = y + std::round(h * static_cast<float>(i + 1) / static_cast<float>(kBands));
        const float t = (static_cast<float>(i) + 0.5f) / static_cast<float>(kBands);
        uint32_t c = 0;
        for (uint32_t sh = 0; sh < 32u; sh += 8u) {
            const float a = static_cast<float>((top >> sh) & 0xFFu), b = static_cast<float>((bottom >> sh) & 0xFFu);
            c |= static_cast<uint32_t>(a + (b - a) * t + 0.5f) << sh;
        }
        if (y1 > y0) push_rect(x, y0, w, y1 - y0, c);
        y0 = y1;
    }
}

void HudRenderer::copy_to_atlas(uint32_t fbo, uint32_t fb_h, int x, int y, const GuiAssets::Rect& to) {
    if (!atlas_fbo_) {
        gl::glCreateFramebuffers(1, &atlas_fbo_);
        gl::glNamedFramebufferTexture(atlas_fbo_, GL_COLOR_ATTACHMENT0, atlas_tex_, 0);
    }
    const GLint top = static_cast<GLint>(fb_h) - y, ty = static_cast<GLint>(kGuiY + to.y);
    gl::glBlitNamedFramebuffer(fbo, atlas_fbo_, x, top, x + to.w, top - to.h, to.x, ty, to.x + to.w, ty + to.h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
}

void HudRenderer::push_crosshair(uint32_t win_w, uint32_t win_h, uint32_t rgba) {
    const float cx = static_cast<float>(win_w) * 0.5f;
    const float cy = static_cast<float>(win_h) * 0.5f;
    push_rect(cx - 5.0f, cy - 1.0f, 10.0f, 2.0f, rgba);
    push_rect(cx - 1.0f, cy - 5.0f, 2.0f, 10.0f, rgba);
}

void HudRenderer::push_hitmarker(uint32_t win_w, uint32_t win_h, uint32_t rgba) {
    const float cx = static_cast<float>(win_w) * 0.5f;
    const float cy = static_cast<float>(win_h) * 0.5f;
    // 4 crisp diagonal hitmarker ticks (2 steps per corner, 0 extra draw calls)
    push_rect(cx - 6.0f, cy - 6.0f, 2.0f, 2.0f, rgba);
    push_rect(cx - 8.0f, cy - 8.0f, 2.0f, 2.0f, rgba);
    push_rect(cx + 4.0f, cy - 6.0f, 2.0f, 2.0f, rgba);
    push_rect(cx + 6.0f, cy - 8.0f, 2.0f, 2.0f, rgba);
    push_rect(cx - 6.0f, cy + 4.0f, 2.0f, 2.0f, rgba);
    push_rect(cx - 8.0f, cy + 6.0f, 2.0f, 2.0f, rgba);
    push_rect(cx + 4.0f, cy + 4.0f, 2.0f, 2.0f, rgba);
    push_rect(cx + 6.0f, cy + 6.0f, 2.0f, 2.0f, rgba);
}

void HudRenderer::push_cursor(float x, float y) {
    if (staging_.size() >= kMaxQuads) return;
    staging_.push_back({
        std::floor(x), std::floor(y), 12.0f, 17.0f,
        cursor_uv0_, cursor_uv1_, 255u, 255u, 255u, 255u
    });
}

void HudRenderer::end_and_draw(uint32_t win_w, uint32_t win_h, bool already_2d_state, SkyTiles* sky) {
    for (const GuiAssets::Rect& r : gui_.dirty) {
        gl::glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        dirty_px_.resize(static_cast<size_t>(r.w) * r.h * 4u);
        for (uint32_t y = 0; y < r.h; ++y) {
            std::memcpy(&dirty_px_[static_cast<size_t>(y) * r.w * 4u],
                        &gui_.pixels[(static_cast<size_t>(r.y + y) * GuiAssets::kW + r.x) * 4u], static_cast<size_t>(r.w) * 4u);
        }
        gl::glTextureSubImage2D(atlas_tex_, 0, r.x, static_cast<GLint>(kGuiY + r.y), r.w, r.h, GL_RGBA, GL_UNSIGNED_BYTE, dirty_px_.data());
    }
    gui_.dirty.clear();

    last_quad_count_ = static_cast<uint32_t>(staging_.size());
    if (last_quad_count_ == 0u || !ring_ptr_) {
        if (already_2d_state) {
            gl::glEnable(GL_CULL_FACE);
            gl::glEnable(GL_DEPTH_TEST);
        }
        return;
    }

    const size_t bytes = static_cast<size_t>(last_quad_count_) * sizeof(HudQuad);
    const uint64_t h = hash_bytes_fast(staging_.data(), bytes);
    const bool hit =
        (cached_count_ == last_quad_count_ &&
         cached_hash_ == h &&
         std::memcmp(staging_.data(), last_uploaded_.data(), bytes) == 0);
    if (!hit) {
        cached_slot_ = (cached_slot_ + 1u) % kHudSlots;
        std::memcpy(ring_ptr_ + static_cast<size_t>(cached_slot_) * kMaxQuads, staging_.data(), bytes);
        last_uploaded_ = staging_;
        cached_count_ = last_quad_count_;
        cached_hash_ = h;
    }
    if (sky) {
        if (!hit || cached_tiles_w_ != win_w || cached_tiles_h_ != win_h) {
            SkyTiles t = *sky;
            t.begin_frame();
            for (const HudQuad& q : staging_) t.mark_rect_top_left(q.x, q.y, q.x + q.w, q.y + q.h);
            cached_tiles_ = t.touched();
            cached_tiles_w_ = win_w;
            cached_tiles_h_ = win_h;
        }
        sky->merge(cached_tiles_);
    }

    if (!already_2d_state) {
        gl::glDisable(GL_DEPTH_TEST);
        gl::glDisable(GL_CULL_FACE);
    }
    gl::glEnable(GL_BLEND);
    gl::glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    gl::glBindTextureUnit(1, atlas_tex_);

    gl::glUseProgram(program_);
    if (win_w != last_win_w_ || win_h != last_win_h_) {
        last_win_w_ = win_w;
        last_win_h_ = win_h;
        gl::glUniform2f(u_screen_loc_, 2.0f / static_cast<float>(win_w), -2.0f / static_cast<float>(win_h));
    }
    gl::glBindVertexArray(vao_);
    gl::glDrawArraysInstancedBaseInstance(
        GL_TRIANGLE_STRIP, 0, 4,
        static_cast<GLsizei>(last_quad_count_),
        cached_slot_ * kMaxQuads);

    gl::glDisable(GL_BLEND);
    gl::glEnable(GL_CULL_FACE);
    gl::glEnable(GL_DEPTH_TEST);
}

}  // namespace ss
