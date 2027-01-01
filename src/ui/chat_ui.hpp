#pragma once

#include "core/config.hpp"
#include "game/session.hpp"
#include "ui/face_store.hpp"
#include "ui/ui.hpp"

#include <deque>
#include <string>
#include <vector>

namespace ss {

/// The chat box: input line with history and completion, scrolling, links, heads.
class ChatUi {
public:
    void open(GameSession& session, std::string_view prefix);
    void close(GameSession& session);
    /// Handles the keys of an open chat. Returns false once it has closed.
    bool update(Ui& ui, GameSession& session, WaylandWindow& window);
    /// Draws the lines left of the hotbar, at most `max_w` wide, and answers clicks while open.
    /// Only lines that mention the player, for a few seconds and without a box.
    void set_brief(bool on) { brief_ = on; }
    void draw(Ui& ui, GameSession& session, WaylandWindow& window, FaceStore& faces, const Config& cfg, float max_w, uint64_t now_ns);

private:
    bool brief_ = false;
    struct Row {
        std::string text;
        bool first = false;
    };
    struct Wrapped {
        uint64_t serial = 0;
        uint32_t repeats = 0;
        std::vector<Row> rows;
    };
    void complete(GameSession& session, int dir);
    void rewrap(HudRenderer& hud, const GameSession& session, const Config& cfg, float max_w, float scale);

    TextEdit edit_;
    std::string draft_;                 // kept when the chat is closed with Escape
    std::vector<std::string> history_;
    size_t history_at_ = 0;
    std::string history_draft_;
    std::vector<std::string> matches_;
    size_t match_at_ = 0;
    size_t match_from_ = 0;             // where the completed word starts
    bool waiting_matches_ = false;
    int scroll_ = 0;

    std::deque<Wrapped> wrapped_;
    uint64_t seen_version_ = 0;
    float wrap_w_ = 0.0f, wrap_scale_ = 0.0f;
    int wrap_flags_ = -1;
    uint64_t newest_ns_ = 0;
};

}  // namespace ss
