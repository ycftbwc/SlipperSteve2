#include "core/settings.hpp"

#include <array>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>
#include <vector>

namespace ss {

const char* const kOptPageNames[kOptPageCount] = {"Video", "Performance", "Look", "Crosshair", "HUD", "Chat", "Sound", "Game"};

namespace {

constexpr const char* kQualities[] = {"low", "balanced", "high", "ultra", "pvp", nullptr};
constexpr const char* kMoods[] = {"natural", "vibrant", "cinematic", "nostalgia", "horror", "trailer", "winter", "cozy", nullptr};
constexpr const char* kWeathers[] = {"clear", "rain", "snow", nullptr};
constexpr const char* kParticles[] = {"off", "minimal", "decreased", "all", nullptr};
constexpr const char* kSeasons[] = {"default", "spring", "summer", "autumn", "winter", nullptr};
constexpr const char* kSkies[] = {"procedural", "sunset", "aurora", "nebula", nullptr};
constexpr const char* kThemes[] = {"vanilla", "dark", "classic", "minimal", nullptr};
constexpr const char* kCrosshairs[] = {"cross", "vanilla", "dot", "circle", "t", "off", nullptr};
constexpr const char* kTimes[] = {"server", "real", "day", "noon", "sunset", "night", nullptr};

constexpr const char* kAnimStyles[] = {"mobends", "fresh", nullptr};
constexpr const char* kHealthStyles[] = {"hearts", "number", "both", nullptr};

constexpr Option opt_b(OptPage p, const char* k, const char* l, bool Config::* m, const char* tip = "") {
    Option o{Option::BOOL, p, k, l, tip};
    o.b = m;
    return o;
}
constexpr Option opt_i(OptPage p, const char* k, const char* l, int Config::* m, float lo, float hi, float step,
                       const char* unit = "", const char* tip = "") {
    Option o{Option::INT, p, k, l, tip};
    o.i = m;
    o.min = lo;
    o.max = hi;
    o.step = step;
    o.unit = unit;
    return o;
}
constexpr Option opt_f(OptPage p, const char* k, const char* l, float Config::* m, float lo, float hi, float step,
                       const char* unit = "", const char* tip = "") {
    Option o{Option::FLOAT, p, k, l, tip};
    o.f = m;
    o.min = lo;
    o.max = hi;
    o.step = step;
    o.unit = unit;
    return o;
}
constexpr Option opt_s(OptPage p, const char* k, const char* l, std::string Config::* m, const char* const* names, const char* tip = "") {
    Option o{Option::CHOICE, p, k, l, tip};
    o.s = m;
    o.choices = names;
    return o;
}
constexpr Option opt_c(OptPage p, const char* k, const char* l, uint32_t Config::* m, const char* tip = "") {
    Option o{Option::COLOR, p, k, l, tip};
    o.c = m;
    return o;
}

using P = OptPage;
using C = Config;
constexpr Option kOptions[] = {
    opt_s(P::Video, "quality", "Quality", &C::quality, kQualities, "Preset for shadows, leaves and effects. pvp and low are the fastest."),
    opt_f(P::Video, "fov", "Field of view", &C::fov_deg, 30, 130, 1, ""),
    opt_i(P::Video, "render_distance", "Render distance", &C::render_distance, 2, 16, 1, " chunks"),
    opt_b(P::Video, "fullscreen", "Fullscreen", &C::fullscreen),
    opt_b(P::Video, "vsync", "VSync", &C::vsync, "One frame per screen refresh, timed for low delay. Saves power."),
    opt_b(P::Video, "tearing", "Allow tearing", &C::tearing, "Shows frames at once instead of waiting. Lowest delay."),
    opt_i(P::Video, "gui_scale", "GUI size", &C::gui_scale, 1, 3, 1, "x"),
    opt_b(P::Video, "shadows", "Shadows", &C::shadows),
    opt_b(P::Video, "dynamic_lights", "Dynamic lights", &C::dynamic_lights, "Held torches, lava and burning players light up the surroundings."),
    opt_b(P::Video, "clouds", "Clouds", &C::clouds),
    opt_b(P::Video, "fog", "Fog", &C::fog),
    opt_s(P::Video, "particles", "Particles", &C::particles, kParticles),
    opt_b(P::Video, "bloom", "Bloom", &C::bloom, "Bright things glow."),
    opt_b(P::Video, "fxaa", "Smooth edges (FXAA)", &C::fxaa),
    opt_b(P::Video, "connected_textures", "Connected textures", &C::connected_textures, "Glass without lines and grass down the sides."),
    opt_b(P::Video, "better_snow", "Better snow", &C::better_snow),
    opt_b(P::Video, "smooth_terrain", "Smooth terrain", &C::smooth_terrain),
    opt_b(P::Video, "pbr_maps", "PBR materials", &C::pbr_maps, "Shiny and bumpy surfaces. Needs a pack that has them."),
    opt_f(P::Video, "pbr_strength", "PBR strength", &C::pbr_strength, 0.25f, 1, 0.05f),

    opt_i(P::Performance, "fps_limit", "FPS limit", &C::fps_limit, 0, 300, 5, " FPS", "0 = no limit."),
    opt_b(P::Performance, "low_latency", "Low latency", &C::low_latency, "The GPU never works ahead. Costs a little FPS. Applies after a restart."),
    opt_b(P::Performance, "adaptive_fps", "Adaptive resolution", &C::adaptive_fps, "Draws the world with fewer pixels while the GPU cannot keep up with your monitor. Text and hand stay sharp."),
    opt_f(P::Performance, "render_scale", "Resolution", &C::render_scale, 0.25f, 1, 0.05f, "x"),
    opt_b(P::Performance, "rcas", "Sharpen", &C::rcas_sharpen, "Makes a lowered resolution look crisp again."),
    opt_f(P::Performance, "rcas_strength", "Sharpen strength", &C::rcas_strength, 0, 1, 0.05f),
    opt_b(P::Performance, "dynamic_fps", "Save power in background", &C::dynamic_fps),
    opt_i(P::Performance, "unfocused_fps", "FPS in background", &C::unfocused_fps, 1, 60, 1, " FPS"),
    opt_b(P::Performance, "occlusion_culling", "Skip hidden chunks", &C::occlusion_culling),
    opt_b(P::Performance, "entity_culling", "Skip hidden players", &C::entity_culling),
    opt_b(P::Performance, "opaque_ice", "Solid ice", &C::opaque_ice, "Ice you cannot look through is much cheaper to draw."),
    opt_b(P::Performance, "no_ground_plants", "Remove tall grass", &C::remove_ground_foliage, "Applies after a restart."),

    opt_b(P::Look, "item_physics", "Item physics", &C::item_physics, "Dropped items lie on the ground and tumble while falling."),
    opt_b(P::Look, "skin_layers_3d", "3D skin layers", &C::skin_layers_3d, "Hats, jackets and sleeves of nearby players have real depth."),
    opt_b(P::Look, "anim_17", "1.7 animations", &C::anim_17, "Block-hitting and swinging while eating or drawing a bow."),
    opt_b(P::Look, "fresh_moves", "Lively player animations", &C::bendy_limbs, "Off = the plain animations of 1.8."),
    opt_s(P::Look, "anim_style", "Animation style", &C::anim_style, kAnimStyles, "mobends: big, lively moves with combos. fresh: calmer, like the Fresh Moves pack."),
    opt_b(P::Look, "limb_joints", "Bending knees and elbows", &C::limb_joints, "Running, jumping and landing look alive."),
    opt_b(P::Look, "capes", "3D capes", &C::capes),
    opt_i(P::Look, "motion_blur", "Motion blur", &C::motion_blur, 0, 90, 5, "%"),
    opt_c(P::Look, "hit_color", "Hit color", &C::hit_color, "Color of players and mobs that were just hit."),
    opt_i(P::Look, "hit_color_strength", "Hit color strength", &C::hit_color_strength, 0, 100, 2, "%"),
    opt_i(P::Look, "particle_multiplier", "Hit particles", &C::particle_multiplier, 0, 10, 1, "x", "How many crit and sharpness particles fly."),
    opt_b(P::Look, "always_sharpness", "Always sharpness particles", &C::always_sharpness),
    opt_c(P::Look, "glint_color", "Enchantment glint", &C::glint_color),
    opt_b(P::Look, "low_fire", "Low fire", &C::low_fire, "Only the tips of the flames are on your screen."),
    opt_b(P::Look, "hide_fire", "Hide fire", &C::hide_fire, "No flames on your screen at all while you burn."),
    opt_i(P::Look, "hurt_shake", "Hurt camera shake", &C::hurt_shake, 0, 100, 5, "%", "Tilts away from the side you were hit on."),
    opt_b(P::Look, "view_bobbing", "View bobbing", &C::view_bobbing),
    opt_b(P::Look, "block_outline", "Block outline", &C::block_outline),
    opt_c(P::Look, "block_outline_color", "Outline color", &C::block_outline_color),
    opt_i(P::Look, "block_outline_width", "Outline thickness", &C::block_outline_width, 1, 6, 1, " px"),
    opt_i(P::Look, "block_outline_opacity", "Outline opacity", &C::block_outline_opacity, 5, 100, 5, "%"),
    opt_i(P::Look, "block_overlay_opacity", "Fill the block", &C::block_overlay_opacity, 0, 60, 5, "%"),
    opt_f(P::Look, "hand_scale", "Hand size", &C::hand_scale, 0.4f, 1.5f, 0.05f, "x"),
    opt_f(P::Look, "hand_x", "Hand left / right", &C::hand_x, -0.5f, 0.5f, 0.02f),
    opt_f(P::Look, "hand_y", "Hand down / up", &C::hand_y, -0.5f, 0.5f, 0.02f),
    opt_f(P::Look, "hand_z", "Hand near / far", &C::hand_z, -0.5f, 0.5f, 0.02f),
    opt_b(P::Look, "trajectory", "Arrow path", &C::trajectory, "Shows where arrows, pearls, eggs and potions will land. Off on servers that ban it, like Hypixel."),
    opt_b(P::Look, "block_debris", "Blocks break into pieces", &C::block_debris, "Little cubes that fall, bounce and roll."),
    opt_b(P::Look, "first_person_body", "See own body", &C::first_person_body),
    opt_b(P::Look, "nametag_background", "Name tag background", &C::nametag_background),
    opt_b(P::Look, "nametag_shadow", "Name tag text shadow", &C::nametag_shadow),
    opt_b(P::Look, "nametag_health", "Health next to names", &C::nametag_health, "Only works where the server sends real health. Some servers do not allow it."),
    opt_s(P::Look, "nametag_health_style", "Health is shown as", &C::nametag_health_style, kHealthStyles, "Small hearts under the name, a number next to it, or both."),
    opt_b(P::Look, "nametag_hurt", "Names turn red when hit", &C::nametag_hurt),
    opt_b(P::Look, "nametag_armor", "Armor under name tags", &C::nametag_armor),
    opt_b(P::Look, "own_nametag", "Own name tag in third person", &C::own_nametag),
    opt_i(P::Look, "saturation", "Saturation", &C::saturation, 0, 200, 5, "%"),
    opt_i(P::Look, "vibrance", "Vibrance", &C::vibrance, 0, 100, 5, "%", "Makes pale colors of blocks stronger and leaves strong ones alone. Costs no FPS. Applies after a restart."),
    opt_i(P::Look, "brightness", "Brightness", &C::brightness, 0, 100, 5, "%", "Lights up caves and nights. 100% is fullbright."),
    opt_s(P::Look, "mood", "Color mood", &C::mood, kMoods),
    opt_s(P::Look, "time_mode", "Time of day", &C::time_mode, kTimes, "real follows the clock of this computer."),
    opt_f(P::Look, "time_of_day", "Time without a server clock", &C::time_of_day, 0, 24000, 250),
    opt_s(P::Look, "weather", "Weather", &C::weather, kWeathers),
    opt_b(P::Look, "server_weather", "Rain from the server", &C::server_weather),
    opt_s(P::Look, "season", "Season", &C::season, kSeasons),
    opt_s(P::Look, "skybox", "Sky", &C::skybox, kSkies),
    opt_b(P::Look, "menu_blur", "Blur behind menus", &C::menu_blur),

    opt_s(P::Crosshair, "crosshair", "Shape", &C::crosshair, kCrosshairs, "vanilla uses the one from your resource pack."),
    opt_c(P::Crosshair, "crosshair_color", "Color", &C::crosshair_color),
    opt_i(P::Crosshair, "crosshair_size", "Size", &C::crosshair_size, 1, 20, 1, " px"),
    opt_i(P::Crosshair, "crosshair_gap", "Gap", &C::crosshair_gap, 0, 12, 1, " px"),
    opt_i(P::Crosshair, "crosshair_thickness", "Thickness", &C::crosshair_thickness, 1, 6, 1, " px"),
    opt_b(P::Crosshair, "crosshair_outline", "Black outline", &C::crosshair_outline),
    opt_b(P::Crosshair, "crosshair_dynamic", "Reacts to swings and targets", &C::crosshair_dynamic),
    opt_b(P::Crosshair, "hitmarker", "Hit marker", &C::hitmarker, "White for a hit, gold for a critical hit, red for a kill."),
    opt_b(P::Crosshair, "damage_numbers", "Damage numbers", &C::damage_numbers, "Only where the server sends the health of others."),
    opt_b(P::Crosshair, "damage_direction", "Where hits come from", &C::damage_direction, "A red arc on the side you were hit from."),

    opt_b(P::Hud, "clean_screen", "Maximum real screen estate", &C::clean_screen, "Hides the HUD, chat and hand. Hearts, food and hotbar come back for a moment when they change. Hold Tab to see everything."),
    opt_s(P::Hud, "hud_theme", "Hotbar style", &C::hud_theme, kThemes),
    opt_b(P::Hud, "vanilla_gui", "Chests from the resource pack", &C::vanilla_gui),
    opt_i(P::Hud, "text_scale", "Text size", &C::text_scale, 1, 3, 1, "x"),
    opt_c(P::Hud, "hud_text_color", "Text color", &C::hud_text_color),
    opt_b(P::Hud, "hud_chroma", "Rainbow text", &C::hud_chroma),
    opt_i(P::Hud, "hud_background", "Background", &C::hud_background, 0, 100, 5, "%"),
    opt_b(P::Hud, "pvp_hud", "FPS, ping and CPS", &C::show_pvp_hud),
    opt_b(P::Hud, "fps_corner", "FPS only", &C::show_fps_corner),
    opt_b(P::Hud, "coords", "Coordinates", &C::show_coords),
    opt_b(P::Hud, "keystrokes", "Keystrokes", &C::show_keystrokes),
    opt_b(P::Hud, "keystrokes_mouse", "Keystrokes: mouse buttons", &C::keystrokes_mouse),
    opt_b(P::Hud, "keystrokes_cps", "Keystrokes: clicks per second", &C::keystrokes_cps),
    opt_b(P::Hud, "keystrokes_space", "Keystrokes: space bar", &C::keystrokes_space),
    opt_b(P::Hud, "armor_hud", "Armor", &C::show_armor_hud),
    opt_b(P::Hud, "armor_percent", "Armor: durability in percent", &C::armor_percent),
    opt_b(P::Hud, "potions", "Potion effects", &C::show_potions),
    opt_b(P::Hud, "effect_bars", "Potion effects: time bars", &C::effect_bars),
    opt_b(P::Hud, "food_info", "Saturation and food values", &C::food_info, "Gold outlines show your saturation. Food in your hand shows what it would fill."),
    opt_b(P::Hud, "sprint_status", "Sprint status", &C::show_sprint_status),
    opt_b(P::Hud, "combat_info", "Combo and reach", &C::show_combat_info),
    opt_b(P::Hud, "clock", "Real time clock", &C::show_clock),
    opt_b(P::Hud, "boss_bar", "Boss bar", &C::show_boss_bar),
    opt_b(P::Hud, "item_name_popup", "Held item name", &C::item_name_popup),
    opt_b(P::Hud, "damage_bars", "Durability bars on items", &C::show_damage_bars),
    opt_b(P::Hud, "smooth_ui", "Smooth menus and HUD", &C::smooth_ui, "Menus, lists, items and the F5 camera glide instead of jumping."),
    opt_b(P::Hud, "smooth_hotbar", "Smooth hotbar", &C::smooth_hotbar),
    opt_b(P::Hud, "scoreboard", "Scoreboard", &C::show_scoreboard),
    opt_b(P::Hud, "scoreboard_numbers", "Scoreboard: red numbers", &C::scoreboard_numbers),
    opt_b(P::Hud, "scoreboard_background", "Scoreboard: background", &C::scoreboard_background),
    opt_b(P::Hud, "tab_heads", "Player list: heads", &C::tab_heads),
    opt_b(P::Hud, "tab_ping_numbers", "Player list: ping as a number", &C::tab_ping_numbers),
    opt_b(P::Hud, "advanced_tooltips", "Item numbers in tooltips", &C::advanced_tooltips),
    opt_b(P::Hud, "lag_warning", "Warn when the server stops answering", &C::lag_warning),

    opt_i(P::Chat, "chat_lines", "Lines", &C::chat_lines, 3, 20, 1, "", "Twice as many while the chat is open."),
    opt_b(P::Chat, "chat_background", "Background", &C::chat_background),
    opt_b(P::Chat, "chat_heads", "Player heads", &C::chat_heads),
    opt_b(P::Chat, "chat_compact", "Join repeated lines", &C::chat_compact),
    opt_b(P::Chat, "chat_timestamps", "Time in front of lines", &C::chat_timestamps),
    opt_b(P::Chat, "chat_highlight", "Highlight your name", &C::chat_highlight),
    opt_b(P::Chat, "smooth_chat", "Slide in new lines", &C::smooth_chat),

    opt_i(P::Sound, "volume", "Volume", &C::volume, 0, 100, 5, "%"),
    opt_b(P::Sound, "mute_unfocused", "Mute in background", &C::mute_unfocused),

    opt_f(P::Game, "sensitivity", "Mouse sensitivity", &C::mouse_sensitivity, 0, 2, 0.01f, "", "1.00 is 200% in Minecraft."),
    opt_f(P::Game, "zoom_factor", "Zoom strength", &C::zoom_factor, 1.5f, 12, 0.5f, "x", "Scroll while zooming to change it."),
    opt_b(P::Game, "smooth_zoom", "Smooth zoom", &C::smooth_zoom),
    opt_b(P::Game, "always_sprint", "Start with sprint on", &C::always_sprint),
    opt_b(P::Game, "toggle_sneak", "Sneak key toggles", &C::toggle_sneak),
    opt_b(P::Game, "cinematic_camera", "Cinematic camera", &C::cinematic_camera),
    opt_b(P::Game, "auto_jump", "Auto jump", &C::auto_jump, "Jumps up single blocks while you walk into them."),
    opt_b(P::Game, "move_in_gui", "Walk with open inventory", &C::move_in_gui, "Some servers kick or ban for clicking items while moving. Use it where it is allowed."),
    opt_b(P::Game, "auto_login", "Automatic login", &C::auto_login, "Remembers the password of each server and answers /login and /register."),
    opt_b(P::Game, "item_scroller", "Shift-drag moves items", &C::item_scroller),
    opt_i(P::Game, "item_scroller_ticks", "Shift-drag delay", &C::item_scroller_ticks_per_click, 1, 20, 1, " ticks"),
    opt_b(P::Game, "auto_tool", "Auto tool", &C::auto_tool, "Picks the best tool while mining. Not allowed on every server."),
    opt_b(P::Game, "hit_delay_fix", "No delay after a miss", &C::hit_delay_fix, "1.7 clicking. Some servers, like Pika, do not allow it."),
};

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) s.remove_suffix(1);
    return s;
}

bool parse_number(std::string_view v, double& out) {
    const std::string s(v);
    char* end = nullptr;
    out = std::strtod(s.c_str(), &end);
    return end != s.c_str() && *end == '\0' && std::isfinite(out);
}

float number_of(const Option& o, const Config& cfg) {
    return o.type == Option::INT ? static_cast<float>(cfg.*(o.i)) : cfg.*(o.f);
}

void set_number(const Option& o, Config& cfg, double v) {
    v = std::clamp(v, static_cast<double>(o.min), static_cast<double>(o.max));
    if (o.type == Option::INT) cfg.*(o.i) = static_cast<int>(std::lround(v));
    else cfg.*(o.f) = static_cast<float>(v);
    if (o.f == &Config::render_scale) cfg.render_scale_explicit = cfg.render_scale < 0.999f;
}

/// Numbers snap to multiples of the step, so 0.05 steps do not drift.
double snapped(const Option& o, double v) {
    return static_cast<double>(o.min) + std::round((v - static_cast<double>(o.min)) / static_cast<double>(o.step)) * static_cast<double>(o.step);
}

std::string num(float v) {
    char b[32];
    std::snprintf(b, sizeof(b), "%.4g", static_cast<double>(v));
    return b;
}

}  // namespace

std::span<const Option> all_options() { return kOptions; }

const Option* find_option(std::string_view key) {
    for (const Option& o : kOptions) {
        if (key == o.key) return &o;
    }
    return nullptr;
}

std::string option_value(const Option& o, const Config& cfg) {
    char b[32];
    switch (o.type) {
        case Option::BOOL: return cfg.*(o.b) ? "true" : "false";
        case Option::INT: return std::to_string(cfg.*(o.i));
        case Option::FLOAT:
            std::snprintf(b, sizeof(b), "%.6g", static_cast<double>(cfg.*(o.f)));
            return b;
        case Option::CHOICE: return cfg.*(o.s);
        case Option::COLOR:
            std::snprintf(b, sizeof(b), "#%06X", cfg.*(o.c) & 0xFFFFFFu);
            return b;
    }
    return {};
}

std::string option_display(const Option& o, const Config& cfg) {
    if (o.type == Option::BOOL) {
        const bool on = o.b == &Config::bloom ? cfg.effective_bloom() : cfg.*(o.b);
        return on ? "ON" : "OFF";
    }
    if (o.type == Option::FLOAT) {
        char b[32];
        std::snprintf(b, sizeof(b), o.step >= 1.0f ? "%.0f%s" : "%.2f%s", static_cast<double>(cfg.*(o.f)), o.unit);
        return b;
    }
    if (o.i == &Config::fps_limit && cfg.fps_limit == 0) return "unlimited";
    return option_value(o, cfg) + o.unit;
}

bool set_option(const Option& o, Config& cfg, std::string_view v) {
    v = trim(v);
    switch (o.type) {
        case Option::BOOL: {
            const bool on = v == "true" || v == "1" || v == "on" || v == "yes";
            if (!on && v != "false" && v != "0" && v != "off" && v != "no") return false;
            cfg.*(o.b) = on;
            if (o.b == &Config::bloom) cfg.bloom_explicit = true;
            return true;
        }
        case Option::INT:
        case Option::FLOAT: {
            double d = 0.0;
            if (!parse_number(v, d)) return false;
            set_number(o, cfg, d);
            return true;
        }
        case Option::CHOICE:
            for (const char* const* c = o.choices; *c; ++c) {
                if (v == *c) {
                    cfg.*(o.s) = *c;
                    return true;
                }
            }
            return false;
        case Option::COLOR: {
            if (!v.empty() && v.front() == '#') v.remove_prefix(1);
            const std::string hex(v);
            char* end = nullptr;
            const unsigned long rgb = std::strtoul(hex.c_str(), &end, 16);
            if (hex.size() != 6u || *end != '\0') return false;
            cfg.*(o.c) = static_cast<uint32_t>(rgb);
            return true;
        }
    }
    return false;
}

void step_option(const Option& o, Config& cfg, int dir) {
    switch (o.type) {
        case Option::BOOL:
            if (o.b == &Config::bloom) {
                cfg.bloom = !cfg.effective_bloom();
                cfg.bloom_explicit = true;
            } else {
                cfg.*(o.b) = !(cfg.*(o.b));
            }
            break;
        case Option::INT:
        case Option::FLOAT:
            set_number(o, cfg, snapped(o, static_cast<double>(number_of(o, cfg)) + static_cast<double>(o.step) * dir));
            break;
        case Option::CHOICE: {
            int n = 0, cur = 0;
            for (; o.choices[n]; ++n) {
                if (cfg.*(o.s) == o.choices[n]) cur = n;
            }
            cfg.*(o.s) = o.choices[(cur + dir % n + n) % n];
            if (o.s == &Config::quality) cfg.shadow_res = -1;
            break;
        }
        case Option::COLOR: {
            static constexpr uint32_t kColors[] = {0xFFFFFF, 0x000000, 0xFF5555, 0xFFAA00, 0xFFFF55, 0x55FF55, 0x55FFFF, 0x5555FF, 0xFF55FF, 0x8040CC};
            const int n = static_cast<int>(std::size(kColors));
            int cur = dir > 0 ? -1 : 0;
            for (int i = 0; i < n; ++i) {
                if (kColors[i] == cfg.*(o.c)) cur = i;
            }
            cfg.*(o.c) = kColors[(cur + dir + n) % n];
            break;
        }
    }
}

float option_fraction(const Option& o, const Config& cfg) {
    if (o.type != Option::INT && o.type != Option::FLOAT) return 0.0f;
    return std::clamp((number_of(o, cfg) - o.min) / (o.max - o.min), 0.0f, 1.0f);
}

void set_option_fraction(const Option& o, Config& cfg, float t) {
    if (o.type != Option::INT && o.type != Option::FLOAT) return;
    set_number(o, cfg, snapped(o, static_cast<double>(o.min + (o.max - o.min) * std::clamp(t, 0.0f, 1.0f))));
}

bool apply_setting(Config& cfg, std::string_view key, std::string_view value) {
    key = trim(key);
    value = trim(value);
    if (const Option* o = find_option(key)) return set_option(*o, cfg, value);
    if (key == "username") {
        if (!is_valid_username(std::string(value))) return false;
        cfg.username = value;
        cfg.username_chosen = true;
        return true;
    }
    if (key == "last_server") {
        cfg.last_server = value;
        return true;
    }
    if (key.starts_with("key.")) {
        double code = 0.0;
        if (!parse_number(value, code) || code < 0.0 || code > 767.0) return false;
        for (size_t i = 0; i < kActionCount; ++i) {
            if (key.substr(4) == kActions[i].key) {
                cfg.keys.code[i] = static_cast<uint16_t>(code);
                return true;
            }
        }
        return false;
    }
    if (key.starts_with("hud.")) {
        HudPlace p;
        if (std::sscanf(std::string(value).c_str(), "%f %f %f", &p.x, &p.y, &p.scale) != 3) return false;
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.scale)) return false;
        for (size_t i = 0; i < kHudPartCount; ++i) {
            if (key.substr(4) == kHudParts[i].key) {
                cfg.hud.place[i] = {std::clamp(p.x, 0.0f, 1.0f), std::clamp(p.y, 0.0f, 1.0f), std::clamp(p.scale, 0.5f, 4.0f)};
                return true;
            }
        }
        return false;
    }
    return false;
}

bool load_settings(const std::string& path, Config& cfg) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    char line[512];
    while (std::fgets(line, sizeof(line), f)) {
        const std::string_view l = trim(line);
        const size_t eq = l.find('=');
        if (l.empty() || l[0] == '#' || eq == std::string_view::npos) continue;
        if (!apply_setting(cfg, l.substr(0, eq), l.substr(eq + 1))) {
            std::fprintf(stderr, "[settings] Ignored line: %.*s\n", static_cast<int>(l.size()), l.data());
        }
    }
    std::fclose(f);
    cfg.settings_loaded = true;
    return true;
}

bool save_settings(const std::string& path, const Config& cfg) {
    if (path.empty()) return false;
    for (size_t i = 1; i < path.size(); ++i) {
        if (path[i] == '/' && mkdir(path.substr(0, i).c_str(), 0755) != 0 && errno != EEXIST) return false;
    }
    std::string out = "# SlipperSteve2 settings. Only what differs from the defaults is listed.\n";
    const Config def;
    if (cfg.username_chosen) out += "username = " + cfg.username + "\n";
    if (!cfg.last_server.empty()) out += "last_server = " + cfg.last_server + "\n";
    for (const Option& o : kOptions) {
        const bool bloom = o.b == &Config::bloom && cfg.bloom_explicit;
        // The preset decides these when they are missing, so they are always written
        const bool preset = o.b == &Config::shadows || o.b == &Config::dynamic_lights || o.s == &Config::particles ||
                            o.b == &Config::fxaa || o.b == &Config::rcas_sharpen || o.b == &Config::pbr_maps;
        const std::string v = option_value(o, cfg);
        if (bloom || preset || v != option_value(o, def)) {
            if (o.b == &Config::bloom && !cfg.bloom_explicit) continue;
            out += std::string(o.key) + " = " + v + "\n";
        }
    }
    for (size_t i = 0; i < kActionCount; ++i) {
        if (cfg.keys.code[i] != def.keys.code[i]) out += std::string("key.") + kActions[i].key + " = " + std::to_string(cfg.keys.code[i]) + "\n";
    }
    for (size_t i = 0; i < kHudPartCount; ++i) {
        const HudPlace& p = cfg.hud.place[i];
        if (p != def.hud.place[i]) out += std::string("hud.") + kHudParts[i].key + " = " + num(p.x) + " " + num(p.y) + " " + num(p.scale) + "\n";
    }
    const std::string tmp = path + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) return false;
    const bool ok = std::fwrite(out.data(), 1, out.size(), f) == out.size();
    if (std::fclose(f) != 0 || !ok) return false;
    return std::rename(tmp.c_str(), path.c_str()) == 0;
}

std::string default_settings_path() {
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && xdg[0] != '\0') return std::string(xdg) + "/slippersteve2/settings.conf";
    if (const char* home = std::getenv("HOME"); home && home[0] != '\0') return std::string(home) + "/.config/slippersteve2/settings.conf";
    return {};
}

bool load_settings_for_cli(int argc, char** argv, Config& cfg) {
    std::string path;
    bool off = false, automated = false;
    std::vector<std::string_view> sets;
    for (int i = 1; i < argc; ++i) {
        const std::string_view a = argv[i];
        auto value = [&](std::string_view flag) -> std::string_view {
            if (a.size() > flag.size() && a.starts_with(flag) && a[flag.size()] == '=') return a.substr(flag.size() + 1);
            if (a == flag && i + 1 < argc) return argv[++i];
            return {};
        };
        if (a == "--no-settings") {
            off = true;
        } else if (a == "--settings" || a.starts_with("--settings=")) {
            path = value("--settings");
        } else if (a == "--set" || a.starts_with("--set=")) {
            sets.push_back(value("--set"));
        } else {
            // Measurements and tests must not depend on what the player has chosen
            for (const std::string_view auto_flag : {"--headless", "--benchmark", "--showcase", "--auto-menu-test", "--auto-combat", "--auto-walk", "--verify-sky"}) {
                if (a == auto_flag || (a.starts_with(auto_flag) && a[auto_flag.size()] == '=')) automated = true;
            }
        }
    }
    if (path.empty() && !automated) path = default_settings_path();
    if (!off && !path.empty()) {
        cfg.settings_path = path;
        load_settings(path, cfg);
    }
    for (const std::string_view kv : sets) {
        const size_t eq = kv.find('=');
        if (eq == std::string_view::npos || !apply_setting(cfg, kv.substr(0, eq), kv.substr(eq + 1))) {
            std::fprintf(stderr, "Invalid --set '%.*s' (expected KEY=VALUE as in the settings file)\n", static_cast<int>(kv.size()), kv.data());
            return false;
        }
        cfg.settings_loaded = true;
    }
    return true;
}

void apply_best_fps(Config& cfg) {
    cfg.quality = "pvp";
    cfg.shadow_res = -1;
    cfg.shadows = cfg.dynamic_lights = cfg.fxaa = cfg.pbr_maps = false;
    cfg.bloom = false;
    cfg.bloom_explicit = true;
    cfg.particles = "minimal";
    cfg.motion_blur = 0;
    cfg.opaque_ice = true;
    cfg.clouds = false;
    cfg.smooth_terrain = false;
    cfg.first_person_body = false;
    cfg.render_distance = std::min(cfg.render_distance, 8);
    cfg.occlusion_culling = cfg.entity_culling = cfg.spherical_culling = true;
    cfg.vsync = false;
    cfg.fps_limit = 0;
}

void apply_preset(Config& cfg, int preset) {
    if (preset == 0) return apply_best_fps(cfg);
    const Config def;
    cfg.quality = preset == 2 ? "high" : "balanced";
    cfg.shadow_res = -1;
    cfg.shadows = cfg.dynamic_lights = true;
    cfg.clouds = true;
    cfg.opaque_ice = false;
    cfg.particles = preset == 2 ? "all" : def.particles;
    cfg.fxaa = cfg.pbr_maps = preset == 2;
    cfg.bloom = preset == 2;
    cfg.bloom_explicit = preset == 2;
}

int current_preset(const Config& cfg) {
    if (cfg.quality == "pvp" && !cfg.shadows && !cfg.clouds && !cfg.fxaa) return 0;
    if (cfg.quality == "balanced" && cfg.shadows && cfg.clouds && !cfg.fxaa && !cfg.pbr_maps && !cfg.effective_bloom()) return 1;
    if (cfg.quality == "high" && cfg.shadows && cfg.clouds && cfg.fxaa) return 2;
    return -1;
}

const char* fixed_key_name(uint32_t code) {
    switch (code) {
        case 0: return "None";
        case BTN_LEFT: return "Left click";
        case BTN_RIGHT: return "Right click";
        case BTN_MIDDLE: return "Middle click";
        case BTN_SIDE: return "Mouse 4";
        case BTN_EXTRA: return "Mouse 5";
        case BTN_FORWARD: return "Mouse 6";
        case BTN_BACK: return "Mouse 7";
        case BTN_TASK: return "Mouse 8";
        case KEY_ESC: return "Esc";
        case KEY_SPACE: return "Space";
        case KEY_TAB: return "Tab";
        case KEY_ENTER: return "Enter";
        case KEY_BACKSPACE: return "Backspace";
        case KEY_CAPSLOCK: return "Caps Lock";
        case KEY_LEFTSHIFT: return "Left Shift";
        case KEY_RIGHTSHIFT: return "Right Shift";
        case KEY_LEFTCTRL: return "Left Ctrl";
        case KEY_RIGHTCTRL: return "Right Ctrl";
        case KEY_LEFTALT: return "Left Alt";
        case KEY_RIGHTALT: return "Right Alt";
        case KEY_LEFTMETA: return "Super";
        case KEY_UP: return "Up";
        case KEY_DOWN: return "Down";
        case KEY_LEFT: return "Left";
        case KEY_RIGHT: return "Right";
        case KEY_HOME: return "Home";
        case KEY_END: return "End";
        case KEY_PAGEUP: return "Page Up";
        case KEY_PAGEDOWN: return "Page Down";
        case KEY_INSERT: return "Insert";
        case KEY_DELETE: return "Delete";
        case KEY_KPENTER: return "Keypad Enter";
        case KEY_F1: return "F1";
        case KEY_F2: return "F2";
        case KEY_F3: return "F3";
        case KEY_F4: return "F4";
        case KEY_F5: return "F5";
        case KEY_F6: return "F6";
        case KEY_F7: return "F7";
        case KEY_F8: return "F8";
        case KEY_F9: return "F9";
        case KEY_F10: return "F10";
        case KEY_F11: return "F11";
        case KEY_F12: return "F12";
        default: return nullptr;
    }
}

}  // namespace ss
