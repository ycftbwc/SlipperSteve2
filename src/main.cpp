#include "audio/acoustics.hpp"
#include "audio/sound_cues.hpp"
#include "bench/arena_scene.hpp"
#include "bench/scenic_scene.hpp"
#include "core/bench.hpp"
#include "core/clock.hpp"
#include "core/config.hpp"
#include "core/disk_cache.hpp"
#include "core/types.hpp"
#include "game/server_list.hpp"
#include "game/session.hpp"
#include "platform/wayland_window.hpp"
#include "render/capture.hpp"
#include "render/entity_renderer.hpp"
#include "render/frustum.hpp"
#include "render/gl_loader.hpp"
#include "render/hud_renderer.hpp"
#include "render/item_atlas.hpp"
#include "render/particle_renderer.hpp"
#include "render/textured_world.hpp"
#include "render/world_renderer.hpp"
#include "world/block_palette.hpp"
#include "world/chunk_mesher.hpp"
#include "world/chunk_world.hpp"

#include <linux/input-event-codes.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <thread>
#include <vector>

namespace {

volatile sig_atomic_t g_stop_requested = 0;

void handle_stop_signal(int) {
    g_stop_requested = 1;
}

constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;

struct UiSlotRect {
    int16_t window_slot = -1;
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
};

int evdev_digit_hotbar(uint32_t code) {
    if (code >= KEY_1 && code <= KEY_9) return static_cast<int>(code - KEY_1);
    return -1;
}

void build_inventory_layout(const ss::InventoryState& inv, uint32_t win_w, uint32_t win_h,
                            std::vector<UiSlotRect>& out,
                            float& panel_x, float& panel_y, float& panel_w, float& panel_h) {
    out.clear();
    constexpr float kSlot = 38.0f;
    constexpr float kGap = 4.0f;
    constexpr float kStep = kSlot + kGap;
    constexpr float kPad = 12.0f;
    constexpr float kHeaderH = 22.0f;

    const int container_rows = (inv.container_window_id != 0)
        ? std::max(1, (static_cast<int>(inv.container_slot_count) + 8) / 9)
        : 2;
    const float sec_gap = 10.0f;
    panel_w = kPad * 2.0f + 9.0f * kSlot + 8.0f * kGap;
    panel_h = kPad * 2.0f + kHeaderH +
              static_cast<float>(container_rows) * kStep + sec_gap +
              3.0f * kStep + sec_gap + kSlot;
    panel_x = std::floor((static_cast<float>(win_w) - panel_w) * 0.5f);
    panel_y = std::floor((static_cast<float>(win_h) - panel_h) * 0.5f);

    float y = panel_y + kPad + kHeaderH;
    const float x0 = panel_x + kPad;

    if (inv.container_window_id != 0) {
        const int cs = static_cast<int>(inv.container_slot_count);
        for (int i = 0; i < cs; ++i) {
            const int r = i / 9;
            const int c = i % 9;
            out.push_back({static_cast<int16_t>(i), x0 + c * kStep, y + r * kStep, kSlot, kSlot});
        }
        y += static_cast<float>(container_rows) * kStep + sec_gap;
        for (int r = 0; r < 3; ++r) {
            for (int c = 0; c < 9; ++c) {
                const int16_t slot = static_cast<int16_t>(cs + r * 9 + c);
                out.push_back({slot, x0 + c * kStep, y + r * kStep, kSlot, kSlot});
            }
        }
        y += 3.0f * kStep + sec_gap;
        for (int c = 0; c < 9; ++c) {
            out.push_back({static_cast<int16_t>(cs + 27 + c), x0 + c * kStep, y, kSlot, kSlot});
        }
    } else {
        // Armor (5..8) as 2x2 on left, 2x2 Craft (1..4) + Output (0) on right
        for (int a = 0; a < 4; ++a) {
            out.push_back({static_cast<int16_t>(5 + a), x0 + (a % 2) * kStep, y + (a / 2) * kStep, kSlot, kSlot});
        }
        out.push_back({1, x0 + 5 * kStep, y, kSlot, kSlot});
        out.push_back({2, x0 + 6 * kStep, y, kSlot, kSlot});
        out.push_back({3, x0 + 5 * kStep, y + kStep, kSlot, kSlot});
        out.push_back({4, x0 + 6 * kStep, y + kStep, kSlot, kSlot});
        out.push_back({0, x0 + 8 * kStep, y + 0.5f * kStep, kSlot, kSlot});
        y += 2.0f * kStep + sec_gap;
        for (int r = 0; r < 3; ++r) {
            for (int c = 0; c < 9; ++c) {
                out.push_back({static_cast<int16_t>(9 + r * 9 + c), x0 + c * kStep, y + r * kStep, kSlot, kSlot});
            }
        }
        y += 3.0f * kStep + sec_gap;
        for (int c = 0; c < 9; ++c) {
            out.push_back({static_cast<int16_t>(36 + c), x0 + c * kStep, y, kSlot, kSlot});
        }
    }
}

int16_t hit_test_slot(const std::vector<UiSlotRect>& rects, float mx, float my) {
    for (const UiSlotRect& r : rects) {
        if (mx >= r.x && mx <= r.x + r.w && my >= r.y && my <= r.y + r.h) {
            return r.window_slot;
        }
    }
    return -1;
}

uint32_t argb_to_abgr(uint32_t c) {
    return (c & 0xFF00FF00u) | ((c & 0xFFu) << 16) | ((c >> 16) & 0xFFu);
}

void draw_item_tile(
    ss::HudRenderer& hud, const ss::ItemTextureAtlas& atlas,
    float x, float y, float sz, const ss::ItemStack& st) {
    if (st.empty()) return;
    const ss::IconUV uv = atlas.lookup_named(st.id, st.damage, st.display_name);
    uint32_t tint = 0xFFFFFFFFu;
    if (uv.tint_fallback) {
        const ss::ItemMeta meta = ss::item_meta_for(st.id, st.damage);
        tint = argb_to_abgr((meta.rgba & 0x00FFFFFFu) | 0xFF000000u);
    }
    hud.push_textured_rect(x + 3.0f, y + 3.0f, sz - 6.0f, sz - 6.0f, uv.u0, uv.v0, uv.u1, uv.v1, tint);
    if (st.count > 1) {
        char cb[8];
        std::snprintf(cb, sizeof(cb), "%d", static_cast<int>(st.count));
        const float tx = x + sz - 3.0f - hud.text_width(cb);
        hud.push_text(tx, y + sz - 10.0f, 1.0f, 0xFFFFFFFFu, cb);
    }
}

void wrap_chat_lines(
    const std::deque<std::string>& log, size_t max_cols, size_t max_rows,
    std::vector<std::string>& out) {
    out.clear();
    if (max_cols < 8u || log.empty()) return;
    for (const std::string& line : log) {
        if (line.empty()) continue;
        size_t pos = 0;
        while (pos < line.size()) {
            const size_t rem = line.size() - pos;
            if (rem <= max_cols) {
                out.push_back(line.substr(pos));
                break;
            }
            size_t cut = max_cols;
            const size_t sp = line.rfind(' ', pos + max_cols);
            if (sp != std::string::npos && sp > pos + max_cols / 3u) {
                cut = sp - pos;
            }
            out.push_back(line.substr(pos, cut));
            pos += cut;
            while (pos < line.size() && line[pos] == ' ') ++pos;
        }
    }
    if (out.size() > max_rows) {
        out.erase(out.begin(), out.begin() + static_cast<ptrdiff_t>(out.size() - max_rows));
    }
}

const char* mc_cardinal_dir(float yaw_deg) {
    float y = std::fmod(yaw_deg, 360.0f);
    if (y < 0.0f) y += 360.0f;
    static constexpr const char* kDirs[8] = {"S", "SW", "W", "NW", "N", "NE", "E", "SE"};
    return kDirs[static_cast<int>((y + 22.5f) / 45.0f) & 7];
}

int armor_points_for_id(int16_t id) {
    switch (id) {
        case 298: case 301: case 305: case 317: return 1;
        case 300: case 302: case 306: case 309: case 314: return 2;
        case 299: case 313: case 310: case 316: return 3;
        case 304: return 4;
        case 303: case 308: case 315: return 5;
        case 307: case 312: return 6;
        case 311: return 8;
        default: return 0;
    }
}

int total_armor_points(const ss::InventoryState& inv) {
    int pts = 0;
    for (int s = 5; s <= 8; ++s) {
        pts += armor_points_for_id(inv.player_slots[static_cast<size_t>(s)].id);
    }
    return std::min(20, pts);
}

void draw_key_box(ss::HudRenderer& hud, float x, float y, float w, float h, bool down, std::string_view label) {
    hud.push_rect(x, y, w, h, down ? 0xDDFFFFFFu : 0x88141414u);
    const float tx = x + std::floor((w - hud.text_width(label)) * 0.5f);
    const float ty = y + std::floor((h - 8.0f) * 0.5f);
    hud.push_text(tx, ty, 1.0f, down ? 0xFF111111u : 0xFFEEEEEEu, label);
}

bool file_exists(const std::string& p) {
    if (p.empty()) return false;
    if (FILE* f = std::fopen(p.c_str(), "rb")) {
        std::fclose(f);
        return true;
    }
    return false;
}

std::string resolve_default_pack(const ss::Config& cfg) {
    if (!cfg.pack_path.empty()) return cfg.pack_path;
    const std::string f64 = ss::cache_dir_path() + "/packs/faithful_64.ss2pack";
    if (file_exists(f64)) return f64;
    return ss::cache_dir_path() + "/packs/pbr_jg_128.ss2pack";
}

bool is_emissive_item(int16_t id, ss::Vec3& out_col, float& out_rad, float& out_intensity) {
    switch (id) {
        case 50:  out_col = {1.00f, 0.72f, 0.34f}; out_rad = 11.5f; out_intensity = 1.65f; return true;  // torch
        case 89:  out_col = {1.00f, 0.86f, 0.50f}; out_rad = 12.5f; out_intensity = 1.75f; return true;  // glowstone
        case 91:  out_col = {1.00f, 0.74f, 0.30f}; out_rad = 11.5f; out_intensity = 1.60f; return true;  // jack o'lantern
        case 169: out_col = {0.58f, 0.94f, 1.00f}; out_rad = 12.0f; out_intensity = 1.65f; return true;  // sea lantern
        case 327: out_col = {1.00f, 0.42f, 0.14f}; out_rad = 13.0f; out_intensity = 1.90f; return true;  // lava bucket
        case 76:  out_col = {1.00f, 0.24f, 0.18f}; out_rad = 7.5f;  out_intensity = 1.25f; return true;  // redstone torch
        case 369: out_col = {1.00f, 0.68f, 0.20f}; out_rad = 9.0f;  out_intensity = 1.35f; return true;  // blaze rod
        default: return false;
    }
}

void collect_dyn_lights(
    const ss::Vec3& eye, int16_t self_held_id, const ss::EntityManager* em,
    double alpha, int32_t self_eid, bool enabled,
    ss::DynamicLight out_world[4], ss::EntityDynLight out_ent[4], int& out_count) {
    out_count = 0;
    if (!enabled) return;

    auto push_l = [&](const ss::Vec3& p, float rad, const ss::Vec3& col, float intensity) {
        if (out_count >= 4) return;
        out_world[out_count] = {p, rad, col, intensity};
        out_ent[out_count] = {p, rad, col, intensity};
        ++out_count;
    };

    ss::Vec3 hc{};
    float hr = 0.0f, hi = 0.0f;
    if (is_emissive_item(self_held_id, hc, hr, hi)) {
        push_l({eye.x, eye.y - 0.15f, eye.z}, hr, hc, hi);
    }
    if (!em) return;
    struct Cand { ss::Vec3 p; float r; ss::Vec3 c; float i; float d2; };
    const int cap = 4 - out_count;
    if (cap <= 0) return;
    Cand top[4]{};
    int n_top = 0;
    for (const auto& [eid, e] : em->entities) {
        if (eid == self_eid || e.dead) continue;
        ss::Vec3 lc{};
        float lr = 0.0f, li = 0.0f;
        const bool item_glow = (e.kind == ss::Entity::Kind::ITEM && is_emissive_item(e.dropped_item_id, lc, lr, li));
        const bool held_glow = (!item_glow && is_emissive_item(e.equipment_id[0], lc, lr, li));
        const bool fire_glow = (!item_glow && !held_glow && e.on_fire);
        if (item_glow || held_glow || fire_glow) {
            if (item_glow) lr *= 0.75f;
            else if (fire_glow) { lc = {1.00f, 0.50f, 0.16f}; lr = 8.5f; li = 1.15f; }
            const ss::Vec3 ep = e.interpolated_pos(alpha);
            const float hy = item_glow ? 0.35f : 1.25f;
            const float dx = ep.x - eye.x, dy = (ep.y + hy) - eye.y, dz = ep.z - eye.z;
            const float d2 = dx * dx + dy * dy + dz * dz;
            if (d2 <= 324.0f) {
                int ins = n_top;
                while (ins > 0 && d2 < top[ins - 1].d2) --ins;
                if (ins < cap) {
                    const int end = std::min(n_top, cap - 1);
                    for (int k = end; k > ins; --k) top[k] = top[k - 1];
                    top[ins] = {{ep.x, ep.y + hy, ep.z}, lr, lc, li, d2};
                    if (n_top < cap) ++n_top;
                }
            }
        }
    }
    for (int k = 0; k < n_top; ++k) {
        push_l(top[k].p, top[k].r, top[k].c, top[k].i);
    }
}

ss::Vec3 mc_look_right(float yaw_deg) {
    const ss::Vec3 fwd = ss::normalize(ss::mc_look_vector(yaw_deg, 0.0f));
    return ss::normalize(ss::cross(fwd, ss::Vec3{0.0f, 1.0f, 0.0f}));
}

void draw_chat_head(ss::HudRenderer& hud, float x, float y, std::string_view line) {
    if (line.size() < 4 || line[0] != '<') return;
    const size_t close = line.find('>');
    if (close == std::string_view::npos || close <= 1 || close > 18) return;
    uint32_t h = 2166136261u;
    for (size_t i = 1; i < close; ++i) {
        h ^= static_cast<uint8_t>(line[i]);
        h *= 16777619u;
    }
    const uint32_t skin = 0xFF000000u | ((80u + (h & 63u)) << 16) | ((130u + ((h >> 8) & 63u)) << 8) | (195u + ((h >> 16) & 50u));
    const uint32_t hair = 0xFF000000u | ((20u + ((h >> 4) & 127u)) << 16) | ((30u + ((h >> 12) & 127u)) << 8) | (40u + ((h >> 20) & 127u));
    hud.push_rect(x, y, 8.0f, 8.0f, skin);
    hud.push_rect(x, y, 8.0f, 2.5f, hair);
    hud.push_rect(x + 1.5f, y + 3.5f, 1.5f, 1.5f, 0xFF202020u);
    hud.push_rect(x + 5.0f, y + 3.5f, 1.5f, 1.5f, 0xFF202020u);
}

/// GuiIngame.renderTooltip/renderPlayerStats from 1.8.9: hotbar, experience, hearts, armor and food, `s` screen pixels per GUI pixel.
void draw_vanilla_hud(ss::HudRenderer& hud, const ss::ItemTextureAtlas& atlas, const ss::InventoryState& inv,
                      float health, int food, int xp_level, float xp_progress, int armor_points,
                      bool survival, uint32_t win_w, uint32_t win_h, uint32_t s, uint64_t tick) {
    using G = ss::GuiAssets;
    const float k = static_cast<float>(s);
    const float cx = std::floor(static_cast<float>(win_w) * 0.5f);
    const float bottom = static_cast<float>(win_h);
    const float left = cx - 91.0f * k, right = cx + 91.0f * k;

    hud.push_sprite(G::HOTBAR, left, bottom - 22.0f * k, s);
    hud.push_sprite(G::HOTBAR_SEL, cx + (static_cast<float>(inv.selected_hotbar) * 20.0f - 92.0f) * k, bottom - 23.0f * k, s);
    for (int i = 0; i < 9; ++i) {
        const ss::ItemStack& st = inv.player_slots[static_cast<size_t>(36 + i)];
        if (st.empty()) continue;
        // draw_item_tile insets the icon by 3 px, a vanilla icon is 16x16 GUI pixels
        draw_item_tile(hud, atlas, cx + (static_cast<float>(i) * 20.0f - 88.0f) * k - 3.0f, bottom - 19.0f * k - 3.0f, 16.0f * k + 6.0f, st);
    }
    if (!survival) return;

    hud.push_sprite(G::XP_BG, left, bottom - 29.0f * k, s);
    hud.push_sprite(G::XP_FILL, left, bottom - 29.0f * k, s, xp_progress);
    if (xp_level > 0) {
        char lvl[16];
        std::snprintf(lvl, sizeof(lvl), "%d", xp_level);
        const float lx = std::floor(cx - hud.text_width(lvl, k) * 0.5f), ly = bottom - 35.0f * k;
        constexpr float kOutline[4][2] = {{-1.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, -1.0f}, {0.0f, 1.0f}};
        for (const auto& o : kOutline) hud.push_text(lx + o[0] * k, ly + o[1] * k, k, 0xFF000000u, lvl);
        hud.push_text(lx, ly, k, 0xFF20FF80u, lvl);
    }

    auto half_units = [](float v) { return static_cast<int>(std::ceil(std::max(v, 0.0f))); };
    const int hp = half_units(std::min(health, 20.0f)), gold = std::min(half_units(health - 20.0f), 20);
    const float row = bottom - 39.0f * k;
    for (int i = 0; i < 10; ++i) {
        const float x = left + static_cast<float>(i) * 8.0f * k;
        // Nearly dead: hearts shake
        const float y = row + ((hp <= 4 && ((tick / 2u + static_cast<uint64_t>(i) * 7u) % 3u) == 0u) ? k : 0.0f);
        hud.push_sprite(G::HEART_BG, x, y, s);
        if (hp > i * 2 + 1) hud.push_sprite(G::HEART_FULL, x, y, s);
        else if (hp == i * 2 + 1) hud.push_sprite(G::HEART_HALF, x, y, s);

        const float fx = right - static_cast<float>(i) * 8.0f * k - 9.0f * k;
        hud.push_sprite(G::FOOD_BG, fx, row, s);
        if (food > i * 2 + 1) hud.push_sprite(G::FOOD_FULL, fx, row, s);
        else if (food == i * 2 + 1) hud.push_sprite(G::FOOD_HALF, fx, row, s);
    }
    float upper = row - 10.0f * k;
    for (int i = 0; i * 2 < gold; ++i) {
        const float x = left + static_cast<float>(i) * 8.0f * k;
        hud.push_sprite(G::HEART_BG, x, upper, s);
        hud.push_sprite(gold > i * 2 + 1 ? G::HEART_GOLD_FULL : G::HEART_GOLD_HALF, x, upper, s);
    }
    if (gold > 0) upper -= 10.0f * k;
    for (int i = 0; armor_points > 0 && i < 10; ++i) {
        const float x = left + static_cast<float>(i) * 8.0f * k;
        hud.push_sprite(armor_points > i * 2 + 1 ? G::ARMOR_FULL : armor_points == i * 2 + 1 ? G::ARMOR_HALF : G::ARMOR_EMPTY, x, upper, s);
    }
}

void draw_dynamic_crosshair(ss::HudRenderer& hud, uint32_t win_w, uint32_t win_h,
                            uint32_t rgba, float gap_extra = 0.0f) {
    const float cx = std::floor(static_cast<float>(win_w) * 0.5f);
    const float cy = std::floor(static_cast<float>(win_h) * 0.5f);
    const float gap = 3.0f + gap_extra;
    const float len = 5.0f;
    hud.push_rect(cx - gap - len, cy - 1.0f, len, 2.0f, rgba);
    hud.push_rect(cx + gap,       cy - 1.0f, len, 2.0f, rgba);
    hud.push_rect(cx - 1.0f, cy - gap - len, 2.0f, len, rgba);
    hud.push_rect(cx - 1.0f, cy + gap,       2.0f, len, rgba);
    hud.push_rect(cx - 1.0f, cy - 1.0f, 2.0f, 2.0f, rgba);
}

constexpr int kGfxMenuRows = 8;   // max visible rows per tab
constexpr int kGfxTabs = 4;
constexpr float kGfxTabBarH = 26.0f;
int g_gfx_tab = 0;
// Global option ids (stable): 0 Quality 1 Mood 2 Weather 3 Particles 4 Shadows 5 DynLights 6 Capes 7 Clouds 8 Fog
// 9 FXAA 10 Time 11 FPS pill 12 Season 13 PBR 14 Bloom 15 LowFire 16 Anim1.7 17 Bendy 18 FPBody 19 Keystrokes 20 ArmorHUD 21 Coords
const char* const kGfxTabNames[kGfxTabs] = {"Performance", "Lighting", "Animations", "Audio/UI"};
struct HudThemeColors {
    uint32_t panel_bg;
    uint32_t panel_border;
    uint32_t header_txt;
    uint32_t row_bg;
    uint32_t row_sel;
    uint32_t row_hov;
    uint32_t hotbar_bg;
};

HudThemeColors hud_theme_colors(const std::string& theme) {
    if (theme == "classic") {
        return {0xEE2B2B2Bu, 0xFFBBBBBBu, 0xFFFFFFFFu, 0xBB3A3A3Au, 0xEE585858u, 0xEE4C4C4Cu, 0xCC181818u};
    }
    if (theme == "minimal") {
        return {0xB00C1014u, 0x6688AACCu, 0xFFCCEEFFu, 0x66161C22u, 0xAA2A4666u, 0x8820344Bu, 0x660A0E12u};
    }
    return {0xEB101620u, 0xFF88CCFFu, 0xFF88DDFFu, 0xAA1B2230u, 0xEE2B4870u, 0xCC243854u, 0xAA101010u};
}

// 22 Skybox 23 HUDTheme 24 SmoothTerrain 25 Volume
const int kGfxTabRows[kGfxTabs][kGfxMenuRows] = {
    {0, 4, 9, 3, 14, 11, -1, -1},
    {1, 10, 5, 13, 8, 7, -1, -1},
    {2, 12, 6, 15, 16, 17, 18, -1},
    {25, 22, 23, 24, 19, 20, 21, -1},
};
int gfx_tab_count() {
    int n = 0;
    while (n < kGfxMenuRows && kGfxTabRows[g_gfx_tab][n] >= 0) ++n;
    return n;
}
int gfx_row_id(int idx) { return kGfxTabRows[g_gfx_tab][std::clamp(idx, 0, kGfxMenuRows - 1)]; }

ss::Vec3 season_tint_for(const std::string& season) {
    if (season == "spring") return {1.05f, 1.08f, 0.95f};
    if (season == "autumn") return {1.28f, 0.88f, 0.48f};
    if (season == "winter") return {0.82f, 0.90f, 1.08f};
    return {1.0f, 1.0f, 1.0f};
}

void cycle_gfx_option(ss::Config& cfg, int row, int dir, bool& combat_toggle, ss::SoundCueEngine* audio = nullptr) {
    static const char* kQuals[] = {"low", "balanced", "high", "ultra", "pvp"};
    static const char* kMoods[] = {"natural", "vibrant", "cinematic", "nostalgia", "horror", "trailer", "winter", "cozy"};
    static const char* kWeath[] = {"clear", "rain", "snow"};
    static const char* kParts[] = {"off", "minimal", "decreased", "all"};
    static const char* kSeasons[] = {"default", "spring", "summer", "autumn", "winter"};
    static const float kPbrSteps[] = {0.35f, 0.65f, 1.0f};
    static const float kTimes[] = {1800.0f, 6000.0f, 11400.0f, 18000.0f, 23000.0f};
    auto cycle_str = [&](std::string& s, const char* const* arr, int n) {
        int cur = 0;
        for (int i = 0; i < n; ++i) if (s == arr[i]) { cur = i; break; }
        cur = (cur + dir + n) % n;
        s = arr[cur];
    };
    (void)combat_toggle;
    switch (row) {
        case 0: cycle_str(cfg.quality, kQuals, 5); cfg.shadow_res = -1; break;
        case 1: cycle_str(cfg.mood, kMoods, 8); break;
        case 2: cycle_str(cfg.weather, kWeath, 3); break;
        case 3: cycle_str(cfg.particles, kParts, 4); break;
        case 4: cfg.shadows = !cfg.shadows; break;
        case 5: cfg.dynamic_lights = !cfg.dynamic_lights; break;
        case 6: cfg.capes = !cfg.capes; break;
        case 7: cfg.clouds = !cfg.clouds; break;
        case 8: cfg.fog = !cfg.fog; break;
        case 9: cfg.fxaa = !cfg.fxaa; break;
        case 10: {
            int cur = 0;
            float best = 1e9f;
            for (int i = 0; i < 5; ++i) {
                const float d = std::fabs(cfg.time_of_day - kTimes[i]);
                if (d < best) { best = d; cur = i; }
            }
            cfg.time_of_day = kTimes[(cur + dir + 5) % 5];
            break;
        }
        case 11: cfg.show_fps_corner = !cfg.show_fps_corner; break;
        case 12: cycle_str(cfg.season, kSeasons, 5); break;
        case 13: {
            int cur = 2;
            float best = 1e9f;
            for (int i = 0; i < 3; ++i) {
                const float d = std::fabs(cfg.pbr_strength - kPbrSteps[i]);
                if (d < best) { best = d; cur = i; }
            }
            cfg.pbr_strength = kPbrSteps[(cur + dir + 3) % 3];
            break;
        }
        case 14: cfg.bloom = !cfg.effective_bloom(); cfg.bloom_explicit = true; break;
        case 15: cfg.low_fire = !cfg.low_fire; break;
        case 16: cfg.anim_17 = !cfg.anim_17; break;
        case 17: cfg.bendy_limbs = !cfg.bendy_limbs; break;
        case 18: cfg.first_person_body = !cfg.first_person_body; break;
        case 19: cfg.show_keystrokes = !cfg.show_keystrokes; break;
        case 20: cfg.show_armor_hud = !cfg.show_armor_hud; break;
        case 21: cfg.show_coords = !cfg.show_coords; break;
        case 22: { static const char* kSkies[] = {"procedural", "sunset", "aurora", "nebula"}; cycle_str(cfg.skybox, kSkies, 4); break; }
        case 23: { static const char* kThemes[] = {"vanilla", "dark", "classic", "minimal"}; cycle_str(cfg.hud_theme, kThemes, 4); break; }
        case 24: cfg.smooth_terrain = !cfg.smooth_terrain; break;
        case 25: {
            const int nv = ((cfg.volume / 10) * 10 + dir * 10 + 110) % 110;
            cfg.volume = std::clamp(nv, 0, 100);
            if (audio) audio->set_master_volume(static_cast<float>(cfg.volume) * 0.01f);
            break;
        }
        default: break;
    }
}

void draw_graphics_menu(ss::HudRenderer& hud, uint32_t win_w, uint32_t win_h,
                        const ss::Config& cfg, int sel, float cur_x = -1.0f, float cur_y = -1.0f) {
    const HudThemeColors th = hud_theme_colors(cfg.hud_theme);
    const float mw = 400.0f;
    const float mh = 46.0f + kGfxTabBarH + static_cast<float>(kGfxMenuRows) * 24.0f;
    const float mx = std::floor((static_cast<float>(win_w) - mw) * 0.5f);
    const float my = std::floor((static_cast<float>(win_h) - mh) * 0.5f);
    hud.push_rect(mx - 2.0f, my - 2.0f, mw + 4.0f, mh + 4.0f, th.panel_border);
    hud.push_rect(mx, my, mw, mh, th.panel_bg);
    hud.push_text(mx + 14.0f, my + 12.0f, 1.0f, th.header_txt, "Graphics & Shaders (O/F9, PgUp/PgDn = tab)");

    const float tw = (mw - 20.0f) / static_cast<float>(kGfxTabs);
    for (int t = 0; t < kGfxTabs; ++t) {
        const bool act = (t == g_gfx_tab);
        const float tx = mx + 10.0f + static_cast<float>(t) * tw;
        const bool hov_t = (cur_x >= tx && cur_x < tx + tw && cur_y >= my + 32.0f && cur_y < my + 54.0f);
        hud.push_rect(tx + 1.0f, my + 32.0f, tw - 2.0f, 22.0f, act ? th.row_sel : (hov_t ? th.row_hov : th.row_bg));
        const float lw = hud.text_width(kGfxTabNames[t]);
        hud.push_text(tx + (tw - lw) * 0.5f, my + 39.0f, 1.0f, act ? 0xFFFFFFFFu : 0xFFAAAAAAu, kGfxTabNames[t]);
    }

    auto label_value = [&](int id, char* val, size_t n) -> const char* {
        switch (id) {
            case 0: std::snprintf(val, n, "%s", cfg.quality.c_str()); return "Quality";
            case 1: std::snprintf(val, n, "%s", cfg.mood.c_str()); return "Mood";
            case 2: std::snprintf(val, n, "%s", cfg.weather.c_str()); return "Weather";
            case 3: std::snprintf(val, n, "%s", cfg.particles.c_str()); return "Particles";
            case 4: std::snprintf(val, n, "%s (%d)", cfg.shadows ? "ON" : "OFF", cfg.effective_shadow_res()); return "Shadows";
            case 5: std::snprintf(val, n, "%s", cfg.dynamic_lights ? "ON" : "OFF"); return "Dyn Lights";
            case 6: std::snprintf(val, n, "%s", cfg.capes ? "ON" : "OFF"); return "3D Capes";
            case 7: std::snprintf(val, n, "%s", cfg.clouds ? "ON" : "OFF"); return "Clouds";
            case 8: std::snprintf(val, n, "%s", cfg.fog ? "ON" : "OFF"); return "Fog";
            case 9: std::snprintf(val, n, "%s", cfg.fxaa ? "ON" : "OFF"); return "FXAA";
            case 10: std::snprintf(val, n, "%.0f", cfg.time_of_day); return "Time";
            case 11: std::snprintf(val, n, "%s", cfg.show_fps_corner ? "ON" : "OFF"); return "FPS Pill";
            case 12: std::snprintf(val, n, "%s", cfg.season.c_str()); return "Season";
            case 13: std::snprintf(val, n, "%.2f", cfg.pbr_strength); return "PBR Str";
            case 14: std::snprintf(val, n, "%s", cfg.effective_bloom() ? "ON" : "OFF"); return "Bloom";
            case 15: std::snprintf(val, n, "%s", cfg.low_fire ? "ON" : "OFF"); return "Low Fire";
            case 16: std::snprintf(val, n, "%s", cfg.anim_17 ? "ON" : "OFF"); return "1.7 Anims";
            case 17: std::snprintf(val, n, "%s", cfg.bendy_limbs ? "ON" : "OFF"); return "Fresh Moves";
            case 18: std::snprintf(val, n, "%s", cfg.first_person_body ? "ON" : "OFF"); return "FP Body";
            case 19: std::snprintf(val, n, "%s", cfg.show_keystrokes ? "ON" : "OFF"); return "Keystrokes";
            case 20: std::snprintf(val, n, "%s", cfg.show_armor_hud ? "ON" : "OFF"); return "Armor HUD";
            case 21: std::snprintf(val, n, "%s", cfg.show_coords ? "ON" : "OFF"); return "Coords";
            case 22: std::snprintf(val, n, "%s", cfg.skybox.c_str()); return "Skybox";
            case 23: std::snprintf(val, n, "%s", cfg.hud_theme.c_str()); return "HUD Theme";
            case 24: std::snprintf(val, n, "%s", cfg.smooth_terrain ? "ON" : "OFF"); return "Smooth Terr";
            case 25: std::snprintf(val, n, "%d%%", cfg.volume); return "Volume";
            default: val[0] = 0; return "";
        }
    };
    const int n_rows = gfx_tab_count();
    for (int i = 0; i < n_rows; ++i) {
        const float ry = my + 36.0f + kGfxTabBarH + static_cast<float>(i) * 24.0f;
        const bool is_sel = (i == sel);
        char val[32]{};
        const char* lab = label_value(gfx_row_id(i), val, sizeof(val));
        const bool is_hov = (cur_x >= mx + 10.0f && cur_x <= mx + mw - 10.0f && cur_y >= ry && cur_y < ry + 20.0f);
        hud.push_rect(mx + 10.0f, ry, mw - 20.0f, 20.0f, is_sel ? th.row_sel : (is_hov ? th.row_hov : th.row_bg));
        hud.push_text(mx + 18.0f, ry + 6.0f, 1.0f, is_sel ? 0xFFFFFFFFu : 0xFFCCCCCCu, lab);
        const float vw = hud.text_width(val);
        hud.push_text(mx + mw - 18.0f - vw, ry + 6.0f, 1.0f, is_sel ? 0xFF88FF88u : 0xFFEEEEAAu, val);
    }
}

void draw_better_f3(ss::HudRenderer& hud, uint32_t win_w, const ss::Config& cfg,
                    double fps, double gpu_ms, uint32_t vis_sec, uint64_t quads,
                    uint32_t part_n, const ss::Vec3& eye, float yaw, float pitch,
                    const ss::ChunkWorld* world, float time_of_day, const std::string& weather,
                    const char* renderer_name) {
    char b[160];
    const float lx = 8.0f;
    float ly = 8.0f;
    auto line = [&](uint32_t col, const char* txt) {
        hud.push_rect(lx, ly, hud.text_width(txt) + 8.0f, 12.0f, 0x88000000u);
        hud.push_text(lx + 4.0f, ly + 2.0f, 1.0f, col, txt);
        ly += 13.0f;
    };
    std::snprintf(b, sizeof(b), "SlipperSteve2 | %.1f FPS | GPU %.2f ms", fps, gpu_ms);
    line(0xFF88FFAAu, b);
    std::snprintf(b, sizeof(b), "Sec:%u Q:%llu P:%u | RSS:%.1f MiB",
                  vis_sec, static_cast<unsigned long long>(quads), part_n,
                  static_cast<double>(ss::read_rss_kib()) / 1024.0);
    line(0xFFFFFFFFu, b);
    std::snprintf(b, sizeof(b), "XYZ %.2f / %.2f / %.2f (%s %.0f/%.0f)",
                  eye.x, eye.y, eye.z, mc_cardinal_dir(yaw), yaw, pitch);
    line(0xFF88DDFFu, b);
    if (world) {
        const int ix = static_cast<int>(std::floor(eye.x));
        const int iy = static_cast<int>(std::floor(eye.y));
        const int iz = static_cast<int>(std::floor(eye.z));
        std::snprintf(b, sizeof(b), "Chunk %d,%d | Sky:%u Blk:%u | Bio:%u",
                      ix >> 4, iz >> 4,
                      world->get_sky_light(ix, iy, iz),
                      world->get_block_light(ix, iy, iz),
                      world->get_biome(ix, iz));
        line(0xFFEEEE99u, b);
    }
    std::snprintf(b, sizeof(b), "Qual:%s Mood:%s Wx:%s T:%.0f Sh:%d",
                  cfg.quality.c_str(), cfg.mood.c_str(), weather.c_str(),
                  time_of_day, cfg.effective_shadow_res());
    line(0xFFFFCC88u, b);

    if (renderer_name && renderer_name[0]) {
        std::snprintf(b, sizeof(b), "%.44s", renderer_name);
        const float rw = hud.text_width(b) + 8.0f;
        hud.push_rect(static_cast<float>(win_w) - rw - 8.0f, 8.0f, rw, 12.0f, 0x88000000u);
        hud.push_text(static_cast<float>(win_w) - rw - 4.0f, 10.0f, 1.0f, 0xFFCCCCCCu, b);
    }
}

void save_f2_screenshot(uint32_t fbo, uint32_t w, uint32_t h, uint64_t frame_idx) {
    mkdir("captures", 0755);
    char path[96];
    std::snprintf(path, sizeof(path), "captures/ss2_f2_%llu.png",
                  static_cast<unsigned long long>(frame_idx));
    std::vector<uint8_t> buf(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
    ss::gl::glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
    ss::gl::glPixelStorei(GL_PACK_ALIGNMENT, 1);
    ss::gl::glFinish();
    ss::gl::glReadPixels(0, 0, static_cast<GLsizei>(w), static_cast<GLsizei>(h),
                         GL_RGBA, GL_UNSIGNED_BYTE, buf.data());
    if (ss::write_png_rgba(path, w, h, buf.data())) {
        std::printf("[F2] Saved screenshot -> %s\n", path);
    }
}

int run_showcase_mode(ss::WaylandWindow& window, ss::Config cfg, uint64_t t_launch_start) {
    const std::string pack_path = resolve_default_pack(cfg);

    ss::BlockPalette pal;
    pal.init_defaults(false);

    ss::TexturedWorldRenderer tworld;
    if (!tworld.init(window.width(), window.height(), pack_path, cfg.tex_compress, pal, cfg.effective_shadow_res())) {
        std::fprintf(stderr, "[showcase] Failed to initialize TexturedWorldRenderer with %s\n", pack_path.c_str());
        return 1;
    }

    const int eff_biome_blend = (cfg.quality == "pvp" || cfg.quality == "low") ? 0 : cfg.biome_blend;
    ss::TexturedMeshOptions mesh_opts{eff_biome_blend, cfg.better_snow, cfg.connected_textures, (cfg.quality != "low" && cfg.quality != "pvp"), cfg.smooth_terrain, (cfg.quality == "low" || cfg.quality == "pvp"), (cfg.opaque_ice || cfg.quality == "low" || cfg.quality == "pvp")};
    ss::ChunkWorld world;
    const uint64_t t_mesh0 = ss::now_ns();
    ss::build_scenic_showcase_world(world);
    tworld.upload_world_from_chunks(world, pal, mesh_opts);
    const double mesh_ms = static_cast<double>(ss::now_ns() - t_mesh0) * 1e-6;

    ss::ParticleRenderer particles;
    particles.init();
    particles.scan_world(world, {0.0f, 67.0f, 4.0f}, 42.0f);

    ss::EntityRenderer entity_renderer;
    const bool need_entity_gl = cfg.combat_stress || cfg.preset == "poses" || !window.is_headless();
    if (need_entity_gl) {
        if (!entity_renderer.init(cfg.pack_dir, cfg.jar_path)) {
            std::fprintf(stderr, "[showcase] Failed to init EntityRenderer\n");
            return 1;
        }
    }
    ss::ItemTextureAtlas item_atlas;
    item_atlas.load(cfg.pack_dir, cfg.jar_path);
    ss::EntityManager combat_em;
    bool combat_active = cfg.combat_stress || cfg.preset == "poses";
    const bool pose_sheet = cfg.preset == "poses";
    auto fill_entities = [&](float t) {
        if (pose_sheet) ss::populate_pose_sheet(combat_em);
        else ss::populate_combat_stress_entities(combat_em, t);
    };
    if (combat_active) fill_entities(0.0f);

    ss::HudRenderer hud;
    const bool can_draw_hud = !cfg.headless || cfg.show_f3 || cfg.show_hud_in_bench;
    if (can_draw_hud) {
        hud.init(cfg.pack_dir, cfg.jar_path);
    }
    // Entities can hold items even when the HUD is off, so the atlas always exists
    if (need_entity_gl && !can_draw_hud) hud.init(cfg.pack_dir, cfg.jar_path);
    if (need_entity_gl || can_draw_hud) hud.upload_item_atlas(item_atlas.pixels.data());
    if (need_entity_gl) entity_renderer.set_item_textures(&item_atlas, hud.atlas_tex(), tworld.albedo_arr());

    ss::SoundCueEngine audio;
    const bool showcase_audio_ready = !cfg.headless && audio.init(cfg.enable_audio);
    audio.set_master_volume(static_cast<float>(cfg.volume) * 0.01f);
    (void)showcase_audio_ready;

    const ss::CameraPreset preset = ss::get_showcase_preset(cfg.preset);
    const bool capture_mode = !cfg.screenshot_path.empty() || !cfg.record_path.empty();
    const bool free_roam = !window.is_headless() && !cfg.benchmark && !cfg.orbit && !capture_mode;

    ss::Vec3 roam_eye = cfg.has_camera ? ss::Vec3{cfg.cam_x, cfg.cam_y, cfg.cam_z} : preset.eye;
    float roam_yaw = cfg.has_camera ? cfg.cam_yaw : preset.yaw_deg;
    float roam_pitch = cfg.has_camera ? cfg.cam_pitch : preset.pitch_deg;
    float cam_vel_yaw = 0.0f, cam_vel_pitch = 0.0f;
    float zoom_blend = 0.0f;
    bool gfx_menu_open = false;
    int gfx_menu_sel = 0;
    bool show_f3 = cfg.show_f3;
    bool hide_hud = false;
    bool cinematic = cfg.cinematic_camera;
    double live_fps = 0.0;
    double live_gpu_ms = 0.0;
    uint64_t report_frames = 0;
    uint64_t t_last_report = ss::now_ns();
    const char* gl_renderer_str = reinterpret_cast<const char*>(ss::gl::glGetString(GL_RENDERER));

    if (free_roam) {
        window.request_auto_lock();
    }

    auto eval_pose = [&](double t_sec, ss::Vec3& out_eye, float& out_yaw, float& out_pitch) {
        if (free_roam) {
            out_eye = roam_eye;
            out_yaw = roam_yaw;
            out_pitch = roam_pitch;
            return;
        }
        if (cfg.has_camera) {
            out_eye = {cfg.cam_x, cfg.cam_y, cfg.cam_z};
            out_yaw = cfg.cam_yaw;
            out_pitch = cfg.cam_pitch;
            return;
        }
        if (cfg.orbit) {
            const double ang = t_sec * 0.52 + 0.78;
            out_eye = {
                preset.orbit_target.x + static_cast<float>(std::cos(ang)) * preset.orbit_radius,
                preset.orbit_target.y + preset.orbit_height + static_cast<float>(std::sin(t_sec * 0.4)) * 1.8f,
                preset.orbit_target.z + static_cast<float>(std::sin(ang)) * preset.orbit_radius,
            };
            const ss::Vec3 d = ss::normalize(preset.orbit_target - out_eye);
            out_yaw = std::atan2(-d.x, d.z) / kDegToRad;
            out_pitch = -std::asin(std::clamp(d.y, -0.999f, 0.999f)) / kDegToRad;
            return;
        }
        out_eye = preset.eye;
        out_yaw = preset.yaw_deg;
        out_pitch = preset.pitch_deg;
    };

    auto build_vp = [&](const ss::Vec3& eye, float yaw_deg, float pitch_deg, float fov_deg) -> ss::Mat4 {
        const float aspect = static_cast<float>(window.width()) /
                             static_cast<float>(std::max(1u, window.height()));
        const ss::Mat4 proj = ss::mat4_perspective_reversed_z(
            fov_deg * kDegToRad, aspect, 0.05f, 512.0f);
        const ss::Mat4 view = ss::mat4_look_mc(eye, yaw_deg, pitch_deg);
        return ss::mat4_mul(proj, view);
    };

    auto fill_frame_params = [&](ss::TexturedFrameParams& fp, const ss::Vec3& eye,
                                 const ss::Mat4& vp, float t_sec) {
        fp.eye = eye;
        fp.view_proj = vp;
        fp.time_sec = t_sec;
        fp.time_of_day = cfg.time_of_day;
        fp.render_dist_blocks = 128.0f;
        fp.fxaa = cfg.fxaa;
        fp.clouds_enabled = cfg.clouds;
        fp.fog_enabled = cfg.fog;
        fp.shadow_res = cfg.effective_shadow_res();
        fp.mood_id = cfg.effective_mood_id();
        fp.bloom_enabled = cfg.effective_bloom();
        fp.skybox_mode = cfg.effective_skybox_mode();
        fp.wetness = (cfg.weather == "rain") ? 0.85f : 0.0f;
        fp.snow_amount = (cfg.weather == "snow") ? 0.85f : 0.0f;
        fp.render_scale = cfg.effective_render_scale(window.width(), window.height());
        fp.fast_pvp = (cfg.quality == "pvp" || cfg.quality == "low");
        fp.occlusion_culling = cfg.occlusion_culling;
        fp.spherical_culling = cfg.spherical_culling;
        fp.rcas_sharpen = cfg.rcas_sharpen;
        fp.rcas_strength = cfg.rcas_strength;
        fp.pbr_maps = cfg.pbr_maps;
        fp.season_tint = season_tint_for(cfg.season);
        fp.pbr_strength = cfg.pbr_strength;
        fp.wind_x = (cfg.weather == "rain") ? 1.85f : 1.0f;
        fp.wind_z = (cfg.weather == "rain") ? 0.85f : 0.45f;
        fp.player_pos = eye;
        const int bx = static_cast<int>(std::floor(eye.x));
        const int by = static_cast<int>(std::floor(eye.y));
        const int bz = static_cast<int>(std::floor(eye.z));
        const int bid = world.get_block_state(bx, by, bz) >> 4;
        fp.underwater = (bid == 8 || bid == 9);
        fp.in_lava = (bid == 10 || bid == 11);
        fp.win_w = window.width();
        fp.win_h = window.height();
    };

    // Warmup frame
    ss::Vec3 eye{};
    float yaw_deg = 0.0f, pitch_deg = 0.0f;
    eval_pose(0.0, eye, yaw_deg, pitch_deg);
    ss::TexturedFrameParams fp{};
    fill_frame_params(fp, eye, build_vp(eye, yaw_deg, pitch_deg, cfg.fov_deg), 0.0f);
    ss::EntityDynLight edl[4]{};
    collect_dyn_lights(eye, -1, combat_active ? &combat_em : nullptr, 0.0, -1,
                       cfg.dynamic_lights, fp.dyn_lights, edl, fp.dyn_light_count);
    {
        const bool draw_ents = (combat_active && need_entity_gl);
        ss::Mat4 lvp{};
        if (draw_ents) {
            entity_renderer.prepare_entities(&tworld.last_frustum(), fp.eye, combat_em, 0.0, -1, 0,
                                             nullptr, &pal, false, 8, 0.0f, cfg.capes, cfg.bendy_limbs);
        }
        if (tworld.prepare_shadows(fp, draw_ents, lvp)) {
            entity_renderer.draw_shadow(lvp, 0);
            tworld.end_entity_shadow_pass();
        }
        ss::TexturedRenderStats st = tworld.begin_hdr_pass(fp);
        if (draw_ents) {
            const auto& wl = tworld.last_lighting();
            ss::EntityLightParams elp{wl.sun_dir, wl.sun_col, wl.sky_zen, wl.sky_hor, wl.ground_col, wl.fog_inv, wl.fog_bias};
            elp.shadows_active = wl.shadows_active;
            elp.shadow_tex = tworld.shadow_tex();
            elp.light_vp = wl.light_vp;
            for (int i = 0; i < fp.dyn_light_count; ++i) elp.dyn_lights[i] = edl[i];
            elp.dyn_light_count = fp.dyn_light_count;
            elp.capes_enabled = cfg.capes;
            elp.day_factor = wl.day_factor;
            entity_renderer.draw_prepared(fp.view_proj, fp.eye, 0, &elp);
            entity_renderer.draw_items(fp.view_proj, fp.eye, elp, 0.0f);
        }
        tworld.end_hdr_and_resolve(fp, st, window.target_fbo());
    }
    window.swap_buffers();
    const double launch_ms = static_cast<double>(ss::now_ns() - t_launch_start) * 1e-6;

    if (!cfg.json_output) {
        std::printf("Showcase | pack=%s (%ux%u, %u layers, %s) | preset=%s time=%.0f wx=%s mood=%s sh=%d combat=%d fxaa=%d headless=%d | %ux%u | mesh=%.2f ms launch=%.2f ms\n",
                    pack_path.c_str(), tworld.tile_res(), tworld.tile_res(), tworld.layer_count(),
                    tworld.tex_format_name().c_str(), cfg.preset.c_str(), cfg.time_of_day,
                    cfg.weather.c_str(), cfg.mood.c_str(), cfg.effective_shadow_res(),
                    combat_active ? 1 : 0, cfg.fxaa ? 1 : 0, window.is_headless() ? 1 : 0,
                    window.width(), window.height(), mesh_ms, launch_ms);
    }

    ss::ClipRecorder recorder;
    std::vector<uint8_t> capture_buf;
    const uint32_t max_record_frames = !cfg.record_path.empty()
        ? std::max(1u, static_cast<uint32_t>(std::llround(cfg.record_seconds * static_cast<double>(cfg.record_fps))))
        : 0u;
    int exit_code = 0;
    if (!cfg.record_path.empty()) {
        if (!recorder.start(cfg.record_path, window.width(), window.height(), cfg.record_fps)) {
            std::fprintf(stderr, "[capture] Failed to start ffmpeg recorder for %s\n", cfg.record_path.c_str());
            exit_code = 1;
        } else {
            std::printf("[capture] Recording %u frames (%ux%u @ %u fps) -> %s\n",
                        max_record_frames, window.width(), window.height(), cfg.record_fps, cfg.record_path.c_str());
        }
    }

    ss::BenchRecorder bench;
    if (cfg.benchmark || cfg.auto_quit_seconds > 0.0) {
        bench.reserve(100000);
    }

    std::vector<ss::KeyEvent> keys;
    std::vector<ss::MouseEvent> mevs;
    const uint64_t t_loop_start = ss::now_ns();
    const uint64_t warmup_ns = static_cast<uint64_t>(cfg.bench_warmup_seconds * 1e9);
    const uint64_t bench_ns = static_cast<uint64_t>(cfg.bench_seconds * 1e9);
    const uint64_t auto_quit_ns = static_cast<uint64_t>(cfg.auto_quit_seconds * 1e9);
    uint64_t t_prev_end = t_loop_start;
    uint64_t t_prev_start = t_loop_start;
    uint64_t frame_counter = 0;
    bool screenshot_saved = false;
    uint32_t last_draws = 0;
    uint32_t slot = 0;

    while (!window.should_close() && !g_stop_requested) {
        const uint64_t t_frame_start = ss::now_ns();
        const float dt_sec = static_cast<float>(std::clamp(static_cast<double>(t_frame_start - t_prev_start) * 1e-9, 0.0, 0.1));
        t_prev_start = t_frame_start;
        window.poll_events();

        if (free_roam) {
            window.consume_key_events(keys);
            window.consume_mouse_events(mevs);
            const int scroll = window.consume_scroll_steps();
            if (window.is_key_down(KEY_C) && !gfx_menu_open && scroll != 0) {
                cfg.zoom_factor = std::clamp(cfg.zoom_factor + static_cast<float>(scroll) * 0.5f, 1.5f, 12.0f);
            }
            for (const auto& ev : keys) {
                if (!ev.pressed) continue;
                if (ev.evdev_code == KEY_ESC) {
                    if (gfx_menu_open) { gfx_menu_open = false; window.set_ui_open(false); window.request_auto_lock(); }
                    else window.request_close();
                } else if (ev.evdev_code == KEY_O || ev.evdev_code == KEY_F9) {
                    gfx_menu_open = !gfx_menu_open;
                    window.set_ui_open(gfx_menu_open);
                    if (gfx_menu_open) window.unlock_pointer();
                    else window.request_auto_lock();
                    audio.play(ss::SoundCue::MenuClick);
                } else if (ev.evdev_code == KEY_F1) {
                    hide_hud = !hide_hud;
                } else if (ev.evdev_code == KEY_F3) {
                    show_f3 = !show_f3;
                } else if (ev.evdev_code == KEY_F8) {
                    cinematic = !cinematic;
                } else if (ev.evdev_code == KEY_F2) {
                    save_f2_screenshot(window.target_fbo(), window.width(), window.height(), frame_counter);
                } else if (ev.evdev_code == KEY_T && window.is_key_down(KEY_F3)) {
                    tworld.mark_shadow_dirty();
                    particles.scan_world(world, roam_eye, 42.0f);
                    std::printf("[F3+T] Refreshed shadows & particles\n");
                } else if (ev.evdev_code == KEY_T && !gfx_menu_open) {
                    cycle_gfx_option(cfg, 10, 1, combat_active);
                } else if (ev.evdev_code == KEY_R && !gfx_menu_open) {
                    cycle_gfx_option(cfg, 2, 1, combat_active);
                } else if (ev.evdev_code == KEY_V && !gfx_menu_open) {
                    combat_active = !combat_active;
                    if (combat_active) fill_entities(0.0f);
                    else combat_em.clear();
                } else if (gfx_menu_open) {
                    if (ev.evdev_code == KEY_PAGEDOWN || ev.evdev_code == KEY_PAGEUP) { g_gfx_tab = (g_gfx_tab + (ev.evdev_code == KEY_PAGEDOWN ? 1 : kGfxTabs - 1)) % kGfxTabs; gfx_menu_sel = 0; audio.play(ss::SoundCue::MenuClick); }
                    else if (ev.evdev_code == KEY_UP) { gfx_menu_sel = (gfx_menu_sel + gfx_tab_count() - 1) % gfx_tab_count(); audio.play(ss::SoundCue::MenuClick); }
                    else if (ev.evdev_code == KEY_DOWN) { gfx_menu_sel = (gfx_menu_sel + 1) % gfx_tab_count(); audio.play(ss::SoundCue::MenuClick); }
                    else if (ev.evdev_code == KEY_LEFT) { cycle_gfx_option(cfg, gfx_row_id(gfx_menu_sel), -1, combat_active, &audio); audio.play(ss::SoundCue::MenuClick); }
                    else if (ev.evdev_code == KEY_RIGHT || ev.evdev_code == KEY_ENTER) { cycle_gfx_option(cfg, gfx_row_id(gfx_menu_sel), 1, combat_active, &audio); audio.play(ss::SoundCue::MenuClick); }
                }
            }
            if (gfx_menu_open) {
                const float mw = 400.0f, mh = 46.0f + kGfxTabBarH + static_cast<float>(kGfxMenuRows) * 24.0f;
                const float mx = std::floor((static_cast<float>(window.width()) - mw) * 0.5f);
                const float my = std::floor((static_cast<float>(window.height()) - mh) * 0.5f);
                for (const auto& me : mevs) {
                    if (me.pressed && (me.button == BTN_LEFT || me.button == BTN_RIGHT) &&
                        me.x >= mx + 10.0f && me.x <= mx + mw - 10.0f) {
                        if (me.y >= my + 32.0f && me.y < my + 54.0f) {
                            g_gfx_tab = std::clamp(static_cast<int>((me.x - (mx + 10.0f)) / ((mw - 20.0f) / kGfxTabs)), 0, kGfxTabs - 1);
                            gfx_menu_sel = 0;
                            audio.play(ss::SoundCue::MenuClick);
                            continue;
                        }
                        const int row = static_cast<int>((me.y - (my + 36.0f + kGfxTabBarH)) / 24.0f);
                        if (row >= 0 && row < gfx_tab_count()) {
                            gfx_menu_sel = row;
                            cycle_gfx_option(cfg, gfx_row_id(row), me.button == BTN_RIGHT ? -1 : 1, combat_active, &audio);
                            audio.play(ss::SoundCue::MenuClick);
                        }
                    }
                }
                double dx = 0, dy = 0; window.consume_mouse_delta(dx, dy);
            } else {
                double dx = 0, dy = 0; window.consume_mouse_delta(dx, dy);
                const float z_scale = (window.is_key_down(KEY_C) ? (1.0f / cfg.zoom_factor) : 1.0f);
                if (cinematic) {
                    cam_vel_yaw = cam_vel_yaw * 0.90f + static_cast<float>(dx * 0.14 * z_scale) * 0.10f;
                    cam_vel_pitch = cam_vel_pitch * 0.90f + static_cast<float>(dy * 0.14 * z_scale) * 0.10f;
                    roam_yaw += cam_vel_yaw;
                    roam_pitch = std::clamp(roam_pitch + cam_vel_pitch, -89.0f, 89.0f);
                } else {
                    ss::apply_vanilla_mouse_delta(dx * z_scale, dy * z_scale, cfg.mouse_sensitivity, roam_yaw, roam_pitch);
                }
                const ss::Vec3 fwd = ss::normalize(ss::mc_look_vector(roam_yaw, roam_pitch));
                const ss::Vec3 right = mc_look_right(roam_yaw);
                ss::Vec3 mv{};
                if (window.is_key_down(KEY_W)) mv = mv + fwd;
                if (window.is_key_down(KEY_S)) mv = mv - fwd;
                if (window.is_key_down(KEY_D)) mv = mv + right;
                if (window.is_key_down(KEY_A)) mv = mv - right;
                if (window.is_key_down(KEY_SPACE)) mv.y += 1.0f;
                if (window.is_key_down(KEY_LEFTSHIFT)) mv.y -= 1.0f;
                const float speed = window.is_key_down(KEY_LEFTCTRL) ? 28.0f : 12.0f;
                if (ss::dot(mv, mv) > 1e-6f) roam_eye = roam_eye + ss::normalize(mv) * (speed * dt_sec);
            }
            const float target_z = (window.is_key_down(KEY_C) && !gfx_menu_open) ? 1.0f : 0.0f;
            zoom_blend += (target_z - zoom_blend) * std::clamp(dt_sec * 14.0f, 0.0f, 1.0f);
        }

        const uint64_t since_start = t_frame_start - t_loop_start;
        if (cfg.auto_quit_seconds > 0.0 && since_start >= auto_quit_ns) break;
        const bool shot_ready = cfg.screenshot_path.empty() || screenshot_saved;
        const bool rec_ready = cfg.record_path.empty() || !recorder.is_active();
        if (cfg.benchmark && since_start >= warmup_ns + bench_ns && shot_ready && rec_ready) break;

        const double t_sec = recorder.is_active()
            ? (static_cast<double>(recorder.frames_written()) / static_cast<double>(std::max(1u, cfg.record_fps)))
            : (static_cast<double>(since_start) * 1e-9);
        eval_pose(t_sec, eye, yaw_deg, pitch_deg);
        const float active_fov = cfg.fov_deg + (cfg.fov_deg / cfg.zoom_factor - cfg.fov_deg) * zoom_blend;
        fill_frame_params(fp, eye, build_vp(eye, yaw_deg, pitch_deg, active_fov), static_cast<float>(t_sec));
        tworld.set_target_fbo(window.target_fbo());
        tworld.wait_slot(slot % 3u);
        tworld.resize(window.width(), window.height());
        tworld.set_shadow_res(fp.shadow_res);

        if (combat_active) {
            fill_entities(static_cast<float>(t_sec));
        }
        collect_dyn_lights(eye, -1, combat_active ? &combat_em : nullptr, 0.0, -1,
                           cfg.dynamic_lights, fp.dyn_lights, edl, fp.dyn_light_count);

        const bool draw_ents = (combat_active && need_entity_gl);
        ss::Mat4 lvp{};
        if (draw_ents) {
            entity_renderer.prepare_entities(&tworld.last_frustum(), fp.eye, combat_em, 0.0, -1, slot % 3u,
                                             nullptr, &pal, false, 8, static_cast<float>(t_sec),
                                             cfg.capes, cfg.bendy_limbs);
        }
        if (tworld.prepare_shadows(fp, draw_ents, lvp)) {
            entity_renderer.draw_shadow(lvp, slot % 3u);
            tworld.end_entity_shadow_pass();
        }
        ss::TexturedRenderStats st = tworld.begin_hdr_pass(fp);
        const auto& wl = tworld.last_lighting();
        if (draw_ents) {
            ss::EntityLightParams elp{wl.sun_dir, wl.sun_col, wl.sky_zen, wl.sky_hor, wl.ground_col, wl.fog_inv, wl.fog_bias};
            elp.shadows_active = wl.shadows_active;
            elp.shadow_tex = tworld.shadow_tex();
            elp.light_vp = wl.light_vp;
            for (int i = 0; i < fp.dyn_light_count; ++i) elp.dyn_lights[i] = edl[i];
            elp.dyn_light_count = fp.dyn_light_count;
            elp.capes_enabled = cfg.capes;
            elp.day_factor = wl.day_factor;
            elp.direct_exp = tworld.direct_exposure();
            entity_renderer.draw_prepared(fp.view_proj, fp.eye, slot % 3u, &elp);
            entity_renderer.draw_items(fp.view_proj, fp.eye, elp, static_cast<float>(t_sec));
            ++st.draw_calls;
        }
        const ss::Vec3 cam_fwd = ss::normalize(ss::mc_look_vector(yaw_deg, pitch_deg));
        const ss::Vec3 cam_right = mc_look_right(yaw_deg);
        const ss::Vec3 cam_up = ss::normalize(ss::cross(cam_right, cam_fwd));
        particles.update_and_render(fp.view_proj, fp.eye, cam_right, cam_up, &world,
                                    cfg.weather, wl.day_factor, cfg.effective_particle_level(),
                                    dt_sec, static_cast<float>(t_sec), slot % 3u,
                                    fp.wind_x, fp.wind_z, fp.underwater, tworld.direct_exposure());
        if (particles.last_particle_count() > 0u) ++st.draw_calls;

        tworld.end_hdr_and_resolve(fp, st, window.target_fbo());
        tworld.mark_frame_complete(slot % 3u);

        if (can_draw_hud && ((!hide_hud && (show_f3 || cfg.show_fps_corner || cfg.show_hud_in_bench)) || gfx_menu_open)) {
            hud.begin_frame(slot % 3u);
            if (show_f3) {
                draw_better_f3(hud, window.width(), cfg, live_fps, live_gpu_ms,
                               st.visible_sections, tworld.total_quads(), particles.last_particle_count(),
                               eye, yaw_deg, pitch_deg, &world, cfg.time_of_day, cfg.weather, gl_renderer_str);
            } else if (cfg.show_fps_corner) {
                char fb[32];
                std::snprintf(fb, sizeof(fb), "%.0f FPS", live_fps);
                hud.push_rect(8.0f, 8.0f, hud.text_width(fb) + 10.0f, 14.0f, 0x99000000u);
                hud.push_text(13.0f, 11.0f, 1.0f, 0xFF88FFAAu, fb);
            }
            if (gfx_menu_open) {
                draw_graphics_menu(hud, window.width(), window.height(), cfg, gfx_menu_sel, window.cursor_x(), window.cursor_y());
                hud.push_cursor(window.cursor_x(), window.cursor_y());
            } else if (free_roam) {
                draw_dynamic_crosshair(hud, window.width(), window.height(), 0xCCFFFFFFu, 0.0f);
            }
            hud.end_and_draw(window.width(), window.height(), false);
        }

        if (st.gpu_elapsed_ns > 0) live_gpu_ms = static_cast<double>(st.gpu_elapsed_ns) * 1e-6;
        ++slot;
        last_draws = std::max(last_draws, st.draw_calls);

        ++frame_counter;
        const bool need_shot = !cfg.screenshot_path.empty() && !screenshot_saved &&
                               frame_counter >= cfg.screenshot_frame;
        const bool need_rec = recorder.is_active() && recorder.frames_written() < max_record_frames;
        if (need_shot || need_rec) {
            const uint32_t cw = window.width();
            const uint32_t ch = window.height();
            const size_t bytes = static_cast<size_t>(cw) * static_cast<size_t>(ch) * 4u;
            capture_buf.resize(bytes);
            ss::gl::glBindFramebuffer(GL_READ_FRAMEBUFFER, window.target_fbo());
            ss::gl::glPixelStorei(GL_PACK_ALIGNMENT, 1);
            ss::gl::glFinish();
            ss::gl::glReadPixels(0, 0, static_cast<GLsizei>(cw), static_cast<GLsizei>(ch),
                                 GL_RGBA, GL_UNSIGNED_BYTE, capture_buf.data());
            if (need_shot) {
                if (ss::write_png_rgba(cfg.screenshot_path, cw, ch, capture_buf.data())) {
                    std::printf("[capture] Saved screenshot %ux%u -> %s\n", cw, ch, cfg.screenshot_path.c_str());
                } else {
                    std::fprintf(stderr, "[capture] Failed to save screenshot -> %s\n", cfg.screenshot_path.c_str());
                    exit_code = 1;
                }
                screenshot_saved = true;
            }
            if (need_rec) {
                recorder.write_frame_rgba(capture_buf.data(), bytes);
                if (recorder.frames_written() >= max_record_frames) {
                    recorder.stop();
                    std::printf("[capture] Finished clip -> %s (%u frames)\n",
                                cfg.record_path.c_str(), max_record_frames);
                }
            }
        }

        const uint64_t t_before_swap = ss::now_ns();
        window.swap_buffers();
        const uint64_t t_frame_end = ss::now_ns();
        ++report_frames;
        if (t_frame_end - t_last_report >= 500000000ULL) {
            live_fps = static_cast<double>(report_frames) / (static_cast<double>(t_frame_end - t_last_report) * 1e-9);
            report_frames = 0;
            t_last_report = t_frame_end;
        }

        if (cfg.benchmark || cfg.auto_quit_seconds > 0.0) {
            if (since_start >= warmup_ns) {
                bench.record(t_frame_end - t_prev_end, st.cpu_submit_ns,
                             t_frame_end - t_before_swap, st.gpu_elapsed_ns,
                             st.visible_sections, t_before_swap - t_frame_start);
            }
        }
        t_prev_end = t_frame_end;

        if (capture_mode && !cfg.benchmark && cfg.auto_quit_seconds <= 0.0) {
            const bool shot_done = cfg.screenshot_path.empty() || screenshot_saved;
            const bool rec_done = cfg.record_path.empty() || !recorder.is_active();
            if (shot_done && rec_done) break;
        }
    }

    if (cfg.benchmark || cfg.auto_quit_seconds > 0.0) {
        const double actual_elapsed_s = static_cast<double>(
            std::max<int64_t>(1, static_cast<int64_t>(ss::now_ns() - t_loop_start - warmup_ns))) * 1e-9;
        const double rss_mib = static_cast<double>(ss::read_rss_kib()) / 1024.0;
        const ss::BenchStats stats = bench.finalize(
            actual_elapsed_s, launch_ms, rss_mib, last_draws, tworld.total_quads(), mesh_ms);
        ss::BenchRecorder::print_summary(stats, cfg.json_output);
    }

    if (can_draw_hud) hud.destroy();
    if (need_entity_gl) entity_renderer.destroy();
    particles.destroy();
    tworld.destroy();
    return exit_code;
}

}  // namespace

int main(int argc, char** argv) {
    const uint64_t t_launch_start = ss::now_ns();
#ifdef PR_SET_TIMERSLACK
    prctl(PR_SET_TIMERSLACK, 1L, 0L, 0L, 0L);
#endif
    setpriority(PRIO_PROCESS, 0, -5);

    ss::Config cfg;
    const ss::CliParseStatus cli_st = ss::parse_cli(argc, argv, cfg);
    if (cli_st == ss::CliParseStatus::Help) {
        return 0;
    }
    if (cli_st == ss::CliParseStatus::Error) {
        return 1;
    }
    if (cfg.output_mode.list_only) {
        return ss::WaylandWindow::list_output_modes() ? 0 : 1;
    }
    std::signal(SIGINT, handle_stop_signal);
    std::signal(SIGTERM, handle_stop_signal);

    const bool streaming_mode = (!cfg.connect_host.empty() || cfg.start_menu);
    const bool offline_bench = cfg.benchmark && !streaming_mode;
    bool online_mode = !cfg.connect_host.empty() && !cfg.start_menu;
    ss::GameSession session;
    struct SessionStopGuard {
        ss::GameSession& s;
        ~SessionStopGuard() { s.stop(); }
    } session_guard{session};
    if (online_mode) {
        session.start(cfg);
    }
    ss::ArenaBuildResult arena;
    ss::BlockPalette palette;
    ss::ItemTextureAtlas item_atlas;
    if (streaming_mode) {
        palette.load_from_local_packs(cfg.pack_dir, cfg.jar_path, cfg.remove_ground_foliage);
        item_atlas.load(cfg.pack_dir, cfg.jar_path);
    } else {
        arena = ss::build_pvp_arena(cfg.render_distance);
        item_atlas.init_fallbacks();
    }

    std::vector<ss::ServerEntry> servers;
    const bool servers_dat_ok = ss::load_servers_dat(cfg.servers_dat_path, servers);
    const size_t servers_dat_count = servers.size();
    if (servers.empty()) {
        servers.push_back({"Local Mock 1.8.9", "127.0.0.1", 25565});
    }
    int initial_switcher_sel = 0;
    if (cfg.start_menu && !cfg.connect_host.empty()) {
        bool found_entry = false;
        for (size_t si = 0; si < servers.size(); ++si) {
            if (servers[si].host == cfg.connect_host && servers[si].port == cfg.connect_port) {
                initial_switcher_sel = static_cast<int>(si);
                found_entry = true;
                break;
            }
        }
        if (!found_entry) {
            servers.insert(servers.begin(), ss::ServerEntry{cfg.connect_host, cfg.connect_host, cfg.connect_port});
            initial_switcher_sel = 0;
        }
    }

    std::atomic<bool> dns_prewarm_stop{false};
    std::thread dns_prewarm_thread;
    struct DnsPrewarmGuard {
        std::atomic<bool>& stop;
        std::thread& th;
        ~DnsPrewarmGuard() {
            stop.store(true, std::memory_order_release);
            if (th.joinable()) th.join();
        }
    } dns_prewarm_guard{dns_prewarm_stop, dns_prewarm_thread};
    if (cfg.start_menu && !servers.empty()) {
        std::vector<std::string> hosts;
        hosts.reserve(servers.size());
        for (const auto& se : servers) hosts.push_back(se.host);
        dns_prewarm_thread = std::thread([hosts = std::move(hosts), &dns_prewarm_stop]() {
            ss::NetClient::prewarm_dns(hosts, dns_prewarm_stop);
        });
    }

    ss::WaylandWindow window;
    if (!window.create(cfg)) {
        return 1;
    }
    if (!ss::gl::load_all()) {
        return 1;
    }
    if (!window.init_headless_fbo()) {
        return 1;
    }

    if (cfg.showcase) {
        if (cfg.log_gl_caps || !cfg.json_output) {
            GLint max_tex = 0, max_layers = 0, max_units = 0, num_exts = 0;
            GLfloat max_aniso = 0.0f;
            ss::gl::glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_tex);
            ss::gl::glGetIntegerv(GL_MAX_ARRAY_TEXTURE_LAYERS, &max_layers);
            ss::gl::glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &max_units);
            ss::gl::glGetIntegerv(GL_NUM_EXTENSIONS, &num_exts);
            ss::gl::glGetFloatv(0x84FF, &max_aniso);
            bool has_bc7 = false, has_s3tc = false, has_rgtc = false;
            for (GLint i = 0; i < num_exts; ++i) {
                const char* ex = reinterpret_cast<const char*>(ss::gl::glGetStringi(GL_EXTENSIONS, static_cast<GLuint>(i)));
                if (!ex) continue;
                if (std::strcmp(ex, "GL_ARB_texture_compression_bptc") == 0) has_bc7 = true;
                if (std::strcmp(ex, "GL_EXT_texture_compression_s3tc") == 0) has_s3tc = true;
                if (std::strcmp(ex, "GL_ARB_texture_compression_rgtc") == 0) has_rgtc = true;
            }
            const char* rname = reinterpret_cast<const char*>(ss::gl::glGetString(GL_RENDERER));
            std::printf("[GL caps] %s | max_tex=%d layers=%d units=%d aniso=%.1f BC7=%d S3TC=%d RGTC=%d\n",
                        rname ? rname : "?", max_tex, max_layers, max_units, max_aniso,
                        has_bc7 ? 1 : 0, has_s3tc ? 1 : 0, has_rgtc ? 1 : 0);
        }
        const int rc = run_showcase_mode(window, cfg, t_launch_start);
        window.destroy();
        return rc;
    }

    const std::string active_pack_path = resolve_default_pack(cfg);
    const bool use_textured_world = streaming_mode && !cfg.legacy_flat && file_exists(active_pack_path);
    const uint32_t max_sections = streaming_mode
        ? 16384u
        : std::max<uint32_t>(64u, static_cast<uint32_t>(arena.sections.size()) + 64u);
    const float fbo_scale = window.viewport_scaling_active() ? 1.0f : cfg.render_scale;
    ss::WorldRenderer renderer;
    ss::TexturedWorldRenderer tworld;
    ss::ParticleRenderer particles;
    if (use_textured_world) {
        if (!tworld.init_streaming(window.width(), window.height(), active_pack_path,
                                   cfg.tex_compress, palette, cfg.effective_shadow_res())) {
            std::fprintf(stderr, "[online] Failed to init TexturedWorldRenderer (%s), falling back to flat\n",
                         active_pack_path.c_str());
            return 1;
        }
        particles.init();
    } else {
        if (!renderer.init(window.width(), window.height(), fbo_scale, max_sections,
                           streaming_mode, cfg.effective_max_in_flight())) {
            return 1;
        }
    }

    ss::HudRenderer hud;
    if (!hud.init(cfg.pack_dir, cfg.jar_path)) {
        return 1;
    }
    hud.upload_item_atlas(item_atlas.pixels.data());

    ss::EntityRenderer entity_renderer;
    if (streaming_mode && !entity_renderer.init(cfg.pack_dir, cfg.jar_path)) {
        return 1;
    }
    if (streaming_mode) {
        entity_renderer.set_item_textures(&item_atlas, hud.atlas_tex(), use_textured_world ? tworld.albedo_arr() : 0u);
        tworld.upload_destroy_stages(hud.gui().destroy_stages, hud.gui().destroy_res);
    }

    ss::SoundCueEngine audio;
    const bool audio_ready = !offline_bench && audio.init(cfg.enable_audio);
    audio.set_master_volume(static_cast<float>(cfg.volume) * 0.01f);

    uint64_t static_quads = arena.quads.size();
    if (!streaming_mode) {
        renderer.upload_static_world(arena.quads, arena.sections);
        std::vector<ss::PackedQuad>().swap(arena.quads);
        std::vector<ss::SectionMeshInfo>().swap(arena.sections);
    }

    const char* gl_vendor = reinterpret_cast<const char*>(ss::gl::glGetString(GL_VENDOR));
    const char* gl_renderer = reinterpret_cast<const char*>(ss::gl::glGetString(GL_RENDERER));
    const char* gl_version = reinterpret_cast<const char*>(ss::gl::glGetString(GL_VERSION));

    auto log_gl_caps = [&]() {
        GLint max_tex = 0, max_layers = 0, max_units = 0, num_exts = 0;
        GLfloat max_aniso = 0.0f;
        ss::gl::glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_tex);
        ss::gl::glGetIntegerv(GL_MAX_ARRAY_TEXTURE_LAYERS, &max_layers);
        ss::gl::glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &max_units);
        ss::gl::glGetIntegerv(GL_NUM_EXTENSIONS, &num_exts);
        ss::gl::glGetFloatv(0x84FF /* GL_MAX_TEXTURE_MAX_ANISOTROPY */, &max_aniso);
        bool has_bc7 = false, has_s3tc = false, has_rgtc = false, has_aniso = false;
        for (GLint i = 0; i < num_exts; ++i) {
            const char* ex = reinterpret_cast<const char*>(ss::gl::glGetStringi(GL_EXTENSIONS, static_cast<GLuint>(i)));
            if (!ex) continue;
            if (std::strcmp(ex, "GL_ARB_texture_compression_bptc") == 0) has_bc7 = true;
            if (std::strcmp(ex, "GL_EXT_texture_compression_s3tc") == 0) has_s3tc = true;
            if (std::strcmp(ex, "GL_ARB_texture_compression_rgtc") == 0) has_rgtc = true;
            if (std::strcmp(ex, "GL_ARB_texture_filter_anisotropic") == 0 ||
                std::strcmp(ex, "GL_EXT_texture_filter_anisotropic") == 0) has_aniso = true;
        }
        std::printf("[GL caps] max_tex=%d max_layers=%d units=%d aniso=%.1f(%d) BC7=%d S3TC=%d RGTC=%d\n",
                    max_tex, max_layers, max_units, max_aniso, has_aniso ? 1 : 0,
                    has_bc7 ? 1 : 0, has_s3tc ? 1 : 0, has_rgtc ? 1 : 0);
    };
    if (cfg.log_gl_caps || !cfg.json_output) {
        log_gl_caps();
    }

    auto build_view_proj = [&](const ss::Vec3& eye, float yaw_deg, float pitch_deg) -> ss::Mat4 {
        const float aspect = static_cast<float>(window.width()) /
                             static_cast<float>(std::max(1u, window.height()));
        const ss::Mat4 proj = ss::mat4_perspective_reversed_z(
            cfg.fov_deg * kDegToRad, aspect, 0.05f, 2048.0f);
        const ss::Mat4 view = ss::mat4_look_mc(eye, yaw_deg, pitch_deg);
        return ss::mat4_mul(proj, view);
    };

    auto eval_bench_camera = [&](double t_sec, ss::Vec3& eye, float& yaw_deg, float& pitch_deg) {
        const double ang = t_sec * 0.65;
        const float radius = 42.0f + 8.0f * static_cast<float>(std::sin(t_sec * 0.9));
        eye = {
            static_cast<float>(std::cos(ang)) * radius,
            73.5f + 5.0f * static_cast<float>(std::sin(t_sec * 1.1)),
            static_cast<float>(std::sin(ang)) * radius,
        };
        const ss::Vec3 dir = ss::normalize(ss::Vec3{-eye.x, 66.0f - eye.y, -eye.z});
        yaw_deg = std::atan2(-dir.x, dir.z) / kDegToRad;
        pitch_deg = -std::asin(std::clamp(dir.y, -0.999f, 0.999f)) / kDegToRad;
    };

    ss::ChunkWorld world;
    ss::ChunkMesherPool mesher;
    ss::TexturedMesherPool tmesher;
    std::vector<ss::ChunkWorld::DirtySnapshot> dirty_snaps;
    std::vector<ss::ChunkWorld::DirtyTexturedSnapshot> dirty_tex_snaps;
    std::vector<ss::CompletedMesh> done_meshes;
    std::vector<ss::CompletedTexturedMesh> done_tex_meshes;
    bool switcher_open = cfg.start_menu;
    int switcher_sel = initial_switcher_sel;
    bool prev_spawned = false;
    uint64_t prev_join_count = 0;
    uint64_t prev_respawn_count = 0;
    uint8_t prev_container_wid = 0;
    bool prev_suppress_world_input = switcher_open;

    if (streaming_mode) {
        if (use_textured_world) {
            tmesher.start(&palette, 2);
        } else {
            mesher.start(&palette, 2);
        }
        session.set_world_callbacks(
            [&]() {
                if (use_textured_world) {
                    tmesher.clear_queues();
                    tworld.clear_sections();
                    particles.clear_emitters();
                } else {
                    mesher.clear_queues();
                    renderer.clear_sections();
                }
                world.clear();
            },
            [&](int32_t id, const uint8_t* data, size_t size) {
                world.handle_packet(id, data, size);
            });
        if (online_mode) {
            session.drain_rx_only(ss::now_ns(), cfg);
        }
    }

    auto connect_to_server = [&](const std::string& host, uint16_t port) {
        cfg.connect_host = host;
        cfg.connect_port = port;
        online_mode = true;
        switcher_open = false;
        prev_spawned = false;
        window.set_ui_open(false);
        window.set_chat_open(false);
        window.request_auto_lock();
        if (use_textured_world) {
            tmesher.clear_queues();
            tworld.clear_sections();
            particles.clear_emitters();
        } else {
            mesher.clear_queues();
            renderer.clear_sections();
        }
        world.clear();
        session.start(cfg);
        std::printf("[menu] Switching server -> %s:%u\n", host.c_str(), port);
    };

    ss::Vec3 eye{0.0f, 70.0f, -28.0f};
    float yaw_deg = 0.0f;
    float pitch_deg = 10.0f;
    if (cfg.has_camera) {
        eye = {cfg.cam_x, cfg.cam_y, cfg.cam_z};
        yaw_deg = cfg.cam_yaw;
        pitch_deg = cfg.cam_pitch;
    } else if (offline_bench || cfg.orbit) {
        eval_bench_camera(0.0, eye, yaw_deg, pitch_deg);
    }

    if (use_textured_world) {
        ss::TexturedFrameParams wfp{};
        wfp.eye = eye;
        wfp.view_proj = build_view_proj(eye, yaw_deg, pitch_deg);
        wfp.time_of_day = cfg.time_of_day;
        wfp.fxaa = cfg.fxaa;
        wfp.clouds_enabled = cfg.clouds;
        wfp.fog_enabled = cfg.fog;
        wfp.shadow_res = cfg.effective_shadow_res();
        wfp.mood_id = cfg.effective_mood_id();
        wfp.bloom_enabled = cfg.effective_bloom();
        wfp.skybox_mode = cfg.effective_skybox_mode();
        wfp.win_w = window.width();
        wfp.win_h = window.height();
        ss::TexturedRenderStats wst = tworld.begin_hdr_pass(wfp);
        tworld.end_hdr_and_resolve(wfp, wst, window.target_fbo());
    } else {
        // Skinned entities do not report the tiles they cover, so sky pixels can only be reused without them
        renderer.set_sky_reuse(cfg.sky_reuse && offline_bench);
        renderer.set_verify_sky(cfg.verify_sky);
        renderer.render_frame(eye, build_view_proj(eye, yaw_deg, pitch_deg), cfg.occlusion_culling);
    }
    window.swap_buffers();
    const double launch_ms = static_cast<double>(ss::now_ns() - t_launch_start) * 1e-6;

    if (!cfg.json_output) {
        std::printf(
            "SlipperSteve2 | user=%s | %ux%u (scale=%.2f) | fullscreen=%d vsync=%d tearing=%d (active=%d) occ=%d | servers_dat=%zu audio=%d\n"
            "GL: %s | %s | %s\n",
            cfg.username.c_str(), window.width(), window.height(), cfg.render_scale,
            cfg.fullscreen ? 1 : 0, cfg.vsync ? 1 : 0, cfg.tearing ? 1 : 0,
            window.is_tearing_active() ? 1 : 0, cfg.occlusion_culling ? 1 : 0, servers_dat_count, audio_ready ? 1 : 0,
            gl_vendor ? gl_vendor : "?", gl_renderer ? gl_renderer : "?", gl_version ? gl_version : "?");
        if (online_mode) {
            std::printf("Connecting to %s:%u | pack_textures=%u item_icons=%u | launch=%.2f ms\n",
                        cfg.connect_host.c_str(), cfg.connect_port,
                        palette.loaded_pack_textures, item_atlas.loaded_pack_icons, launch_ms);
        } else if (streaming_mode) {
            std::printf("Server Switcher ready (%zu entries) | pack_textures=%u item_icons=%u | launch=%.2f ms\n",
                        servers.size(), palette.loaded_pack_textures, item_atlas.loaded_pack_icons, launch_ms);
        } else {
            std::printf(
                "World: chunks=%d (%u non-empty sections, %llu greedy quads, meshed in %.2f ms) | launch=%.2f ms\n",
                cfg.render_distance, renderer.total_sections(),
                static_cast<unsigned long long>(static_quads), arena.mesh_time_ms, launch_ms);
        }
    }

    ss::BenchRecorder bench;
    if (cfg.benchmark || cfg.auto_quit_seconds > 0.0) {
        bench.reserve(250000);
    }

    const uint64_t t_loop_start = ss::now_ns();
    const uint64_t warmup_ns = static_cast<uint64_t>(cfg.bench_warmup_seconds * 1e9);
    const uint64_t bench_ns = static_cast<uint64_t>(cfg.bench_seconds * 1e9);
    const uint64_t auto_quit_ns = static_cast<uint64_t>(cfg.auto_quit_seconds * 1e9);

    uint64_t t_prev = t_loop_start;
    uint64_t t_last_report = t_loop_start;
    uint64_t report_frames = 0;
    double live_fps = 0.0;

    char cached_info_line[256]{};
    float cached_info_w = 0.0f;
    int cached_fps_i = -1;
    int cached_gpu_c = -1;
    uint32_t cached_vis = UINT32_MAX;
    int32_t cached_ping = -999999;
    int cached_lmb_cps = -1;
    int cached_rmb_cps = -1;
    size_t cached_chunks = static_cast<size_t>(-1);
    uint64_t cached_quads = UINT64_MAX;
    bool cached_online = false;
    bool cached_pvp_hud = false;
    std::string cached_status_text;
    double live_gpu_ms = 0.0;
    uint32_t last_draw_calls = 0;
    std::vector<ss::KeyEvent> key_events;
    std::vector<ss::MouseEvent> mouse_events;
    std::vector<UiSlotRect> ui_slots;
    std::vector<std::string> wrapped_chat;
    uint64_t cached_chat_ver = 0;
    size_t cached_chat_cols = 0;
    std::string cached_sb_title;
    std::vector<ss::SidebarLine> cached_sb_lines;
    uint64_t cached_sb_ver = 0;
    int32_t cached_tab_ping = -1;
    uint64_t cached_tab_ver = 0;
    int exit_code = 0;

    const bool capture_mode = !cfg.screenshot_path.empty() || !cfg.record_path.empty();
    const bool allow_dynamic_fps =
        cfg.dynamic_fps && !cfg.benchmark && !capture_mode && cfg.auto_quit_seconds <= 0.0 &&
        cfg.auto_walk_seconds <= 0.0 && !cfg.auto_menu_test && !cfg.auto_combat_test;

    uint32_t frame_counter = 0;
    bool screenshot_saved = false;
    ss::ClipRecorder recorder;
    std::vector<uint8_t> capture_buf;
    const uint32_t max_record_frames = !cfg.record_path.empty()
        ? std::max(1u, static_cast<uint32_t>(std::llround(cfg.record_seconds * static_cast<double>(cfg.record_fps))))
        : 0u;
    if (!cfg.record_path.empty()) {
        if (!recorder.start(cfg.record_path, window.width(), window.height(), cfg.record_fps)) {
            std::fprintf(stderr, "[capture] Failed to start ffmpeg recorder for %s\n", cfg.record_path.c_str());
            exit_code = 1;
        } else {
            std::printf("[capture] Recording %u frames (%ux%u @ %u fps) -> %s\n",
                        max_record_frames, window.width(), window.height(), cfg.record_fps, cfg.record_path.c_str());
        }
    }

    bool toggle_sprint = cfg.always_sprint;
    bool scoreboard_visible = cfg.show_scoreboard;
    bool gfx_menu_open = false;
    int gfx_menu_sel = 0;
    bool show_f3 = cfg.show_f3;
    bool hide_hud = false;
    bool photo_mode = false;       // CAM-05: F4 freezes animation time + hides HUD
    float photo_t_sec = 0.0f, last_t_anim_sec = 0.0f;
    bool cinematic = cfg.cinematic_camera;
    float zoom_blend = 0.0f;
    float cin_yaw_vel = 0.0f, cin_pitch_vel = 0.0f;
    float walk_bob_phase = 0.0f;
    float step_dist_accum = 0.0f;
    double prev_step_x = 0.0, prev_step_z = 0.0;
    bool has_prev_step = false;
    float swing_anim = 0.0f;
    float equip_progress = 0.0f;
    int prev_held_slot = -1;
    int16_t prev_held_id = -1;
    float sway_yaw = 0.0f, sway_pitch = 0.0f;
    int camera_mode = (cfg.debug_hand_pose == "f5") ? 1 : 0;  // 0=1st, 1=3rd-back, 2=3rd-front
    uint64_t last_particle_scan_ns = 0;
    ss::Vec3 last_particle_scan_pos{0.0f, -1000.0f, 0.0f};
    uint64_t last_particle_scan_edit = UINT64_MAX;
    uint64_t t_online_ready_ns = 0;
    uint64_t online_ready_frames = 0;
    ss::TexturedMeshData tmd_scratch;
    ss::PlayerInput live_input{};
    double mouse_rem_x = 0.0;
    double mouse_rem_y = 0.0;
    uint64_t hit_flash_until_ns = 0;
    uint64_t hurt_flash_until_ns = 0;
    uint64_t auto_walk_start_ns = 0;
    const uint64_t auto_walk_ns = static_cast<uint64_t>(cfg.auto_walk_seconds * 1e9);
    int auto_menu_stage = 0;
    int auto_combat_stage = 0;
    uint64_t t_prev_frame_end = t_loop_start;
    uint64_t ewma_work_ns = 1500000ULL;
    ss::RaycastResult cached_hover_hit{};
    uint64_t last_hover_ns = 0;
    uint64_t last_hover_edit_ver = UINT64_MAX;
    uint64_t last_hover_tick = UINT64_MAX;
    float last_hover_yaw = 1e9f;
    float last_hover_pitch = 1e9f;
    uint32_t online_slot = 0;
    uint32_t last_vis_sections = 0;
    uint64_t last_quads_drawn = 0, last_quads_hidden = 0;
    float adaptive_scale = cfg.effective_render_scale(window.width(), window.height());
    double ewma_gpu_ms = 8.0;
    int adapt_slow_frames = 0;
    int adapt_fast_frames = 0;
    float smooth_eye_offset = 0.0f;
    bool prev_on_ground = true;
    double prev_motion_y = 0.0;
    bool prev_in_water = false;
    float breath_timer = 0.0f;

    while (!window.should_close() && !g_stop_requested) {
        const uint64_t t_frame_start = ss::now_ns();
        const double dt_s = static_cast<double>(t_frame_start - t_prev) * 1e-9;
        t_prev = t_frame_start;

        // Wait on ring-slot N-2 BEFORE polling input so input->packet->photon is freshest
        if (online_mode && !use_textured_world) {
            struct WaitSliceCtx {
                ss::GameSession* session;
                const ss::Config* cfg;
            } wctx{&session, &cfg};
            renderer.wait_next_frame_slot(
                [](void* p) {
                    auto* c = static_cast<WaitSliceCtx*>(p);
                    if (c->session->has_incoming()) {
                        c->session->drain_rx_only(ss::now_ns(), *c->cfg);
                    }
                },
                &wctx);
        } else if (!use_textured_world) {
            renderer.wait_next_frame_slot();
        } else {
            tworld.wait_slot(online_slot);
            if (online_mode && session.has_incoming()) {
                session.drain_rx_only(ss::now_ns(), cfg);
            }
        }
        // Acquires the back buffer, so any wait for one happens before input is sampled
        renderer.set_backbuffer_age(window.backbuffer_age());
        window.poll_events();
        const uint64_t t_input_now = ss::now_ns();
        if (use_textured_world) {
            tworld.resize(window.width(), window.height());
            tworld.set_shadow_res(cfg.effective_shadow_res());
        } else {
            renderer.resize(window.width(), window.height());
        }

        if (cfg.auto_quit_seconds > 0.0 && (t_frame_start - t_loop_start) >= auto_quit_ns) {
            break;
        }
        if (cfg.benchmark && !offline_bench && !capture_mode && cfg.auto_quit_seconds <= 0.0 &&
            t_online_ready_ns != 0 && (t_frame_start - t_online_ready_ns) >= warmup_ns + bench_ns) {
            break;
        }

        if (cfg.has_camera) {
            eye = {cfg.cam_x, cfg.cam_y, cfg.cam_z};
            yaw_deg = cfg.cam_yaw;
            pitch_deg = cfg.cam_pitch;
        } else if (offline_bench || cfg.orbit) {
            const uint64_t since_start = t_frame_start - t_loop_start;
            if (offline_bench && !capture_mode && since_start >= warmup_ns + bench_ns) {
                break;
            }
            const double t_cam = recorder.is_active()
                ? (static_cast<double>(recorder.frames_written()) / static_cast<double>(std::max(1u, cfg.record_fps)))
                : (static_cast<double>(since_start) * 1e-9);
            eval_bench_camera(t_cam, eye, yaw_deg, pitch_deg);
        } else {
            window.consume_key_events(key_events);
            window.consume_mouse_events(mouse_events);
            const int scroll_steps = window.consume_scroll_steps();
            const float mx = window.cursor_x();
            const float my = window.cursor_y();
            const bool shift_down = window.is_key_down(KEY_LEFTSHIFT) || window.is_key_down(KEY_RIGHTSHIFT);
            const bool ctrl_down = window.is_key_down(KEY_LEFTCTRL) || window.is_key_down(KEY_RIGHTCTRL);

            float inv_px = 0.0f, inv_py = 0.0f, inv_pw = 0.0f, inv_ph = 0.0f;
            if (online_mode && session.inv.any_window_open()) {
                build_inventory_layout(session.inv, window.width(), window.height(),
                                       ui_slots, inv_px, inv_py, inv_pw, inv_ph);
            } else {
                ui_slots.clear();
            }
            const int16_t hovered_slot = ui_slots.empty() ? -1 : hit_test_slot(ui_slots, mx, my);

            for (const ss::KeyEvent& ev : key_events) {
                if (!ev.pressed) continue;

                if (switcher_open) {
                    if (ev.evdev_code == KEY_ESC || ev.evdev_code == KEY_F6) {
                        if (online_mode) switcher_open = false;
                        else if (ev.evdev_code == KEY_ESC) window.request_close();
                    } else if (ev.evdev_code == KEY_UP && !servers.empty()) {
                        switcher_sel = (switcher_sel + static_cast<int>(servers.size()) - 1) % static_cast<int>(servers.size());
                    } else if (ev.evdev_code == KEY_DOWN && !servers.empty()) {
                        switcher_sel = (switcher_sel + 1) % static_cast<int>(servers.size());
                    } else if (ev.evdev_code == KEY_ENTER && !servers.empty()) {
                        const auto& se = servers[static_cast<size_t>(switcher_sel)];
                        connect_to_server(se.host, se.port);
                    } else {
                        const int d = evdev_digit_hotbar(ev.evdev_code);
                        if (d >= 0 && static_cast<size_t>(d) < servers.size()) {
                            const auto& se = servers[static_cast<size_t>(d)];
                            connect_to_server(se.host, se.port);
                        }
                    }
                    continue;
                }

                if (online_mode && session.is_chat_open()) {
                    if (ev.evdev_code == KEY_ESC) {
                        session.close_chat();
                        window.set_chat_open(false);
                    } else if (ev.evdev_code == KEY_ENTER) {
                        session.handle_enter();
                        window.set_chat_open(false);
                    } else if (ev.evdev_code == KEY_BACKSPACE) {
                        session.handle_backspace();
                    } else if (ev.evdev_code == KEY_TAB) {
                        session.handle_tab();
                    } else {
                        session.handle_char_input(ev.utf8);
                    }
                    continue;
                }

                if (online_mode && session.inv.any_window_open()) {
                    if (ev.evdev_code == KEY_ESC || ev.evdev_code == KEY_E) {
                        session.close_active_inventory();
                    } else if (ev.evdev_code == KEY_F6) {
                        session.close_active_inventory();
                        switcher_open = true;
                    } else if (hovered_slot >= 0) {
                        const int d = evdev_digit_hotbar(ev.evdev_code);
                        if (d >= 0) {
                            session.click_inventory_slot(hovered_slot, static_cast<int8_t>(d), 2);
                        } else if (ev.evdev_code == KEY_Q) {
                            session.click_inventory_slot(hovered_slot, ctrl_down ? 1 : 0, 4);
                        }
                    }
                    continue;
                }

                if (ev.evdev_code == KEY_F6 && streaming_mode) {
                    switcher_open = !switcher_open;
                    if (switcher_open) window.unlock_pointer();
                    continue;
                }
                if (ev.evdev_code == KEY_F1) {
                    hide_hud = !hide_hud;
                    continue;
                }
                if (ev.evdev_code == KEY_F3) {
                    show_f3 = !show_f3;
                    continue;
                }
                if (ev.evdev_code == KEY_F4) {
                    photo_mode = !photo_mode;
                    hide_hud = photo_mode;
                    photo_t_sec = last_t_anim_sec;
                    continue;
                }
                if (ev.evdev_code == KEY_F5) {
                    camera_mode = (camera_mode + 1) % 3;
                    continue;
                }
                if (ev.evdev_code == KEY_F2) {
                    save_f2_screenshot(window.target_fbo(), window.width(), window.height(), frame_counter);
                    continue;
                }
                if (ev.evdev_code == KEY_F8) {
                    cinematic = !cinematic;
                    continue;
                }
                if (ev.evdev_code == KEY_T && window.is_key_down(KEY_F3)) {
                    item_atlas.load(cfg.pack_dir, cfg.jar_path);
                    hud.upload_item_atlas(item_atlas.pixels.data());
                    if (use_textured_world) {
                        tworld.mark_shadow_dirty();
                        last_particle_scan_ns = 0;
                    }
                    std::printf("[F3+T] Reloaded item atlas & refreshed shadow/particles\n");
                    continue;
                }
                if (ev.evdev_code == KEY_O || ev.evdev_code == KEY_F9) {
                    gfx_menu_open = !gfx_menu_open;
                    if (gfx_menu_open) window.unlock_pointer();
                    audio.play(ss::SoundCue::MenuClick);
                    continue;
                }
                if (gfx_menu_open) {
                    bool dummy_c = false;
                    if (ev.evdev_code == KEY_ESC) { gfx_menu_open = false; }
                    else if (ev.evdev_code == KEY_PAGEDOWN || ev.evdev_code == KEY_PAGEUP) { g_gfx_tab = (g_gfx_tab + (ev.evdev_code == KEY_PAGEDOWN ? 1 : kGfxTabs - 1)) % kGfxTabs; gfx_menu_sel = 0; audio.play(ss::SoundCue::MenuClick); }
                    else if (ev.evdev_code == KEY_UP) { gfx_menu_sel = (gfx_menu_sel + gfx_tab_count() - 1) % gfx_tab_count(); audio.play(ss::SoundCue::MenuClick); }
                    else if (ev.evdev_code == KEY_DOWN) { gfx_menu_sel = (gfx_menu_sel + 1) % gfx_tab_count(); audio.play(ss::SoundCue::MenuClick); }
                    else if (ev.evdev_code == KEY_LEFT) { cycle_gfx_option(cfg, gfx_row_id(gfx_menu_sel), -1, dummy_c, &audio); audio.play(ss::SoundCue::MenuClick); }
                    else if (ev.evdev_code == KEY_RIGHT || ev.evdev_code == KEY_ENTER) { cycle_gfx_option(cfg, gfx_row_id(gfx_menu_sel), 1, dummy_c, &audio); audio.play(ss::SoundCue::MenuClick); }
                    continue;
                }

                if (online_mode) {
                    if (ev.evdev_code == KEY_T) {
                        session.open_chat("");
                        window.set_chat_open(true);
                        window.unlock_pointer();
                    } else if (ev.evdev_code == KEY_SLASH) {
                        session.open_chat("/");
                        window.set_chat_open(true);
                        window.unlock_pointer();
                    } else if (ev.evdev_code == KEY_E) {
                        session.open_player_inventory();
                        window.unlock_pointer();
                    } else if (ev.evdev_code == KEY_Q) {
                        session.drop_held_item(ctrl_down);
                    } else if (ev.evdev_code == KEY_F) {
                        toggle_sprint = !toggle_sprint;
                        session.hud_state.set_actionbar(
                            toggle_sprint ? "Sprint: ON" : "Sprint: OFF", t_frame_start);
                    } else if (ev.evdev_code == KEY_F7) {
                        scoreboard_visible = !scoreboard_visible;
                    } else {
                        const int d = evdev_digit_hotbar(ev.evdev_code);
                        if (d >= 0) session.select_hotbar_slot(static_cast<uint8_t>(d));
                    }
                }
            }

            if (switcher_open) {
                const float sw_w = 560.0f;
                const float sw_h = 340.0f;
                const float sw_x = std::floor((static_cast<float>(window.width()) - sw_w) * 0.5f);
                const float sw_y = std::floor((static_cast<float>(window.height()) - sw_h) * 0.5f);
                for (const ss::MouseEvent& me : mouse_events) {
                    if (me.pressed && me.button == BTN_LEFT &&
                        me.x >= sw_x + 12.0f && me.x <= sw_x + sw_w - 12.0f) {
                        const int row = static_cast<int>((me.y - (sw_y + 42.0f)) / 28.0f);
                        if (row >= 0 && static_cast<size_t>(row) < std::min<size_t>(servers.size(), 9u)) {
                            switcher_sel = row;
                            const auto& se = servers[static_cast<size_t>(row)];
                            connect_to_server(se.host, se.port);
                            mouse_events.clear();
                            break;
                        }
                    }
                }
            } else if (online_mode && session.inv.any_window_open()) {
                for (const ss::MouseEvent& me : mouse_events) {
                    if (!me.pressed) {
                        if (me.button == BTN_LEFT) session.inv.reset_item_scroller_drag();
                        continue;
                    }
                    const int16_t slot = hit_test_slot(ui_slots, me.x, me.y);
                    const bool inside_panel =
                        (me.x >= inv_px && me.x <= inv_px + inv_pw &&
                         me.y >= inv_py && me.y <= inv_py + inv_ph);
                    if (slot >= 0) {
                        if (me.button == BTN_LEFT) {
                            if (shift_down && cfg.item_scroller) {
                                session.inv.queue_item_scroller_slot(slot);
                            } else {
                                session.click_inventory_slot(slot, 0, shift_down ? 1 : 0);
                            }
                        } else if (me.button == BTN_RIGHT) {
                            session.click_inventory_slot(slot, 1, 0);
                        }
                    } else if (!inside_panel && (me.button == BTN_LEFT || me.button == BTN_RIGHT)) {
                        session.click_inventory_slot(-999, me.button == BTN_RIGHT ? 1 : 0, 0);
                    }
                }
                if (cfg.item_scroller && shift_down && window.is_mouse_button_down(BTN_LEFT)) {
                    if (hovered_slot >= 0) session.inv.queue_item_scroller_slot(hovered_slot);
                } else {
                    session.inv.reset_item_scroller_drag();
                }
            } else if (gfx_menu_open) {
                const float mw = 400.0f, mh = 46.0f + kGfxTabBarH + static_cast<float>(kGfxMenuRows) * 24.0f;
                const float mx0 = std::floor((static_cast<float>(window.width()) - mw) * 0.5f);
                const float my0 = std::floor((static_cast<float>(window.height()) - mh) * 0.5f);
                for (const ss::MouseEvent& me : mouse_events) {
                    if (me.pressed && (me.button == BTN_LEFT || me.button == BTN_RIGHT) &&
                        me.x >= mx0 + 10.0f && me.x <= mx0 + mw - 10.0f) {
                        if (me.y >= my0 + 32.0f && me.y < my0 + 54.0f) {
                            g_gfx_tab = std::clamp(static_cast<int>((me.x - (mx0 + 10.0f)) / ((mw - 20.0f) / kGfxTabs)), 0, kGfxTabs - 1);
                            gfx_menu_sel = 0;
                            audio.play(ss::SoundCue::MenuClick);
                            continue;
                        }
                        const int row = static_cast<int>((me.y - (my0 + 36.0f + kGfxTabBarH)) / 24.0f);
                        if (row >= 0 && row < gfx_tab_count()) {
                            bool dummy_c = false;
                            gfx_menu_sel = row;
                            cycle_gfx_option(cfg, gfx_row_id(row), me.button == BTN_RIGHT ? -1 : 1, dummy_c, &audio);
                            audio.play(ss::SoundCue::MenuClick);
                        }
                    }
                }
            } else if (online_mode && !session.is_chat_open()) {
                if (scroll_steps != 0) {
                    if (window.is_key_down(KEY_C)) {
                        cfg.zoom_factor = std::clamp(cfg.zoom_factor + static_cast<float>(scroll_steps) * 0.5f, 1.5f, 12.0f);
                    } else {
                        const int next_slot = ((static_cast<int>(session.inv.selected_hotbar) + scroll_steps) % 9 + 9) % 9;
                        session.select_hotbar_slot(static_cast<uint8_t>(next_slot));
                    }
                }
            }

            const bool modal_ui_open = switcher_open || gfx_menu_open || (online_mode && session.inv.any_window_open());
            window.set_ui_open(modal_ui_open);
            const bool chat_is_open = online_mode && session.is_chat_open();
            window.set_chat_open(chat_is_open);
            const bool suppress_world_input = modal_ui_open || chat_is_open;
            if (prev_suppress_world_input && !suppress_world_input) {
                window.request_auto_lock();
            }
            if (suppress_world_input && online_mode) {
                session.clear_pending_clicks();
            }
            if (suppress_world_input) {
                mouse_rem_x = 0.0;
                mouse_rem_y = 0.0;
            }
            prev_suppress_world_input = suppress_world_input;

            if (!suppress_world_input) {
                // Consume mouse delta BEFORE click events & physics ticks so aim is zero-latency
                double raw_dx = 0.0, raw_dy = 0.0;
                window.consume_mouse_delta(raw_dx, raw_dy);
                mouse_rem_x += raw_dx;
                mouse_rem_y += raw_dy;
                const double step_dx = std::trunc(mouse_rem_x);
                const double step_dy = std::trunc(mouse_rem_y);
                mouse_rem_x -= step_dx;
                mouse_rem_y -= step_dy;
                if (step_dx != 0.0 || step_dy != 0.0) {
                    const double z_scale = window.is_key_down(KEY_C) ? (1.0 / static_cast<double>(cfg.zoom_factor)) : 1.0;
                    if (cinematic) {
                        cin_yaw_vel = cin_yaw_vel * 0.88f + static_cast<float>(step_dx * z_scale * 0.14) * 0.12f;
                        cin_pitch_vel = cin_pitch_vel * 0.88f + static_cast<float>(step_dy * z_scale * 0.14) * 0.12f;
                        if (online_mode) {
                            session.physics.yaw += cin_yaw_vel;
                            session.physics.pitch = std::clamp(session.physics.pitch + cin_pitch_vel, -90.0f, 90.0f);
                            yaw_deg = session.physics.yaw;
                            pitch_deg = session.physics.pitch;
                        } else {
                            yaw_deg += cin_yaw_vel;
                            pitch_deg = std::clamp(pitch_deg + cin_pitch_vel, -90.0f, 90.0f);
                        }
                    } else if (online_mode) {
                        ss::apply_vanilla_mouse_delta(
                            step_dx * z_scale, step_dy * z_scale, cfg.mouse_sensitivity,
                            session.physics.yaw, session.physics.pitch);
                        yaw_deg = session.physics.yaw;
                        pitch_deg = session.physics.pitch;
                    } else {
                        ss::apply_vanilla_mouse_delta(
                            step_dx * z_scale, step_dy * z_scale, cfg.mouse_sensitivity, yaw_deg, pitch_deg);
                    }
                    sway_yaw = std::clamp(sway_yaw + static_cast<float>(step_dx) * 0.008f, -1.5f, 1.5f);
                    sway_pitch = std::clamp(sway_pitch + static_cast<float>(step_dy) * 0.008f, -1.5f, 1.5f);
                }

                if (online_mode) {
                    for (const ss::MouseEvent& me : mouse_events) {
                        if (me.button == BTN_LEFT) {
                            if (me.pressed && window.is_pointer_locked()) {
                                session.queue_left_click(t_input_now);
                                swing_anim = 0.01f;
                            } else if (!me.pressed) {
                                session.queue_left_release();
                            }
                        } else if (me.button == BTN_RIGHT) {
                            if (me.pressed && window.is_pointer_locked()) {
                                session.queue_right_click(t_input_now);
                            } else if (!me.pressed) {
                                session.queue_right_release();
                            }
                        }
                    }
                }

                if (online_mode && cfg.auto_walk_seconds <= 0.0) {
                    live_input.forward = window.is_key_down(KEY_W);
                    live_input.back = window.is_key_down(KEY_S);
                    live_input.left = window.is_key_down(KEY_A);
                    live_input.right = window.is_key_down(KEY_D);
                    live_input.jump = window.is_key_down(KEY_SPACE);
                    live_input.sneak = window.is_key_down(KEY_LEFTSHIFT);
                    live_input.sprint_hold = window.is_key_down(KEY_LEFTCTRL);
                    live_input.toggle_sprint = toggle_sprint;
                    live_input.lmb_held = window.is_pointer_locked() && window.is_mouse_button_down(BTN_LEFT);
                    live_input.rmb_held = window.is_pointer_locked() && window.is_mouse_button_down(BTN_RIGHT);
                } else if (!online_mode) {
                    const ss::Vec3 fwd = ss::normalize(ss::mc_look_vector(yaw_deg, 0.0f));
                    const ss::Vec3 right = ss::normalize(ss::cross(fwd, ss::Vec3{0.0f, 1.0f, 0.0f}));
                    ss::Vec3 move{};
                    if (window.is_key_down(KEY_W)) move = move + fwd;
                    if (window.is_key_down(KEY_S)) move = move - fwd;
                    if (window.is_key_down(KEY_D)) move = move + right;
                    if (window.is_key_down(KEY_A)) move = move - right;
                    if (window.is_key_down(KEY_SPACE)) move.y += 1.0f;
                    if (window.is_key_down(KEY_LEFTSHIFT)) move.y -= 1.0f;

                    const float speed = window.is_key_down(KEY_LEFTCTRL) ? 32.0f : 18.0f;
                    if (ss::dot(move, move) > 1e-6f) {
                        eye = eye + ss::normalize(move) * (speed * static_cast<float>(dt_s));
                    }
                }
            } else {
                if (online_mode && cfg.auto_walk_seconds <= 0.0) {
                    live_input = ss::PlayerInput{};
                }
                double dummy_dx = 0.0, dummy_dy = 0.0;
                window.consume_mouse_delta(dummy_dx, dummy_dy);
            }
        }

        if (online_mode) {
            if (cfg.auto_walk_seconds > 0.0 && session.has_spawned &&
                world.find_chunk(static_cast<int32_t>(std::floor(session.physics.pos_x)) >> 4,
                                 static_cast<int32_t>(std::floor(session.physics.pos_z)) >> 4)) {
                if (auto_walk_start_ns == 0) auto_walk_start_ns = t_frame_start;
                const uint64_t aw_el = t_frame_start - auto_walk_start_ns;
                live_input = ss::PlayerInput{};
                if (aw_el < auto_walk_ns) {
                    const double aw_s = static_cast<double>(aw_el) * 1e-9;
                    if (aw_s < 1.8) {
                        live_input.forward = true;
                        live_input.toggle_sprint = true;
                        live_input.jump = (std::fmod(aw_s, 0.85) < 0.2);
                    } else if (aw_s < 3.4) {
                        live_input.forward = true;
                        live_input.left = true;
                        live_input.toggle_sprint = true;
                    } else if (aw_s < 4.8) {
                        live_input.forward = true;
                        live_input.sneak = true;
                    }
                }
            }
            if (window.is_headless() && (cfg.test_use || cfg.test_dig) && session.ticks_sent > 40u) {
                live_input.rmb_held = cfg.test_use;
                live_input.lmb_held = cfg.test_dig;
                if (cfg.test_dig) session.physics.pitch = pitch_deg = 65.0f;
            }
            session.update(t_input_now, cfg, live_input, &world);
            if (session.net_state() == ss::NetState::Failed) {
                const ss::NetStats nst = session.net_stats();
                std::fprintf(stderr, "[error] %s\n", nst.status_text.c_str());
                exit_code = 1;
                break;
            }

            // Stream chunk unloads, empty air connectivity, dirty meshing, and GPU uploads
            if (!world.take_unloaded_sections().empty()) {
                for (const ss::SectionKey& k : world.take_unloaded_sections()) {
                    if (use_textured_world) tworld.remove_section(k);
                    else renderer.remove_section(k);
                }
                world.clear_unloaded_sections();
            }
            if (!world.air_sections().empty()) {
                for (const ss::SectionKey& k : world.air_sections()) {
                    if (use_textured_world) tworld.upsert_empty_air_section(k);
                    else renderer.upsert_empty_air_section(k);
                }
                world.clear_air_sections();
            }

            if (use_textured_world) {
                const bool initial_load = (tworld.total_quads() == 0u);
                const uint64_t stream_t0 = ss::now_ns();
                const uint64_t stream_budget_ns = initial_load ? 6000000ULL : 1200000ULL;
                const size_t snap_budget = initial_load ? 64u : 12u;
                const int32_t cam_cx = static_cast<int32_t>(std::floor(eye.x)) >> 4;
                const int32_t cam_sy = std::clamp(static_cast<int32_t>(std::floor(eye.y)) >> 4, 0, 15);
                const int32_t cam_cz = static_cast<int32_t>(std::floor(eye.z)) >> 4;
                world.pop_dirty_textured_snapshots(snap_budget, dirty_tex_snaps, cam_cx, cam_sy, cam_cz);
                const ss::TexturedMeshOptions mopts{
                    (cfg.quality == "pvp" || cfg.quality == "low") ? 0 : cfg.biome_blend,
                    cfg.better_snow, cfg.connected_textures,
                    (cfg.quality != "low" && cfg.quality != "pvp"),
                    cfg.smooth_terrain,
                    (cfg.quality == "low" || cfg.quality == "pvp"),
                    (cfg.opaque_ice || cfg.quality == "low" || cfg.quality == "pvp")
                };
                for (auto& snap : dirty_tex_snaps) {
                    tmesher.enqueue(std::move(snap), mopts);
                }
                const uint32_t cur_gen = world.generation();
                const float now_s = static_cast<float>(static_cast<double>(t_frame_start - t_loop_start) * 1e-9);
                const size_t max_uploads = initial_load ? 48u : 8u;
                ss::CompletedTexturedMesh cm;
                for (size_t uploaded = 0; uploaded < max_uploads; ++uploaded) {
                    if (!tmesher.try_pop_completed(cm)) break;
                    if (cm.generation != cur_gen) continue;
                    tworld.upsert_section(cm.key, cm.data, now_s);
                    if ((ss::now_ns() - stream_t0) >= stream_budget_ns) break;
                }
                if (session.has_spawned) {
                    const float p_dx = eye.x - last_particle_scan_pos.x;
                    const float p_dy = eye.y - last_particle_scan_pos.y;
                    const float p_dz = eye.z - last_particle_scan_pos.z;
                    const bool moved_far = (p_dx * p_dx + p_dy * p_dy + p_dz * p_dz) > 64.0f;
                    const uint64_t cur_ed = world.edit_version();
                    const bool edit_chg = (cur_ed != last_particle_scan_edit);
                    if (last_particle_scan_ns == 0 ||
                        ((t_frame_start - last_particle_scan_ns) > 1500000000ULL && (moved_far || edit_chg))) {
                        particles.begin_scan(eye, 22.0f);
                        last_particle_scan_ns = t_frame_start;
                        last_particle_scan_pos = eye;
                        last_particle_scan_edit = cur_ed;
                    }
                    particles.scan_step(world);
                }
            } else {
                const bool initial_load = (renderer.total_quads() == 0u);
                const uint64_t stream_t0 = ss::now_ns();
                const uint64_t stream_budget_ns = initial_load ? 4000000ULL : 400000ULL;
                const size_t snap_budget = initial_load ? 64u : 8u;
                const int32_t cam_cx = static_cast<int32_t>(std::floor(eye.x)) >> 4;
                const int32_t cam_sy = std::clamp(static_cast<int32_t>(std::floor(eye.y)) >> 4, 0, 15);
                const int32_t cam_cz = static_cast<int32_t>(std::floor(eye.z)) >> 4;
                world.pop_dirty_snapshots(snap_budget, dirty_snaps, cam_cx, cam_sy, cam_cz);
                const uint32_t gen = world.generation();
                for (auto& snap : dirty_snaps) {
                    ss::MeshJob job;
                    job.key = snap.key;
                    job.generation = gen;
                    job.padded = snap.padded;
                    mesher.enqueue(std::move(job));
                }

                const size_t drain_step = initial_load ? 64u : 4u;
                for (int iter = 0; iter < (initial_load ? 1 : 8); ++iter) {
                    mesher.drain_completed(drain_step, done_meshes);
                    if (done_meshes.empty()) break;
                    for (const auto& dm : done_meshes) {
                        if (dm.generation == gen) {
                            renderer.upsert_section(dm.key, dm.opaque_quads, dm.translucent_quads, dm.vis_mask);
                        }
                    }
                    if (ss::now_ns() - stream_t0 >= stream_budget_ns) break;
                }
            }

            if (session.has_spawned) {
                const int ix = static_cast<int>(std::floor(session.physics.pos_x));
                const int iy = static_cast<int>(std::floor(session.physics.pos_y));
                const int iz = static_cast<int>(std::floor(session.physics.pos_z));
                if (has_prev_step) {
                    const double dstep = std::hypot(session.physics.pos_x - prev_step_x,
                                                    session.physics.pos_z - prev_step_z);
                    if (session.physics.on_ground && dstep < 2.0) {
                        walk_bob_phase += static_cast<float>(dstep * 2.6);
                        step_dist_accum += static_cast<float>(dstep);
                        if (step_dist_accum >= 1.85f) {
                            step_dist_accum = 0.0f;
                            const int bid = world.get_block_state(ix, iy - 1, iz) >> 4;
                            const int at = world.get_block_state(ix, iy, iz) >> 4;
                            if (at == 8 || at == 9) audio.play(ss::SoundCue::StepWater, 0.3f);
                            else if (bid == 2 || bid == 3 || bid == 18) audio.play(ss::SoundCue::StepGrass, 0.3f);
                            else if (bid == 5 || bid == 17 || bid == 53 || bid == 126 || bid == 134) audio.play(ss::SoundCue::StepWood, 0.3f);
                            else if (bid == 12 || bid == 13 || bid == 80) audio.play(ss::SoundCue::StepSand, 0.3f);
                            else audio.play(ss::SoundCue::StepStone, 0.3f);
                            if (use_textured_world && (bid == 2 || bid == 3 || bid == 12 || bid == 13 || bid == 78 || bid == 80 || bid == 88)) {
                                static float s_foot_side = 1.0f;
                                s_foot_side = -s_foot_side;
                                const ss::Vec3 rr = mc_look_right(yaw_deg);
                                ss::Vec3 ft{0.32f, 0.28f, 0.22f};
                                if (bid == 78 || bid == 80) ft = {0.58f, 0.65f, 0.78f};
                                else if (bid == 12) ft = {0.62f, 0.56f, 0.40f};
                                else if (bid == 2) ft = {0.26f, 0.38f, 0.18f};
                                particles.spawn_footprint(
                                    {static_cast<float>(session.physics.pos_x) + rr.x * 0.14f * s_foot_side,
                                     static_cast<float>(session.physics.pos_y),
                                     static_cast<float>(session.physics.pos_z) + rr.z * 0.14f * s_foot_side},
                                    yaw_deg, ft);
                            }
                        }
                    }
                }
                prev_step_x = session.physics.pos_x;
                prev_step_z = session.physics.pos_z;
                has_prev_step = true;
            }
            if (swing_anim > 0.0f) {
                swing_anim += static_cast<float>(dt_s) * 4.2f;
                if (swing_anim >= 1.0f) swing_anim = 0.0f;
            }
            if (cfg.anim_17 && online_mode && live_input.lmb_held &&
                (session.is_using_item() || session.is_digging) && swing_anim == 0.0f) {
                swing_anim = 0.01f;  // Purely client-side 1.7 visual swing (GrimAC safe!)
            }
            const float sway_damp = std::exp(-static_cast<float>(dt_s) * 14.0f);
            sway_yaw *= sway_damp;
            sway_pitch *= sway_damp;
            if (online_mode) {
                const int cur_slot = static_cast<int>(session.inv.selected_hotbar);
                const int16_t cur_id = session.inv.held_item().id;
                if (prev_held_slot >= 0 && (cur_slot != prev_held_slot || cur_id != prev_held_id)) {
                    equip_progress = 1.0f;
                }
                prev_held_slot = cur_slot;
                prev_held_id = cur_id;
            }
            equip_progress = std::max(0.0f, equip_progress - static_cast<float>(dt_s) * 5.5f);

            if (session.has_spawned) {
                const double alpha = session.tick_alpha();
                eye = session.interpolated_eye(alpha);
                // 1.7 smooth sneaking camera eye-height lerp (purely visual; GrimAC physics untouched!)
                const float target_sneak_off = session.physics.is_sneaking ? -0.08f : 0.0f;
                smooth_eye_offset += (target_sneak_off - smooth_eye_offset) *
                                     (1.0f - std::exp(-static_cast<float>(std::clamp(dt_s, 0.0, 0.1)) * 18.0f));
                eye.y += (session.physics.is_sneaking ? 0.08f : 0.0f) + smooth_eye_offset;
                yaw_deg = session.physics.yaw;
                pitch_deg = session.physics.pitch;

                // Subtle Effects micro-VFX: landing dust puff, water-entry splash, cold-biome breath puffs
                if (use_textured_world) {
                    const ss::Vec3 feet{static_cast<float>(session.physics.pos_x),
                                        static_cast<float>(session.physics.pos_y),
                                        static_cast<float>(session.physics.pos_z)};
                    if (!prev_on_ground && session.physics.on_ground && prev_motion_y < -0.32) {
                        const uint16_t gid = world.get_block_state(
                            static_cast<int>(std::floor(feet.x)),
                            static_cast<int>(std::floor(feet.y)) - 1,
                            static_cast<int>(std::floor(feet.z))) >> 4;
                        const uint32_t gc = palette.state_color[(gid << 4) & 4095u];
                        particles.spawn_block_break_debris(
                            feet,
                            {static_cast<float>(gc & 0xFFu) / 255.0f,
                             static_cast<float>((gc >> 8u) & 0xFFu) / 255.0f,
                             static_cast<float>((gc >> 16u) & 0xFFu) / 255.0f}, 8);
                    }
                    if (!prev_in_water && session.physics.in_water) {
                        particles.spawn_splash_burst(feet, 14);
                    }
                    breath_timer += static_cast<float>(std::clamp(dt_s, 0.0, 0.1));
                    if (breath_timer >= 2.8f) {
                        const uint8_t bio = world.get_biome(
                            static_cast<int>(std::floor(eye.x)), static_cast<int>(std::floor(eye.z)));
                        const bool cold = (cfg.weather == "snow" || bio == 11 || bio == 12 || bio == 13 ||
                                           bio == 26 || bio == 30 || bio == 31);
                        if (cold) {
                            const ss::Vec3 fwd = ss::normalize(ss::mc_look_vector(yaw_deg, pitch_deg));
                            particles.spawn_breath_puff({eye.x + fwd.x * 0.45f, eye.y + fwd.y * 0.45f - 0.18f, eye.z + fwd.z * 0.45f}, fwd);
                        }
                        breath_timer = 0.0f;
                    }
                }
                prev_on_ground = session.physics.on_ground;
                prev_motion_y = session.physics.motion_y;
                prev_in_water = session.physics.in_water;

                if (cfg.auto_menu_test) {
                    if (auto_menu_stage == 0 && session.inv.player_slots[36].id == 345) {
                        session.select_hotbar_slot(1);
                        session.select_hotbar_slot(0);
                        session.use_held_item();
                        auto_menu_stage = 1;
                    } else if (auto_menu_stage == 1 && session.inv.container_window_id != 0 &&
                               session.inv.container_slots.size() > 11u &&
                               session.inv.container_slots[11].id == 355) {
                        session.click_inventory_slot(11, 0, 0);
                        auto_menu_stage = 2;
                    } else if (auto_menu_stage == 2 && session.respawn_count >= 2 &&
                               session.inv.container_window_id == 0) {
                        std::printf("[auto-menu] PASS (held=0->1->0, C08 compass, S2D menu, C0E slot=11, S07 switched)\n");
                        auto_menu_stage = 3;
                    }
                }

                if (cfg.auto_combat_test) {
                    const ss::Entity* bot = session.entities.find(200);
                    if (auto_combat_stage == 0 && bot) {
                        const double dx = bot->pos_x - session.physics.pos_x;
                        const double dy = (bot->pos_y + 1.0) - (session.physics.pos_y + session.physics.eye_height());
                        const double dz = bot->pos_z - session.physics.pos_z;
                        const double horiz = std::sqrt(dx * dx + dz * dz);
                        session.physics.yaw = static_cast<float>(std::atan2(-dx, dz) / kDegToRad);
                        session.physics.pitch = static_cast<float>(-std::atan2(dy, std::max(0.01, horiz)) / kDegToRad);
                        yaw_deg = session.physics.yaw;
                        pitch_deg = session.physics.pitch;
                        const ss::RaycastResult res = session.perform_left_click(t_frame_start, cfg, world);
                        if (res.kind == ss::RaycastResult::Kind::ENTITY && res.entity_id == 200) {
                            auto_combat_stage = 1;
                        }
                    } else if (auto_combat_stage == 1 && bot && bot->hurt_ticks > 0) {
                        std::string sb_title;
                        std::vector<ss::SidebarLine> sb_lines;
                        session.hud_state.build_sidebar(sb_title, sb_lines);
                        if (session.hud_state.tab_players.size() >= 2u && sb_lines.size() >= 2u) {
                            std::printf(
                                "[auto-combat] PASS (aimed eid=200 dist=%.2f, C0A->C02 sent, S1A hurt_ticks=%d, tab=%zu sidebar=%zu actionbar=\"%s\" audio=%d)\n",
                                std::sqrt((bot->pos_x - session.physics.pos_x) * (bot->pos_x - session.physics.pos_x) +
                                          (bot->pos_z - session.physics.pos_z) * (bot->pos_z - session.physics.pos_z)),
                                bot->hurt_ticks,
                                session.hud_state.tab_players.size(), sb_lines.size(),
                                session.hud_state.actionbar_text.c_str(), audio_ready ? 1 : 0);
                            auto_combat_stage = 2;
                        }
                    }
                }
            }

            // Hits, own damage and block edits play at once. The server reports the same event again one round trip later,
            // and hearing both is an echo, so that copy is dropped.
            struct Heard {
                ss::SoundCue cue;
                uint64_t until_ns;
            };
            static std::vector<Heard> heard;
            std::erase_if(heard, [&](const Heard& h) { return h.until_ns < t_frame_start; });
            auto play_now = [&](ss::SoundCue cue, ss::SoundCue server_cue) {
                audio.play(cue);
                heard.push_back({server_cue, t_frame_start + 600'000'000ULL});
            };
            if (session.consume_crit_cue()) {
                play_now(ss::SoundCue::Crit, ss::SoundCue::Hurt);
                hit_flash_until_ns = t_frame_start + 100000000ULL;
                if (use_textured_world) {
                    const ss::Vec3 sp = eye + ss::normalize(ss::mc_look_vector(yaw_deg, pitch_deg)) * 2.2f;
                    particles.spawn_burst(sp, 14, 1.0f, 0.85f, 0.25f, 3.8f, true);
                }
            } else if (session.consume_hit_cue()) {
                play_now(ss::SoundCue::Hit, ss::SoundCue::Hurt);
                hit_flash_until_ns = t_frame_start + 100000000ULL;
                if (use_textured_world) {
                    const ss::Vec3 sp = eye + ss::normalize(ss::mc_look_vector(yaw_deg, pitch_deg)) * 2.2f;
                    particles.spawn_burst(sp, 8, 1.0f, 0.95f, 0.82f, 2.8f, true);
                }
            }
            {
                uint16_t cue_bid = 0;
                if (session.consume_block_cue_id(cue_bid)) {
                    play_now(ss::dig_cue_for_block(cue_bid), ss::dig_cue_for_block(cue_bid));
                    if (use_textured_world && session.cue_is_break && cue_bid != 0) {
                        const uint32_t c = palette.state_color[(cue_bid << 4) & 4095u];
                        particles.spawn_block_break_debris(
                            {static_cast<float>(session.cue_x) + 0.5f, static_cast<float>(session.cue_y) + 0.5f,
                             static_cast<float>(session.cue_z) + 0.5f},
                            {static_cast<float>(c & 0xFFu) / 255.0f, static_cast<float>((c >> 8u) & 0xFFu) / 255.0f,
                             static_cast<float>((c >> 16u) & 0xFFu) / 255.0f}, 12);
                    }
                }
            }
            if (session.consume_hurt_cue()) {
                play_now(ss::SoundCue::Hurt, ss::SoundCue::Hurt);
                hurt_flash_until_ns = t_frame_start + 140000000ULL;
            }
            {
                std::vector<ss::GameSession::PendingServerSound> srv_sounds;
                session.drain_server_sounds(srv_sounds);
                for (const auto& sc : srv_sounds) {
                    float vol = sc.volume, pan = 0.0f;
                    if (sc.has_pos) {
                        const float dx = sc.x - eye.x, dy = sc.y - eye.y, dz = sc.z - eye.z;
                        const float dist2 = dx * dx + dy * dy + dz * dz;
                        const auto it = std::find_if(heard.begin(), heard.end(), [&](const Heard& h) { return h.cue == sc.cue; });
                        if (it != heard.end() && dist2 < 49.0f) {
                            heard.erase(it);
                            continue;
                        }
                        const ss::Vec3 right = mc_look_right(yaw_deg);
                        pan = (dx * right.x + dz * right.z) / std::max(1.5f, std::sqrt(dist2));
                        const float cut = ss::acoustic_direct_cutoff(world, palette, eye, {sc.x, sc.y, sc.z});
                        vol *= std::clamp(cut, 0.18f, 1.0f);
                    }
                    audio.play(sc.cue, vol, sc.pitch, pan);
                }
            }

            const bool spawned_now = session.has_spawned;
            const uint64_t joins_now = session.join_count;
            const uint64_t respawns_now = session.respawn_count;
            if (session.inv.container_window_id != 0 && prev_container_wid == 0) {
                window.set_ui_open(true);
                window.unlock_pointer();
            } else if (session.inv.container_window_id == 0 && prev_container_wid != 0) {
                if (!switcher_open && !session.inv.any_window_open() && !session.is_chat_open()) {
                    window.set_ui_open(false);
                    window.request_auto_lock();
                }
            }
            if ((!prev_spawned && spawned_now) ||
                (joins_now != prev_join_count) ||
                (respawns_now != prev_respawn_count)) {
                if (!switcher_open && !session.inv.any_window_open() && !session.is_chat_open()) {
                    window.set_ui_open(false);
                    window.set_chat_open(false);
                    window.request_auto_lock();
                }
            }
            prev_spawned = spawned_now;
            prev_join_count = joins_now;
            prev_respawn_count = respawns_now;
            prev_container_wid = session.inv.container_window_id;
        }

        if (!offline_bench && !prev_suppress_world_input && window.is_pointer_locked()) {
            window.poll_events();
            double late_dx = 0.0, late_dy = 0.0;
            window.consume_mouse_delta(late_dx, late_dy);
            if (late_dx != 0.0 || late_dy != 0.0) {
                mouse_rem_x += late_dx;
                mouse_rem_y += late_dy;
                const double step_dx = std::trunc(mouse_rem_x);
                const double step_dy = std::trunc(mouse_rem_y);
                mouse_rem_x -= step_dx;
                mouse_rem_y -= step_dy;
                if (step_dx != 0.0 || step_dy != 0.0) {
                    if (online_mode) {
                        ss::apply_vanilla_mouse_delta(
                            step_dx, step_dy, cfg.mouse_sensitivity,
                            session.physics.yaw, session.physics.pitch);
                        yaw_deg = session.physics.yaw;
                        pitch_deg = session.physics.pitch;
                    } else {
                        ss::apply_vanilla_mouse_delta(
                            step_dx, step_dy, cfg.mouse_sensitivity, yaw_deg, pitch_deg);
                    }
                }
            }
        }

        const float z_target = (!prev_suppress_world_input && window.is_key_down(KEY_C)) ? 1.0f : 0.0f;
        zoom_blend += (z_target - zoom_blend) * std::clamp(static_cast<float>(dt_s) * 14.0f, 0.0f, 1.0f);
        const float active_fov = cfg.fov_deg + (cfg.fov_deg / cfg.zoom_factor - cfg.fov_deg) * zoom_blend;
        const float aspect = static_cast<float>(window.width()) /
                             static_cast<float>(std::max(1u, window.height()));
        ss::Vec3 cam_eye = eye;
        float cam_yaw = yaw_deg, cam_pitch = pitch_deg;
        if (online_mode && camera_mode != 0) {
            const ss::Vec3 look = ss::normalize(ss::mc_look_vector(yaw_deg, pitch_deg));
            const ss::Vec3 back = (camera_mode == 1) ? ss::Vec3{-look.x, -look.y, -look.z} : look;
            float dist = 4.0f;
            for (float s = 0.25f; s <= 4.0f; s += 0.20f) {
                const int bx = static_cast<int>(std::floor(eye.x + back.x * s));
                const int by = static_cast<int>(std::floor(eye.y + back.y * s));
                const int bz = static_cast<int>(std::floor(eye.z + back.z * s));
                if (palette.occludes_for_state(world.get_block_state(bx, by, bz))) {
                    dist = std::max(0.35f, s - 0.25f);
                    break;
                }
            }
            cam_eye = eye + back * dist;
            if (camera_mode == 2) {
                cam_yaw = yaw_deg + 180.0f;
                cam_pitch = -pitch_deg;
            }
        }
        const ss::Mat4 vp = ss::mat4_mul(
            ss::mat4_perspective_reversed_z(active_fov * kDegToRad, aspect, 0.05f, use_textured_world ? 512.0f : 2048.0f),
            ss::mat4_look_mc(cam_eye, cam_yaw, cam_pitch));

        uint64_t world_pass_t0 = 0;
        const float max_rd_blocks = (streaming_mode && cfg.spherical_culling)
            ? ((static_cast<float>(cfg.render_distance) + 0.5f) * 16.0f)
            : 0.0f;
        const double frame_alpha = online_mode ? session.tick_alpha() : 0.0;
        const float t_anim_live = static_cast<float>(static_cast<double>(t_frame_start - t_loop_start) * 1e-9);
        last_t_anim_sec = t_anim_live;
        const float t_anim_sec = photo_mode ? photo_t_sec : t_anim_live;
        bool hud_2d_state = false;
        ss::RenderFrameMetrics rm{};
        const bool draw_hud = (!hide_hud || gfx_menu_open || switcher_open) &&
                              (!offline_bench || cfg.show_hud_in_bench || online_mode || switcher_open || gfx_menu_open || show_f3 || cfg.show_fps_corner);

        ss::RaycastResult hover_hit{};
        if (online_mode && session.has_spawned && !switcher_open && !session.inv.any_window_open()) {
            const uint64_t cur_edit_ver = world.edit_version();
            const uint64_t cur_tick = session.ticks_sent;
            if ((t_frame_start - last_hover_ns >= 4000000ULL) ||
                cur_edit_ver != last_hover_edit_ver ||
                cur_tick != last_hover_tick ||
                std::fabs(yaw_deg - last_hover_yaw) > 0.05f ||
                std::fabs(pitch_deg - last_hover_pitch) > 0.05f) {
                const double hb = session.block_reach();
                const double he = session.entity_reach();
                double hx = 0.0, hy = 0.0, hz = 0.0;
                session.interpolated_eye_d(frame_alpha, hx, hy, hz);
                cached_hover_hit = ss::raycast_combat_d(
                    hx, hy, hz, yaw_deg, pitch_deg, hb, he, session.entity_id, world, session.entities, frame_alpha);
                last_hover_ns = t_frame_start;
                last_hover_edit_ver = cur_edit_ver;
                last_hover_tick = cur_tick;
                last_hover_yaw = yaw_deg;
                last_hover_pitch = pitch_deg;
            }
            hover_hit = cached_hover_hit;
        } else {
            last_hover_ns = 0;
        }

        // Outline the targeted block, so small or hidden shapes show what a click will hit
        ss::AABB outline{};
        bool has_outline = false;
        if (hover_hit.kind == ss::RaycastResult::Kind::BLOCK) {
            const uint16_t st = world.get_block_state(hover_hit.bx, hover_hit.by, hover_hit.bz);
            ss::SmallBoxList shape;
            if (!use_textured_world && palette.kind_for_state(st) != ss::BLK_KIND_AIR) {
                // The flat renderer draws every block as a full cube
                shape.push_back({static_cast<double>(hover_hit.bx), static_cast<double>(hover_hit.by),
                                 static_cast<double>(hover_hit.bz), hover_hit.bx + 1.0, hover_hit.by + 1.0,
                                 hover_hit.bz + 1.0});
            } else {
                ss::get_block_selection_boxes(hover_hit.bx, hover_hit.by, hover_hit.bz, st, &world, shape);
            }
            for (const ss::AABB& b : shape) {
                if (!has_outline) {
                    outline = b;
                    has_outline = true;
                    continue;
                }
                outline = {std::min(outline.min_x, b.min_x), std::min(outline.min_y, b.min_y), std::min(outline.min_z, b.min_z),
                           std::max(outline.max_x, b.max_x), std::max(outline.max_y, b.max_y), std::max(outline.max_z, b.max_z)};
            }
        }
        if (use_textured_world) {
            ss::TexturedFrameParams fp{};
            fp.eye = cam_eye;
            fp.view_proj = vp;
            fp.time_sec = t_anim_sec;
            fp.time_of_day = (online_mode && session.has_world_time)
                ? static_cast<float>(std::fmod(std::fabs(static_cast<double>(session.world_time)), 24000.0))
                : cfg.time_of_day;
            fp.render_dist_blocks = (max_rd_blocks > 0.0f) ? max_rd_blocks : 128.0f;
            fp.fxaa = cfg.fxaa;
            fp.clouds_enabled = cfg.clouds;
            fp.fog_enabled = cfg.fog;
            fp.shadow_res = cfg.effective_shadow_res();
            fp.dimension = online_mode ? session.dimension : 0;
            fp.mood_id = cfg.effective_mood_id();
        fp.bloom_enabled = cfg.effective_bloom();
        fp.skybox_mode = cfg.effective_skybox_mode();
            std::string active_weather = cfg.weather;
            if (online_mode && session.rain_strength > 0.1f && active_weather == "clear") active_weather = "rain";
            fp.wetness = (active_weather == "rain") ? (online_mode && session.rain_strength > 0.05f ? session.rain_strength : 0.85f) : 0.0f;
            fp.snow_amount = (active_weather == "snow") ? 0.85f : 0.0f;
            fp.hurt_vignette = (online_mode && t_frame_start < hurt_flash_until_ns) ? 0.85f : 0.0f;
            fp.low_hp_vignette = (online_mode && session.has_spawned && session.health < 6.0f)
                ? std::clamp((6.0f - session.health) / 6.0f, 0.0f, 1.0f) * 0.75f
                : 0.0f;
            const ss::Entity* self_ptr = online_mode ? session.entities.find(session.entity_id) : nullptr;
            const bool self_on_fire = self_ptr && self_ptr->on_fire;
            fp.on_fire_vignette = self_on_fire ? 0.50f : 0.0f;
            if (cfg.adaptive_fps && !cfg.render_scale_explicit) {
                if (ewma_gpu_ms > 13.0) {
                    ++adapt_slow_frames;
                    adapt_fast_frames = 0;
                    if (adapt_slow_frames >= 20) {
                        if (adaptive_scale >= 0.99f) {
                            adaptive_scale = 0.72f;
                        } else {
                            adaptive_scale = std::max(0.55f, adaptive_scale - 0.06f);
                        }
                        adapt_slow_frames = 0;
                    }
                } else if (ewma_gpu_ms < 8.5) {
                    ++adapt_fast_frames;
                    adapt_slow_frames = 0;
                    if (adapt_fast_frames >= 60) {
                        if (adaptive_scale >= 0.78f) {
                            adaptive_scale = 1.0f;
                        } else {
                            adaptive_scale = std::min(1.0f, adaptive_scale + 0.06f);
                        }
                        adapt_fast_frames = 0;
                    }
                } else {
                    adapt_slow_frames = 0;
                    adapt_fast_frames = 0;
                }
                fp.render_scale = adaptive_scale;
            } else {
                fp.render_scale = cfg.effective_render_scale(window.width(), window.height());
            }
            fp.fast_pvp = (cfg.quality == "pvp" || cfg.quality == "low");
            fp.occlusion_culling = cfg.occlusion_culling;
            fp.spherical_culling = cfg.spherical_culling;
            fp.rcas_sharpen = cfg.rcas_sharpen;
            fp.rcas_strength = cfg.rcas_strength;
            fp.pbr_maps = cfg.pbr_maps;
            tworld.set_target_fbo(window.target_fbo());
            fp.season_tint = season_tint_for(cfg.season);
            if (online_mode && cfg.mood == "natural" && cfg.season == "default") {
                const uint8_t bio = world.get_biome(static_cast<int>(std::floor(eye.x)), static_cast<int>(std::floor(eye.z)));
                if (bio == 11 || bio == 12 || bio == 13 || bio == 26 || bio == 30 || bio == 31) {
                    fp.snow_amount = std::max(fp.snow_amount, 0.40f);
                } else if (bio == 2 || bio == 17 || bio == 37) {
                    fp.season_tint = {1.06f, 1.01f, 0.92f};
                } else if (bio == 6 || bio == 134) {
                    fp.season_tint = {0.90f, 0.96f, 0.88f};
                }
            }
            fp.pbr_strength = cfg.pbr_strength;
            fp.wind_x = (active_weather == "rain") ? 1.85f : 1.0f;
            fp.wind_z = (active_weather == "rain") ? 0.85f : 0.45f;
            fp.player_pos = online_mode && session.has_spawned
                ? ss::Vec3{static_cast<float>(session.physics.pos_x),
                           static_cast<float>(session.physics.pos_y),
                           static_cast<float>(session.physics.pos_z)}
                : eye;
            const int ebb = world.get_block_state(static_cast<int>(std::floor(eye.x)),
                                                  static_cast<int>(std::floor(eye.y)),
                                                  static_cast<int>(std::floor(eye.z))) >> 4;
            fp.underwater = (ebb == 8 || ebb == 9);
            fp.in_lava = (ebb == 10 || ebb == 11);
            audio.set_underwater(fp.underwater);
            fp.win_w = window.width();
            fp.win_h = window.height();
            ss::EntityDynLight edl[4]{};
            const int16_t held_id = online_mode ? session.inv.held_item().id : -1;
            collect_dyn_lights(eye, held_id, online_mode ? &session.entities : nullptr,
                               frame_alpha, online_mode ? session.entity_id : -1,
                               cfg.dynamic_lights, fp.dyn_lights, edl, fp.dyn_light_count);

            if (online_mode) {
                static ss::Entity self_ent{};
                static int32_t last_self_eid = -1;
                const ss::Entity* self_override = nullptr;
                const bool show_self = (camera_mode != 0 || cfg.first_person_body);
                if (!session.has_spawned || session.entity_id != last_self_eid) {
                    self_ent = ss::Entity{};
                    last_self_eid = session.has_spawned ? session.entity_id : -1;
                }
                if (show_self && session.has_spawned) {
                    const float self_eye_h = live_input.sneak ? 1.54f : 1.62f;
                    const float sdt = std::clamp(static_cast<float>(dt_s), 0.001f, 0.1f);
                    const float k_sn = 1.0f - std::exp(-sdt * 14.0f);
                    const float k_sp = 1.0f - std::exp(-sdt * 10.0f);
                    const float k_by = 1.0f - std::exp(-sdt * 11.0f);
                    const float mv = static_cast<float>(std::hypot(session.physics.motion_x, session.physics.motion_z));
                    const bool sprinting_now = session.physics.is_sprinting && !live_input.sneak;
                    auto wrap_d = [](float d) {
                        while (d < -180.0f) d += 360.0f;
                        while (d >= 180.0f) d -= 360.0f;
                        return d;
                    };

                    self_ent.id = session.entity_id;
                    self_ent.kind = ss::Entity::Kind::PLAYER;
                    self_ent.prev_x = self_ent.pos_x = eye.x;
                    self_ent.pos_y = eye.y - self_eye_h;
                    self_ent.prev_y = self_ent.pos_y - static_cast<double>(session.physics.motion_y);
                    self_ent.prev_z = self_ent.pos_z = eye.z;
                    self_ent.prev_yaw = self_ent.yaw = yaw_deg;
                    self_ent.prev_head_yaw = self_ent.head_yaw = yaw_deg;
                    self_ent.pitch = pitch_deg;
                    if (!self_ent.body_yaw_init) {
                        self_ent.body_yaw = self_ent.prev_body_yaw = yaw_deg;
                        self_ent.body_yaw_init = true;
                        self_ent.prev_on_ground = session.physics.on_ground;
                    }
                    float tby = yaw_deg;
                    if (mv > 0.03f) {
                        const float move_yaw = static_cast<float>(std::atan2(-session.physics.motion_x, session.physics.motion_z) * (180.0 / 3.14159265358979323846));
                        const float diff = wrap_d(move_yaw - yaw_deg);
                        tby = yaw_deg + std::clamp(diff, -55.0f, 55.0f);
                    }
                    self_ent.prev_body_yaw = self_ent.body_yaw = self_ent.body_yaw + wrap_d(tby - self_ent.body_yaw) * k_by;

                    self_ent.sneaking = live_input.sneak;
                    self_ent.on_ground = session.physics.on_ground;
                    self_ent.using_item = session.is_using_item();
                    self_ent.use_ticks = self_ent.using_item ? session.item_use_ticks : 0;
                    self_ent.swing_ticks = (swing_anim > 0.0f) ? std::max(1, static_cast<int>(std::ceil((1.0f - swing_anim) * 6.0f))) : 0;
                    self_ent.prev_swing_progress = self_ent.swing_progress = swing_anim;
                    self_ent.prev_anim_sneak = self_ent.anim_sneak += ((live_input.sneak ? 1.0f : 0.0f) - self_ent.anim_sneak) * k_sn;
                    self_ent.prev_anim_sprint = self_ent.anim_sprint += ((sprinting_now ? 1.0f : 0.0f) - self_ent.anim_sprint) * k_sp;
                    self_ent.prev_on_ground = session.physics.on_ground;

                    // Same walk cycle other players get, advanced per frame instead of per tick
                    const float step = std::min(mv * 4.0f, 1.0f);
                    self_ent.limb_swing_amount += (step - self_ent.limb_swing_amount) * (1.0f - std::exp(-sdt * 10.0f));
                    self_ent.prev_limb_swing_amount = self_ent.limb_swing_amount;
                    self_ent.limb_swing += self_ent.limb_swing_amount * sdt * 20.0f;
                    self_ent.age_ticks = static_cast<int>(session.ticks_sent);
                    if (const ss::PlayerTextures* t = session.hud_state.player_textures(std::string_view(cfg.username))) self_ent.textures = *t;
                    self_ent.equipment_id[0] = session.inv.held_item().id;
                    self_ent.equipment_damage[0] = session.inv.held_item().damage;
                    self_ent.equipment_rgba[0] = session.inv.held_item().leather_color;
                    self_ent.equipment_enchant_mask = session.inv.held_item().enchanted ? 1u : 0u;
                    for (int s = 0; s < 4; ++s) {
                        const ss::ItemStack& ar = session.inv.player_slots[static_cast<size_t>(5 + s)];
                        const int eq_i = 4 - s;
                        if (!ar.empty()) {
                            self_ent.equipment_id[eq_i] = ar.id;
                            self_ent.equipment_damage[eq_i] = ar.damage;
                            self_ent.equipment_rgba[eq_i] = ar.leather_color;
                            if (ar.enchanted) self_ent.equipment_enchant_mask |= static_cast<uint8_t>(1u << eq_i);
                        } else {
                            self_ent.equipment_id[eq_i] = -1;
                        }
                    }
                    self_override = &self_ent;
                }
                const ss::Frustum cur_frustum = ss::Frustum::from_view_proj(vp);
                entity_renderer.prepare_entities(&cur_frustum, cam_eye, session.entities, frame_alpha,
                                                 session.entity_id, online_slot, &world, &palette,
                                                 cfg.entity_culling, cfg.render_distance, t_anim_sec,
                                                 cfg.capes, cfg.bendy_limbs, self_override,
                                                 (camera_mode == 0 && cfg.first_person_body));
            }
            ss::Mat4 lvp{};
            const bool want_ent_shadow = online_mode && (entity_renderer.last_shadow_box_count() > 0u);
            if (tworld.prepare_shadows(fp, want_ent_shadow, lvp)) {
                entity_renderer.draw_shadow(lvp, online_slot);
                tworld.end_entity_shadow_pass();
            }
            ss::SmallBoxList crack_shape;
            if (online_mode && session.is_digging && session.dig_progress > 0.0f) {
                ss::get_block_selection_boxes(session.dig_x, session.dig_y, session.dig_z,
                                              world.get_block_state(session.dig_x, session.dig_y, session.dig_z), &world, crack_shape);
            }
            tworld.set_block_crack(crack_shape, session.dig_progress);
            tworld.set_block_outline(has_outline ? &outline : nullptr);
            ss::TexturedRenderStats trs = tworld.begin_hdr_pass(fp);
            const auto& wl = tworld.last_lighting();
            ss::EntityLightParams elp{wl.sun_dir, wl.sun_col, wl.sky_zen, wl.sky_hor, wl.ground_col, wl.fog_inv, wl.fog_bias};
            elp.shadows_active = wl.shadows_active;
            elp.shadow_tex = tworld.shadow_tex();
            elp.light_vp = wl.light_vp;
            for (int i = 0; i < fp.dyn_light_count; ++i) elp.dyn_lights[i] = edl[i];
            elp.dyn_light_count = fp.dyn_light_count;
            elp.capes_enabled = cfg.capes;
            elp.day_factor = wl.day_factor;
            elp.direct_exp = tworld.direct_exposure();
            if (online_mode) {
                entity_renderer.draw_prepared(vp, cam_eye, online_slot, &elp);
                entity_renderer.draw_items(vp, cam_eye, elp, t_anim_sec);
            }
            const ss::Vec3 cfwd = ss::normalize(ss::mc_look_vector(cam_yaw, cam_pitch));
            const ss::Vec3 cright = mc_look_right(cam_yaw);
            const ss::Vec3 cup = ss::normalize(ss::cross(cright, cfwd));
            particles.update_and_render(vp, cam_eye, cright, cup, &world, active_weather,
                                        wl.day_factor, cfg.effective_particle_level(),
                                        static_cast<float>(dt_s), t_anim_sec, online_slot,
                                        fp.wind_x, fp.wind_z, fp.underwater, tworld.direct_exposure());
            tworld.draw_translucent_pass(fp, trs);
            // Resolve HDR FIRST so hdr_depth_tex_ stays intact for lens-flare occlusion AND hand draws at native res!
            tworld.resolve_hdr(fp, trs, window.target_fbo());
            if (online_mode && camera_mode == 0 && !switcher_open && !gfx_menu_open && !session.inv.any_window_open()) {
                const ss::ItemStack& held = session.inv.held_item();
                ss::FirstPersonHandState hst{};
                hst.item_id = held.id;
                hst.damage = held.damage;
                hst.dye_rgba = held.leather_color;
                hst.enchanted = held.enchanted;
                hst.equip_progress = equip_progress;
                hst.swing_progress = swing_anim;
                hst.use_kind = session.is_using_item() ? session.active_use_kind : ss::ItemUseKind::NONE;
                hst.use_ticks = static_cast<float>(session.item_use_ticks);
                hst.use_max_ticks = static_cast<float>(std::max(1, session.item_use_max_ticks));
                hst.walk_bob = walk_bob_phase;
                hst.sway_yaw = sway_yaw;
                hst.sway_pitch = sway_pitch;
                hst.anim_time_sec = t_anim_sec;
                hst.anim_17 = cfg.anim_17;
                hst.hand_scale = cfg.hand_scale;
                hst.invisible = self_ptr && self_ptr->invisible;
                hst.on_fire = self_on_fire;
                hst.low_fire = cfg.low_fire;
                hst.hurt = (t_frame_start < hurt_flash_until_ns) ? 0.85f : 0.0f;
                if (!cfg.debug_hand_pose.empty()) {
                    hst.equip_progress = 0.0f;
                    if (cfg.debug_hand_pose == "idle")          { hst.item_id = 276; hst.damage = 0; hst.use_kind = ss::ItemUseKind::NONE; hst.swing_progress = 0.0f; }
                    else if (cfg.debug_hand_pose == "blockhit") { hst.item_id = 276; hst.damage = 0; hst.use_kind = ss::ItemUseKind::SWORD_BLOCK; hst.swing_progress = 0.08f; }
                    else if (cfg.debug_hand_pose == "eat")      { hst.item_id = 322; hst.damage = 0; hst.use_kind = ss::ItemUseKind::GOLDEN_APPLE; hst.use_ticks = 14.0f; hst.use_max_ticks = 32.0f; }
                    else if (cfg.debug_hand_pose == "bow")      { hst.item_id = 261; hst.damage = 0; hst.use_kind = ss::ItemUseKind::BOW; hst.use_ticks = 16.0f; hst.use_max_ticks = 20.0f; }
                    else if (cfg.debug_hand_pose == "rod")      { hst.item_id = 346; hst.damage = 0; hst.use_kind = ss::ItemUseKind::NONE; }
                    else if (cfg.debug_hand_pose == "block")    { hst.item_id = 2;   hst.damage = 0; hst.use_kind = ss::ItemUseKind::NONE; }
                    else if (cfg.debug_hand_pose == "empty")    { hst.item_id = -1;  hst.use_kind = ss::ItemUseKind::NONE; }
                }
                ss::EntityLightParams hand_elp = elp;
                hand_elp.direct_exp = tworld.last_exposure();
                if (const ss::PlayerTextures* t = session.hud_state.player_textures(std::string_view(cfg.username))) hst.textures = *t;
                hst.item_name = held.display_name;
                {
                    const int lx = static_cast<int>(std::floor(eye.x)), ly = static_cast<int>(std::floor(eye.y)), lz = static_cast<int>(std::floor(eye.z));
                    const float lv = static_cast<float>(std::max(world.get_sky_light(lx, ly, lz), world.get_block_light(lx, ly, lz))) / 15.0f;
                    hst.light = 0.10f + 0.90f * lv * lv;
                }
                entity_renderer.render_first_person_hand(window.width(), window.height(), hst, hand_elp, &palette);
            }
            rm.draw_calls = trs.draw_calls;
            rm.visible_sections = trs.visible_sections;
            last_quads_drawn = trs.quads_drawn;
            last_quads_hidden = trs.quads_hidden;
            rm.gpu_elapsed_ns = trs.gpu_elapsed_ns;
            rm.cpu_submit_ns = trs.cpu_submit_ns;
            last_vis_sections = trs.visible_sections;
            hud_2d_state = false;
        } else {
            rm = renderer.begin_world_pass(
                eye, vp, cfg.occlusion_culling, &world_pass_t0, max_rd_blocks, window.target_fbo());
            if (online_mode) {
                entity_renderer.render(
                    vp, renderer.last_frustum(), eye, session.entities, frame_alpha,
                    cfg.blobbies, session.entity_id, renderer.current_slot(),
                    &world, &palette, cfg.entity_culling, cfg.render_distance);
                if (entity_renderer.last_box_count() > 0u) {
                    renderer.invalidate_gl_state();
                }
            }
            hud_2d_state = renderer.end_world_pass(rm, world_pass_t0, draw_hud, window.target_fbo());
            last_vis_sections = rm.visible_sections;
        }
        last_draw_calls = rm.draw_calls;
        if (rm.gpu_elapsed_ns > 0) {
            live_gpu_ms = static_cast<double>(rm.gpu_elapsed_ns) * 1e-6;
        }

        if (draw_hud) {
            const uint32_t hud_slot = use_textured_world ? online_slot : renderer.current_slot();
            hud.begin_frame(hud_slot);
            if (online_mode && cfg.low_fire) {
                const ss::Entity* me_f = session.entities.find(session.entity_id);
                if (me_f && me_f->on_fire) {
                    const float fw = static_cast<float>(window.width());
                    const float fh = static_cast<float>(window.height());
                    const float strip_h = fh * 0.16f;
                    const int cols = 20;
                    const float cw = fw / static_cast<float>(cols);
                    for (int i = 0; i < cols; ++i) {
                        const float flick = 0.65f + 0.35f * std::sin(t_anim_sec * 16.0f + static_cast<float>(i) * 1.7f);
                        const float hh = strip_h * flick;
                        hud.push_rect(static_cast<float>(i) * cw, fh - hh, cw + 1.0f, hh, 0x990066FFu);
                        hud.push_rect(static_cast<float>(i) * cw + cw * 0.2f, fh - hh * 0.62f, cw * 0.6f, hh * 0.62f, 0xAA22DDFFu);
                    }
                }
            }
            if (online_mode && t_frame_start < hurt_flash_until_ns) {
                const float fw = static_cast<float>(window.width());
                const float fh = static_cast<float>(window.height());
                constexpr uint32_t kHurtEdge = 0x772222EEu;
                hud.push_rect(0.0f, 0.0f, fw, 3.0f, kHurtEdge);
                hud.push_rect(0.0f, fh - 3.0f, fw, 3.0f, kHurtEdge);
                hud.push_rect(0.0f, 3.0f, 3.0f, fh - 6.0f, kHurtEdge);
                hud.push_rect(fw - 3.0f, 3.0f, 3.0f, fh - 6.0f, kHurtEdge);
            }
            if (!switcher_open && !gfx_menu_open && !(online_mode && session.inv.any_window_open())) {
                uint32_t cross_col = 0xE6FFFFFFu;
                if (hover_hit.kind == ss::RaycastResult::Kind::ENTITY) {
                    cross_col = 0xFF4444FFu;
                } else if (online_mode && t_frame_start < hit_flash_until_ns) {
                    cross_col = 0xFF44EEFFu;
                }
                const float gap_ext = (swing_anim > 0.0f) ? (std::sin(swing_anim * 3.14159f) * 3.5f) : 0.0f;
                draw_dynamic_crosshair(hud, window.width(), window.height(), cross_col, gap_ext);
                if (online_mode && t_frame_start < hit_flash_until_ns) {
                    hud.push_hitmarker(window.width(), window.height(), 0xFF33EEFFu);
                }

                if (online_mode && session.is_digging) {
                    const float p = std::clamp(session.dig_progress, 0.0f, 1.0f);
                    const float bw = 44.0f;
                    const float bx = std::floor((static_cast<float>(window.width()) - bw) * 0.5f);
                    const float by = std::floor(static_cast<float>(window.height()) * 0.5f) + 12.0f;
                    hud.push_rect(bx, by, bw, 5.0f, 0xAA101010u);
                    hud.push_rect(bx + 1.0f, by + 1.0f, (bw - 2.0f) * p, 3.0f, 0xFF44BBFFu);
                } else if (online_mode && session.is_using_item()) {
                    const float bw = 44.0f;
                    const float bx = std::floor((static_cast<float>(window.width()) - bw) * 0.5f);
                    const float by = std::floor(static_cast<float>(window.height()) * 0.5f) + 12.0f;
                    if (session.active_use_kind == ss::ItemUseKind::BOW) {
                        const float charge = std::clamp(static_cast<float>(session.item_use_ticks) / 20.0f, 0.0f, 1.0f);
                        const uint32_t col = (charge >= 1.0f) ? 0xFF44FF44u : 0xFF44DDFFu;
                        hud.push_rect(bx, by, bw, 5.0f, 0xAA101010u);
                        hud.push_rect(bx + 1.0f, by + 1.0f, (bw - 2.0f) * charge, 3.0f, col);
                    } else if (session.active_use_kind == ss::ItemUseKind::FOOD ||
                               session.active_use_kind == ss::ItemUseKind::GOLDEN_APPLE ||
                               session.active_use_kind == ss::ItemUseKind::DRINK) {
                        const float prog = std::clamp(static_cast<float>(session.item_use_ticks) / 32.0f, 0.0f, 1.0f);
                        hud.push_rect(bx, by, bw, 5.0f, 0xAA101010u);
                        hud.push_rect(bx + 1.0f, by + 1.0f, (bw - 2.0f) * prog, 3.0f, 0xFF44DDFFu);
                    } else if (session.active_use_kind == ss::ItemUseKind::SWORD_BLOCK) {
                        hud.push_rect(bx + 14.0f, by, 16.0f, 3.0f, 0xFFFFDD66u);
                    }
                }
            }

            if (online_mode && !switcher_open) {
                auto argb_to_hud_abgr = [](uint32_t argb) -> uint32_t {
                    const uint32_t a = (argb >> 24) & 0xFFu;
                    const uint32_t r = (argb >> 16) & 0xFFu;
                    const uint32_t g = (argb >> 8) & 0xFFu;
                    const uint32_t b = argb & 0xFFu;
                    return (a << 24) | (b << 16) | (g << 8) | r;
                };
                auto readable_tag_abgr = [](uint32_t argb) -> uint32_t {
                    uint32_t r = (argb >> 16) & 0xFFu;
                    uint32_t g = (argb >> 8) & 0xFFu;
                    uint32_t b = argb & 0xFFu;
                    if (r + g + b < 210u) {
                        r = std::max(r, 90u);
                        g = std::max(g, 90u);
                        b = std::max(b, 90u);
                    }
                    return 0xFF000000u | (b << 16) | (g << 8) | r;
                };
                auto armor_pip_argb = [](const ss::Entity& pe, int slot) -> uint32_t {
                    if (pe.equipment_rgba[slot] != 0) return pe.equipment_rgba[slot];
                    const int16_t id = pe.equipment_id[slot];
                    if (id >= 298 && id <= 301) return 0xFF945C2Eu;
                    if (id >= 302 && id <= 305) return 0xFF6B7380u;
                    if (id >= 306 && id <= 309) return 0xFFE6ECF2u;
                    if (id >= 310 && id <= 313) return 0xFF38EBE0u;
                    if (id >= 314 && id <= 317) return 0xFFFCE03Du;
                    return ss::item_meta_for(id, pe.equipment_damage[slot]).rgba;
                };

                int nametags_drawn = 0;
                char fallback_tag[24]{};
                for (const ss::Entity* ent_ptr : entity_renderer.visible_nametags()) {
                    if (nametags_drawn >= 48) break;
                    const ss::Entity& ent = *ent_ptr;
                    const int32_t eid = ent.id;

                    std::string_view tag;
                    float y_off = ent.height + 0.35f;
                    uint32_t bg_col = 0x77000000u;
                    uint32_t tag_argb = 0;
                    bool show_armor_pips = false;

                    if (ent.kind == ss::Entity::Kind::PLAYER) {
                        if (!ent.cached_nametag.empty()) {
                            tag = ent.cached_nametag;
                        } else if (!ent.name.empty()) {
                            tag = ent.name;
                        } else {
                            std::snprintf(fallback_tag, sizeof(fallback_tag), "P#%d", eid);
                            tag = fallback_tag;
                        }
                        tag_argb = ent.team_rgba;
                        if (tag_argb == 0) {
                            for (int slot : {3, 4, 2, 1}) {
                                if (ent.equipment_rgba[slot] != 0) {
                                    tag_argb = ent.equipment_rgba[slot];
                                    break;
                                }
                            }
                        }
                        for (int slot = 1; slot <= 4; ++slot) {
                            if (ent.equipment_id[slot] > 0) {
                                show_armor_pips = true;
                                break;
                            }
                        }
                    } else if (ent.kind == ss::Entity::Kind::ARMOR_STAND) {
                        tag = ent.name;
                        y_off = ent.armor_stand_marker ? 0.25f : (ent.height + 0.20f);
                        bg_col = 0x66000000u;
                    } else if (ent.kind == ss::Entity::Kind::MOB) {
                        tag = ent.name;
                        y_off = ent.height + 0.30f;
                    } else {
                        continue;
                    }

                    const ss::Vec3 ep = ent.interpolated_pos(frame_alpha);
                    const float nx = ep.x, ny = ep.y + y_off, nz = ep.z;
                    const float cw = vp.m[3] * nx + vp.m[7] * ny + vp.m[11] * nz + vp.m[15];
                    if (cw <= 0.1f) continue;
                    const float cx = (vp.m[0] * nx + vp.m[4] * ny + vp.m[8] * nz + vp.m[12]) / cw;
                    const float cy = (vp.m[1] * nx + vp.m[5] * ny + vp.m[9] * nz + vp.m[13]) / cw;
                    if (std::abs(cx) < 0.98f && std::abs(cy) < 0.98f) {
                        const float bar_pad = (tag_argb != 0) ? 3.0f : 0.0f;
                        const float tw = hud.text_width(tag) + 8.0f + bar_pad;
                        const float center_x = (cx * 0.5f + 0.5f) * static_cast<float>(window.width());
                        const float sx = std::floor(center_x - tw * 0.5f);
                        const float sy = std::floor((0.5f - cy * 0.5f) * static_cast<float>(window.height()) - 12.0f);
                        hud.push_rect(sx, sy, tw, 13.0f, bg_col);
                        if (tag_argb != 0) {
                            hud.push_rect(sx, sy, 3.0f, 13.0f, argb_to_hud_abgr(tag_argb));
                        }
                        const uint32_t text_abgr = (tag_argb != 0) ? readable_tag_abgr(tag_argb) : 0xFFFFFFFFu;
                        hud.push_text(sx + 4.0f + bar_pad, sy + 3.0f, 1.0f, text_abgr, tag);
                        if (show_armor_pips) {
                            const float px0 = std::floor(center_x - 14.5f);
                            const float py0 = sy + 14.0f;
                            hud.push_rect(px0, py0, 29.0f, 6.0f, 0x88000000u);
                            constexpr int kSlots[4] = {4, 3, 2, 1};
                            for (int idx = 0; idx < 4; ++idx) {
                                const int slot = kSlots[idx];
                                const float px = px0 + 1.0f + static_cast<float>(idx) * 7.0f;
                                if (ent.equipment_id[slot] > 0) {
                                    hud.push_rect(px, py0 + 1.0f, 6.0f, 4.0f, argb_to_hud_abgr(armor_pip_argb(ent, slot)));
                                    if ((ent.equipment_enchant_mask & static_cast<uint8_t>(1u << slot)) != 0u) {
                                        hud.push_rect(px, py0 + 1.0f, 6.0f, 1.0f, 0xFFFF66CCu);
                                    }
                                } else {
                                    hud.push_rect(px, py0 + 1.0f, 6.0f, 4.0f, 0x66282828u);
                                }
                            }
                        }
                        ++nametags_drawn;
                    }
                }
                // UI-05: world-space sign labels (S33 UpdateSign) within 24m
                for (const auto& [skey, sg] : session.world_signs) {
                    (void)skey;
                    const float sxw = static_cast<float>(sg.x) + 0.5f;
                    const float syw = static_cast<float>(sg.y) + 1.05f;
                    const float szw = static_cast<float>(sg.z) + 0.5f;
                    const float ddx = sxw - eye.x, ddy = syw - eye.y, ddz = szw - eye.z;
                    if (ddx * ddx + ddy * ddy + ddz * ddz > 576.0f) continue;
                    const float cw = vp.m[3] * sxw + vp.m[7] * syw + vp.m[11] * szw + vp.m[15];
                    if (cw <= 0.1f) continue;
                    const float cx = (vp.m[0] * sxw + vp.m[4] * syw + vp.m[8] * szw + vp.m[12]) / cw;
                    const float cy = (vp.m[1] * sxw + vp.m[5] * syw + vp.m[9] * szw + vp.m[13]) / cw;
                    if (std::abs(cx) < 0.95f && std::abs(cy) < 0.95f) {
                        const float tw = hud.text_width(sg.text) + 10.0f;
                        const float px = std::floor((cx * 0.5f + 0.5f) * static_cast<float>(window.width()) - tw * 0.5f);
                        const float py = std::floor((0.5f - cy * 0.5f) * static_cast<float>(window.height()) - 12.0f);
                        hud.push_rect(px - 1.0f, py - 1.0f, tw + 2.0f, 15.0f, 0xCC4A6E8Cu);
                        hud.push_rect(px, py, tw, 13.0f, 0xDD1A242Eu);
                        hud.push_text(px + 5.0f, py + 3.0f, 1.0f, 0xFFEEFFFFu, sg.text);
                    }
                }
            }

            const bool need_status_text = (online_mode && !cfg.show_pvp_hud);
            const ss::NetStats ns = need_status_text ? session.net_stats() : ss::NetStats{};
            if (online_mode && session.hud_state.tab_version != cached_tab_ver) {
                cached_tab_ver = session.hud_state.tab_version;
                cached_tab_ping = session.hud_state.lookup_self_ping(cfg.username);
            }
            int32_t self_ping = online_mode ? cached_tab_ping : 0;
            if (online_mode && self_ping < 0) {
                self_ping = need_status_text ? ns.tcp_rtt_ms : session.net_tcp_rtt_ms();
            }
            const int fps_i = static_cast<int>(std::llround(live_fps));
            const int gpu_c = static_cast<int>(std::llround(live_gpu_ms * 100.0));
            const int lmb_cps = online_mode ? session.combat.lmb_cps(t_frame_start) : 0;
            const int rmb_cps = online_mode ? session.combat.rmb_cps(t_frame_start) : 0;
            const size_t cur_chunks = online_mode ? world.chunk_count() : 0u;
            const uint64_t cur_quads = online_mode ? (use_textured_world ? tworld.total_quads() : renderer.total_quads()) : 0u;
            const bool need_reformat =
                cfg.show_coords ||
                fps_i != cached_fps_i ||
                gpu_c != cached_gpu_c ||
                rm.visible_sections != cached_vis ||
                self_ping != cached_ping ||
                lmb_cps != cached_lmb_cps ||
                rmb_cps != cached_rmb_cps ||
                cur_chunks != cached_chunks ||
                cur_quads != cached_quads ||
                online_mode != cached_online ||
                cfg.show_pvp_hud != cached_pvp_hud ||
                (online_mode && !cfg.show_pvp_hud && ns.status_text != cached_status_text);
            if (need_reformat) {
                cached_fps_i = fps_i;
                cached_gpu_c = gpu_c;
                cached_vis = rm.visible_sections;
                cached_ping = self_ping;
                cached_lmb_cps = lmb_cps;
                cached_rmb_cps = rmb_cps;
                cached_chunks = cur_chunks;
                cached_quads = cur_quads;
                cached_online = online_mode;
                cached_pvp_hud = cfg.show_pvp_hud;
                if (online_mode && !cfg.show_pvp_hud) cached_status_text = ns.status_text;

                if (online_mode && cfg.show_pvp_hud) {
                    if (cfg.show_coords) {
                        std::snprintf(cached_info_line, sizeof(cached_info_line),
                                      "FPS %.0f | %dms | XYZ %.1f %.1f %.1f (%s) | CPS %d|%d",
                                      live_fps, self_ping,
                                      eye.x, eye.y - 1.62f, eye.z, mc_cardinal_dir(yaw_deg),
                                      lmb_cps, rmb_cps);
                    } else {
                        std::snprintf(cached_info_line, sizeof(cached_info_line),
                                      "FPS %.0f | %dms | CPS %d|%d",
                                      live_fps, self_ping, lmb_cps, rmb_cps);
                    }
                } else if (online_mode) {
                    if (cfg.show_coords) {
                        std::snprintf(cached_info_line, sizeof(cached_info_line),
                                      "FPS %.0f | %s | C:%zu Q:%llu V:%u | XYZ %.1f %.1f %.1f",
                                      live_fps, ns.status_text.c_str(), cur_chunks,
                                      static_cast<unsigned long long>(cur_quads),
                                      rm.visible_sections, eye.x, eye.y - 1.62f, eye.z);
                    } else {
                        std::snprintf(cached_info_line, sizeof(cached_info_line),
                                      "FPS %.0f | %s | C:%zu Q:%llu V:%u",
                                      live_fps, ns.status_text.c_str(), cur_chunks,
                                      static_cast<unsigned long long>(cur_quads),
                                      rm.visible_sections);
                    }
                } else {
                    if (cfg.show_coords) {
                        std::snprintf(cached_info_line, sizeof(cached_info_line),
                                      "FPS %.0f | gpu %.2f ms | vis %u | XYZ %.1f %.1f %.1f",
                                      live_fps, live_gpu_ms, rm.visible_sections, eye.x, eye.y, eye.z);
                    } else {
                        std::snprintf(cached_info_line, sizeof(cached_info_line),
                                      "FPS %.0f | gpu %.2f ms | vis %u",
                                      live_fps, live_gpu_ms, rm.visible_sections);
                    }
                }
                cached_info_w = hud.text_width(cached_info_line) + 12.0f;
            }
            const HudThemeColors hud_th = hud_theme_colors(cfg.hud_theme);
            hud.push_rect(8.0f, 8.0f, cached_info_w, 16.0f, hud_th.panel_bg & 0xAAFFFFFFu);
            hud.push_text(14.0f, 12.0f, 1.0f, 0xFFFFFFFFu, cached_info_line);

            if (online_mode) {
                constexpr float kHbSlot = 36.0f;
                constexpr float kHbGap = 3.0f;
                const bool vanilla_hud = cfg.hud_theme == "vanilla" && hud.gui().has_sprites;
                const uint32_t gui_s = static_cast<uint32_t>(cfg.gui_scale);
                const float hb_w = vanilla_hud ? 182.0f * static_cast<float>(gui_s) : 9.0f * kHbSlot + 8.0f * kHbGap + 8.0f;
                const float hb_x = std::floor((static_cast<float>(window.width()) - hb_w) * 0.5f);
                const float hb_y = static_cast<float>(window.height()) - (vanilla_hud ? 22.0f * static_cast<float>(gui_s) : 44.0f);

                if (cfg.show_pvp_hud && !switcher_open) {
                    if (cfg.show_keystrokes) {
                        const float kx = 8.0f;
                        const float ky = 30.0f;
                        draw_key_box(hud, kx + 28.0f, ky, 26.0f, 22.0f, window.is_key_down(KEY_W), "W");
                        draw_key_box(hud, kx,         ky + 24.0f, 26.0f, 22.0f, window.is_key_down(KEY_A), "A");
                        draw_key_box(hud, kx + 28.0f, ky + 24.0f, 26.0f, 22.0f, window.is_key_down(KEY_S), "S");
                        draw_key_box(hud, kx + 56.0f, ky + 24.0f, 26.0f, 22.0f, window.is_key_down(KEY_D), "D");
                        draw_key_box(hud, kx,         ky + 48.0f, 40.0f, 18.0f, window.is_mouse_button_down(BTN_LEFT), "LMB");
                        draw_key_box(hud, kx + 42.0f, ky + 48.0f, 40.0f, 18.0f, window.is_mouse_button_down(BTN_RIGHT), "RMB");
                        draw_key_box(hud, kx,         ky + 68.0f, 82.0f, 16.0f, window.is_key_down(KEY_SPACE), "SPACE");
                    }

                    // Worn armor display (left column, hidden by default; opt-in via --armor-hud)
                    if (cfg.show_armor_hud) {
                        float ay = cfg.show_keystrokes ? 122.0f : 32.0f;
                        for (int s = 5; s <= 8; ++s) {
                            const ss::ItemStack& ast = session.inv.player_slots[static_cast<size_t>(s)];
                            if (!ast.empty()) {
                                hud.push_rect(8.0f, ay, 34.0f, 34.0f, 0x88101010u);
                                draw_item_tile(hud, item_atlas, 8.0f, ay, 34.0f, ast);
                                ay += 36.0f;
                            }
                        }
                    }

                    // Compact Scoreboard Sidebar (disabled by default; toggle with F7 or --scoreboard)
                    if (scoreboard_visible) {
                        if (session.hud_state.sidebar_version != cached_sb_ver) {
                            cached_sb_ver = session.hud_state.sidebar_version;
                            session.hud_state.build_sidebar(cached_sb_title, cached_sb_lines);
                        }
                        const std::string& sb_title = cached_sb_title;
                        const std::vector<ss::SidebarLine>& sb_lines = cached_sb_lines;
                        if (!sb_lines.empty()) {
                            const float sc = 0.75f;
                            const float adv = 8.0f * sc;
                            const float row_h = 10.0f;
                            size_t max_ch = sb_title.size();
                            for (const auto& sl : sb_lines) {
                                max_ch = std::max(max_ch, sl.text.size() + (cfg.scoreboard_numbers ? 4u : 0u));
                            }
                            max_ch = std::clamp<size_t>(max_ch, 10u, 24u);
                            const float sb_w = static_cast<float>(max_ch) * adv + 12.0f;
                            const float sb_h = static_cast<float>(sb_lines.size() + 1u) * row_h + 8.0f;
                            const float sb_x = static_cast<float>(window.width()) - sb_w - 8.0f;
                            const float sb_y = std::floor((static_cast<float>(window.height()) - sb_h) * 0.5f);
                            hud.push_rect(sb_x, sb_y, sb_w, 12.0f, 0x66000000u);
                            hud.push_text(sb_x + 6.0f, sb_y + 3.0f, sc, 0xFF55EEFFu, sb_title);
                            hud.push_rect(sb_x, sb_y + 12.0f, sb_w, sb_h - 12.0f, 0x44000000u);
                            for (size_t i = 0; i < sb_lines.size(); ++i) {
                                std::string_view ltxt = sb_lines[i].text;
                                if (ltxt.size() > 22u) ltxt = ltxt.substr(0, 22u);
                                const float ly = sb_y + 14.0f + static_cast<float>(i) * row_h;
                                hud.push_text(sb_x + 6.0f, ly, sc, 0xFFFFFFFFu, ltxt);
                                if (cfg.scoreboard_numbers) {
                                    char scb[16];
                                    std::snprintf(scb, sizeof(scb), "%d", sb_lines[i].score);
                                    const float scx = sb_x + sb_w - 5.0f - hud.text_width(scb, sc);
                                    hud.push_text(scx, ly, sc, 0xFF5555FFu, scb);
                                }
                            }
                        }
                    }

                    // Tab List overlay on KEY_TAB
                    if (window.is_key_down(KEY_TAB) && !session.inv.any_window_open() && !session.is_chat_open()) {
                        const size_t n_tab = std::min<size_t>(session.hud_state.tab_players.size(), 16u);
                        const float tw = 420.0f;
                        const float th = 32.0f + static_cast<float>(std::max<size_t>(1u, n_tab)) * 16.0f +
                                         (session.hud_state.tab_header.empty() ? 0.0f : 16.0f) +
                                         (session.hud_state.tab_footer.empty() ? 0.0f : 16.0f);
                        const float tx = std::floor((static_cast<float>(window.width()) - tw) * 0.5f);
                        const float ty = 32.0f;
                        hud.push_rect(tx, ty, tw, th, 0xCC0D1016u);
                        float ry = ty + 8.0f;
                        if (!session.hud_state.tab_header.empty()) {
                            hud.push_text(tx + 12.0f, ry, 1.0f, 0xFFFFCC88u, session.hud_state.tab_header);
                            ry += 16.0f;
                        }
                        for (size_t i = 0; i < n_tab; ++i) {
                            const auto& tp = session.hud_state.tab_players[i];
                            const std::string& nm = tp.display_name.empty() ? tp.name : tp.display_name;
                            hud.push_rect(tx + 8.0f, ry, tw - 16.0f, 14.0f, 0x55222A36u);
                            hud.push_text(tx + 12.0f, ry + 3.0f, 1.0f, 0xFFFFFFFFu, nm);
                            char pb[16];
                            std::snprintf(pb, sizeof(pb), "%dms", tp.ping_ms);
                            const uint32_t pcol = (tp.ping_ms < 60) ? 0xFF55FF55u : ((tp.ping_ms < 130) ? 0xFF55FFFFu : 0xFF5555FFu);
                            hud.push_text(tx + tw - 12.0f - hud.text_width(pb), ry + 3.0f, 1.0f, pcol, pb);
                            ry += 16.0f;
                        }
                        if (!session.hud_state.tab_footer.empty()) {
                            hud.push_text(tx + 12.0f, ry + 2.0f, 1.0f, 0xFFAAAAAAu, session.hud_state.tab_footer);
                        }
                    }

                    // ActionBar & Title banners
                    if (t_frame_start < session.hud_state.actionbar_until_ns && !session.hud_state.actionbar_text.empty()) {
                        const std::string& ab = session.hud_state.actionbar_text;
                        const float aw = hud.text_width(ab) + 16.0f;
                        const float ax = std::floor((static_cast<float>(window.width()) - aw) * 0.5f);
                        const float ay_bar = static_cast<float>(window.height()) - (vanilla_hud ? 72.0f * static_cast<float>(gui_s) : 106.0f);
                        hud.push_rect(ax, ay_bar, aw, 16.0f, 0x88000000u);
                        hud.push_text(ax + 8.0f, ay_bar + 4.0f, 1.0f, 0xFF88FF88u, ab);
                    }
                    if (t_frame_start < session.hud_state.title_until_ns && !session.hud_state.title_text.empty()) {
                        const std::string& tt = session.hud_state.title_text;
                        const float ttx = std::floor((static_cast<float>(window.width()) - hud.text_width(tt, 2.0f)) * 0.5f);
                        const float tty = std::floor(static_cast<float>(window.height()) * 0.34f);
                        hud.push_text(ttx, tty, 2.0f, 0xFF55EEFFu, tt);
                        if (!session.hud_state.subtitle_text.empty()) {
                            const std::string& stt = session.hud_state.subtitle_text;
                            const float stx = std::floor((static_cast<float>(window.width()) - hud.text_width(stt)) * 0.5f);
                            hud.push_text(stx, tty + 24.0f, 1.0f, 0xFFFFFFFFu, stt);
                        }
                    }
                }

                // Transparent chat bounded strictly left of 1st hotbar slot
                const float chat_max_w = std::max(120.0f, hb_x - 16.0f);
                const size_t chat_max_cols = std::max<size_t>(12u, static_cast<size_t>(chat_max_w / 6.5f));
                static uint64_t s_chat_change_ns = 0;
                if (session.chat_version() != cached_chat_ver || chat_max_cols != cached_chat_cols) {
                    if (session.chat_version() != cached_chat_ver) s_chat_change_ns = t_frame_start;
                    cached_chat_ver = session.chat_version();
                    cached_chat_cols = chat_max_cols;
                    wrap_chat_lines(session.chat_log(), chat_max_cols, 10u, wrapped_chat);
                }
                const double chat_age_s = (s_chat_change_ns > 0 && t_frame_start >= s_chat_change_ns)
                    ? static_cast<double>(t_frame_start - s_chat_change_ns) * 1e-9 : 0.0;
                const float chat_ease = std::clamp(static_cast<float>(chat_age_s / 0.18), 0.0f, 1.0f);
                const float chat_slide_x = (1.0f - (1.0f - (1.0f - chat_ease) * (1.0f - chat_ease))) * -14.0f;
                const float chat_fade = session.is_chat_open() ? 1.0f
                    : std::clamp(1.0f - (static_cast<float>(chat_age_s) - 9.0f) / 3.0f, 0.25f, 1.0f);
                const uint32_t chat_a = static_cast<uint32_t>(std::clamp(chat_fade * 255.0f, 0.0f, 255.0f));
                const float chat_bottom = static_cast<float>(window.height()) - 38.0f;
                const float row_h = 11.0f;
                for (size_t row = 0; row < wrapped_chat.size(); ++row) {
                    const float ry = chat_bottom - static_cast<float>(wrapped_chat.size() - row) * row_h;
                    const float rx = (row + 1u == wrapped_chat.size() ? chat_slide_x : 0.0f);
                    const bool has_head = (!wrapped_chat[row].empty() && wrapped_chat[row][0] == '<' &&
                                           wrapped_chat[row].find('>') != std::string::npos);
                    const float tx_off = (has_head ? 11.0f : 0.0f) + rx;
                    if (has_head) draw_chat_head(hud, 8.0f + rx, ry, wrapped_chat[row]);
                    hud.push_text(8.0f + tx_off, ry, 1.0f, (chat_a << 24u) | 0x00EEEEEEu, wrapped_chat[row]);
                }
                if (session.is_chat_open()) {
                    const float iy = static_cast<float>(window.height()) - 24.0f;
                    char prompt_buf[128];
                    const int pn = std::snprintf(prompt_buf, sizeof(prompt_buf), "> %s_", session.chat_input().c_str());
                    std::string_view prompt_sv(prompt_buf, pn > 0 ? static_cast<size_t>(std::min<int>(pn, 127)) : 0u);
                    if (prompt_sv.size() > chat_max_cols) {
                        prompt_sv.remove_prefix(prompt_sv.size() - chat_max_cols);
                    }
                    hud.push_rect(8.0f, iy + 11.0f, chat_max_w, 2.0f, 0xAA88FF88u);
                    hud.push_text(8.0f, iy + 1.0f, 1.0f, 0xFF88FF88u, prompt_sv);
                }

                // Bottom-center 9-slot Hotbar + Health/Armor/Food bars
                if (vanilla_hud && session.gamemode != 3) {
                    draw_vanilla_hud(hud, item_atlas, session.inv, session.health, session.food, session.xp_level,
                                     session.xp_progress, total_armor_points(session.inv), session.gamemode != 1,
                                     window.width(), window.height(), gui_s, session.ticks_sent);
                }
                if (!vanilla_hud && cfg.show_pvp_hud && session.gamemode != 1 && session.gamemode != 3) {
                    const float bar_y = hb_y - 18.0f;
                    const float bar_w = 148.0f;
                    const float hp_frac = std::clamp(session.health / 20.0f, 0.0f, 1.0f);
                    const float fd_frac = std::clamp(static_cast<float>(session.food) / 20.0f, 0.0f, 1.0f);
                    hud.push_rect(hb_x, bar_y, bar_w, 10.0f, hud_th.hotbar_bg);
                    hud.push_rect(hb_x + 1.0f, bar_y + 1.0f, (bar_w - 2.0f) * hp_frac, 8.0f, 0xFF3333E5u);
                    if (session.health > 20.0f) {
                        const float abs_frac = std::clamp((session.health - 20.0f) / 16.0f, 0.0f, 1.0f);
                        hud.push_rect(hb_x + 1.0f, bar_y + 1.0f, (bar_w - 2.0f) * abs_frac, 3.0f, 0xFF33D6FFu);
                    }
                    // OF-27: sleek XP progress bar + level label between health & food
                    if (session.xp_level > 0 || session.xp_progress > 0.001f) {
                        const float xp_y = hb_y - 7.0f;
                        hud.push_rect(hb_x + 4.0f, xp_y, hb_w - 8.0f, 3.0f, 0xAA101010u);
                        hud.push_rect(hb_x + 4.0f, xp_y, (hb_w - 8.0f) * session.xp_progress, 3.0f, 0xFF44FF66u);
                        if (session.xp_level > 0) {
                            char xpb[16];
                            std::snprintf(xpb, sizeof(xpb), "%d", session.xp_level);
                            const float xw = hud.text_width(xpb);
                            hud.push_text(std::floor(hb_x + (hb_w - xw) * 0.5f), xp_y - 10.0f, 1.0f, 0xFF66FF66u, xpb);
                        }
                    }
                    if (cfg.show_armor_hud) {
                        const int armor_pts = total_armor_points(session.inv);
                        if (armor_pts > 0) {
                            const float ar_y = bar_y - 11.0f;
                            hud.push_rect(hb_x, ar_y, bar_w, 9.0f, 0xAA101010u);
                            hud.push_rect(hb_x + 1.0f, ar_y + 1.0f, (bar_w - 2.0f) * (static_cast<float>(armor_pts) / 20.0f), 7.0f, 0xFFFFCC99u);
                        }
                    }
                    const float fx = hb_x + hb_w - bar_w;
                    hud.push_rect(fx, bar_y, bar_w, 10.0f, 0xAA101010u);
                    hud.push_rect(fx + 1.0f + (bar_w - 2.0f) * (1.0f - fd_frac), bar_y + 1.0f, (bar_w - 2.0f) * fd_frac, 8.0f, 0xFF3894E0u);
                }
                if (!vanilla_hud) hud.push_rect(hb_x, hb_y - 4.0f, hb_w, kHbSlot + 8.0f, hud_th.hotbar_bg);
                for (int i = 0; !vanilla_hud && i < 9; ++i) {
                    const float sx = hb_x + 4.0f + static_cast<float>(i) * (kHbSlot + kHbGap);
                    const bool sel = (i == static_cast<int>(session.inv.selected_hotbar));
                    if (sel) hud.push_rect(sx - 2.0f, hb_y - 2.0f, kHbSlot + 4.0f, kHbSlot + 4.0f, 0xFFFFFFFFu);
                    hud.push_rect(sx, hb_y, kHbSlot, kHbSlot, sel ? 0xDD444444u : 0xCC262626u);
                    draw_item_tile(hud, item_atlas, sx, hb_y, kHbSlot, session.inv.player_slots[static_cast<size_t>(36 + i)]);
                }
                const ss::ItemStack& held = session.inv.held_item();
                if (!held.empty()) {
                    const std::string_view lbl = held.label_view();
                    const float lw = hud.text_width(lbl);
                    const float lx = std::floor((static_cast<float>(window.width()) - lw) * 0.5f);
                    hud.push_text(lx, vanilla_hud ? static_cast<float>(window.height()) - 59.0f * static_cast<float>(gui_s) : hb_y - 40.0f, 1.0f, 0xFFFFFFFFu, lbl);
                }

                // Inventory / Chest Container UI overlay
                if (session.inv.any_window_open()) {
                    float px = 0.0f, py = 0.0f, pw = 0.0f, ph = 0.0f;
                    build_inventory_layout(session.inv, window.width(), window.height(),
                                           ui_slots, px, py, pw, ph);
                    const std::string title = (session.inv.container_window_id != 0)
                        ? session.inv.container_title
                        : std::string("Inventory");
                    // PBR-09: contextual container GUI border & header tint matching block material
                    uint32_t c_border = hud_th.panel_border;
                    uint32_t c_title = hud_th.header_txt;
                    if (title.find("Ender") != std::string::npos || title.find("ender") != std::string::npos) {
                        c_border = 0xFFD870AAu; c_title = 0xFFFF99DDu;
                    } else if (title.find("Furnace") != std::string::npos || title.find("Anvil") != std::string::npos) {
                        c_border = 0xFF99AABBu; c_title = 0xFFCCDDEEu;
                    } else if (title.find("Enchant") != std::string::npos || title.find("Brew") != std::string::npos) {
                        c_border = 0xFFFFCC55u; c_title = 0xFFFFEE88u;
                    } else if (title.find("Chest") != std::string::npos) {
                        c_border = 0xFF5599CCu; c_title = 0xFF88CCFFu;
                    } else if (title.find("Selector") != std::string::npos || title.find("Shop") != std::string::npos) {
                        c_border = 0xFF77DD66u; c_title = 0xFF99FF88u;
                    }
                    hud.push_rect(px - 2.0f, py - 2.0f, pw + 4.0f, ph + 4.0f, c_border);
                    hud.push_rect(px, py, pw, ph, hud_th.panel_bg);
                    hud.push_text(px + 12.0f, py + 12.0f, 1.0f, c_title, title);

                    const float mx = window.cursor_x();
                    const float my = window.cursor_y();
                    const int16_t hov = hit_test_slot(ui_slots, mx, my);
                    const ss::ItemStack* hov_stack = nullptr;
                    for (const UiSlotRect& r : ui_slots) {
                        const bool is_hov = (r.window_slot == hov);
                        hud.push_rect(r.x, r.y, r.w, r.h, is_hov ? 0xEE585858u : 0xDD383838u);
                        if (const ss::ItemStack* st = session.inv.view_slot(r.window_slot)) {
                            draw_item_tile(hud, item_atlas, r.x, r.y, r.w, *st);
                            if (is_hov && !st->empty()) hov_stack = st;
                        }
                    }
                    if (!session.inv.cursor_item.empty()) {
                        draw_item_tile(hud, item_atlas, mx - 18.0f, my - 18.0f, 36.0f, session.inv.cursor_item);
                    } else if (hov_stack) {
                        const std::string lbl = hov_stack->label();
                        size_t max_chars = lbl.size();
                        for (const auto& lr : hov_stack->lore) max_chars = std::max(max_chars, lr.size());
                        const float tw = static_cast<float>(std::min<size_t>(max_chars, 42u)) * 8.0f + 14.0f;
                        const float th = static_cast<float>(1 + hov_stack->lore.size()) * 12.0f + 10.0f;
                        const float tx = std::min(mx + 14.0f, static_cast<float>(window.width()) - tw - 8.0f);
                        const float ty = std::max(8.0f, my - th - 6.0f);
                        hud.push_rect(tx, ty, tw, th, 0xEE100820u);
                        hud.push_text(tx + 7.0f, ty + 6.0f, 1.0f, 0xFF88FF88u, lbl);
                        for (size_t li = 0; li < hov_stack->lore.size(); ++li) {
                            std::string_view lsv = hov_stack->lore[li];
                            if (lsv.size() > 42u) lsv = lsv.substr(0, 42u);
                            hud.push_text(tx + 7.0f, ty + 18.0f + static_cast<float>(li) * 12.0f, 1.0f, 0xFFCCCCCCu, lsv);
                        }
                    }
                }
            }

            // Server Switcher panel
            if (switcher_open) {
                const float sw_w = 560.0f;
                const float sw_h = 340.0f;
                const float sw_x = std::floor((static_cast<float>(window.width()) - sw_w) * 0.5f);
                const float sw_y = std::floor((static_cast<float>(window.height()) - sw_h) * 0.5f);
                hud.push_rect(sw_x - 2.0f, sw_y - 2.0f, sw_w + 4.0f, sw_h + 4.0f, 0xFFFFAA66u);
                hud.push_rect(sw_x, sw_y, sw_w, sw_h, 0xEE141820u);
                hud.push_text(sw_x + 14.0f, sw_y + 14.0f, 1.0f, 0xFFFFCC88u, "Server Switcher");
                const size_t vis_n = std::min<size_t>(servers.size(), 9u);
                const float mx = window.cursor_x();
                const float my = window.cursor_y();
                for (size_t i = 0; i < vis_n; ++i) {
                    const float ry = sw_y + 42.0f + static_cast<float>(i) * 28.0f;
                    const bool sel = (static_cast<int>(i) == switcher_sel);
                    const bool hov = (mx >= sw_x + 12.0f && mx <= sw_x + sw_w - 12.0f &&
                                      my >= ry && my <= ry + 24.0f);
                    const uint32_t bg = sel ? 0xEE2B4870u : (hov ? 0xDD25344Cu : 0xCC1E2430u);
                    hud.push_rect(sw_x + 12.0f, ry, sw_w - 24.0f, 24.0f, bg);
                    char row_txt[160];
                    std::snprintf(row_txt, sizeof(row_txt), "%zu. %-24.24s  %s:%u",
                                  i + 1, servers[i].name.c_str(), servers[i].host.c_str(), servers[i].port);
                    hud.push_text(sw_x + 20.0f, ry + 8.0f, 1.0f, (sel || hov) ? 0xFFFFFFFFu : 0xFFCCCCCCu, row_txt);
                }
            }
            if (show_f3) {
                const uint64_t q = use_textured_world ? tworld.total_quads() : renderer.total_quads();
                const float tod = (online_mode && session.has_world_time)
                    ? static_cast<float>(std::fmod(std::fabs(static_cast<double>(session.world_time)), 24000.0))
                    : cfg.time_of_day;
                draw_better_f3(hud, window.width(), cfg, live_fps, live_gpu_ms,
                               last_vis_sections, q, particles.last_particle_count(),
                               eye, yaw_deg, pitch_deg, online_mode ? &world : nullptr,
                               tod, cfg.weather, gl_renderer);
            } else if (cfg.show_fps_corner) {
                char fb[32];
                std::snprintf(fb, sizeof(fb), "%.0f FPS", live_fps);
                hud.push_rect(8.0f, 8.0f, hud.text_width(fb) + 10.0f, 14.0f, 0x99000000u);
                hud.push_text(13.0f, 11.0f, 1.0f, 0xFF88FFAAu, fb);
            }
            if (gfx_menu_open) {
                draw_graphics_menu(hud, window.width(), window.height(), cfg, gfx_menu_sel, window.cursor_x(), window.cursor_y());
            }
            if (!offline_bench && !window.is_pointer_locked()) {
                hud.push_cursor(window.cursor_x(), window.cursor_y());
            }
            hud.end_and_draw(window.width(), window.height(), hud_2d_state, use_textured_world ? nullptr : &renderer.sky_tiles());
            if (hud.last_quad_count() > 0u && !use_textured_world) {
                renderer.invalidate_gl_state();
            }
        }
        if (use_textured_world) {
            if (rm.gpu_elapsed_ns > 0) {
                const double gms = static_cast<double>(rm.gpu_elapsed_ns) * 1e-6;
                ewma_gpu_ms = ewma_gpu_ms * 0.85 + gms * 0.15;
            }
            tworld.mark_frame_complete(online_slot);
            online_slot = (online_slot + 1u) % 3u;
        } else {
            renderer.mark_frame_complete();
        }

        ++frame_counter;
        const bool online_ready = !online_mode ||
            (session.has_spawned && (use_textured_world ? tworld.total_quads() > 0u : renderer.total_quads() > 0u));
        if (online_ready) {
            if (t_online_ready_ns == 0) t_online_ready_ns = t_frame_start;
            ++online_ready_frames;
        }
        const bool need_screenshot = !cfg.screenshot_path.empty() && !screenshot_saved &&
                                     (online_mode ? (online_ready_frames >= cfg.screenshot_frame)
                                                  : (frame_counter >= cfg.screenshot_frame));
        const bool need_record_frame = recorder.is_active() && recorder.frames_written() < max_record_frames;
        if (need_screenshot || need_record_frame) {
            const uint32_t cw = window.width();
            const uint32_t ch = window.height();
            const size_t bytes = static_cast<size_t>(cw) * static_cast<size_t>(ch) * 4u;
            capture_buf.resize(bytes);
            ss::gl::glBindFramebuffer(GL_READ_FRAMEBUFFER, window.target_fbo());
            ss::gl::glPixelStorei(GL_PACK_ALIGNMENT, 1);
            ss::gl::glFinish();
            ss::gl::glReadPixels(0, 0, static_cast<GLsizei>(cw), static_cast<GLsizei>(ch),
                                 GL_RGBA, GL_UNSIGNED_BYTE, capture_buf.data());
            if (need_screenshot) {
                if (ss::write_png_rgba(cfg.screenshot_path, cw, ch, capture_buf.data())) {
                    std::printf("[capture] Saved screenshot %ux%u -> %s\n", cw, ch, cfg.screenshot_path.c_str());
                } else {
                    std::fprintf(stderr, "[capture] Failed to save screenshot -> %s\n", cfg.screenshot_path.c_str());
                    exit_code = 1;
                }
                screenshot_saved = true;
            }
            if (need_record_frame) {
                recorder.write_frame_rgba(capture_buf.data(), bytes);
                if (recorder.frames_written() >= max_record_frames) {
                    recorder.stop();
                    std::printf("[capture] Finished clip -> %s (%u frames)\n",
                                cfg.record_path.c_str(), max_record_frames);
                }
            }
        }

        if (online_mode && session.has_incoming()) {
            session.drain_rx_only(ss::now_ns(), cfg);
        }

        const uint64_t t_before_swap = ss::now_ns();
        const uint64_t input_to_submit_ns = (t_before_swap > t_input_now) ? (t_before_swap - t_input_now) : 0ULL;
        window.swap_buffers();
        const uint64_t t_frame_end = ss::now_ns();
        if (capture_mode && !cfg.benchmark && cfg.auto_quit_seconds <= 0.0) {
            const bool shot_done = cfg.screenshot_path.empty() || screenshot_saved;
            const bool rec_done = cfg.record_path.empty() || !recorder.is_active();
            if (shot_done && rec_done) {
                break;
            }
        }
        if (online_mode && session.has_incoming()) {
            session.drain_rx_only(t_frame_end, cfg);
        }

        const uint64_t frame_dt_ns = t_frame_end - t_prev_frame_end;
        t_prev_frame_end = t_frame_end;
        const uint64_t swap_ns = t_frame_end - t_before_swap;

        // Dynamic FPS unfocused throttling, optional --fps-limit, and Reflex-style JIT VSync pacer
        const bool is_unfocused_throttle = (allow_dynamic_fps && !window.is_focused());
        const int target_fps = is_unfocused_throttle ? cfg.unfocused_fps : cfg.fps_limit;
        if (target_fps > 0) {
            const uint64_t target_end = t_frame_start + (1000000000ULL / static_cast<uint64_t>(target_fps));
            for (;;) {
                const uint64_t now = ss::now_ns();
                if (now >= target_end || window.should_close() || g_stop_requested) break;
                const uint64_t rem_ns = target_end - now;
                if (is_unfocused_throttle) {
                    const int wait_ms = static_cast<int>(std::clamp<uint64_t>(rem_ns / 1000000ULL, 1ULL, 8ULL));
                    window.wait_events_timeout_ms(wait_ms);
                    if (online_mode) {
                        session.update(ss::now_ns(), cfg, ss::PlayerInput{}, &world);
                    }
                    if (window.is_focused()) break;
                } else if (rem_ns > 1500000ULL) {
                    const uint64_t sleep_ns = online_mode
                        ? std::min<uint64_t>(rem_ns - 1000000ULL, 4000000ULL)
                        : (rem_ns - 1000000ULL);
                    struct timespec ts{
                        static_cast<time_t>(sleep_ns / 1000000000ULL),
                        static_cast<long>(sleep_ns % 1000000000ULL)
                    };
                    nanosleep(&ts, nullptr);
                    if (online_mode && session.has_incoming()) {
                        session.drain_rx_only(ss::now_ns(), cfg);
                    }
                } else {
                    std::this_thread::yield();
                }
            }
        } else if (const ss::VblankPacer* pacer = window.vblank_pacer()) {
            // Sleep so the next frame samples input as late as possible and still makes its refresh
            const uint64_t work_sample = t_before_swap - t_frame_start;
            ewma_work_ns = (work_sample > ewma_work_ns) ? (ewma_work_ns + work_sample) / 2ULL
                                                        : (ewma_work_ns * 7ULL + work_sample) / 8ULL;
            constexpr int64_t kWakeSlackNs = 150'000;
            constexpr int64_t kMaxSliceNs = 1'000'000;
            const int64_t lock_deadline = static_cast<int64_t>(t_frame_end) + 40'000'000;
            for (;;) {
                const int64_t now = static_cast<int64_t>(ss::now_ns());
                const int64_t wake = pacer->locked()
                    ? pacer->next_submit(now) - static_cast<int64_t>(ewma_work_ns) - kWakeSlackNs
                    : lock_deadline;
                if (now >= wake || window.should_close() || g_stop_requested) break;
                window.wait_events_ns(static_cast<uint64_t>(std::min(wake - now, kMaxSliceNs)));
                if (online_mode && session.has_incoming()) {
                    session.drain_rx_only(ss::now_ns(), cfg);
                }
            }
        }

        if (cfg.benchmark || cfg.auto_quit_seconds > 0.0) {
            const bool bench_ready = online_mode
                ? (t_online_ready_ns != 0 && (t_frame_start - t_online_ready_ns) >= warmup_ns)
                : ((t_frame_start - t_loop_start) >= warmup_ns);
            if (bench_ready) {
                bench.record(frame_dt_ns, rm.cpu_submit_ns, swap_ns, rm.gpu_elapsed_ns,
                             rm.visible_sections, input_to_submit_ns, rm.sky_fill);
            }
        }
        ++report_frames;
        if (t_frame_end - t_last_report >= 1000000000ULL) {
            const double sec = static_cast<double>(t_frame_end - t_last_report) * 1e-9;
            live_fps = static_cast<double>(report_frames) / sec;
            if (rm.gpu_elapsed_ns > 0) {
                live_gpu_ms = static_cast<double>(rm.gpu_elapsed_ns) * 1e-6;
            }
            if (!offline_bench) {
                const double rss_mib = static_cast<double>(ss::read_rss_kib()) / 1024.0;
                const uint64_t q = use_textured_world ? tworld.total_quads() : renderer.total_quads();
                std::printf("[live] %.1f FPS | chunks=%zu quads=%llu drawn=%llu hidden=%llu vis=%u | gpu=%.3f ms | RSS=%.1f MiB\n",
                            live_fps, world.chunk_count(),
                            static_cast<unsigned long long>(q), static_cast<unsigned long long>(last_quads_drawn),
                            static_cast<unsigned long long>(last_quads_hidden), rm.visible_sections, live_gpu_ms, rss_mib);
            }
            t_last_report = t_frame_end;
            report_frames = 0;
        }
    }

    if (cfg.verify_sky) {
        std::fprintf(stderr, "[verify-sky] frames=%llu bad_pixels=%llu\n",
                     static_cast<unsigned long long>(renderer.verify_sky_frames()),
                     static_cast<unsigned long long>(renderer.verify_sky_bad_pixels()));
        if (renderer.verify_sky_bad_pixels() != 0u || renderer.verify_sky_frames() == 0u) exit_code = 3;
    }
    if (cfg.auto_menu_test && auto_menu_stage != 3) {
        std::fprintf(stderr, "[auto-menu] FAIL stage=%d\n", auto_menu_stage);
        exit_code = 2;
    }
    if (cfg.auto_combat_test && auto_combat_stage != 2) {
        std::fprintf(stderr, "[auto-combat] FAIL stage=%d\n", auto_combat_stage);
        exit_code = 2;
    }

    if (streaming_mode) {
        if (!use_textured_world) mesher.stop();
        if (online_mode) {
            const ss::NetStats ns = session.net_stats();
            std::string sb_title;
            std::vector<ss::SidebarLine> sb_lines;
            session.hud_state.build_sidebar(sb_title, sb_lines);
            int32_t self_ping = session.hud_state.lookup_self_ping(cfg.username);
            if (self_ping < 0) self_ping = ns.tcp_rtt_ms;
            std::printf(
                "[net summary] state=%d (%s) | rx=%llu tx=%llu | keepalives=%llu tx_confirms=%llu | "
                "joins=%llu respawns=%llu poslooks=%llu setbacks=%llu ticks=%llu chats=%llu | "
                "open_win=%llu set_slot=%llu win_items=%llu clicks=%llu servers_dat=%zu(%d) | "
                "entities=%zu swings=%llu attacks=%llu digs=%llu places=%llu | "
                "tab=%zu sb_lines=%zu ping=%dms (rtt=%dus min=%dus) audio=%d | "
                "chunks=%zu quads=%llu | pos=(%.2f,%.2f,%.2f)\n",
                static_cast<int>(ns.state), ns.status_text.c_str(),
                static_cast<unsigned long long>(ns.rx_packets),
                static_cast<unsigned long long>(ns.tx_packets),
                static_cast<unsigned long long>(ns.keepalives_echoed),
                static_cast<unsigned long long>(session.tx_confirm_count + ns.tx_confirms_fast_echoed),
                static_cast<unsigned long long>(session.join_count),
                static_cast<unsigned long long>(session.respawn_count),
                static_cast<unsigned long long>(session.poslook_count),
                static_cast<unsigned long long>(session.setback_count),
                static_cast<unsigned long long>(session.ticks_sent),
                static_cast<unsigned long long>(session.chat_count),
                static_cast<unsigned long long>(session.open_window_count),
                static_cast<unsigned long long>(session.set_slot_count),
                static_cast<unsigned long long>(session.window_items_count),
                static_cast<unsigned long long>(session.window_click_sent),
                servers_dat_count, servers_dat_ok ? 1 : 0,
                session.entities.entities.size(),
                static_cast<unsigned long long>(session.swings_sent),
                static_cast<unsigned long long>(session.attacks_sent),
                static_cast<unsigned long long>(session.block_digs_sent),
                static_cast<unsigned long long>(session.block_places_sent),
                session.hud_state.tab_players.size(), sb_lines.size(), self_ping,
                ns.tcp_rtt_us, ns.tcp_min_rtt_us, audio.is_ready() ? 1 : 0,
                world.chunk_count(),
                static_cast<unsigned long long>(use_textured_world ? tworld.total_quads() : renderer.total_quads()),
                session.physics.pos_x, session.physics.pos_y, session.physics.pos_z);
            session.stop();
        }
    }

    if (cfg.benchmark || cfg.auto_quit_seconds > 0.0) {
        const uint64_t bench_start_ns = (online_mode && t_online_ready_ns != 0) ? t_online_ready_ns : t_loop_start;
        const double actual_elapsed_s = static_cast<double>(
            std::max<int64_t>(1, static_cast<int64_t>(ss::now_ns() - bench_start_ns - warmup_ns))) * 1e-9;
        const double rss_mib = static_cast<double>(ss::read_rss_kib()) / 1024.0;
        const uint64_t rep_quads = online_mode ? (use_textured_world ? tworld.total_quads() : renderer.total_quads()) : static_quads;
        const ss::BenchStats stats = bench.finalize(
            actual_elapsed_s, launch_ms, rss_mib, last_draw_calls, rep_quads, arena.mesh_time_ms);
        ss::BenchRecorder::print_summary(stats, cfg.json_output);
    }

    audio.destroy();
    entity_renderer.destroy();
    hud.destroy();
    if (use_textured_world) {
        tmesher.stop();
        particles.destroy();
        tworld.destroy();
    } else {
        renderer.destroy();
    }
    window.destroy();
    return exit_code;
}
