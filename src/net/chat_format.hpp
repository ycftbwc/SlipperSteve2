#pragma once

#include "core/mc_text.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace ss {

struct ChatAction {
    enum Kind : uint8_t { NONE, RUN_COMMAND, SUGGEST_COMMAND, OPEN_URL } kind = NONE;
    std::string value;
    std::string hover;  // formatted tooltip
};

/// en_US.lang of the player's own 1.8.9 jar; without it the handful of messages a server cannot do without still work.
bool load_language(const std::string& jar_path);
/// Template for a translation key, or nullptr.
const std::string* translation(std::string_view key);
/// Fills %s, %d and %1$s.
std::string format_translation(std::string_view tmpl, const std::vector<std::string>& args);

/// A chat component (IChatComponent JSON) as text with section-sign codes. Colors and styles are inherited as vanilla
/// does. With `actions`, clickable and hoverable parts are wrapped in span markers that index into it.
std::string parse_chat_formatted(std::string_view json, std::vector<ChatAction>* actions = nullptr);

/// JSON component or plain legacy text, whichever it is.
std::string chat_or_plain_formatted(std::string_view raw);

}  // namespace ss
