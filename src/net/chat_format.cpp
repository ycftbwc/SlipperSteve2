#include "net/chat_format.hpp"

#include "net/chat_json.hpp"
#include "world/zip_png.hpp"

#include <array>
#include <cstdlib>
#include <unordered_map>
#include <utility>

namespace ss {

namespace {

struct Json {
    enum Type : uint8_t { NUL, BOOL, SCALAR, STR, ARR, OBJ } type = NUL;
    bool b = false;
    std::string str;  // also the raw text of numbers
    std::vector<Json> items;
    std::vector<std::string> keys;  // of an object, one for each item

    const Json* get(std::string_view key) const {
        for (size_t i = 0; i < keys.size(); ++i) {
            if (keys[i] == key) return &items[i];
        }
        return nullptr;
    }
};

bool parse_json(detail::JsonCursor& c, Json& out, int depth) {
    if (depth > 32) return false;
    c.skip_ws();
    if (c.p >= c.end) return false;
    if (*c.p == '"') {
        out.type = Json::STR;
        return c.parse_string(out.str);
    }
    if (*c.p == '[' || *c.p == '{') {
        const bool obj = *c.p == '{';
        const char close = obj ? '}' : ']';
        out.type = obj ? Json::OBJ : Json::ARR;
        ++c.p;
        c.skip_ws();
        if (c.p < c.end && *c.p == close) {
            ++c.p;
            return true;
        }
        for (;;) {
            Json v;
            std::string key;
            if (obj) {
                if (!c.parse_string(key)) return false;
                c.skip_ws();
                if (c.p >= c.end || *c.p != ':') return false;
                ++c.p;
            }
            if (!parse_json(c, v, depth + 1)) return false;
            if (obj) out.keys.push_back(std::move(key));
            out.items.push_back(std::move(v));
            c.skip_ws();
            if (c.p >= c.end) return false;
            const char d = *c.p++;
            if (d == close) return true;
            if (d != ',') return false;
        }
    }
    const char* start = c.p;
    if (!c.skip_value(depth) || c.p == start) return false;
    out.str.assign(start, static_cast<size_t>(c.p - start));
    if (out.str == "true" || out.str == "false") {
        out.type = Json::BOOL;
        out.b = out.str == "true";
    } else if (out.str != "null") {
        out.type = Json::SCALAR;
    }
    return true;
}

std::unordered_map<std::string, std::string>& lang() {
    static std::unordered_map<std::string, std::string> table{
        {"chat.type.text", "<%s> %s"},
        {"chat.type.emote", "* %s %s"},
        {"chat.type.announcement", "[%s] %s"},
        {"chat.type.admin", "[%s: %s]"},
        {"commands.message.display.incoming", "%s whispers to you: %s"},
        {"commands.message.display.outgoing", "You whisper to %s: %s"},
        {"multiplayer.player.joined", "%s joined the game"},
        {"multiplayer.player.left", "%s left the game"},
        {"multiplayer.disconnect.kicked", "Kicked by an operator"},
        {"disconnect.spam", "Kicked for spamming"},
        {"disconnect.timeout", "Timed out"},
        {"death.attack.player", "%1$s was slain by %2$s"},
        {"death.attack.arrow", "%1$s was shot by %2$s"},
        {"death.attack.generic", "%1$s died"},
        {"death.attack.fall", "%1$s hit the ground too hard"},
        {"death.attack.outOfWorld", "%1$s fell out of the world"},
        {"death.attack.outOfWorld.player", "%1$s was knocked into the void by %2$s"},
    };
    return table;
}

int color_code(std::string_view name) {
    static constexpr std::array<std::string_view, 16> kNames = {
        "black", "dark_blue", "dark_green", "dark_aqua", "dark_red", "dark_purple", "gold", "gray",
        "dark_gray", "blue", "green", "aqua", "red", "light_purple", "yellow", "white"};
    for (size_t i = 0; i < kNames.size(); ++i) {
        if (kNames[i] == name) return static_cast<int>(i);
    }
    return -1;
}

struct Writer {
    std::string out;
    McStyle cur;
    bool dirty = false;  // literal text may have left another style behind
    std::vector<ChatAction>* actions = nullptr;

    void text(std::string_view t, const McStyle& st) {
        if (t.empty()) return;
        if (dirty || st != cur) {
            // A color resets everything else, so "r" is only needed on the way back to no color
            if (st.color < 0 && (dirty || !cur.plain())) out += "\xC2\xA7r";
            out += st.codes();
            cur = st;
        }
        for (const char c : t) {
            if (c != kSpanOpen && c != kSpanClose && c != '\r') out += c;
        }
        dirty = t.find("\xC2\xA7") != std::string_view::npos;
    }
};

void render(const Json& j, McStyle st, Writer& w, int depth);

std::string render_sub(const Json& j, const McStyle& st, int depth) {
    Writer sub;
    sub.cur = st;
    render(j, st, sub, depth + 1);
    if (sub.dirty || sub.cur != st) {
        sub.out += "\xC2\xA7r";
        sub.out += st.codes();
    }
    return std::move(sub.out);
}

void render(const Json& j, McStyle st, Writer& w, int depth) {
    if (depth > 24) return;
    switch (j.type) {
        case Json::NUL: return;
        case Json::BOOL:
        case Json::SCALAR:
        case Json::STR: w.text(j.str, st); return;
        case Json::ARR:
            for (const Json& v : j.items) render(v, st, w, depth + 1);
            return;
        case Json::OBJ: break;
    }
    if (const Json* c = j.get("color"); c && c->type == Json::STR) {
        if (c->str == "reset") st.color = -1;
        else if (const int code = color_code(c->str); code >= 0) st.color = static_cast<int8_t>(code);
    }
    auto flag = [&](const char* key, bool& dst) {
        if (const Json* v = j.get(key)) dst = v->b || v->str == "true";
    };
    flag("bold", st.bold);
    flag("italic", st.italic);
    flag("underlined", st.underline);
    flag("strikethrough", st.strike);
    flag("obfuscated", st.obfuscated);

    bool span = false;
    if (w.actions && w.actions->size() < kMaxSpans) {
        ChatAction a;
        if (const Json* ev = j.get("clickEvent")) {
            const Json* kind = ev->get("action");
            const Json* value = ev->get("value");
            if (kind && value) {
                a.value = value->str;
                if (kind->str == "run_command") a.kind = ChatAction::RUN_COMMAND;
                else if (kind->str == "suggest_command") a.kind = ChatAction::SUGGEST_COMMAND;
                else if (kind->str == "open_url") a.kind = ChatAction::OPEN_URL;
            }
        }
        if (const Json* ev = j.get("hoverEvent")) {
            const Json* kind = ev->get("action");
            const Json* value = ev->get("value");
            if (kind && value && kind->str == "show_text") a.hover = render_sub(*value, {}, depth);
        }
        if (a.kind != ChatAction::NONE || !a.hover.empty()) {
            w.out += kSpanOpen;
            w.out += static_cast<char>(kSpanBase + static_cast<char>(w.actions->size()));
            w.actions->push_back(std::move(a));
            span = true;
        }
    }

    const Json* text = j.get("text");
    if (text) render(*text, st, w, depth + 1);
    if (const Json* key = j.get("translate"); key && (!text || text->str.empty())) {
        std::vector<std::string> args;
        if (const Json* with = j.get("with")) {
            for (const Json& v : with->items) args.push_back(render_sub(v, st, depth));
        }
        if (const std::string* tmpl = translation(key->str)) {
            w.text(format_translation(*tmpl, args), st);
        } else {
            std::string s = key->str;
            for (size_t i = 0; i < args.size(); ++i) s += (i == 0 ? ": " : ", ") + args[i];
            w.text(s, st);
        }
    } else if (const Json* score = j.get("score")) {
        if (const Json* v = score->get("value")) w.text(v->str, st);
    } else if (const Json* sel = j.get("selector")) {
        w.text(sel->str, st);
    }
    if (const Json* extra = j.get("extra")) render(*extra, st, w, depth + 1);
    if (span) w.out += kSpanClose;
}

}  // namespace

bool load_language(const std::string& jar_path) {
    ZipArchive zip;
    std::vector<uint8_t> raw;
    if (jar_path.empty() || !zip.open(jar_path) || !zip.read_file("assets/minecraft/lang/en_US.lang", raw)) return false;
    const std::string_view all(reinterpret_cast<const char*>(raw.data()), raw.size());
    auto& table = lang();
    for (size_t pos = 0; pos < all.size();) {
        size_t end = all.find('\n', pos);
        if (end == std::string_view::npos) end = all.size();
        std::string_view line = all.substr(pos, end - pos);
        pos = end + 1;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        const size_t eq = line.find('=');
        if (eq == std::string_view::npos || line[0] == '#') continue;
        table[std::string(line.substr(0, eq))] = std::string(line.substr(eq + 1));
    }
    return true;
}

const std::string* translation(std::string_view key) {
    const auto& table = lang();
    const auto it = table.find(std::string(key));
    return it == table.end() ? nullptr : &it->second;
}

std::string format_translation(std::string_view t, const std::vector<std::string>& args) {
    std::string out;
    size_t next = 0;
    for (size_t i = 0; i < t.size(); ++i) {
        if (t[i] != '%' || i + 1 >= t.size()) {
            out += t[i];
            continue;
        }
        size_t k = i + 1;
        if (t[k] == '%') {
            out += '%';
            i = k;
            continue;
        }
        size_t num = 0;
        while (k < t.size() && t[k] >= '0' && t[k] <= '9' && num < 100) num = num * 10 + static_cast<size_t>(t[k++] - '0');
        const bool positional = num > 0 && k < t.size() && t[k] == '$';
        if (positional) ++k;
        if (k >= t.size() || (t[k] != 's' && t[k] != 'd')) {
            out += '%';
            continue;
        }
        const size_t idx = positional ? num - 1 : next++;
        if (idx < args.size()) out += args[idx];
        i = k;
    }
    return out;
}

std::string parse_chat_formatted(std::string_view json, std::vector<ChatAction>* actions) {
    if (json.empty()) return {};
    detail::JsonCursor cur{json.data(), json.data() + json.size()};
    Json root;
    if (!parse_json(cur, root, 0)) return std::string(json);
    Writer w;
    w.actions = actions;
    render(root, {}, w, 0);
    return std::move(w.out);
}

std::string chat_or_plain_formatted(std::string_view raw) {
    if (!raw.empty() && (raw.front() == '{' || raw.front() == '[' || raw.front() == '"')) return parse_chat_formatted(raw);
    return std::string(raw);
}

}  // namespace ss
