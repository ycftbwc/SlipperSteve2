#pragma once

#include "core/keybinds.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <unistd.h>
#include <vector>

namespace ss {

struct OutputModeSpec {
    bool requested = false;
    bool list_only = false;
    uint32_t width = 0;
    uint32_t height = 0;
    int32_t refresh_mhz = 0;
};

inline bool parse_output_mode(const char* str, OutputModeSpec& out) {
    out = OutputModeSpec{};
    if (!str || str[0] == '\0') return false;
    if (std::strcmp(str, "list") == 0) {
        out.requested = true;
        out.list_only = true;
        return true;
    }
    const char* x_pos = std::strchr(str, 'x');
    if (!x_pos) x_pos = std::strchr(str, 'X');
    if (!x_pos || x_pos == str) return false;

    char* end_w = nullptr;
    const unsigned long w = std::strtoul(str, &end_w, 10);
    if (end_w != x_pos || w < 320ul || w > 4096ul) return false;

    const char* h_start = x_pos + 1;
    if (h_start[0] == '\0' || h_start[0] < '0' || h_start[0] > '9') return false;
    char* end_h = nullptr;
    const unsigned long h = std::strtoul(h_start, &end_h, 10);
    if (h < 240ul || h > 2160ul) return false;

    int32_t ref_mhz = 0;
    if (*end_h == '@') {
        const char* r_start = end_h + 1;
        if (r_start[0] == '\0' || r_start[0] < '0' || r_start[0] > '9') return false;
        char* end_r = nullptr;
        const double hz = std::strtod(r_start, &end_r);
        if (end_r == r_start) return false;
        if (*end_r != '\0' && std::strcmp(end_r, "Hz") != 0 && std::strcmp(end_r, "hz") != 0) {
            return false;
        }
        const long long mhz = std::llround(hz * 1000.0);
        if (mhz < 24000LL || mhz > 1000000LL) return false;
        ref_mhz = static_cast<int32_t>(mhz);
    } else if (*end_h != '\0') {
        return false;
    }

    out.requested = true;
    out.list_only = false;
    out.width = static_cast<uint32_t>(w);
    out.height = static_cast<uint32_t>(h);
    out.refresh_mhz = ref_mhz;
    return true;
}

struct Config {
    // Visual & PvP settings matching user's 1.8.9 PvP profile
    float fov_deg = 89.0f;           // Static FOV (options.txt fov:0.475 -> ~89 deg), dynamic FOV off
    float mouse_sensitivity = 1.0f;  // Vanilla 1.8.9 200% sensitivity
    bool fullscreen = true;
    bool vsync = false;
    bool tearing = true;
    float render_scale = 1.0f;
    bool render_scale_explicit = false;
    uint32_t width = 1024;
    uint32_t height = 768;
    int render_distance = 8;

    // Configurable PvP mechanics (Q2)
    bool hit_delay_fix = false;                 // Default strict vanilla (leftClickCounter=10 on miss)
    bool item_scroller = true;                  // Configurable ItemScroller
    int item_scroller_ticks_per_click = 1;      // Vanilla-safe C0E rate limit (1 click/tick)
    bool auto_tool = false;                     // Auto-switch to fastest hotbar tool when digging (--autotool)

    // PvP clarity defaults
    bool no_hurt_cam = true;
    bool fullbright = true;
    bool blobbies = true;
    bool disable_glthread = false;              // A/B tunable via --no-glthread
    bool enable_audio = true;                  // Q3: hit/block sound cues via --no-audio toggle
    int volume = 30;                           // Master audio volume 0..100 (default 30%)
    bool show_pvp_hud = true;                  // PvP HUD widgets toggle via --no-pvp-hud
    bool show_armor_hud = false;               // Worn armor HUD/bar disabled by default (--armor-hud to enable)
    bool show_keystrokes = false;              // Disabled by default (--keystrokes to enable)
    bool show_scoreboard = false;              // Disabled by default (--scoreboard or F7 to enable)
    bool scoreboard_numbers = false;           // Disabled by default (--scoreboard-numbers to show)
    bool always_sprint = true;                 // Always Sprint ON by default (F toggles, Ctrl holds)
    bool show_coords = false;                  // XYZ coordinates hidden by default (--coords to enable)

    // Performance, culling & frame pacing
    bool spherical_culling = true;             // Circular horizontal + vertical chunk culling (--no-spherical-cull)
    bool entity_culling = true;                // Voxel DDA entity & nametag occlusion culling (--no-entity-cull)
    bool sky_reuse = true;                     // Keep sky pixels already in the back buffer (--no-sky-reuse)
    bool verify_sky = false;                   // Debug readback check for --sky-reuse (--verify-sky)
    bool dynamic_fps = true;                   // Throttle render rate when window is unfocused (--no-dynamic-fps)
    int unfocused_fps = 15;                    // Target FPS when unfocused (1..60)
    int fps_limit = 0;                         // Optional focused FPS cap (0 = uncapped, 1..1000)
    bool low_latency = false;                  // Minimize GPU queue depth (max_in_flight=1, disable glthread buffering)
    int max_in_flight = 0;                     // 0 = auto (2 uncapped, 1 on --vsync or --low-latency), or explicit 1..3
    bool vsync_pace = true;                    // Submit just before each refresh under --vsync (--no-vsync-pace to disable)
    OutputModeSpec output_mode{};              // Opt-in wlr-output-management mode (--output-mode WxH[@Hz]|list)

    uint32_t effective_max_in_flight() const {
        if (max_in_flight >= 1 && max_in_flight <= 3) return static_cast<uint32_t>(max_in_flight);
        if (low_latency || vsync) return 1u;
        return 2u;
    }

    // Offline identity & connection (Q4: randomized default)
    std::string username;
    std::string connect_host;
    uint16_t connect_port = 25565;
    std::vector<std::string> auto_cmds;
    double auto_quit_seconds = 0.0;

    // Local 1.8.9 assets (read-only runtime loading)
    std::string pack_dir = "/home/user/archive/Minecraft/yenimc/instances/pvp/minecraft/resourcepacks";
    std::string jar_path = "/home/user/archive/Minecraft/yenimc/libraries/com/mojang/minecraft/1.8.9/minecraft-1.8.9-client.jar";
    std::string servers_dat_path = "/home/user/archive/Minecraft/yenimc/instances/pvp/minecraft/servers.dat";
    bool remove_ground_foliage = true;
    bool occlusion_culling = true;
    bool show_hud_in_bench = false;

    // Benchmark & test automation options
    bool benchmark = false;
    bool start_menu = false;
    bool no_menu = false;               // the offline arena instead
    bool auto_menu_test = false;
    bool auto_combat_test = false;
    bool test_use = false;  // headless only: hold right / left click, to look at the poses
    bool test_dig = false;
    std::string test_input;   // headless only: "0.5 key 17 1; 1.0 move 300 200; 1.2 look 90 0", seconds after joining
    std::string test_screen;  // headless only: open this screen, to look at it
    double bench_seconds = 5.0;
    double bench_warmup_seconds = 0.5;
    double auto_walk_seconds = 0.0;
    bool json_output = false;

    // SlipperSteve2 visual, texture pack, showcase & capture options
    std::string pack_path;
    std::string tex_compress = "dxt5";          // dxt5 | bc7 | none
    bool showcase = false;
    std::string preset = "overview";            // overview | village | cave | water | combat
    bool combat_stress = false;
    bool fxaa = false;
    float time_of_day = 1800.0f;                // MC ticks 0..24000 (1800 = golden morning)
    bool has_camera = false;
    float cam_x = 0.0f, cam_y = 75.0f, cam_z = -28.0f;
    float cam_yaw = 0.0f, cam_pitch = 15.0f;
    bool orbit = false;
    std::string screenshot_path;
    uint32_t screenshot_frame = 30;
    std::string record_path;
    double record_seconds = 5.0;
    uint32_t record_fps = 30;
    bool log_gl_caps = false;
    bool headless = false;

    // Phase 3: OptiFine & Fabulously Optimized parity options
    std::string quality = "balanced";           // low | balanced | high | ultra | pvp
    std::string mood = "natural";               // natural | vibrant | cinematic | nostalgia | horror
    std::string weather = "clear";              // clear | rain | snow
    std::string particles = "decreased";        // all | decreased | minimal | off
    int shadow_res = -1;                        // -1 = auto from quality (0, 512, 768, 1024)
    bool shadows = true;
    bool dynamic_lights = true;
    bool capes = true;
    bool clouds = true;
    bool fog = true;
    bool legacy_flat = false;                   // force Phase 0 flat WorldRenderer in online mode
    int biome_blend = 1;                        // 0=1x1, 1=3x3, 2=5x5
    bool better_snow = true;
    bool connected_textures = true;
    std::string season = "default";             // default | spring | summer | autumn | winter
    float pbr_strength = 1.0f;                  // 0.25 .. 1.0
    bool pbr_maps = false;                      // LabPBR normal/spec fetches (default on in high/ultra)
    bool show_f3 = false;
    bool show_fps_corner = false;
    bool cinematic_camera = false;
    float zoom_factor = 3.5f;
    bool rcas_sharpen = false;
    float rcas_strength = 0.25f;
    bool adaptive_fps = true;                  // fewer pixels while the GPU cannot keep up with the monitor
    bool anim_17 = true;
    float hand_scale = 1.0f;
    bool low_fire = true;
    std::string skybox = "procedural";  // procedural|sunset|aurora|nebula
    bool bloom = false;
    bool bloom_explicit = false;
    bool first_person_body = false;
    bool bendy_limbs = true;
    bool clean_screen = false;          // hides everything that is not needed at the moment
    bool hide_fire = false;             // no flames in front of the camera at all
    bool nametag_health = true;         // health of other players next to their name
    std::string nametag_health_style = "hearts";  // hearts | number | both
    bool nametag_hurt = true;           // names turn red for a moment after a hit
    bool smooth_ui = true;              // menus, lists and the F5 camera glide instead of jumping
    bool limb_joints = true;            // knees and elbows, part of the player animations
    bool smooth_terrain = false;
    bool opaque_ice = false;
    std::string hud_theme = "vanilla";  // vanilla|dark|classic|minimal
    int gui_scale = 2;                  // Screen pixels per vanilla HUD pixel (1..3)
    std::string debug_hand_pose;

    // Look: what PvP clients and texture packs usually change
    bool item_physics = true;           // dropped items lie flat on the ground and tumble while falling
    bool skin_layers_3d = true;         // hats, jackets and sleeves as raised pixels instead of a flat shell
    int motion_blur = 0;                // 0..90 percent of the previous frame that stays visible
    uint32_t hit_color = 0xFF1F1A;      // tint of entities that just got hit, 0xRRGGBB
    int hit_color_strength = 68;        // percent
    int particle_multiplier = 1;        // crit and sharpness particles per hit
    bool always_sharpness = false;      // show sharpness particles on every hit
    std::string crosshair = "cross";    // cross | vanilla | dot | circle | t | off
    uint32_t crosshair_color = 0xFFFFFF;
    int crosshair_size = 5;
    int crosshair_gap = 3;
    int crosshair_thickness = 2;
    bool crosshair_outline = false;
    bool crosshair_dynamic = true;      // spreads while swinging, red over an enemy
    bool hitmarker = true;
    bool block_outline = true;
    uint32_t block_outline_color = 0x000000;
    int block_outline_width = 2;        // pixels
    int block_outline_opacity = 40;     // percent
    int block_overlay_opacity = 0;      // percent, filled faces
    int hurt_shake = 70;                // percent of vanilla's camera tilt when hit, away from where the hit came from
    bool view_bobbing = false;          // camera moves while walking, the hand always does
    uint32_t glint_color = 0x8040CC;
    int saturation = 100;               // percent
    int vibrance = 35;                  // percent, lifts pale colors and leaves strong ones alone
    int brightness = 0;                 // percent of extra light in dark places
    std::string time_mode = "server";   // server | real (this computer's clock) | day | noon | sunset | night
    bool server_weather = true;         // rain sent by the server
    bool menu_blur = true;
    float hand_x = 0.0f, hand_y = 0.0f, hand_z = 0.0f;
    bool nametag_background = true;
    bool nametag_shadow = true;
    bool own_nametag = false;           // in third person
    bool nametag_armor = true;
    bool smooth_zoom = true;
    bool food_info = true;              // saturation as gold outlines, what the held food would give
    bool effect_bars = true;            // remaining time of status effects as a bar
    bool damage_numbers = true;         // how much a hit took, next to the crosshair
    bool damage_direction = true;       // red arc on the side a hit came from
    bool auto_login = true;             // answers /login and /register of servers with their own accounts
    bool move_in_gui = false;           // walk while a chest or the inventory is open
    bool auto_jump = false;
    bool trajectory = true;             // path of arrows, pearls and other things before they are thrown
    bool block_debris = true;           // broken blocks fall apart into pieces
    std::string anim_style = "mobends"; // mobends | fresh
    std::string last_server;            // host:port, for the big button in the main menu
    bool smooth_hotbar = true;          // the selection slides to the next slot
    bool smooth_chat = true;

    // HUD parts and chat
    bool vanilla_gui = true;            // chests and menus with the resource pack's own textures
    bool show_potions = true;
    bool show_sprint_status = false;
    bool show_combat_info = false;      // combo counter and reach of the last hit
    bool show_clock = false;
    bool show_boss_bar = true;
    bool show_damage_bars = true;       // durability on item icons
    bool keystrokes_mouse = true;
    bool keystrokes_cps = true;
    bool keystrokes_space = true;
    bool armor_percent = true;
    bool item_name_popup = true;        // held item name above the hotbar
    bool advanced_tooltips = false;     // item ids
    uint32_t hud_text_color = 0xFFFFFF;
    bool hud_chroma = false;
    int hud_background = 50;            // percent
    int text_scale = 1;                 // chat, scoreboard, tab list and HUD text, 1..3 pixels per font pixel
    bool scoreboard_background = true;
    bool tab_heads = true;
    bool tab_ping_numbers = false;
    bool chat_background = false;
    bool chat_heads = true;
    bool chat_compact = true;           // repeated lines become one with a counter
    bool chat_timestamps = false;
    bool chat_highlight = true;         // lines with your name
    int chat_lines = 10;                // while playing, twice as many when open
    bool toggle_sneak = false;
    bool mute_unfocused = false;
    bool lag_warning = true;

    Keybinds keys;
    HudLayout hud;
    std::string settings_path;          // empty = nothing is loaded or saved
    bool settings_loaded = false;
    bool username_chosen = false;       // typed into the menu or saved, not random

    float effective_render_scale(uint32_t win_w, uint32_t win_h) const {
        if (!render_scale_explicit && quality == "balanced" &&
            static_cast<uint64_t>(win_w) * static_cast<uint64_t>(win_h) >= 1920ULL * 1080ULL) {
            return 0.78f;
        }
        return render_scale;
    }

    int effective_shadow_res() const {
        if (!shadows || quality == "low" || quality == "pvp") return 0;
        if (shadow_res >= 0) return shadow_res;
        if (quality == "high" || quality == "ultra") return 1024;
        return 512;
    }

    int effective_skybox_mode() const {
        if (skybox == "sunset") return 1;
        if (skybox == "aurora") return 2;
        if (skybox == "nebula") return 3;
        return 0;
    }

    bool effective_bloom() const {
        if (bloom_explicit) return bloom;
        return quality == "high" || quality == "ultra";
    }

    int effective_mood_id() const {
        if (mood == "vibrant") return 1;
        if (mood == "cinematic") return 2;
        if (mood == "nostalgia") return 3;
        if (mood == "horror") return 4;
        if (mood == "trailer") return 5;
        if (mood == "winter") return 6;
        if (mood == "cozy") return 7;
        return 0;
    }

    int effective_particle_level() const {
        if (particles == "off") return 0;
        if (particles == "minimal") return 1;
        if (particles == "decreased") return 2;
        return 3;
    }
};

// Generates a valid offline Minecraft username (3..16 chars, [A-Za-z0-9_]).
inline std::string generate_random_username() {
    uint32_t rnd = 0;
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd >= 0) {
        ssize_t n = read(fd, &rnd, sizeof(rnd));
        close(fd);
        if (n != static_cast<ssize_t>(sizeof(rnd))) rnd ^= 0x9E3779B9u;
    } else {
        rnd = static_cast<uint32_t>(getpid()) * 2654435761u;
    }
    char buf[24];
    std::snprintf(buf, sizeof(buf), "Slipper_%06x", rnd & 0xFFFFFFu);
    return std::string(buf);
}

// Vanilla 1.8.9 mouse GCD step:
// f = sensitivity * 0.6 + 0.2; gcd = f*f*f * 8.0 * 0.15; delta_deg = raw * gcd
inline double vanilla_mouse_gcd_factor(float sensitivity) {
    const double f = static_cast<double>(sensitivity) * 0.6 + 0.2;
    return f * f * f * 8.0 * 0.15;
}

inline void quantize_vanilla_mouse(double raw_dx, double raw_dy, float sensitivity, double& out_dyaw_deg, double& out_dpitch_deg) {
    const double factor = vanilla_mouse_gcd_factor(sensitivity);
    out_dyaw_deg = raw_dx * factor;
    out_dpitch_deg = raw_dy * factor;
}

// Exact Minecraft 1.8.9 EntityRenderer + Entity.setAngles float/double GCD arithmetic.
inline void apply_vanilla_mouse_delta(double step_dx, double step_dy, float sensitivity, float& yaw, float& pitch) {
    const float f = sensitivity * 0.6f + 0.2f;
    const float f1 = f * f * f * 8.0f;
    const float f2 = static_cast<float>(step_dx) * f1;
    const float f3 = static_cast<float>(step_dy) * f1;
    yaw = static_cast<float>(static_cast<double>(yaw) + static_cast<double>(f2) * 0.15);
    pitch = std::clamp(
        static_cast<float>(static_cast<double>(pitch) + static_cast<double>(f3) * 0.15),
        -90.0f, 90.0f);
}

/// The next share of the full resolution per axis, between 0.6 and 1. Pixels cost time, and there are share * share of them.
/// It closes in on the target in small steps and leaves a band around it alone, so the picture stays calm.
/// `direct`: the world goes straight into the window, which only works at full size and is worth a lot of missed frames.
inline float adapt_resolution(float share, double gpu_ms, double target_ms, bool direct) {
    if (gpu_ms <= 0.0 || target_ms <= 0.0) return share;
    const double load = gpu_ms / target_ms;
    if (direct && load < 1.6) return 1.0f;
    if (load > 0.82 && load < 1.0) return share;
    const float want = share * static_cast<float>(std::sqrt(0.92 / load));
    const float next = share + std::clamp((want - share) * 0.25f, -0.05f, 0.02f);
    return std::clamp(std::round(next * 128.0f) / 128.0f, 0.6f, 1.0f);
}

inline bool is_valid_username(const std::string& name) {
    if (name.size() < 3 || name.size() > 16) return false;
    for (unsigned char c : name) {
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
        if (!ok) return false;
    }
    return true;
}

enum class CliParseStatus {
    Ok,
    Help,
    Error,
};

inline CliParseStatus parse_cli(int argc, char** argv, Config& cfg) {
    if (cfg.username.empty()) {
        cfg.username = generate_random_username();
    }

    struct BoolFlag {
        const char* name;
        bool Config::* member;
        bool value;
    };
    static constexpr BoolFlag kBoolFlags[] = {
        {"--menu", &Config::start_menu, true},
        {"--no-menu", &Config::no_menu, true},
        {"--armor-hud", &Config::show_armor_hud, true},
        {"--no-armor-hud", &Config::show_armor_hud, false},
        {"--keystrokes", &Config::show_keystrokes, true},
        {"--no-keystrokes", &Config::show_keystrokes, false},
        {"--scoreboard", &Config::show_scoreboard, true},
        {"--no-scoreboard", &Config::show_scoreboard, false},
        {"--scoreboard-numbers", &Config::scoreboard_numbers, true},
        {"--no-scoreboard-numbers", &Config::scoreboard_numbers, false},
        {"--always-sprint", &Config::always_sprint, true},
        {"--toggle-sprint", &Config::always_sprint, true},
        {"--no-always-sprint", &Config::always_sprint, false},
        {"--no-toggle-sprint", &Config::always_sprint, false},
        {"--coords", &Config::show_coords, true},
        {"--no-coords", &Config::show_coords, false},
        {"--vsync", &Config::vsync, true},
        {"--no-vsync", &Config::vsync, false},
        {"--fullscreen", &Config::fullscreen, true},
        {"--no-fullscreen", &Config::fullscreen, false},
        {"--windowed", &Config::fullscreen, false},
        {"--tearing", &Config::tearing, true},
        {"--no-tearing", &Config::tearing, false},
        {"--glthread", &Config::disable_glthread, false},
        {"--no-glthread", &Config::disable_glthread, true},
        {"--hit-delay-fix", &Config::hit_delay_fix, true},
        {"--no-hit-delay-fix", &Config::hit_delay_fix, false},
        {"--item-scroller", &Config::item_scroller, true},
        {"--no-item-scroller", &Config::item_scroller, false},
        {"--autotool", &Config::auto_tool, true},
        {"--auto-tool", &Config::auto_tool, true},
        {"--no-autotool", &Config::auto_tool, false},
        {"--no-auto-tool", &Config::auto_tool, false},
        {"--spherical-cull", &Config::spherical_culling, true},
        {"--no-spherical-cull", &Config::spherical_culling, false},
        {"--entity-cull", &Config::entity_culling, true},
        {"--no-entity-cull", &Config::entity_culling, false},
        {"--sky-reuse", &Config::sky_reuse, true},
        {"--no-sky-reuse", &Config::sky_reuse, false},
        {"--verify-sky", &Config::verify_sky, true},
        {"--dynamic-fps", &Config::dynamic_fps, true},
        {"--no-dynamic-fps", &Config::dynamic_fps, false},
        {"--low-latency", &Config::low_latency, true},
        {"--no-low-latency", &Config::low_latency, false},
        {"--vsync-pace", &Config::vsync_pace, true},
        {"--no-vsync-pace", &Config::vsync_pace, false},
        {"--blobbies", &Config::blobbies, true},
        {"--no-blobbies", &Config::blobbies, false},
        {"--audio", &Config::enable_audio, true},
        {"--no-audio", &Config::enable_audio, false},
        {"--pvp-hud", &Config::show_pvp_hud, true},
        {"--no-pvp-hud", &Config::show_pvp_hud, false},
        {"--no-hud", &Config::show_pvp_hud, false},
        {"--occlusion", &Config::occlusion_culling, true},
        {"--no-occlusion", &Config::occlusion_culling, false},
        {"--benchmark", &Config::benchmark, true},
        {"--auto-menu-test", &Config::auto_menu_test, true},
        {"--auto-combat", &Config::auto_combat_test, true},
        {"--test-use", &Config::test_use, true},
        {"--test-dig", &Config::test_dig, true},
        {"--hud", &Config::show_hud_in_bench, true},
        {"--json", &Config::json_output, true},
        {"--showcase", &Config::showcase, true},
        {"--combat-stress", &Config::combat_stress, true},
        {"--fxaa", &Config::fxaa, true},
        {"--no-fxaa", &Config::fxaa, false},
        {"--orbit", &Config::orbit, true},
        {"--log-gl-caps", &Config::log_gl_caps, true},
        {"--headless", &Config::headless, true},
        {"--shadows", &Config::shadows, true},
        {"--no-shadows", &Config::shadows, false},
        {"--dynamic-lights", &Config::dynamic_lights, true},
        {"--no-dynamic-lights", &Config::dynamic_lights, false},
        {"--capes", &Config::capes, true},
        {"--no-capes", &Config::capes, false},
        {"--clouds", &Config::clouds, true},
        {"--no-clouds", &Config::clouds, false},
        {"--fog", &Config::fog, true},
        {"--no-fog", &Config::fog, false},
        {"--legacy-flat", &Config::legacy_flat, true},
        {"--better-snow", &Config::better_snow, true},
        {"--no-better-snow", &Config::better_snow, false},
        {"--ctm", &Config::connected_textures, true},
        {"--no-ctm", &Config::connected_textures, false},
        {"--f3", &Config::show_f3, true},
        {"--fps-hud", &Config::show_fps_corner, true},
        {"--no-fps-hud", &Config::show_fps_corner, false},
        {"--cinematic", &Config::cinematic_camera, true},
        {"--rcas", &Config::rcas_sharpen, true},
        {"--no-rcas", &Config::rcas_sharpen, false},
        {"--pbr", &Config::pbr_maps, true},
        {"--no-pbr", &Config::pbr_maps, false},
        {"--adaptive-fps", &Config::adaptive_fps, true},
        {"--no-adaptive-fps", &Config::adaptive_fps, false},
        {"--anim-17", &Config::anim_17, true},
        {"--no-anim-17", &Config::anim_17, false},
        {"--low-fire", &Config::low_fire, true},
        {"--no-low-fire", &Config::low_fire, false},
        {"--hide-fire", &Config::hide_fire, true},
        {"--clean-screen", &Config::clean_screen, true},
        {"--no-clean-screen", &Config::clean_screen, false},
        {"--first-person-body", &Config::first_person_body, true},
        {"--no-first-person-body", &Config::first_person_body, false},
        {"--bendy-limbs", &Config::bendy_limbs, true},
        {"--no-bendy-limbs", &Config::bendy_limbs, false},
        {"--smooth-terrain", &Config::smooth_terrain, true},
        {"--no-smooth-terrain", &Config::smooth_terrain, false},
        {"--opaque-ice", &Config::opaque_ice, true},
        {"--no-opaque-ice", &Config::opaque_ice, false},
    };

    bool port_overridden = false;
    // Values from the settings file are choices too; --quality on the command line starts over
    bool keep_saved = cfg.settings_loaded;
    for (int i = 1; i < argc && keep_saved; ++i) {
        if (std::strncmp(argv[i], "--quality", 9) == 0) {
            keep_saved = false;
            cfg.shadows = cfg.dynamic_lights = true;
        }
    }
    bool shadows_explicit = keep_saved;
    bool dyn_lights_explicit = keep_saved;
    bool particles_explicit = keep_saved;
    bool fxaa_explicit = keep_saved;
    bool rcas_explicit = keep_saved;
    bool pbr_explicit = keep_saved;
    for (int i = 1; i < argc; ++i) {
        const char* raw_a = argv[i];
        const char* eq = (std::strncmp(raw_a, "--", 2) == 0) ? std::strchr(raw_a, '=') : nullptr;
        const std::string key = eq
            ? std::string(raw_a, static_cast<size_t>(eq - raw_a))
            : std::string(raw_a);
        const char* eq_val = eq ? (eq + 1) : nullptr;

        auto need_val = [&](const char* flag_name, bool allow_leading_dash = false) -> const char* {
            if (eq_val != nullptr) {
                if (eq_val[0] == '\0') {
                    std::fprintf(stderr, "Missing value for %s\n", flag_name);
                    return nullptr;
                }
                return eq_val;
            }
            if (i + 1 >= argc) {
                std::fprintf(stderr, "Missing value for %s\n", flag_name);
                return nullptr;
            }
            const char* v = argv[i + 1];
            if (!allow_leading_dash && v[0] == '-') {
                std::fprintf(stderr, "Missing value for %s (got flag '%s')\n", flag_name, v);
                return nullptr;
            }
            ++i;
            return v;
        };
        auto reject_eq = [&]() -> bool {
            if (eq_val != nullptr) {
                std::fprintf(stderr, "Flag '%s' does not take a value ('%s')\n", key.c_str(), eq_val);
                return true;
            }
            return false;
        };

        if (key == "--help" || key == "-h") {
            if (reject_eq()) return CliParseStatus::Error;
            std::printf(
                "SlipperSteve (1.8.9 Native PvP Client)\n"
                "Usage: slippersteve [options] (both --flag VAL and --flag=VAL supported)\n"
                "  --connect HOST[:PORT]   Connect to a 1.8.9 server (--server, -c, connect)\n"
                "  --port PORT             Override server port 1..65535 (-p)\n"
                "  --menu / --no-menu      Main menu (the default without --connect) / offline arena\n"
                "  --user NAME             Set offline username (--username, -u; default random)\n"
                "  --windowed/--fullscreen Window mode (default fullscreen)\n"
                "  --width W --height H    Window/framebuffer dimensions (default 1024x768)\n"
                "  --render-scale F        Internal render scale 0.25..1.0 (default 1.0)\n"
                "  --chunks N              Chunk radius 0..16 (--render-distance, default 8)\n"
                "  --fov DEG               Static FOV in degrees (default 89.0)\n"
                "  --sens F                Mouse sensitivity 0.0..2.0 (--sensitivity, default 1.0)\n"
                "  --vsync / --no-vsync    One frame per refresh, submitted just before it: lowest latency without tearing\n"
                "  --tearing / --no-tearing Wayland async tearing hint (default on)\n"
                "  --glthread / --no-glthread Toggle mesa_glthread before EGL init\n"
                "  --hit-delay-fix         Enable 1.7-style hit delay fix (default off)\n"
                "  --item-scroller-ticks N ItemScroller C0E ticks/click (default 1)\n"
                "  --no-item-scroller      Disable Shift+Drag ItemScroller\n"
                "  --autotool              Auto-switch to fastest hotbar tool when digging (default off)\n"
                "  --no-autotool           Disable AutoTool (--auto-tool / --no-auto-tool)\n"
                "  --armor-hud             Show worn armor icons/bar (default off)\n"
                "  --keystrokes            Show WASD/LMB/RMB/SPACE keystrokes HUD (default off)\n"
                "  --scoreboard            Show compact scoreboard sidebar (default off, F7)\n"
                "  --scoreboard-numbers    Show numeric scores on scoreboard sidebar\n"
                "  --always-sprint         Start with ToggleSprint ON (default; --toggle-sprint, F)\n"
                "  --no-always-sprint      Start with ToggleSprint OFF (--no-toggle-sprint)\n"
                "  --coords / --no-coords  Show XYZ coordinates on HUD (default off)\n"
                "  --no-pvp-hud / --no-hud Disable HUD info/CPS bars\n"
                "  --no-blobbies           Disable Blobbies smooth silhouette styling\n"
                "  --no-audio              Disable hit/crit/hurt/block audio cues\n"
                "  --volume N              Master audio volume 0..100 (default 30)\n"
                "  --servers-dat PATH      Path to servers.dat NBT file\n"
                "  --pack-dir PATH         Directory with local resource packs\n"
                "  --jar-path PATH         Path to local 1.8.9 client jar\n"
                "  --no-occlusion          Disable section BFS occlusion culling\n"
                "  --no-sky-reuse          Repaint the whole sky every frame (default: only where it changed)\n"
                "  --verify-sky            Debug: read frames back and fail on stale sky pixels\n"
                "  --no-spherical-cull     Disable circular horizontal/vertical chunk culling\n"
                "  --no-entity-cull        Disable voxel DDA entity/nametag occlusion culling\n"
                "  --no-dynamic-fps        Disable unfocused window FPS throttling\n"
                "  --unfocused-fps N       Unfocused target FPS 1..60 (default 15)\n"
                "  --fps-limit N           Optional focused FPS cap 0..1000 (default 0 = uncapped)\n"
                "  --low-latency           Minimize GPU queue depth (max-in-flight=1, no-glthread)\n"
                "  --max-in-flight N       Explicit GPU frames-in-flight 1..3 (default auto)\n"
                "  --no-vsync-pace         Plain EGL vsync instead of refresh-timed submission\n"
                "  --output-mode WxH[@Hz]|list Switch display mode for run and restore on exit\n"
                "  --cmd STRING            Send chat/command after joining (repeatable)\n"
                "  --auto-quit N           Exit cleanly after N seconds\n"
                "  --auto-walk N           Automated walk/sprint/jump test for N sec\n"
                "  --auto-menu-test        Automated Compass->S2D->Click menu switch test\n"
                "  --auto-combat           Automated aim->C0A->C02->S1A combat test\n"
                "  --benchmark             Run deterministic PvP arena benchmark\n"
                "  --seconds N / --warmup N Benchmark duration/warmup (default 5.0 / 0.5)\n"
                "  --hud / --json          Draw HUD in --benchmark / print JSON summary\n"
                "  --pack PATH             Load compiled .ss2pack realistic PBR bundle\n"
                "  --tex-compress MODE     Texture compression: dxt5 | bc7 | none (default dxt5)\n"
                "  --showcase              Load scenic 16x16 chunk showcase world\n"
                "  --preset NAME           overview | village | cave | water | combat\n"
                "  --combat-stress         Spawn 24 animated combat entities for FPS test\n"
                "  --time TICKS            Time of day 0..24000 (default 1800 golden morning)\n"
                "  --camera X,Y,Z,YAW,PITCH Override deterministic camera pose\n"
                "  --orbit                 Smooth camera orbit around showcase target\n"
                "  --screenshot PATH       Capture PNG screenshot (with --screenshot-frame N)\n"
                "  --record PATH           Capture MP4 clip (--record-seconds S --record-fps F)\n"
                "  --fxaa / --no-fxaa      Toggle post-ACES FXAA pass (default on)\n"
                "  --quality PRESET        low | balanced | high | ultra | pvp (default balanced)\n"
                "  --mood PRESET           natural | vibrant | cinematic | nostalgia | horror\n"
                "  --weather MODE          clear | rain | snow (default clear)\n"
                "  --particles MODE        all | decreased | minimal | off (default all)\n"
                "  --shadow-res N          Shadow map size 0|512|768|1024 (-1=auto)\n"
                "  --shadows/--no-shadows  Toggle real-time sun shadows (default on)\n"
                "  --dynamic-lights/--no-dynamic-lights Toggle handheld/entity lights\n"
                "  --capes/--no-capes      Toggle billowing 3D capes (default on)\n"
                "  --clouds/--no-clouds    Toggle sky clouds (default on)\n"
                "  --fog/--no-fog          Toggle atmospheric fog (default on)\n"
                "  --ctm/--no-ctm          Toggle connected borderless glass/grass\n"
                "  --better-snow/--no-better-snow Toggle OptiFine Better Snow\n"
                "  --biome-blend N         0 (1x1) | 1 (3x3) | 2 (5x5)\n"
                "  --season NAME           default | spring | summer | autumn | winter\n"
                "  --pbr-strength F        LabPBR specular/normal strength 0.25..1.0\n"
                "  --zoom-factor F         Zoom multiplier for C key (default 3.5)\n"
                "  --f3 / --cinematic      Start with F3 debug / F8 cinematic camera\n"
                "  --fps-hud/--no-fps-hud  Compact top-left FPS pill (Sodium Extra)\n"
                "  --gui-scale 1|2|3       Size of the vanilla HUD (default 2)\n"
                "  --hud-theme NAME        vanilla or one of the custom looks (default vanilla)\n"
                "  --settings PATH         Settings file (default ~/.config/slippersteve2/settings.conf)\n"
                "  --no-settings           Ignore the settings file and do not write it\n"
                "  --set KEY=VALUE         Change one line of the settings file for this run only\n"
                "  --test-screen NAME      Headless: open a screen for a screenshot (pause, settingsN, controls, servers,\n"
                "                          direct, hud, sign, inventory, chat, disconnected)\n"
                "\nIn the game: Esc opens the menu, O the settings, right Shift moves HUD parts.\n\n"
                "  --legacy-flat           Force Phase 0 flat renderer in online mode\n"
                "  --log-gl-caps           Log GPU texture/compression/anisotropy caps\n"
                "  --headless              Silent offscreen UHD 605 EGL mode (no window/audio)\n");
            return CliParseStatus::Help;
        }

        bool matched_bool = false;
        for (const BoolFlag& bf : kBoolFlags) {
            if (key == bf.name) {
                if (reject_eq()) return CliParseStatus::Error;
                cfg.*(bf.member) = bf.value;
                if (bf.member == &Config::shadows) shadows_explicit = true;
                if (bf.member == &Config::dynamic_lights) dyn_lights_explicit = true;
                if (bf.member == &Config::fxaa) fxaa_explicit = true;
                if (bf.member == &Config::rcas_sharpen) rcas_explicit = true;
                if (bf.member == &Config::pbr_maps) pbr_explicit = true;
                matched_bool = true;
                break;
            }
        }
        if (matched_bool) continue;

        if (key == "--seconds") {
            const char* v = need_val(key.c_str());
            if (!v) return CliParseStatus::Error;
            cfg.bench_seconds = std::max(0.2, std::strtod(v, nullptr));
        } else if (key == "--warmup") {
            const char* v = need_val(key.c_str());
            if (!v) return CliParseStatus::Error;
            cfg.bench_warmup_seconds = std::max(0.0, std::strtod(v, nullptr));
        } else if (key == "--chunks" || key == "--render-distance") {
            const char* v = need_val(key.c_str());
            if (!v) return CliParseStatus::Error;
            cfg.render_distance = std::clamp(static_cast<int>(std::strtol(v, nullptr, 10)), 0, 16);
        } else if (key == "--render-scale") {
            const char* v = need_val(key.c_str());
            if (!v) return CliParseStatus::Error;
            cfg.render_scale = std::clamp(static_cast<float>(std::strtod(v, nullptr)), 0.25f, 1.0f);
            cfg.render_scale_explicit = true;
        } else if (key == "--rcas-strength") {
            const char* v = need_val(key.c_str());
            if (!v) return CliParseStatus::Error;
            cfg.rcas_strength = std::clamp(static_cast<float>(std::strtod(v, nullptr)), 0.0f, 1.0f);
        } else if (key == "--width") {
            const char* v = need_val(key.c_str());
            if (!v) return CliParseStatus::Error;
            cfg.width = std::max(320u, static_cast<uint32_t>(std::strtoul(v, nullptr, 10)));
        } else if (key == "--height") {
            const char* v = need_val(key.c_str());
            if (!v) return CliParseStatus::Error;
            cfg.height = std::max(240u, static_cast<uint32_t>(std::strtoul(v, nullptr, 10)));
        } else if (key == "--user" || key == "--username" || key == "-u") {
            const char* v = need_val(key.c_str());
            if (!v) return CliParseStatus::Error;
            if (!is_valid_username(v)) {
                std::fprintf(stderr, "Invalid username '%s' (must be 3..16 chars [A-Za-z0-9_])\n", v);
                return CliParseStatus::Error;
            }
            cfg.username = v;
        } else if (key == "--fov") {
            const char* v = need_val(key.c_str());
            if (!v) return CliParseStatus::Error;
            cfg.fov_deg = std::clamp(static_cast<float>(std::strtod(v, nullptr)), 30.0f, 130.0f);
        } else if (key == "--sens" || key == "--sensitivity") {
            const char* v = need_val(key.c_str());
            if (!v) return CliParseStatus::Error;
            cfg.mouse_sensitivity = std::clamp(static_cast<float>(std::strtod(v, nullptr)), 0.0f, 2.0f);
        } else if (key == "--item-scroller-ticks") {
            const char* v = need_val(key.c_str());
            if (!v) return CliParseStatus::Error;
            cfg.item_scroller_ticks_per_click = std::clamp(static_cast<int>(std::strtol(v, nullptr, 10)), 1, 20);
        } else if (key == "--unfocused-fps") {
            const char* v = need_val(key.c_str());
            if (!v) return CliParseStatus::Error;
            cfg.unfocused_fps = std::clamp(static_cast<int>(std::strtol(v, nullptr, 10)), 1, 60);
        } else if (key == "--fps-limit") {
            const char* v = need_val(key.c_str());
            if (!v) return CliParseStatus::Error;
            cfg.fps_limit = std::clamp(static_cast<int>(std::strtol(v, nullptr, 10)), 0, 1000);
        } else if (key == "--gui-scale") {
            const char* v = need_val(key.c_str());
            if (!v) return CliParseStatus::Error;
            cfg.gui_scale = std::clamp(static_cast<int>(std::strtol(v, nullptr, 10)), 1, 3);
        } else if (key == "--volume") {
            const char* v = need_val(key.c_str());
            if (!v) return CliParseStatus::Error;
            cfg.volume = std::clamp(static_cast<int>(std::strtol(v, nullptr, 10)), 0, 100);
        } else if (key == "--max-in-flight") {
            const char* v = need_val(key.c_str());
            if (!v) return CliParseStatus::Error;
            char* end = nullptr;
            const long q = std::strtol(v, &end, 10);
            if (end == v || *end != '\0' || q < 1 || q > 3) {
                std::fprintf(stderr, "Invalid --max-in-flight '%s' (must be 1..3)\n", v);
                return CliParseStatus::Error;
            }
            cfg.max_in_flight = static_cast<int>(q);
        } else if (key == "--output-mode") {
            const char* v = need_val(key.c_str());
            if (!v) return CliParseStatus::Error;
            if (!parse_output_mode(v, cfg.output_mode)) {
                std::fprintf(stderr, "Invalid --output-mode '%s' (expected WxH[@Hz] or list)\n", v);
                return CliParseStatus::Error;
            }
        } else if (key == "--servers-dat") {
            const char* v = need_val(key.c_str(), true);
            if (!v) return CliParseStatus::Error;
            cfg.servers_dat_path = v;
        } else if (key == "--connect" || key == "--server" || key == "-c" || key == "connect") {
            const char* v = need_val(key.c_str(), false);
            if (!v) return CliParseStatus::Error;
            std::string s(v);
            size_t colon = s.rfind(':');
            if (colon != std::string::npos && s.find(']') == std::string::npos) {
                cfg.connect_host = s.substr(0, colon);
                const unsigned long p = std::strtoul(s.substr(colon + 1).c_str(), nullptr, 10);
                if (p >= 1 && p <= 65535) {
                    cfg.connect_port = static_cast<uint16_t>(p);
                    port_overridden = true;
                } else if (!port_overridden) {
                    cfg.connect_port = 25565;
                }
            } else {
                cfg.connect_host = s;
                if (!port_overridden) cfg.connect_port = 25565;
            }
        } else if (key == "--port" || key == "-p") {
            const char* v = need_val(key.c_str(), false);
            if (!v) return CliParseStatus::Error;
            char* end = nullptr;
            const unsigned long p = std::strtoul(v, &end, 10);
            if (end == v || *end != '\0' || p < 1 || p > 65535) {
                std::fprintf(stderr, "Invalid port '%s' (must be 1..65535)\n", v);
                return CliParseStatus::Error;
            }
            cfg.connect_port = static_cast<uint16_t>(p);
            port_overridden = true;
        } else if (key == "--cmd") {
            const char* v = need_val(key.c_str(), true);
            if (!v) return CliParseStatus::Error;
            cfg.auto_cmds.emplace_back(v);
        } else if (key == "--auto-quit") {
            const char* v = need_val(key.c_str());
            if (!v) return CliParseStatus::Error;
            cfg.auto_quit_seconds = std::max(0.1, std::strtod(v, nullptr));
        } else if (key == "--auto-walk") {
            const char* v = need_val(key.c_str());
            if (!v) return CliParseStatus::Error;
            cfg.auto_walk_seconds = std::max(0.1, std::strtod(v, nullptr));
        } else if (key == "--pack-dir") {
            const char* v = need_val(key.c_str(), true);
            if (!v) return CliParseStatus::Error;
            cfg.pack_dir = v;
        } else if (key == "--jar-path") {
            const char* v = need_val(key.c_str(), true);
            if (!v) return CliParseStatus::Error;
            cfg.jar_path = v;
        } else if (key == "--pack") {
            const char* v = need_val(key.c_str(), true);
            if (!v) return CliParseStatus::Error;
            cfg.pack_path = v;
        } else if (key == "--tex-compress") {
            const char* v = need_val(key.c_str());
            if (!v) return CliParseStatus::Error;
            cfg.tex_compress = v;
        } else if (key == "--preset") {
            const char* v = need_val(key.c_str());
            if (!v) return CliParseStatus::Error;
            cfg.preset = v;
        } else if (key == "--time") {
            const char* v = need_val(key.c_str(), true);
            if (!v) return CliParseStatus::Error;
            cfg.time_of_day = static_cast<float>(std::strtod(v, nullptr));
        } else if (key == "--camera") {
            const char* v = need_val(key.c_str(), true);
            if (!v) return CliParseStatus::Error;
            float cx = 0, cy = 0, cz = 0, cyaw = 0, cpitch = 0;
            if (std::sscanf(v, "%f,%f,%f,%f,%f", &cx, &cy, &cz, &cyaw, &cpitch) != 5) {
                std::fprintf(stderr, "Invalid --camera '%s' (expected x,y,z,yaw,pitch)\n", v);
                return CliParseStatus::Error;
            }
            cfg.has_camera = true;
            cfg.cam_x = cx; cfg.cam_y = cy; cfg.cam_z = cz;
            cfg.cam_yaw = cyaw; cfg.cam_pitch = cpitch;
        } else if (key == "--screenshot") {
            const char* v = need_val(key.c_str(), true);
            if (!v) return CliParseStatus::Error;
            cfg.screenshot_path = v;
        } else if (key == "--screenshot-frame") {
            const char* v = need_val(key.c_str());
            if (!v) return CliParseStatus::Error;
            cfg.screenshot_frame = std::max(1u, static_cast<uint32_t>(std::strtoul(v, nullptr, 10)));
        } else if (key == "--record") {
            const char* v = need_val(key.c_str(), true);
            if (!v) return CliParseStatus::Error;
            cfg.record_path = v;
        } else if (key == "--record-seconds") {
            const char* v = need_val(key.c_str());
            if (!v) return CliParseStatus::Error;
            cfg.record_seconds = std::max(0.2, std::strtod(v, nullptr));
        } else if (key == "--record-fps") {
            const char* v = need_val(key.c_str());
            if (!v) return CliParseStatus::Error;
            cfg.record_fps = std::clamp(static_cast<uint32_t>(std::strtoul(v, nullptr, 10)), 1u, 120u);
        } else if (key == "--quality") {
            const char* v = need_val(key.c_str());
            if (!v) return CliParseStatus::Error;
            cfg.quality = v;
        } else if (key == "--bloom" || key == "--no-bloom") {
            cfg.bloom = (key == "--bloom");
            cfg.bloom_explicit = true;
        } else if (key == "--skybox") {
            const char* v = need_val(key.c_str());
            if (!v) return CliParseStatus::Error;
            cfg.skybox = v;
        } else if (key == "--hud-theme") {
            const char* v = need_val(key.c_str());
            if (!v) return CliParseStatus::Error;
            cfg.hud_theme = v;
        } else if (key == "--mood") {
            const char* v = need_val(key.c_str());
            if (!v) return CliParseStatus::Error;
            cfg.mood = v;
        } else if (key == "--weather") {
            const char* v = need_val(key.c_str());
            if (!v) return CliParseStatus::Error;
            cfg.weather = v;
        } else if (key == "--particles") {
            const char* v = need_val(key.c_str());
            if (!v) return CliParseStatus::Error;
            cfg.particles = v;
            particles_explicit = true;
        } else if (key == "--season") {
            const char* v = need_val(key.c_str());
            if (!v) return CliParseStatus::Error;
            cfg.season = v;
        } else if (key == "--pbr-strength") {
            const char* v = need_val(key.c_str());
            if (!v) return CliParseStatus::Error;
            cfg.pbr_strength = std::clamp(static_cast<float>(std::strtod(v, nullptr)), 0.25f, 1.0f);
        } else if (key == "--shadow-res") {
            const char* v = need_val(key.c_str());
            if (!v) return CliParseStatus::Error;
            const int sr = static_cast<int>(std::strtol(v, nullptr, 10));
            cfg.shadow_res = (sr <= 0) ? 0 : std::clamp(sr, 256, 2048);
        } else if (key == "--biome-blend") {
            const char* v = need_val(key.c_str());
            if (!v) return CliParseStatus::Error;
            cfg.biome_blend = std::clamp(static_cast<int>(std::strtol(v, nullptr, 10)), 0, 2);
        } else if (key == "--zoom-factor") {
            const char* v = need_val(key.c_str());
            if (!v) return CliParseStatus::Error;
            cfg.zoom_factor = std::clamp(static_cast<float>(std::strtod(v, nullptr)), 1.5f, 12.0f);
        } else if (key == "--hand-scale") {
            const char* v = need_val(key.c_str());
            if (!v) return CliParseStatus::Error;
            cfg.hand_scale = std::clamp(static_cast<float>(std::strtod(v, nullptr)), 0.4f, 1.5f);
        } else if (key == "--settings" || key == "--set") {
            if (!need_val(key.c_str())) return CliParseStatus::Error;  // read before parse_cli()
        } else if (key == "--no-settings") {
            if (reject_eq()) return CliParseStatus::Error;
        } else if (key == "--test-input") {
            const char* v = need_val(key.c_str());
            if (!v) return CliParseStatus::Error;
            cfg.test_input = v;
        } else if (key == "--test-screen") {
            const char* v = need_val(key.c_str());
            if (!v) return CliParseStatus::Error;
            cfg.test_screen = v;
        } else if (key == "--debug-hand-pose") {
            const char* v = need_val(key.c_str());
            if (!v) return CliParseStatus::Error;
            cfg.debug_hand_pose = v;
        } else {
            std::fprintf(stderr, "Unknown argument: %s (run with --help for options)\n", raw_a);
            return CliParseStatus::Error;
        }
    }
    if (cfg.quality == "pvp" || cfg.quality == "low") {
        if (!shadows_explicit) cfg.shadows = false;
        if (!dyn_lights_explicit) cfg.dynamic_lights = false;
        if (!particles_explicit) cfg.particles = "minimal";
        if (!fxaa_explicit) cfg.fxaa = false;
        if (!rcas_explicit) cfg.rcas_sharpen = false;
        if (!pbr_explicit) cfg.pbr_maps = false;
    } else if (cfg.quality == "high" || cfg.quality == "ultra") {
        if (!particles_explicit) cfg.particles = "all";
        if (!fxaa_explicit) cfg.fxaa = true;
        if (!pbr_explicit) cfg.pbr_maps = true;
    } else {
        if (!particles_explicit) cfg.particles = "decreased";
        if (!fxaa_explicit) cfg.fxaa = false;
        if (!rcas_explicit) cfg.rcas_sharpen = false;
        if (!pbr_explicit) cfg.pbr_maps = false;
    }
    if (cfg.low_latency) {
        cfg.disable_glthread = true;
    }
    if (cfg.headless) {
        cfg.enable_audio = false;
    }
    return CliParseStatus::Ok;
}

}  // namespace ss
