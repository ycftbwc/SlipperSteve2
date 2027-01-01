#pragma once

#include "net/skin_store.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ss {

struct TabPlayer {
    std::array<uint8_t, 16> uuid{};
    std::string name;
    std::string display_name;
    std::string display_fmt;  // formatted name sent by the server, empty = team prefix + name + suffix
    int8_t display_color = -1;
    int32_t gamemode = 0;
    int32_t ping_ms = 0;
};

struct CachedPlayerMeta {
    std::string name;
    int8_t display_color = -1;
    PlayerTextures textures;
};

struct UuidHash {
    size_t operator()(const std::array<uint8_t, 16>& u) const noexcept {
        uint64_t a = 0, b = 0;
        std::memcpy(&a, u.data(), 8);
        std::memcpy(&b, u.data() + 8, 8);
        return static_cast<size_t>(a ^ (b * 0x9E3779B97F4A7C15ULL));
    }
};

struct ScoreboardObjective {
    std::string name;
    std::string display_text;
    std::string display_fmt;
    bool hearts = false;
    std::map<std::string, int32_t> scores;
};

struct ScoreboardTeam {
    std::string name;
    std::string prefix;
    std::string suffix;
    int8_t color = -1;
    std::string nametag_visibility = "always";
    std::vector<std::string> members;
};

struct SidebarLine {
    std::string text;
    int32_t score = 0;
    std::string fmt;
};

/// One row of the player list, in vanilla order.
struct TabRow {
    const TabPlayer* player = nullptr;
    std::string fmt;
    int32_t score = 0;
};

/// Decodes Protocol 47 Tab List (S38/S47), Scoreboard/Teams (S3B..S3E), Title (S45), and ActionBar (S02).
class HudState {
public:
    std::vector<TabPlayer> tab_players;
    std::unordered_map<std::array<uint8_t, 16>, CachedPlayerMeta, UuidHash> uuid_cache;
    std::string tab_header;
    std::string tab_footer;
    std::string tab_header_fmt, tab_footer_fmt;

    std::unordered_map<std::string, ScoreboardObjective> objectives;
    std::unordered_map<std::string, ScoreboardTeam> teams;
    std::unordered_map<std::string, std::string> member_to_team;
    std::string sidebar_objective;
    std::string list_objective;   // shown next to the names in the player list
    std::string below_objective;  // shown under name tags, usually health

    std::string actionbar_text, actionbar_fmt;
    uint64_t actionbar_until_ns = 0;
    std::string title_text;
    std::string subtitle_text;
    std::string title_fmt, subtitle_fmt;
    uint64_t title_start_ns = 0;
    int32_t title_fade_in = 10, title_stay = 70, title_fade_out = 20;  // ticks
    uint64_t title_until_ns = 0;
    int32_t title_stay_ticks = 70;
    uint64_t sidebar_version = 1;
    uint64_t tab_version = 1;

    void clear();
    void on_respawn();
    bool handle_packet(int32_t id, const uint8_t* data, size_t size, uint64_t now_ns_val);
    void set_actionbar(std::string_view text, uint64_t now_ns_val);

    std::string lookup_player_name(const uint8_t uuid[16]) const;
    const PlayerTextures* player_textures(const uint8_t uuid[16]) const;
    /// Skin of the tab list entry with this name (our own player has no entity with a UUID).
    const PlayerTextures* player_textures(std::string_view name) const;
    bool is_player_spectator(const uint8_t uuid[16]) const;
    int32_t lookup_self_ping(std::string_view self_name) const;
    uint32_t player_display_color(const uint8_t uuid[16]) const;
    uint32_t team_color_for(std::string_view player_name) const;
    std::string team_prefix_for(std::string_view player_name) const;
    const ScoreboardTeam* team_of(std::string_view entry) const;
    /// Team prefix + name + suffix with all formatting codes (ScorePlayerTeam.formatPlayerName).
    std::string formatted_name(std::string_view entry) const;
    /// False when the player's team hides its name tags from `viewer`.
    bool nametag_visible(std::string_view entry, std::string_view viewer) const;
    void build_tab_rows(std::vector<TabRow>& out) const;
    /// Score under a player's name tag; false without such an objective.
    bool below_name(std::string_view entry, int32_t& score, std::string& label) const;
    /// Health of a player according to a scoreboard under the names or in the player list, -1 without one.
    float health_score(std::string_view entry) const;
    /// True when the line under the names is a health display.
    bool below_is_health() const;
    /// Opacity of the title right now, 0 when none is shown.
    float title_alpha(uint64_t now_ns_val) const;
    void build_sidebar(std::string& out_title, std::vector<SidebarLine>& out_lines) const;
};

/// Maps Minecraft color index (0..15) or hex char ('0'..'f') to 0xAARRGGBB color.
uint32_t mc_color_rgba(int code);

}  // namespace ss
