#pragma once

#include "core/disk_cache.hpp"
#include "render/gl_loader.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace ss::gl {

inline GLuint compile_shader_stage(GLenum type, const char* src) {
    GLuint sh = glCreateShader(type);
    glShaderSource(sh, 1, &src, nullptr);
    glCompileShader(sh);
    GLint ok = 0;
    glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024]{};
        glGetShaderInfoLog(sh, sizeof(log), nullptr, log);
        std::fprintf(stderr, "Shader compile error: %s\n", log);
        glDeleteShader(sh);
        return 0;
    }
    return sh;
}

/// Saturation and vibrance of the picture. They sit at the end of every shader that writes final colors, so they cost no extra pass.
struct ColorGrade {
    float saturation = 1.0f, vibrance = 0.0f;
    std::vector<GLuint> programs;
};
inline ColorGrade& color_grade() {
    static ColorGrade g;
    return g;
}
constexpr GLint kGradeLocation = 41;
inline void set_color_grade(float saturation, float vibrance) {
    ColorGrade& g = color_grade();
    if (g.saturation == saturation && g.vibrance == vibrance) return;
    g.saturation = saturation;
    g.vibrance = vibrance;
    for (const GLuint p : g.programs) {
        glUseProgram(p);
        glUniform2f(kGradeLocation, saturation, vibrance);
    }
}
/// Adds the grade behind each tone curve. Sources without one stay as they are.
inline std::string add_color_grade(const char* src) {
    std::string s = src;
    bool any = false;
    for (const char* mark : {"clamp(0.974046 +", "vec4(gradeMood(", "vec4(clamp(mix(s, sqrt(s)"}) {
        for (size_t at = s.find(mark); at != std::string::npos; at = s.find(mark, at + 1)) {
            const size_t line = s.rfind('\n', at) + 1, end = s.find(';', at), eq = s.find(" = ", line);
            if (end == std::string::npos || eq == std::string::npos || eq > at) continue;
            size_t from = line;
            while (s[from] == ' ') ++from;
            std::string var = s.substr(from, eq - from);
            if (var.find(' ') != std::string::npos) continue;
            if (var == "outColor") var += ".rgb";
            s.insert(end + 1, " " + var + " = ssGrade(" + var + ");");
            any = true;
        }
    }
    if (!any) return s;
    const size_t nl = s.find('\n');
    s.insert(nl + 1, "layout(location = 41) uniform vec2 ssGradeK;\n"
                     "vec3 ssGrade(vec3 c) {\n"
                     "    float hi = max(c.r, max(c.g, c.b)), lo = min(c.r, min(c.g, c.b));\n"
                     "    return clamp(mix(vec3(dot(c, vec3(0.2126, 0.7152, 0.0722))), c, ssGradeK.x + ssGradeK.y * (1.0 - hi + lo)), 0.0, 1.0);\n"
                     "}\n");
    return s;
}

GLuint build_or_load_plain_program(const char* name, const char* vs_src, const char* fs_src);

inline GLuint build_or_load_cached_program(const char* name, const char* vs_src, const char* fs_src) {
    const std::string graded = add_color_grade(fs_src);
    const GLuint prog = build_or_load_plain_program(name, vs_src, graded.c_str());
    if (prog && graded.find("ssGradeK") != std::string::npos) {
        ColorGrade& g = color_grade();
        g.programs.push_back(prog);
        glUseProgram(prog);
        glUniform2f(kGradeLocation, g.saturation, g.vibrance);
    }
    return prog;
}

inline GLuint build_or_load_plain_program(const char* name, const char* vs_src, const char* fs_src) {
    struct ShaderBinHeader {
        uint32_t magic;
        uint32_t format;
        uint32_t length;
        uint32_t reserved;
    };
    constexpr uint32_t kShaderMagic = 0x53534831u;

    const char* gl_rend = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
    const char* gl_ver = reinterpret_cast<const char*>(glGetString(GL_VERSION));
    uint64_t h = fnv1a_str("SS_SH_V1", 14695981039346656037ULL);
    h = fnv1a_str(name, h);
    h = fnv1a_str(gl_rend ? gl_rend : "", h);
    h = fnv1a_str(gl_ver ? gl_ver : "", h);
    h = fnv1a_str(vs_src, h);
    h = fnv1a_str(fs_src, h);

    char hex[32];
    std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(h));
    const std::string path = cache_dir_path() + "/sh_" + name + "_" + hex + ".bin";

    std::vector<uint8_t> raw;
    if (read_cache_file(path, raw, 4u * 1024u * 1024u + sizeof(ShaderBinHeader)) &&
        raw.size() > sizeof(ShaderBinHeader)) {
        ShaderBinHeader hdr{};
        std::memcpy(&hdr, raw.data(), sizeof(hdr));
        if (hdr.magic == kShaderMagic && hdr.length > 0 &&
            sizeof(ShaderBinHeader) + hdr.length == raw.size()) {
            GLuint prog = glCreateProgram();
            glProgramBinary(prog, static_cast<GLenum>(hdr.format),
                            raw.data() + sizeof(ShaderBinHeader),
                            static_cast<GLsizei>(hdr.length));
            GLint linked = 0;
            glGetProgramiv(prog, GL_LINK_STATUS, &linked);
            if (linked == GL_TRUE) {
                return prog;
            }
            glDeleteProgram(prog);
        }
    }

    GLuint vs = compile_shader_stage(GL_VERTEX_SHADER, vs_src);
    GLuint fs = compile_shader_stage(GL_FRAGMENT_SHADER, fs_src);
    if (!vs || !fs) {
        if (vs) glDeleteShader(vs);
        if (fs) glDeleteShader(fs);
        return 0;
    }

    GLuint prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glProgramParameteri(prog, GL_PROGRAM_BINARY_RETRIEVABLE_HINT, GL_TRUE);
    glLinkProgram(prog);
    glDeleteShader(vs);
    glDeleteShader(fs);

    GLint ok = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[1024]{};
        glGetProgramInfoLog(prog, sizeof(log), nullptr, log);
        std::fprintf(stderr, "Program (%s) link error: %s\n", name, log);
        glDeleteProgram(prog);
        return 0;
    }

    GLint bin_len = 0;
    glGetProgramiv(prog, GL_PROGRAM_BINARY_LENGTH, &bin_len);
    if (bin_len > 0 && bin_len <= 4 * 1024 * 1024) {
        std::vector<uint8_t> out(sizeof(ShaderBinHeader) + static_cast<size_t>(bin_len));
        GLenum bin_fmt = 0;
        GLsizei actual_len = 0;
        glGetProgramBinary(prog, bin_len, &actual_len, &bin_fmt, out.data() + sizeof(ShaderBinHeader));
        if (actual_len > 0 && actual_len <= bin_len) {
            ShaderBinHeader hdr{};
            hdr.magic = kShaderMagic;
            hdr.format = static_cast<uint32_t>(bin_fmt);
            hdr.length = static_cast<uint32_t>(actual_len);
            std::memcpy(out.data(), &hdr, sizeof(hdr));
            atomic_write_file(path, out.data(), sizeof(ShaderBinHeader) + static_cast<size_t>(actual_len));
        }
    }
    return prog;
}

}  // namespace ss::gl
