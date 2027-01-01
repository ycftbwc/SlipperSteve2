#include "game/logins.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace ss {

namespace {

std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c;
    return out;
}

constexpr std::array<std::string_view, 6> kLogin = {"/login", "/l", "/log", "/giris", "/giri\xC5\x9F", "/gir"};
constexpr std::array<std::string_view, 7> kRegister = {"/register", "/reg", "/kayit", "/kay\xC4\xB1t", "/kaydol", "/kayitol", "/kay\xC4\xB1tol"};

LoginPrompt::Kind kind_of(std::string_view word) {
    if (std::find(kLogin.begin(), kLogin.end(), word) != kLogin.end()) return LoginPrompt::LOGIN;
    if (std::find(kRegister.begin(), kRegister.end(), word) != kRegister.end()) return LoginPrompt::REGISTER;
    return LoginPrompt::NONE;
}

std::vector<std::string_view> words(std::string_view s) {
    std::vector<std::string_view> out;
    for (size_t i = 0; i < s.size();) {
        while (i < s.size() && s[i] == ' ') ++i;
        const size_t from = i;
        while (i < s.size() && s[i] != ' ') ++i;
        if (i > from) out.push_back(s.substr(from, i - from));
    }
    return out;
}

}  // namespace

LoginPrompt find_login_prompt(std::string_view line) {
    LoginPrompt out;
    const std::string low = lower(line);
    const std::vector<std::string_view> w = words(low);
    for (size_t i = 0; i < w.size(); ++i) {
        // Quotes and brackets around the command, dots behind it
        std::string_view cmd = w[i];
        const size_t slash = cmd.find('/');
        if (slash == std::string_view::npos || slash > 2u) continue;
        cmd.remove_prefix(slash);
        while (cmd.size() > 1u && std::string_view("\"'`.,:;!)]}>").find(cmd.back()) != std::string_view::npos) cmd.remove_suffix(1);
        const LoginPrompt::Kind k = kind_of(cmd);
        if (k == LoginPrompt::NONE) continue;
        int args = 0;
        for (size_t j = i + 1; j < w.size() && std::string_view("<[({\"").find(w[j].front()) != std::string_view::npos; ++j) ++args;
        // Without any placeholder it may just be talk about the command
        if (args == 0 && i + 1 < w.size()) {
            const std::string_view next = w[i + 1];
            if (next.find("pass") == std::string_view::npos && next.find("sifre") == std::string_view::npos && next.find("\xC5\x9F" "ifre") == std::string_view::npos && next.find("parola") == std::string_view::npos) continue;
            args = 1;
            if (i + 2 < w.size() && (w[i + 2].find("pass") != std::string_view::npos || w[i + 2].find("ifre") != std::string_view::npos || w[i + 2].find("parola") != std::string_view::npos)) args = 2;
        }
        if (k == LoginPrompt::LOGIN && args > 1) continue;
        if (k == LoginPrompt::REGISTER && args > 2) continue;  // wants something else too, like a mail address
        out.kind = k;
        out.command = std::string(cmd);
        out.passwords = args == 0 ? (k == LoginPrompt::REGISTER ? 2 : 1) : args;
        return out;
    }
    return out;
}

std::string_view password_in_command(std::string_view typed) {
    const std::vector<std::string_view> w = words(typed);
    if (w.size() < 2u || w.size() > 3u || w[0].front() != '/') return {};
    const LoginPrompt::Kind k = kind_of(lower(w[0]));
    if (k == LoginPrompt::NONE || (k == LoginPrompt::LOGIN && w.size() != 2u) || (w.size() == 3u && w[1] != w[2])) return {};
    return w[1];
}

bool is_wrong_password_line(std::string_view line) {
    const std::string low = lower(line);
    const bool about = low.find("password") != std::string::npos || low.find("ifre") != std::string::npos || low.find("parola") != std::string::npos;
    const bool bad = low.find("wrong") != std::string::npos || low.find("incorrect") != std::string::npos || low.find("invalid") != std::string::npos ||
                     low.find("yanl\xC4\xB1\xC5\x9F") != std::string::npos || low.find("yanlis") != std::string::npos || low.find("hatal") != std::string::npos;
    return about && bad;
}

void LoginBook::load(const std::string& path) {
    path_ = path;
    entries_.clear();
    FILE* f = path.empty() ? nullptr : std::fopen(path.c_str(), "rb");
    if (!f) return;
    char line[512];
    while (std::fgets(line, sizeof(line), f)) {
        std::string l(line);
        while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
        const size_t a = l.find('\t'), b = a == std::string::npos ? a : l.find('\t', a + 1);
        if (b == std::string::npos || b + 1 >= l.size()) continue;
        entries_.push_back({l.substr(0, a), l.substr(a + 1, b - a - 1), l.substr(b + 1)});
    }
    std::fclose(f);
}

const std::string* LoginBook::find(std::string_view host, std::string_view user) const {
    for (const Entry& e : entries_) {
        if (e.host == host && e.user == user) return &e.password;
    }
    return nullptr;
}

void LoginBook::remember(std::string_view host, std::string_view user, std::string_view password) {
    if (host.empty() || password.empty()) return;
    for (Entry& e : entries_) {
        if (e.host != host || e.user != user) continue;
        if (e.password == password) return;
        e.password = password;
        save();
        return;
    }
    entries_.push_back({std::string(host), std::string(user), std::string(password)});
    save();
}

void LoginBook::forget(size_t index) {
    if (index >= entries_.size()) return;
    entries_.erase(entries_.begin() + static_cast<ptrdiff_t>(index));
    save();
}

std::string LoginBook::make_password() {
    static constexpr char kChars[] = "abcdefghijkmnpqrstuvwxyzABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    uint8_t raw[14]{};
    const int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    const bool ok = fd >= 0 && read(fd, raw, sizeof(raw)) == static_cast<ssize_t>(sizeof(raw));
    if (fd >= 0) close(fd);
    if (!ok) return {};
    std::string out;
    for (const uint8_t b : raw) out += kChars[b % (sizeof(kChars) - 1u)];
    return out;
}

void LoginBook::save() const {
    if (path_.empty()) return;
    for (size_t i = 1; i < path_.size(); ++i) {
        if (path_[i] == '/' && mkdir(path_.substr(0, i).c_str(), 0755) != 0 && errno != EEXIST) return;
    }
    std::string out;
    for (const Entry& e : entries_) out += e.host + "\t" + e.user + "\t" + e.password + "\n";
    const std::string tmp = path_ + ".tmp";
    unlink(tmp.c_str());
    const int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) return;
    const bool ok = write(fd, out.data(), out.size()) == static_cast<ssize_t>(out.size());
    if (close(fd) == 0 && ok) std::rename(tmp.c_str(), path_.c_str());
}

}  // namespace ss
