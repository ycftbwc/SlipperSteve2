#pragma once

#include "core/config.hpp"
#include "core/settings.hpp"
#include "game/server_list.hpp"
#include "game/session.hpp"
#include "net/server_ping.hpp"
#include "ui/hud_widgets.hpp"
#include "ui/ui.hpp"

#include <string>
#include <vector>

namespace ss {

enum class Screen : uint8_t {
    None, Title, Account, Pause, Settings, Controls, Servers, EditServer, DirectConnect, Connecting, Disconnected, Death, HudEditor, SignEditor
};

/// What the player decided in a menu; the main loop carries it out.
struct MenuActions {
    bool connect = false;
    std::string host;
    uint16_t port = 25565;
    bool disconnect = false;
    bool quit = false;
    bool respawn = false;
    bool sign_done = false;
    std::string sign[4];
    bool config_changed = false;
};

class LoginBook;

struct MenuContext {
    Ui& ui;
    Config& cfg;
    WaylandWindow& window;
    GameSession& session;
    bool online = false;
    uint64_t now_ns = 0;
    bool scenery = false;          // something worth seeing is behind the menu
    LoginBook* logins = nullptr;
};

/// All screens that take over the mouse. Drawing and input happen in the same call.
class Menus {
public:
    void init(const Config& cfg);

    bool open() const { return screen_ != Screen::None; }
    Screen screen() const { return screen_; }
    void show(Screen s);
    void select_page(size_t page) { page_ = static_cast<OptPage>(std::min<size_t>(page, 7u)); }
    void close() { screen_ = Screen::None; binding_ = -1; picking_ = nullptr; }
    /// Screens that only the game itself may close.
    bool sticky(bool online) const { return screen_ == Screen::Death || (!online && screen_ != Screen::None); }
    bool wants_text() const;
    void disconnected(const std::string& reason);
    void connecting(const std::string& host, uint16_t port);

    void select_server(const std::string& host, uint16_t port);
    const std::vector<ServerEntry>& servers() const { return servers_; }

    void frame(MenuContext& c, HudWidgets& widgets, MenuActions& out);

private:
    void title(MenuContext& c, MenuActions& out);
    void account(MenuContext& c, MenuActions& out);
    void player_name(MenuContext& c, const UiRect& r, MenuActions& out);
    void pause(MenuContext& c, MenuActions& out);
    void settings(MenuContext& c, MenuActions& out);
    void controls(MenuContext& c, MenuActions& out);
    void server_list(MenuContext& c, MenuActions& out);
    void edit_server(MenuContext& c);
    void direct_connect(MenuContext& c, MenuActions& out);
    void disconnected_screen(MenuContext& c, MenuActions& out);
    void death(MenuContext& c, MenuActions& out);
    void hud_editor(MenuContext& c, HudWidgets& widgets, MenuActions& out);
    void sign_editor(MenuContext& c, MenuActions& out);
    void color_picker(MenuContext& c, MenuActions& out);
    void back(MenuContext& c);
    void backdrop(MenuContext& c, bool solid);
    void save_servers() const;
    void join(const ServerEntry& e, MenuActions& out);
    void max_scroll(float content, float view);

    Screen screen_ = Screen::None, parent_ = Screen::None;
    uint64_t opened_ns_ = 0;
    bool from_menu_ = false;         // the screen before this one was a menu too, so the background is already there
    size_t content_from_ = 0;
    int revealed_ = -1;              // login whose password is shown
    size_t splash_ = 0;

    OptPage page_ = OptPage::Video;
    TextEdit search_;
    float scroll_ = 0.0f;
    int key_sel_ = -1;               // option chosen with the arrow keys
    int binding_ = -1;               // action waiting for a key
    const Option* picking_ = nullptr;  // color being edited
    bool confirm_reset_ = false;

    std::vector<ServerEntry> servers_;
    size_t from_dat_ = 0;            // the first ones belong to Minecraft's own servers.dat
    std::string servers_path_;
    int server_sel_ = 0;
    int editing_ = -1;
    TextEdit name_, address_, user_;
    int focus_ = 0;
    ServerPinger pinger_;
    std::string last_host_, reason_;
    uint16_t last_port_ = 25565;
    uint64_t last_click_ns_ = 0;
    int last_click_row_ = -1;

    TextEdit sign_line_[4];
    int dragging_ = -1;
    float drag_dx_ = 0.0f, drag_dy_ = 0.0f;
};

/// "host", "host:port" or "[v6]:port".
bool parse_address(std::string_view s, std::string& host, uint16_t& port);

}  // namespace ss
