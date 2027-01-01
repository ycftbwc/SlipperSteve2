#pragma once

#include "core/config.hpp"
#include "game/session.hpp"
#include "ui/containers.hpp"
#include "ui/face_store.hpp"
#include "ui/ui.hpp"

#include <array>
#include <string>
#include <vector>

namespace ss {

/// What the HUD shows besides the session itself.
struct HudFrame {
    uint64_t now_ns = 0;
    double dt = 0.0;
    std::string info;          // FPS line
    Vec3 eye{};
    float yaw = 0.0f;
    int lmb_cps = 0, rmb_cps = 0;
    bool sprint_toggled = false, sneak_toggled = false;
    bool scoreboard = false;
    bool tab_held = false;
    bool playing = true;       // no menu or container is open
    float swing = 0.0f;
    bool hit_flash = false;
    bool enemy_in_sight = false;
};

/// Everything drawn over the game: crosshair, hotbar, bars, player list, scoreboard and the movable parts.
class HudWidgets {
public:
    /// Movable parts. With `edit`, hidden data is replaced by samples so every enabled part can be seen and moved.
    void draw_parts(Ui& ui, const Config& cfg, GameSession& session, const ItemTextureAtlas& atlas, FaceStore& faces,
                    WaylandWindow& window, const HudFrame& f, bool edit);
    void draw_crosshair(Ui& ui, const Config& cfg, const HudFrame& f);
    void draw_tab_list(Ui& ui, const Config& cfg, GameSession& session, FaceStore& faces, const HudFrame& f);
    void draw_titles(Ui& ui, const Config& cfg, GameSession& session, const HudFrame& f);
    void draw_boss_bar(Ui& ui, GameSession& session, const HudFrame& f);
    void draw_hotbar(Ui& ui, const Config& cfg, GameSession& session, const ItemTextureAtlas& atlas, FaceStore& faces, const HudFrame& f);
    void draw_held_name(Ui& ui, const Config& cfg, GameSession& session, const HudFrame& f, float y);

    const UiRect& rect(HudPart p) const { return rect_[static_cast<size_t>(p)]; }
    static bool enabled(HudPart p, const Config& cfg, bool scoreboard);

private:
    UiRect place(const Ui& ui, const Config& cfg, HudPart p, float w, float h);
    void part_text(Ui& ui, const Config& cfg, HudPart p, std::string_view text, const HudFrame& f);

    std::array<UiRect, kHudPartCount> rect_{};
    // Caches that only change with the data behind them
    std::vector<TabRow> tab_rows_;
    std::vector<float> tab_w_;
    uint64_t tab_ver_ = 0, tab_sb_ver_ = 0;
    std::string sb_title_;
    std::vector<SidebarLine> sb_lines_;
    uint64_t sb_ver_ = 0;
    float slot_anim_ = -1.0f;
    float last_health_ = 20.0f;
    uint64_t hurt_blink_until_ns_ = 0;
    int16_t name_id_ = -1;
    std::string name_text_;
    int name_slot_ = -1;
    uint64_t name_since_ns_ = 0;
};

/// Text color of movable HUD parts; runs through the rainbow when asked to.
uint32_t hud_text_color(const Config& cfg, uint64_t now_ns, float x);

}  // namespace ss
