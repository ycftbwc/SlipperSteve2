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

/// Health somebody lost to one of our hits.
struct DamageNumber {
    float amount = 0.0f, age = 0.0f;  // seconds
    bool kill = false;
};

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
    bool small_titles = false;
    // Crosshair feedback, ages in seconds
    float hit_age = 9.0f, hurt_age = 9.0f;
    bool hit_crit = false, hit_kill = false;
    float hurt_angle = 0.0f;   // radians, 0 = in front, clockwise
    bool hurt_known = false;   // the side is known
    const std::vector<DamageNumber>* numbers = nullptr;
    float tab_shown = 1.0f;    // 0..1 while the player list opens and closes
    // Opacity of the vanilla HUD's pieces, for the clean screen
    float hotbar = 1.0f, health = 1.0f, food = 1.0f, xp = 1.0f;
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
    float xp_anim_ = -1.0f, boss_anim_ = -1.0f, sb_shown_ = 0.0f;
    std::array<int, 9> slot_id_{}, slot_count_{};
    std::array<uint64_t, 9> slot_pop_ns_{};
    std::array<uint64_t, 32> effect_seen_ns_{};   // since when an effect is on, to slide it in
    std::array<uint64_t, 32> effect_last_ns_{};
    float last_health_ = 20.0f;
    uint64_t hurt_blink_until_ns_ = 0;
    int16_t name_id_ = -1;
    std::string name_text_;
    int name_slot_ = -1;
    uint64_t name_since_ns_ = 0;
};

/// "Maximum real screen estate": remembers when something last changed and shows only that.
class CleanScreen {
public:
    /// `reveal` shows everything. Fills the opacities in `f`.
    void update(GameSession& session, HudFrame& f, bool on, bool reveal);
    /// 1 = the hand is up, 0 = out of sight.
    float hand() const { return hand_; }

private:
    float hotbar_ = 1.0f, health_ = 1.0f, food_ = 1.0f, xp_ = 1.0f, hand_ = 1.0f;
    uint64_t hotbar_until_ = 0, health_until_ = 0, food_until_ = 0, xp_until_ = 0, hand_until_ = 0;
    int slot_ = -1, item_ = -1, count_ = -1, fed_ = -1, level_ = -1;
    float hp_ = -1.0f;
};

/// Text color of movable HUD parts; runs through the rainbow when asked to.
uint32_t hud_text_color(const Config& cfg, uint64_t now_ns, float x);

}  // namespace ss
