#include "render/post_effects.hpp"

#include "render/gl_loader.hpp"
#include "render/shader_cache.hpp"

#include <algorithm>
#include <cmath>

namespace ss {

namespace {

const char* kVS = R"GLSL(#version 460 core
layout(location = 0) out vec2 vUV;
void main() {
    vec2 p = vec2((gl_VertexID == 1) ? 3.0 : -1.0, (gl_VertexID == 2) ? 3.0 : -1.0);
    vUV = p * 0.5 + 0.5;
    gl_Position = vec4(p, 0.0, 1.0);
}
)GLSL";

const char* kFS = R"GLSL(#version 460 core
layout(binding = 0) uniform sampler2D uScene;
layout(binding = 1) uniform sampler2D uHistory;
uniform vec3 uParams;  // history share, saturation, menu blur
uniform vec2 uTexel;
layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;
void main() {
    vec3 c;
    if (uParams.z > 0.0) {
        // Mip levels do the wide part of the blur, a small ring hides their blocks
        float lod = 3.2 * uParams.z;
        vec2 r = uTexel * (exp2(lod) * 0.75);
        c = textureLod(uScene, vUV, lod).rgb * 0.2;
        for (int i = 0; i < 8; ++i) {
            float a = float(i) * 0.7853982;
            c += textureLod(uScene, vUV + vec2(cos(a), sin(a)) * r * ((i & 1) == 0 ? 1.0 : 1.7), lod).rgb * 0.1;
        }
    } else {
        c = textureLod(uScene, vUV, 0.0).rgb;
    }
    float l = dot(c, vec3(0.2126, 0.7152, 0.0722));
    c = clamp(mix(vec3(l), c, uParams.y), 0.0, 1.0);
    if (uParams.x > 0.0) c = mix(c, textureLod(uHistory, vUV, 0.0).rgb, uParams.x);
    outColor = vec4(c, 1.0);
}
)GLSL";

const char* kTrailFS = R"GLSL(#version 460 core
layout(binding = 1) uniform sampler2D uHistory;
layout(location = 0) uniform float uKeep;
layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;
void main() { outColor = vec4(textureLod(uHistory, vUV, 0.0).rgb, uKeep); }
)GLSL";

}  // namespace

bool PostEffects::resize(uint32_t w, uint32_t h) {
    if (w == w_ && h == h_ && scene_) return true;
    for (uint32_t* t : {&scene_, &history_}) {
        if (*t) gl::glDeleteTextures(1, t);
        *t = 0;
    }
    const GLsizei levels = 5;
    auto make = [&](uint32_t& tex, uint32_t& fbo, GLsizei mips, GLenum format) {
        gl::glCreateTextures(GL_TEXTURE_2D, 1, &tex);
        gl::glTextureStorage2D(tex, mips, format, static_cast<GLsizei>(w), static_cast<GLsizei>(h));
        gl::glTextureParameteri(tex, GL_TEXTURE_MIN_FILTER, mips > 1 ? GL_LINEAR_MIPMAP_LINEAR : GL_NEAREST);
        gl::glTextureParameteri(tex, GL_TEXTURE_MAG_FILTER, mips > 1 ? GL_LINEAR : GL_NEAREST);
        gl::glTextureParameteri(tex, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        gl::glTextureParameteri(tex, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        if (!fbo) gl::glCreateFramebuffers(1, &fbo);
        gl::glNamedFramebufferTexture(fbo, GL_COLOR_ATTACHMENT0, tex, 0);
    };
    make(scene_, scene_fbo_, levels, GL_RGBA8);
    make(history_, history_fbo_, 1, GL_RGBA8);
    w_ = w;
    h_ = h;
    history_valid_ = false;
    return true;
}

float PostEffects::trail_keep(float motion_blur, float dt) {
    return std::pow(std::min(motion_blur, 0.95f), std::clamp(dt, 0.001f, 0.1f) * 60.0f);
}

void PostEffects::run(uint32_t fbo, uint32_t w, uint32_t h, const Params& p) {
    const bool blur = p.motion_blur > 0.005f, menu = p.menu_blur > 0.01f, sat = std::fabs(p.saturation - 1.0f) > 0.005f;
    if (!blur) history_valid_ = false;
    if (failed_ || w == 0 || h == 0 || (!blur && !menu && !sat)) return;
    if (!prog_) {
        prog_ = gl::build_or_load_cached_program("post_effects_v1", kVS, kFS);
        if (!prog_) {
            failed_ = true;
            return;
        }
        u_params_ = gl::glGetUniformLocation(prog_, "uParams");
        u_texel_ = gl::glGetUniformLocation(prog_, "uTexel");
        trail_prog_ = gl::build_or_load_cached_program("post_trail_v1", kVS, kTrailFS);
        if (!trail_prog_) {
            failed_ = true;
            return;
        }
        gl::glCreateVertexArrays(1, &vao_);
    }
    if (!resize(w, h)) return;

    const GLint iw = static_cast<GLint>(w), ih = static_cast<GLint>(h);
    if (!menu && !sat) {
        // Motion blur alone: the last picture is blended over this one, which needs one copy less than mixing them in a shader
        gl::glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        if (history_valid_ && !p.trail_done) {
            gl::glViewport(0, 0, iw, ih);
            gl::glDisable(GL_DEPTH_TEST);
            gl::glDisable(GL_CULL_FACE);
            gl::glEnable(GL_BLEND);
            gl::glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
            gl::glUseProgram(trail_prog_);
            gl::glUniform1f(0, trail_keep(p.motion_blur, p.dt));
            gl::glBindTextureUnit(1, history_);
            gl::glBindVertexArray(vao_);
            gl::glDrawArrays(GL_TRIANGLES, 0, 3);
            gl::glDisable(GL_BLEND);
            gl::glEnable(GL_DEPTH_TEST);
            gl::glEnable(GL_CULL_FACE);
        }
        gl::glBlitNamedFramebuffer(fbo, history_fbo_, 0, 0, iw, ih, 0, 0, iw, ih, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        history_valid_ = true;
        return;
    }
    gl::glBlitNamedFramebuffer(fbo, scene_fbo_, 0, 0, iw, ih, 0, 0, iw, ih, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    if (menu) gl::glGenerateTextureMipmap(scene_);

    const float keep = blur && history_valid_ && !p.trail_done ? trail_keep(p.motion_blur, p.dt) : 0.0f;
    gl::glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    gl::glViewport(0, 0, iw, ih);
    gl::glDisable(GL_DEPTH_TEST);
    gl::glDisable(GL_CULL_FACE);
    gl::glDisable(GL_BLEND);
    gl::glUseProgram(prog_);
    gl::glUniform3f(u_params_, keep, p.saturation, p.menu_blur);
    gl::glUniform2f(u_texel_, 1.0f / static_cast<float>(w), 1.0f / static_cast<float>(h));
    gl::glBindTextureUnit(0, scene_);
    gl::glBindTextureUnit(1, history_);
    gl::glBindVertexArray(vao_);
    gl::glDrawArrays(GL_TRIANGLES, 0, 3);
    if (blur) {
        gl::glBlitNamedFramebuffer(fbo, history_fbo_, 0, 0, iw, ih, 0, 0, iw, ih, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        history_valid_ = true;
    }
    gl::glEnable(GL_DEPTH_TEST);
    gl::glEnable(GL_CULL_FACE);
}

void PostEffects::destroy() {
    if (scene_) gl::glDeleteTextures(1, &scene_);
    if (history_) gl::glDeleteTextures(1, &history_);
    if (scene_fbo_) gl::glDeleteFramebuffers(1, &scene_fbo_);
    if (history_fbo_) gl::glDeleteFramebuffers(1, &history_fbo_);
    if (vao_) gl::glDeleteVertexArrays(1, &vao_);
    if (prog_) gl::glDeleteProgram(prog_);
    if (trail_prog_) gl::glDeleteProgram(trail_prog_);
    scene_ = history_ = scene_fbo_ = history_fbo_ = vao_ = prog_ = trail_prog_ = 0;
    w_ = h_ = 0;
}

}  // namespace ss
