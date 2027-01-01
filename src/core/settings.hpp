#pragma once

#include "core/config.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace ss {

enum class OptPage : uint8_t { Video, Performance, Look, Crosshair, Hud, Chat, Sound, Game, COUNT };
constexpr size_t kOptPageCount = static_cast<size_t>(OptPage::COUNT);
extern const char* const kOptPageNames[kOptPageCount];

/// One entry of the settings menu and one line of the settings file.
struct Option {
    enum Type : uint8_t { BOOL, INT, FLOAT, CHOICE, COLOR } type;
    OptPage page;
    const char* key;
    const char* label;
    const char* tip;
    bool Config::* b = nullptr;
    int Config::* i = nullptr;
    float Config::* f = nullptr;
    std::string Config::* s = nullptr;
    uint32_t Config::* c = nullptr;
    float min = 0.0f, max = 1.0f, step = 1.0f;
    const char* unit = "";
    const char* const* choices = nullptr;  // null-terminated
};

std::span<const Option> all_options();
const Option* find_option(std::string_view key);

/// Value as it is written to the file.
std::string option_value(const Option& o, const Config& cfg);
/// Value as it is shown in the menu.
std::string option_display(const Option& o, const Config& cfg);
/// Parses and clamps; false leaves the config unchanged.
bool set_option(const Option& o, Config& cfg, std::string_view value);
/// Next or previous value, wrapping around for switches and choices.
void step_option(const Option& o, Config& cfg, int dir);
/// 0..1 position of a number in its range, and back.
float option_fraction(const Option& o, const Config& cfg);
void set_option_fraction(const Option& o, Config& cfg, float t);

/// Applies one "key = value" line: options, key.<action>, hud.<part>, username.
bool apply_setting(Config& cfg, std::string_view key, std::string_view value);
bool load_settings(const std::string& path, Config& cfg);
/// Writes only what differs from the defaults, so new defaults reach old files.
bool save_settings(const std::string& path, const Config& cfg);
std::string default_settings_path();

/// Finds --settings, --no-settings and --set, loads the file and returns false on an unknown --set key. Automated runs
/// get no file unless they name one.
bool load_settings_for_cli(int argc, char** argv, Config& cfg);

/// One click for the weak laptop: everything that costs GPU time without helping in a fight.
void apply_best_fps(Config& cfg);

/// Graphics presets of the main menu: 0 fastest, 1 balanced, 2 prettiest. -1 = something in between.
void apply_preset(Config& cfg, int preset);
int current_preset(const Config& cfg);

}  // namespace ss
