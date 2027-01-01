#pragma once

#include "audio/sound_cues.hpp"
#include "core/config.hpp"
#include "game/combat.hpp"
#include "game/entities.hpp"
#include "game/hud_state.hpp"
#include "game/inventory.hpp"
#include "game/logins.hpp"
#include "net/chat_format.hpp"
#include "net/net_client.hpp"
#include "physics/player_physics.hpp"
#include "world/chunk_world.hpp"

#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace ss {

class GameSession {
public:
    using WorldResetFn = std::function<void()>;
    using ChunkPacketFn = std::function<void(int32_t id, const uint8_t* data, size_t size)>;

    void start(const Config& cfg);
    void stop();

    void set_world_callbacks(WorldResetFn on_reset, ChunkPacketFn on_chunk_pkt) {
        on_world_reset_ = std::move(on_reset);
        on_chunk_packet_ = std::move(on_chunk_pkt);
    }

    // Drains incoming packets, ticks 20 TPS physics, and emits exact C03..C06/C0B packets.
    bool has_incoming() const { return active_ && net_.has_incoming(); }
    void drain_rx_only(uint64_t now_ns_val, const Config& cfg);
    void update(uint64_t now_ns_val, const Config& cfg, const PlayerInput& input, ChunkWorld* world);

    void send_chat(const std::string& msg);
    void request_tab_complete(const std::string& text);

    void select_hotbar_slot(uint8_t slot);
    void use_held_item();
    void drop_held_item(bool whole_stack);
    void abort_digging();
    void release_use_item(bool send_packet);
    void open_player_inventory();
    void close_active_inventory();
    void click_inventory_slot(int16_t slot, int8_t button, int8_t mode);
    void queue_left_click(uint64_t now_ns_val);
    void queue_right_click(uint64_t now_ns_val);
    void queue_left_release();
    void queue_right_release();
    void clear_pending_clicks();
    RaycastResult perform_left_click(
        uint64_t now_ns_val, const Config& cfg, ChunkWorld& world,
        bool record_cps = true, double override_alpha = -1.0);
    RaycastResult perform_right_click(
        uint64_t now_ns_val, ChunkWorld& world,
        bool record_cps = true, double override_alpha = -1.0);

    struct ChatLine {
        std::string text;  // formatted, clickable parts in span markers
        std::vector<ChatAction> actions;
        uint64_t time_ns = 0;
        int64_t clock = 0;     // wall time, for timestamps
        uint32_t repeats = 1;
        bool mentions_me = false;
        uint64_t serial = 0;
        // Filled by the chat box when the line is first drawn
        mutable bool head_known = false;
        mutable std::string head_name, head_skin;
    };

    void open_chat() { chat_open_ = true; }
    void close_chat() { chat_open_ = false; }
    /// Where passwords of servers with their own accounts are kept. Without one nothing is answered.
    void set_login_book(LoginBook* book) { logins_ = book; }
    /// Line that only this client sees.
    void add_local_chat(const std::string& formatted);
    /// Answer to the last request_tab_complete(); empties it.
    bool take_tab_matches(std::vector<std::string>& out);

    bool is_dead() const { return has_spawned && health <= 0.0f; }
    void respawn();
    /// Picks the block under the crosshair from the hotbar, or from nowhere in creative mode.
    void pick_block(const RaycastResult& hit, ChunkWorld& world);
    void drag_split(const std::vector<int16_t>& slots, bool one_each);
    void send_enchant(uint8_t option);
    void send_sign_text(const std::string (&lines)[4]);
    void send_client_settings(const Config& cfg);

    bool is_active() const { return active_; }
    bool is_chat_open() const { return chat_open_; }
    const std::deque<ChatLine>& chat_log() const { return chat_log_; }
    uint64_t chat_version() const { return chat_version_; }
    NetStats net_stats() const { return net_.stats(); }
    NetState net_state() const { return net_.state(); }
    std::string kick_reason() const { return net_.kick_reason(); }
    /// Time of the last packet, to notice a server that stopped answering.
    uint64_t last_rx_ns() const { return net_.last_rx_ns(); }
    int32_t net_tcp_rtt_ms() const { return net_.tcp_rtt_ms(); }
    /// PlayerControllerMP.getBlockReachDistance and EntityRenderer.getMouseOver
    double block_reach() const { return (gamemode == 1) ? 5.0 : 4.5; }
    double entity_reach() const { return (gamemode == 1) ? 6.0 : 3.0; }

    double tick_alpha() const {
        const double a = static_cast<double>(tick_accum_ns_) / 50000000.0;
        return (a < 0.0) ? 0.0 : (a > 1.0 ? 1.0 : a);
    }
    Vec3 interpolated_eye(double alpha) const;
    void interpolated_eye_d(double alpha, double& ex, double& ey, double& ez) const;
    bool is_using_item() const { return active_use_kind != ItemUseKind::NONE; }
    bool consume_hurt_cue() {
        const bool v = pending_hurt_cue;
        pending_hurt_cue = false;
        return v;
    }
    bool consume_block_cue() {
        const bool v = pending_block_cue;
        pending_block_cue = false;
        return v;
    }
    bool consume_block_cue_id(uint16_t& out_bid) {
        const bool v = pending_block_cue;
        pending_block_cue = false;
        out_bid = pending_block_id_;
        return v;
    }
    struct PendingServerSound {
        SoundCue cue = SoundCue::Hit;
        float volume = 1.0f;
        float pitch = 1.0f;
        bool has_pos = false;
        float x = 0.0f;
        float y = 0.0f;
        float z = 0.0f;
    };
    struct WorldSign {
        int32_t x = 0;
        int32_t y = 0;
        int32_t z = 0;
        std::string line[4];  // formatted
    };
    struct ActiveEffect {
        uint8_t id = 0;
        int8_t amp = 0;
        int32_t ticks = 0;     // at `start_ns`
        uint64_t start_ns = 0;
        int32_t full = 0;      // length when it was drunk, for the time bar
    };
    /// S2A, as the server asks for it.
    struct WorldParticles {
        int32_t id = 0;
        bool far = false;
        float x = 0, y = 0, z = 0, ox = 0, oy = 0, oz = 0, speed = 0;
        int32_t count = 0;
        int32_t data[2] = {0, 0};
    };
    /// S28 (sounds and particles of doors, potions, records, ...) and S2C lightning (id -1).
    struct WorldEffect {
        int32_t id = 0, x = 0, y = 0, z = 0, data = 0;
        bool global = false;
    };
    struct BlockCrack {
        int32_t entity = 0, x = 0, y = 0, z = 0;
        int8_t stage = 0;
        uint64_t time_ns = 0;
    };
    /// A chest somebody looks into. While its lid is up, the block's meta has kChestOpen set, which takes it out of the mesh.
    struct ChestLid {
        int32_t x = 0, y = 0, z = 0;
        bool open = false;
        bool follows = false;             // the other half of a double chest
        float angle = 0.0f, prev = 0.0f;  // 0..1, like TileEntityChest.lidAngle
    };
    static constexpr uint16_t kChestOpen = 8;
    struct MapImage {
        std::vector<uint8_t> colors;  // 128x128 palette indices
        uint32_t version = 0;
    };
    struct Skull {
        uint8_t type = 0, rotation = 0;
        std::string skin;
    };
    static uint64_t block_key(int32_t x, int32_t y, int32_t z) {
        return (static_cast<uint64_t>(static_cast<uint32_t>(x) & 0x3FFFFFFu) << 38) |
               (static_cast<uint64_t>(static_cast<uint32_t>(y) & 0xFFFu) << 26) |
               static_cast<uint64_t>(static_cast<uint32_t>(z) & 0x3FFFFFFu);
    }
    void drain_server_sounds(std::vector<PendingServerSound>& out) {
        out.swap(pending_server_sounds_);
        pending_server_sounds_.clear();
    }
    bool consume_hit_cue() {
        const bool v = pending_hit_cue;
        pending_hit_cue = false;
        return v;
    }
    bool consume_crit_cue() {
        const bool v = pending_crit_cue;
        pending_crit_cue = false;
        return v;
    }

    bool has_joined = false;
    bool has_spawned = false;
    int32_t entity_id = 0;
    uint8_t gamemode = 0;
    int8_t dimension = 0;
    float health = 20.0f;
    int32_t food = 20;
    float saturation = 5.0f;
    int air_ticks = 300;
    float max_health() const { return physics.max_health; }
    /// Golden hearts. The health packet leaves them out.
    float absorption() const {
        const Entity* self = entities.find(entity_id);
        return self ? self->absorption : 0.0f;
    }
    float xp_progress = 0.0f;
    int32_t xp_level = 0;
    std::unordered_map<uint64_t, WorldSign> world_signs;
    uint64_t signs_version = 0;
    std::vector<ActiveEffect> effects;
    std::vector<WorldParticles> pending_particles;
    std::vector<WorldEffect> pending_effects;
    std::vector<BlockCrack> block_cracks;
    std::vector<ChestLid> chest_lids;
    std::unordered_map<int32_t, MapImage> maps;
    std::unordered_map<uint64_t, Skull> skulls;
    uint64_t skulls_version = 0;
    std::string death_message;
    int32_t camera_entity = -1;
    int32_t vehicle_entity = -1;
    bool sign_editor_open = false;
    int32_t sign_x = 0, sign_y = 0, sign_z = 0;
    std::string pending_pack_url, pending_pack_hash;
    // Combat readout: hits landed in a row and the distance of the last one
    int combo = 0;
    uint64_t last_hit_ns = 0;
    float last_reach = 0.0f;
    int32_t last_hit_entity = -1;
    int64_t world_age = 0;
    int64_t world_time = 1800;
    bool has_world_time = false;
    float rain_strength = 0.0f;
    float thunder_strength = 0.0f;
    bool pending_hurt_cue = false;

    // S05: where compasses point. Servers move it to let a compass track somebody.
    int32_t compass_x = 0, compass_z = 0;
    /// Steps of the compass needle (32) and the clock (64), with vanilla's inertia.
    int compass_frame = 16, clock_frame = 0;
    void tick_dials();
    void set_chest_open(int32_t x, int32_t y, int32_t z, bool open);
    void tick_chest_lids(ChunkWorld& world);

    // Last push from the server. 1.8 never says where a hit came from, but the knockback points away from it.
    float knock_x = 0.0f, knock_z = 0.0f;
    uint64_t knock_ns = 0;
    double compass_angle_ = 3.14159265358979, compass_speed_ = 0.0, clock_angle_ = 0.0, clock_speed_ = 0.0;
    bool pending_block_cue = false;
    bool cue_is_break = false;   // last block cue was a break (not a place)
    int32_t cue_x = 0, cue_y = 0, cue_z = 0;
    uint16_t cue_state = 0;      // the block with its variant, for pieces of the right color
    uint16_t pending_block_id_ = 0;
    bool pending_hit_cue = false;
    bool pending_crit_cue = false;
    std::vector<PendingServerSound> pending_server_sounds_;
    int haste_amp = -1;
    int mining_fatigue_amp = -1;

    bool is_digging = false;
    int32_t dig_x = 0;
    int32_t dig_y = 0;
    int32_t dig_z = 0;
    int8_t dig_face = 1;
    float dig_progress = 0.0f;
    int dig_delay_ticks = 0;

    ItemUseKind active_use_kind = ItemUseKind::NONE;
    int16_t active_use_item_id = -1;
    int item_use_ticks = 0;
    int item_use_max_ticks = 0;
    int right_click_delay_ticks = 0;

    PlayerPhysics physics;
    InventoryState inv;
    EntityManager entities;
    CombatTracker combat;
    HudState hud_state;

    uint64_t join_count = 0;
    uint64_t respawn_count = 0;
    uint64_t poslook_count = 0;
    uint64_t setback_count = 0;  // S08 packets received AFTER initial spawn sequence
    uint64_t chat_count = 0;
    uint64_t tx_confirm_count = 0;
    uint64_t open_window_count = 0;
    uint64_t close_window_count = 0;
    uint64_t set_slot_count = 0;
    uint64_t window_items_count = 0;
    uint64_t window_click_sent = 0;
    uint64_t attacks_sent = 0;
    uint64_t swings_sent = 0;
    uint64_t block_digs_sent = 0;
    uint64_t block_places_sent = 0;
    uint64_t ticks_sent = 0;

private:
    struct PendingClick {
        uint64_t time_ns = 0;
        double alpha = 1.0;
    };

    void handle_packet(int32_t pkt_id, const uint8_t* payload, size_t payload_len, const Config& cfg);
    void look_for_login(const std::string& plain);
    void push_chat_line(std::string formatted, std::vector<ChatAction> actions = {});
    void reset_world_state();
    void sync_entity_hud_meta();
    void select_hotbar_slot_impl(uint8_t slot);
    void restore_autotool_slot();
    bool start_digging_block(const RaycastResult& hit, ChunkWorld& world, bool auto_tool = false);
    void predict_block_change(ChunkWorld& world, int32_t x, int32_t y, int32_t z, uint16_t new_state);
    void reconcile_block_packet(int32_t id, const uint8_t* data, size_t size);
    RaycastResult perform_left_click_impl(
        uint64_t now_ns_val, const Config& cfg, ChunkWorld& world,
        bool record_cps, double override_alpha,
        double snap_alpha, bool has_snap, bool defer_abort_dig);

    struct PendingBlockEdit {
        int32_t x = 0;
        int32_t y = 0;
        int32_t z = 0;
        uint16_t prev_state = 0;
        uint16_t pred_state = 0;
        uint64_t tick = 0;
    };

    NetClient net_;
    bool active_ = false;
    bool chat_open_ = false;
    std::deque<ChatLine> chat_log_;
    std::string own_name_;
    LoginBook* logins_ = nullptr;
    std::string host_;
    bool auto_login_ = true;
    int login_tries_ = 0;
    std::string login_answer_;      // goes out at login_at_ns_
    uint64_t login_at_ns_ = 0;
    bool chat_compact_ = true;
    uint64_t chat_version_ = 1;
    uint64_t chat_serial_ = 0;
    std::vector<std::string> pending_auto_cmds_;
    size_t next_auto_cmd_ = 0;
    uint64_t spawn_time_ns_ = 0;
    uint64_t last_auto_cmd_ns_ = 0;
    uint64_t last_update_ns_ = 0;

    uint64_t last_tick_update_ns_ = 0;
    uint64_t tick_accum_ns_ = 0;
    std::deque<PendingClick> pending_lmb_clicks_;
    int pending_rmb_clicks_ = 0;
    bool pending_lmb_release_ = false;
    bool pending_rmb_release_ = false;
    AutoToolState autotool_;
    std::vector<PendingBlockEdit> pending_block_edits_;

    RxBatch rx_scratch_;
    std::vector<std::string> tab_matches_;
    bool has_tab_matches_ = false;
    bool hud_meta_dirty_ = false;

    const ChunkWorld* world_seen_ = nullptr;  // what explosions tear apart
    WorldResetFn on_world_reset_;
    ChunkPacketFn on_chunk_packet_;
};

}  // namespace ss
