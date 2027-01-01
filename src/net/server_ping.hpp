#pragma once

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

namespace ss {

struct ServerStatus {
    enum State : uint8_t { PENDING, ONLINE, OFFLINE } state = PENDING;
    std::string motd;     // formatted, up to two lines
    std::string version;
    int online = 0, max = 0;
    int protocol = 47;
    int ping_ms = -1;
};

/// Reads the JSON of a status response.
bool parse_server_status(std::string_view json, ServerStatus& out);

/// Asks servers for their message of the day, player count and latency, each on its own short-lived thread. The threads
/// own their state, so closing the game never waits for a server that does not answer.
class ServerPinger {
public:
    void request(const std::string& host, uint16_t port);
    bool get(const std::string& host, uint16_t port, ServerStatus& out) const;
    void forget_all();

private:
    struct State {
        std::mutex mu;
        std::unordered_map<std::string, ServerStatus> results;
        int running = 0;
    };
    std::shared_ptr<State> state_ = std::make_shared<State>();
};

}  // namespace ss
