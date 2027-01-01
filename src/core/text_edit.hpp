#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace ss {

/// Steps over one UTF-8 code point.
inline size_t utf8_next(std::string_view s, size_t i) {
    if (i >= s.size()) return s.size();
    ++i;
    while (i < s.size() && (static_cast<uint8_t>(s[i]) & 0xC0u) == 0x80u) ++i;
    return i;
}

inline size_t utf8_prev(std::string_view s, size_t i) {
    if (i == 0) return 0;
    --i;
    while (i > 0 && (static_cast<uint8_t>(s[i]) & 0xC0u) == 0x80u) --i;
    return i;
}

inline size_t utf8_length(std::string_view s) {
    return static_cast<size_t>(std::count_if(s.begin(), s.end(), [](char c) { return (static_cast<uint8_t>(c) & 0xC0u) != 0x80u; }));
}

/// The first `n` code points.
inline std::string_view utf8_prefix(std::string_view s, size_t n) {
    size_t i = 0;
    while (n-- > 0 && i < s.size()) i = utf8_next(s, i);
    return s.substr(0, i);
}

/// One line of editable text with a caret, limited by code points like GuiTextField.
struct TextEdit {
    std::string text;
    size_t caret = 0;  // byte offset
    size_t max_len = 100;

    void set(std::string_view s) {
        text.assign(utf8_prefix(s, max_len));
        caret = text.size();
    }
    void clear() { set({}); }

    /// Control characters and the section sign are dropped, as vanilla does; a server kicks for either.
    bool insert(std::string_view s) {
        std::string clean;
        size_t room = max_len - std::min(max_len, utf8_length(text));
        for (size_t i = 0; i < s.size() && room > 0;) {
            const size_t n = utf8_next(s, i);
            const std::string_view ch = s.substr(i, n - i);
            i = n;
            const uint8_t c = static_cast<uint8_t>(ch[0]);
            if (c < 0x20u || c == 0x7Fu || (c >= 0x80u && c < 0xC2u) || ch == "\xC2\xA7") continue;
            clean.append(ch);
            --room;
        }
        text.insert(caret, clean);
        caret += clean.size();
        return !clean.empty();
    }

    void left(bool word = false) { caret = word ? word_left() : utf8_prev(text, caret); }
    void right(bool word = false) { caret = word ? word_right() : utf8_next(text, caret); }
    void home() { caret = 0; }
    void end() { caret = text.size(); }

    void backspace(bool word = false) {
        const size_t from = word ? word_left() : utf8_prev(text, caret);
        text.erase(from, caret - from);
        caret = from;
    }
    void del(bool word = false) {
        const size_t to = word ? word_right() : utf8_next(text, caret);
        text.erase(caret, to - caret);
    }

private:
    size_t word_left() const {
        size_t i = caret;
        while (i > 0 && text[i - 1] == ' ') --i;
        while (i > 0 && text[i - 1] != ' ') --i;
        return i;
    }
    size_t word_right() const {
        size_t i = caret;
        while (i < text.size() && text[i] != ' ') ++i;
        while (i < text.size() && text[i] == ' ') ++i;
        return i;
    }
};

}  // namespace ss
