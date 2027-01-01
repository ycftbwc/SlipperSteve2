#include "game/session.hpp"

#include "core/clock.hpp"

#include "net/byte_buf.hpp"
#include "net/chat_format.hpp"
#include "net/chat_json.hpp"
#include "net/protocol47.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>

namespace ss {

namespace {

/// Tile entity NBT of a skull: type, rotation and the owner's texture.
void read_skull(ByteReader& r, GameSession::Skull& out) {
    uint8_t root = 0;
    std::string name;
    if (!r.read_u8(root) || root != 10u || !r.read_nbt_string(name)) return;
    auto walk = [&](auto&& self, int depth) -> bool {
        for (;;) {
            uint8_t ct = 0;
            std::string key;
            if (!r.read_u8(ct)) return false;
            if (ct == 0) return true;
            if (!r.read_nbt_string(key)) return false;
            if (ct == 1 && (key == "SkullType" || key == "Rot")) {
                if (!r.read_u8(key == "Rot" ? out.rotation : out.type)) return false;
            } else if (ct == 10 && depth < 6) {
                if (!self(self, depth + 1)) return false;
            } else if (ct == 9 && key == "textures") {
                uint8_t elem = 0;
                int32_t n = 0;
                if (!r.read_u8(elem) || !r.read_i32(n) || n < 0 || n > 64) return false;
                for (int32_t i = 0; i < n; ++i) {
                    if (elem == 10u ? !self(self, depth + 1) : !r.skip_nbt_payload(elem, depth)) return false;
                }
            } else if (ct == 8 && key == "Value") {
                std::string v;
                if (!r.read_nbt_string(v)) return false;
                out.skin = parse_textures_property(v).skin;
            } else if (!r.skip_nbt_payload(ct, depth)) {
                return false;
            }
        }
    };
    walk(walk, 0);
}

}  // namespace

void GameSession::start(const Config& cfg) {
    stop();
    active_ = !cfg.connect_host.empty();
    if (!active_) return;

    has_joined = false;
    has_spawned = false;
    join_count = 0;
    respawn_count = 0;
    poslook_count = 0;
    setback_count = 0;
    chat_count = 0;
    tx_confirm_count = 0;
    open_window_count = 0;
    close_window_count = 0;
    set_slot_count = 0;
    window_items_count = 0;
    window_click_sent = 0;
    attacks_sent = 0;
    swings_sent = 0;
    block_digs_sent = 0;
    block_places_sent = 0;
    ticks_sent = 0;
    chat_log_.clear();
    chat_open_ = false;
    own_name_ = cfg.username;
    host_ = cfg.connect_host;
    auto_login_ = cfg.auto_login;
    login_tries_ = 0;
    login_answer_.clear();
    has_tab_matches_ = false;
    ++chat_version_;
    pending_auto_cmds_ = cfg.auto_cmds;
    next_auto_cmd_ = 0;
    spawn_time_ns_ = 0;
    last_auto_cmd_ns_ = 0;
    last_tick_update_ns_ = 0;
    tick_accum_ns_ = 0;
    reset_world_state();
    hud_state.clear();
    health = 20.0f;
    food = 20;
    pending_pack_url.clear();
    last_update_ns_ = 0;

    net_.start_connect(cfg.connect_host, cfg.connect_port, cfg.username);
}

void GameSession::stop() {
    if (active_) {
        net_.stop();
        active_ = false;
    }
}

void GameSession::reset_world_state() {
    physics.reset_spawn(0.0, 64.0, 0.0, 0.0f, 0.0f);
    physics.allow_flying = (gamemode == 1 || gamemode == 3);
    physics.is_flying = (gamemode == 3);
    inv.reset_all();
    entities.clear();
    combat.clear();
    world_signs.clear();
    ++signs_version;
    skulls.clear();
    ++skulls_version;
    chest_lids.clear();
    effects.clear();
    pending_particles.clear();
    pending_effects.clear();
    block_cracks.clear();
    camera_entity = -1;
    vehicle_entity = -1;
    sign_editor_open = false;
    combo = 0;
    last_hit_entity = -1;
    xp_progress = 0.0f;
    xp_level = 0;
    air_ticks = 300;
    pending_hurt_cue = false;
    pending_block_cue = false;
    pending_block_id_ = 0;
    pending_hit_cue = false;
    pending_crit_cue = false;
    pending_server_sounds_.clear();
    pending_lmb_clicks_.clear();
    pending_rmb_clicks_ = 0;
    pending_lmb_release_ = false;
    pending_rmb_release_ = false;
    autotool_.reset();
    pending_block_edits_.clear();
    haste_amp = -1;
    mining_fatigue_amp = -1;
    is_digging = false;
    dig_progress = 0.0f;
    dig_delay_ticks = 0;
    active_use_kind = ItemUseKind::NONE;
    active_use_item_id = -1;
    item_use_ticks = 0;
    item_use_max_ticks = 0;
    right_click_delay_ticks = 0;
}

void GameSession::push_chat_line(std::string formatted, std::vector<ChatAction> actions) {
    if (formatted.empty()) return;
    ++chat_version_;
    const int64_t clock = static_cast<int64_t>(std::time(nullptr));
    if (chat_compact_ && !chat_log_.empty() && chat_log_.back().text == formatted) {
        ChatLine& last = chat_log_.back();
        ++last.repeats;
        last.time_ns = last_update_ns_;
        last.clock = clock;
        return;
    }
    if (chat_log_.size() >= 300u) chat_log_.pop_front();
    ChatLine l;
    l.text = std::move(formatted);
    l.actions = std::move(actions);
    l.serial = ++chat_serial_;
    l.time_ns = last_update_ns_;
    l.clock = clock;
    // Somebody else writing your name: not your own "<name> ..." lines
    const std::string plain = strip_mc_formatting(l.text);
    const size_t at = own_name_.empty() ? std::string::npos : plain.find(own_name_);
    l.mentions_me = at != std::string::npos && at > 20u;
    chat_log_.push_back(std::move(l));
}

void GameSession::add_local_chat(const std::string& formatted) {
    push_chat_line(formatted);
}

bool GameSession::take_tab_matches(std::vector<std::string>& out) {
    if (!has_tab_matches_) return false;
    has_tab_matches_ = false;
    out.swap(tab_matches_);
    return true;
}

void GameSession::respawn() {
    if (!active_ || !net_.is_play()) return;
    net_.send_packet(p47::build_client_status(0));
}

void GameSession::drag_split(const std::vector<int16_t>& slots, bool one_each) {
    std::vector<InventoryClickWire> wires;
    inv.drag_split(slots, one_each, wires);
    if (!active_ || !net_.is_play()) return;
    for (const auto& w : wires) {
        net_.send_packet(p47::build_click_window(w.window_id, w.slot, w.button, w.action_num, w.mode,
                                                 w.clicked_slot_wire.data(), w.clicked_slot_wire.size()));
        ++window_click_sent;
    }
}

void GameSession::send_enchant(uint8_t option) {
    if (active_ && net_.is_play() && inv.container_window_id != 0) net_.send_packet(p47::build_enchant_item(inv.container_window_id, option));
}

void GameSession::send_sign_text(const std::string (&lines)[4]) {
    sign_editor_open = false;
    if (!active_ || !net_.is_play()) return;
    std::string json[4];
    std::string_view views[4];
    for (int i = 0; i < 4; ++i) {
        json[i] = "{\"text\":\"";
        for (const char c : lines[i]) {
            if (c == '"' || c == '\\') json[i] += '\\';
            json[i] += c;
        }
        json[i] += "\"}";
        views[i] = json[i];
    }
    net_.send_packet(p47::build_update_sign(sign_x, sign_y, sign_z, views));
}

void GameSession::send_client_settings(const Config& cfg) {
    if (!active_ || !net_.is_play()) return;
    net_.send_packet(p47::build_client_settings("en_US", static_cast<int8_t>(std::clamp(cfg.render_distance, 2, 16)), 0, true, 0x7Fu));
}

void GameSession::pick_block(const RaycastResult& hit, ChunkWorld& world) {
    if (!active_ || !net_.is_play() || hit.kind != RaycastResult::Kind::BLOCK) return;
    const uint16_t st = world.get_block_state(hit.bx, hit.by, hit.bz);
    int16_t id = static_cast<int16_t>(st >> 4);
    int16_t dmg = static_cast<int16_t>(st & 15);
    switch (id) {  // Block.getItem / getDamageValue where the item is not the block itself
        case 0: return;
        case 26: id = 355; dmg = 0; break;
        case 55: id = 331; dmg = 0; break;
        case 59: id = 295; dmg = 0; break;
        case 63: case 68: id = 323; dmg = 0; break;
        case 64: id = 324; dmg = 0; break;
        case 71: id = 330; dmg = 0; break;
        case 83: id = 338; dmg = 0; break;
        case 43: id = 44; dmg = static_cast<int16_t>(dmg & 7); break;
        case 125: id = 126; dmg = static_cast<int16_t>(dmg & 7); break;
        case 44: case 126: dmg = static_cast<int16_t>(dmg & 7); break;
        case 17: case 18: case 161: case 162: dmg = static_cast<int16_t>(dmg & 3); break;
        case 62: id = 61; dmg = 0; break;
        case 1: case 3: case 5: case 12: case 19: case 24: case 31: case 35: case 38: case 95: case 97: case 98:
        case 155: case 159: case 160: case 168: case 171: case 175: case 179: break;
        default: dmg = 0; break;
    }
    for (uint8_t i = 0; i < 9; ++i) {
        const ItemStack& it = inv.player_slots[36u + i];
        if (!it.empty() && it.id == id && (it.damage == dmg || item_max_damage(id) > 0)) {
            select_hotbar_slot(i);
            return;
        }
    }
    if (gamemode != 1) return;
    uint8_t slot = inv.selected_hotbar;
    for (uint8_t i = 0; i < 9; ++i) {
        const uint8_t k = static_cast<uint8_t>((inv.selected_hotbar + i) % 9);
        if (inv.player_slots[36u + k].empty()) {
            slot = k;
            break;
        }
    }
    ItemStack it;
    it.id = id;
    it.damage = dmg;
    it.count = 1;
    inv.player_slots[36u + slot] = it;
    select_hotbar_slot(slot);
    p47::SmallBytes wire;
    it.encode_wire_into(wire);
    net_.send_packet(p47::build_creative_slot(static_cast<int16_t>(36 + slot), wire.data(), wire.size()));
}

void GameSession::sync_entity_hud_meta() {
    hud_meta_dirty_ = false;
    std::unordered_map<std::array<uint8_t, 16>, const TabPlayer*, UuidHash> by_uuid;
    by_uuid.reserve(hud_state.tab_players.size());
    for (const TabPlayer& tp : hud_state.tab_players) by_uuid.emplace(tp.uuid, &tp);
    for (auto& [eid, ent] : entities.entities) {
        if (ent.kind != Entity::Kind::PLAYER) continue;
        std::array<uint8_t, 16> key{};
        std::copy(std::begin(ent.uuid), std::end(ent.uuid), key.begin());
        const auto tab = by_uuid.find(key);
        const TabPlayer* tp = tab == by_uuid.end() ? nullptr : tab->second;
        const auto cached = hud_state.uuid_cache.find(key);
        if (tp && !tp->name.empty()) ent.name = tp->name;
        else if (cached != hud_state.uuid_cache.end() && !cached->second.name.empty()) ent.name = cached->second.name;
        ent.spectator = tp && tp->gamemode == 3;
        if (cached != hud_state.uuid_cache.end() && !cached->second.textures.skin.empty()) ent.textures = cached->second.textures;
        uint32_t col = ent.name.empty() ? 0u : hud_state.team_color_for(ent.name);
        if (col == 0u && tp && tp->display_color >= 0) col = mc_color_rgba(tp->display_color);
        if (col == 0u && cached != hud_state.uuid_cache.end() && cached->second.display_color >= 0) col = mc_color_rgba(cached->second.display_color);
        ent.team_rgba = col;
        ent.cached_nametag = ent.name.empty() ? "P#" + std::to_string(eid) : hud_state.formatted_name(ent.name);
        ent.hide_nametag = !hud_state.nametag_visible(ent.name, own_name_);
        ent.below_name.clear();
        ent.score_health = hud_state.health_score(ent.name);
        int32_t score = 0;
        std::string label;
        if (!ent.name.empty() && hud_state.below_name(ent.name, score, label)) ent.below_name = std::to_string(score) + " " + label;
    }
}

void GameSession::send_chat(const std::string& msg) {
    if (!active_ || msg.empty()) return;
    net_.send_packet(p47::build_chat(msg));
    if (const std::string_view pw = password_in_command(msg); !pw.empty()) {
        // Typed by hand once, answered on its own from then on. It never shows up in the log.
        std::printf("[chat ->] %s ***\n", msg.substr(0, msg.find(' ')).c_str());
        if (logins_ && auto_login_) logins_->remember(host_, own_name_, pw);
        login_answer_.clear();
        login_tries_ = 9;
        return;
    }
    std::printf("[chat ->] %s\n", msg.c_str());
}

void GameSession::look_for_login(const std::string& plain) {
    if (!logins_ || !auto_login_ || plain.empty()) return;
    if (login_tries_ > 0 && login_tries_ < 9 && is_wrong_password_line(plain)) {
        login_tries_ = 9;
        add_local_chat("\xC2\xA7" "cThe saved password was refused. Type /login yourself once, it replaces the old one.");
        return;
    }
    // Only right after joining, and never more than twice
    if (login_tries_ >= 2 || !login_answer_.empty() || (spawn_time_ns_ != 0 && last_update_ns_ > spawn_time_ns_ + 90000000000ULL)) return;
    const LoginPrompt p = find_login_prompt(plain);
    if (p.kind == LoginPrompt::NONE) return;
    const std::string* known = logins_->find(host_, own_name_);
    std::string password = known ? *known : std::string();
    if (!known) {
        if (p.kind != LoginPrompt::REGISTER) return;
        password = LoginBook::make_password();
        if (password.empty()) return;
        logins_->remember(host_, own_name_, password);
        add_local_chat("\xC2\xA7" "aRegistering with a new random password. You find it under Main menu > Account.");
    }
    login_answer_ = p.command + " " + password;
    for (int i = 1; i < p.passwords; ++i) login_answer_ += " " + password;
    login_at_ns_ = last_update_ns_ + 900000000ULL;
    ++login_tries_;
}

void GameSession::request_tab_complete(const std::string& text) {
    if (!active_) return;
    net_.send_packet(p47::build_tab_complete(text));
}

void GameSession::interpolated_eye_d(double alpha, double& ex, double& ey, double& ez) const {
    const double t = std::clamp(alpha, 0.0, 1.0);
    ex = physics.prev_pos_x + (physics.pos_x - physics.prev_pos_x) * t;
    ey = physics.prev_pos_y + (physics.pos_y - physics.prev_pos_y) * t + static_cast<double>(physics.eye_height());
    ez = physics.prev_pos_z + (physics.pos_z - physics.prev_pos_z) * t;
}

Vec3 GameSession::interpolated_eye(double alpha) const {
    double ex = 0.0, ey = 0.0, ez = 0.0;
    interpolated_eye_d(alpha, ex, ey, ez);
    return {static_cast<float>(ex), static_cast<float>(ey), static_cast<float>(ez)};
}

void GameSession::predict_block_change(
    ChunkWorld& world, int32_t x, int32_t y, int32_t z, uint16_t new_state) {
    for (auto& e : pending_block_edits_) {
        if (e.x == x && e.y == y && e.z == z) {
            e.pred_state = new_state;
            e.tick = ticks_sent;
            world.set_block_state(x, y, z, new_state);
            return;
        }
    }
    if (pending_block_edits_.size() < 32u) {
        pending_block_edits_.push_back({x, y, z, world.get_block_state(x, y, z), new_state, ticks_sent});
    }
    world.set_block_state(x, y, z, new_state);
}

void GameSession::reconcile_block_packet(int32_t id, const uint8_t* data, size_t size) {
    if (pending_block_edits_.empty()) return;
    auto erase_coord = [&](int32_t wx, int32_t wy, int32_t wz) {
        std::erase_if(pending_block_edits_, [&](const PendingBlockEdit& e) {
            return e.x == wx && e.y == wy && e.z == wz;
        });
    };
    ByteReader r(data, size);
    if (id == p47::kS_BlockChange) {
        int32_t wx = 0, wy = 0, wz = 0;
        if (r.read_position(wx, wy, wz)) {
            erase_coord(wx, wy, wz);
        }
    } else if (id == p47::kS_MultiBlockChange) {
        int32_t cx = 0, cz = 0, count = 0;
        if (!r.read_i32(cx) || !r.read_i32(cz) || !r.read_varint(count) || count < 0 || count > 65536) {
            return;
        }
        for (int32_t i = 0; i < count; ++i) {
            uint8_t horiz = 0, wy = 0;
            int32_t st = 0;
            if (!r.read_u8(horiz) || !r.read_u8(wy) || !r.read_varint(st)) break;
            const int32_t wx = (cx << 4) + ((horiz >> 4) & 0xF);
            const int32_t wz = (cz << 4) + (horiz & 0xF);
            erase_coord(wx, static_cast<int32_t>(wy), wz);
        }
    }
}

void GameSession::abort_digging() {
    if (!is_digging) return;
    if (active_ && net_.is_play()) {
        net_.send_packet(p47::build_player_digging(1, dig_x, dig_y, dig_z, 0));
    }
    is_digging = false;
    dig_progress = 0.0f;
}

void GameSession::release_use_item(bool send_packet) {
    if (active_use_kind == ItemUseKind::NONE) return;
    if (send_packet && active_ && net_.is_play() &&
        (active_use_kind == ItemUseKind::BOW ||
         active_use_kind == ItemUseKind::FOOD ||
         active_use_kind == ItemUseKind::GOLDEN_APPLE ||
         active_use_kind == ItemUseKind::DRINK ||
         active_use_kind == ItemUseKind::SWORD_BLOCK)) {
        if (active_use_kind == ItemUseKind::BOW && item_use_ticks >= 3 &&
            gamemode != 1 && !inv.held_item().has_infinity_enchant) {
            for (int off = 0; off < 36; ++off) {
                const size_t idx = static_cast<size_t>((off < 9) ? (36 + off) : (9 + (off - 9)));
                ItemStack& st = inv.player_slots[idx];
                if (!st.empty() && st.id == 262) {
                    if (st.count <= 1) st.clear();
                    else st.count = static_cast<int8_t>(st.count - 1);
                    break;
                }
            }
        }
        net_.send_packet(p47::build_player_digging(5, 0, 0, 0, 0));
    }
    active_use_kind = ItemUseKind::NONE;
    active_use_item_id = -1;
    item_use_ticks = 0;
    item_use_max_ticks = 0;
}

bool GameSession::start_digging_block(const RaycastResult& hit, ChunkWorld& world, bool auto_tool) {
    const uint16_t bid = world.get_block_state(hit.bx, hit.by, hit.bz) >> 4;
    if (bid == 0) return false;
    if (is_digging && hit.bx == dig_x && hit.by == dig_y && hit.bz == dig_z) {
        return true;
    }
    abort_digging();
    if (auto_tool && gamemode != 1) {
        const uint8_t target_slot = autotool_.on_dig_block(
            bid, inv, physics.on_ground, physics.in_water,
            haste_amp, mining_fatigue_amp);
        if (target_slot != inv.selected_hotbar) {
            select_hotbar_slot_impl(target_slot);
        }
    }
    net_.send_packet_pair(
        p47::build_animation(),
        p47::build_player_digging(0, hit.bx, hit.by, hit.bz, hit.face));
    ++swings_sent;
    ++block_digs_sent;

    if (gamemode == 1) {
        cue_state = world.get_block_state(hit.bx, hit.by, hit.bz);
        cue_is_break = true; cue_x = hit.bx; cue_y = hit.by; cue_z = hit.bz;
        pending_block_cue = true;
        pending_block_id_ = bid;
        is_digging = false;
        dig_delay_ticks = 5;
        predict_block_change(world, hit.bx, hit.by, hit.bz, 0u);
        return true;
    }
    const float dmg = block_break_damage_per_tick(
        bid, inv.held_item(), physics.on_ground, physics.in_water,
        haste_amp, mining_fatigue_amp);
    if (dmg >= 1.0f) {
        cue_state = world.get_block_state(hit.bx, hit.by, hit.bz);
        cue_is_break = true; cue_x = hit.bx; cue_y = hit.by; cue_z = hit.bz;
        pending_block_cue = true;
        pending_block_id_ = bid;
        is_digging = false;
        dig_delay_ticks = 0;
        predict_block_change(world, hit.bx, hit.by, hit.bz, 0u);
        return true;
    }
    is_digging = true;
    dig_x = hit.bx;
    dig_y = hit.by;
    dig_z = hit.bz;
    dig_face = hit.face;
    dig_progress = 0.0f;
    return true;
}

void GameSession::select_hotbar_slot_impl(uint8_t slot) {
    if (slot >= 9 || slot == inv.selected_hotbar) return;
    abort_digging();
    release_use_item(false);
    inv.selected_hotbar = slot;
    if (active_ && net_.is_play()) {
        net_.send_packet(p47::build_held_item_change(static_cast<int16_t>(slot)));
    }
}

void GameSession::restore_autotool_slot() {
    const int8_t prev = autotool_.take_restore_slot();
    if (prev >= 0 && prev < 9) {
        select_hotbar_slot_impl(static_cast<uint8_t>(prev));
    }
}

void GameSession::select_hotbar_slot(uint8_t slot) {
    if (slot >= 9) return;
    autotool_.reset();
    select_hotbar_slot_impl(slot);
}

void GameSession::use_held_item() {
    if (!active_ || !net_.is_play()) return;
    p47::SmallBytes held_wire;
    inv.held_item().encode_wire_into(held_wire);
    net_.send_packet(p47::build_block_placement(
        -1, -1, -1, -1, held_wire.data(), held_wire.size(), 0, 0, 0));
}

void GameSession::drop_held_item(bool whole_stack) {
    if (!active_ || !net_.is_play()) return;
    net_.send_packet(p47::build_player_digging(whole_stack ? 3 : 4, 0, 0, 0, 0));
    ItemStack& held = inv.player_slots[36u + inv.selected_hotbar];
    if (!held.empty()) {
        if (whole_stack || held.count <= 1) held.clear();
        else held.count = static_cast<int8_t>(held.count - 1);
    }
}

void GameSession::open_player_inventory() {
    if (inv.any_window_open()) return;
    abort_digging();
    restore_autotool_slot();
    if (active_ && net_.is_play()) {
        net_.send_packet(p47::build_client_status(2));
    }
    inv.open_player_inventory();
}

void GameSession::close_active_inventory() {
    if (!inv.any_window_open()) return;
    const uint8_t wid = inv.close_active_window();
    if (active_ && net_.is_play()) {
        net_.send_packet(p47::build_close_window(wid));
    }
}

void GameSession::click_inventory_slot(int16_t slot, int8_t button, int8_t mode) {
    InventoryClickWire w{};
    if (!inv.click_slot(slot, button, mode, w)) return;
    if (active_ && net_.is_play()) {
        net_.send_packet(p47::build_click_window(
            w.window_id, w.slot, w.button, w.action_num, w.mode,
            w.clicked_slot_wire.data(), w.clicked_slot_wire.size()));
        ++window_click_sent;
    }
}

void GameSession::set_chest_open(int32_t x, int32_t y, int32_t z, bool open) {
    for (ChestLid& l : chest_lids) {
        if (l.x == x && l.y == y && l.z == z) {
            l.open = open;
            l.follows = false;
            return;
        }
    }
    if (open && chest_lids.size() < 64u) chest_lids.push_back({x, y, z, true});
}

void GameSession::tick_chest_lids(ChunkWorld& world) {
    // The server only names one half of a double chest, the other half moves along
    for (size_t i = 0, n = chest_lids.size(); i < n; ++i) {
        const ChestLid l = chest_lids[i];
        const int id = world.get_block_state(l.x, l.y, l.z) >> 4;
        if (l.follows || (id != 54 && id != 146)) continue;
        for (const auto& [dx, dz] : {std::pair{1, 0}, std::pair{-1, 0}, std::pair{0, 1}, std::pair{0, -1}}) {
            const int32_t x = l.x + dx, y = l.y, z = l.z + dz;
            if ((world.get_block_state(x, y, z) >> 4) != id) continue;
            const auto other = std::find_if(chest_lids.begin(), chest_lids.end(), [&](const ChestLid& o) { return o.x == x && o.y == y && o.z == z; });
            if (other == chest_lids.end()) {
                if (l.open) chest_lids.push_back({x, y, z, true, true, l.angle, l.prev});
            } else if (other->follows) {
                other->open = l.open;
            }
        }
    }
    std::erase_if(chest_lids, [&](ChestLid& l) {
        const uint16_t st = world.get_block_state(l.x, l.y, l.z);
        const int id = st >> 4;
        if (id != 54 && id != 130 && id != 146) return true;
        l.prev = l.angle;
        l.angle = std::clamp(l.angle + (l.open ? 0.1f : -0.1f), 0.0f, 1.0f);
        const bool shut = !l.open && l.angle <= 0.0f && l.prev <= 0.0f;
        const uint16_t want = static_cast<uint16_t>(shut ? st & ~kChestOpen : st | kChestOpen);
        if (want != st) world.set_block_state(l.x, l.y, l.z, want);
        return shut;
    });
}

void GameSession::tick_dials() {
    constexpr double kTau = 6.283185307179586;
    auto spring = [](double want, double& angle, double& speed) {
        const double d = std::clamp(std::remainder(want - angle, kTau), -1.0, 1.0);
        speed = (speed + d * 0.1) * 0.8;
        angle += speed;
    };
    auto frame = [](double turns, int count) {
        const int i = static_cast<int>(std::floor((turns - std::floor(turns)) * count)) % count;
        return i < 0 ? i + count : i;
    };
    // TextureCompass and TextureClock. Outside the overworld both spin without aim.
    const bool overworld = dimension == 0;
    const double spin = static_cast<double>((ticks_sent * 2654435761ull >> 8) & 0xFFFFu) / 65536.0;
    double want = spin * kTau;
    if (overworld) {
        want = std::atan2(static_cast<double>(compass_z) - physics.pos_z, static_cast<double>(compass_x) - physics.pos_x) -
               (static_cast<double>(physics.yaw) - 90.0) * (kTau / 360.0);
    }
    spring(want, compass_angle_, compass_speed_);
    compass_frame = frame(compass_angle_ / kTau, 32);

    double day = std::fmod(std::fabs(static_cast<double>(world_time)), 24000.0) / 24000.0 - 0.25;
    if (day < 0.0) day += 1.0;
    day += ((1.0 - (std::cos(day * kTau * 0.5) + 1.0) * 0.5) - day) / 3.0;
    spring((overworld ? day : spin) * kTau, clock_angle_, clock_speed_);
    clock_frame = frame(clock_angle_ / kTau, 64);
}

void GameSession::queue_left_click(uint64_t now_ns_val) {
    combat.record_lmb(now_ns_val);
    if (pending_lmb_clicks_.size() < 4u) {
        pending_lmb_clicks_.push_back({now_ns_val, tick_alpha()});
    }
}

void GameSession::queue_right_click(uint64_t now_ns_val) {
    combat.record_rmb(now_ns_val);
    if (pending_rmb_clicks_ < 4) ++pending_rmb_clicks_;
}

void GameSession::queue_left_release() {
    pending_lmb_release_ = true;
}

void GameSession::queue_right_release() {
    pending_rmb_release_ = true;
}

void GameSession::clear_pending_clicks() {
    pending_lmb_clicks_.clear();
    pending_rmb_clicks_ = 0;
    pending_lmb_release_ = true;
    pending_rmb_release_ = true;
}

RaycastResult GameSession::perform_left_click(
    uint64_t now_ns_val, const Config& cfg, ChunkWorld& world,
    bool record_cps, double override_alpha) {
    return perform_left_click_impl(
        now_ns_val, cfg, world, record_cps, override_alpha,
        override_alpha, false, false);
}

RaycastResult GameSession::perform_left_click_impl(
    uint64_t now_ns_val, const Config& cfg, ChunkWorld& world,
    bool record_cps, double override_alpha,
    double snap_alpha, bool has_snap, bool defer_abort_dig) {
    if (record_cps) combat.record_lmb(now_ns_val);
    if (!active_ || !has_spawned || !net_.is_play()) return {};
    if (!combat.can_left_click(cfg.hit_delay_fix)) return {};
    if (is_using_item()) return {};

    const double alpha = (override_alpha >= 0.0) ? override_alpha : tick_alpha();
    double ex = 0.0, ey = 0.0, ez = 0.0;
    interpolated_eye_d(alpha, ex, ey, ez);
    const double reach_b = block_reach();
    const double reach_e = entity_reach();
    const RaycastResult primary = raycast_combat_d(
        ex, ey, ez, physics.yaw, physics.pitch, reach_b, reach_e, entity_id, world, entities, alpha);
    RaycastResult hit = primary;

    // Server-visible-only click-time & rotation reconciliation (strict <=3.0 reach)
    if (hit.kind != RaycastResult::Kind::ENTITY && has_snap) {
        const double ca = std::clamp(snap_alpha, 0.0, 1.0);
        double sex = 0.0, sey = 0.0, sez = 0.0;
        interpolated_eye_d(ca, sex, sey, sez);
        if (ca < 0.999) {
            const RaycastResult r_alpha = raycast_combat_d(
                sex, sey, sez, physics.yaw, physics.pitch, reach_b, reach_e, entity_id, world, entities, ca);
            if (r_alpha.kind == RaycastResult::Kind::ENTITY) hit = r_alpha;
        }
        if (hit.kind != RaycastResult::Kind::ENTITY &&
            physics.last_reported_yaw() != physics.yaw) {
            const RaycastResult r_srv = raycast_combat_d(
                ex, ey, ez, physics.last_reported_yaw(), physics.pitch,
                reach_b, reach_e, entity_id, world, entities, alpha);
            if (r_srv.kind == RaycastResult::Kind::ENTITY) {
                hit = r_srv;
            } else if (ca < 0.999) {
                const RaycastResult r_srv_snap = raycast_combat_d(
                    sex, sey, sez, physics.last_reported_yaw(), physics.pitch,
                    reach_b, reach_e, entity_id, world, entities, ca);
                if (r_srv_snap.kind == RaycastResult::Kind::ENTITY) hit = r_srv_snap;
            }
        }
    }

    if (hit.kind == RaycastResult::Kind::ENTITY) {
        restore_autotool_slot();
        // Vanilla 1.8.9 order: ALWAYS emit C0A Animation BEFORE C02 UseEntity, flushed atomically
        net_.send_packet_pair(
            p47::build_animation(),
            p47::build_use_entity_attack(hit.entity_id));
        ++swings_sent;
        ++attacks_sent;
        if (const Entity* te = entities.find(hit.entity_id); te && te->hurt_ticks == 0) {
            const float hx = hit.hit_wx - static_cast<float>(ex), hy = hit.hit_wy - static_cast<float>(ey), hz = hit.hit_wz - static_cast<float>(ez);
            last_reach = std::sqrt(hx * hx + hy * hy + hz * hz);
            combo = (hit.entity_id == last_hit_entity && now_ns_val - last_hit_ns < 2000000000ULL) ? combo + 1 : 1;
            last_hit_entity = hit.entity_id;
            last_hit_ns = now_ns_val;
        }
        if (!defer_abort_dig && is_digging) {
            abort_digging();
        }
        if (Entity* te = entities.find_mut(hit.entity_id); te && te->hurt_ticks == 0) {
            te->hurt_ticks = 10;
        }
        const bool is_crit = (!physics.on_ground && physics.motion_y < 0.0);
        if (is_crit) pending_crit_cue = true;
        else pending_hit_cue = true;
        physics.on_attack_hit(inv.held_item().has_knockback_enchant);
    } else if (primary.kind == RaycastResult::Kind::BLOCK) {
        start_digging_block(primary, world, cfg.auto_tool);
        hit = primary;
    } else {
        net_.send_packet(p47::build_animation());
        ++swings_sent;
        if (gamemode != 1) combat.on_miss(cfg.hit_delay_fix);
        if (!defer_abort_dig && is_digging) {
            abort_digging();
        }
        if (!defer_abort_dig) {
            restore_autotool_slot();
        }
        hit = primary;
    }
    return hit;
}

RaycastResult GameSession::perform_right_click(
    uint64_t now_ns_val, ChunkWorld& world,
    bool record_cps, double override_alpha) {
    if (record_cps) combat.record_rmb(now_ns_val);
    if (!active_ || !has_spawned || !net_.is_play()) return {};
    if (!is_digging && autotool_.active()) {
        restore_autotool_slot();
    }

    const double alpha = (override_alpha >= 0.0) ? override_alpha : tick_alpha();
    double ex = 0.0, ey = 0.0, ez = 0.0;
    interpolated_eye_d(alpha, ex, ey, ez);
    const double reach_b = block_reach();
    const double reach_e = entity_reach();
    const RaycastResult hit = raycast_combat_d(
        ex, ey, ez, physics.yaw, physics.pitch, reach_b, reach_e, entity_id, world, entities, alpha);

    if (hit.kind == RaycastResult::Kind::ENTITY) {
        const Entity* ent = entities.find(hit.entity_id);
        if (ent) {
            const Vec3 ep = ent->interpolated_pos(alpha);
            net_.send_packet_pair(
                p47::build_use_entity_interact_at(
                    hit.entity_id, hit.hit_wx - ep.x, hit.hit_wy - ep.y, hit.hit_wz - ep.z),
                p47::build_use_entity_interact(hit.entity_id));
        } else {
            net_.send_packet(p47::build_use_entity_interact(hit.entity_id));
        }
        right_click_delay_ticks = 4;
        // Minecraft.rightClickMouse: only entities that react to the click swallow it (villagers, horses, minecarts, boats,
        // frames). With anybody else in front the held item is used, so a compass opens its menu in a crowd.
        if (!ent || (ent->kind == Entity::Kind::MOB && (ent->mob_type == 120 || ent->mob_type == 100)) ||
            ent->kind == Entity::Kind::ARMOR_STAND || ent->kind == Entity::Kind::OTHER) {
            return hit;
        }
    }

    const ItemStack& held = inv.held_item();
    const ItemUseKind uk = held.empty() ? ItemUseKind::NONE : item_use_kind(held.id, held.damage);
    const uint16_t bid = (hit.kind == RaycastResult::Kind::BLOCK)
        ? (world.get_block_state(hit.bx, hit.by, hit.bz) >> 4)
        : 0;

    if (hit.kind == RaycastResult::Kind::BLOCK) {
        const bool open_or_toggle = (!physics.is_sneaking || held.empty()) && is_interactive_block(bid);
        const bool is_block_item = !held.empty() && held.id >= 1 && held.id < 256;
        const bool placeable = is_block_item || (!held.empty() && uk == ItemUseKind::PLACEABLE_ITEM);
        if (open_or_toggle) {
            p47::SmallBytes hw;
            held.encode_wire_into(hw);
            const int8_t cx = static_cast<int8_t>(std::clamp(static_cast<int>(hit.hit_cx * 16.0f), 0, 16));
            const int8_t cy = static_cast<int8_t>(std::clamp(static_cast<int>(hit.hit_cy * 16.0f), 0, 16));
            const int8_t cz = static_cast<int8_t>(std::clamp(static_cast<int>(hit.hit_cz * 16.0f), 0, 16));
            net_.send_packet_pair(
                p47::build_block_placement(
                    hit.bx, hit.by, hit.bz, hit.face, hw.data(), hw.size(), cx, cy, cz),
                p47::build_animation());
            ++swings_sent;
            right_click_delay_ticks = 4;
            return hit;
        }
        if (placeable) {
            int tx = hit.bx, ty = hit.by, tz = hit.bz;
            uint16_t placed_state = 0;
            bool allow_double_slab = false;
            if (is_block_item) {
                if (held.id == 44 || held.id == 126 || held.id == 182) {
                    const uint16_t cur_st = world.get_block_state(hit.bx, hit.by, hit.bz);
                    const uint16_t cur_id = cur_st >> 4;
                    const uint16_t cur_meta = cur_st & 0xFu;
                    const bool is_top = (cur_meta & 8u) != 0u;
                    if (cur_id == static_cast<uint16_t>(held.id) &&
                        (cur_meta & 7u) == static_cast<uint16_t>(held.damage & 7) &&
                        ((hit.face == 1 && !is_top) || (hit.face == 0 && is_top))) {
                        const uint16_t dbl_id = (held.id == 44) ? 43u : (held.id == 126 ? 125u : 181u);
                        placed_state = static_cast<uint16_t>((dbl_id << 4) | (cur_meta & 7u));
                        const AABB full_cube{static_cast<double>(tx), static_cast<double>(ty), static_cast<double>(tz),
                                             static_cast<double>(tx + 1), static_cast<double>(ty + 1), static_cast<double>(tz + 1)};
                        if (full_cube.intersects(physics.bounding_box())) {
                            return hit;
                        }
                        allow_double_slab = true;
                    }
                }
                if (!allow_double_slab) {
                    compute_placement_target(hit, world, tx, ty, tz);
                    placed_state = predicted_placed_state(held.id, held.damage, hit.face, hit.hit_cy, physics.yaw);
                    if (!can_place_solid_block_at(tx, ty, tz, placed_state, world, physics.bounding_box(), entities)) {
                        return hit;
                    }
                }
            }
            p47::SmallBytes hw;
            held.encode_wire_into(hw);
            const int8_t cx = static_cast<int8_t>(std::clamp(static_cast<int>(hit.hit_cx * 16.0f), 0, 16));
            const int8_t cy = static_cast<int8_t>(std::clamp(static_cast<int>(hit.hit_cy * 16.0f), 0, 16));
            const int8_t cz = static_cast<int8_t>(std::clamp(static_cast<int>(hit.hit_cz * 16.0f), 0, 16));
            net_.send_packet_pair(
                p47::build_block_placement(
                    hit.bx, hit.by, hit.bz, hit.face, hw.data(), hw.size(), cx, cy, cz),
                p47::build_animation());
            ++swings_sent;
            ++block_places_sent;
            right_click_delay_ticks = 4;
            cue_is_break = false;
            pending_block_cue = true;
            pending_block_id_ = static_cast<uint16_t>(held.id > 0 ? held.id : 0);
            if (is_block_item) {
                const bool complex_multi = (held.id == 26 || held.id == 64 || held.id == 71 ||
                                            (held.id >= 193 && held.id <= 197));
                if (!complex_multi) {
                    predict_block_change(world, tx, ty, tz, placed_state);
                }
                if (gamemode != 1) {
                    ItemStack& slot_ref = inv.player_slots[36u + inv.selected_hotbar];
                    if (slot_ref.count <= 1) slot_ref.clear();
                    else slot_ref.count = static_cast<int8_t>(slot_ref.count - 1);
                }
            }
            return hit;
        }
        if (held.id == 385 || held.id == 383) {
            // Fire charges and spawn eggs end the click at the block. Using the item as well would throw a second fireball.
            p47::SmallBytes hw;
            held.encode_wire_into(hw);
            net_.send_packet_pair(
                p47::build_block_placement(
                    hit.bx, hit.by, hit.bz, hit.face, hw.data(), hw.size(),
                    static_cast<int8_t>(std::clamp(static_cast<int>(hit.hit_cx * 16.0f), 0, 16)),
                    static_cast<int8_t>(std::clamp(static_cast<int>(hit.hit_cy * 16.0f), 0, 16)),
                    static_cast<int8_t>(std::clamp(static_cast<int>(hit.hit_cz * 16.0f), 0, 16))),
                p47::build_animation());
            ++swings_sent;
            right_click_delay_ticks = 4;
            return hit;
        }
        // Vanilla reports every right-clicked block, then goes on to use the held item. Signs, NPC skulls and
        // server-side menus depend on it.
        p47::SmallBytes hw;
        held.encode_wire_into(hw);
        net_.send_packet(p47::build_block_placement(
            hit.bx, hit.by, hit.bz, hit.face, hw.data(), hw.size(),
            static_cast<int8_t>(std::clamp(static_cast<int>(hit.hit_cx * 16.0f), 0, 16)),
            static_cast<int8_t>(std::clamp(static_cast<int>(hit.hit_cy * 16.0f), 0, 16)),
            static_cast<int8_t>(std::clamp(static_cast<int>(hit.hit_cz * 16.0f), 0, 16))));
        right_click_delay_ticks = 4;
    }

    if (held.empty()) return hit;

    auto start_use = [&](ItemUseKind kind, int max_ticks) {
        use_held_item();
        active_use_kind = kind;
        active_use_item_id = held.id;
        item_use_ticks = 0;
        item_use_max_ticks = max_ticks;
    };

    if (uk == ItemUseKind::BOW) {
        if (gamemode == 1 || inv.has_item(262)) {
            start_use(ItemUseKind::BOW, 72000);
        }
    } else if (uk == ItemUseKind::GOLDEN_APPLE) {
        start_use(ItemUseKind::GOLDEN_APPLE, 32);
    } else if (uk == ItemUseKind::FOOD) {
        if (food < 20 || gamemode == 1) {
            start_use(ItemUseKind::FOOD, 32);
        }
    } else if (uk == ItemUseKind::DRINK) {
        start_use(ItemUseKind::DRINK, 32);
    } else if (uk == ItemUseKind::SWORD_BLOCK) {
        start_use(ItemUseKind::SWORD_BLOCK, 72000);
    } else if (uk == ItemUseKind::BUCKET) {
        use_held_item();
        right_click_delay_ticks = 4;
        const Vec3 dir = normalize(mc_look_vector(physics.yaw, physics.pitch));
        const double reach = block_reach();
        RaycastResult bhit{};
        if (held.id == 325) {
            if (raycast_world_block_d(ex, ey, ez, dir.x, dir.y, dir.z, reach, world, bhit, true)) {
                const uint16_t st = world.get_block_state(bhit.bx, bhit.by, bhit.bz);
                const uint16_t lbid = st >> 4;
                if ((lbid == 8 || lbid == 9 || lbid == 10 || lbid == 11) && (st & 0xFu) == 0u) {
                    predict_block_change(world, bhit.bx, bhit.by, bhit.bz, 0u);
                    if (gamemode != 1) {
                        ItemStack& slot_ref = inv.player_slots[36u + inv.selected_hotbar];
                        if (slot_ref.count == 1) {
                            slot_ref.clear();
                            slot_ref.id = (lbid == 10 || lbid == 11) ? 327 : 326;
                            slot_ref.count = 1;
                        }
                    }
                }
            }
        } else if (held.id == 326 || held.id == 327) {
            if (raycast_world_block_d(ex, ey, ez, dir.x, dir.y, dir.z, reach, world, bhit, false)) {
                int tx = bhit.bx, ty = bhit.by, tz = bhit.bz;
                compute_placement_target(bhit, world, tx, ty, tz);
                if (ty >= 0 && ty < 256 && is_replaceable_block(world.get_block_state(tx, ty, tz))) {
                    predict_block_change(world, tx, ty, tz, (held.id == 326) ? (8u << 4) : (10u << 4));
                    if (gamemode != 1) {
                        ItemStack& slot_ref = inv.player_slots[36u + inv.selected_hotbar];
                        slot_ref.clear();
                        slot_ref.id = 325;
                        slot_ref.count = 1;
                    }
                }
            }
        }
    } else if (uk == ItemUseKind::THROWABLE) {
        use_held_item();
        right_click_delay_ticks = 4;
        if (held.id != 346 && gamemode != 1) {
            ItemStack& slot_ref = inv.player_slots[36u + inv.selected_hotbar];
            if (slot_ref.count <= 1) slot_ref.clear();
            else slot_ref.count = static_cast<int8_t>(slot_ref.count - 1);
        }
    } else {
        use_held_item();
        right_click_delay_ticks = 4;
    }
    return hit;
}

void GameSession::handle_packet(int32_t pkt_id, const uint8_t* payload, size_t payload_len, const Config& cfg) {
    ByteReader r(payload, payload_len);
    switch (pkt_id) {
        case p47::kS_JoinGame: {
            int32_t eid = 0;
            uint8_t gm = 0, diff = 0, max_p = 0;
            int8_t dim = 0;
            std::string lvl;
            bool rdi = false;
            if (!r.read_i32(eid) || !r.read_u8(gm) || !r.read_i8(dim) ||
                !r.read_u8(diff) || !r.read_u8(max_p) || !r.read_string(lvl) || !r.read_bool(rdi)) {
                return;
            }
            entity_id = eid;
            entities.self_id = eid;
            entities.self_entity = Entity{};
            entities.self_entity.id = eid;
            gamemode = static_cast<uint8_t>(gm & 0x07u);
            dimension = dim;
            has_joined = true;
            has_spawned = false;
            ++join_count;
            reset_world_state();
            hud_state.on_respawn();
            maps.clear();
            net_.send_packet_pair(
                p47::build_custom_payload_brand("vanilla"),
                p47::build_client_settings("en_US", static_cast<int8_t>(std::clamp(cfg.render_distance, 2, 16)), 0, true, 0x7Fu));
            net_.flush_tx_batch_now();
            if (on_world_reset_) on_world_reset_();
            std::printf("[play] JoinGame entity=%d gm=%u dim=%d level=%s\n",
                        entity_id, static_cast<unsigned>(gamemode), static_cast<int>(dimension), lvl.c_str());
            break;
        }
        case p47::kS_Respawn: {
            int32_t dim = 0;
            uint8_t diff = 0, gm = 0;
            std::string lvl;
            if (!r.read_i32(dim) || !r.read_u8(diff) || !r.read_u8(gm) || !r.read_string(lvl)) {
                return;
            }
            dimension = static_cast<int8_t>(dim);
            gamemode = static_cast<uint8_t>(gm & 0x07u);
            has_spawned = false;
            entities.self_entity = Entity{};
            entities.self_entity.id = entity_id;
            ++respawn_count;
            reset_world_state();
            hud_state.on_respawn();
            health = 20.0f;
            death_message.clear();
            if (on_world_reset_) on_world_reset_();
            std::printf("[play] Respawn dim=%d gm=%u level=%s\n", dim, static_cast<unsigned>(gm), lvl.c_str());
            break;
        }
        case p47::kS_PlayerPosLook: {
            double x = 0, y = 0, z = 0;
            float ryaw = 0, rpitch = 0;
            uint8_t flags = 0;
            if (!r.read_f64(x) || !r.read_f64(y) || !r.read_f64(z) ||
                !r.read_f32(ryaw) || !r.read_f32(rpitch) || !r.read_u8(flags)) {
                return;
            }
            const bool already_moving = (has_spawned && ticks_sent > 5);
            physics.apply_pos_look(x, y, z, ryaw, rpitch, flags);
            net_.send_packet(p47::build_pos_look(
                physics.pos_x, physics.pos_y, physics.pos_z, physics.yaw, physics.pitch, false));
            net_.flush_tx_batch_now();
            has_spawned = true;
            ++poslook_count;
            if (already_moving) {
                ++setback_count;
                std::printf("[play] S08 setback/tp #%llu -> (%.2f, %.2f, %.2f)\n",
                            static_cast<unsigned long long>(setback_count),
                            physics.pos_x, physics.pos_y, physics.pos_z);
            } else if (poslook_count <= 3) {
                std::printf("[play] PosLook #%llu -> (%.2f, %.2f, %.2f) yaw=%.1f pitch=%.1f\n",
                            static_cast<unsigned long long>(poslook_count),
                            physics.pos_x, physics.pos_y, physics.pos_z, physics.yaw, physics.pitch);
            }
            break;
        }
        case p47::kS_HeldItemSlot: {
            int8_t slot = 0;
            if (r.read_i8(slot)) {
                autotool_.reset();
                abort_digging();
                release_use_item(false);
                inv.on_held_item_slot(slot);
            }
            break;
        }
        case p47::kS_OpenWindow: {
            uint8_t wid = 0, slot_cnt = 0;
            std::string type, title_json;
            if (!r.read_u8(wid) || !r.read_string(type) ||
                !r.read_string(title_json) || !r.read_u8(slot_cnt)) {
                return;
            }
            if (type == "EntityHorse") {
                int32_t horse_eid = 0;
                r.read_i32(horse_eid);
            }
            abort_digging();
            restore_autotool_slot();
            release_use_item(false);
            inv.on_open_window(wid, type, title_json, slot_cnt);
            ++open_window_count;
            std::printf("[inv] OpenWindow id=%u type=%s slots=%u title=\"%s\"\n",
                        static_cast<unsigned>(wid), type.c_str(),
                        static_cast<unsigned>(slot_cnt), inv.container_title.c_str());
            break;
        }
        case p47::kS_CloseWindow: {
            uint8_t wid = 0;
            if (r.read_u8(wid)) {
                inv.on_close_window(wid);
                ++close_window_count;
            }
            break;
        }
        case p47::kS_SetSlot: {
            int8_t wid = 0;
            int16_t slot = 0;
            ItemStack item;
            if (r.read_i8(wid) && r.read_i16(slot) && ItemStack::read_wire(r, item)) {
                inv.on_set_slot(wid, slot, item);
                ++set_slot_count;
                if (is_using_item() && (wid == 0 || wid == -2)) {
                    const ItemStack& held = inv.held_item();
                    if (held.empty() || held.id != active_use_item_id) {
                        release_use_item(false);
                    }
                }
            }
            break;
        }
        case p47::kS_WindowItems: {
            uint8_t wid = 0;
            int16_t cnt = 0;
            if (!r.read_u8(wid) || !r.read_i16(cnt) || cnt < 0 || cnt > 512) return;
            std::vector<ItemStack> items(static_cast<size_t>(cnt));
            for (int16_t i = 0; i < cnt; ++i) {
                if (!ItemStack::read_wire(r, items[static_cast<size_t>(i)])) return;
            }
            inv.on_window_items(wid, items);
            ++window_items_count;
            break;
        }
        case p47::kS_EntityVelocity: {
            int32_t eid = 0;
            int16_t vx = 0, vy = 0, vz = 0;
            if (r.read_varint(eid) && eid == entity_id &&
                r.read_i16(vx) && r.read_i16(vy) && r.read_i16(vz)) {
                physics.apply_velocity(vx, vy, vz);
                if (std::abs(vx) + std::abs(vz) > 400) {
                    knock_x = static_cast<float>(vx);
                    knock_z = static_cast<float>(vz);
                    knock_ns = now_ns();
                }
            } else if (eid != entity_id) {
                entities.handle_packet(pkt_id, payload, payload_len);
            }
            break;
        }
        case p47::kS_Explosion: {
            float ex = 0, ey = 0, ez = 0, rad = 0;
            int32_t cnt = 0;
            if (!r.read_f32(ex) || !r.read_f32(ey) || !r.read_f32(ez) ||
                !r.read_f32(rad) || !r.read_i32(cnt) || cnt < 0 || cnt > 100000) {
                return;
            }
            if (r.remaining() < static_cast<size_t>(cnt) * 3u) return;
            // A few of the blocks it takes, spread over the crater, fly off in pieces
            for (int32_t i = 0, every = std::max(1, cnt / 10); i < cnt; ++i) {
                int8_t ox = 0, oy = 0, oz = 0;
                r.read_i8(ox);
                r.read_i8(oy);
                r.read_i8(oz);
                if (i % every != 0 || !world_seen_ || pending_effects.size() >= 64u) continue;
                const int32_t bx = static_cast<int32_t>(std::floor(ex)) + ox, by = static_cast<int32_t>(std::floor(ey)) + oy, bz = static_cast<int32_t>(std::floor(ez)) + oz;
                if (const uint16_t st = world_seen_->get_block_state(bx, by, bz)) pending_effects.push_back({-2, bx, by, bz, st, false});
            }
            // Explosion.doExplosionB: the client makes the noise and the smoke itself
            WorldParticles boom;
            boom.id = rad >= 2.0f ? 2 : 1;
            boom.far = true;
            boom.x = ex;
            boom.y = ey;
            boom.z = ez;
            if (pending_particles.size() < 256u) {
                pending_particles.push_back(boom);
                boom.id = 0;
                boom.count = std::min(60, 10 + cnt);
                boom.ox = boom.oy = boom.oz = std::min(rad, 6.0f) * 0.35f;
                boom.speed = 0.06f;
                pending_particles.push_back(boom);
            }
            if (pending_server_sounds_.size() < 12u) pending_server_sounds_.push_back({SoundCue::Explode, 1.0f, 0.7f, true, ex, ey, ez});
            float mx = 0, my = 0, mz = 0;
            if (r.read_f32(mx) && r.read_f32(my) && r.read_f32(mz)) {
                physics.apply_explosion_motion(mx, my, mz);
                if (std::fabs(mx) + std::fabs(mz) > 0.05f) {
                    knock_x = mx;
                    knock_z = mz;
                    knock_ns = now_ns();
                }
            }
            break;
        }
        case p47::kS_SoundEffect: {
            std::string sname;
            int32_t sx = 0, sy = 0, sz = 0;
            float vol = 1.0f;
            uint8_t pitch = 63u;
            if (r.read_string(sname) && r.read_i32(sx) && r.read_i32(sy) && r.read_i32(sz) &&
                r.read_f32(vol) && r.read_u8(pitch)) {
                SoundCue cue{};
                if (pending_server_sounds_.size() < 12u && map_mc189_sound_name(sname, cue)) {
                    const float pitch_f = std::clamp(static_cast<float>(pitch) / 63.0f, 0.5f, 2.0f);
                    const bool is_global = (sx == 0 && sy == 0 && sz == 0) || (vol >= 2.0f);
                    if (is_global) {
                        pending_server_sounds_.push_back({cue, std::clamp(vol, 0.25f, 1.0f), pitch_f});
                    } else {
                        const double dx = static_cast<double>(sx) / 8.0 - physics.pos_x;
                        const double dy = static_cast<double>(sy) / 8.0 - physics.pos_y;
                        const double dz = static_cast<double>(sz) / 8.0 - physics.pos_z;
                        const double d = std::sqrt(dx * dx + dy * dy + dz * dz);
                        const double max_d = 16.0 * std::max(1.0, static_cast<double>(vol));
                        if (d <= max_d) {
                            const float att = static_cast<float>(std::clamp(1.0 - d / max_d, 0.15, 1.0));
                            pending_server_sounds_.push_back({
                                cue, std::clamp(vol, 0.2f, 1.2f) * att, pitch_f, true,
                                static_cast<float>(sx) / 8.0f, static_cast<float>(sy) / 8.0f, static_cast<float>(sz) / 8.0f
                            });
                        }
                    }
                }
            }
            break;
        }
        case p47::kS_SpawnPosition: {
            int32_t x = 0, y = 0, z = 0;
            if (r.read_position(x, y, z)) {
                compass_x = x;
                compass_z = z;
            }
            break;
        }
        case p47::kS_UpdateTime: {
            int64_t age = 0, tod = 0;
            if (r.read_i64(age) && r.read_i64(tod)) {
                world_age = age;
                world_time = (tod < 0) ? -tod : tod;
                has_world_time = true;
            }
            break;
        }
        case p47::kS_ChangeGameState: {
            uint8_t reason = 0;
            float val = 0.0f;
            if (r.read_u8(reason) && r.read_f32(val)) {
                if (reason == 1u) {
                    rain_strength = 0.0f;
                } else if (reason == 2u) {
                    rain_strength = 1.0f;
                } else if (reason == 3u) {
                    gamemode = static_cast<uint8_t>(std::clamp(static_cast<int>(val), 0, 3));
                    physics.allow_flying = (gamemode == 1 || gamemode == 3);
                    physics.is_flying = (gamemode == 3);
                } else if (reason == 7u) {
                    rain_strength = std::clamp(val, 0.0f, 1.0f);
                } else if (reason == 8u) {
                    thunder_strength = std::clamp(val, 0.0f, 1.0f);
                }
            }
            break;
        }
        case p47::kS_EntityProperties: {
            physics.apply_attributes_packet(payload, payload_len, entity_id);
            entities.handle_packet(pkt_id, payload, payload_len);
            break;
        }
        case p47::kS_EntityEffect: {
            int32_t eid = 0, dur = 0;
            int8_t eff = 0, amp = 0;
            if (r.read_varint(eid) && eid == entity_id && r.read_i8(eff) &&
                r.read_i8(amp) && r.read_varint(dur)) {
                // The same effect running on keeps its full length; beacons refresh theirs all the time
                int32_t full = dur;
                for (const ActiveEffect& e : effects) {
                    if (e.id == static_cast<uint8_t>(eff) && e.amp == amp) full = std::max(dur, std::min(e.full, dur + static_cast<int32_t>((last_update_ns_ - e.start_ns) / 50000000ULL) + 20));
                }
                std::erase_if(effects, [&](const ActiveEffect& e) { return e.id == static_cast<uint8_t>(eff); });
                effects.push_back({static_cast<uint8_t>(eff), amp, dur, last_update_ns_, full});
                if (eff == 1) physics.speed_amp = amp;
                else if (eff == 2) physics.slowness_amp = amp;
                else if (eff == 3) haste_amp = amp;
                else if (eff == 4) mining_fatigue_amp = amp;
                else if (eff == 8) physics.jump_boost_amp = amp;
                else if (eff == 15) physics.has_blindness = true;
            }
            break;
        }
        case p47::kS_RemoveEntityEffect: {
            int32_t eid = 0;
            int8_t eff = 0;
            if (r.read_varint(eid) && eid == entity_id && r.read_i8(eff)) {
                std::erase_if(effects, [&](const ActiveEffect& e) { return e.id == static_cast<uint8_t>(eff); });
                if (eff == 1) physics.speed_amp = -1;
                else if (eff == 2) physics.slowness_amp = -1;
                else if (eff == 3) haste_amp = -1;
                else if (eff == 4) mining_fatigue_amp = -1;
                else if (eff == 8) physics.jump_boost_amp = -1;
                else if (eff == 15) physics.has_blindness = false;
            }
            break;
        }
        case p47::kS_PlayerAbilities: {
            int8_t flags = 0;
            float fs = 0.05f, ws = 0.1f;
            if (r.read_i8(flags) && r.read_f32(fs) && r.read_f32(ws)) {
                physics.apply_abilities(flags, fs, ws);
            }
            break;
        }
        case p47::kS_Chat: {
            std::string raw;
            int8_t pos = 0;
            if (!r.read_string(raw) || !r.read_i8(pos)) return;
            if (pos == 2) {
                hud_state.set_actionbar(parse_chat_formatted(raw), last_update_ns_);
                return;
            }
            std::vector<ChatAction> actions;
            std::string line = parse_chat_formatted(raw, &actions);
            const std::string plain = strip_mc_formatting(line);
            if (!plain.empty()) {
                ++chat_count;
                std::printf("[chat] %s\n", plain.c_str());
            }
            push_chat_line(std::move(line), std::move(actions));
            look_for_login(plain);
            break;
        }
        case p47::kS_UpdateHealth: {
            float hp = 20.0f;
            int32_t fd = 20;
            if (r.read_f32(hp) && r.read_varint(fd)) {
                if (has_spawned && hp < health) {
                    pending_hurt_cue = true;
                    combo = 0;
                }
                health = hp;
                if (hp <= 0.0f) {
                    abort_digging();
                    release_use_item(false);
                    pending_lmb_clicks_.clear();
                    pending_rmb_clicks_ = 0;
                    if (inv.any_window_open()) inv.on_close_window(inv.active_window_id());
                }
                food = fd;
                if (float sat = 0.0f; r.read_f32(sat)) saturation = sat;
                physics.food = fd;
            }
            break;
        }
        case p47::kS_SetExperience: {
            float bar = 0.0f;
            int32_t lvl = 0, total = 0;
            if (r.read_f32(bar) && r.read_varint(lvl) && r.read_varint(total)) {
                xp_progress = std::clamp(bar, 0.0f, 1.0f);
                xp_level = std::max(0, lvl);
            }
            break;
        }
        case p47::kS_UpdateSign: {
            int32_t sx = 0, sy = 0, sz = 0;
            if (!r.read_position(sx, sy, sz)) break;
            WorldSign sign{sx, sy, sz, {}};
            bool any = false;
            for (std::string& l : sign.line) {
                std::string raw;
                if (!r.read_string(raw)) break;
                l = chat_or_plain_formatted(raw);
                any |= !l.empty();
            }
            const uint64_t key = block_key(sx, sy, sz);
            ++signs_version;
            if (!any) world_signs.erase(key);
            else if (world_signs.size() < 4096u || world_signs.contains(key)) world_signs[key] = std::move(sign);
            break;
        }
        case p47::kS_ConfirmTransaction: {
            int8_t wid = 0;
            int16_t action = 0;
            bool accepted = false;
            if (!r.read_i8(wid) || !r.read_i16(action) || !r.read_bool(accepted)) return;
            if (!accepted && (wid == 0 || static_cast<uint8_t>(wid) == inv.active_window_id())) {
                net_.send_packet(p47::build_confirm_transaction(wid, action, true));
                ++tx_confirm_count;
            }
            break;
        }
        case p47::kS_TabComplete: {
            int32_t cnt = 0;
            if (!r.read_varint(cnt) || cnt < 0 || cnt > 4096) return;
            tab_matches_.clear();
            for (int32_t i = 0; i < cnt; ++i) {
                std::string m;
                if (!r.read_string(m)) break;
                tab_matches_.push_back(std::move(m));
            }
            has_tab_matches_ = true;
            break;
        }
        case p47::kS_ResourcePackSend: {
            std::string url, hash;
            if (r.read_string(url) && r.read_string(hash)) {
                net_.send_packet(p47::build_resource_pack_status(hash, 1));  // DECLINED
                add_local_chat("\xC2\xA7" "8This server offers its own resource pack. It was not loaded.");
            }
            break;
        }
        case p47::kS_Particles: {
            WorldParticles wp;
            if (!r.read_i32(wp.id) || !r.read_bool(wp.far) || !r.read_f32(wp.x) || !r.read_f32(wp.y) || !r.read_f32(wp.z) ||
                !r.read_f32(wp.ox) || !r.read_f32(wp.oy) || !r.read_f32(wp.oz) || !r.read_f32(wp.speed) || !r.read_i32(wp.count)) {
                break;
            }
            const int args = wp.id == 36 ? 2 : (wp.id == 37 || wp.id == 38) ? 1 : 0;
            for (int i = 0; i < args; ++i) {
                if (!r.read_varint(wp.data[i])) break;
            }
            if (pending_particles.size() < 256u) pending_particles.push_back(wp);
            break;
        }
        case p47::kS_Effect: {
            WorldEffect we;
            if (r.read_i32(we.id) && r.read_position(we.x, we.y, we.z) && r.read_i32(we.data) && r.read_bool(we.global) &&
                pending_effects.size() < 64u) {
                pending_effects.push_back(we);
            }
            break;
        }
        case p47::kS_SpawnGlobalEntity: {
            int32_t eid = 0, fx = 0, fy = 0, fz = 0;
            uint8_t type = 0;
            if (r.read_varint(eid) && r.read_u8(type) && r.read_i32(fx) && r.read_i32(fy) && r.read_i32(fz) && type == 1 &&
                pending_effects.size() < 64u) {
                pending_effects.push_back({-1, fx >> 5, fy >> 5, fz >> 5, 0, false});
            }
            break;
        }
        case p47::kS_BlockAction: {
            int32_t x = 0, y = 0, z = 0, block = 0;
            uint8_t kind = 0, value = 0;
            if (!r.read_position(x, y, z) || !r.read_u8(kind) || !r.read_u8(value) || !r.read_varint(block)) break;
            if ((block == 54 || block == 130 || block == 146) && kind == 1) set_chest_open(x, y, z, value > 0);
            break;
        }
        case p47::kS_BlockBreakAnim: {
            BlockCrack bc;
            if (!r.read_varint(bc.entity) || !r.read_position(bc.x, bc.y, bc.z) || !r.read_i8(bc.stage)) break;
            std::erase_if(block_cracks, [&](const BlockCrack& o) { return o.entity == bc.entity; });
            bc.time_ns = last_update_ns_;
            if (bc.stage >= 0 && bc.stage < 10 && bc.entity != entity_id && block_cracks.size() < 32u) block_cracks.push_back(bc);
            break;
        }
        case p47::kS_WindowProperty: {
            uint8_t wid = 0;
            int16_t prop = 0, val = 0;
            if (r.read_u8(wid) && r.read_i16(prop) && r.read_i16(val) && wid == inv.container_window_id && prop >= 0 &&
                static_cast<size_t>(prop) < inv.properties.size()) {
                inv.properties[static_cast<size_t>(prop)] = val;
            }
            break;
        }
        case p47::kS_Map: {
            int32_t id = 0, icons = 0;
            int8_t scale = 0;
            uint8_t cols = 0;
            if (!r.read_varint(id) || !r.read_i8(scale) || !r.read_varint(icons) || icons < 0 || icons > 1024 ||
                !r.skip(static_cast<size_t>(icons) * 3u) || !r.read_u8(cols)) {
                break;
            }
            if (maps.size() >= 1024u && !maps.contains(id)) maps.erase(maps.begin());  // 16 MB
            MapImage& m = maps[id];
            if (m.colors.empty()) m.colors.assign(128u * 128u, 0u);
            if (cols > 0) {
                uint8_t rows = 0, x0 = 0, y0 = 0;
                int32_t len = 0;
                if (!r.read_u8(rows) || !r.read_u8(x0) || !r.read_u8(y0) || !r.read_varint(len) || len < 0) break;
                const size_t want = static_cast<size_t>(cols) * rows;
                if (static_cast<size_t>(len) < want || r.remaining() < want) break;
                for (uint32_t y = 0; y < rows; ++y) {
                    for (uint32_t x = 0; x < cols; ++x) {
                        if (x0 + x < 128u && y0 + y < 128u) m.colors[(y0 + y) * 128u + x0 + x] = r.cursor()[y * cols + x];
                    }
                }
            }
            ++m.version;
            break;
        }
        case p47::kS_UpdateTileEntity: {
            int32_t tx = 0, ty = 0, tz = 0;
            uint8_t kind = 0;
            if (!r.read_position(tx, ty, tz) || !r.read_u8(kind)) break;
            if (kind != 4) break;  // 4 = skull
            read_skull(r, skulls[block_key(tx, ty, tz)]);
            if (skulls.size() > 4096u) skulls.clear();
            ++skulls_version;
            break;
        }
        case p47::kS_OpenSignEditor: {
            if (r.read_position(sign_x, sign_y, sign_z)) sign_editor_open = true;
            break;
        }
        case p47::kS_CombatEvent: {
            int32_t ev = 0, player = 0, killer = 0;
            std::string msg;
            if (r.read_varint(ev) && ev == 2 && r.read_varint(player) && r.read_i32(killer) && r.read_string(msg) && player == entity_id) {
                death_message = chat_or_plain_formatted(msg);
            }
            break;
        }
        case p47::kS_Camera: {
            int32_t eid = 0;
            if (r.read_varint(eid)) camera_entity = (eid == entity_id) ? -1 : eid;
            break;
        }
        case p47::kS_AttachEntity: {
            int32_t eid = 0, vehicle = 0;
            uint8_t leash = 0;
            if (!r.read_i32(eid) || !r.read_i32(vehicle) || !r.read_u8(leash) || leash != 0) break;
            if (eid == entity_id) vehicle_entity = vehicle;
            else if (Entity* e = entities.find_mut(eid)) e->vehicle = vehicle;
            break;
        }
        case p47::kS_MapChunk:
        case p47::kS_MultiBlockChange:
        case p47::kS_BlockChange:
        case p47::kS_MapChunkBulk: {
            if (pkt_id == p47::kS_BlockChange || pkt_id == p47::kS_MultiBlockChange) {
                reconcile_block_packet(pkt_id, payload, payload_len);
            }
            if (on_chunk_packet_) {
                on_chunk_packet_(pkt_id, payload, payload_len);
            }
            break;
        }
        case p47::kS_EntityStatus: {
            ByteReader sr(payload, payload_len);
            int32_t eid = 0;
            int8_t status = 0;
            if (sr.read_i32(eid) && sr.read_i8(status) && eid == entity_id) {
                if (status == 2) pending_hurt_cue = true;
                else if (status == 9) release_use_item(false);
            }
            entities.handle_packet(pkt_id, payload, payload_len);
            break;
        }
        case p47::kS_UseBed:
        case p47::kS_Animation:
        case p47::kS_SpawnPainting:
        case p47::kS_SpawnXpOrb:
        case p47::kS_SpawnPlayer:
        case p47::kS_CollectItem:
        case p47::kS_SpawnObject:
        case p47::kS_SpawnMob:
        case p47::kS_DestroyEntities:
        case p47::kS_EntityRelMove:
        case p47::kS_EntityLook:
        case p47::kS_EntityMoveLook:
        case p47::kS_EntityTeleport:
        case p47::kS_EntityHeadLook:
        case p47::kS_EntityEquipment:
        case p47::kS_EntityMetadata: {
            entities.handle_packet(pkt_id, payload, payload_len);
            if (pkt_id == p47::kS_SpawnPlayer) hud_meta_dirty_ = true;
            break;
        }
        case p47::kS_PlayerListItem:
        case p47::kS_PlayerListHeaderFooter:
        case p47::kS_ScoreboardObjective:
        case p47::kS_UpdateScore:
        case p47::kS_DisplayScoreboard:
        case p47::kS_Teams:
        case p47::kS_Title: {
            hud_state.handle_packet(pkt_id, payload, payload_len, last_update_ns_);
            if (pkt_id == p47::kS_Title) {
                look_for_login(strip_mc_formatting(hud_state.title_fmt));
                look_for_login(strip_mc_formatting(hud_state.subtitle_fmt));
            }
            hud_meta_dirty_ |= pkt_id == p47::kS_PlayerListItem || pkt_id == p47::kS_Teams ||
                               ((!hud_state.below_objective.empty() || !hud_state.list_objective.empty()) &&
                                (pkt_id == p47::kS_UpdateScore || pkt_id == p47::kS_DisplayScoreboard || pkt_id == p47::kS_ScoreboardObjective));
            break;
        }
        default:
            break;
    }
}

void GameSession::drain_rx_only(uint64_t now_ns_val, const Config& cfg) {
    if (!active_ || !net_.has_incoming()) return;
    last_update_ns_ = now_ns_val;
    chat_compact_ = cfg.chat_compact;
    net_.drain_incoming(rx_scratch_);
    if (rx_scratch_.empty()) return;
    {
        NetClient::ScopedTxBatch rx_reply_batch(net_);
        const uint8_t* base = rx_scratch_.data.data();
        for (const RxPacketSpan& sp : rx_scratch_.spans) {
            if (sp.id == p47::kS_MapChunk || sp.id == p47::kS_MapChunkBulk) {
                net_.flush_tx_batch_now();
            }
            handle_packet(sp.id, base + sp.offset, sp.size, cfg);
        }
    }
    net_.mark_rx_handled(rx_scratch_.causal_end_seq);
    if (hud_meta_dirty_) sync_entity_hud_meta();
}

void GameSession::update(uint64_t now_ns_val, const Config& cfg, const PlayerInput& input, ChunkWorld* world) {
    if (!active_) return;
    world_seen_ = world;
    last_update_ns_ = now_ns_val;

    drain_rx_only(now_ns_val, cfg);

    if (has_spawned && spawn_time_ns_ == 0) {
        spawn_time_ns_ = now_ns_val;
    }

    if (!login_answer_.empty() && has_spawned && now_ns_val >= login_at_ns_ && net_.is_play()) {
        net_.send_packet(p47::build_chat(login_answer_));
        std::printf("[chat ->] %s *** (automatic)\n", login_answer_.substr(0, login_answer_.find(' ')).c_str());
        login_answer_.clear();
    }

    if (has_spawned && next_auto_cmd_ < pending_auto_cmds_.size()) {
        if (now_ns_val - spawn_time_ns_ >= 500000000ULL &&
            (last_auto_cmd_ns_ == 0 || now_ns_val - last_auto_cmd_ns_ >= 1000000000ULL)) {
            send_chat(pending_auto_cmds_[next_auto_cmd_++]);
            last_auto_cmd_ns_ = now_ns_val;
        }
    }

    if (last_tick_update_ns_ == 0) {
        last_tick_update_ns_ = now_ns_val;
        return;
    }
    const uint64_t dt = now_ns_val - last_tick_update_ns_;
    last_tick_update_ns_ = now_ns_val;
    tick_accum_ns_ = std::min<uint64_t>(tick_accum_ns_ + dt, 500000000ULL);

    constexpr uint64_t kTickNs = 50000000ULL;
    int catchup_ticks = 0;
    while (tick_accum_ns_ >= kTickNs && catchup_ticks < 3) {
        tick_accum_ns_ -= kTickNs;
        ++catchup_ticks;
        if (has_spawned && net_.is_play()) {
            NetClient::ScopedTxBatch tick_batch(net_);
            if (vehicle_entity >= 0) {
                const Entity* v = entities.find(vehicle_entity);
                if (v) {
                    // Entity.updateRiderPosition; the server moves us with the vehicle
                    physics.prev_pos_x = physics.pos_x;
                    physics.prev_pos_y = physics.pos_y;
                    physics.prev_pos_z = physics.pos_z;
                    physics.pos_x = v->pos_x;
                    physics.pos_y = v->pos_y + static_cast<double>(v->height) * 0.75 - 0.35;
                    physics.pos_z = v->pos_z;
                    physics.motion_x = physics.motion_y = physics.motion_z = 0.0;
                    const float fwd = (input.forward ? 0.98f : 0.0f) - (input.back ? 0.98f : 0.0f);
                    const float side = (input.left ? 0.98f : 0.0f) - (input.right ? 0.98f : 0.0f);
                    net_.send_packet(p47::build_look(physics.yaw, physics.pitch, physics.on_ground));
                    net_.send_packet(p47::build_steer_vehicle(side, fwd, static_cast<uint8_t>((input.jump ? 1 : 0) | (input.sneak ? 2 : 0))));
                    pending_lmb_clicks_.clear();
                    pending_rmb_clicks_ = 0;
                    entities.self_id = entity_id;
            entities.self_x = physics.pos_x;
            entities.self_y = physics.pos_y;
            entities.self_z = physics.pos_z;
            entities.tick(world);
            tick_dials();
            if (world && !chest_lids.empty()) tick_chest_lids(*world);
                    ++ticks_sent;
                    continue;
                }
                vehicle_entity = -1;
            }
            combat.tick();
            if (right_click_delay_ticks > 0) --right_click_delay_ticks;
            if (dig_delay_ticks > 0) --dig_delay_ticks;

            // Vanilla 1.8.9 runTick order (GrimAC PacketOrderI compliant):
            // (1) while using item -> release on !rmbHeld (deferring attack to next tick), never mix C07(5)+C02;
            // (2) otherwise -> queued LMB clicks -> RMB clicks -> held RMB repeat -> held dig controller -> physics
            bool lmb_fired_this_tick = false;
            bool rmb_fired_this_tick = false;
            bool lmb_hit_non_block = false;

            if (is_using_item()) {
                const ItemStack& held = inv.held_item();
                if (!input.rmb_held || pending_rmb_release_ || held.empty() || held.id != active_use_item_id) {
                    release_use_item(!input.rmb_held || pending_rmb_release_);
                    if (!input.rmb_held && !pending_lmb_clicks_.empty()) {
                        const PendingClick last = pending_lmb_clicks_.back();
                        pending_lmb_clicks_.clear();
                        pending_lmb_clicks_.push_back(last);
                    } else {
                        pending_lmb_clicks_.clear();
                    }
                } else {
                    ++item_use_ticks;
                    if (item_use_max_ticks <= 32 && item_use_ticks >= item_use_max_ticks) {
                        if (gamemode != 1) {
                            ItemStack& slot_ref = inv.player_slots[36u + inv.selected_hotbar];
                            if (!slot_ref.empty()) {
                                if (slot_ref.id == 373) {
                                    slot_ref.clear();
                                    slot_ref.id = 374;
                                    slot_ref.count = 1;
                                } else if (slot_ref.id == 335) {
                                    slot_ref.clear();
                                    slot_ref.id = 325;
                                    slot_ref.count = 1;
                                } else if (slot_ref.id == 282) {
                                    slot_ref.clear();
                                    slot_ref.id = 281;
                                    slot_ref.count = 1;
                                } else if (slot_ref.count <= 1) {
                                    slot_ref.clear();
                                } else {
                                    slot_ref.count = static_cast<int8_t>(slot_ref.count - 1);
                                }
                            }
                        }
                        release_use_item(false);
                        right_click_delay_ticks = 4;
                    }
                    pending_lmb_clicks_.clear();
                }
                pending_rmb_clicks_ = 0;
            } else {
                while (world && !pending_lmb_clicks_.empty()) {
                    const PendingClick click = pending_lmb_clicks_.front();
                    pending_lmb_clicks_.pop_front();
                    const RaycastResult res = perform_left_click_impl(
                        click.time_ns, cfg, *world, false, 1.0,
                        click.alpha, true, true);
                    lmb_fired_this_tick = true;
                    if (res.kind == RaycastResult::Kind::BLOCK) {
                        break;
                    }
                    if (res.kind == RaycastResult::Kind::ENTITY || res.kind == RaycastResult::Kind::MISS) {
                        lmb_hit_non_block = true;
                    }
                }
                if (world && pending_rmb_clicks_ > 0) {
                    --pending_rmb_clicks_;
                    if (!is_using_item() && !is_digging) {
                        perform_right_click(now_ns_val, *world, false, 1.0);
                        rmb_fired_this_tick = true;
                    }
                }
                if (!rmb_fired_this_tick && !is_using_item() && input.rmb_held &&
                    right_click_delay_ticks == 0 && !is_digging && world) {
                    if (autotool_.active()) {
                        restore_autotool_slot();
                    }
                    const ItemStack& held = inv.held_item();
                    if (!held.empty()) {
                        const ItemUseKind uk = item_use_kind(held.id, held.damage);
                        if ((held.id >= 1 && held.id < 256) || uk != ItemUseKind::NONE) {
                            perform_right_click(now_ns_val, *world, false, 1.0);
                        }
                    }
                }
            }
            pending_rmb_release_ = false;

            if (lmb_hit_non_block) {
                if (is_digging) abort_digging();
                restore_autotool_slot();
            }
            if (pending_lmb_release_) {
                pending_lmb_release_ = false;
                if (!input.lmb_held) {
                    abort_digging();
                    restore_autotool_slot();
                }
            }
            combat.end_tick(input.lmb_held);
            if (!lmb_fired_this_tick) {
                if (is_digging) {
                    if (!input.lmb_held || !world || is_using_item()) {
                        abort_digging();
                        restore_autotool_slot();
                    } else {
                        const double reach_b = block_reach();
                        const double reach_e = entity_reach();
                        const RaycastResult cur = raycast_combat_d(
                            physics.pos_x, physics.pos_y + static_cast<double>(physics.eye_height()), physics.pos_z,
                            physics.yaw, physics.pitch, reach_b, reach_e, entity_id, *world, entities, 1.0);
                        if (cur.kind != RaycastResult::Kind::BLOCK ||
                            cur.bx != dig_x || cur.by != dig_y || cur.bz != dig_z) {
                            abort_digging();
                            if (cur.kind == RaycastResult::Kind::BLOCK && dig_delay_ticks == 0) {
                                start_digging_block(cur, *world, cfg.auto_tool);
                            } else if (cur.kind != RaycastResult::Kind::BLOCK) {
                                restore_autotool_slot();
                            }
                        } else {
                            const uint16_t bid = world->get_block_state(dig_x, dig_y, dig_z) >> 4;
                            if (bid == 0) {
                                abort_digging();
                            } else {
                                net_.send_packet(p47::build_animation());
                                ++swings_sent;
                                const float dmg = block_break_damage_per_tick(
                                    bid, inv.held_item(), physics.on_ground, physics.in_water,
                                    haste_amp, mining_fatigue_amp);
                                dig_progress += dmg;
                                if (dig_progress >= 1.0f) {
                                    net_.send_packet(p47::build_player_digging(2, dig_x, dig_y, dig_z, cur.face));
                                    ++block_digs_sent;
                                    cue_state = world->get_block_state(dig_x, dig_y, dig_z);
                                    predict_block_change(*world, dig_x, dig_y, dig_z, 0u);
                                    is_digging = false;
                                    dig_progress = 0.0f;
                                    dig_delay_ticks = 5;
                                    cue_is_break = true; cue_x = dig_x; cue_y = dig_y; cue_z = dig_z;
                                    pending_block_cue = true;
                                    pending_block_id_ = bid;
                                }
                            }
                        }
                    }
                } else if (input.lmb_held && dig_delay_ticks == 0 && !is_using_item() && world &&
                           combat.can_left_click(cfg.hit_delay_fix)) {
                    const double reach_b = block_reach();
                    const double reach_e = entity_reach();
                    const RaycastResult cur = raycast_combat_d(
                        physics.pos_x, physics.pos_y + static_cast<double>(physics.eye_height()), physics.pos_z,
                        physics.yaw, physics.pitch, reach_b, reach_e, entity_id, *world, entities, 1.0);
                    if (cur.kind == RaycastResult::Kind::BLOCK) {
                        start_digging_block(cur, *world, cfg.auto_tool);
                    } else {
                        restore_autotool_slot();
                    }
                }
            }
            if (!is_digging && autotool_.active()) {
                if (!input.lmb_held || !world || is_using_item()) {
                    restore_autotool_slot();
                } else if (dig_delay_ticks > 0 || !lmb_fired_this_tick) {
                    const double reach_b = block_reach();
                    const double reach_e = entity_reach();
                    const RaycastResult cur = raycast_combat_d(
                        physics.pos_x, physics.pos_y + static_cast<double>(physics.eye_height()), physics.pos_z,
                        physics.yaw, physics.pitch, reach_b, reach_e, entity_id, *world, entities, 1.0);
                    if (cur.kind != RaycastResult::Kind::BLOCK) {
                        restore_autotool_slot();
                    }
                }
            }
            if (world && !pending_block_edits_.empty()) {
                for (auto it = pending_block_edits_.begin(); it != pending_block_edits_.end();) {
                    if (ticks_sent >= it->tick && (ticks_sent - it->tick) >= 16ULL) {
                        if (world->get_block_state(it->x, it->y, it->z) == it->pred_state) {
                            world->set_block_state(it->x, it->y, it->z, it->prev_state);
                        }
                        it = pending_block_edits_.erase(it);
                    } else {
                        ++it;
                    }
                }
            }

            if (world) {
                PlayerInput phys_in = input;
                phys_in.using_item = is_using_item();
                physics.tick(phys_in, *world);
            }
            if (world) {
                // Entity.decreaseAirSupply, for the bubbles
                const uint16_t head = world->get_block_state(
                    static_cast<int>(std::floor(physics.pos_x)), static_cast<int>(std::floor(physics.pos_y + static_cast<double>(physics.eye_height()))),
                    static_cast<int>(std::floor(physics.pos_z))) >> 4;
                const bool breathing = std::any_of(effects.begin(), effects.end(), [](const ActiveEffect& e) { return e.id == 13; });
                if ((head == 8 || head == 9) && !breathing && gamemode != 1 && gamemode != 3) air_ticks = std::max(0, air_ticks - 1);
                else air_ticks = 300;
            }
            const MotionPacketOut mp = physics.build_walking_packet();
            p47::RawPacket move_batch[3];
            size_t move_batch_n = 0;
            if (mp.send_sprint_change) {
                move_batch[move_batch_n++] = p47::build_entity_action(entity_id, mp.sprint_state ? 3 : 4, 0);
            }
            if (mp.send_sneak_change) {
                move_batch[move_batch_n++] = p47::build_entity_action(entity_id, mp.sneak_state ? 0 : 1, 0);
            }
            switch (mp.motion_type) {
                case MotionPacketOut::POS_LOOK:
                    move_batch[move_batch_n++] = p47::build_pos_look(mp.x, mp.y, mp.z, mp.yaw, mp.pitch, mp.on_ground);
                    break;
                case MotionPacketOut::POSITION:
                    move_batch[move_batch_n++] = p47::build_position(mp.x, mp.y, mp.z, mp.on_ground);
                    break;
                case MotionPacketOut::LOOK:
                    move_batch[move_batch_n++] = p47::build_look(mp.yaw, mp.pitch, mp.on_ground);
                    break;
                case MotionPacketOut::FLYING:
                    move_batch[move_batch_n++] = p47::build_flying(mp.on_ground);
                    break;
                default:
                    break;
            }
            net_.send_packet_batch(move_batch, move_batch_n);
            entities.self_id = entity_id;
            entities.self_x = physics.pos_x;
            entities.self_y = physics.pos_y;
            entities.self_z = physics.pos_z;
            entities.tick(world);
            tick_dials();
            if (world && !chest_lids.empty()) tick_chest_lids(*world);
            std::vector<InventoryClickWire> scroller_clicks;
            inv.flush_item_scroller_tick(cfg, scroller_clicks);
            for (const auto& w : scroller_clicks) {
                net_.send_packet(p47::build_click_window(
                    w.window_id, w.slot, w.button, w.action_num, w.mode,
                    w.clicked_slot_wire.data(), w.clicked_slot_wire.size()));
                ++window_click_sent;
            }
            ++ticks_sent;
        }
    }
    if (catchup_ticks >= 3 && tick_accum_ns_ > kTickNs) {
        tick_accum_ns_ %= kTickNs;
    }
}

}  // namespace ss
