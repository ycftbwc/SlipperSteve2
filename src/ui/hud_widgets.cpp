#include "ui/hud_widgets.hpp"

#include "net/chat_json.hpp"

#include <cstdio>
#include <ctime>

namespace ss {

namespace {

using G = GuiAssets;

const std::string kSec = "\xC2\xA7";

uint32_t background(const Config& cfg, float base = 1.0f) {
    return with_alpha(0xFF000000u, static_cast<float>(cfg.hud_background) * 0.01f * base);
}

const char* cardinal(float yaw) {
    static constexpr const char* kDirs[8] = {"S", "SW", "W", "NW", "N", "NE", "E", "SE"};
    float y = std::fmod(yaw, 360.0f);
    if (y < 0.0f) y += 360.0f;
    return kDirs[static_cast<int>((y + 22.5f) / 45.0f) & 7];
}

int armor_points(const InventoryState& inv) {
    static constexpr int kPoints[20] = {1, 3, 2, 1, 2, 5, 4, 1, 2, 6, 5, 2, 3, 8, 6, 3, 2, 5, 3, 1};
    int pts = 0;
    for (size_t s = 5; s <= 8; ++s) {
        const ItemStack& it = inv.player_slots[s];
        if (!it.empty() && it.id >= 298 && it.id <= 317) pts += kPoints[it.id - 298];
    }
    return std::min(20, pts);
}

}  // namespace

uint32_t hud_text_color(const Config& cfg, uint64_t now_ns, float x) {
    if (!cfg.hud_chroma) return hud_rgb(cfg.hud_text_color);
    const float t = static_cast<float>(static_cast<double>(now_ns % 4000000000ULL) / 4e9) - x * 0.0012f;
    auto wave = [&](float off) {
        const float h = t + off - std::floor(t + off);
        const float v = std::fabs(h * 6.0f - 3.0f) - 1.0f;
        return static_cast<uint32_t>(std::clamp(v, 0.0f, 1.0f) * 200.0f + 55.0f);
    };
    return 0xFF000000u | (wave(1.0f / 3.0f) << 16) | (wave(2.0f / 3.0f) << 8) | wave(0.0f);
}

bool HudWidgets::enabled(HudPart p, const Config& cfg, bool scoreboard) {
    switch (p) {
        case HudPart::Info: return cfg.show_pvp_hud;
        case HudPart::Keystrokes: return cfg.show_keystrokes;
        case HudPart::Armor: return cfg.show_armor_hud;
        case HudPart::Potions: return cfg.show_potions;
        case HudPart::Scoreboard: return scoreboard;
        case HudPart::Sprint: return cfg.show_sprint_status;
        case HudPart::Combat: return cfg.show_combat_info;
        case HudPart::Coords: return cfg.show_coords;
        case HudPart::Clock: return cfg.show_clock;
        default: return false;
    }
}

UiRect HudWidgets::place(const Ui& ui, const Config& cfg, HudPart p, float w, float h) {
    constexpr float kMargin = 8.0f;
    const HudPlace& pl = cfg.hud[p];
    const UiRect r{std::floor(kMargin + pl.x * std::max(0.0f, ui.w - 2.0f * kMargin - w)),
                   std::floor(kMargin + pl.y * std::max(0.0f, ui.h - 2.0f * kMargin - h)), w, h};
    rect_[static_cast<size_t>(p)] = r;
    return r;
}

void HudWidgets::part_text(Ui& ui, const Config& cfg, HudPart p, std::string_view text, const HudFrame& f) {
    const float sc = cfg.hud[p].scale * static_cast<float>(cfg.text_scale);
    const UiRect r = place(ui, cfg, p, ui.hud.text_width(text, sc) + 12.0f * sc, 16.0f * sc);
    if (cfg.hud_background > 0) ui.hud.push_rect(r.x, r.y, r.w, r.h, background(cfg));
    ui.hud.push_text(r.x + 6.0f * sc, r.y + 4.0f * sc, sc, hud_text_color(cfg, f.now_ns, r.x), text);
}

void HudWidgets::draw_parts(Ui& ui, const Config& cfg, GameSession& session, const ItemTextureAtlas& atlas, FaceStore& faces,
                            WaylandWindow& window, const HudFrame& f, bool edit) {
    HudRenderer& hud = ui.hud;
    rect_.fill({});
    const float text = static_cast<float>(cfg.text_scale);
    if (cfg.show_pvp_hud) part_text(ui, cfg, HudPart::Info, f.info, f);
    if (cfg.show_coords) {
        char b[96];
        std::snprintf(b, sizeof(b), "XYZ %.1f %.1f %.1f (%s)", static_cast<double>(f.eye.x), static_cast<double>(f.eye.y - 1.62f), static_cast<double>(f.eye.z), cardinal(f.yaw));
        part_text(ui, cfg, HudPart::Coords, b, f);
    }
    if (cfg.show_sprint_status) {
        const char* state = session.physics.is_sneaking ? (f.sneak_toggled ? "[Sneaking (Toggled)]" : "[Sneaking (Key Held)]")
                            : f.sprint_toggled ? "[Sprinting (Toggled)]" : session.physics.is_sprinting ? "[Sprinting (Key Held)]" : edit ? "[Sprinting]" : "";
        if (*state) part_text(ui, cfg, HudPart::Sprint, state, f);
    }
    if (cfg.show_combat_info) {
        const bool fresh = session.last_hit_ns != 0 && f.now_ns - session.last_hit_ns < 3000000000ULL;
        if (fresh || edit) {
            char b[64];
            std::snprintf(b, sizeof(b), "%d combo | %.2f blocks", edit && !fresh ? 3 : session.combo, edit && !fresh ? 2.87 : static_cast<double>(session.last_reach));
            part_text(ui, cfg, HudPart::Combat, b, f);
        }
    }
    if (cfg.show_clock) {
        const std::time_t t = std::time(nullptr);
        std::tm tm{};
        localtime_r(&t, &tm);
        char b[16];
        std::snprintf(b, sizeof(b), "%02d:%02d", tm.tm_hour, tm.tm_min);
        part_text(ui, cfg, HudPart::Clock, b, f);
    }

    if (cfg.show_keystrokes) {
        const float u = cfg.hud[HudPart::Keystrokes].scale;
        float h = 46.0f;
        if (cfg.keystrokes_mouse) h += cfg.keystrokes_cps ? 26.0f : 20.0f;
        if (cfg.keystrokes_space) h += 18.0f;
        const UiRect r = place(ui, cfg, HudPart::Keystrokes, 82.0f * u, h * u);
        auto key = [&](float x, float y, float w, float kh, Action a, const std::string& label, const char* sub = nullptr) {
            const bool down = window.is_input_down(cfg.keys[a]);
            const UiRect b{r.x + x * u, r.y + y * u, w * u, kh * u};
            hud.push_rect(b.x, b.y, b.w, b.h, down ? 0xCCFFFFFFu : background(cfg, 1.1f));
            const uint32_t col = down ? 0xFF111111u : hud_text_color(cfg, f.now_ns, b.x);
            const float ty = sub ? 4.0f : std::floor((kh - 8.0f) * 0.5f);
            hud.push_text(std::floor(b.x + (b.w - hud.text_width(label, u)) * 0.5f), b.y + ty * u, u, col, label);
            if (sub) hud.push_text(std::floor(b.x + (b.w - hud.text_width(sub, u)) * 0.5f), b.y + 13.0f * u, u, col, sub);
        };
        auto name = [&](Action a) {
            const uint32_t c = cfg.keys[a];
            if (const char* fixed = fixed_key_name(c)) return std::string(fixed).substr(0, 3);
            std::string s = window.key_symbol(c);
            return s.empty() ? std::string("?") : s;
        };
        key(28, 0, 26, 22, Action::Forward, name(Action::Forward));
        key(0, 24, 26, 22, Action::Left, name(Action::Left));
        key(28, 24, 26, 22, Action::Back, name(Action::Back));
        key(56, 24, 26, 22, Action::Right, name(Action::Right));
        float y = 48.0f;
        if (cfg.keystrokes_mouse) {
            char l[16], m[16];
            std::snprintf(l, sizeof(l), "%d CPS", f.lmb_cps);
            std::snprintf(m, sizeof(m), "%d CPS", f.rmb_cps);
            const float kh = cfg.keystrokes_cps ? 24.0f : 18.0f;
            key(0, y, 40, kh, Action::Attack, "LMB", cfg.keystrokes_cps ? l : nullptr);
            key(42, y, 40, kh, Action::Use, "RMB", cfg.keystrokes_cps ? m : nullptr);
            y += kh + 2.0f;
        }
        if (cfg.keystrokes_space) {
            const bool down = window.is_input_down(cfg.keys[Action::Jump]);
            hud.push_rect(r.x, r.y + y * u, 82.0f * u, 16.0f * u, down ? 0xCCFFFFFFu : background(cfg, 1.1f));
            hud.push_rect(r.x + 24.0f * u, r.y + (y + 7.0f) * u, 34.0f * u, 2.0f * u, down ? 0xFF111111u : hud_text_color(cfg, f.now_ns, r.x));
        }
    }

    if (cfg.show_armor_hud) {
        const float u = cfg.hud[HudPart::Armor].scale * text;
        std::vector<ItemStack> sample;
        std::vector<const ItemStack*> worn;
        for (size_t s = 5; s <= 8; ++s) {
            if (!session.inv.player_slots[s].empty()) worn.push_back(&session.inv.player_slots[s]);
        }
        if (!session.inv.held_item().empty() && item_max_damage(session.inv.held_item().id) > 0) worn.push_back(&session.inv.held_item());
        if (worn.empty() && edit) {
            for (const int16_t id : {310, 311, 312, 313, 276}) {
                ItemStack it;
                it.id = id;
                it.count = 1;
                it.damage = static_cast<int16_t>((id % 5) * 40);
                sample.push_back(it);
            }
            for (const ItemStack& it : sample) worn.push_back(&it);
        }
        if (!worn.empty()) {
            const float row = 18.0f * u, w = (cfg.armor_percent ? 50.0f : 18.0f) * u;
            const UiRect r = place(ui, cfg, HudPart::Armor, w, row * static_cast<float>(worn.size()));
            const bool right = r.x + r.w * 0.5f > ui.w * 0.5f;
            for (size_t i = 0; i < worn.size(); ++i) {
                const float y = r.y + static_cast<float>(i) * row;
                draw_item_icon(hud, atlas, faces, right ? r.x + r.w - 17.0f * u : r.x + u, y + u, 16.0f * u, *worn[i], {cfg.show_damage_bars, false, 1.0f});
                const int max = item_max_damage(worn[i]->id);
                if (!cfg.armor_percent || max <= 0) continue;
                const int pct = worn[i]->unbreakable ? 100 : std::clamp((max - worn[i]->damage) * 100 / max, 0, 100);
                char b[8];
                std::snprintf(b, sizeof(b), "%d%%", pct);
                const uint32_t col = pct > 50 ? 0xFF55FF55u : pct > 20 ? 0xFF55FFFFu : 0xFF5555FFu;
                hud.push_text(right ? r.x + r.w - 20.0f * u - hud.text_width(b, u) : r.x + 20.0f * u, y + 5.0f * u, u, col, b);
            }
        }
    }

    if (cfg.show_potions) {
        struct Shown {
            int id, amp, seconds;
            float left = 1.0f;  // share of the full length
        };
        std::vector<Shown> list;
        for (const auto& e : session.effects) {
            const int64_t left = static_cast<int64_t>(e.ticks) * 50000000LL - static_cast<int64_t>(f.now_ns - e.start_ns);
            const float share = e.full > 0 ? std::clamp(static_cast<float>(static_cast<double>(left) / (static_cast<double>(e.full) * 5e7)), 0.0f, 1.0f) : 1.0f;
            if (effect_name(e.id)) list.push_back({e.id, e.amp, left <= 0 ? 0 : static_cast<int>(left / 1000000000LL), share});
        }
        if (list.empty() && edit) list = {{1, 1, 93, 0.8f}, {10, 0, 42, 0.35f}};
        std::sort(list.begin(), list.end(), [](const Shown& a, const Shown& b) { return a.seconds > b.seconds; });
        if (!list.empty()) {
            const float u = cfg.hud[HudPart::Potions].scale * text, row = (cfg.effect_bars ? 25.0f : 22.0f) * u;
            float w = 0.0f;
            std::vector<std::pair<std::string, std::string>> lines;
            for (const Shown& e : list) {
                std::string n = effect_name(e.id);
                if (e.amp > 0) n += " " + roman_numeral(e.amp + 1);
                char t[16];
                if (e.seconds > 1638) std::snprintf(t, sizeof(t), "**:**");
                else std::snprintf(t, sizeof(t), "%d:%02d", e.seconds / 60, e.seconds % 60);
                w = std::max({w, hud.text_width(n, u), hud.text_width(t, u)});
                lines.emplace_back(std::move(n), t);
            }
            const UiRect r = place(ui, cfg, HudPart::Potions, w + 22.0f * u, row * static_cast<float>(list.size()));
            const bool right = r.x + r.w * 0.5f > ui.w * 0.5f;
            const uint32_t gs = static_cast<uint32_t>(std::clamp(std::lround(u), 1L, 3L));
            for (size_t i = 0; i < list.size(); ++i) {
                const float y = r.y + static_cast<float>(i) * row;
                const size_t from = hud.mark(), eid = static_cast<size_t>(list[i].id) & 31u;
                if (f.now_ns > effect_last_ns_[eid] + 500000000ULL) effect_seen_ns_[eid] = f.now_ns;
                effect_last_ns_[eid] = f.now_ns;
                G::Sprite icon{};
                if (hud.gui().has_sprites && G::potion_sprite(list[i].id, icon)) {
                    hud.push_part(right ? r.x + r.w - 18.0f * u : r.x, y, 18.0f * u, 18.0f * u, hud.gui().sprite(icon, gs));
                }
                const bool blink = list[i].seconds < 10 && (f.now_ns / 250000000ULL) % 2u == 0u;
                const float tx = right ? r.x + r.w - 21.0f * u : r.x + 21.0f * u;
                hud.push_text(right ? tx - hud.text_width(lines[i].first, u) : tx, y + u, u, hud_text_color(cfg, f.now_ns, r.x), lines[i].first);
                hud.push_text(right ? tx - hud.text_width(lines[i].second, u) : tx, y + 10.0f * u, u, blink ? 0xFF5555FFu : 0xFFAAAAAAu, lines[i].second);
                if (cfg.effect_bars && list[i].seconds <= 1638) {
                    // Runs down from the icon's side, green to red
                    const float bw = r.w, by = y + 20.0f * u, fill = std::max(u, bw * list[i].left), t = std::clamp(list[i].left * 2.0f, 0.0f, 2.0f);
                    const uint32_t red = static_cast<uint32_t>(255.0f * std::min(1.0f, 2.0f - t * 0.85f)), green = static_cast<uint32_t>(220.0f * std::min(1.0f, t));
                    hud.push_rect(r.x, by, bw, 2.0f * u, 0x90000000u);
                    hud.push_rect(right ? r.x + bw - fill : r.x, by, fill, 2.0f * u, 0xFF000000u | (0x40u << 16) | (green << 8) | red);
                }
                if (cfg.smooth_ui) {
                    const float in = std::min(1.0f, static_cast<float>(f.now_ns - effect_seen_ns_[eid]) * 5e-9f), gone = (1.0f - in) * (1.0f - in);
                    if (in < 1.0f) hud.animate(from, 1.0f, 0.0f, 0.0f, (right ? 40.0f : -40.0f) * u * gone, 0.0f, in);
                }
            }
        }
    }

    const bool want_sb = f.scoreboard || (edit && cfg.show_scoreboard);
    sb_shown_ = cfg.smooth_ui ? sb_shown_ + ((want_sb ? 1.0f : 0.0f) - sb_shown_) * (1.0f - std::exp(-static_cast<float>(f.dt) * 14.0f)) : want_sb ? 1.0f : 0.0f;
    if (want_sb && sb_shown_ > 0.99f) sb_shown_ = 1.0f;
    const size_t sb_from = hud.mark();
    if (want_sb || sb_shown_ > 0.02f) {
        if (session.hud_state.sidebar_version != sb_ver_) {
            sb_ver_ = session.hud_state.sidebar_version;
            session.hud_state.build_sidebar(sb_title_, sb_lines_);
            if (const auto it = session.hud_state.objectives.find(session.hud_state.sidebar_objective); it != session.hud_state.objectives.end()) sb_title_ = it->second.display_fmt;
        }
        std::vector<SidebarLine> sample;
        const std::vector<SidebarLine>* lines = &sb_lines_;
        std::string title = sb_title_;
        if (sb_lines_.empty() && edit) {
            title = kSec + "e" + kSec + "lSCOREBOARD";
            sample = {{"", 3, kSec + "fKills: " + kSec + "a12"}, {"", 2, kSec + "fMap: " + kSec + "aLighthouse"}, {"", 1, kSec + "eplay.example.net"}};
            lines = &sample;
        }
        if (!lines->empty()) {
            // GuiIngame.renderScoreboard
            const float u = cfg.hud[HudPart::Scoreboard].scale * text, row = 9.0f * u + 1.0f;
            float w = hud.text_width(title, u);
            std::vector<std::string> nums(lines->size());
            for (size_t i = 0; i < lines->size(); ++i) {
                float lw = hud.text_width((*lines)[i].fmt, u);
                if (cfg.scoreboard_numbers) {
                    nums[i] = std::to_string((*lines)[i].score);
                    lw += hud.text_width(nums[i], u) + 6.0f * u;
                }
                w = std::max(w, lw);
            }
            const UiRect r = place(ui, cfg, HudPart::Scoreboard, w + 6.0f * u, row * static_cast<float>(lines->size() + 1u) + 3.0f * u);
            if (cfg.scoreboard_background) {
                hud.push_rect(r.x, r.y, r.w, row + u, 0x60000000u);
                hud.push_rect(r.x, r.y + row + u, r.w, r.h - row - u, 0x50000000u);
            }
            hud.push_text(std::floor(r.x + (r.w - hud.text_width(title, u)) * 0.5f), r.y + u, u, 0xFFFFFFFFu, title);
            for (size_t i = 0; i < lines->size(); ++i) {
                const float y = r.y + row * static_cast<float>(i + 1u) + 2.0f * u;
                hud.push_text(r.x + 3.0f * u, y, u, 0xFFFFFFFFu, (*lines)[i].fmt);
                if (!nums[i].empty()) hud.push_text(r.x + r.w - 3.0f * u - hud.text_width(nums[i], u), y, u, 0xFF5555FFu, nums[i]);
            }
            if (sb_shown_ < 1.0f) hud.animate(sb_from, 1.0f, 0.0f, 0.0f, (r.x + r.w * 0.5f > ui.w * 0.5f ? 30.0f : -30.0f) * (1.0f - sb_shown_), 0.0f, sb_shown_);
        }
    }
}

void HudWidgets::draw_crosshair(Ui& ui, const Config& cfg, const HudFrame& f) {
    HudRenderer& hud = ui.hud;
    const float cx = std::floor(ui.w * 0.5f), cy = std::floor(ui.h * 0.5f);
    uint32_t col = hud_rgb(cfg.crosshair_color, 0xE6u);
    float gap = static_cast<float>(cfg.crosshair_gap);
    if (cfg.crosshair_dynamic) {
        if (f.enemy_in_sight) col = 0xFF4444FFu;
        else if (f.hit_flash) col = 0xFF44EEFFu;
        if (f.swing > 0.0f) gap += std::sin(f.swing * 3.14159f) * 3.5f;
    }
    const float len = static_cast<float>(cfg.crosshair_size), t = static_cast<float>(cfg.crosshair_thickness);
    const float o = std::floor(t * 0.5f);
    auto bar = [&](float x, float y, float w, float h) {
        if (cfg.crosshair_outline) hud.push_rect(x - 1.0f, y - 1.0f, w + 2.0f, h + 2.0f, 0xC0000000u);
        hud.push_rect(x, y, w, h, col);
    };
    const std::string& kind = cfg.crosshair;
    if (kind == "vanilla" && hud.gui().has_sprites) {
        hud.push_sprite(G::CROSSHAIR, cx - 8.0f * ui.k(), cy - 8.0f * ui.k(), ui.s, 1.0f, col);
    } else if (kind == "dot") {
        bar(cx - o, cy - o, t, t);
    } else if (kind == "circle") {
        const float r = len + gap;
        const int n = std::max(12, static_cast<int>(r * 6.3f));
        for (int i = 0; i < n; ++i) {
            const float a = 6.2831853f * static_cast<float>(i) / static_cast<float>(n);
            hud.push_rect(std::round(cx + std::cos(a) * r - t * 0.5f), std::round(cy + std::sin(a) * r - t * 0.5f), t, t, with_alpha(col, 0.75f));
        }
    } else if (kind != "off") {
        bar(cx - gap - len, cy - o, len, t);
        bar(cx + gap, cy - o, len, t);
        if (kind != "t") bar(cx - o, cy - gap - len, t, len);
        bar(cx - o, cy + gap, t, len);
        if (gap > t) bar(cx - o, cy - o, t, t);
    }
    const float s = static_cast<float>(std::max(1u, ui.s));
    if (const float lasts = f.hit_kill ? 0.55f : 0.28f; cfg.hitmarker && f.hit_age < lasts) {
        // Four strokes that jump outward and fade
        const float t = f.hit_age / lasts, open = 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);
        const float from = (3.0f + 4.0f * open) * s, n = f.hit_kill ? 7.0f : 5.0f;
        const uint32_t c = with_alpha(f.hit_kill ? 0xFF3030FFu : f.hit_crit ? 0xFF30C8FFu : 0xFFFFFFFFu, 1.0f - t * t);
        for (float i = 0.0f; i < n * s; i += 1.0f) {
            const float d = from + i;
            for (const auto& [dx, dy] : {std::array<float, 2>{-1, -1}, std::array<float, 2>{1, -1}, std::array<float, 2>{-1, 1}, std::array<float, 2>{1, 1}}) {
                hud.push_rect(std::round(cx + dx * d - s * 0.5f), std::round(cy + dy * d - s * 0.5f), s, s, c);
            }
        }
    }
    if (cfg.damage_direction && f.hurt_known && f.hurt_age < 1.1f) {
        // An arc around the crosshair, thickest in the middle
        const float a = std::min(1.0f, (1.1f - f.hurt_age) * 2.0f), r = std::min(ui.w, ui.h) * 0.13f + 10.0f * s * std::exp(-f.hurt_age * 14.0f);
        constexpr int kSteps = 26;
        for (int i = -kSteps; i <= kSteps; ++i) {
            const float side = static_cast<float>(i) / static_cast<float>(kSteps), ang = f.hurt_angle + side * 0.42f, thick = std::ceil((1.0f - side * side) * 4.0f * s) + 1.0f;
            const float sn = std::sin(ang), cs = std::cos(ang);
            for (float k = 0.0f; k < thick; k += 2.0f) {
                hud.push_rect(std::round(cx + sn * (r + k) - 1.0f), std::round(cy - cs * (r + k) - 1.0f), 3.0f, 3.0f, with_alpha(0xFF2828F0u, a * 0.55f * (1.0f - side * side * 0.5f)));
            }
        }
    }
    if (cfg.damage_numbers && f.numbers) {
        float up = 0.0f;
        for (size_t i = f.numbers->size(); i-- > 0;) {
            const DamageNumber& d = (*f.numbers)[i];
            if (d.age > 0.9f) continue;
            char b[24];
            std::snprintf(b, sizeof(b), d.amount >= 9.95f ? "%.0f" : "%.1f", static_cast<double>(d.amount * 0.5f));
            const float pop = 1.0f + 0.6f * std::exp(-d.age * 18.0f), sc = s * pop;
            const float x = cx + 14.0f * s, y = cy - 14.0f * s - up - d.age * 14.0f * s;
            const float a = std::min(1.0f, (0.9f - d.age) * 3.0f);
            hud.push_text(x, y, sc, with_alpha(d.kill ? 0xFF3030FFu : d.amount >= 6.0f ? 0xFF30C8FFu : 0xFFFFFFFFu, a), b);
            if (hud.gui().has_sprites) hud.push_sprite(G::HEART_FULL, x + hud.text_width(b, sc) + s, y - 0.5f * s, std::min(ui.s, 3u), 1.0f, with_alpha(0xFFFFFFFFu, a));
            up += 10.0f * s;
        }
    }
}

void HudWidgets::draw_tab_list(Ui& ui, const Config& cfg, GameSession& session, FaceStore& faces, const HudFrame& f) {
    HudRenderer& hud = ui.hud;
    const HudState& hs = session.hud_state;
    if (hs.tab_version != tab_ver_ || hs.sidebar_version != tab_sb_ver_) {
        tab_ver_ = hs.tab_version;
        tab_sb_ver_ = hs.sidebar_version;
        hs.build_tab_rows(tab_rows_);
        tab_w_.clear();
        for (const TabRow& r : tab_rows_) tab_w_.push_back(hud.text_width(r.fmt));
    }
    if (tab_rows_.empty()) return;
    // GuiPlayerTabOverlay.renderPlayerlist: at most 20 rows per column
    const float u = static_cast<float>(std::max(1, std::min(cfg.text_scale, static_cast<int>(ui.w / 420.0f))));
    const int n = static_cast<int>(tab_rows_.size());
    int cols = 1, rows = n;
    while (rows > 20) {
        ++cols;
        rows = (n + cols - 1) / cols;
    }
    const bool heads = cfg.tab_heads;
    const bool scores = hs.objectives.contains(hs.list_objective);
    float name_w = 0.0f;
    for (const float w : tab_w_) name_w = std::max(name_w, w);
    const float ping_w = cfg.tab_ping_numbers ? 34.0f : 13.0f;
    float col_w = std::min((heads ? 9.0f : 0.0f) + name_w + (scores ? 24.0f : 0.0f) + ping_w, (ui.w / u - 50.0f) / static_cast<float>(cols) - 5.0f) * u;
    col_w = std::floor(col_w);
    const float total = static_cast<float>(cols) * (col_w + 5.0f * u) - 5.0f * u;

    std::vector<std::string> header, footer;
    if (!hs.tab_header_fmt.empty() && !strip_mc_formatting(hs.tab_header_fmt).empty()) hud.wrap_text(hs.tab_header_fmt, ui.w - 50.0f * u, u, header);
    if (!hs.tab_footer_fmt.empty() && !strip_mc_formatting(hs.tab_footer_fmt).empty()) hud.wrap_text(hs.tab_footer_fmt, ui.w - 50.0f * u, u, footer);
    float wide = total;
    for (const auto* block : {&header, &footer}) {
        for (const std::string& l : *block) wide = std::max(wide, hud.text_width(l, u));
    }
    const float cx = std::floor(ui.w * 0.5f);
    const size_t from = hud.mark();
    float y = 10.0f * u;
    auto text_block = [&](const std::vector<std::string>& lines) {
        hud.push_rect(cx - std::floor(wide * 0.5f) - u, y - u, wide + 2.0f * u, static_cast<float>(lines.size()) * 9.0f * u + u, 0x80000000u);
        for (const std::string& l : lines) {
            hud.push_text(std::floor(cx - hud.text_width(l, u) * 0.5f), y, u, 0xFFFFFFFFu, l);
            y += 9.0f * u;
        }
        y += u;
    };
    if (!header.empty()) text_block(header);
    hud.push_rect(cx - std::floor(wide * 0.5f) - u, y - u, wide + 2.0f * u, static_cast<float>(rows) * 9.0f * u + u, 0x80000000u);
    for (int i = 0; i < n; ++i) {
        const TabRow& r = tab_rows_[static_cast<size_t>(i)];
        const float x0 = cx - std::floor(total * 0.5f) + static_cast<float>(i / rows) * (col_w + 5.0f * u);
        const float ry = y + static_cast<float>(i % rows) * 9.0f * u;
        hud.push_rect(x0, ry, col_w, 8.0f * u, 0x20FFFFFFu);
        float x = x0;
        if (heads) {
            const PlayerTextures* t = hs.player_textures(r.player->uuid.data());
            hud.push_face(faces.face(t ? t->skin : std::string()), x, ry, 8.0f * u);
            x += 9.0f * u;
        }
        const bool spec = r.player->gamemode == 3;
        hud.push_text(x, ry, u, spec ? 0x90FFFFFFu : 0xFFFFFFFFu, spec ? kSec + "o" + strip_mc_formatting(r.fmt) : r.fmt);
        float right = x0 + col_w;
        const int ms = r.player->ping_ms;
        if (cfg.tab_ping_numbers || !hud.gui().has_sprites) {
            char b[16];
            std::snprintf(b, sizeof(b), "%dms", ms);
            hud.push_text(right - u - hud.text_width(b, u), ry, u, ms < 60 ? 0xFF55FF55u : ms < 130 ? 0xFF55FFFFu : 0xFF5555FFu, b);
        } else {
            const int bars = ms < 0 ? 5 : ms < 150 ? 0 : ms < 300 ? 1 : ms < 600 ? 2 : ms < 1000 ? 3 : 4;
            hud.push_sprite(static_cast<G::Sprite>(G::PING_5 + bars), right - 11.0f * u, ry, static_cast<uint32_t>(u));
        }
        right -= ping_w * u;
        if (scores && !spec) {
            const std::string s = std::to_string(r.score);
            hud.push_text(right - hud.text_width(s, u), ry, u, 0xFF55FFFFu, s);
        }
    }
    y += static_cast<float>(rows) * 9.0f * u + 2.0f * u;
    if (!footer.empty()) text_block(footer);
    if (f.tab_shown < 1.0f) hud.animate(from, 1.0f, 0.0f, 0.0f, 0.0f, -18.0f * u * (1.0f - f.tab_shown), f.tab_shown);
}

void HudWidgets::draw_titles(Ui& ui, const Config& cfg, GameSession& session, const HudFrame& f) {
    HudRenderer& hud = ui.hud;
    const HudState& hs = session.hud_state;
    const float u = ui.k();
    const float cx = std::floor(ui.w * 0.5f), cy = std::floor(ui.h * (f.small_titles ? 0.14f : 0.5f));
    if (const float a = hs.title_alpha(f.now_ns); a > 0.02f) {
        // Four and two GUI pixels per font pixel, smaller when that would not fit
        float big = (f.small_titles ? 1.5f : 4.0f) * u, small = (f.small_titles ? 1.0f : 2.0f) * u;
        while (big > 1.0f && hud.text_width(hs.title_fmt, big) > ui.w - 16.0f) big -= 1.0f;
        while (small > 1.0f && hud.text_width(hs.subtitle_fmt, small) > ui.w - 16.0f) small -= 1.0f;
        const uint32_t col = with_alpha(0xFFFFFFFFu, a);
        hud.push_text(std::floor(cx - hud.text_width(hs.title_fmt, big) * 0.5f), cy - 10.0f * big, big, col, hs.title_fmt);
        if (!hs.subtitle_fmt.empty()) hud.push_text(std::floor(cx - hud.text_width(hs.subtitle_fmt, small) * 0.5f), cy + 5.0f * small, small, col, hs.subtitle_fmt);
    }
    if (f.now_ns < hs.actionbar_until_ns && !hs.actionbar_fmt.empty()) {
        const float left = static_cast<float>(hs.actionbar_until_ns - f.now_ns) * 1e-9f;
        const float sc = hud.text_width(hs.actionbar_fmt, u) < ui.w - 16.0f ? u : 1.0f;
        hud.push_text(std::floor(cx - hud.text_width(hs.actionbar_fmt, sc) * 0.5f), ui.h - 72.0f * u, sc, with_alpha(0xFFFFFFFFu, std::min(1.0f, left * 1.2f)), hs.actionbar_fmt);
    }
    (void)cfg;
}

void HudWidgets::draw_boss_bar(Ui& ui, GameSession& session, const HudFrame& f) {
    const Entity* boss = nullptr;
    for (const auto& [eid, e] : session.entities.entities) {
        if (e.kind == Entity::Kind::MOB && (e.mob_type == 63 || e.mob_type == 64) && !e.dead && e.health > 0.0f && (!boss || e.age_ticks > boss->age_ticks)) boss = &e;
    }
    if (!boss) {
        boss_anim_ = -1.0f;
        return;
    }
    HudRenderer& hud = ui.hud;
    const float max = boss->mob_type == 63 ? 200.0f : 300.0f;
    const float part = std::clamp(boss->health / max, 0.0f, 1.0f);
    boss_anim_ = boss_anim_ < 0.0f ? part : boss_anim_ + (part - boss_anim_) * (1.0f - std::exp(-static_cast<float>(f.dt) * 9.0f));
    const float u = ui.k(), x = std::floor(ui.w * 0.5f - 91.0f * u), y = 12.0f * u;
    if (hud.gui().has_sprites) {
        hud.push_sprite(G::BOSS_BG, x, y, ui.s);
        hud.push_sprite(G::BOSS_FILL, x, y, ui.s, boss_anim_);
    } else {
        hud.push_rect(x, y, 182.0f * u, 5.0f * u, 0xC0200020u);
        hud.push_rect(x, y, 182.0f * u * boss_anim_, 5.0f * u, 0xFFE040E0u);
    }
    const std::string name = !boss->name_fmt.empty() ? boss->name_fmt : boss->mob_type == 63 ? "Ender Dragon" : "Wither";
    ui.centered(ui.w * 0.5f, y - 10.0f * u, name);
}

void HudWidgets::draw_held_name(Ui& ui, const Config& cfg, GameSession& session, const HudFrame& f, float y) {
    // GuiIngame.renderSelectedItem: two seconds after a change, then it fades
    const ItemStack& held = session.inv.held_item();
    const int slot = session.inv.selected_hotbar;
    std::string label = held.empty() ? std::string() : held.label_formatted();
    if (held.id != name_id_ || slot != name_slot_ || label != name_text_) {
        name_id_ = held.id;
        name_slot_ = slot;
        name_text_ = std::move(label);
        name_since_ns_ = f.now_ns;
    }
    if (!cfg.item_name_popup || name_text_.empty()) return;
    const float age = static_cast<float>(f.now_ns - name_since_ns_) * 1e-9f;
    const float a = std::clamp((2.0f - age) * 2.0f, 0.0f, 1.0f);
    if (a > 0.02f) ui.centered(ui.w * 0.5f, y, name_text_, with_alpha(0xFFFFFFFFu, a));
}

void HudWidgets::draw_hotbar(Ui& ui, const Config& cfg, GameSession& session, const ItemTextureAtlas& atlas, FaceStore& faces, const HudFrame& f) {
    // GuiIngame.renderTooltip/renderPlayerStats from 1.8.9, `ui.s` screen pixels per GUI pixel
    HudRenderer& hud = ui.hud;
    const InventoryState& inv = session.inv;
    const uint32_t s = ui.s;
    const float k = ui.k();
    const float cx = std::floor(ui.w * 0.5f), bottom = ui.h;
    const float left = cx - 91.0f * k, right = cx + 91.0f * k;
    const uint64_t tick = session.ticks_sent;

    const float want = static_cast<float>(inv.selected_hotbar);
    if (slot_anim_ < 0.0f || !cfg.smooth_hotbar) slot_anim_ = want;
    slot_anim_ += (want - slot_anim_) * (1.0f - std::exp(-static_cast<float>(f.dt) * 28.0f));
    if (std::fabs(want - slot_anim_) < 0.02f) slot_anim_ = want;
    hud.set_fade(f.hotbar);
    hud.push_sprite(G::HOTBAR, left, bottom - 22.0f * k, s);
    hud.push_sprite(G::HOTBAR_SEL, std::round(cx + (slot_anim_ * 20.0f - 92.0f) * k), bottom - 23.0f * k, s);
    for (int i = 0; i < 9; ++i) {
        const ItemStack& st = inv.player_slots[static_cast<size_t>(36 + i)];
        const size_t at = static_cast<size_t>(i), from = hud.mark();
        const int id = st.empty() ? 0 : st.id, count = st.empty() ? 0 : st.count;
        if (id != 0 && (id != slot_id_[at] || count > slot_count_[at])) slot_pop_ns_[at] = f.now_ns;
        slot_id_[at] = id;
        slot_count_[at] = count;
        const float x = cx + (static_cast<float>(i) * 20.0f - 88.0f) * k, y = bottom - 19.0f * k;
        draw_item_icon(hud, atlas, faces, x, y, 16.0f * k, st, {cfg.show_damage_bars, true, k});
        // Something new arrived: a little bounce, like vanilla's for picked up items
        const float age = static_cast<float>(f.now_ns - slot_pop_ns_[at]) * 1e-9f;
        if (cfg.smooth_ui && age < 0.22f) hud.animate(from, 1.0f + 0.28f * std::sin(age / 0.22f * 3.14159f), x + 8.0f * k, y + 12.0f * k, 0.0f, 0.0f, 1.0f);
    }
    if (session.gamemode == 1) {
        hud.set_fade(1.0f);
        return;
    }

    hud.set_fade(f.xp);
    const Entity* mount = session.vehicle_entity >= 0 ? session.entities.find(session.vehicle_entity) : nullptr;
    hud.push_sprite(G::XP_BG, left, bottom - 29.0f * k, s);
    if (xp_anim_ < 0.0f || !cfg.smooth_ui || session.xp_progress < xp_anim_ - 0.5f) xp_anim_ = session.xp_progress;
    xp_anim_ += (session.xp_progress - xp_anim_) * (1.0f - std::exp(-static_cast<float>(f.dt) * 8.0f));
    hud.push_sprite(G::XP_FILL, left, bottom - 29.0f * k, s, xp_anim_);
    if (session.xp_level > 0) {
        const std::string lvl = std::to_string(session.xp_level);
        const float lx = std::floor(cx - hud.text_width(lvl, k) * 0.5f), ly = bottom - 35.0f * k;
        constexpr float kOutline[4][2] = {{-1.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, -1.0f}, {0.0f, 1.0f}};
        for (const auto& o : kOutline) hud.push_text(lx + o[0] * k, ly + o[1] * k, k, 0xFF000000u, lvl);
        hud.push_text(lx, ly, k, 0xFF20FF80u, lvl, false);
    }

    bool poison = false, wither = false, hunger = false, regen = false;
    for (const auto& e : session.effects) {
        poison |= e.id == 19;
        wither |= e.id == 20;
        hunger |= e.id == 17;
        regen |= e.id == 10;
    }
    auto half_units = [](float v) { return static_cast<int>(std::ceil(std::max(v, 0.0f))); };
    const float max_hp = std::max(session.max_health(), 1.0f);
    const int hp = half_units(std::min(session.health, max_hp)), gold = half_units(std::max(session.absorption(), session.health - max_hp));
    const int hearts = static_cast<int>(std::ceil(max_hp * 0.5f));
    const float row = bottom - 39.0f * k;
    const int heart_rows = (hearts + 9) / 10;
    const float row_gap = static_cast<float>(std::max(3, 10 - (heart_rows - 2))) * k;
    const bool blink = f.now_ns < hurt_blink_until_ns_ && ((hurt_blink_until_ns_ - f.now_ns) / 150000000ULL) % 2u == 1u;
    const float all_health = session.health + session.absorption();
    if (all_health < last_health_) hurt_blink_until_ns_ = f.now_ns + 1000000000ULL;
    last_health_ = all_health;
    const int wave = regen ? static_cast<int>(tick % 25u) : -1;
    const G::Sprite full = poison ? G::HEART_POISON_FULL : wither ? G::HEART_WITHER_FULL : G::HEART_FULL;
    const G::Sprite half = poison ? G::HEART_POISON_HALF : wither ? G::HEART_WITHER_HALF : G::HEART_HALF;
    hud.set_fade(f.health);
    for (int i = hearts - 1; i >= 0; --i) {
        const float x = left + static_cast<float>(i % 10) * 8.0f * k;
        float y = row - static_cast<float>(i / 10) * row_gap;
        if (hp <= 4 && ((tick / 2u + static_cast<uint64_t>(i) * 7u) % 3u) == 0u) y += k;  // nearly dead: hearts shake
        if (i == wave) y -= 2.0f * k;
        hud.push_sprite(blink ? G::HEART_BG_BLINK : G::HEART_BG, x, y, s);
        if (hp > i * 2 + 1) hud.push_sprite(full, x, y, s);
        else if (hp == i * 2 + 1) hud.push_sprite(half, x, y, s);
    }
    float upper = row - static_cast<float>(heart_rows - 1) * row_gap - 10.0f * k;
    for (int i = 0; i * 2 < gold; ++i) {
        const float x = left + static_cast<float>(i % 10) * 8.0f * k, y = upper - static_cast<float>(i / 10) * 10.0f * k;
        hud.push_sprite(G::HEART_BG, x, y, s);
        hud.push_sprite(gold > i * 2 + 1 ? G::HEART_GOLD_FULL : G::HEART_GOLD_HALF, x, y, s);
    }
    if (gold > 0) upper -= static_cast<float>((gold + 19) / 20) * 10.0f * k;
    const int armor = armor_points(inv);
    for (int i = 0; armor > 0 && i < 10; ++i) {
        const float x = left + static_cast<float>(i) * 8.0f * k;
        hud.push_sprite(armor > i * 2 + 1 ? G::ARMOR_FULL : armor == i * 2 + 1 ? G::ARMOR_HALF : G::ARMOR_EMPTY, x, upper, s);
    }

    hud.set_fade(f.food);
    if (mount && mount->health > 0.0f) {
        const int mh = half_units(mount->health);
        for (int i = 0; i < std::min(15, (std::max(mh, 20) + 1) / 2); ++i) {
            const float x = right - static_cast<float>(i % 10) * 8.0f * k - 9.0f * k, y = row - static_cast<float>(i / 10) * 10.0f * k;
            hud.push_sprite(G::MOUNT_BG, x, y, s);
            if (mh > i * 2 + 1) hud.push_sprite(G::MOUNT_FULL, x, y, s);
            else if (mh == i * 2 + 1) hud.push_sprite(G::MOUNT_HALF, x, y, s);
        }
    } else {
        for (int i = 0; i < 10; ++i) {
            const float x = right - static_cast<float>(i) * 8.0f * k - 9.0f * k;
            hud.push_sprite(hunger ? G::HUNGER_BG : G::FOOD_BG, x, row, s);
            if (session.food > i * 2 + 1) hud.push_sprite(hunger ? G::HUNGER_FULL : G::FOOD_FULL, x, row, s);
            else if (session.food == i * 2 + 1) hud.push_sprite(hunger ? G::HUNGER_HALF : G::FOOD_HALF, x, row, s);
        }
        if (cfg.food_info) {
            auto outline = [&](float sat, uint32_t rgba) {
                for (int i = 0; i < 10; ++i) {
                    const float over = sat - static_cast<float>(i * 2);
                    if (over > 0.05f) hud.push_sprite(over > 1.0f ? G::SATURATION_FULL : G::SATURATION_HALF, right - static_cast<float>(i) * 8.0f * k - 9.0f * k, row, s, 1.0f, rgba);
                }
            };
            // What is in the hand: pulsing on top of what is there
            int gives = 0;
            float sat = 0.0f;
            const ItemStack& held = inv.held_item();
            if (!held.empty() && session.food < 20 && food_value(held.id, held.damage, gives, sat)) {
                const float pulse = 0.25f + 0.4f * (0.5f + 0.5f * std::sin(static_cast<float>(f.now_ns % 6283185307ULL) * 1e-9f * 5.0f));
                const int then = std::min(20, session.food + gives);
                for (int i = session.food / 2; i < 10 && i * 2 < then; ++i) {
                    const float x = right - static_cast<float>(i) * 8.0f * k - 9.0f * k;
                    hud.push_sprite(then > i * 2 + 1 ? G::FOOD_FULL : G::FOOD_HALF, x, row, s, 1.0f, with_alpha(0xFFFFFFFFu, pulse));
                }
                outline(std::min(static_cast<float>(then), session.saturation + sat), with_alpha(0xFFFFFFFFu, pulse));
            }
            outline(session.saturation, 0xFFFFFFFFu);
        }
    }
    hud.set_fade(1.0f);
    // Air: 300 ticks under water
    if (session.air_ticks < 300) {
        const int air = std::max(0, session.air_ticks);
        const int whole = static_cast<int>(std::ceil(static_cast<double>(air - 2) * 10.0 / 300.0));
        const int popping = static_cast<int>(std::ceil(static_cast<double>(air) * 10.0 / 300.0)) - whole;
        for (int i = 0; i < whole + popping; ++i) {
            hud.push_sprite(i < whole ? G::AIR_FULL : G::AIR_POP, right - static_cast<float>(i) * 8.0f * k - 9.0f * k, row - 10.0f * k, s);
        }
    }
}

void CleanScreen::update(GameSession& session, HudFrame& f, bool on, bool reveal) {
    const ItemStack& held = session.inv.held_item();
    auto show = [&](uint64_t& until, double seconds) { until = std::max(until, f.now_ns + static_cast<uint64_t>(seconds * 1e9)); };
    auto changed = [](int& last, int now) {
        const bool c = last != now && last != -1;
        last = now;
        return c;
    };
    const bool slot = changed(slot_, session.inv.selected_hotbar), item = changed(item_, held.id), count = changed(count_, held.count);
    if (slot || item || count) show(hotbar_until_, 1.5);
    if (slot || item || f.swing > 0.0f || session.is_using_item() || session.is_digging) show(hand_until_, 1.2);
    const float all_health = session.health + session.absorption();
    if (hp_ >= 0.0f && hp_ != all_health) show(health_until_, 3.0);
    hp_ = all_health;
    bool hurting = session.health <= 8.0f;
    for (const auto& e : session.effects) hurting |= e.id == 19 || e.id == 20;
    if (changed(fed_, session.food)) show(food_until_, 2.0);
    if (changed(level_, session.xp_level)) show(xp_until_, 2.0);

    const float step = 1.0f - std::exp(-static_cast<float>(std::min(f.dt, 0.1)) * 12.0f);
    auto ease = [&](float& v, bool visible) {
        v += ((!on || reveal || visible ? 1.0f : 0.0f) - v) * step;
        if (!on) v = 1.0f;
        return v;
    };
    f.hotbar = ease(hotbar_, f.now_ns < hotbar_until_);
    f.health = ease(health_, hurting || f.now_ns < health_until_);
    f.food = ease(food_, session.food <= 6 || f.now_ns < food_until_);
    f.xp = ease(xp_, f.now_ns < xp_until_);
    f.small_titles = on && !reveal;
    hand_ += ((!on || reveal || f.now_ns < hand_until_ ? 1.0f : 0.0f) - hand_) * step;
    if (!on) hand_ = 1.0f;
}

}  // namespace ss
