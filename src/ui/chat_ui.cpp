#include "ui/chat_ui.hpp"

#include "net/chat_json.hpp"

#include <cstdio>
#include <ctime>

namespace ss {

void ChatUi::open(GameSession& session, std::string_view prefix) {
    session.open_chat();
    edit_.set(prefix.empty() ? std::string_view(draft_) : prefix);
    draft_.clear();
    history_at_ = history_.size();
    matches_.clear();
    waiting_matches_ = false;
    scroll_ = 0;
}

void ChatUi::close(GameSession& session) {
    session.close_chat();
    matches_.clear();
    scroll_ = 0;
}

void ChatUi::complete(GameSession& session, int dir) {
    if (matches_.empty()) {
        // The server completes the word before the caret; without an answer the player list does
        const std::string before = edit_.text.substr(0, edit_.caret);
        match_from_ = before.rfind(' ') + 1;  // npos + 1 == 0
        session.request_tab_complete(before);
        waiting_matches_ = true;
        return;
    }
    const size_t n = matches_.size();
    match_at_ = (match_at_ + n + static_cast<size_t>(dir + static_cast<int>(n))) % n;
    edit_.text.erase(match_from_, edit_.caret - match_from_);
    edit_.caret = match_from_;
    edit_.insert(matches_[match_at_]);
}

bool ChatUi::update(Ui& ui, GameSession& session, WaylandWindow& window) {
    if (ui.take_key(KEY_ESC)) {
        draft_ = edit_.text;
        close(session);
        return false;
    }
    if (ui.take_key(KEY_ENTER) || ui.take_key(KEY_KPENTER)) {
        if (edit_.text.find_first_not_of(' ') != std::string::npos) {
            session.send_chat(edit_.text);
            // Passwords stay out of the history
            if (password_in_command(edit_.text).empty() && (history_.empty() || history_.back() != edit_.text)) history_.push_back(edit_.text);
            if (history_.size() > 100u) history_.erase(history_.begin());
        }
        close(session);
        return false;
    }
    std::vector<std::string> got;
    if (session.take_tab_matches(got) && waiting_matches_) {
        waiting_matches_ = false;
        if (got.empty() && match_from_ <= edit_.caret) {
            std::string word = edit_.text.substr(match_from_, edit_.caret - match_from_);
            auto lower = [](std::string s) {
                for (char& c : s) c = (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c;
                return s;
            };
            word = lower(word);
            for (const TabPlayer& tp : session.hud_state.tab_players) {
                if (!word.empty() && lower(tp.name).starts_with(word)) got.push_back(tp.name);
            }
        }
        if (!got.empty()) {
            matches_ = std::move(got);
            match_at_ = matches_.size() - 1;
            complete(session, 1);
        }
    }
    if (ui.take_key(KEY_TAB)) complete(session, ui.shift ? -1 : 1);
    if (ui.take_key(KEY_UP) && history_at_ > 0) {
        if (history_at_ == history_.size()) history_draft_ = edit_.text;
        edit_.set(history_[--history_at_]);
    }
    if (ui.take_key(KEY_DOWN) && history_at_ < history_.size()) {
        ++history_at_;
        edit_.set(history_at_ == history_.size() ? std::string_view(history_draft_) : std::string_view(history_[history_at_]));
    }
    if (ui.take_key(KEY_PAGEUP)) scroll_ += 10;
    if (ui.take_key(KEY_PAGEDOWN)) scroll_ -= 10;
    scroll_ -= ui.scroll * (ui.shift ? 7 : 2);
    const std::string before = edit_.text;
    ui.type_into(edit_, window);
    if (edit_.text != before) matches_.clear();
    ui.keys.clear();
    return true;
}

void ChatUi::rewrap(HudRenderer& hud, const GameSession& session, const Config& cfg, float max_w, float scale) {
    const int flags = (cfg.chat_timestamps ? 1 : 0) | (cfg.chat_heads ? 2 : 0);
    if (max_w != wrap_w_ || scale != wrap_scale_ || flags != wrap_flags_) {
        wrapped_.clear();
        seen_version_ = 0;
        wrap_w_ = max_w;
        wrap_scale_ = scale;
        wrap_flags_ = flags;
    }
    if (session.chat_version() == seen_version_) return;
    seen_version_ = session.chat_version();
    const auto& log = session.chat_log();
    if (log.empty()) {
        wrapped_.clear();
        return;
    }
    // Only new or changed messages are broken into lines again
    while (!wrapped_.empty() && (wrapped_.front().serial < log.front().serial || wrapped_.front().serial > log.back().serial)) wrapped_.pop_front();
    while (!wrapped_.empty() && wrapped_.back().repeats != log[static_cast<size_t>(wrapped_.back().serial - log.front().serial)].repeats) wrapped_.pop_back();
    size_t i = wrapped_.empty() ? 0u : static_cast<size_t>(wrapped_.back().serial - log.front().serial) + 1u;
    std::vector<std::string> lines;
    for (; i < log.size(); ++i) {
        const GameSession::ChatLine& l = log[i];
        std::string text;
        if (cfg.chat_timestamps) {
            const std::time_t t = static_cast<std::time_t>(l.clock);
            std::tm tm{};
            localtime_r(&t, &tm);
            char b[24];
            std::snprintf(b, sizeof(b), "\xC2\xA7" "8%02d:%02d\xC2\xA7r ", tm.tm_hour, tm.tm_min);
            text = b;
        }
        text += l.text;
        if (l.repeats > 1u) text += "\xC2\xA7r \xC2\xA7" "7(x" + std::to_string(l.repeats) + ")";
        lines.clear();
        hud.wrap_text(text, max_w, scale, lines, " ");
        Wrapped w{l.serial, l.repeats, {}};
        for (size_t k = 0; k < lines.size(); ++k) w.rows.push_back({std::move(lines[k]), k == 0});
        wrapped_.push_back(std::move(w));
        newest_ns_ = l.time_ns;
    }
}

void ChatUi::draw(Ui& ui, GameSession& session, WaylandWindow& window, FaceStore& faces, const Config& cfg, float max_w, uint64_t now_ns) {
    HudRenderer& hud = ui.hud;
    const float sc = static_cast<float>(cfg.text_scale);
    const float head = cfg.chat_heads ? 11.0f * sc : 0.0f;
    const float x0 = 8.0f, row_h = (cfg.text_scale == 1 ? 11.0f : 10.0f * sc);
    rewrap(hud, session, cfg, max_w - head, sc);
    const bool open = session.is_chat_open();
    const bool brief = brief_ && !open;
    const int visible = open ? cfg.chat_lines * 2 : brief ? 2 : cfg.chat_lines;
    const double lasts = brief ? 4.0 : 10.0;
    int total = 0;
    for (const Wrapped& w : wrapped_) total += static_cast<int>(w.rows.size());
    scroll_ = std::clamp(scroll_, 0, std::max(0, total - visible));

    const float ease = cfg.smooth_chat ? std::clamp(static_cast<float>(now_ns - std::min(now_ns, newest_ns_)) / 1.8e8f, 0.0f, 1.0f) : 1.0f;
    const float slide = (1.0f - ease) * (1.0f - ease) * -14.0f * sc;
    const float bottom = ui.h - 38.0f;
    const auto& log = session.chat_log();
    const ChatAction* hover = nullptr;
    int row = 0;
    bool done = false;
    for (size_t m = wrapped_.size(); m-- > 0 && !done;) {
        const Wrapped& w = wrapped_[m];
        const size_t li = static_cast<size_t>(w.serial - log.front().serial);
        if (li >= log.size()) continue;
        const GameSession::ChatLine& line = log[li];
        if (brief && !line.mentions_me) continue;
        // GuiNewChat.drawChat: ten seconds, the last one fading
        const double age = static_cast<double>(now_ns - std::min(now_ns, line.time_ns)) * 1e-9;
        float a = open ? 1.0f : std::clamp(static_cast<float>(1.0 - age / lasts) * 10.0f, 0.0f, 1.0f);
        a *= open ? 1.0f : a;
        if (a <= 0.02f) break;
        for (size_t r = w.rows.size(); r-- > 0;) {
            const int at = row++ - scroll_;
            if (at < 0) continue;
            if (at >= visible) {
                done = true;
                break;
            }
            const float y = bottom - static_cast<float>(at + 1) * row_h;
            const float x = x0 + head + (at == 0 && scroll_ == 0 ? slide : 0.0f);
            if (cfg.chat_background && !brief) hud.push_rect(x0 - 2.0f, y - 1.0f, max_w + 4.0f, row_h, with_alpha(0x80000000u, a));
            if (line.mentions_me && cfg.chat_highlight) hud.push_rect(x0 - 2.0f, y - 1.0f, max_w + 4.0f, row_h, with_alpha(0x4000AAFFu, a));
            if (head > 0.0f && w.rows[r].first) {
                if (!line.head_known) {
                    // First word of the line that is a player in the list
                    line.head_known = true;
                    const std::string plain = strip_mc_formatting(line.text);
                    size_t i = 0;
                    for (int word = 0; word < 6 && i < plain.size() && line.head_name.empty(); ++word) {
                        while (i < plain.size() && !((plain[i] >= '0' && plain[i] <= '9') || (plain[i] >= 'A' && plain[i] <= 'Z') || (plain[i] >= 'a' && plain[i] <= 'z') || plain[i] == '_')) ++i;
                        size_t e = i;
                        while (e < plain.size() && ((plain[e] >= '0' && plain[e] <= '9') || (plain[e] >= 'A' && plain[e] <= 'Z') || (plain[e] >= 'a' && plain[e] <= 'z') || plain[e] == '_')) ++e;
                        const std::string_view name = std::string_view(plain).substr(i, e - i);
                        for (const TabPlayer& tp : session.hud_state.tab_players) {
                            if (tp.name == name) {
                                line.head_name = tp.name;
                                if (const PlayerTextures* t = session.hud_state.player_textures(tp.uuid.data())) line.head_skin = t->skin;
                            }
                        }
                        i = e;
                    }
                }
                if (!line.head_name.empty()) hud.push_face(faces.face(line.head_skin), x - head, y, 8.0f * sc, with_alpha(0xFFFFFFFFu, a));
            }
            hud.push_text(x, y, sc, with_alpha(0xFFFFFFFFu, a), w.rows[r].text);

            if (!open || ui.my < y - 1.0f || ui.my >= y + row_h - 1.0f || ui.mx < x0 || ui.mx > x0 + max_w) continue;
            // Which clickable part is under the mouse
            const std::string& t = w.rows[r].text;
            char span = 0;
            size_t i = 0;
            while (i < t.size()) {
                if (const size_t n = mc_control_len(t, i)) {
                    if (t[i] == kSpanOpen && n == 2) span = t[i + 1];
                    else if (t[i] == kSpanClose) span = 0;
                    i += n;
                    continue;
                }
                i = utf8_next(t, i);
                if (x + hud.text_width(std::string_view(t).substr(0, i), sc) > ui.mx) break;
                if (i >= t.size()) span = 0;
            }
            if (span) {
                const size_t idx = static_cast<size_t>(span - kSpanBase);
                if (idx < line.actions.size()) hover = &line.actions[idx];
            }
            if (ui.take_click({x0, y - 1.0f, max_w, row_h}, BTN_RIGHT)) {
                window.set_clipboard_text(strip_mc_formatting(line.text));
                session.add_local_chat("\xC2\xA7" "8Copied the line.");
                return;  // the log just changed under us
            }
        }
    }
    if (!open) return;

    const float iy = ui.h - 24.0f - (sc - 1.0f) * 8.0f;
    hud.push_rect(x0 - 2.0f, iy - 2.0f, max_w + 4.0f, 8.0f * sc + 5.0f, 0x80000000u);
    ui.edit_text(edit_, x0 + 2.0f, iy + 1.0f, max_w - 4.0f, sc, 0xFFE0E0E0u, true, now_ns);
    if (matches_.size() > 1u) {
        std::string list;
        const size_t from = match_at_ / 6u * 6u;
        for (size_t i = from; i < std::min(matches_.size(), from + 6u); ++i) list += (i == match_at_ ? "\xC2\xA7" "e" : "\xC2\xA7" "7") + matches_[i] + "  ";
        hud.push_rect(x0 - 2.0f, iy - 4.0f - 9.0f * sc, hud.text_width(list, sc) + 4.0f, 9.0f * sc + 2.0f, 0xC0000000u);
        hud.push_text(x0, iy - 3.0f - 9.0f * sc, sc, 0xFFFFFFFFu, list);
    }
    if (scroll_ > 0) hud.push_text(x0, bottom + 1.0f, sc, 0xFFAAAAAAu, "v  older messages, scroll down for new ones");
    if (!hover) return;
    std::vector<std::string> lines;
    if (!hover->hover.empty()) hud.wrap_text(hover->hover, 240.0f, 1.0f, lines);
    if (hover->kind == ChatAction::OPEN_URL) lines.push_back("\xC2\xA7" "7Click to copy " + hover->value);
    if (!lines.empty()) ui.tooltip(lines, ui.mx, ui.my);
    const ChatAction act = *hover;
    if (act.kind == ChatAction::NONE || !ui.take_click({x0, 0.0f, max_w, bottom})) return;
    if (act.kind == ChatAction::RUN_COMMAND) {
        session.send_chat(act.value);
        close(session);
    } else if (act.kind == ChatAction::SUGGEST_COMMAND) {
        edit_.set(act.value);
    } else {
        window.set_clipboard_text(act.value);
        session.add_local_chat("\xC2\xA7" "7Copied the link: " + act.value);
    }
}

}  // namespace ss
