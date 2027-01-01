#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ss {

/// Text style set by section-sign codes (FontRenderer.renderStringAtPos).
struct McStyle {
    int8_t color = -1;  // 0..15, -1 = the color the caller asked for
    bool obfuscated = false, bold = false, strike = false, underline = false, italic = false;

    bool operator==(const McStyle&) const = default;
    bool plain() const { return *this == McStyle{}; }

    void apply(char code) {
        const char c = (code >= 'A' && code <= 'Z') ? static_cast<char>(code + 32) : code;
        if (c >= '0' && c <= '9') *this = McStyle{static_cast<int8_t>(c - '0')};
        else if (c >= 'a' && c <= 'f') *this = McStyle{static_cast<int8_t>(c - 'a' + 10)};
        else if (c == 'k') obfuscated = true;
        else if (c == 'l') bold = true;
        else if (c == 'm') strike = true;
        else if (c == 'n') underline = true;
        else if (c == 'o') italic = true;
        else *this = McStyle{};  // 'r' and, as in vanilla, anything unknown
    }

    std::string codes() const {
        std::string s;
        auto put = [&](char c) {
            s += "\xC2\xA7";
            s += c;
        };
        if (color >= 0) put("0123456789abcdef"[color]);
        if (obfuscated) put('k');
        if (bold) put('l');
        if (strike) put('m');
        if (underline) put('n');
        if (italic) put('o');
        return s;
    }
};

/// 1.8.9's 16 text colors, 0xRRGGBB.
constexpr uint32_t kMcTextColors[16] = {
    0x000000, 0x0000AA, 0x00AA00, 0x00AAAA, 0xAA0000, 0xAA00AA, 0xFFAA00, 0xAAAAAA,
    0x555555, 0x5555FF, 0x55FF55, 0x55FFFF, 0xFF5555, 0xFF55FF, 0xFFFF55, 0xFFFFFF};

/// Clickable parts of a chat line sit between kSpanOpen + one index byte (from kSpanBase) and kSpanClose.
constexpr char kSpanOpen = '\x1E', kSpanClose = '\x1F';
constexpr char kSpanBase = '!';
constexpr size_t kMaxSpans = 90;

/// Reads a formatting code or span marker at `i`. Returns how many bytes it takes, 0 for ordinary text.
inline size_t mc_control_len(std::string_view s, size_t i, char* code = nullptr) {
    if (code) *code = 0;
    const char c = s[i];
    if (c == '\xC2' && i + 1 < s.size() && s[i + 1] == '\xA7') {
        if (i + 2 >= s.size()) return 2;
        if (code) *code = s[i + 2];
        return 3;
    }
    if (c == kSpanOpen) return (i + 1 < s.size()) ? 2 : 1;
    if (c == kSpanClose) return 1;
    return 0;
}

/// Splits formatted text into lines no wider than `max_w`. `char_w(code_point_bytes, bold)` gives the advance of one
/// character. Styles and clickable spans continue on the next line; `indent` is put in front of it.
template <typename CharW>
void mc_wrap(std::string_view s, float max_w, CharW&& char_w, std::vector<std::string>& out, std::string_view indent = {}) {
    std::string line;
    McStyle style, break_style;
    char span = 0, break_span = 0;
    float w = 0.0f;
    size_t break_at = std::string::npos;  // byte in `line` after the last space
    size_t content_from = 0;
    auto start_line = [&](const McStyle& st, char sp, std::string_view rest) {
        line.assign(indent);
        line += st.codes();
        if (sp) {
            line += kSpanOpen;
            line += sp;
        }
        content_from = line.size();
        line += rest;
        break_at = std::string::npos;
    };
    auto width_of = [&](std::string_view t, McStyle st) {
        float x = 0.0f;
        for (size_t i = 0; i < t.size();) {
            char code = 0;
            if (const size_t n = mc_control_len(t, i, &code)) {
                if (code) st.apply(code);
                i += n;
                continue;
            }
            size_t e = i + 1;
            while (e < t.size() && (static_cast<uint8_t>(t[e]) & 0xC0u) == 0x80u) ++e;
            x += char_w(t.substr(i, e - i), st.bold);
            i = e;
        }
        return x;
    };
    for (size_t i = 0; i < s.size();) {
        char code = 0;
        if (const size_t n = mc_control_len(s, i, &code)) {
            if (code) style.apply(code);
            else if (s[i] == kSpanOpen && n == 2) span = s[i + 1];
            else if (s[i] == kSpanClose) span = 0;
            line.append(s.substr(i, n));
            i += n;
            continue;
        }
        if (s[i] == '\n') {
            out.push_back(line);
            start_line(style, span, {});
            w = width_of(indent, {});
            ++i;
            continue;
        }
        size_t e = i + 1;
        while (e < s.size() && (static_cast<uint8_t>(s[e]) & 0xC0u) == 0x80u) ++e;
        const std::string_view ch = s.substr(i, e - i);
        const float cw = char_w(ch, style.bold);
        if (w + cw > max_w && line.size() > content_from) {
            if (ch == " ") {
                out.push_back(line);
                start_line(style, span, {});
                w = width_of(indent, {});
                i = e;
                continue;
            }
            if (break_at != std::string::npos && break_at > content_from) {
                const std::string rest = line.substr(break_at);
                out.push_back(line.substr(0, break_at));
                start_line(break_style, break_span, rest);
                w = width_of(indent, {}) + width_of(rest, break_style);
            } else {
                out.push_back(line);
                start_line(style, span, {});
                w = width_of(indent, {});
            }
        }
        line.append(ch);
        w += cw;
        i = e;
        if (ch == " ") {
            break_at = line.size();
            break_style = style;
            break_span = span;
        }
    }
    out.push_back(std::move(line));
}

}  // namespace ss
