#pragma once

#include <linux/input-event-codes.h>

#include <array>
#include <cstddef>
#include <cstdint>

namespace ss {

enum class Action : uint8_t {
    Forward, Back, Left, Right, Jump, Sneak, Sprint,
    Attack, Use, PickBlock, Drop,
    Hotbar1, Hotbar2, Hotbar3, Hotbar4, Hotbar5, Hotbar6, Hotbar7, Hotbar8, Hotbar9,
    Inventory, Chat, Command, PlayerList,
    ToggleSprint, ToggleSneak, Zoom, Perspective, Freelook, Settings, Servers, Scoreboard, HudEditor,
    CleanScreen, HideHud, Screenshot, Debug, PhotoMode, Cinematic, Fullscreen,
    COUNT
};
constexpr size_t kActionCount = static_cast<size_t>(Action::COUNT);

struct ActionInfo {
    const char* key;    // name in the settings file
    const char* label;
    const char* group;
    uint16_t code;      // default evdev code, keys and mouse buttons alike, 0 = unbound
};

constexpr std::array<ActionInfo, kActionCount> kActions = {{
    {"forward", "Walk forward", "Movement", KEY_W},
    {"back", "Walk backward", "Movement", KEY_S},
    {"left", "Strafe left", "Movement", KEY_A},
    {"right", "Strafe right", "Movement", KEY_D},
    {"jump", "Jump", "Movement", KEY_SPACE},
    {"sneak", "Sneak", "Movement", KEY_LEFTSHIFT},
    {"sprint", "Sprint (hold)", "Movement", KEY_LEFTCTRL},
    {"attack", "Attack / break", "Gameplay", BTN_LEFT},
    {"use", "Use item / place", "Gameplay", BTN_RIGHT},
    {"pick_block", "Pick block", "Gameplay", BTN_MIDDLE},
    {"drop", "Drop item", "Gameplay", KEY_Q},
    {"hotbar1", "Hotbar slot 1", "Hotbar", KEY_1},
    {"hotbar2", "Hotbar slot 2", "Hotbar", KEY_2},
    {"hotbar3", "Hotbar slot 3", "Hotbar", KEY_3},
    {"hotbar4", "Hotbar slot 4", "Hotbar", KEY_4},
    {"hotbar5", "Hotbar slot 5", "Hotbar", KEY_5},
    {"hotbar6", "Hotbar slot 6", "Hotbar", KEY_6},
    {"hotbar7", "Hotbar slot 7", "Hotbar", KEY_7},
    {"hotbar8", "Hotbar slot 8", "Hotbar", KEY_8},
    {"hotbar9", "Hotbar slot 9", "Hotbar", KEY_9},
    {"inventory", "Inventory", "Gameplay", KEY_E},
    {"chat", "Open chat", "Multiplayer", KEY_T},
    {"command", "Open chat with /", "Multiplayer", KEY_SLASH},
    {"player_list", "Player list", "Multiplayer", KEY_TAB},
    {"toggle_sprint", "Toggle sprint on/off", "Client", KEY_F},
    {"toggle_sneak", "Toggle sneak on/off", "Client", 0},
    {"zoom", "Zoom", "Client", KEY_C},
    {"perspective", "Camera view", "Client", KEY_F5},
    {"freelook", "Look around (hold)", "Client", BTN_MIDDLE},
    {"settings", "Settings", "Client", KEY_O},
    {"servers", "Server list", "Client", KEY_F6},
    {"scoreboard", "Show scoreboard", "Client", KEY_F7},
    {"hud_editor", "Move HUD parts", "Client", KEY_RIGHTSHIFT},
    {"clean_screen", "Maximum screen estate", "Client", KEY_F10},
    {"hide_hud", "Hide HUD", "Client", KEY_F1},
    {"screenshot", "Screenshot", "Client", KEY_F2},
    {"debug", "Debug info", "Client", KEY_F3},
    {"photo_mode", "Photo mode", "Client", KEY_F4},
    {"cinematic", "Cinematic camera", "Client", KEY_F8},
    {"fullscreen", "Fullscreen", "Client", KEY_F11},
}};

struct Keybinds {
    std::array<uint16_t, kActionCount> code{};

    Keybinds() { reset(); }
    void reset() {
        for (size_t i = 0; i < kActionCount; ++i) code[i] = kActions[i].code;
    }
    uint16_t operator[](Action a) const { return code[static_cast<size_t>(a)]; }
    void set(Action a, uint16_t c) { code[static_cast<size_t>(a)] = c; }
    bool is(Action a, uint32_t c) const { return c != 0u && (*this)[a] == c; }
    bool is_bound(uint32_t c) const {
        for (const uint16_t k : code) {
            if (k == c && c != 0u) return true;
        }
        return false;
    }
    /// Another action has the same key. Picking a block is a short press and looking around a long one, so those two can share.
    bool conflicts(Action a) const {
        for (size_t i = 0; i < kActionCount; ++i) {
            const Action b = static_cast<Action>(i);
            if (b == a || code[i] == 0u || code[i] != (*this)[a]) continue;
            if ((a == Action::PickBlock && b == Action::Freelook) || (a == Action::Freelook && b == Action::PickBlock)) continue;
            return true;
        }
        return false;
    }
};

/// Layout-independent name of a key or mouse button, or nullptr when the layout should name it.
const char* fixed_key_name(uint32_t code);

/// Movable HUD parts. Positions are fractions of the free space, so they fit every window size.
enum class HudPart : uint8_t { Info, Keystrokes, Armor, Potions, Scoreboard, Sprint, Combat, Coords, Clock, COUNT };
constexpr size_t kHudPartCount = static_cast<size_t>(HudPart::COUNT);

struct HudPlace {
    float x = 0.0f, y = 0.0f;  // 0..1
    float scale = 1.0f;
    bool operator==(const HudPlace&) const = default;
};
struct HudPartInfo {
    const char* key;
    const char* label;
    HudPlace place;
};
constexpr std::array<HudPartInfo, kHudPartCount> kHudParts = {{
    {"info", "FPS, ping and CPS", {0.0f, 0.0f, 1.0f}},
    {"keystrokes", "Keystrokes", {0.0f, 0.034f, 1.0f}},
    {"armor", "Armor", {0.0f, 0.24f, 1.0f}},
    {"potions", "Potion effects", {1.0f, 0.0f, 1.0f}},
    {"scoreboard", "Scoreboard", {1.0f, 0.5f, 1.0f}},
    {"sprint", "Sprint status", {0.0f, 0.62f, 1.0f}},
    {"combat", "Combo and reach", {0.5f, 0.62f, 1.0f}},
    {"coords", "Coordinates", {0.0f, 0.66f, 1.0f}},
    {"clock", "Clock", {1.0f, 0.97f, 1.0f}},
}};

struct HudLayout {
    std::array<HudPlace, kHudPartCount> place{};
    HudLayout() {
        for (size_t i = 0; i < kHudPartCount; ++i) place[i] = kHudParts[i].place;
    }
    HudPlace& operator[](HudPart p) { return place[static_cast<size_t>(p)]; }
    const HudPlace& operator[](HudPart p) const { return place[static_cast<size_t>(p)]; }
};

}  // namespace ss
