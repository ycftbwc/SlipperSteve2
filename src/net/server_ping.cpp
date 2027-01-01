#include "net/server_ping.hpp"

#include "core/clock.hpp"
#include "net/byte_buf.hpp"
#include "net/chat_format.hpp"
#include "net/chat_json.hpp"
#include "net/packet_framer.hpp"
#include "net/protocol47.hpp"
#include "net/srv_lookup.hpp"

#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <thread>
#include <vector>

namespace ss {

namespace {

constexpr int kTimeoutMs = 4000;

std::string key_of(const std::string& host, uint16_t port) { return host + ":" + std::to_string(port); }

int connect_to(const std::string& host, uint16_t port) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_ADDRCONFIG;
    addrinfo* res = nullptr;
    if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res) != 0) return -1;
    int fd = -1;
    for (const addrinfo* a = res; a && fd < 0; a = a->ai_next) {
        fd = socket(a->ai_family, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (fd < 0) continue;
        pollfd pf{fd, POLLOUT, 0};
        int err = 0;
        socklen_t len = sizeof(err);
        if (connect(fd, a->ai_addr, a->ai_addrlen) != 0 &&
            (errno != EINPROGRESS || poll(&pf, 1, kTimeoutMs / 2) <= 0 || getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) != 0 || err != 0)) {
            close(fd);
            fd = -1;
        }
    }
    freeaddrinfo(res);
    if (fd >= 0) {
        const int one = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    }
    return fd;
}

bool send_packet(int fd, int32_t id, const uint8_t* data, size_t len) {
    std::vector<uint8_t> wire;
    if (!PacketFramer::encode_packet(id, data, len, -1, wire)) return false;
    return send(fd, wire.data(), wire.size(), MSG_NOSIGNAL) == static_cast<ssize_t>(wire.size());
}

bool receive_packet(int fd, PacketFramer& framer, IncomingPacket& out, uint64_t deadline) {
    for (;;) {
        std::string err;
        const int got = framer.pop_packet(-1, out, err);
        if (got != 0) return got > 0;
        const uint64_t now = now_ns();
        if (now >= deadline) return false;
        pollfd pf{fd, POLLIN, 0};
        if (poll(&pf, 1, static_cast<int>((deadline - now) / 1000000ULL) + 1) <= 0) return false;
        uint8_t buf[8192];
        const ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) return false;
        framer.append_bytes(buf, static_cast<size_t>(n));
    }
}

ServerStatus ping_server(std::string host, uint16_t port) {
    ServerStatus st;
    st.state = ServerStatus::OFFLINE;
    std::string srv_host;
    uint16_t srv_port = 0;
    if (port == 25565 && lookup_minecraft_srv(host, srv_host, srv_port)) {
        host = srv_host;
        port = srv_port;
    }
    const int fd = connect_to(host, port);
    if (fd < 0) return st;
    const uint64_t deadline = now_ns() + static_cast<uint64_t>(kTimeoutMs) * 1000000ULL;
    const p47::RawPacket hs = p47::build_handshake(47, host, port, 1);
    PacketFramer framer;
    IncomingPacket in;
    std::string json;
    if (send_packet(fd, hs.id, hs.data.data(), hs.data.size()) && send_packet(fd, 0, nullptr, 0) && receive_packet(fd, framer, in, deadline)) {
        ByteReader r(in.payload.data(), in.payload.size());
        if (in.id == 0 && r.read_string(json) && parse_server_status(json, st)) {
            st.state = ServerStatus::ONLINE;
            const uint8_t stamp[8] = {0, 0, 0, 0, 0, 0, 0, 1};
            const uint64_t t0 = now_ns();
            if (send_packet(fd, 1, stamp, sizeof(stamp)) && receive_packet(fd, framer, in, deadline)) {
                st.ping_ms = static_cast<int>((now_ns() - t0 + 500000ULL) / 1000000ULL);
            }
        }
    }
    close(fd);
    return st;
}

/// Raw text of a top-level or nested JSON value, found by its key. Good enough for the fixed shape of a status.
std::string_view json_member(std::string_view obj, std::string_view key) {
    detail::JsonCursor c{obj.data(), obj.data() + obj.size()};
    c.skip_ws();
    if (c.p >= c.end || *c.p != '{') return {};
    ++c.p;
    for (;;) {
        std::string k;
        if (!c.parse_string(k)) return {};
        c.skip_ws();
        if (c.p >= c.end || *c.p != ':') return {};
        ++c.p;
        c.skip_ws();
        const char* from = c.p;
        if (!c.skip_value(0)) return {};
        if (k == key) return {from, static_cast<size_t>(c.p - from)};
        c.skip_ws();
        if (c.p >= c.end || *c.p != ',') return {};
        ++c.p;
    }
}

int json_int(std::string_view v) { return v.empty() ? 0 : static_cast<int>(std::strtol(std::string(v).c_str(), nullptr, 10)); }

}  // namespace

bool parse_server_status(std::string_view json, ServerStatus& out) {
    const std::string_view players = json_member(json, "players"), version = json_member(json, "version");
    if (players.empty() && version.empty()) return false;
    out.online = json_int(json_member(players, "online"));
    out.max = json_int(json_member(players, "max"));
    out.protocol = json_int(json_member(version, "protocol"));
    out.version = parse_chat_formatted(json_member(version, "name"));
    out.motd = parse_chat_formatted(json_member(json, "description"));
    return true;
}

void ServerPinger::request(const std::string& host, uint16_t port) {
    const std::string key = key_of(host, port);
    {
        std::lock_guard lk(state_->mu);
        if (state_->results.contains(key) || state_->running >= 12) return;
        state_->results[key] = {};
        ++state_->running;
    }
    std::thread([st = state_, host, port, key] {
        ServerStatus s = ping_server(host, port);
        std::lock_guard lk(st->mu);
        st->results[key] = std::move(s);
        --st->running;
    }).detach();
}

bool ServerPinger::get(const std::string& host, uint16_t port, ServerStatus& out) const {
    std::lock_guard lk(state_->mu);
    const auto it = state_->results.find(key_of(host, port));
    if (it == state_->results.end()) return false;
    out = it->second;
    return true;
}

void ServerPinger::forget_all() {
    std::lock_guard lk(state_->mu);
    std::erase_if(state_->results, [](const auto& kv) { return kv.second.state != ServerStatus::PENDING; });
}

}  // namespace ss
