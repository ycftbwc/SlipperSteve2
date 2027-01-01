#include "audio/acoustics.hpp"
#include "audio/sound_cues.hpp"
#include "bench/arena_scene.hpp"
#include "bench/scenic_scene.hpp"
#include "core/bench.hpp"
#include "core/clock.hpp"
#include "core/config.hpp"
#include "core/disk_cache.hpp"
#include "core/settings.hpp"
#include "core/types.hpp"
#include "game/logins.hpp"
#include "game/server_list.hpp"
#include "game/session.hpp"
#include "game/trajectory.hpp"
#include "platform/wayland_window.hpp"
#include "render/capture.hpp"
#include "render/debris.hpp"
#include "render/entity_renderer.hpp"
#include "render/frustum.hpp"
#include "render/gl_loader.hpp"
#include "render/hud_renderer.hpp"
#include "render/panorama.hpp"
#include "net/chat_json.hpp"
#include "ui/chat_ui.hpp"
#include "ui/containers.hpp"
#include "ui/face_store.hpp"
#include "ui/hud_widgets.hpp"
#include "ui/menus.hpp"
#include "render/item_atlas.hpp"
#include "render/particle_renderer.hpp"
#include "render/post_effects.hpp"
#include "render/world_text.hpp"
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
#include <unordered_map>
#include <vector>

namespace {

/// Hypixel bans looking around with a locked body and previews of arrow paths, so both stay off there.
bool freelook_banned(const std::string& host) { return host.ends_with("hypixel.net") || host.ends_with("hypixel.io"); }

volatile sig_atomic_t g_stop_requested = 0;

void handle_stop_signal(int) {
    g_stop_requested = 1;
}

constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;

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

ss::Vec3 season_tint_for(const std::string& season) {
    if (season == "spring") return {1.05f, 1.08f, 0.95f};
    if (season == "autumn") return {1.28f, 0.88f, 0.48f};
    if (season == "winter") return {0.82f, 0.90f, 1.08f};
    return {1.0f, 1.0f, 1.0f};
}

/// One frame of input on its way from the event loop to whatever menu is drawn later in the frame.
struct UiInput {
    std::vector<ss::KeyEvent> keys;
    std::vector<ss::MouseEvent> clicks;
    int scroll = 0;
    ss::UiRect drag{};

    void clear() {
        keys.clear();
        clicks.clear();
        scroll = 0;
    }
};

ss::Ui make_ui(ss::HudRenderer& hud, const ss::WaylandWindow& window, const ss::Config& cfg, UiInput& in) {
    ss::Ui ui(hud);
    ui.w = static_cast<float>(window.width());
    ui.h = static_cast<float>(window.height());
    // Like ScaledResolution: never so large that fewer than 320x240 GUI pixels are left
    ui.s = std::clamp<uint32_t>(static_cast<uint32_t>(cfg.gui_scale), 1u, std::max(1u, std::min(window.width() / 320u, window.height() / 240u)));
    ui.mx = window.cursor_x();
    ui.my = window.cursor_y();
    ui.lmb_down = window.is_mouse_button_down(BTN_LEFT);
    ui.shift = window.is_key_down(KEY_LEFTSHIFT) || window.is_key_down(KEY_RIGHTSHIFT);
    ui.ctrl = window.is_key_down(KEY_LEFTCTRL) || window.is_key_down(KEY_RIGHTCTRL);
    ui.scroll = in.scroll;
    ui.clicks = std::move(in.clicks);
    ui.keys = std::move(in.keys);
    ui.set_drag(in.drag);
    in.clear();
    return ui;
}

float game_time(const ss::Config& cfg, const ss::GameSession* session) {
    if (cfg.time_mode == "real") {
        // Six in the morning is tick 0
        const std::time_t t = std::time(nullptr);
        std::tm tm{};
        localtime_r(&t, &tm);
        const float hours = static_cast<float>(tm.tm_hour) + static_cast<float>(tm.tm_min) / 60.0f + static_cast<float>(tm.tm_sec) / 3600.0f;
        return std::fmod((hours + 18.0f) * 1000.0f, 24000.0f);
    }
    if (cfg.time_mode == "day") return 1800.0f;
    if (cfg.time_mode == "noon") return 6000.0f;
    if (cfg.time_mode == "sunset") return 12400.0f;
    if (cfg.time_mode == "night") return 18000.0f;
    if (session && session->has_world_time) return static_cast<float>(std::fmod(std::fabs(static_cast<double>(session->world_time)), 24000.0));
    return cfg.time_of_day;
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

std::string save_f2_screenshot(uint32_t fbo, uint32_t w, uint32_t h, uint64_t frame_idx) {
    (void)frame_idx;
    mkdir("captures", 0755);
    char path[96];
    const std::time_t now = std::time(nullptr);
    std::tm tm{};
    localtime_r(&now, &tm);
    std::strftime(path, sizeof(path), "captures/%Y-%m-%d_%H.%M.%S.png", &tm);
    std::vector<uint8_t> buf(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
    ss::gl::glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
    ss::gl::glPixelStorei(GL_PACK_ALIGNMENT, 1);
    ss::gl::glFinish();
    ss::gl::glReadPixels(0, 0, static_cast<GLsizei>(w), static_cast<GLsizei>(h),
                         GL_RGBA, GL_UNSIGNED_BYTE, buf.data());
    if (ss::write_png_rgba(path, w, h, buf.data())) {
        std::printf("[F2] Saved screenshot -> %s\n", path);
        return path;
    }
    return {};
}

int run_showcase_mode(ss::WaylandWindow& window, ss::Config cfg, uint64_t t_launch_start) {
    const std::string pack_path = resolve_default_pack(cfg);

    ss::BlockPalette pal;
    pal.init_defaults(false);

    ss::TexturedWorldRenderer tworld;
    tworld.set_vibrance(static_cast<float>(cfg.vibrance) * 0.01f);
    if (!tworld.init(window.width(), window.height(), pack_path, cfg.tex_compress, pal, cfg.effective_shadow_res())) {
        std::fprintf(stderr, "[showcase] Failed to initialize TexturedWorldRenderer with %s\n", pack_path.c_str());
        return 1;
    }

    const int eff_biome_blend = (cfg.quality == "pvp" || cfg.quality == "low") ? 0 : cfg.biome_blend;
    ss::TexturedMeshOptions mesh_opts{eff_biome_blend, cfg.better_snow, cfg.connected_textures, (cfg.quality != "low" && cfg.quality != "pvp"), cfg.smooth_terrain, (cfg.quality == "low" || cfg.quality == "pvp"), (cfg.opaque_ice || cfg.quality == "low" || cfg.quality == "pvp")};
    mesh_opts.skull_blocks = true;
    ss::ChunkWorld world;
    const uint64_t t_mesh0 = ss::now_ns();
    ss::build_scenic_showcase_world(world);
    tworld.upload_world_from_chunks(world, pal, mesh_opts);
    const double mesh_ms = static_cast<double>(ss::now_ns() - t_mesh0) * 1e-6;

    ss::ParticleRenderer particles;
    particles.init(cfg.pack_dir, cfg.jar_path);
    particles.set_block_textures(tworld.albedo_arr());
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
    ss::Menus menus;
    menus.init(cfg);
    ss::HudWidgets widgets;
    ss::GameSession no_session;
    UiInput ui_in;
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
        fp.time_of_day = game_time(cfg, nullptr);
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
        // Without this the loop overwrote the draw commands of the first shadow map before the GPU had read them
        tworld.mark_frame_complete(0);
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
            if (menus.open()) ui_in.scroll += scroll;
            if (window.is_key_down(KEY_C) && !menus.open() && scroll != 0) {
                cfg.zoom_factor = std::clamp(cfg.zoom_factor + static_cast<float>(scroll) * 0.5f, 1.5f, 12.0f);
            }
            for (const auto& ev : keys) {
                if (!ev.pressed) continue;
                if (menus.open()) {
                    if (ev.evdev_code == KEY_F9) menus.close();
                    else ui_in.keys.push_back(ev);
                } else if (ev.evdev_code == KEY_ESC) {
                    window.request_close();
                } else if (ev.evdev_code == KEY_O || ev.evdev_code == KEY_F9) {
                    menus.show(ss::Screen::Settings);
                    window.set_ui_open(true);
                    window.unlock_pointer();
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
                } else if (ev.evdev_code == KEY_T) {
                    cfg.time_of_day = std::fmod(cfg.time_of_day + 3000.0f, 24000.0f);
                } else if (ev.evdev_code == KEY_R) {
                    ss::step_option(*ss::find_option("weather"), cfg, 1);
                } else if (ev.evdev_code == KEY_V) {
                    combat_active = !combat_active;
                    if (combat_active) fill_entities(0.0f);
                    else combat_em.clear();
                }
            }
            if (menus.open()) {
                ui_in.clicks.insert(ui_in.clicks.end(), mevs.begin(), mevs.end());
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
            const float target_z = (window.is_key_down(KEY_C) && !menus.open()) ? 1.0f : 0.0f;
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

        if (can_draw_hud && ((!hide_hud && (show_f3 || cfg.show_fps_corner || cfg.show_hud_in_bench)) || menus.open())) {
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
            if (menus.open()) {
                ss::Ui ui = make_ui(hud, window, cfg, ui_in);
                ss::MenuActions act;
                ss::MenuContext mc{ui, cfg, window, no_session, true, t_frame_start};
                menus.frame(mc, widgets, act);
                ui.carry(ui_in.drag);
                if (ui.clicked_something) audio.play(ss::SoundCue::MenuClick);
                if (act.config_changed) audio.set_master_volume(static_cast<float>(cfg.volume) * 0.01f);
                hud.push_cursor(window.cursor_x(), window.cursor_y());
                if (!menus.open()) {
                    window.set_ui_open(false);
                    window.request_auto_lock();
                }
                window.set_text_input(menus.wants_text());
            } else if (free_roam) {
                ss::Ui ui = make_ui(hud, window, cfg, ui_in);
                widgets.draw_crosshair(ui, cfg, {});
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
    std::signal(SIGPIPE, SIG_IGN);                    // a clipboard reader that goes away
    std::setvbuf(stdout, nullptr, _IOFBF, 1u << 16);  // chat and status lines never make a frame wait for the terminal

    ss::Config cfg;
    if (!ss::load_settings_for_cli(argc, argv, cfg)) return 1;
    const ss::CliParseStatus cli_st = ss::parse_cli(argc, argv, cfg);
    if (cli_st == ss::CliParseStatus::Help) {
        return 0;
    }
    if (cli_st == ss::CliParseStatus::Error) {
        return 1;
    }
    // Started without anything special: the main menu
    if (!cfg.start_menu && !cfg.no_menu && cfg.connect_host.empty() && !cfg.benchmark && !cfg.showcase && !cfg.headless && !cfg.orbit && !cfg.has_camera &&
        cfg.auto_quit_seconds <= 0.0 && cfg.screenshot_path.empty() && cfg.record_path.empty() && !cfg.auto_menu_test && !cfg.auto_combat_test) {
        cfg.start_menu = true;
    }
    // Options given on the first start stay, so the next one needs none
    if (!cfg.settings_path.empty() && !cfg.settings_loaded && !cfg.headless) ss::save_settings(cfg.settings_path, cfg);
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
    ss::LoginBook logins;
    if (const size_t slash = cfg.settings_path.rfind('/'); slash != std::string::npos) logins.load(cfg.settings_path.substr(0, slash) + "/logins.txt");
    if (!cfg.settings_path.empty()) session.set_login_book(&logins);
    if (online_mode) {
        cfg.last_server = cfg.connect_host + ":" + std::to_string(cfg.connect_port);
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

    ss::load_language(cfg.jar_path);
    ss::Menus menus;
    menus.init(cfg);
    size_t servers_dat_count = 0;
    bool servers_dat_ok = false;
    {
        std::vector<ss::ServerEntry> listed;
        servers_dat_ok = ss::load_servers_dat(cfg.servers_dat_path, listed);
        servers_dat_count = listed.size();
    }
    if (cfg.start_menu && !cfg.connect_host.empty()) menus.select_server(cfg.connect_host, cfg.connect_port);
    const std::vector<ss::ServerEntry>& servers = menus.servers();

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
        tworld.set_vibrance(static_cast<float>(cfg.vibrance) * 0.01f);
        if (!tworld.init_streaming(window.width(), window.height(), active_pack_path,
                                   cfg.tex_compress, palette, cfg.effective_shadow_res())) {
            std::fprintf(stderr, "[online] Failed to init TexturedWorldRenderer (%s), falling back to flat\n",
                         active_pack_path.c_str());
            return 1;
        }
        particles.init(cfg.pack_dir, cfg.jar_path);
        particles.set_block_textures(tworld.albedo_arr());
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
    world.set_settle_time(150000000ULL);
    ss::ChunkMesherPool mesher;
    ss::TexturedMesherPool tmesher;
    std::vector<ss::ChunkWorld::DirtySnapshot> dirty_snaps;
    std::vector<ss::ChunkWorld::DirtyTexturedSnapshot> dirty_tex_snaps;
    std::vector<ss::CompletedMesh> done_meshes;
    std::vector<ss::CompletedTexturedMesh> done_tex_meshes;
    ss::HudWidgets widgets;
    ss::ChatUi chat_ui;
    ss::FaceStore faces;
    ss::ContainerLayout container;
    UiInput ui_in;
    if (cfg.start_menu) menus.show(ss::Screen::Title);
    bool prev_spawned = false;
    uint64_t prev_join_count = 0;
    uint64_t prev_respawn_count = 0;
    uint8_t prev_container_wid = 0;
    bool prev_suppress_world_input = menus.open();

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

    auto drop_world = [&]() {
        if (use_textured_world) {
            tmesher.clear_queues();
            tworld.clear_sections();
            particles.clear_emitters();
        } else {
            mesher.clear_queues();
            renderer.clear_sections();
        }
        world.clear();
    };
    bool remember_settings = false;
    auto connect_to_server = [&](const std::string& host, uint16_t port) {
        cfg.connect_host = host;
        cfg.connect_port = port;
        online_mode = true;
        menus.close();
        menus.connecting(host, port);
        prev_spawned = false;
        if (const std::string at = (host.find(':') != std::string::npos ? "[" + host + "]" : host) + ":" + std::to_string(port); at != cfg.last_server) {
            cfg.last_server = at;
            remember_settings = true;
        }
        window.set_ui_open(false);
        window.set_chat_open(false);
        window.request_auto_lock();
        drop_world();
        session.start(cfg);
        std::printf("[menu] Connecting to %s:%u\n", host.c_str(), port);
    };
    if (online_mode) menus.connecting(cfg.connect_host, cfg.connect_port);
    // Runs that nobody watches end with an error code instead of a menu
    const bool unattended = window.is_headless() || cfg.benchmark || cfg.auto_quit_seconds > 0.0 || cfg.auto_walk_seconds > 0.0 ||
                            cfg.auto_menu_test || cfg.auto_combat_test || !cfg.screenshot_path.empty() || !cfg.record_path.empty();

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
    bool toggle_sneak = false;
    // Items being spread over several slots with the button held
    std::vector<int16_t> spread_slots;
    uint32_t spread_button = 0;
    int16_t last_slot_click = -1;
    uint64_t last_slot_click_ns = 0;
    bool settings_dirty = false;
    ss::Config applied = cfg;  // what the window, server and mesher were last told
    uint64_t hurt_shake_ns = 0;
    ss::PostEffects post_effects;
    ss::WorldText world_text;
    if (use_textured_world) world_text.init();
    float menu_blur = 0.0f;
    uint64_t signs_built_version = ~0ull, signs_built_ns = 0, skulls_built_version = ~0ull, skulls_built_ns = 0;
    ss::Vec3 signs_built_at{};
    // Skin, armor and held item of our own player
    auto dress_self = [&](ss::Entity& e) {
        if (const ss::PlayerTextures* t = session.hud_state.player_textures(std::string_view(cfg.username))) e.textures = *t;
        const ss::ItemStack& held = session.inv.held_item();
        e.equipment_id[0] = held.id;
        e.equipment_damage[0] = held.damage;
        e.equipment_rgba[0] = held.leather_color;
        e.equipment_enchant_mask = held.enchanted ? 1u : 0u;
        for (int s = 0; s < 4; ++s) {
            const ss::ItemStack& ar = session.inv.player_slots[static_cast<size_t>(5 + s)];
            const int at = 4 - s;
            e.equipment_id[at] = ar.empty() ? int16_t{-1} : ar.id;
            e.equipment_damage[at] = ar.damage;
            e.equipment_rgba[at] = ar.leather_color;
            if (!ar.empty() && ar.enchanted) e.equipment_enchant_mask |= static_cast<uint8_t>(1u << at);
        }
        e.skull_skin = session.inv.player_slots[5].skull_skin;
    };
    bool have_portrait = false;
    ss::Panorama panorama;
    ss::DebrisRenderer debris;
    ss::ItemFlights flights;
    std::vector<ss::DamageNumber> damage_numbers;
    uint64_t hit_ns = 0, kill_ns = 0;           // for the marks around the crosshair
    bool hit_was_crit = false;
    int32_t watched_entity = -1;                // whose health we compare after a hit
    float watched_health = 0.0f;
    float tab_shown = 0.0f, hud_shown = 0.0f, window_shown = 0.0f;
    int16_t hand_id = -1, hand_damage = 0;      // what the hand still shows while it goes down
    ss::ItemStack hand_item;
    std::unordered_map<ss::SectionKey, uint32_t, ss::SectionKeyHash> applied_seq;
    const ss::Entity* own_model = nullptr;  // our own entity when it is drawn
    const ss::Entity* own_tag = nullptr;  // our model, when its name should show
    float bob_amount = 0.0f;
    bool show_f3 = cfg.show_f3;
    bool hide_hud = false;
    ss::CleanScreen clean;
    bool hud_revealed = false;  // the player list key shows everything for as long as it is held
    bool photo_mode = false;       // CAM-05: F4 freezes animation time + hides HUD
    float photo_t_sec = 0.0f, last_t_anim_sec = 0.0f;
    bool cinematic = cfg.cinematic_camera;
    float zoom_blend = 0.0f;
    float cin_yaw_vel = 0.0f, cin_pitch_vel = 0.0f;
    float walk_bob_phase = 0.0f;               // at this frame
    float walk_bob_from = 0.0f, walk_bob_to = 0.0f;  // at the last two ticks
    uint64_t walk_bob_tick = 0;
    float step_dist_accum = 0.0f;
    double prev_step_x = 0.0, prev_step_z = 0.0;
    bool has_prev_step = false;
    float swing_anim = 0.0f;
    int swing_combo = 0;
    uint64_t last_swing_ns = 0;
    auto start_swing = [&]() {
        if (swing_anim != 0.0f && swing_anim < 0.5f) return;
        const uint64_t now = ss::now_ns();
        swing_combo = now - last_swing_ns < 1250000000ULL ? swing_combo + 1 : 0;
        last_swing_ns = now;
        swing_anim = 0.01f;
    };
    float equip_progress = 0.0f;
    int prev_held_slot = -1;
    float sway_yaw = 0.0f, sway_pitch = 0.0f;
    int camera_mode = (cfg.debug_hand_pose == "f5") ? 1 : 0;  // 0=1st, 1=3rd-back, 2=3rd-front
    float cam_dist = 0.0f;  // of the third person camera, eased
    // Looking around: the camera turns, the player does not
    bool freelook = false, freelook_held = false, pick_pending = false;
    uint64_t freelook_since_ns = 0;
    float free_yaw = 0.0f, free_pitch = 0.0f;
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

    struct TestStep {
        double at = 0.0, a = 0.0, b = 0.0;
        char what = 0;
    };
    std::vector<TestStep> test_steps;
    size_t test_next = 0;
    uint64_t test_since_ns = 0;
    for (size_t from = 0; from < cfg.test_input.size();) {
        const size_t end = std::min(cfg.test_input.find(';', from), cfg.test_input.size());
        char what[16]{};
        TestStep st;
        if (std::sscanf(cfg.test_input.substr(from, end - from).c_str(), "%lf %15s %lf %lf", &st.at, what, &st.a, &st.b) == 4) {
            st.what = what[0];
            test_steps.push_back(st);
        }
        from = end + 1;
    }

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
        if (window.is_headless() && !test_steps.empty() && (session.has_spawned || (!online_mode && menus.open()))) {
            if (test_since_ns == 0) test_since_ns = t_frame_start;
            window.inject_lock(!prev_suppress_world_input);
            const double at = static_cast<double>(t_frame_start - test_since_ns) * 1e-9;
            while (test_next < test_steps.size() && test_steps[test_next].at <= at) {
                const TestStep& st = test_steps[test_next++];
                if (st.what == 'k') window.inject_key(static_cast<uint32_t>(st.a), st.b != 0.0);
                else if (st.what == 'm') window.inject_motion(st.a, st.b);
                else if (st.what == 'l') window.inject_look(st.a, st.b);
            }
        }
        const uint64_t t_input_now = ss::now_ns();
        if (use_textured_world) {
            tworld.resize(window.width(), window.height());
            tworld.set_shadow_res(cfg.effective_shadow_res());
        } else {
            renderer.resize(window.width(), window.height());
        }

        if (!cfg.test_screen.empty() && (!online_mode || session.has_spawned)) {
            const std::string& t = cfg.test_screen;
            if (t == "pause") menus.show(ss::Screen::Pause);
            else if (t.rfind("settings", 0) == 0) {
                menus.show(ss::Screen::Settings);
                if (t.size() > 8) menus.select_page(static_cast<size_t>(std::atoi(t.c_str() + 8)));
            } else if (t == "controls") menus.show(ss::Screen::Controls);
            else if (t == "title") menus.show(ss::Screen::Title);
            else if (t == "account") menus.show(ss::Screen::Account);
            else if (t == "servers") menus.show(ss::Screen::Servers);
            else if (t == "direct") menus.show(ss::Screen::DirectConnect);
            else if (t == "hud") menus.show(ss::Screen::HudEditor);
            else if (t == "sign") session.sign_editor_open = true;
            else if (t == "inventory") session.open_player_inventory();
            else if (t == "chat") chat_ui.open(session, "/msg ");
            else if (t == "disconnected") menus.disconnected("\xC2\xA7" "cYou were kicked\n\xC2\xA7" "7Reason: \xC2\xA7" "ftest");
            cfg.test_screen.clear();
        }

        if (cfg.auto_quit_seconds > 0.0 && (t_frame_start - t_loop_start) >= auto_quit_ns) {
            break;
        }
        if (cfg.benchmark && !offline_bench && !capture_mode && cfg.auto_quit_seconds <= 0.0 &&
            t_online_ready_ns != 0 && (t_frame_start - t_online_ready_ns) >= warmup_ns + bench_ns) {
            break;
        }

        if ((cfg.has_camera && !online_mode) || offline_bench || cfg.orbit) {
            window.consume_key_events(key_events);
            for (const ss::KeyEvent& ev : key_events) {
                if (ev.pressed && ev.evdev_code == KEY_ESC) window.request_close();
            }
        }
        if (cfg.has_camera && !online_mode) {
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
            using A = ss::Action;

            if (online_mode && session.inv.any_window_open()) {
                const uint32_t gs = std::clamp<uint32_t>(static_cast<uint32_t>(cfg.gui_scale), 1u, 3u);
                ss::layout_container(session.inv, window.width(), window.height(), gs, cfg.vanilla_gui && hud.gui().has_sprites, container);
            } else {
                container.slots.clear();
                spread_slots.clear();
            }
            const int16_t hovered_slot = container.hit(mx, my);

            // Everything a key or mouse button can do while playing
            auto press = [&](uint32_t code, const char* typed) {
                for (size_t ai = 0; ai < ss::kActionCount; ++ai) {
                    const A act = static_cast<A>(ai);
                    if (!cfg.keys.is(act, code)) continue;
                    switch (act) {
                        case A::HideHud: hide_hud = !hide_hud; break;
                        case A::CleanScreen:
                            cfg.clean_screen = !cfg.clean_screen;
                            settings_dirty = true;
                            break;
                        case A::Debug: show_f3 = !show_f3; break;
                        case A::PhotoMode:
                            photo_mode = !photo_mode;
                            hide_hud = photo_mode;
                            photo_t_sec = last_t_anim_sec;
                            break;
                        case A::Perspective: camera_mode = (camera_mode + 1) % 3; break;
                        case A::Cinematic: cinematic = !cinematic; break;
                        case A::Settings:
                            menus.show(ss::Screen::Settings);
                            audio.play(ss::SoundCue::MenuClick);
                            break;
                        case A::Servers:
                            if (streaming_mode) menus.show(ss::Screen::Servers);
                            break;
                        case A::HudEditor:
                            if (online_mode) menus.show(ss::Screen::HudEditor);
                            break;
                        default: break;
                    }
                    if (!online_mode) continue;
                    switch (act) {
                        case A::Chat: chat_ui.open(session, ""); break;
                        case A::Command:
                            // On layouts where this key types something else, whichever free key types "/" does it
                            if (code != KEY_SLASH || (typed && typed[0] == '/')) chat_ui.open(session, "/");
                            break;
                        case A::Inventory: session.open_player_inventory(); break;
                        case A::Drop: session.drop_held_item(ctrl_down); break;
                        case A::ToggleSprint:
                            toggle_sprint = !toggle_sprint;
                            if (!cfg.show_sprint_status) session.hud_state.set_actionbar(toggle_sprint ? "Sprint: ON" : "Sprint: OFF", t_frame_start);
                            break;
                        case A::ToggleSneak: toggle_sneak = !toggle_sneak; break;
                        case A::Sneak:
                            if (cfg.toggle_sneak) toggle_sneak = !toggle_sneak;
                            break;
                        case A::Scoreboard:
                            cfg.show_scoreboard = !cfg.show_scoreboard;
                            settings_dirty = true;
                            break;
                        case A::PickBlock:
                            // On the same button as looking around it waits for the release
                            if (cfg.keys.is(A::Freelook, code)) pick_pending = true;
                            else session.pick_block(cached_hover_hit, world);
                            break;
                        case A::Freelook:
                            freelook_held = true;
                            freelook_since_ns = t_frame_start;
                            break;
                        case A::Attack:
                            if (window.is_pointer_locked()) {
                                session.queue_left_click(t_input_now);
                                // EntityLivingBase.swingItem: a new swing waits for half of the old one, or fast clicking freezes the arm
                                start_swing();
                            }
                            break;
                        case A::Use:
                            if (window.is_pointer_locked()) session.queue_right_click(t_input_now);
                            break;
                        default:
                            if (act >= A::Hotbar1 && act <= A::Hotbar9) session.select_hotbar_slot(static_cast<uint8_t>(ai - static_cast<size_t>(A::Hotbar1)));
                            break;
                    }
                }
                if (online_mode && typed && typed[0] == '/' && typed[1] == '\0' && code != KEY_SLASH && !cfg.keys.is_bound(code) && !shift_down) {
                    chat_ui.open(session, "/");
                }
            };
            auto release = [&](uint32_t code) {
                if (!online_mode) return;
                if (cfg.keys.is(A::Attack, code)) session.queue_left_release();
                if (cfg.keys.is(A::Use, code)) session.queue_right_release();
                if (cfg.keys.is(A::Freelook, code)) {
                    if (pick_pending && !freelook) session.pick_block(cached_hover_hit, world);
                    freelook_held = freelook = pick_pending = false;
                }
            };

            for (const ss::KeyEvent& ev : key_events) {
                if (ev.pressed && !ev.repeat && menus.screen() != ss::Screen::Controls) {
                    if (cfg.keys.is(A::Screenshot, ev.evdev_code)) {
                        const std::string shot = save_f2_screenshot(window.target_fbo(), window.width(), window.height(), frame_counter);
                        if (online_mode && !shot.empty()) session.add_local_chat("\xC2\xA7" "7Saved screenshot as \xC2\xA7" "n" + shot);
                        continue;
                    }
                    if (cfg.keys.is(A::Fullscreen, ev.evdev_code)) {
                        cfg.fullscreen = !window.is_fullscreen();
                        settings_dirty = true;
                        continue;
                    }
                }
                if (menus.open()) {
                    if (ev.pressed && ev.evdev_code == KEY_F9 && menus.screen() == ss::Screen::Settings) menus.close();
                    else if (ev.pressed) ui_in.keys.push_back(ev);
                    continue;
                }
                if (online_mode && session.is_chat_open()) {
                    if (ev.pressed) ui_in.keys.push_back(ev);
                    continue;
                }
                if (ev.repeat) continue;
                if (!ev.pressed) {
                    release(ev.evdev_code);
                    continue;
                }

                if (online_mode && session.inv.any_window_open()) {
                    if (ev.evdev_code == KEY_ESC || cfg.keys.is(A::Inventory, ev.evdev_code)) {
                        session.close_active_inventory();
                    } else if (cfg.keys.is(A::Servers, ev.evdev_code)) {
                        session.close_active_inventory();
                        menus.show(ss::Screen::Servers);
                    } else if (hovered_slot >= 0) {
                        for (size_t h = 0; h < 9; ++h) {
                            if (cfg.keys.is(static_cast<A>(static_cast<size_t>(A::Hotbar1) + h), ev.evdev_code)) session.click_inventory_slot(hovered_slot, static_cast<int8_t>(h), 2);
                        }
                        if (cfg.keys.is(A::Drop, ev.evdev_code)) session.click_inventory_slot(hovered_slot, ctrl_down ? 1 : 0, 4);
                    }
                    continue;
                }

                if (ev.evdev_code == KEY_ESC) {
                    if (streaming_mode) menus.show(online_mode ? ss::Screen::Pause : ss::Screen::Title);
                    else window.request_close();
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
                if (ev.evdev_code == KEY_F9) {
                    menus.show(ss::Screen::Settings);
                    audio.play(ss::SoundCue::MenuClick);
                    continue;
                }
                press(ev.evdev_code, ev.utf8);
                if (session.is_chat_open()) break;  // the rest of this frame's keys would be typed into it
            }

            if (menus.open() || (online_mode && session.is_chat_open())) {
                ui_in.clicks.insert(ui_in.clicks.end(), mouse_events.begin(), mouse_events.end());
                ui_in.scroll += scroll_steps;
            } else if (online_mode && session.inv.any_window_open()) {
                for (const ss::MouseEvent& me : mouse_events) {
                    const int16_t slot = container.hit(me.x, me.y);
                    if (!me.pressed) {
                        if (me.button == BTN_LEFT) session.inv.reset_item_scroller_drag();
                        if (me.button == spread_button && !spread_slots.empty()) {
                            // GuiContainer.mouseReleased: one slot is an ordinary click, a second click on it collects
                            const bool right = spread_button == BTN_RIGHT;
                            const int16_t first = spread_slots[0];
                            if (spread_slots.size() > 1u) {
                                session.drag_split(spread_slots, right);
                                last_slot_click = -1;
                            } else if (!right && first == last_slot_click && t_frame_start - last_slot_click_ns < 250000000ULL) {
                                session.click_inventory_slot(first, 0, 6);
                                last_slot_click = -1;
                            } else {
                                session.click_inventory_slot(first, right ? 1 : 0, 0);
                            }
                            spread_slots.clear();
                        }
                        continue;
                    }
                    ui_in.clicks.push_back(me);  // for the enchanting table's buttons
                    const bool inside_panel = container.panel.has(me.x, me.y);
                    if (slot >= 0) {
                        const bool left = me.button == BTN_LEFT, right = me.button == BTN_RIGHT;
                        const ss::ItemStack* target = session.inv.view_slot(slot);
                        const bool fits = target && (target->empty() || target->can_stack_with(session.inv.cursor_item));
                        if ((left || right) && !shift_down && !session.inv.cursor_item.empty() && fits) {
                            spread_slots.assign(1, slot);
                            spread_button = me.button;
                        } else if (left && shift_down && cfg.item_scroller) {
                            session.inv.queue_item_scroller_slot(slot);
                        } else if (left) {
                            session.click_inventory_slot(slot, 0, shift_down ? 1 : 0);
                            last_slot_click = slot;
                            last_slot_click_ns = t_frame_start;
                        } else if (right) {
                            session.click_inventory_slot(slot, 1, 0);
                        } else if (cfg.keys.is(A::PickBlock, me.button)) {
                            session.click_inventory_slot(slot, 2, 3);
                        }
                    } else if (!inside_panel && (me.button == BTN_LEFT || me.button == BTN_RIGHT)) {
                        session.click_inventory_slot(-999, me.button == BTN_RIGHT ? 1 : 0, 0);
                    }
                }
                if (!spread_slots.empty() && hovered_slot >= 0 && std::find(spread_slots.begin(), spread_slots.end(), hovered_slot) == spread_slots.end() &&
                    static_cast<size_t>(session.inv.cursor_item.count) > spread_slots.size()) {
                    const ss::ItemStack* t = session.inv.view_slot(hovered_slot);
                    if (t && (t->empty() || t->can_stack_with(session.inv.cursor_item))) spread_slots.push_back(hovered_slot);
                }
                if (cfg.item_scroller && shift_down && window.is_mouse_button_down(BTN_LEFT)) {
                    if (hovered_slot >= 0) session.inv.queue_item_scroller_slot(hovered_slot);
                } else {
                    session.inv.reset_item_scroller_drag();
                }
            } else {
                for (const ss::MouseEvent& me : mouse_events) {
                    if (me.pressed) press(me.button, nullptr);
                    else release(me.button);
                }
                if (scroll_steps != 0) {
                    if (window.is_input_down(cfg.keys[A::Zoom])) {
                        cfg.zoom_factor = std::clamp(cfg.zoom_factor - static_cast<float>(scroll_steps) * 0.5f, 1.5f, 12.0f);
                    } else if (online_mode) {
                        const int next_slot = ((static_cast<int>(session.inv.selected_hotbar) + scroll_steps) % 9 + 9) % 9;
                        session.select_hotbar_slot(static_cast<uint8_t>(next_slot));
                    }
                }
            }

            if (online_mode) {
                if (session.is_dead() && menus.screen() != ss::Screen::Death) {
                    chat_ui.close(session);
                    menus.show(ss::Screen::Death);
                } else if (!session.is_dead() && menus.screen() == ss::Screen::Death) {
                    menus.close();
                }
                if (session.sign_editor_open && !menus.open()) menus.show(ss::Screen::SignEditor);
            }
            const bool modal_ui_open = menus.open() || (online_mode && session.inv.any_window_open());
            if (modal_ui_open || (online_mode && session.is_chat_open())) window.unlock_pointer();
            window.set_ui_open(modal_ui_open);
            const bool chat_is_open = online_mode && session.is_chat_open();
            window.set_chat_open(chat_is_open);
            window.set_text_input(chat_is_open || menus.wants_text());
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
            if (suppress_world_input || session.is_dead()) {
                freelook_held = freelook = pick_pending = false;
            } else if (freelook_held && !freelook && t_frame_start - freelook_since_ns > 130000000ULL && !freelook_banned(cfg.connect_host)) {
                freelook = true;
                free_yaw = session.physics.yaw;
                free_pitch = session.physics.pitch;
            }

            if (!suppress_world_input) {
                // Consume mouse delta BEFORE click events & physics ticks so aim is zero-latency
                double raw_dx = 0.0, raw_dy = 0.0;
                window.consume_mouse_delta(raw_dx, raw_dy);
                mouse_rem_x += raw_dx;
                mouse_rem_y += raw_dy;
                double step_dx = std::trunc(mouse_rem_x);
                double step_dy = std::trunc(mouse_rem_y);
                mouse_rem_x -= step_dx;
                mouse_rem_y -= step_dy;
                if (step_dx != 0.0 || step_dy != 0.0) {
                    const double z_scale = window.is_input_down(cfg.keys[ss::Action::Zoom]) ? (1.0 / static_cast<double>(cfg.zoom_factor)) : 1.0;
                    if (freelook) {
                        ss::apply_vanilla_mouse_delta(step_dx, step_dy, cfg.mouse_sensitivity, free_yaw, free_pitch);
                        step_dx = step_dy = 0.0;
                    } else if (cinematic) {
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

                if (online_mode && cfg.auto_walk_seconds <= 0.0) {
                    auto held = [&](ss::Action a) { return window.is_input_down(cfg.keys[a]); };
                    live_input.forward = held(ss::Action::Forward);
                    live_input.back = held(ss::Action::Back);
                    live_input.left = held(ss::Action::Left);
                    live_input.right = held(ss::Action::Right);
                    live_input.jump = held(ss::Action::Jump);
                    live_input.sneak = toggle_sneak || (!cfg.toggle_sneak && held(ss::Action::Sneak));
                    live_input.sprint_hold = held(ss::Action::Sprint);
                    live_input.toggle_sprint = toggle_sprint;
                    live_input.lmb_held = window.is_pointer_locked() && held(ss::Action::Attack);
                    live_input.rmb_held = window.is_pointer_locked() && held(ss::Action::Use);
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
                    live_input.sneak = toggle_sneak;
                    if (cfg.move_in_gui && !menus.open() && !chat_is_open && session.inv.any_window_open()) {
                        auto held = [&](ss::Action a) { return window.is_input_down(cfg.keys[a]); };
                        live_input.forward = held(ss::Action::Forward);
                        live_input.back = held(ss::Action::Back);
                        live_input.left = held(ss::Action::Left);
                        live_input.right = held(ss::Action::Right);
                        live_input.jump = held(ss::Action::Jump);
                        live_input.sprint_hold = held(ss::Action::Sprint);
                        live_input.toggle_sprint = toggle_sprint;
                    }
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
            live_input.auto_jump = cfg.auto_jump;
            session.update(t_input_now, cfg, live_input, &world);
            if (session.net_state() == ss::NetState::Failed) {
                const ss::NetStats nst = session.net_stats();
                std::fprintf(stderr, "[error] %s\n", nst.status_text.c_str());
                if (unattended) {
                    exit_code = 1;
                    break;
                }
                const std::string why = session.kick_reason();
                session.stop();
                online_mode = false;
                drop_world();
                menus.disconnected(why.empty() ? nst.status_text : why);
                window.set_ui_open(true);
                window.unlock_pointer();
                continue;
            }

            // Stream chunk unloads, empty air connectivity, dirty meshing, and GPU uploads
            if (!world.take_unloaded_sections().empty()) {
                for (const ss::SectionKey& k : world.take_unloaded_sections()) {
                    applied_seq.erase(k);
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
                // Snapshots cost main-thread time, so only as many as the workers get to soon
                const size_t queued = tmesher.pending_jobs(), limit = initial_load ? 64u : 6u;
                const size_t snap_budget = queued < limit ? limit - queued : 0u;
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
                    // Two workers can finish in the wrong order, and a section can be gone by now
                    uint32_t& seq = applied_seq[cm.key];
                    if (cm.seq < seq || !world.has_section(cm.key)) continue;
                    seq = cm.seq;
                    tworld.upsert_section(cm.key, cm.data, now_s, cm.hash);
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

            if (session.ticks_sent != walk_bob_tick) {
                walk_bob_tick = session.ticks_sent;
                walk_bob_from = walk_bob_to;
            }
            if (session.has_spawned) {
                const int ix = static_cast<int>(std::floor(session.physics.pos_x));
                const int iy = static_cast<int>(std::floor(session.physics.pos_y));
                const int iz = static_cast<int>(std::floor(session.physics.pos_z));
                if (has_prev_step) {
                    const double dstep = std::hypot(session.physics.pos_x - prev_step_x,
                                                    session.physics.pos_z - prev_step_z);
                    if (session.physics.on_ground && dstep < 2.0) {
                        walk_bob_to += static_cast<float>(dstep * 2.6);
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
            // Steps are counted per tick and shown per frame, or the view and the hand would jump 20 times a second
            walk_bob_phase = walk_bob_from + (walk_bob_to - walk_bob_from) * static_cast<float>(std::clamp(session.tick_alpha(), 0.0, 1.0));
            if (swing_anim > 0.0f) {
                // EntityLivingBase.getArmSwingAnimationEnd: six ticks, less with haste, more with mining fatigue
                const float ticks = session.haste_amp >= 0 ? static_cast<float>(6 - std::min(1 + session.haste_amp, 5)) : session.mining_fatigue_amp >= 0 ? static_cast<float>(6 + (1 + session.mining_fatigue_amp) * 2) : 6.0f;
                swing_anim += static_cast<float>(dt_s) * 20.0f / ticks;
                if (swing_anim >= 1.0f) swing_anim = 0.0f;
            }
            if (online_mode && live_input.lmb_held && (session.is_digging || (cfg.anim_17 && session.is_using_item())) && swing_anim == 0.0f) {
                start_swing();  // Purely client-side 1.7 visual swing (GrimAC safe!)
            }
            const float sway_damp = std::exp(-static_cast<float>(dt_s) * 14.0f);
            sway_yaw *= sway_damp;
            sway_pitch *= sway_damp;
            if (online_mode) {
                // ItemRenderer.updateEquippedItem: the old item goes down before the new one comes up. A new damage value is the same item.
                const int cur_slot = static_cast<int>(session.inv.selected_hotbar);
                const ss::ItemStack& held = session.inv.held_item();
                const int16_t cur_id = held.empty() ? int16_t{-1} : held.id;
                const bool changed = cur_id != hand_id || cur_slot != prev_held_slot || (ss::item_max_damage(cur_id) <= 0 && held.damage != hand_damage);
                const float step = static_cast<float>(dt_s) * 8.5f;
                if (changed && prev_held_slot >= 0 && equip_progress < 1.0f) {
                    equip_progress = std::min(1.0f, equip_progress + step * 1.3f);
                } else {
                    if (changed || equip_progress <= 0.0f || hand_item.count != held.count || hand_item.damage != held.damage) hand_item = held;
                    prev_held_slot = cur_slot;
                    hand_id = cur_id;
                    hand_damage = held.damage;
                    equip_progress = std::max(0.0f, equip_progress - step * (0.45f + equip_progress));
                }
            }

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
            auto hit_stars = [&](bool crit) {
                const ss::Entity* t = session.entities.find(session.last_hit_entity);
                if (!use_textured_world || !t || cfg.particle_multiplier <= 0) return;
                const ss::ItemStack& held = session.inv.held_item();
                const bool sharp = cfg.always_sharpness || std::any_of(held.enchants.begin(), held.enchants.end(), [](const auto& e) { return e.id >= 16 && e.id <= 18; });
                const ss::Vec3 feet = t->interpolated_pos(session.tick_alpha());
                const float w = t->half_width * 2.0f;
                if (crit) particles.spawn_hit_stars(feet, w, t->height, false, 24 * cfg.particle_multiplier);
                if (sharp) particles.spawn_hit_stars(feet, w, t->height, true, 24 * cfg.particle_multiplier);
                if (!crit && !sharp) particles.spawn_hit_stars(feet, w, t->height, false, 6 * cfg.particle_multiplier);
            };
            // How much our last target lost, where the server tells. -1 where it does not
            auto target_health = [&](const ss::Entity& t) {
                if (t.kind != ss::Entity::Kind::PLAYER) return t.health < 1000.0f ? t.health : -1.0f;
                const ss::ShownHealth h = session.entities.shown_health(t);
                return h.known && h.total() < 1000.0f ? h.total() : -1.0f;
            };
            if (const ss::Entity* t = session.entities.find(session.last_hit_entity); t && session.last_hit_ns != 0 && t_frame_start - session.last_hit_ns < 1500000000ULL) {
                if (watched_entity != t->id) {
                    watched_entity = t->id;
                    watched_health = target_health(*t);
                }
                const float left = t->dead ? 0.0f : target_health(*t);
                if ((left >= 0.0f && left < watched_health - 0.01f) || (t->dead && kill_ns < session.last_hit_ns)) {
                    if (watched_health > left && left >= 0.0f) damage_numbers.push_back({watched_health - left, 0.0f, t->dead});
                    if (t->dead) hit_ns = kill_ns = t_frame_start;
                }
                watched_health = left;
            }
            for (ss::DamageNumber& d : damage_numbers) d.age += static_cast<float>(dt_s);
            std::erase_if(damage_numbers, [](const ss::DamageNumber& d) { return d.age > 1.0f; });
            if (session.consume_crit_cue()) {
                play_now(ss::SoundCue::Crit, ss::SoundCue::Hurt);
                hit_flash_until_ns = t_frame_start + 100000000ULL;
                hit_stars(true);
                hit_ns = t_frame_start;
                hit_was_crit = true;
            } else if (session.consume_hit_cue()) {
                play_now(ss::SoundCue::Hit, ss::SoundCue::Hurt);
                hit_flash_until_ns = t_frame_start + 100000000ULL;
                hit_stars(false);
                hit_ns = t_frame_start;
                hit_was_crit = false;
            }
            {
                // Pieces of the block's own texture. Grass and leaves are grey in the pack and need their color back
                auto chip_look = [&](uint16_t state, ss::Vec3& tint) -> int {
                    const int id = state >> 4;
                    const uint16_t layer = palette.layer_for_face(state, id == 2 ? 3u : 2u);
                    tint = {1.0f, 1.0f, 1.0f};
                    if (id == 18 || id == 161 || id == 31 || id == 106 || id == 111) tint = {0.57f, 0.74f, 0.35f};
                    if (layer != 0xFFFFu && use_textured_world) return layer;
                    const uint32_t c = palette.state_color[state & 4095u];
                    tint = {static_cast<float>(c & 0xFFu) / 255.0f, static_cast<float>((c >> 8u) & 0xFFu) / 255.0f, static_cast<float>((c >> 16u) & 0xFFu) / 255.0f};
                    return -1;
                };
                auto block_chips = [&](uint16_t state, const ss::Vec3& at, int count) {
                    ss::Vec3 tint;
                    const int layer = chip_look(state, tint);
                    particles.spawn_block_break_debris(at, tint, cfg.block_debris ? count / 3 : count, layer);
                    if (!cfg.block_debris || layer < 0 || !use_textured_world) return;
                    const int bx = static_cast<int>(std::floor(at.x)), by = static_cast<int>(std::floor(at.y)), bz = static_cast<int>(std::floor(at.z));
                    const ss::Vec3 d = at - eye;
                    if (ss::dot(d, d) > 32.0f * 32.0f) return;
                    const int shape = palette.shape_for_state(state);
                    if (shape != ss::SHAPE_CUBE) return;  // flowers and torches have nothing to fall apart
                    const float lv = static_cast<float>(std::max(world.get_sky_light(bx, by, bz), world.get_block_light(bx, by, bz))) / 15.0f;
                    const ss::Vec3 away = ss::normalize(ss::Vec3{d.x, 0.0f, d.z + 1e-4f});
                    debris.shatter(bx, by, bz, layer, tint, 0.25f + 0.75f * lv * lv, away * 0.6f);
                };
                if (use_textured_world) {
                    for (const auto& p : session.pending_particles) {
                        const bool block = p.id == 37 || p.id == 38;
                        ss::Vec3 tint{1, 1, 1};
                        int layer = -1;
                        if (block) layer = chip_look(static_cast<uint16_t>(((p.data[0] & 0xFFF) << 4) | ((p.data[0] >> 12) & 15)), tint);
                        else if (p.id == 36) {
                            const uint32_t c = ss::item_meta_for(static_cast<int16_t>(p.data[0]), static_cast<int16_t>(p.data[1])).rgba;
                            tint = {static_cast<float>((c >> 16) & 0xFFu) / 255.0f, static_cast<float>((c >> 8) & 0xFFu) / 255.0f, static_cast<float>(c & 0xFFu) / 255.0f};
                        }
                        const ss::Vec3 d{p.x - eye.x, p.y - eye.y, p.z - eye.z};
                        if (!p.far && ss::dot(d, d) > 256.0f && p.id != 1 && p.id != 2) continue;
                        if (p.count == 0) {
                            particles.spawn_vanilla(p.id, {p.x, p.y, p.z}, {p.ox * p.speed, p.oy * p.speed, p.oz * p.speed}, p.data[0], tint, layer);
                            continue;
                        }
                        for (int i = 0; i < std::min(p.count, 400); ++i) {
                            auto g = [&] { return particles.gauss(); };
                            const ss::Vec3 at{p.x + g() * p.ox, p.y + g() * p.oy, p.z + g() * p.oz};
                            particles.spawn_vanilla(p.id, at, {g() * p.speed, g() * p.speed, g() * p.speed}, p.data[0], tint, layer);
                        }
                    }
                    for (const auto& e : session.pending_effects) {
                        const ss::Vec3 at{static_cast<float>(e.x) + 0.5f, static_cast<float>(e.y) + 0.5f, static_cast<float>(e.z) + 0.5f};
                        if (e.id == -1) {
                            particles.spawn_lightning(at);
                        } else if (e.id == -2) {
                            block_chips(static_cast<uint16_t>(e.data), at, 8);
                        } else if (e.id == 2001) {
                            const uint16_t state = static_cast<uint16_t>(((e.data & 0xFFF) << 4) | ((e.data >> 12) & 15));
                            if (state >> 4) {
                                block_chips(state, at, 48);
                                audio.play(ss::dig_cue_for_block(static_cast<uint16_t>(state >> 4)), 0.8f, 0.8f, 0.0f);
                            }
                        } else if (e.id == 2002) {
                            const uint32_t c = ss::item_meta_for(373, static_cast<int16_t>(e.data)).rgba;
                            const ss::Vec3 rgb{static_cast<float>((c >> 16) & 0xFFu) / 255.0f, static_cast<float>((c >> 8) & 0xFFu) / 255.0f, static_cast<float>(c & 0xFFu) / 255.0f};
                            for (int i = 0; i < 60; ++i) particles.spawn_vanilla(15, {at.x + particles.gauss() * 0.8f, at.y + std::fabs(particles.gauss()) * 0.3f, at.z + particles.gauss() * 0.8f}, rgb, 0, rgb, -1);
                            audio.play(ss::SoundCue::DigGlass, 1.0f, 1.0f, 0.0f);
                        } else if (e.id == 2000 || e.id == 2004) {
                            for (int i = 0; i < 16; ++i) {
                                const ss::Vec3 near{at.x + particles.gauss() * 0.3f, at.y + particles.gauss() * 0.3f, at.z + particles.gauss() * 0.3f};
                                particles.spawn_vanilla(11, near, {}, 0, ss::Vec3{1, 1, 1}, -1);
                                if (e.id == 2004) particles.spawn_vanilla(26, near, {}, 0, ss::Vec3{1, 1, 1}, -1);
                            }
                        } else if (e.id == 2005) {
                            for (int i = 0; i < 15; ++i) particles.spawn_vanilla(21, {at.x + particles.gauss() * 0.3f, at.y - 0.3f + std::fabs(particles.gauss()) * 0.3f, at.z + particles.gauss() * 0.3f}, {}, 0, ss::Vec3{1, 1, 1}, -1);
                        } else if (e.id >= 1000 && e.id < 2000) {
                            ss::SoundCue cue = ss::SoundCue::Pop;
                            bool known = true;
                            switch (e.id) {
                                case 1000: case 1001: cue = ss::SoundCue::MenuClick; break;
                                case 1002: case 1008: case 1009: cue = ss::SoundCue::Bow; break;
                                case 1003: cue = ss::SoundCue::DoorOpen; break;
                                case 1006: cue = ss::SoundCue::DoorClose; break;
                                case 1004: cue = ss::SoundCue::Fizz; break;
                                case 1020: case 1021: case 1022: cue = ss::SoundCue::Anvil; break;
                                default: known = false; break;
                            }
                            const ss::Vec3 d = at - eye;
                            const float dist = std::sqrt(ss::dot(d, d));
                            if (known && dist < 16.0f) audio.play(cue, 1.0f - dist / 16.0f, 1.0f, 0.0f);
                        }
                    }
                }
                session.pending_particles.clear();
                session.pending_effects.clear();
                uint16_t cue_bid = 0;
                if (session.consume_block_cue_id(cue_bid)) {
                    play_now(ss::dig_cue_for_block(cue_bid), ss::dig_cue_for_block(cue_bid));
                    if (!session.cue_is_break) start_swing();  // placing a block moves the arm too
                    if (use_textured_world && session.cue_is_break && cue_bid != 0) {
                        block_chips((session.cue_state >> 4) == cue_bid ? session.cue_state : static_cast<uint16_t>(cue_bid << 4), {static_cast<float>(session.cue_x) + 0.5f, static_cast<float>(session.cue_y) + 0.5f, static_cast<float>(session.cue_z) + 0.5f}, 48);
                    }
                }
            }
            if (session.consume_hurt_cue()) {
                play_now(ss::SoundCue::Hurt, ss::SoundCue::Hurt);
                hurt_flash_until_ns = t_frame_start + 140000000ULL;
                if (t_frame_start - hurt_shake_ns > 150000000ULL) hurt_shake_ns = t_frame_start;  // health and status both report one hit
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
                if (!menus.open() && !session.inv.any_window_open() && !session.is_chat_open()) {
                    window.set_ui_open(false);
                    window.request_auto_lock();
                }
            }
            if ((!prev_spawned && spawned_now) ||
                (joins_now != prev_join_count) ||
                (respawns_now != prev_respawn_count)) {
                if (!menus.open() && !session.inv.any_window_open() && !session.is_chat_open()) {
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
                    if (freelook) {
                        ss::apply_vanilla_mouse_delta(step_dx, step_dy, cfg.mouse_sensitivity, free_yaw, free_pitch);
                    } else if (online_mode) {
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

        const float z_target = (!prev_suppress_world_input && window.is_input_down(cfg.keys[ss::Action::Zoom])) ? 1.0f : 0.0f;
        zoom_blend = cfg.smooth_zoom ? zoom_blend + (z_target - zoom_blend) * std::clamp(static_cast<float>(dt_s) * 14.0f, 0.0f, 1.0f) : z_target;
        const float active_fov = cfg.fov_deg + (cfg.fov_deg / cfg.zoom_factor - cfg.fov_deg) * zoom_blend;
        const float aspect = static_cast<float>(window.width()) /
                             static_cast<float>(std::max(1u, window.height()));
        ss::Vec3 cam_eye = eye;
        float cam_yaw = yaw_deg, cam_pitch = pitch_deg;
        const bool test_camera = window.is_headless() && cfg.has_camera && online_mode;
        const int view_mode = freelook || test_camera ? 1 : camera_mode;
        if (test_camera) {
            cam_eye = {cfg.cam_x, cfg.cam_y, cfg.cam_z};
            cam_yaw = cfg.cam_yaw;
            cam_pitch = cfg.cam_pitch;
        } else if (online_mode && view_mode != 0) {
            if (freelook) {
                cam_yaw = free_yaw;
                cam_pitch = free_pitch;
            }
            const ss::Vec3 look = ss::normalize(ss::mc_look_vector(cam_yaw, cam_pitch));
            const ss::Vec3 back = view_mode == 1 ? look * -1.0f : look;
            float room = 4.0f;
            for (float s = 0.2f; s <= 4.2f; s += 0.05f) {
                const ss::Vec3 at = eye + back * s;
                if (palette.occludes_for_state(world.get_block_state(static_cast<int>(std::floor(at.x)), static_cast<int>(std::floor(at.y)), static_cast<int>(std::floor(at.z))))) {
                    room = std::max(0.3f, s - 0.25f);
                    break;
                }
            }
            // Glides out, but never through a wall
            cam_dist = cfg.smooth_ui ? cam_dist + (room - cam_dist) * (1.0f - std::exp(-static_cast<float>(std::clamp(dt_s, 0.0, 0.1)) * 13.0f)) : room;
            cam_dist = std::min(cam_dist, room);
            cam_eye = eye + back * cam_dist;
            if (view_mode == 2) {
                cam_yaw += 180.0f;
                cam_pitch = -cam_pitch;
            }
        } else {
            cam_dist = 0.0f;
        }
        ss::Mat4 view = ss::mat4_look_mc(cam_eye, cam_yaw, cam_pitch);
        if (online_mode && cfg.view_bobbing && session.has_spawned) {
            // EntityRenderer.setupViewBobbing
            const float speed = static_cast<float>(std::hypot(session.physics.motion_x, session.physics.motion_z));
            const float want = session.physics.on_ground ? std::min(speed, 0.1f) : 0.0f;
            bob_amount += (want - bob_amount) * (1.0f - std::exp(-static_cast<float>(std::clamp(dt_s, 0.0, 0.1)) * 10.0f));
            const float d = walk_bob_phase / 2.6f * 0.6f * 3.14159265f;
            view = ss::mat4_mul(ss::mat4_rotate_axis_deg(std::fabs(std::cos(d - 0.2f) * bob_amount) * 5.0f, 1.0f, 0.0f, 0.0f), view);
            view = ss::mat4_mul(ss::mat4_rotate_axis_deg(std::sin(d) * bob_amount * 3.0f, 0.0f, 0.0f, 1.0f), view);
            view = ss::mat4_mul(ss::mat4_translate(std::sin(d) * bob_amount * 0.5f, -std::fabs(std::cos(d) * bob_amount), 0.0f), view);
            // The step also moves the eye itself. Everything that is not drawn with the matrix has to know where it is now
            const float tx = std::sin(d) * bob_amount * 0.5f, ty = -std::fabs(std::cos(d) * bob_amount);
            cam_eye = cam_eye - ss::Vec3{view.m[0] * tx + view.m[1] * ty, view.m[4] * tx + view.m[5] * ty, view.m[8] * tx + view.m[9] * ty};
        }
        if (online_mode && cfg.hurt_shake > 0 && hurt_shake_ns != 0 && t_frame_start - hurt_shake_ns < 500000000ULL) {
            // EntityRenderer.hurtCameraEffect: ten ticks, a quick tilt and back
            float f = 1.0f - static_cast<float>(t_frame_start - hurt_shake_ns) / 5e8f;
            f = std::sin(f * f * f * f * 3.14159265f);
            // attackedAtYaw: the side the hit came from, relative to where we look
            float side = 0.0f;
            const uint64_t k0 = session.knock_ns;
            if (k0 != 0 && k0 + 250000000ULL > hurt_shake_ns && k0 < hurt_shake_ns + 250000000ULL) {
                side = std::atan2(-session.knock_z, -session.knock_x) * (180.0f / 3.14159265f) - yaw_deg;
            }
            ss::Mat4 tilt = ss::mat4_mul(ss::mat4_rotate_axis_deg(-f * 14.0f * static_cast<float>(cfg.hurt_shake) * 0.01f, 0.0f, 0.0f, 1.0f),
                                         ss::mat4_rotate_axis_deg(side, 0.0f, 1.0f, 0.0f));
            tilt = ss::mat4_mul(ss::mat4_rotate_axis_deg(-side, 0.0f, 1.0f, 0.0f), tilt);
            view = ss::mat4_mul(tilt, view);
        }
        const ss::Mat4 vp = ss::mat4_mul(
            ss::mat4_perspective_reversed_z(active_fov * kDegToRad, aspect, 0.05f, use_textured_world ? 512.0f : 2048.0f), view);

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
        const bool any_ui = menus.open() || (online_mode && (session.is_chat_open() || session.inv.any_window_open()));
        const bool draw_hud = any_ui || (!hide_hud && (!offline_bench || cfg.show_hud_in_bench || online_mode || show_f3 || cfg.show_fps_corner));

        ss::RaycastResult hover_hit{};
        if (online_mode && session.has_spawned && !menus.open() && !session.inv.any_window_open()) {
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
            fp.time_of_day = game_time(cfg, online_mode ? &session : nullptr);
            fp.render_dist_blocks = (max_rd_blocks > 0.0f) ? max_rd_blocks : 128.0f;
            fp.fxaa = cfg.fxaa;
            fp.clouds_enabled = cfg.clouds;
            fp.fog_enabled = cfg.fog;
            fp.shadow_res = cfg.effective_shadow_res();
            fp.dimension = online_mode ? session.dimension : 0;
            fp.mood_id = cfg.effective_mood_id();
            fp.saturation = static_cast<float>(cfg.saturation) * 0.01f;
        fp.bloom_enabled = cfg.effective_bloom();
        fp.skybox_mode = cfg.effective_skybox_mode();
            std::string active_weather = cfg.weather;
            if (online_mode && cfg.server_weather && session.rain_strength > 0.1f && active_weather == "clear") active_weather = "rain";
            fp.wetness = (active_weather == "rain") ? (online_mode && session.rain_strength > 0.05f ? session.rain_strength : 0.85f) : 0.0f;
            fp.snow_amount = (active_weather == "snow") ? 0.85f : 0.0f;
            fp.hurt_vignette = (online_mode && !cfg.clean_screen && t_frame_start < hurt_flash_until_ns) ? 0.85f : 0.0f;
            fp.low_hp_vignette = (online_mode && !cfg.clean_screen && session.has_spawned && session.health < 6.0f)
                ? std::clamp((6.0f - session.health) / 6.0f, 0.0f, 1.0f) * 0.75f
                : 0.0f;
            const ss::Entity* self_ptr = online_mode ? session.entities.find(session.entity_id) : nullptr;
            const bool self_on_fire = self_ptr && self_ptr->on_fire;
            const bool fire_on_screen = self_on_fire && !cfg.hide_fire && !cfg.clean_screen;
            fp.on_fire_vignette = fire_on_screen ? 0.50f : 0.0f;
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
                own_tag = nullptr;
                own_model = nullptr;
                item_atlas.compass_frame = session.compass_frame;
                item_atlas.clock_frame = session.clock_frame;
                const bool show_self = (view_mode != 0 || cfg.first_person_body);
                if (!session.has_spawned || session.entity_id != last_self_eid) {
                    self_ent = ss::Entity{};
                    last_self_eid = session.has_spawned ? session.entity_id : -1;
                }
                if (show_self && session.has_spawned) {
                    const float sdt = std::clamp(static_cast<float>(dt_s), 0.001f, 0.1f);
                    const float k_sn = 1.0f - std::exp(-sdt * 14.0f);
                    const float k_sp = 1.0f - std::exp(-sdt * 10.0f);
                    const float k_by = 1.0f - std::exp(-sdt * 11.0f);
                    // What the last tick really moved, like other players are measured
                    const double step_x = session.physics.pos_x - session.physics.prev_pos_x, step_y = session.physics.pos_y - session.physics.prev_pos_y, step_z = session.physics.pos_z - session.physics.prev_pos_z;
                    const float mv = static_cast<float>(std::min(1.0, std::hypot(step_x, step_z)));
                    const bool sprinting_now = session.physics.is_sprinting && !live_input.sneak;
                    auto wrap_d = [](float d) {
                        while (d < -180.0f) d += 360.0f;
                        while (d >= 180.0f) d -= 360.0f;
                        return d;
                    };

                    self_ent.id = session.entity_id;
                    self_ent.kind = ss::Entity::Kind::PLAYER;
                    // Already interpolated for this frame, so nothing may be left for the renderer to interpolate
                    self_ent.prev_x = self_ent.pos_x = session.physics.prev_pos_x + step_x * frame_alpha;
                    self_ent.prev_y = self_ent.pos_y = session.physics.prev_pos_y + step_y * frame_alpha;
                    self_ent.prev_z = self_ent.pos_z = session.physics.prev_pos_z + step_z * frame_alpha;
                    self_ent.prev_yaw = self_ent.yaw = yaw_deg;
                    self_ent.prev_head_yaw = self_ent.head_yaw = yaw_deg;
                    self_ent.pitch = pitch_deg;
                    if (!self_ent.body_yaw_init) {
                        self_ent.body_yaw = self_ent.prev_body_yaw = yaw_deg;
                        self_ent.body_yaw_init = true;
                        self_ent.prev_on_ground = session.physics.on_ground;
                    }
                    float tby = yaw_deg;
                    bool backward = false;
                    if (mv > 0.03f) {
                        float diff = wrap_d(static_cast<float>(std::atan2(-step_x, step_z) * (180.0 / 3.14159265358979323846)) - yaw_deg);
                        backward = std::fabs(diff) > 112.0f;
                        if (backward) diff = wrap_d(diff + 180.0f);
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
                    self_ent.combo = swing_combo;
                    self_ent.dead = session.is_dead();
                    self_ent.motion.in_water = session.physics.in_water && world.get_block_state(static_cast<int>(std::floor(self_ent.pos_x)), static_cast<int>(std::floor(self_ent.pos_y + 0.9)), static_cast<int>(std::floor(self_ent.pos_z))) != 0;
                    {
                        const int at = world.get_block_state(static_cast<int>(std::floor(self_ent.pos_x)), static_cast<int>(std::floor(self_ent.pos_y)), static_cast<int>(std::floor(self_ent.pos_z))) >> 4;
                        self_ent.motion.on_ladder = at == 65 || at == 106;
                    }
                    {
                        const float yr = self_ent.body_yaw * (3.14159265f / 180.0f), sy = std::sin(yr), cy = std::cos(yr);
                        const float fx = static_cast<float>(step_x), fz = static_cast<float>(step_z);
                        static float last_body_yaw = self_ent.body_yaw;
                        const float turn = wrap_d(self_ent.body_yaw - last_body_yaw) / std::max(sdt * 20.0f, 0.01f);
                        last_body_yaw = self_ent.body_yaw;
                        self_ent.motion.step(sdt * 20.0f, fz * cy - fx * sy, fx * cy + fz * sy,
                                             session.physics.on_ground ? 0.0f : static_cast<float>(step_y), turn, session.physics.on_ground);
                        self_ent.prev_motion = self_ent.motion;
                    }
                    if (session.vehicle_entity >= 0) self_ent.vehicle = session.vehicle_entity;
                    else self_ent.vehicle = -1;

                    // Same walk cycle other players get, advanced per frame instead of per tick
                    const float step = std::min(mv * 4.0f, 1.0f);
                    self_ent.limb_swing_amount += (step - self_ent.limb_swing_amount) * (1.0f - std::exp(-sdt * 10.0f));
                    self_ent.prev_limb_swing_amount = self_ent.limb_swing_amount;
                    self_ent.limb_swing += (backward ? -20.0f : 20.0f) * self_ent.limb_swing_amount * sdt;
                    self_ent.prev_limb_swing = self_ent.limb_swing;
                    {
                        // Red after a hit, like everybody else
                        const float since = static_cast<float>(t_frame_start - hurt_shake_ns) * 2e-8f;
                        self_ent.hurt_ticks = hurt_shake_ns != 0 && since < 10.0f ? std::max(0, static_cast<int>(std::lround(10.0f - since + static_cast<float>(frame_alpha)))) : 0;
                    }
                    self_ent.age_ticks = static_cast<int>(session.ticks_sent);
                    dress_self(self_ent);
                    self_ent.cached_nametag = session.hud_state.formatted_name(cfg.username);
                    self_override = &self_ent;
                    own_model = &self_ent;
                    if (view_mode != 0 && cfg.own_nametag) own_tag = &self_ent;
                }
                {
                    auto rgb = [](uint32_t c) { return ss::Vec3{static_cast<float>((c >> 16) & 0xFFu) / 255.0f, static_cast<float>((c >> 8) & 0xFFu) / 255.0f, static_cast<float>(c & 0xFFu) / 255.0f}; };
                    ss::EntityLooks looks;
                    looks.item_physics = cfg.item_physics;
                    looks.skin_layers_3d = cfg.skin_layers_3d;
                    looks.joints = cfg.limb_joints;
                    looks.mobends = cfg.anim_style == "mobends";
                    looks.hit_color = rgb(cfg.hit_color);
                    looks.hit_strength = static_cast<float>(cfg.hit_color_strength) * 0.01f;
                    looks.glint = rgb(cfg.glint_color) * 0.84f;
                    looks.brightness = static_cast<float>(cfg.brightness) * 0.01f;
                    entity_renderer.set_looks(looks);
                }
                if (session.skulls_version != skulls_built_version || t_frame_start - skulls_built_ns > 2000000000ULL) {
                    skulls_built_version = session.skulls_version;
                    skulls_built_ns = t_frame_start;
                    std::vector<ss::WorldSkull> list;
                    for (const auto& [key, k] : session.skulls) {
                        auto sext = [](uint64_t v, int bits) { return static_cast<int32_t>(static_cast<int64_t>(v << (64 - bits)) >> (64 - bits)); };
                        const int x = sext(key >> 38, 26), y = static_cast<int>((key >> 26) & 0xFFFu), z = sext(key & 0x3FFFFFFu, 26);
                        const uint16_t st = world.get_block_state(x, y, z);
                        if ((st >> 4) != 144) continue;
                        const int facing = st & 7;
                        ss::WorldSkull w;
                        w.type = k.type;
                        w.skin = k.skin;
                        w.pos = {static_cast<float>(x) + 0.5f, static_cast<float>(y), static_cast<float>(z) + 0.5f};
                        if (facing <= 1) {
                            w.yaw = static_cast<float>(k.rotation) * (3.14159265f / 8.0f) + 3.14159265f;
                        } else {
                            // On a wall: a quarter up and a quarter off the middle
                            w.pos.y += 0.25f;
                            const float d = 0.25f;
                            if (facing == 2) { w.pos.z += d; w.yaw = 3.14159265f; }
                            else if (facing == 3) { w.pos.z -= d; w.yaw = 0.0f; }
                            else if (facing == 4) { w.pos.x += d; w.yaw = 1.5707963f; }
                            else { w.pos.x -= d; w.yaw = -1.5707963f; }
                        }
                        list.push_back(std::move(w));
                    }
                    entity_renderer.set_world_skulls(std::move(list));
                }
                entity_renderer.world_lids().clear();
                for (const auto& l : session.chest_lids) {
                    const uint16_t st = world.get_block_state(l.x, l.y, l.z);
                    const int id = st >> 4, facing = st & 7;
                    if ((st & ss::GameSession::kChestOpen) == 0) continue;
                    const float yaw = facing == 2 ? 3.14159265f : facing == 4 ? 1.5707963f : facing == 5 ? -1.5707963f : 0.0f;
                    entity_renderer.world_lids().push_back({{static_cast<float>(l.x) + 0.5f, static_cast<float>(l.y), static_cast<float>(l.z) + 0.5f}, yaw,
                                                            l.prev + (l.angle - l.prev) * static_cast<float>(frame_alpha), id == 130 ? 1u : id == 146 ? 2u : 0u});
                }
                const ss::Frustum cur_frustum = ss::Frustum::from_view_proj(vp);
                entity_renderer.prepare_entities(&cur_frustum, cam_eye, session.entities, frame_alpha,
                                                 session.entity_id, online_slot, &world, &palette,
                                                 cfg.entity_culling, cfg.render_distance, t_anim_sec,
                                                 cfg.capes, cfg.bendy_limbs, self_override,
                                                 (view_mode == 0 && cfg.first_person_body));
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
            {
                ss::TexturedWorldRenderer::OutlineStyle os;
                os.color = {static_cast<float>((cfg.block_outline_color >> 16) & 0xFFu) / 255.0f, static_cast<float>((cfg.block_outline_color >> 8) & 0xFFu) / 255.0f,
                            static_cast<float>(cfg.block_outline_color & 0xFFu) / 255.0f};
                os.width = static_cast<float>(cfg.block_outline_width);
                os.line_alpha = cfg.block_outline ? static_cast<float>(cfg.block_outline_opacity) * 0.01f : 0.0f;
                os.fill_alpha = static_cast<float>(cfg.block_overlay_opacity) * 0.01f;
                tworld.set_outline_style(os);
                tworld.set_min_light(static_cast<float>(cfg.brightness) * 0.01f);
            }
            auto& others = tworld.other_cracks();
            others.clear();
            if (online_mode) {
                for (const auto& c : session.block_cracks) {
                    if (others.size() >= 32u || c.stage < 0 || t_frame_start - c.time_ns > 20000000000ULL) continue;
                    ss::SmallBoxList shape;
                    ss::get_block_selection_boxes(c.x, c.y, c.z, world.get_block_state(c.x, c.y, c.z), &world, shape);
                    if (!shape.empty()) others.emplace_back(shape, c.stage);
                }
            }
            auto entity_light = [&]() {
                const auto& l = tworld.last_lighting();
                ss::EntityLightParams out{l.sun_dir, l.sun_col, l.sky_zen, l.sky_hor, l.ground_col, l.fog_inv, l.fog_bias};
                out.shadows_active = l.shadows_active;
                out.shadow_tex = tworld.shadow_tex();
                out.light_vp = l.light_vp;
                for (int i = 0; i < fp.dyn_light_count; ++i) out.dyn_lights[i] = edl[i];
                out.dyn_light_count = fp.dyn_light_count;
                out.capes_enabled = cfg.capes;
                out.day_factor = l.day_factor;
                out.direct_exp = tworld.direct_exposure();
                return out;
            };
            if (online_mode) {
                tworld.set_first_draws([&]() {
                    const ss::EntityLightParams l = entity_light();
                    entity_renderer.draw_prepared(vp, cam_eye, online_slot, &l);
                });
            }
            ss::TexturedRenderStats trs = tworld.begin_hdr_pass(fp);
            tworld.set_first_draws({});
            const auto& wl = tworld.last_lighting();
            const ss::EntityLightParams elp = entity_light();
            if (online_mode) {
                entity_renderer.draw_items(vp, cam_eye, elp, t_anim_sec);
            }
            if (online_mode) {
                for (const auto& [oid, orb] : session.entities.entities) {
                    if (orb.xp_value <= 0) continue;
                    const ss::Vec3 at = orb.interpolated_pos(frame_alpha), d = at - cam_eye;
                    if (ss::dot(d, d) < 40.0f * 40.0f) particles.add_orb({at.x, at.y + 0.12f, at.z}, 0.15f, orb.xp_value, static_cast<float>(orb.age_ticks) + static_cast<float>(frame_alpha) + static_cast<float>(oid % 64));
                }
                // RenderFire: flames around everybody who burns, facing the camera
                auto burn = [&](const ss::Entity& b) {
                    const ss::Vec3 at = b.interpolated_pos(frame_alpha), d = at - cam_eye;
                    const float d2 = ss::dot(d, d);
                    if (d2 > 48.0f * 48.0f) return;
                    const float w = std::max(0.4f, b.half_width * 2.0f) * 1.4f;
                    const ss::Vec3 front = ss::normalize(ss::Vec3{-d.x, 0.0f, -d.z});
                    float half = w * 0.55f;
                    int k = 0;
                    for (float y = half * 0.85f; y < b.height + 0.1f && k < 8; y += half * 0.9f, half *= 0.92f, ++k) {
                        particles.add_flame({at.x + front.x * 0.28f, at.y + y, at.z + front.z * 0.28f}, half, static_cast<uint32_t>(t_anim_sec * 20.0f) + static_cast<uint32_t>(k) * 5u + static_cast<uint32_t>(b.id));
                    }
                };
                for (const auto& [fid, fe] : session.entities.entities) {
                    if (fe.on_fire && fid != session.entity_id && !fe.dead && fe.kind != ss::Entity::Kind::ITEM) burn(fe);
                }
                if (view_mode != 0 && self_on_fire && own_model) burn(*own_model);
                const ss::Vec3 moved = eye - signs_built_at;
                if (session.signs_version != signs_built_version || ss::dot(moved, moved) > 64.0f || t_frame_start - signs_built_ns > 2000000000ULL) {
                    signs_built_version = session.signs_version;
                    signs_built_at = eye;
                    signs_built_ns = t_frame_start;
                    world_text.begin_signs();
                    for (const auto& [key, sg] : session.world_signs) {
                        const ss::Vec3 mid{static_cast<float>(sg.x) + 0.5f, static_cast<float>(sg.y) + 0.5f, static_cast<float>(sg.z) + 0.5f}, d = mid - eye;
                        if (ss::dot(d, d) > 48.0f * 48.0f) continue;
                        const uint16_t st = world.get_block_state(sg.x, sg.y, sg.z);
                        const int id = st >> 4, meta = st & 15;
                        if (id != 63 && id != 68) continue;
                        // Quarter turns from south, clockwise seen from above
                        const int turn = id == 63 ? ((meta + 2) >> 2) & 3 : meta == 3 ? 0 : meta == 4 ? 1 : meta == 2 ? 2 : 3;
                        constexpr float kOut[4][2] = {{0, 1}, {-1, 0}, {0, -1}, {1, 0}};
                        const ss::Vec3 out{kOut[turn][0], 0.0f, kOut[turn][1]}, right{kOut[turn][1], 0.0f, -kOut[turn][0]};
                        const float off = id == 63 ? 0.0625f + 0.004f : -0.5f + 0.08f + 0.004f;
                        const float font = 0.0104167f, top = id == 63 ? 0.8125f - 0.5f : 0.0f;
                        const float lv = static_cast<float>(std::max(world.get_sky_light(sg.x, sg.y, sg.z), world.get_block_light(sg.x, sg.y, sg.z))) / 15.0f;
                        for (int l = 0; l < 4; ++l) {
                            if (sg.line[l].empty()) continue;
                            const ss::Vec3 at{mid.x + out.x * off, mid.y + top + (20.0f - static_cast<float>(l) * 10.0f) * font, mid.z + out.z * off};
                            world_text.sign_line(hud, at, right * font, {0.0f, -font, 0.0f}, sg.line[l], 0xFF000000u, 0.3f + 0.7f * lv);
                        }
                    }
                    world_text.end_signs();
                }
                world_text.draw_signs(vp, hud.atlas_tex(), wl.day_factor, tworld.direct_exposure());
                for (const auto& [fid, fr] : session.entities.entities) {
                    if (!fr.is_item_frame() || fr.equipment_id[0] != 358) continue;
                    const ss::Vec3 fp0 = fr.interpolated_pos(frame_alpha), d = fp0 - cam_eye;
                    if (ss::dot(d, d) > 64.0f * 64.0f) continue;
                    const auto m = session.maps.find(fr.equipment_damage[0]);
                    if (m == session.maps.end()) continue;
                    world_text.upload_map(m->first, m->second.version, m->second.colors);
                    constexpr float kOut[4][2] = {{0, 1}, {-1, 0}, {0, -1}, {1, 0}};
                    const int dir = fr.object_data & 3;
                    const ss::Vec3 out{kOut[dir][0], 0.0f, kOut[dir][1]}, right{kOut[dir][1], 0.0f, -kOut[dir][0]}, down{0.0f, -1.0f, 0.0f};
                    // Frames turn a map in quarters
                    const int q = (fr.frame_rotation % 4);
                    const ss::Vec3 r = q == 0 ? right : q == 1 ? down : q == 2 ? right * -1.0f : down * -1.0f;
                    const ss::Vec3 dn = q == 0 ? down : q == 1 ? right * -1.0f : q == 2 ? down * -1.0f : right;
                    const ss::Vec3 mid{fp0.x + out.x * 0.055f, fp0.y + fr.height * 0.5f, fp0.z + out.z * 0.055f};
                    world_text.push_map(m->first, mid - r * 0.5f - dn * 0.5f, r, dn, 1.0f);
                }
                world_text.draw_maps(vp, tworld.direct_exposure());
            }
            const ss::Vec3 cfwd = ss::normalize(ss::mc_look_vector(cam_yaw, cam_pitch));
            const ss::Vec3 cright = mc_look_right(cam_yaw);
            const ss::Vec3 cup = ss::normalize(ss::cross(cright, cfwd));
            if (online_mode) {
                debris.step(static_cast<float>(dt_s), world);
                if (cfg.trajectory && session.has_spawned && !session.is_dead() && !any_ui && !freelook_banned(cfg.connect_host)) {
                    const ss::ItemStack& in_hand = session.inv.held_item();
                    const bool bow = session.is_using_item() && session.active_use_kind == ss::ItemUseKind::BOW;
                    const ss::Throwable thr = in_hand.empty() ? ss::Throwable{} : ss::throwable_for(in_hand.id, in_hand.damage, bow ? std::max(1, session.item_use_ticks) : 0);
                    if (thr.valid) {
                        double px = 0.0, py = 0.0, pz = 0.0;
                        session.interpolated_eye_d(frame_alpha, px, py, pz);
                        const ss::Trajectory tr = ss::estimate_trajectory(thr, px, py, pz, session.physics.yaw, session.physics.pitch, world, session.entities, session.entity_id);
                        const ss::Vec3 col = tr.target >= 0 ? ss::Vec3{1.0f, 0.10f, 0.08f} : ss::Vec3{0.95f, 0.95f, 0.95f};
                        // Evenly spaced dots that start a step away from the face
                        float next = 1.4f, done = 0.0f;
                        for (size_t i = 1; i < tr.points.size(); ++i) {
                            const ss::Vec3 a = tr.points[i - 1], d = tr.points[i] - a;
                            const float len = std::sqrt(ss::dot(d, d));
                            while (len > 1e-4f && next <= done + len) {
                                const ss::Vec3 at = a + d * ((next - done) / len), to = at - cam_eye;
                                const float size = 0.010f + 0.0022f * std::sqrt(ss::dot(to, to));
                                debris.dot(at, {size, size, size}, col);
                                next += 0.55f + done * 0.012f;
                            }
                            done += len;
                        }
                        if (tr.lands) {
                            const ss::Vec3 n = tr.normal, at = tr.points.back() + n * 0.02f;
                            auto side = [](float c, float big) { return std::fabs(c) > 0.5f ? 0.015f : big; };
                            const ss::Vec3 far = tr.points.back() - cam_eye;
                            const float big = std::clamp(0.022f * std::sqrt(ss::dot(far, far)), 0.05f, 0.24f);
                            for (const float s : {big, big * 0.36f}) debris.dot(at + n * (s < big ? 0.02f : 0.0f), {side(n.x, s), side(n.y, s), side(n.z, s)}, s < big ? ss::Vec3{0.05f, 0.05f, 0.05f} : col);
                        }
                    }
                }
                debris.draw(vp, cam_eye, tworld.albedo_arr(), wl.sun_col * 0.95f, (wl.sky_zen + wl.sky_hor) * 0.42f + ss::Vec3{0.03f, 0.03f, 0.04f}, tworld.direct_exposure());
            }
            particles.update_and_render(vp, cam_eye, cright, cup, &world, active_weather,
                                        wl.day_factor, cfg.clean_screen ? std::min(cfg.effective_particle_level(), 1) : cfg.effective_particle_level(),
                                        static_cast<float>(dt_s), t_anim_sec, online_slot,
                                        fp.wind_x, fp.wind_z, fp.underwater, tworld.direct_exposure());
            tworld.draw_translucent_pass(fp, trs);
            // Resolve HDR FIRST so hdr_depth_tex_ stays intact for lens-flare occlusion AND hand draws at native res!
            const float motion_blur = (menus.open() || session.inv.any_window_open()) ? 0.0f : static_cast<float>(cfg.motion_blur) * 0.01f;
            if (motion_blur > 0.005f) {
                fp.trail_tex = post_effects.trail(window.width(), window.height());
                fp.trail_keep = ss::PostEffects::trail_keep(motion_blur, static_cast<float>(dt_s));
            }
            tworld.resolve_hdr(fp, trs, window.target_fbo());
            if (online_mode && view_mode == 0 && !(menus.open() && menus.screen() != ss::Screen::HudEditor) && !session.inv.any_window_open() && !hide_hud && !session.is_dead() && clean.hand() > 0.02f) {
                const ss::ItemStack& held = session.is_using_item() ? session.inv.held_item() : hand_item;
                ss::FirstPersonHandState hst{};
                hst.item_id = held.empty() ? int16_t{-1} : held.id;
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
                // With the clean screen on, the hand is smaller, lower, and only there while it does something
                const bool low_hand = cfg.clean_screen && !hud_revealed;
                hst.hand_scale = cfg.hand_scale * (low_hand ? 0.75f : 1.0f);
                hst.offset = {cfg.hand_x, cfg.hand_y - (low_hand ? 0.10f : 0.0f) - (1.0f - clean.hand()) * 0.6f, cfg.hand_z};
                hst.invisible = self_ptr && self_ptr->invisible;
                hst.on_fire = fire_on_screen;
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
                hand_elp.saturation = static_cast<float>(cfg.saturation) * 0.01f;
                if (const ss::PlayerTextures* t = session.hud_state.player_textures(std::string_view(cfg.username))) hst.textures = *t;
                hst.item_name = held.display_name;
                {
                    const int lx = static_cast<int>(std::floor(eye.x)), ly = static_cast<int>(std::floor(eye.y)), lz = static_cast<int>(std::floor(eye.z));
                    const float lv = static_cast<float>(std::max(world.get_sky_light(lx, ly, lz), world.get_block_light(lx, ly, lz))) / 15.0f;
                    hst.light = 0.10f + 0.90f * lv * lv;
                }
                const auto held_map = hst.item_id == 358 ? session.maps.find(held.damage) : session.maps.end();
                if (held_map != session.maps.end()) {
                    // ItemRenderer.renderItemMap: the picture itself, held out in front
                    world_text.upload_map(held_map->first, held_map->second.version, held_map->second.colors);
                    const ss::Mat4 proj = ss::mat4_perspective_reversed_z(70.0f * kDegToRad, aspect, 0.05f, 10.0f);
                    const float drop = equip_progress * 0.6f + std::sin(std::sqrt(swing_anim) * 3.14159265f) * 0.1f;
                    const float size = 0.62f * cfg.hand_scale;
                    const ss::Vec3 r{size, 0.0f, 0.0f}, dn{0.0f, -size * 0.96f, size * 0.28f};
                    const ss::Vec3 corner{0.12f + cfg.hand_x, 0.05f + cfg.hand_y - drop, -1.05f + cfg.hand_z};
                    const float zero_depth = 0.0f;
                    ss::gl::glDepthMask(GL_TRUE);
                    ss::gl::glClearBufferfv(GL_DEPTH, 0, &zero_depth);
                    world_text.push_map(held_map->first, corner, r, dn, hst.light);
                    world_text.draw_maps(proj, tworld.last_exposure());
                } else {
                    entity_renderer.render_first_person_hand(window.width(), window.height(), hst, hand_elp, &palette);
                }
            }
            {
                const bool dim = cfg.menu_blur && ((menus.open() && menus.screen() != ss::Screen::HudEditor) || (online_mode && session.inv.any_window_open()));
                menu_blur += ((dim ? 1.0f : 0.0f) - menu_blur) * (1.0f - std::exp(-static_cast<float>(std::clamp(dt_s, 0.0, 0.1)) * 14.0f));
                if (menu_blur < 0.02f && !dim) menu_blur = 0.0f;
                ss::PostEffects::Params pe;
                pe.motion_blur = motion_blur;
                pe.trail_done = tworld.trail_applied();
                pe.menu_blur = menu_blur;
                pe.dt = static_cast<float>(dt_s);
                post_effects.run(window.target_fbo(), window.width(), window.height(), pe);
            }
            have_portrait = false;
            if (online_mode && !menus.open() && container.texture == "inventory" && !container.slots.empty()) {
                // GuiInventory.drawEntityOnScreen. It is drawn where it will be seen and then copied, so tooltips can cover it.
                const float k = static_cast<float>(container.scale), w = static_cast<float>(window.width()), h = static_cast<float>(window.height());
                const float cx = container.panel.x + 51.0f * k, feet = container.panel.y + 75.0f * k, px = 30.0f * k;
                const float dx = (cx - window.cursor_x()) / k, dy = (feet - 50.0f * k - window.cursor_y()) / k;
                ss::Mat4 m{};
                m.m[0] = px * 2.0f / w;
                m.m[5] = px * 2.0f / h;
                m.m[10] = 0.15f;
                m.m[12] = cx * 2.0f / w - 1.0f;
                m.m[13] = 1.0f - feet * 2.0f / h;
                m.m[14] = 0.5f;
                m.m[15] = 1.0f;
                const int rx = static_cast<int>(container.panel.x + 26.0f * k), ry = static_cast<int>(container.panel.y + 8.0f * k);
                const ss::GuiAssets::Rect to = ss::GuiAssets::portrait_rect(container.scale);
                const float black[4] = {0.0f, 0.0f, 0.0f, 1.0f}, far_depth = 0.0f;
                ss::gl::glBindFramebuffer(GL_FRAMEBUFFER, window.target_fbo());
                ss::gl::glEnable(GL_SCISSOR_TEST);
                ss::gl::glScissor(rx, static_cast<GLint>(window.height()) - ry - to.h, to.w, to.h);
                ss::gl::glDepthMask(GL_TRUE);
                ss::gl::glClearBufferfv(GL_COLOR, 0, black);
                ss::gl::glClearBufferfv(GL_DEPTH, 0, &far_depth);
                static ss::Entity me;
                me.id = session.entity_id;
                me.kind = ss::Entity::Kind::PLAYER;
                dress_self(me);
                me.pitch = -std::atan(dy / 40.0f) * 20.0f;
                ss::EntityLightParams pl;
                pl.sun_dir = ss::normalize(ss::Vec3{0.35f, 0.75f, 0.60f});
                pl.sun_col = {1.5f, 1.5f, 1.5f};
                pl.sky_zen = pl.sky_hor = {0.55f, 0.55f, 0.55f};
                pl.ground_col = {0.35f, 0.35f, 0.35f};
                pl.fog_inv = pl.fog_bias = 0.0f;
                pl.direct_exp = tworld.last_exposure();
                const float turn = std::atan(dx / 40.0f);
                entity_renderer.draw_portrait(m, me, turn * 20.0f * kDegToRad, turn * 40.0f * kDegToRad, online_slot, pl, &palette, t_anim_sec);
                ss::gl::glDisable(GL_SCISSOR_TEST);
                hud.copy_to_atlas(window.target_fbo(), window.height(), rx, ry, to);
                have_portrait = true;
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

        // The main menu has a landscape of its own instead of an empty world
        const bool scenery = !online_mode && streaming_mode && menus.open() && panorama.draw(cfg.jar_path, window.target_fbo(), window.width(), window.height(), t_anim_live);
        ss::MenuActions menu_act;
        if (draw_hud) {
            const uint32_t hud_slot = use_textured_world ? online_slot : renderer.current_slot();
            hud.begin_frame(hud_slot);
            hud.set_tick(t_frame_start / 50000000ULL);
            faces.pump(hud);
            ss::Ui ui = make_ui(hud, window, cfg, ui_in);
            ui.dt = static_cast<float>(std::clamp(dt_s, 0.0, 0.1));
            ui.smooth = cfg.smooth_ui;
            const float glide = 1.0f - std::exp(-ui.dt * 16.0f);
            if (const ss::Entity* me_f = online_mode && !cfg.hide_fire && !cfg.clean_screen ? session.entities.find(session.entity_id) : nullptr;
                me_f && me_f->on_fire && view_mode == 0) {
                // ItemRenderer.renderFireInFirstPerson: two flames that lean toward the middle. Low fire only shows their tips.
                const float fw = static_cast<float>(window.width()), fh = static_cast<float>(window.height());
                const float size = fh * 1.05f, top = cfg.low_fire ? fh * 0.80f : fh * 0.42f;
                const uint32_t frame = static_cast<uint32_t>(t_anim_sec * 20.0f) % ss::GuiAssets::kFireFrames;
                hud.push_part(fw * 0.5f - size * 0.98f, top, size, size, ss::GuiAssets::fire_frame(frame), 0xD8FFFFFFu);
                hud.push_part(fw * 0.5f - size * 0.02f, top, size, size, ss::GuiAssets::fire_frame((frame + 7u) % ss::GuiAssets::kFireFrames), 0xD8FFFFFFu);
            }
            if (online_mode && !cfg.clean_screen && t_frame_start < hurt_flash_until_ns) {
                const float fw = static_cast<float>(window.width());
                const float fh = static_cast<float>(window.height());
                constexpr uint32_t kHurtEdge = 0x772222EEu;
                hud.push_rect(0.0f, 0.0f, fw, 3.0f, kHurtEdge);
                hud.push_rect(0.0f, fh - 3.0f, fw, 3.0f, kHurtEdge);
                hud.push_rect(0.0f, 3.0f, 3.0f, fh - 6.0f, kHurtEdge);
                hud.push_rect(fw - 3.0f, 3.0f, 3.0f, fh - 6.0f, kHurtEdge);
            }
            ss::HudFrame hf;
            hf.now_ns = t_frame_start;
            hf.dt = dt_s;
            hf.eye = eye;
            hf.yaw = yaw_deg;
            hf.sprint_toggled = toggle_sprint;
            hf.sneak_toggled = toggle_sneak;
            hf.scoreboard = cfg.show_scoreboard;
            hf.tab_held = window.is_input_down(cfg.keys[ss::Action::PlayerList]) && !any_ui;
            hf.playing = !any_ui;
            hf.swing = swing_anim;
            hf.hit_flash = online_mode && t_frame_start < hit_flash_until_ns;
            hf.enemy_in_sight = hover_hit.kind == ss::RaycastResult::Kind::ENTITY;
            auto age_of = [&](uint64_t since) { return since == 0 ? 9.0f : static_cast<float>(std::min<uint64_t>(t_frame_start - std::min(since, t_frame_start), 9000000000ULL)) * 1e-9f; };
            hf.hit_age = age_of(hit_ns);
            hf.hit_kill = hit_ns != 0 && hit_ns == kill_ns;
            hf.hit_crit = hit_was_crit;
            hf.hurt_age = age_of(hurt_shake_ns);
            hf.hurt_known = hurt_shake_ns != 0 && session.knock_ns + 250000000ULL > hurt_shake_ns && session.knock_ns < hurt_shake_ns + 250000000ULL;
            // The push points away from whoever hit us. Turning afterwards moves the arc along.
            hf.hurt_angle = std::atan2(session.knock_x, -session.knock_z) - (view_mode == 0 ? yaw_deg : cam_yaw) * kDegToRad;
            hf.numbers = &damage_numbers;
            const bool editing_hud = menus.screen() == ss::Screen::HudEditor;
            hud_revealed = hf.tab_held || editing_hud;
            const bool clean_now = cfg.clean_screen && !hud_revealed;
            if (online_mode) clean.update(session, hf, cfg.clean_screen, hud_revealed);
            const bool game_hud = !hide_hud && (!menus.open() || editing_hud || menus.screen() == ss::Screen::Death);
            if (game_hud && !(online_mode && session.inv.any_window_open())) {
                if (view_mode == 0) widgets.draw_crosshair(ui, cfg, hf);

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

            if (online_mode && game_hud) {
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

                char fallback_tag[24]{};
                const float tag_s = static_cast<float>(cfg.text_scale);
                std::vector<const ss::Entity*> tags = entity_renderer.visible_nametags();
                if (own_tag) tags.insert(tags.begin(), own_tag);
                for (size_t ti = std::min<size_t>(tags.size(), 48u); ti-- > 0;) {  // nearest last, on top
                    const ss::Entity& ent = *tags[ti];
                    if (ent.hide_nametag) continue;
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
                        // Formatted names carry their own colors
                        if (tag.find("\xC2\xA7") == std::string_view::npos) tag_argb = ent.team_rgba;
                        if (tag_argb == 0 && tag.find("\xC2\xA7") == std::string_view::npos) {
                            for (int slot : {3, 4, 2, 1}) {
                                if (ent.equipment_rgba[slot] != 0) {
                                    tag_argb = ent.equipment_rgba[slot];
                                    break;
                                }
                            }
                        }
                        for (int slot = 1; slot <= 4; ++slot) {
                            if (ent.equipment_id[slot] > 0 && cfg.nametag_armor) {
                                show_armor_pips = true;
                                break;
                            }
                        }
                    } else if (ent.kind == ss::Entity::Kind::ARMOR_STAND) {
                        tag = ent.name_fmt.empty() ? ent.name : ent.name_fmt;
                        y_off = ent.armor_stand_marker ? 0.25f : (ent.height + 0.20f);
                        bg_col = 0x66000000u;
                    } else if (ent.kind == ss::Entity::Kind::MOB) {
                        tag = ent.name_fmt.empty() ? ent.name : ent.name_fmt;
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
                        char hp_text[16]{};
                        uint32_t hp_col = 0;
                        ss::ShownHealth hp;
                        if (cfg.nametag_health && ent.kind == ss::Entity::Kind::PLAYER) {
                            if (ent.id == session.entity_id) hp = {true, session.health, session.absorption(), std::max(1.0f, session.max_health())};
                            else hp = session.entities.shown_health(ent);
                        }
                        const bool has_health = hp.known && hp.total() > 0.0f && hp.total() < 1000.0f;
                        // A row of hearts on everybody in a big lobby hides the lobby, so the far ones get the number
                        const ss::Vec3 tag_d{nx - cam_eye.x, ny - cam_eye.y, nz - cam_eye.z};
                        const bool hearts = has_health && cfg.nametag_health_style != "number" && hud.gui().has_sprites && hp.max + hp.gold <= 80.0f && ss::dot(tag_d, tag_d) < 14.0f * 14.0f;
                        if (has_health && (!hearts || cfg.nametag_health_style == "both")) {
                            std::snprintf(hp_text, sizeof(hp_text), "%d", static_cast<int>(std::ceil(hp.total())));
                            const float f = std::clamp(hp.red / std::max(hp.max, 1.0f), 0.0f, 1.0f);
                            hp_col = ss::hud_rgb((static_cast<uint32_t>(255.0f * std::min(1.0f, 2.0f - 2.0f * f)) << 16) | (static_cast<uint32_t>(255.0f * std::min(1.0f, 2.0f * f)) << 8) | 0x40u);
                        }
                        const float hp_w = hp_text[0] ? hud.text_width(hp_text, tag_s) + 5.0f + 10.0f * tag_s : 0.0f;
                        const float tw = hud.text_width(tag, tag_s) + 8.0f + bar_pad + hp_w, th = 8.0f * tag_s + 5.0f;
                        const float center_x = (cx * 0.5f + 0.5f) * static_cast<float>(window.width());
                        const float sx = std::floor(center_x - tw * 0.5f);
                        const float sy = std::floor((0.5f - cy * 0.5f) * static_cast<float>(window.height()) + 1.0f - th);
                        // Red for the half second a hit lasts. The codes inside a name would win over the color, so they go.
                        std::string plain;
                        const float hurt = cfg.nametag_hurt && ent.hurt_ticks > 0 ? std::clamp((static_cast<float>(ent.hurt_ticks) - static_cast<float>(frame_alpha)) * 0.1f, 0.0f, 1.0f) : 0.0f;
                        if (hurt > 0.0f) {
                            plain = ss::strip_mc_formatting(std::string(tag));
                            tag = plain;
                            bg_col = (bg_col & 0xFF000000u) | static_cast<uint32_t>(hurt * 200.0f);
                        }
                        if (cfg.nametag_background) hud.push_rect(sx, sy, tw, th, bg_col);
                        if (tag_argb != 0) hud.push_rect(sx, sy, 3.0f, th, argb_to_hud_abgr(tag_argb));
                        const uint32_t text_abgr = hurt > 0.0f ? 0xFF5050FFu : (tag_argb != 0) ? readable_tag_abgr(tag_argb) : 0xFFFFFFFFu;
                        // RenderPlayer.renderName: sneaking players have a dim name
                        hud.push_text(sx + 4.0f + bar_pad, sy + 3.0f, tag_s, ent.sneaking ? ss::with_alpha(text_abgr, 0.55f) : text_abgr, tag, cfg.nametag_shadow);
                        if (hp_text[0]) {
                            const float hx = sx + tw - hp_w;
                            hud.push_text(hx, sy + 3.0f, tag_s, hp_col, hp_text, cfg.nametag_shadow);
                            const float heart = hx + hud.text_width(hp_text, tag_s) + 1.0f;
                            const uint32_t hs = static_cast<uint32_t>(std::clamp(cfg.text_scale, 1, 3));
                            hud.push_sprite(ss::GuiAssets::HEART_BG, heart, sy + 2.0f, hs);
                            hud.push_sprite(ss::GuiAssets::HEART_FULL, heart, sy + 2.0f, hs);
                        }
                        float below = sy + th + 1.0f;
                        if (hearts) {
                            // Ten to a row: as many as the player can have, then the golden ones of absorption
                            const int red = static_cast<int>(std::ceil(hp.red)), gold = static_cast<int>(std::ceil(hp.gold));
                            const int slots = std::max((static_cast<int>(std::ceil(hp.max)) + 1) / 2, (red + 1) / 2), n = slots + (gold + 1) / 2;
                            const float hx = std::floor(center_x - 40.5f);
                            for (int i = 0; i < n; ++i) {
                                const float px = hx + static_cast<float>(i % 10) * 8.0f, py = below + static_cast<float>(i / 10) * 8.0f;
                                hud.push_sprite(ss::GuiAssets::HEART_BG, px, py, 1u);
                                const int fill = i < slots ? red - i * 2 : gold - (i - slots) * 2;
                                if (fill > 0) {
                                    const bool whole = fill > 1;
                                    hud.push_sprite(i >= slots ? (whole ? ss::GuiAssets::HEART_GOLD_FULL : ss::GuiAssets::HEART_GOLD_HALF) : (whole ? ss::GuiAssets::HEART_FULL : ss::GuiAssets::HEART_HALF), px, py, 1u);
                                }
                            }
                            below += static_cast<float>((n + 9) / 10) * 8.0f + 2.0f;
                        }
                        // The server's own line would say the same again
                        if (!ent.below_name.empty() && !ent.sneaking && !(has_health && session.hud_state.below_is_health())) {
                            const float bw = hud.text_width(ent.below_name, tag_s);
                            const float bx = std::floor(center_x - bw * 0.5f);
                            if (cfg.nametag_background) hud.push_rect(bx - 3.0f, below, bw + 6.0f, th - 2.0f, bg_col);
                            hud.push_text(bx, below + 2.0f, tag_s, 0xFFFFFFFFu, ent.below_name, cfg.nametag_shadow);
                            below += th - 1.0f;
                        }
                        if (show_armor_pips) {
                            const float px0 = std::floor(center_x - 14.5f);
                            const float py0 = below;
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

                if (online_mode) {
                    std::snprintf(cached_info_line, sizeof(cached_info_line), "FPS %.0f | %dms | CPS %d|%d", live_fps, self_ping, lmb_cps, rmb_cps);
                } else {
                    std::snprintf(cached_info_line, sizeof(cached_info_line), "FPS %.0f | gpu %.2f ms | vis %u", live_fps, live_gpu_ms, rm.visible_sections);
                }
                cached_info_w = hud.text_width(cached_info_line) + 12.0f;
            }
            const HudThemeColors hud_th = hud_theme_colors(cfg.hud_theme);
            hf.info = cached_info_line;
            hf.lmb_cps = lmb_cps;
            hf.rmb_cps = rmb_cps;
            if (!online_mode && !menus.open()) {
                hud.push_rect(8.0f, 8.0f, cached_info_w, 16.0f, hud_th.panel_bg & 0xAAFFFFFFu);
                hud.push_text(14.0f, 12.0f, 1.0f, 0xFFFFFFFFu, cached_info_line);
            }

            if (online_mode) {
                constexpr float kHbSlot = 36.0f;
                constexpr float kHbGap = 3.0f;
                const bool vanilla_hud = cfg.hud_theme == "vanilla" && hud.gui().has_sprites;
                const uint32_t gui_s = ui.s;
                const float hb_w = vanilla_hud ? 182.0f * static_cast<float>(gui_s) : 9.0f * kHbSlot + 8.0f * kHbGap + 8.0f;
                const float hb_x = std::floor((static_cast<float>(window.width()) - hb_w) * 0.5f);
                const float hb_y = static_cast<float>(window.height()) - (vanilla_hud ? 22.0f * static_cast<float>(gui_s) : 44.0f);

                if (game_hud) {
                    if (!show_f3 && !clean_now) widgets.draw_parts(ui, cfg, session, item_atlas, faces, window, hf, editing_hud);
                    if (cfg.show_boss_bar && !clean_now) widgets.draw_boss_bar(ui, session, hf);
                    if (!session.inv.any_window_open()) widgets.draw_titles(ui, cfg, session, hf);
                }
                if (cfg.lag_warning && game_hud && session.last_rx_ns() != 0 && t_frame_start > session.last_rx_ns() + 1500000000ULL) {
                    char lag[64];
                    std::snprintf(lag, sizeof(lag), "The server has not answered for %.1f s", static_cast<double>(t_frame_start - session.last_rx_ns()) * 1e-9);
                    ui.centered(ui.w * 0.5f, 30.0f * ui.k(), lag, 0xFF55FFFFu);
                }
                // Chat stays left of the first hotbar slot
                chat_ui.set_brief(clean_now);
                if (!menus.open() && !hide_hud) chat_ui.draw(ui, session, window, faces, cfg, std::max(120.0f, hb_x - 16.0f), t_frame_start);

                // Bottom-center 9-slot Hotbar + Health/Armor/Food bars. They rise into place when the HUD comes back.
                const size_t hotbar_from = hud.mark();
                const bool hud_wanted = game_hud && session.has_spawned;
                hud_shown = cfg.smooth_ui && hud_wanted ? hud_shown + (1.0f - hud_shown) * glide * 0.7f : hud_wanted ? 1.0f : 0.0f;
                if (hud_shown > 0.99f) hud_shown = 1.0f;
                if (game_hud && vanilla_hud && session.gamemode != 3) widgets.draw_hotbar(ui, cfg, session, item_atlas, faces, hf);
                if (!vanilla_hud && game_hud && session.gamemode != 1 && session.gamemode != 3) {
                    const float bar_y = hb_y - 18.0f;
                    const float bar_w = 148.0f;
                    const float hp_frac = std::clamp(session.health / std::max(session.max_health(), 1.0f), 0.0f, 1.0f);
                    const float fd_frac = std::clamp(static_cast<float>(session.food) / 20.0f, 0.0f, 1.0f);
                    hud.set_fade(hf.health);
                    hud.push_rect(hb_x, bar_y, bar_w, 10.0f, hud_th.hotbar_bg);
                    hud.push_rect(hb_x + 1.0f, bar_y + 1.0f, (bar_w - 2.0f) * hp_frac, 8.0f, 0xFF3333E5u);
                    if (session.absorption() > 0.0f) {
                        const float abs_frac = std::clamp(session.absorption() / 16.0f, 0.0f, 1.0f);
                        hud.push_rect(hb_x + 1.0f, bar_y + 1.0f, (bar_w - 2.0f) * abs_frac, 3.0f, 0xFF33D6FFu);
                    }
                    // OF-27: sleek XP progress bar + level label between health & food
                    hud.set_fade(hf.xp);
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
                    hud.set_fade(hf.health);
                    if (cfg.show_armor_hud) {
                        const int armor_pts = total_armor_points(session.inv);
                        if (armor_pts > 0) {
                            const float ar_y = bar_y - 11.0f;
                            hud.push_rect(hb_x, ar_y, bar_w, 9.0f, 0xAA101010u);
                            hud.push_rect(hb_x + 1.0f, ar_y + 1.0f, (bar_w - 2.0f) * (static_cast<float>(armor_pts) / 20.0f), 7.0f, 0xFFFFCC99u);
                        }
                    }
                    hud.set_fade(hf.food);
                    const float fx = hb_x + hb_w - bar_w;
                    hud.push_rect(fx, bar_y, bar_w, 10.0f, 0xAA101010u);
                    hud.push_rect(fx + 1.0f + (bar_w - 2.0f) * (1.0f - fd_frac), bar_y + 1.0f, (bar_w - 2.0f) * fd_frac, 8.0f, 0xFF3894E0u);
                }
                hud.set_fade(hf.hotbar);
                if (!vanilla_hud && game_hud) hud.push_rect(hb_x, hb_y - 4.0f, hb_w, kHbSlot + 8.0f, hud_th.hotbar_bg);
                for (int i = 0; !vanilla_hud && game_hud && i < 9; ++i) {
                    const float sx = hb_x + 4.0f + static_cast<float>(i) * (kHbSlot + kHbGap);
                    const bool sel = (i == static_cast<int>(session.inv.selected_hotbar));
                    if (sel) hud.push_rect(sx - 2.0f, hb_y - 2.0f, kHbSlot + 4.0f, kHbSlot + 4.0f, 0xFFFFFFFFu);
                    hud.push_rect(sx, hb_y, kHbSlot, kHbSlot, sel ? 0xDD444444u : 0xCC262626u);
                    ss::draw_item_icon(hud, item_atlas, faces, sx + 3.0f, hb_y + 3.0f, kHbSlot - 6.0f, session.inv.player_slots[static_cast<size_t>(36 + i)], {cfg.show_damage_bars, true, 1.0f});
                }
                hud.set_fade(1.0f);
                if (hud_shown < 1.0f) hud.animate(hotbar_from, 1.0f, 0.0f, 0.0f, 0.0f, 30.0f * ui.k() * (1.0f - hud_shown), hud_shown);
                if (game_hud) {
                    widgets.draw_held_name(ui, cfg, session, hf, vanilla_hud ? ui.h - 59.0f * ui.k() : hb_y - 40.0f);
                    tab_shown = cfg.smooth_ui ? tab_shown + ((hf.tab_held ? 1.0f : 0.0f) - tab_shown) * glide * 1.15f : hf.tab_held ? 1.0f : 0.0f;
                    tab_shown = tab_shown > 0.99f && hf.tab_held ? 1.0f : std::clamp(tab_shown, 0.0f, 1.0f);
                    hf.tab_shown = tab_shown;
                    if (hf.tab_held || tab_shown > 0.03f) widgets.draw_tab_list(ui, cfg, session, faces, hf);
                }

                if (session.inv.any_window_open() && !menus.open()) {
                    if (container.slots.empty()) {
                        ss::layout_container(session.inv, window.width(), window.height(), gui_s, cfg.vanilla_gui && hud.gui().has_sprites, container);
                    }
                    window_shown = cfg.smooth_ui ? window_shown + (1.0f - window_shown) * glide * 1.2f : 1.0f;
                    if (window_shown > 0.99f) window_shown = 1.0f;
                    hud.push_gradient(0.0f, 0.0f, ui.w, ui.h, ss::with_alpha(0xA0101010u, window_shown), ss::with_alpha(0xB0101010u, window_shown));
                    flights.update(session.inv, container, ui.mx, ui.my, t_frame_start);
                    ss::ContainerView view;
                    view.flights = cfg.smooth_ui ? &flights : nullptr;
                    view.opened = window_shown;
                    view.food_info = cfg.food_info;
                    view.now_ns = t_frame_start;
                    view.dragged = &spread_slots;
                    view.drag_one_each = spread_button == BTN_RIGHT;
                    view.advanced_tooltips = cfg.advanced_tooltips;
                    view.durability = cfg.show_damage_bars;
                    view.portrait = have_portrait;
                    view.panel_bg = hud_th.panel_bg;
                    view.panel_border = hud_th.panel_border;
                    view.header = hud_th.header_txt;
                    const int enchant = ss::draw_container(ui, item_atlas, faces, session.inv, container, view);
                    if (enchant >= 0) session.send_enchant(static_cast<uint8_t>(enchant));
                } else if (!session.inv.any_window_open()) {
                    window_shown = 0.0f;
                    flights.clear();
                }
                if (session.is_chat_open() && !menus.open()) chat_ui.update(ui, session, window);
            }
            if (show_f3) {
                const uint64_t q = use_textured_world ? tworld.total_quads() : renderer.total_quads();
                const float tod = game_time(cfg, online_mode ? &session : nullptr);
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
            if (menus.open()) {
                ss::MenuContext mc{ui, cfg, window, session, online_mode, t_frame_start, scenery, &logins};
                menus.frame(mc, widgets, menu_act);
                settings_dirty |= menu_act.config_changed;
            }
            if (ui.clicked_something) audio.play(ss::SoundCue::MenuClick);
            ui.carry(ui_in.drag);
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

        if (menu_act.quit) window.request_close();
        if (menu_act.respawn) {
            session.respawn();
            menus.close();
        }
        if (menu_act.sign_done) session.send_sign_text(menu_act.sign);
        if (menu_act.disconnect) {
            session.stop();
            online_mode = false;
            drop_world();
            menus.show(ss::Screen::Title);
        }
        if (menu_act.connect) connect_to_server(menu_act.host, menu_act.port);
        settings_dirty |= remember_settings;
        remember_settings = false;
        if (settings_dirty && !ui_in.drag.w) {
            settings_dirty = false;
            if (cfg.volume != applied.volume) audio.set_master_volume(static_cast<float>(cfg.volume) * 0.01f);
            if (cfg.fullscreen != applied.fullscreen && !window.is_headless()) window.set_fullscreen(cfg.fullscreen);
            if (cfg.vsync != applied.vsync || cfg.tearing != applied.tearing) window.set_present_mode(cfg.vsync, cfg.vsync_pace, cfg.tearing);
            if (cfg.render_distance != applied.render_distance) session.send_client_settings(cfg);
            if (cfg.quality != applied.quality || cfg.connected_textures != applied.connected_textures || cfg.better_snow != applied.better_snow ||
                cfg.smooth_terrain != applied.smooth_terrain || cfg.opaque_ice != applied.opaque_ice) {
                world.mark_all_dirty();
            }
            if (cfg.always_sprint != applied.always_sprint) toggle_sprint = cfg.always_sprint;
            if (!cfg.toggle_sneak && applied.toggle_sneak) toggle_sneak = false;
            if (cfg.cinematic_camera != applied.cinematic_camera) cinematic = cfg.cinematic_camera;
            applied = cfg;
            ss::save_settings(cfg.settings_path, cfg);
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
        // Nobody needs hundreds of frames in the main menu, and a cool laptop starts the match faster
        const int menu_fps = !online_mode && menus.open() && !capture_mode && !cfg.vsync ? (cfg.fps_limit > 0 ? std::min(cfg.fps_limit, 75) : 75) : cfg.fps_limit;
        const int target_fps = is_unfocused_throttle ? cfg.unfocused_fps : menu_fps;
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
            std::fflush(stdout);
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
