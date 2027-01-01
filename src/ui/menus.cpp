#include "ui/menus.hpp"

#include "game/logins.hpp"
#include "net/chat_json.hpp"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <sys/stat.h>

namespace ss {

namespace {

const std::string kSec = "\xC2\xA7";

std::string key_label(const WaylandWindow& window, uint32_t code) {
    if (const char* n = fixed_key_name(code)) return n;
    std::string s = window.key_symbol(code);
    return s.empty() ? "Key " + std::to_string(code) : s;
}

bool contains_ci(std::string_view hay, std::string_view needle) {
    auto low = [](char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c; };
    return std::search(hay.begin(), hay.end(), needle.begin(), needle.end(), [&](char a, char b) { return low(a) == low(b); }) != hay.end();
}

}  // namespace

bool parse_address(std::string_view s, std::string& host, uint16_t& port) {
    while (!s.empty() && s.front() == ' ') s.remove_prefix(1);
    while (!s.empty() && s.back() == ' ') s.remove_suffix(1);
    port = 25565;
    std::string_view tail;
    if (!s.empty() && s.front() == '[') {
        const size_t end = s.find(']');
        if (end == std::string_view::npos) return false;
        host = s.substr(1, end - 1);
        tail = s.substr(end + 1);
    } else if (const size_t colon = s.find(':'); colon != std::string_view::npos && s.find(':', colon + 1) == std::string_view::npos) {
        host = s.substr(0, colon);
        tail = s.substr(colon);
    } else {
        host = s;
    }
    if (!tail.empty()) {
        if (tail.front() != ':') return false;
        const std::string digits(tail.substr(1));
        char* end = nullptr;
        const unsigned long p = std::strtoul(digits.c_str(), &end, 10);
        if (digits.empty() || *end != '\0' || p < 1 || p > 65535) return false;
        port = static_cast<uint16_t>(p);
    }
    return !host.empty() && host.find(' ') == std::string::npos;
}

void Menus::init(const Config& cfg) {
    servers_.clear();
    load_servers_dat(cfg.servers_dat_path, servers_);
    from_dat_ = servers_.size();
    const size_t slash = cfg.settings_path.rfind('/');
    servers_path_ = slash == std::string::npos ? std::string() : cfg.settings_path.substr(0, slash) + "/servers.txt";
    if (FILE* f = servers_path_.empty() ? nullptr : std::fopen(servers_path_.c_str(), "rb")) {
        char line[512];
        while (std::fgets(line, sizeof(line), f)) {
            // address<TAB>name
            std::string l(line);
            while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
            const size_t tab = l.find('\t');
            ServerEntry e;
            if (!parse_address(std::string_view(l).substr(0, tab), e.host, e.port)) continue;
            e.name = tab == std::string::npos ? e.host : l.substr(tab + 1);
            servers_.push_back(std::move(e));
        }
        std::fclose(f);
    }
    if (servers_.empty()) servers_.push_back({"Local test server", "127.0.0.1", 25565});
    name_.max_len = 64;
    address_.max_len = 128;
    user_.max_len = 16;
    search_.max_len = 30;
    for (TextEdit& l : sign_line_) l.max_len = 15;
}

void Menus::save_servers() const {
    if (servers_path_.empty()) return;
    for (size_t i = 1; i < servers_path_.size(); ++i) {
        if (servers_path_[i] == '/') mkdir(servers_path_.substr(0, i).c_str(), 0755);
    }
    const std::string tmp = servers_path_ + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) return;
    for (size_t i = from_dat_; i < servers_.size(); ++i) {
        const ServerEntry& e = servers_[i];
        const bool v6 = e.host.find(':') != std::string::npos;
        std::fprintf(f, "%s%s%s:%u\t%s\n", v6 ? "[" : "", e.host.c_str(), v6 ? "]" : "", e.port, e.name.c_str());
    }
    if (std::fclose(f) == 0) std::rename(tmp.c_str(), servers_path_.c_str());
}

void Menus::show(Screen s) {
    if (s != screen_) {
        from_menu_ = screen_ != Screen::None;
        revealed_ = -1;
        scroll_ = 0.0f;
        key_sel_ = -1;
        binding_ = -1;
        picking_ = nullptr;
        confirm_reset_ = false;
        opened_ns_ = 0;
        dragging_ = -1;
    }
    if (s == Screen::Settings || s == Screen::Controls || s == Screen::HudEditor || s == Screen::Servers || s == Screen::EditServer || s == Screen::DirectConnect || s == Screen::Account) {
        if (s != screen_) parent_ = screen_;
    } else {
        parent_ = Screen::None;
    }
    if (s == Screen::Servers) pinger_.forget_all();
    if (s == Screen::SignEditor) {
        for (TextEdit& l : sign_line_) l.clear();
        focus_ = 0;
    }
    if (s == Screen::DirectConnect) {
        focus_ = 0;
        address_.set(last_host_.empty() ? std::string() : last_host_ + (last_port_ == 25565 ? "" : ":" + std::to_string(last_port_)));
    }
    if (s == Screen::Settings) search_.clear();
    screen_ = s;
}

void Menus::back(MenuContext& c) {
    Screen to = parent_;
    if (screen_ == Screen::EditServer || screen_ == Screen::DirectConnect) to = Screen::Servers;
    if (to == Screen::None && !c.online) to = Screen::Title;
    if (to == screen_) to = Screen::None;
    show(to);
    // Going back must not make the two screens each other's parent
    parent_ = to == Screen::Title || to == Screen::None ? Screen::None : c.online ? Screen::Pause : Screen::Title;
}

bool Menus::wants_text() const {
    return screen_ == Screen::Settings || screen_ == Screen::EditServer || screen_ == Screen::DirectConnect || screen_ == Screen::SignEditor || ((screen_ == Screen::Servers || screen_ == Screen::Title || screen_ == Screen::Account) && focus_ == 9);
}

void Menus::disconnected(const std::string& reason) {
    reason_ = reason;
    show(Screen::Disconnected);
}

void Menus::connecting(const std::string& host, uint16_t port) {
    last_host_ = host;
    last_port_ = port;
}

void Menus::select_server(const std::string& host, uint16_t port) {
    for (size_t i = 0; i < servers_.size(); ++i) {
        if (servers_[i].host == host && servers_[i].port == port) {
            server_sel_ = static_cast<int>(i);
            return;
        }
    }
    servers_.insert(servers_.begin(), ServerEntry{host, host, port});
    ++from_dat_;
    server_sel_ = 0;
}

void Menus::backdrop(MenuContext& c, bool solid) {
    // GuiScreen.drawDefaultBackground over the world, lighter over the main menu's landscape
    if (!c.online && c.scenery) c.ui.hud.push_gradient(0.0f, 0.0f, c.ui.w, c.ui.h, screen_ == Screen::Title ? 0x30000000u : 0x90101010u, screen_ == Screen::Title ? 0x90000000u : 0xB0101010u);
    else if (solid || !c.online) c.ui.hud.push_rect(0.0f, 0.0f, c.ui.w, c.ui.h, 0xFF1A1512u);
    else c.ui.hud.push_gradient(0.0f, 0.0f, c.ui.w, c.ui.h, 0xB0101010u, 0xC8101010u);
    content_from_ = c.ui.hud.mark();
}

void Menus::max_scroll(float content, float view) {
    scroll_ = std::clamp(scroll_, 0.0f, std::max(0.0f, content - view));
}

void Menus::join(const ServerEntry& e, MenuActions& out) {
    out.connect = true;
    out.host = e.host;
    out.port = e.port;
}

void Menus::frame(MenuContext& c, HudWidgets& widgets, MenuActions& out) {
    if (opened_ns_ == 0) opened_ns_ = c.now_ns;
    const float t = c.cfg.smooth_ui ? std::min(1.0f, static_cast<float>(c.now_ns - opened_ns_) * 5.5e-9f) : 1.0f;
    const bool whole = !from_menu_;
    const size_t from = content_from_ = c.ui.hud.mark();
    struct Glide {
        Menus& m;
        MenuContext& c;
        float t;
        bool whole;
        size_t from;
        ~Glide() {
            if (t >= 1.0f) return;
            // The background fades, what is on it also rises into place
            const float gone = (1.0f - t) * (1.0f - t) * (1.0f - t), cx = c.ui.w * 0.5f, cy = c.ui.h * 0.5f;
            c.ui.hud.animate(m.content_from_, 1.0f - 0.05f * gone, cx, cy, 0.0f, 10.0f * c.ui.k() * gone, whole ? 1.0f : 1.0f - gone);
            if (whole) c.ui.hud.animate(from, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f - gone);
        }
    } glide{*this, c, t, whole, from};
    switch (screen_) {
        case Screen::None: break;
        case Screen::Title: title(c, out); break;
        case Screen::Account: account(c, out); break;
        case Screen::Pause: pause(c, out); break;
        case Screen::Settings: settings(c, out); break;
        case Screen::Controls: controls(c, out); break;
        case Screen::Servers: server_list(c, out); break;
        case Screen::EditServer: edit_server(c); break;
        case Screen::DirectConnect: direct_connect(c, out); break;
        case Screen::Connecting:
        case Screen::Disconnected: disconnected_screen(c, out); break;
        case Screen::Death: death(c, out); break;
        case Screen::HudEditor: hud_editor(c, widgets, out); break;
        case Screen::SignEditor: sign_editor(c, out); break;
    }
}

void Menus::player_name(MenuContext& c, const UiRect& uf, MenuActions& out) {
    Ui& ui = c.ui;
    if (focus_ != 9) user_.set(c.cfg.username);
    const bool typed = focus_ == 9;
    if (ui.take_click(uf)) focus_ = 9;
    else if (typed && std::any_of(ui.clicks.begin(), ui.clicks.end(), [](const MouseEvent& e) { return e.pressed; })) focus_ = 0;
    if (focus_ == 9) {
        const bool finish = ui.take_key(KEY_ENTER) || ui.take_key(KEY_ESC);
        ui.type_into(user_, c.window);
        ui.keys.clear();
        if (is_valid_username(user_.text) && user_.text != c.cfg.username) {
            c.cfg.username = user_.text;
            c.cfg.username_chosen = true;
            out.config_changed = true;
        }
        if (finish) focus_ = 0;
    }
    ui.field(uf, user_, focus_ == 9, c.now_ns, "Player name");
    if (focus_ == 9 && !is_valid_username(user_.text)) ui.tip = "3 to 16 letters, digits or _";
}

void Menus::title(MenuContext& c, MenuActions& out) {
    Ui& ui = c.ui;
    backdrop(c, true);
    const float k = ui.k(), bw = 204.0f * k, half = 100.0f * k, bh = 20.0f * k, step = 24.0f * k;
    const float x = std::floor((ui.w - bw) * 0.5f);
    float y = std::floor(ui.h * 0.5f - 46.0f * k);

    // The name, with a splash that breathes like vanilla's
    const float big = 4.0f * k, name_w = ui.hud.text_width("SlipperSteve2", big);
    const float nx = std::floor((ui.w - name_w) * 0.5f), ny = std::max(14.0f * k, y - 76.0f * k);
    ui.hud.push_text(nx + k, ny + 2.0f * k, big, 0xB0000000u, "SlipperSteve2", false);
    ui.hud.push_text(nx, ny, big, 0xFFFFFFFFu, "\xC2\xA7" "fSlipper\xC2\xA7" "bSteve2");
    static constexpr const char* kSplash[] = {"Now with knees!", "Runs on a potato!", "Hold the middle mouse button!", "F10 for a clean view!", "Also try sleeping!", "Steve, but slippery!",
                                              "No Java was harmed!", "Gold outline = saturation!", "Your items glide!", "Written for Bed Wars!"};
    if (splash_ == 0) splash_ = 1 + static_cast<size_t>(c.now_ns / 1000u) % std::size(kSplash);
    const float beat = 1.8f - 0.06f * std::fabs(std::sin(static_cast<float>(c.now_ns % 1000000000ULL) * 1e-9f * 6.2831853f));
    const char* splash = kSplash[splash_ - 1];
    const float sw = ui.hud.text_width(splash, k * beat * 0.7f);
    ui.hud.push_text(std::floor((ui.w - sw) * 0.5f), ny + 38.0f * k, k * beat * 0.7f, 0xFF00FFFFu, splash);

    // Straight back to where you played last
    std::string host;
    uint16_t port = 25565;
    const bool again = parse_address(c.cfg.last_server, host, port);
    std::string label = "Play";
    if (again) {
        label = host;
        for (const ServerEntry& e : servers_) {
            if (e.host == host && e.port == port) label = strip_mc_formatting(e.name);
        }
        label = "Play on " + label;
    }
    if (ui.button({x, y, bw, bh}, label, true, again ? "The server you played on last." : "Pick a server first.")) {
        if (!again) return show(Screen::Servers);
        out.connect = true;
        out.host = host;
        out.port = port;
        return;
    }
    y += step;
    if (ui.button({x, y, half, bh}, "Servers")) return show(Screen::Servers);
    if (ui.button({x + bw - half, y, half, bh}, "Direct Connect")) return show(Screen::DirectConnect);
    y += step;
    if (ui.button({x, y, half, bh}, "Settings...")) return show(Screen::Settings);
    if (ui.button({x + bw - half, y, half, bh}, "Controls...")) return show(Screen::Controls);
    y += step;
    const int preset = current_preset(c.cfg);
    static constexpr const char* kPresets[] = {"Fastest", "Balanced", "Prettiest"};
    static constexpr const char* kTips[] = {"No shadows and few effects, for the most FPS.", "Shadows and effects that this laptop can carry.", "Everything on. Needs a stronger GPU."};
    if (ui.button({x, y, bw, bh}, std::string("Graphics: ") + (preset < 0 ? "Custom" : kPresets[preset]), true, preset < 0 ? "Your own mix. A click goes back to the presets." : kTips[preset])) {
        apply_preset(c.cfg, (preset + 1) % 3);
        out.config_changed = true;
    }
    y += step + 4.0f * k;
    if (ui.button({x, y, half, bh}, "Account...")) return show(Screen::Account);
    if (ui.button({x + bw - half, y, half, bh}, "Quit Game")) out.quit = true;

    ui.text(8.0f * k, 9.0f * k, "Playing as");
    player_name(c, {8.0f * k + ui.hud.text_width("Playing as ", k), 5.0f * k, 104.0f * k, 16.0f * k}, out);
    ui.text(2.0f * k, ui.h - 10.0f * k, "Minecraft 1.8.9", 0xFFD0D0D0u);
    const std::string hint = "F11 fullscreen";
    ui.text(ui.w - ui.hud.text_width(hint, k) - 2.0f * k, ui.h - 10.0f * k, hint, 0xFFD0D0D0u);
    ui.take_key(KEY_ESC);
    if (ui.take_key(KEY_ENTER)) {
        if (!again) return show(Screen::Servers);
        out.connect = true;
        out.host = host;
        out.port = port;
        return;
    }
    if (!ui.tip.empty()) ui.tooltip({ui.tip}, ui.mx, ui.my);
}

void Menus::account(MenuContext& c, MenuActions& out) {
    Ui& ui = c.ui;
    backdrop(c, false);
    const float k = ui.k(), pw = std::min(320.0f * k, ui.w - 16.0f * k), x = std::floor((ui.w - pw) * 0.5f), row = 22.0f * k;
    ui.centered(ui.w * 0.5f, 10.0f * k, "Account");
    float y = 30.0f * k;
    ui.text(x, y + 5.0f * k, "Player name");
    player_name(c, {x + pw - 140.0f * k, y, 140.0f * k, 18.0f * k}, out);
    y += row + 2.0f * k;
    ui.text(x, y + 6.0f * k, "Log in and register automatically");
    bool& on = c.cfg.auto_login;
    if (ui.button({x + pw - 50.0f * k, y, 50.0f * k, 20.0f * k}, kSec + (on ? "aON" : "cOFF"), true, "For servers that ask for /login or /register in chat.")) {
        on = !on;
        out.config_changed = true;
    }
    y += row + 8.0f * k;
    ui.text(x, y, kSec + "lSaved passwords");
    y += 14.0f * k;
    const float top = y, bottom = ui.h - 40.0f * k, view = bottom - top;
    ui.hud.push_rect(x - 4.0f * k, top - 2.0f * k, pw + 8.0f * k, view + 4.0f * k, 0x80000000u);
    const size_t n = c.logins ? c.logins->entries().size() : 0u;
    scroll_ += static_cast<float>(ui.scroll) * row;
    max_scroll(static_cast<float>(n) * row, view);
    for (size_t i = 0; i < n; ++i) {
        const LoginBook::Entry& e = c.logins->entries()[i];
        const float ry = std::floor(top + static_cast<float>(i) * row - scroll_);
        if (ry < top - 1.0f || ry + 20.0f * k > bottom + 1.0f) continue;
        const bool open = revealed_ == static_cast<int>(i);
        ui.text(x, ry + 6.0f * k, ui.fitted(e.host + kSec + "7  " + e.user + "  " + kSec + "e" + (open ? e.password : std::string("********")), pw - 170.0f * k));
        if (ui.button({x + pw - 164.0f * k, ry, 50.0f * k, 20.0f * k}, open ? "Hide" : "Show")) revealed_ = open ? -1 : static_cast<int>(i);
        if (ui.button({x + pw - 110.0f * k, ry, 50.0f * k, 20.0f * k}, "Copy")) c.window.set_clipboard_text(e.password);
        if (ui.button({x + pw - 56.0f * k, ry, 56.0f * k, 20.0f * k}, "Forget", true, "Only forgets it here. The account on the server stays.")) {
            c.logins->forget(i);
            revealed_ = -1;
            break;
        }
    }
    if (n == 0) ui.centered(ui.w * 0.5f, top + 12.0f * k, "None yet. Log in on a server once and it is remembered.", 0xFFA0A0A0u);
    if (ui.button({std::floor((ui.w - 200.0f * k) * 0.5f), ui.h - 28.0f * k, 200.0f * k, 20.0f * k}, "Done") || ui.take_key(KEY_ESC)) return back(c);
    if (!ui.tip.empty()) ui.tooltip({ui.tip}, ui.mx, ui.my);
}

void Menus::pause(MenuContext& c, MenuActions& out) {
    Ui& ui = c.ui;
    backdrop(c, false);
    const float k = ui.k(), bw = 204.0f * k, half = 100.0f * k, bh = 20.0f * k, step = 24.0f * k;
    const float x = std::floor((ui.w - bw) * 0.5f);
    float y = std::floor(ui.h * 0.5f - 72.0f * k);
    ui.centered(ui.w * 0.5f, y - 22.0f * k, "Game Menu");
    if (ui.button({x, y, bw, bh}, "Back to Game") || ui.take_key(KEY_ESC)) {
        close();
        return;
    }
    y += step;
    if (ui.button({x, y, half, bh}, "Settings...")) return show(Screen::Settings);
    if (ui.button({x + bw - half, y, half, bh}, "Controls...")) return show(Screen::Controls);
    y += step;
    if (ui.button({x, y, half, bh}, "Move HUD Parts")) return show(Screen::HudEditor);
    if (ui.button({x + bw - half, y, half, bh}, "Best FPS", true, "One click: turns off everything that costs FPS without helping in a fight.")) {
        apply_best_fps(c.cfg);
        out.config_changed = true;
    }
    y += step;
    if (ui.button({x, y, bw, bh}, "Server List")) return show(Screen::Servers);
    y += step;
    if (ui.button({x, y, bw, bh}, "Disconnect")) {
        out.disconnect = true;
        return;
    }
    y += step;
    if (ui.button({x, y, bw, bh}, "Quit Game")) out.quit = true;
}

void Menus::settings(MenuContext& c, MenuActions& out) {
    Ui& ui = c.ui;
    backdrop(c, false);
    const float k = ui.k();
    const float bw = std::min(200.0f * k, std::floor((ui.w - 30.0f * k) * 0.5f)), bh = 20.0f * k, step = 24.0f * k;
    const float x0 = std::floor(ui.w * 0.5f - bw - 3.0f * k), x1 = std::floor(ui.w * 0.5f + 3.0f * k);
    ui.text(x0, 8.0f * k, "Settings");
    const UiRect sf{x1 + bw - 110.0f * k, 4.0f * k, 110.0f * k, 16.0f * k};
    if (picking_) {
        color_picker(c, out);
        return;
    }
    if (ui.take_key(KEY_ESC)) {
        if (!search_.text.empty()) search_.clear();
        else return back(c);
    }

    // Keys of the old graphics menu: pages with PgUp/PgDn, options with the arrows
    const int pages = static_cast<int>(kOptPageCount);
    auto turn = [&](int d) {
        page_ = static_cast<OptPage>((static_cast<int>(page_) + d + pages) % pages);
        scroll_ = 0.0f;
        key_sel_ = -1;
        ui.clicked_something = true;
    };
    if (ui.take_key(KEY_PAGEDOWN)) turn(1);
    if (ui.take_key(KEY_PAGEUP)) turn(-1);

    std::vector<const Option*> shown;
    for (const Option& o : all_options()) {
        if (search_.text.empty() ? o.page == page_ : (contains_ci(o.label, search_.text) || contains_ci(o.key, search_.text))) shown.push_back(&o);
    }
    const int n = static_cast<int>(shown.size());
    if (n > 0) {
        if (ui.take_key(KEY_DOWN)) key_sel_ = (key_sel_ + 1) % n;
        if (ui.take_key(KEY_UP)) key_sel_ = (std::max(key_sel_, 0) + n - 1) % n;
        if (key_sel_ >= n) key_sel_ = -1;
        if (key_sel_ >= 0 && search_.text.empty()) {
            const int d = ui.take_key(KEY_RIGHT) || ui.take_key(KEY_ENTER) ? 1 : ui.take_key(KEY_LEFT) ? -1 : 0;
            if (d != 0) {
                step_option(*shown[static_cast<size_t>(key_sel_)], c.cfg, d);
                out.config_changed = true;
                ui.clicked_something = true;
            }
        }
    }
    const std::string before = search_.text;
    ui.type_into(search_, c.window);
    if (search_.text != before) {
        scroll_ = 0.0f;
        key_sel_ = -1;
    }
    ui.field(sf, search_, true, c.now_ns, "Type to search");

    // Long names get wider tabs
    float names = 0.0f;
    for (int i = 0; i < pages; ++i) names += ui.hud.text_width(kOptPageNames[i], k);
    const float pad = std::max(4.0f * k, (x1 + bw - x0 - names) / static_cast<float>(pages));
    float tab_x = x0;
    for (int i = 0; i < pages; ++i) {
        const float tab_w = std::floor(ui.hud.text_width(kOptPageNames[i], k) + pad);
        const UiRect t{std::floor(tab_x), 24.0f * k, tab_w - k, 16.0f * k};
        tab_x += tab_w;
        const bool on = search_.text.empty() && static_cast<int>(page_) == i;
        const bool hover = t.has(ui.mx, ui.my);
        ui.hud.push_rect(t.x, t.y, t.w, t.h, on ? 0xC0806040u : hover ? 0x80606060u : 0x80202020u);
        const std::string label = ui.fitted(kOptPageNames[i], t.w - 4.0f * k);
        ui.centered(t.x + t.w * 0.5f, t.y + 4.0f * k, label, on ? 0xFFFFFFFFu : 0xFFB0B0B0u);
        if (ui.take_click(t)) {
            search_.clear();
            page_ = static_cast<OptPage>(i);
            scroll_ = 0.0f;
            key_sel_ = -1;
            return;
        }
    }

    const float top = 46.0f * k, bottom = ui.h - 54.0f * k, view = bottom - top;
    scroll_ += static_cast<float>(ui.scroll) * step;
    if (key_sel_ >= 0) {
        const float ky = static_cast<float>(key_sel_ / 2) * step;
        scroll_ = std::clamp(scroll_, ky + bh - view, ky);
    }
    max_scroll(static_cast<float>((n + 1) / 2) * step, view);
    for (int i = 0; i < n; ++i) {
        const Option& o = *shown[static_cast<size_t>(i)];
        const UiRect r{i % 2 == 0 ? x0 : x1, std::floor(top + static_cast<float>(i / 2) * step - scroll_), bw, bh};
        if (r.y < top - 1.0f || r.y + r.h > bottom + 1.0f) continue;  // whole rows only, there is no clipping
        const std::string value = option_display(o, c.cfg);
        const std::string label = std::string(o.label) + ": " + value;
        bool changed = false;
        if (o.type == Option::INT || o.type == Option::FLOAT) {
            float t = option_fraction(o, c.cfg);
            if (ui.slider(r, label, t, o.tip)) {
                set_option_fraction(o, c.cfg, t);
                changed = true;
            }
        } else if (o.type == Option::COLOR) {
            if (ui.button(r, label, true, o.tip)) {
                picking_ = &o;
                return;
            }
            ui.hud.push_rect(r.x + 5.0f * k, r.y + 5.0f * k, 10.0f * k, 10.0f * k, 0xFF000000u);
            ui.hud.push_rect(r.x + 6.0f * k, r.y + 6.0f * k, 8.0f * k, 8.0f * k, hud_rgb(c.cfg.*(o.c)));
        } else if (ui.button(r, o.type == Option::BOOL ? std::string(o.label) + ": " + kSec + (value == "ON" ? "a" : "c") + value : label, true, o.tip)) {
            step_option(o, c.cfg, 1);
            changed = true;
        }
        if (ui.take_click(r, BTN_RIGHT)) {
            if (ui.shift) {
                set_option(o, c.cfg, option_value(o, Config{}));
            } else {
                step_option(o, c.cfg, -1);
            }
            changed = true;
        }
        if (i == key_sel_) ui.hud.push_border(r.x - k, r.y - k, r.w + 2.0f * k, r.h + 2.0f * k, k, 0xFFFFFFFFu);
        out.config_changed |= changed;
    }
    if (n == 0) ui.centered(ui.w * 0.5f, top + 20.0f * k, "Nothing found", 0xFFA0A0A0u);
    const float content = static_cast<float>((n + 1) / 2) * step;
    if (content > view) {
        const float bar = std::max(16.0f * k, view * view / content), sx = x1 + bw + 4.0f * k;
        ui.hud.push_rect(sx, top, 4.0f * k, view, 0x80000000u);
        ui.hud.push_rect(sx, top + (view - bar) * scroll_ / (content - view), 4.0f * k, bar, 0xFFC0C0C0u);
    }

    const float fy = ui.h - 46.0f * k;
    ui.centered(ui.w * 0.5f, fy, ui.fitted(ui.tip.empty() ? "Right click: previous value. Shift + right click: default value." : ui.tip, ui.w - 20.0f * k), 0xFFA0A0A0u);
    const float w3 = std::floor((x1 + bw - x0 - 8.0f * k) / 3.0f), by = ui.h - 28.0f * k;
    if (ui.button({x0, by, w3, bh}, confirm_reset_ ? "Click again to reset all" : "Reset settings")) {
        if (confirm_reset_) {
            const Config def;
            for (const Option& o : all_options()) set_option(o, c.cfg, option_value(o, def));
            c.cfg.bloom_explicit = false;
            out.config_changed = true;
        }
        confirm_reset_ = !confirm_reset_;
    }
    if (ui.button({x0 + w3 + 4.0f * k, by, w3, bh}, "Controls...")) return show(Screen::Controls);
    if (ui.button({x0 + 2.0f * (w3 + 4.0f * k), by, w3, bh}, "Done")) back(c);
}

void Menus::color_picker(MenuContext& c, MenuActions& out) {
    Ui& ui = c.ui;
    const Option& o = *picking_;
    uint32_t& rgb = c.cfg.*(o.c);
    const float k = ui.k(), pw = 220.0f * k, x = std::floor((ui.w - pw) * 0.5f);
    float y = std::floor(ui.h * 0.5f - 80.0f * k);
    ui.hud.push_rect(x - 8.0f * k, y - 8.0f * k, pw + 16.0f * k, 172.0f * k, 0xE0181818u);
    ui.centered(ui.w * 0.5f, y, std::string(o.label) + "  " + option_value(o, c.cfg));
    y += 14.0f * k;
    ui.hud.push_rect(x, y, pw, 22.0f * k, 0xFF000000u);
    ui.hud.push_rect(x + k, y + k, pw - 2.0f * k, 20.0f * k, hud_rgb(rgb));
    y += 28.0f * k;
    constexpr const char* kNames[3] = {"Red", "Green", "Blue"};
    for (int i = 0; i < 3; ++i) {
        const uint32_t sh = 16u - 8u * static_cast<uint32_t>(i);
        float t = static_cast<float>((rgb >> sh) & 255u) / 255.0f;
        if (ui.slider({x, y, pw, 20.0f * k}, std::string(kNames[i]) + ": " + std::to_string((rgb >> sh) & 255u), t)) {
            rgb = (rgb & ~(255u << sh)) | (static_cast<uint32_t>(t * 255.0f + 0.5f) << sh);
            out.config_changed = true;
        }
        y += 24.0f * k;
    }
    for (int i = 0; i < 11; ++i) {
        // The bright text colors, black and gray as shortcuts
        static constexpr uint32_t kQuick[11] = {0xFFFFFF, 0xAAAAAA, 0x000000, 0xFF5555, 0xFFAA00, 0xFFFF55, 0x55FF55, 0x55FFFF, 0x5555FF, 0xFF55FF, 0x8040CC};
        const UiRect r{x + static_cast<float>(i) * 20.0f * k, y, 18.0f * k, 14.0f * k};
        ui.hud.push_rect(r.x, r.y, r.w, r.h, r.has(ui.mx, ui.my) ? 0xFFFFFFFFu : 0xFF000000u);
        ui.hud.push_rect(r.x + k, r.y + k, r.w - 2.0f * k, r.h - 2.0f * k, hud_rgb(kQuick[i]));
        if (ui.take_click(r)) {
            rgb = kQuick[i];
            out.config_changed = true;
        }
    }
    y += 20.0f * k;
    if (ui.button({x, y, pw, 20.0f * k}, "Done") || ui.take_key(KEY_ESC) || ui.take_key(KEY_ENTER)) picking_ = nullptr;
}

void Menus::controls(MenuContext& c, MenuActions& out) {
    Ui& ui = c.ui;
    backdrop(c, false);
    const float k = ui.k(), pw = std::min(320.0f * k, ui.w - 20.0f * k), x = std::floor((ui.w - pw) * 0.5f), row = 22.0f * k;
    ui.centered(ui.w * 0.5f, 10.0f * k, "Controls");
    Keybinds& keys = c.cfg.keys;
    if (binding_ >= 0) {
        for (const KeyEvent& e : ui.keys) {
            if (!e.pressed || e.repeat) continue;
            // Escape clears, as in vanilla
            keys.code[static_cast<size_t>(binding_)] = e.evdev_code == KEY_ESC ? uint16_t{0} : static_cast<uint16_t>(e.evdev_code);
            binding_ = -1;
            out.config_changed = true;
            break;
        }
        for (MouseEvent& e : ui.clicks) {
            if (!e.pressed || binding_ < 0) continue;
            keys.code[static_cast<size_t>(binding_)] = static_cast<uint16_t>(e.button);
            e.pressed = false;
            binding_ = -1;
            out.config_changed = true;
        }
        ui.keys.clear();
    } else if (ui.take_key(KEY_ESC)) {
        return back(c);
    }
    const float top = 28.0f * k, bottom = ui.h - 36.0f * k, view = bottom - top;
    scroll_ += static_cast<float>(ui.scroll) * row * 2.0f;
    std::vector<int> order;  // action, or -1 - first action of a group for its heading
    std::vector<std::string_view> groups;
    for (const ActionInfo& a : kActions) {
        if (std::find(groups.begin(), groups.end(), a.group) == groups.end()) groups.push_back(a.group);
    }
    for (const std::string_view g : groups) {
        bool first = true;
        for (size_t i = 0; i < kActionCount; ++i) {
            if (g != kActions[i].group) continue;
            if (first) order.push_back(-1 - static_cast<int>(i));
            first = false;
            order.push_back(static_cast<int>(i));
        }
    }
    max_scroll(static_cast<float>(order.size()) * row, view);
    for (size_t i = 0; i < order.size(); ++i) {
        const float y = std::floor(top + static_cast<float>(i) * row - scroll_);
        if (y < top - 1.0f || y + 20.0f * k > bottom + 1.0f) continue;
        if (order[i] < 0) {
            ui.centered(ui.w * 0.5f, y + 9.0f * k, kSec + "l" + kActions[static_cast<size_t>(-1 - order[i])].group);
            continue;
        }
        const size_t a = static_cast<size_t>(order[i]);
        const Action act = static_cast<Action>(a);
        ui.text(x, y + 6.0f * k, kActions[a].label);
        std::string label = key_label(c.window, keys.code[a]);
        if (binding_ == order[i]) label = "> " + kSec + "e" + label + kSec + "r <";
        else if (keys.conflicts(act)) label = kSec + "c" + label;
        if (ui.button({x + pw - 126.0f * k, y, 75.0f * k, 20.0f * k}, label, true, keys.conflicts(act) ? "This key is used more than once." : "") && binding_ < 0) {
            binding_ = order[i];
        }
        if (ui.button({x + pw - 48.0f * k, y, 48.0f * k, 20.0f * k}, "Reset", keys.code[a] != kActions[a].code)) {
            keys.code[a] = kActions[a].code;
            out.config_changed = true;
        }
    }
    const float by = ui.h - 28.0f * k, bw = std::floor((pw - 4.0f * k) * 0.5f);
    if (ui.button({x, by, bw, 20.0f * k}, "Reset all keys")) {
        keys.reset();
        out.config_changed = true;
    }
    if (ui.button({x + bw + 4.0f * k, by, bw, 20.0f * k}, "Done")) back(c);
}

void Menus::server_list(MenuContext& c, MenuActions& out) {
    Ui& ui = c.ui;
    backdrop(c, false);
    const float k = ui.k(), pw = std::min(340.0f * k, ui.w - 16.0f * k), x = std::floor((ui.w - pw) * 0.5f), row = 36.0f * k;
    ui.centered(ui.w * 0.5f, 10.0f * k, "Play Multiplayer");
    const int n = static_cast<int>(servers_.size());
    server_sel_ = std::clamp(server_sel_, 0, std::max(0, n - 1));

    // Name of the player, right where a game is started
    const UiRect uf{x + pw - 104.0f * k, 5.0f * k, 104.0f * k, 16.0f * k};
    player_name(c, uf, out);

    if (ui.take_key(KEY_ESC) || (ui.take_key(KEY_F6) && c.online)) {
        return back(c);
    }
    if (n > 0) {
        if (ui.take_key(KEY_UP)) server_sel_ = (server_sel_ + n - 1) % n;
        if (ui.take_key(KEY_DOWN)) server_sel_ = (server_sel_ + 1) % n;
        if (ui.take_key(KEY_ENTER) || ui.take_key(KEY_KPENTER)) return join(servers_[static_cast<size_t>(server_sel_)], out);
        for (uint32_t d = 0; d < 9u && static_cast<int>(d) < n; ++d) {
            if (ui.take_key(KEY_1 + d)) return join(servers_[d], out);
        }
    }

    const float top = 28.0f * k, bottom = ui.h - 58.0f * k, view = bottom - top;
    scroll_ += static_cast<float>(ui.scroll) * row;
    max_scroll(static_cast<float>(n) * row, view);
    ui.hud.push_rect(0.0f, top - 2.0f * k, ui.w, view + 4.0f * k, 0x80000000u);
    for (int i = 0; i < n; ++i) {
        const ServerEntry& e = servers_[static_cast<size_t>(i)];
        const UiRect r{x, std::floor(top + static_cast<float>(i) * row - scroll_), pw, row - 2.0f * k};
        if (r.y < top - 1.0f || r.y + r.h > bottom + 1.0f) continue;
        pinger_.request(e.host, e.port);
        ServerStatus st;
        pinger_.get(e.host, e.port, st);
        if (i == server_sel_) {
            ui.hud.push_rect(r.x - 2.0f * k, r.y - k, r.w + 4.0f * k, r.h + 2.0f * k, 0xFF808080u);
            ui.hud.push_rect(r.x - k, r.y, r.w + 2.0f * k, r.h, 0xFF000000u);
        } else if (r.has(ui.mx, ui.my)) {
            ui.hud.push_rect(r.x - k, r.y, r.w + 2.0f * k, r.h, 0x40FFFFFFu);
        }
        std::string right;
        uint32_t right_col = 0xFFAAAAAAu;
        if (st.state == ServerStatus::ONLINE) {
            right = std::to_string(st.online) + kSec + "8/" + kSec + "7" + std::to_string(st.max);
        } else if (st.state == ServerStatus::OFFLINE) {
            right = "No answer";
            right_col = 0xFF5555FFu;
        } else {
            right = "...";
        }
        const float bars_x = r.x + r.w - 12.0f * k;
        if (ui.hud.gui().has_sprites) {
            const int ms = st.ping_ms;
            const int bars = st.state != ServerStatus::ONLINE || ms < 0 ? 5 : ms < 150 ? 0 : ms < 300 ? 1 : ms < 600 ? 2 : ms < 1000 ? 3 : 4;
            ui.hud.push_sprite(static_cast<GuiAssets::Sprite>(GuiAssets::PING_5 + bars), bars_x, r.y + k, ui.s);
            if (ui.mx >= bars_x && r.has(ui.mx, ui.my) && ms >= 0) ui.tip = std::to_string(ms) + " ms";
        }
        const float rw = ui.hud.text_width(right, k);
        ui.text(bars_x - 4.0f * k - rw, r.y + 2.0f * k, right, right_col);
        ui.text(r.x + 3.0f * k, r.y + 2.0f * k, ui.fitted(std::to_string(i + 1) + ". " + e.name, r.w - rw - 26.0f * k));
        std::vector<std::string> motd;
        if (!st.motd.empty()) ui.hud.wrap_text(st.motd, r.w - 8.0f * k, k, motd);
        else motd.push_back(kSec + "8" + e.host + (e.port == 25565 ? "" : ":" + std::to_string(e.port)));
        for (size_t l = 0; l < std::min<size_t>(motd.size(), 2u); ++l) {
            ui.hud.push_text(r.x + 3.0f * k, r.y + (13.0f + 10.0f * static_cast<float>(l)) * k, k, 0xFF808080u, motd[l]);
        }
        if (st.state == ServerStatus::ONLINE && st.protocol != 47 && r.has(ui.mx, ui.my) && ui.tip.empty()) ui.tip = "Server version: " + strip_mc_formatting(st.version);
        if (ui.take_click(r)) {
            // A second click on the same server joins
            const bool twice = last_click_row_ == i && c.now_ns - last_click_ns_ < 400000000ULL;
            last_click_row_ = i;
            last_click_ns_ = c.now_ns;
            server_sel_ = i;
            if (twice) return join(e, out);
        }
    }

    const float w3 = std::floor((pw - 8.0f * k) / 3.0f), bh = 20.0f * k;
    float y = ui.h - 52.0f * k;
    const bool any = n > 0, own = any && server_sel_ >= static_cast<int>(from_dat_);
    if (ui.button({x, y, w3, bh}, "Join Server", any)) return join(servers_[static_cast<size_t>(server_sel_)], out);
    if (ui.button({x + w3 + 4.0f * k, y, w3, bh}, "Direct Connect")) return show(Screen::DirectConnect);
    if (ui.button({x + 2.0f * (w3 + 4.0f * k), y, w3, bh}, "Add Server")) {
        editing_ = -1;
        name_.set("Minecraft Server");
        address_.clear();
        show(Screen::EditServer);
        focus_ = 1;
        return;
    }
    y += 24.0f * k;
    const float w5 = std::floor((pw - 16.0f * k) / 5.0f);
    const char* why = own ? "" : "This one comes from Minecraft's own list. Edit it there.";
    if (ui.button({x, y, w5, bh}, "Edit", own, why)) {
        editing_ = server_sel_;
        const ServerEntry& e = servers_[static_cast<size_t>(server_sel_)];
        name_.set(e.name);
        address_.set(e.host + (e.port == 25565 ? "" : ":" + std::to_string(e.port)));
        show(Screen::EditServer);
        focus_ = 0;
        return;
    }
    if (ui.button({x + w5 + 4.0f * k, y, w5, bh}, "Delete", own, why)) {
        servers_.erase(servers_.begin() + server_sel_);
        save_servers();
        return;
    }
    if (ui.button({x + 2.0f * (w5 + 4.0f * k), y, w5, bh}, "Refresh")) pinger_.forget_all();
    if (ui.button({x + 3.0f * (w5 + 4.0f * k), y, w5, bh}, "Settings")) return show(Screen::Settings);
    if (ui.button({x + 4.0f * (w5 + 4.0f * k), y, w5, bh}, "Back")) return back(c);
    if (!ui.tip.empty()) ui.tooltip({ui.tip}, ui.mx, ui.my);
}

void Menus::edit_server(MenuContext& c) {
    Ui& ui = c.ui;
    backdrop(c, false);
    const float k = ui.k(), pw = 200.0f * k, x = std::floor((ui.w - pw) * 0.5f);
    float y = std::floor(ui.h * 0.25f);
    ui.centered(ui.w * 0.5f, y - 20.0f * k, editing_ < 0 ? "Add Server" : "Edit Server");
    TextEdit* fields[2] = {&name_, &address_};
    constexpr const char* kLabels[2] = {"Server Name", "Server Address"};
    if (ui.take_key(KEY_TAB)) focus_ ^= 1;
    ui.type_into(*fields[focus_ & 1], c.window);
    for (int i = 0; i < 2; ++i) {
        ui.text(x, y, kLabels[i], 0xFFA0A0A0u);
        const UiRect r{x, y + 12.0f * k, pw, 20.0f * k};
        if (ui.take_click(r)) focus_ = i;
        ui.field(r, *fields[i], (focus_ & 1) == i, c.now_ns);
        y += 42.0f * k;
    }
    ServerEntry e;
    const bool ok = parse_address(address_.text, e.host, e.port);
    if ((ui.button({x, y, pw, 20.0f * k}, "Done", ok) || (ok && (ui.take_key(KEY_ENTER) || ui.take_key(KEY_KPENTER))))) {
        e.name = name_.text.empty() ? e.host : name_.text;
        if (editing_ >= 0 && editing_ < static_cast<int>(servers_.size())) {
            servers_[static_cast<size_t>(editing_)] = e;
        } else {
            servers_.push_back(e);
            server_sel_ = static_cast<int>(servers_.size()) - 1;
        }
        save_servers();
        return back(c);
    }
    if (ui.button({x, y + 24.0f * k, pw, 20.0f * k}, "Cancel") || ui.take_key(KEY_ESC)) back(c);
}

void Menus::direct_connect(MenuContext& c, MenuActions& out) {
    Ui& ui = c.ui;
    backdrop(c, false);
    const float k = ui.k(), pw = 200.0f * k, x = std::floor((ui.w - pw) * 0.5f);
    float y = std::floor(ui.h * 0.3f);
    ui.centered(ui.w * 0.5f, y - 24.0f * k, "Direct Connect");
    ui.type_into(address_, c.window);
    ui.text(x, y, "Server Address", 0xFFA0A0A0u);
    ui.field({x, y + 12.0f * k, pw, 20.0f * k}, address_, true, c.now_ns);
    y += 46.0f * k;
    ServerEntry e;
    const bool ok = parse_address(address_.text, e.host, e.port);
    if (ui.button({x, y, pw, 20.0f * k}, "Join Server", ok) || (ok && (ui.take_key(KEY_ENTER) || ui.take_key(KEY_KPENTER)))) return join(e, out);
    if (ui.button({x, y + 24.0f * k, pw, 20.0f * k}, "Cancel") || ui.take_key(KEY_ESC)) back(c);
}

void Menus::disconnected_screen(MenuContext& c, MenuActions& out) {
    Ui& ui = c.ui;
    backdrop(c, true);
    const float k = ui.k(), pw = 200.0f * k, x = std::floor((ui.w - pw) * 0.5f);
    std::vector<std::string> lines;
    ui.hud.wrap_text(reason_, ui.w - 40.0f * k, k, lines);
    float y = std::floor(ui.h * 0.5f - (static_cast<float>(lines.size()) * 5.0f + 50.0f) * k);
    ui.centered(ui.w * 0.5f, y, "Connection Lost", 0xFFAAAAAAu);
    y += 20.0f * k;
    for (const std::string& l : lines) {
        ui.centered(ui.w * 0.5f, y, l);
        y += 10.0f * k;
    }
    y += 12.0f * k;
    if (ui.button({x, y, pw, 20.0f * k}, "Reconnect", !last_host_.empty()) || ui.take_key(KEY_ENTER)) {
        out.connect = true;
        out.host = last_host_;
        out.port = last_port_;
        return;
    }
    if (ui.button({x, y + 24.0f * k, pw, 20.0f * k}, "Back to server list") || ui.take_key(KEY_ESC)) show(Screen::Servers);
}

void Menus::death(MenuContext& c, MenuActions& out) {
    Ui& ui = c.ui;
    // GuiGameOver; the buttons wait a second so a click in the heat of a fight does not hit them
    ui.hud.push_gradient(0.0f, 0.0f, ui.w, ui.h, 0x60000050u, 0xA0303080u);
    content_from_ = ui.hud.mark();
    const float k = ui.k(), pw = 200.0f * k, x = std::floor((ui.w - pw) * 0.5f);
    ui.centered(ui.w * 0.5f, std::floor(ui.h * 0.25f) - 20.0f * k, "You died!", 0xFFFFFFFFu, 2.0f);
    if (!c.session.death_message.empty()) ui.centered(ui.w * 0.5f, std::floor(ui.h * 0.25f) + 10.0f * k, c.session.death_message);
    const bool ready = c.now_ns - opened_ns_ > 1000000000ULL;
    const float y = std::floor(ui.h * 0.25f) + 60.0f * k;
    if (ui.button({x, y, pw, 20.0f * k}, "Respawn", ready)) out.respawn = true;
    if (ui.button({x, y + 24.0f * k, pw, 20.0f * k}, "Disconnect", ready)) out.disconnect = true;
    ui.take_key(KEY_ESC);
}

void Menus::hud_editor(MenuContext& c, HudWidgets& widgets, MenuActions& out) {
    Ui& ui = c.ui;
    const float k = ui.k();
    ui.hud.push_rect(0.0f, 0.0f, ui.w, ui.h, 0x50000000u);
    content_from_ = ui.hud.mark();
    int hover = -1;
    for (int i = static_cast<int>(kHudPartCount) - 1; i >= 0 && hover < 0; --i) {
        const UiRect& r = widgets.rect(static_cast<HudPart>(i));
        if (r.w > 0.0f && r.has(ui.mx, ui.my)) hover = i;
    }
    if (dragging_ >= 0) {
        const UiRect& r = widgets.rect(static_cast<HudPart>(dragging_));
        HudPlace& p = c.cfg.hud.place[static_cast<size_t>(dragging_)];
        constexpr float kMargin = 8.0f;
        const float room_x = ui.w - 2.0f * kMargin - r.w, room_y = ui.h - 2.0f * kMargin - r.h;
        float nx = ui.mx - drag_dx_, ny = ui.my - drag_dy_;
        // Snap to the middle of the screen
        if (!ui.shift && std::fabs(nx + r.w * 0.5f - ui.w * 0.5f) < 6.0f) {
            nx = (ui.w - r.w) * 0.5f;
            ui.hud.push_rect(std::floor(ui.w * 0.5f), 0.0f, 1.0f, ui.h, 0x80FFFF00u);
        }
        if (!ui.shift && std::fabs(ny + r.h * 0.5f - ui.h * 0.5f) < 6.0f) {
            ny = (ui.h - r.h) * 0.5f;
            ui.hud.push_rect(0.0f, std::floor(ui.h * 0.5f), ui.w, 1.0f, 0x80FFFF00u);
        }
        p.x = room_x > 1.0f ? std::clamp((nx - kMargin) / room_x, 0.0f, 1.0f) : 0.0f;
        p.y = room_y > 1.0f ? std::clamp((ny - kMargin) / room_y, 0.0f, 1.0f) : 0.0f;
        if (!ui.lmb_down) {
            dragging_ = -1;
            out.config_changed = true;
        }
    } else if (hover >= 0) {
        const UiRect r = widgets.rect(static_cast<HudPart>(hover));
        HudPlace& p = c.cfg.hud.place[static_cast<size_t>(hover)];
        if (ui.scroll != 0) {
            p.scale = std::clamp(p.scale - 0.5f * static_cast<float>(ui.scroll > 0 ? 1 : -1), 0.5f, 4.0f);
            out.config_changed = true;
        }
        if (ui.take_click(r, BTN_RIGHT)) {
            p = kHudParts[static_cast<size_t>(hover)].place;
            out.config_changed = true;
        } else if (ui.take_click(r)) {
            dragging_ = hover;
            drag_dx_ = ui.mx - r.x;
            drag_dy_ = ui.my - r.y;
        }
    }
    for (size_t i = 0; i < kHudPartCount; ++i) {
        const UiRect& r = widgets.rect(static_cast<HudPart>(i));
        if (r.w <= 0.0f) continue;
        const bool hot = static_cast<int>(i) == hover || static_cast<int>(i) == dragging_;
        ui.hud.push_border(r.x - 1.0f, r.y - 1.0f, r.w + 2.0f, r.h + 2.0f, 1.0f, hot ? 0xFF55FFFFu : 0x90FFFFFFu);
        if (hot) {
            char b[64];
            std::snprintf(b, sizeof(b), "%s  %.1fx", kHudParts[i].label, static_cast<double>(c.cfg.hud.place[i].scale));
            ui.hud.push_text(r.x, r.y > 14.0f ? r.y - 11.0f : r.y + r.h + 3.0f, 1.0f, 0xFF55FFFFu, b);
        }
    }
    ui.centered(ui.w * 0.5f, std::floor(ui.h * 0.5f) - 40.0f * k, "Drag to move, scroll to resize, right click to reset", 0xFFE0E0E0u);
    // Parts are switched on and off right here
    struct Toggle {
        const char* label;
        bool Config::* flag;
    };
    static constexpr Toggle kToggles[] = {{"FPS line", &Config::show_pvp_hud}, {"Keystrokes", &Config::show_keystrokes}, {"Armor", &Config::show_armor_hud},
                                          {"Potions", &Config::show_potions}, {"Scoreboard", &Config::show_scoreboard}, {"Sprint", &Config::show_sprint_status},
                                          {"Combo", &Config::show_combat_info}, {"Coordinates", &Config::show_coords}, {"Clock", &Config::show_clock}};
    const float bw = 76.0f * k, bx = std::floor(ui.w * 0.5f - 1.5f * bw - 4.0f * k);
    float y = std::floor(ui.h * 0.5f) - 24.0f * k;
    for (size_t i = 0; i < std::size(kToggles); ++i) {
        bool& on = c.cfg.*(kToggles[i].flag);
        if (ui.button({bx + static_cast<float>(i % 3u) * (bw + 4.0f * k), y + static_cast<float>(i / 3u) * 24.0f * k, bw, 20.0f * k},
                      kSec + (on ? "a" : "c") + kToggles[i].label)) {
            on = !on;
            out.config_changed = true;
        }
    }
    y += 76.0f * k;
    if (ui.button({bx, y, 3.0f * bw + 8.0f * k, 20.0f * k}, "Done") || ui.take_key(KEY_ESC)) back(c);
}

void Menus::sign_editor(MenuContext& c, MenuActions& out) {
    Ui& ui = c.ui;
    backdrop(c, false);
    const float k = ui.k(), w = 96.0f * k * 1.5f, x = std::floor((ui.w - w) * 0.5f);
    float y = std::floor(ui.h * 0.3f);
    ui.centered(ui.w * 0.5f, y - 30.0f * k, "Edit sign message");
    ui.hud.push_rect(x, y, w, 72.0f * k, 0xFF4A7AA0u);
    ui.hud.push_border(x, y, w, 72.0f * k, 2.0f * k, 0xFF335A78u);
    if (ui.take_key(KEY_UP)) focus_ = (focus_ + 3) & 3;
    if (ui.take_key(KEY_DOWN) || ui.take_key(KEY_ENTER) || ui.take_key(KEY_KPENTER)) focus_ = (focus_ + 1) & 3;
    ui.type_into(sign_line_[focus_ & 3], c.window);
    for (int i = 0; i < 4; ++i) {
        std::string l = sign_line_[i].text;
        if (i == (focus_ & 3) && (c.now_ns / 400000000ULL) % 2u == 0u) l = "> " + l + " <";
        const float ly = y + (10.0f + 14.0f * static_cast<float>(i)) * k;
        if (ui.take_click({x, ly - 2.0f * k, w, 14.0f * k})) focus_ = i;
        ui.hud.push_text(std::floor(ui.w * 0.5f - ui.hud.text_width(l, k) * 0.5f), ly, k, 0xFF000000u, l, false);
    }
    y += 90.0f * k;
    const float bw = 200.0f * k;
    if (ui.button({std::floor((ui.w - bw) * 0.5f), y, bw, 20.0f * k}, "Done") || ui.take_key(KEY_ESC)) {
        out.sign_done = true;
        for (int i = 0; i < 4; ++i) out.sign[i] = sign_line_[i].text;
        close();
    }
}

}  // namespace ss
