#include "net/srv_lookup.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <mutex>
#include <random>
#include <unordered_map>

namespace ss {

namespace {

/// Reads a possibly compressed name at `pos` and moves past it.
bool read_name(const uint8_t* msg, size_t len, size_t& pos, std::string& out) {
    out.clear();
    size_t p = pos;
    bool jumped = false;
    for (int hops = 0; hops < 64; ++hops) {
        if (p >= len) return false;
        const uint8_t n = msg[p];
        if (n == 0) {
            if (!jumped) pos = p + 1;
            return true;
        }
        if ((n & 0xC0u) == 0xC0u) {
            if (p + 1 >= len) return false;
            if (!jumped) pos = p + 2;
            jumped = true;
            p = (static_cast<size_t>(n & 0x3Fu) << 8) | msg[p + 1];
            continue;
        }
        if (n > 63u || p + 1u + n > len || out.size() + n > 250u) return false;
        if (!out.empty()) out += '.';
        out.append(reinterpret_cast<const char*>(msg + p + 1), n);
        p += 1u + n;
    }
    return false;
}

bool nameserver(sockaddr_storage& addr, socklen_t& len) {
    FILE* f = std::fopen("/etc/resolv.conf", "r");
    if (!f) return false;
    char line[256], ip[128];
    bool ok = false;
    while (!ok && std::fgets(line, sizeof(line), f)) {
        if (std::sscanf(line, "nameserver %127s", ip) != 1) continue;
        auto* v4 = reinterpret_cast<sockaddr_in*>(&addr);
        auto* v6 = reinterpret_cast<sockaddr_in6*>(&addr);
        std::memset(&addr, 0, sizeof(addr));
        if (inet_pton(AF_INET, ip, &v4->sin_addr) == 1) {
            v4->sin_family = AF_INET;
            v4->sin_port = htons(53);
            len = sizeof(*v4);
            ok = true;
        } else if (inet_pton(AF_INET6, ip, &v6->sin6_addr) == 1) {
            v6->sin6_family = AF_INET6;
            v6->sin6_port = htons(53);
            len = sizeof(*v6);
            ok = true;
        }
    }
    std::fclose(f);
    return ok;
}

}  // namespace

std::vector<uint8_t> build_srv_query(uint16_t id, const std::string& name) {
    std::vector<uint8_t> q = {static_cast<uint8_t>(id >> 8), static_cast<uint8_t>(id & 255u), 1, 0, 0, 1, 0, 0, 0, 0, 0, 0};
    for (size_t i = 0; i < name.size();) {
        size_t e = name.find('.', i);
        if (e == std::string::npos) e = name.size();
        if (e == i || e - i > 63u) return {};
        q.push_back(static_cast<uint8_t>(e - i));
        q.insert(q.end(), name.begin() + static_cast<ptrdiff_t>(i), name.begin() + static_cast<ptrdiff_t>(e));
        i = e + 1;
    }
    for (const uint8_t b : {0, 0, 33, 0, 1}) q.push_back(b);  // end of name, type SRV, class IN
    return q;
}

bool parse_srv_answer(const uint8_t* m, size_t len, uint16_t id, std::string& out_host, uint16_t& out_port) {
    auto u16 = [&](size_t p) { return static_cast<uint16_t>((m[p] << 8) | m[p + 1]); };
    if (len < 12u || u16(0) != id || (m[2] & 0x80u) == 0 || (m[3] & 15u) != 0) return false;
    size_t p = 12;
    std::string name;
    for (int i = u16(4); i > 0; --i) {
        if (!read_name(m, len, p, name) || p + 4u > len) return false;
        p += 4;
    }
    int best = 65536;
    for (int i = u16(6); i > 0; --i) {
        if (!read_name(m, len, p, name) || p + 10u > len) return false;
        const uint16_t type = u16(p), size = u16(p + 8);
        p += 10;
        if (p + size > len) return false;
        if (type == 33 && size > 7u) {
            size_t t = p + 6;
            std::string target;
            if (u16(p) < best && read_name(m, len, t, target) && !target.empty() && u16(p + 4) != 0) {
                best = u16(p);
                out_host = target;
                out_port = u16(p + 4);
            }
        }
        p += size;
    }
    return best != 65536;
}

bool lookup_minecraft_srv(const std::string& host, std::string& out_host, uint16_t& out_port) {
    in6_addr tmp{};
    if (host.find('.') == std::string::npos || inet_pton(AF_INET, host.c_str(), &tmp) == 1 || inet_pton(AF_INET6, host.c_str(), &tmp) == 1) return false;
    struct Entry {
        std::string host;
        uint16_t port = 0;
    };
    static std::mutex mu;
    static std::unordered_map<std::string, Entry> cache;
    {
        std::lock_guard lk(mu);
        if (const auto it = cache.find(host); it != cache.end()) {
            out_host = it->second.host;
            out_port = it->second.port;
            return out_port != 0;
        }
    }
    sockaddr_storage ns{};
    socklen_t ns_len = 0;
    if (!nameserver(ns, ns_len)) return false;
    const int fd = socket(ns.ss_family, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return false;
    const uint16_t id = static_cast<uint16_t>(std::random_device{}());
    const std::vector<uint8_t> q = build_srv_query(id, "_minecraft._tcp." + host);
    Entry found;
    bool answered = false;
    if (!q.empty() && connect(fd, reinterpret_cast<sockaddr*>(&ns), ns_len) == 0) {
        for (int attempt = 0; attempt < 2 && !answered; ++attempt) {
            if (send(fd, q.data(), q.size(), MSG_NOSIGNAL) < 0) break;
            pollfd pf{fd, POLLIN, 0};
            if (poll(&pf, 1, 700) <= 0) continue;
            uint8_t buf[1500];
            const ssize_t n = recv(fd, buf, sizeof(buf), 0);
            if (n < 12 || ((buf[0] << 8) | buf[1]) != id) continue;
            answered = true;
            parse_srv_answer(buf, static_cast<size_t>(n), id, found.host, found.port);
        }
    }
    close(fd);
    if (answered) {
        std::lock_guard lk(mu);
        cache[host] = found;
    }
    out_host = found.host;
    out_port = found.port;
    return found.port != 0;
}

}  // namespace ss
