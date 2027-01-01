#include "render/panorama.hpp"

#include "render/gl_loader.hpp"
#include "render/shader_cache.hpp"
#include "world/zip_png.hpp"

#include <cmath>
#include <vector>

namespace ss {

namespace {

const char* kVS = R"GLSL(#version 460 core
uniform vec4 uView;  // turn, tilt, half width and half height of the view at distance 1
layout(location = 0) out vec3 vDir;
void main() {
    vec2 p = vec2((gl_VertexID == 1) ? 3.0 : -1.0, (gl_VertexID == 2) ? 3.0 : -1.0);
    vec3 d = vec3(p * uView.zw, 1.0);
    float cp = cos(uView.y), sp = sin(uView.y), cy = cos(uView.x), sy = sin(uView.x);
    d = vec3(d.x, d.y * cp - d.z * sp, d.y * sp + d.z * cp);
    vDir = vec3(d.x * cy + d.z * sy, d.y, d.z * cy - d.x * sy);
    gl_Position = vec4(p, 0.0, 1.0);
}
)GLSL";

const char* kFS = R"GLSL(#version 460 core
layout(binding = 0) uniform samplerCube uSky;
layout(location = 0) in vec3 vDir;
layout(location = 0) out vec4 outColor;
void main() {
    // A soft picture keeps the buttons in front of it easy to read
    vec3 d = normalize(vDir);
    vec3 a = normalize(cross(d, vec3(0.0, 1.0, 0.01))) * 0.006, b = cross(d, a);
    vec3 c = textureLod(uSky, d, 1.0).rgb * 2.0;
    c += textureLod(uSky, d + a, 1.0).rgb + textureLod(uSky, d - a, 1.0).rgb + textureLod(uSky, d + b, 1.0).rgb + textureLod(uSky, d - b, 1.0).rgb;
    outColor = vec4(c / 6.0, 1.0);
}
)GLSL";

}  // namespace

bool Panorama::load(const std::string& jar_path) {
    ZipArchive jar;
    if (!jar.open(jar_path)) return false;
    // GuiMainMenu: pictures 0..3 go around to the right, 4 is above, 5 is below
    constexpr int kFace[6] = {1, 3, 4, 5, 0, 2};  // +X -X +Y -Y +Z -Z
    uint32_t size = 0;
    std::vector<uint8_t> png, px;
    for (int f = 0; f < 6; ++f) {
        uint32_t w = 0, h = 0;
        const std::string name = "assets/minecraft/textures/gui/title/background/panorama_" + std::to_string(kFace[f]) + ".png";
        if (!jar.read_file(name, png) || !decode_png_rgba(png.data(), png.size(), w, h, px) || w != h || (size != 0u && w != size)) return false;
        if (size == 0u) {
            size = w;
            GLsizei mips = 1;
            while ((size >> mips) > 0u) ++mips;
            gl::glCreateTextures(GL_TEXTURE_CUBE_MAP, 1, &cube_);
            gl::glTextureStorage2D(cube_, mips, GL_RGBA8, static_cast<GLsizei>(size), static_cast<GLsizei>(size));
            gl::glTextureParameteri(cube_, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
            gl::glTextureParameteri(cube_, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            for (const GLenum wrap : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T, GL_TEXTURE_WRAP_R}) gl::glTextureParameteri(cube_, wrap, GL_CLAMP_TO_EDGE);
        }
        gl::glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        gl::glTextureSubImage3D(cube_, 0, 0, 0, f, static_cast<GLsizei>(size), static_cast<GLsizei>(size), 1, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    }
    gl::glGenerateTextureMipmap(cube_);
    gl::glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);
    prog_ = gl::build_or_load_cached_program("panorama_v1", kVS, kFS);
    if (!prog_) return false;
    u_view_ = gl::glGetUniformLocation(prog_, "uView");
    gl::glCreateVertexArrays(1, &vao_);
    return true;
}

bool Panorama::draw(const std::string& jar_path, uint32_t fbo, uint32_t w, uint32_t h, float time_sec) {
    if (!tried_) {
        tried_ = true;
        if (!load(jar_path)) destroy();
    }
    if (!prog_ || w == 0 || h == 0) return false;
    const float half_h = std::tan(0.72f), half_w = half_h * static_cast<float>(w) / static_cast<float>(h);
    gl::glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    gl::glViewport(0, 0, static_cast<GLsizei>(w), static_cast<GLsizei>(h));
    gl::glDisable(GL_DEPTH_TEST);
    gl::glDisable(GL_CULL_FACE);
    gl::glDisable(GL_BLEND);
    gl::glUseProgram(prog_);
    gl::glUniform4f(u_view_, time_sec * 0.035f, 0.09f + std::sin(time_sec * 0.05f) * 0.07f, half_w, half_h);
    gl::glBindTextureUnit(0, cube_);
    gl::glBindVertexArray(vao_);
    gl::glDrawArrays(GL_TRIANGLES, 0, 3);
    gl::glEnable(GL_DEPTH_TEST);
    gl::glEnable(GL_CULL_FACE);
    return true;
}

void Panorama::destroy() {
    if (cube_) gl::glDeleteTextures(1, &cube_);
    if (vao_) gl::glDeleteVertexArrays(1, &vao_);
    if (prog_) gl::glDeleteProgram(prog_);
    cube_ = vao_ = prog_ = 0;
}

}  // namespace ss
