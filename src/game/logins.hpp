#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ss {

/// What a server with its own accounts just asked for in chat.
struct LoginPrompt {
    enum Kind : uint8_t { NONE, LOGIN, REGISTER } kind = NONE;
    std::string command;  // with the slash, as the server wrote it
    int passwords = 1;    // how many times the command wants it
};
/// Looks for "/login <password>", "/register <password> <password>" and their Turkish forms in a line without formatting.
LoginPrompt find_login_prompt(std::string_view line);
/// The password in something the player typed, empty when it is not such a command.
std::string_view password_in_command(std::string_view typed);
/// The server turned the password down.
bool is_wrong_password_line(std::string_view line);

/// Passwords of cracked servers, one per server and player name, in a file only this user can read.
class LoginBook {
public:
    struct Entry {
        std::string host, user, password;
    };
    void load(const std::string& path);
    const std::string* find(std::string_view host, std::string_view user) const;
    void remember(std::string_view host, std::string_view user, std::string_view password);
    void forget(size_t index);
    const std::vector<Entry>& entries() const { return entries_; }
    /// A new random password, so no server ever learns the one of another.
    static std::string make_password();

private:
    void save() const;
    std::string path_;
    std::vector<Entry> entries_;
};

}  // namespace ss
