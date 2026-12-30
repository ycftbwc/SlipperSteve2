#include "net/skin_store.hpp"

#include "core/disk_cache.hpp"
#include "world/zip_png.hpp"

#include <algorithm>
#include <cstring>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

namespace ss {

namespace {

constexpr const char* kHost = "textures.minecraft.net";
constexpr size_t kMaxReply = 256u * 1024u;

bool is_hash(std::string_view s) {
    return s.size() >= 32u && s.size() <= 64u && std::all_of(s.begin(), s.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
}

std::string base64_decode(std::string_view in) {
    std::string out;
    out.reserve(in.size() * 3u / 4u);
    uint32_t acc = 0;
    int bits = 0;
    for (const char c : in) {
        int v = -1;
        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
        else if (c >= '0' && c <= '9') v = c - '0' + 52;
        else if (c == '+') v = 62;
        else if (c == '/') v = 63;
        if (v < 0) continue;
        acc = (acc << 6) | static_cast<uint32_t>(v);
        if ((bits += 6) >= 8) {
            bits -= 8;
            out.push_back(static_cast<char>((acc >> bits) & 0xFFu));
        }
    }
    return out;
}

/// The texture hash inside the object that follows `key`, for example "SKIN":{"url":"http://.../texture/<hash>"}.
std::string texture_hash(const std::string& json, const char* key, const char* other) {
    const size_t k = json.find(key);
    if (k == std::string::npos) return {};
    const size_t end = json.find(other, k);
    const std::string url = std::string(kHost) + "/texture/";
    const size_t u = json.find(url, k);
    if (u == std::string::npos || u > end) return {};
    const size_t start = u + url.size();
    const size_t stop = json.find('"', start);
    if (stop == std::string::npos) return {};
    const std::string hash = json.substr(start, stop - start);
    return is_hash(hash) ? hash : std::string{};
}

/// Plain HTTP GET; the texture host serves these links without TLS and the content is checked by the PNG decoder.
std::vector<uint8_t> http_get(const std::string& path) {
    addrinfo hints{}, *res = nullptr;
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(kHost, "80", &hints, &res) != 0) return {};
    int fd = -1;
    for (const addrinfo* a = res; a && fd < 0; a = a->ai_next) {
        fd = socket(a->ai_family, a->ai_socktype | SOCK_CLOEXEC, a->ai_protocol);
        if (fd < 0) continue;
        const timeval tv{4, 0};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        if (connect(fd, a->ai_addr, a->ai_addrlen) != 0) {
            close(fd);
            fd = -1;
        }
    }
    freeaddrinfo(res);
    if (fd < 0) return {};

    const std::string req = "GET " + path + " HTTP/1.0\r\nHost: " + kHost + "\r\nConnection: close\r\n\r\n";
    std::vector<uint8_t> reply;
    if (send(fd, req.data(), req.size(), MSG_NOSIGNAL) == static_cast<ssize_t>(req.size())) {
        uint8_t buf[8192];
        ssize_t n = 0;
        while (reply.size() < kMaxReply && (n = recv(fd, buf, sizeof(buf), 0)) > 0) reply.insert(reply.end(), buf, buf + n);
    }
    close(fd);

    constexpr char kSep[] = "\r\n\r\n";
    const auto body = std::search(reply.begin(), reply.end(), kSep, kSep + 4);
    const std::string head(reply.begin(), body);
    if (body == reply.end() || head.compare(0, 5, "HTTP/") != 0 || head.find(" 200 ") > 12u) return {};
    return {body + 4, reply.end()};
}

}  // namespace

PlayerTextures parse_textures_property(std::string_view value) {
    PlayerTextures t;
    const std::string json = base64_decode(value.substr(0, 8192));
    t.skin = texture_hash(json, "\"SKIN\"", "\"CAPE\"");
    t.cape = texture_hash(json, "\"CAPE\"", "\"SKIN\"");
    t.slim = !t.skin.empty() && json.find("\"slim\"") != std::string::npos;
    return t;
}

std::vector<uint8_t> normalize_skin(const std::vector<uint8_t>& rgba, uint32_t w, uint32_t h, bool cape) {
    // HD skins are reduced by whole factors
    const uint32_t f = w / 64u;
    if (f == 0u || w % 64u != 0u || (h != w && h * 2u != w) || rgba.size() != static_cast<size_t>(w) * h * 4u) return {};
    std::vector<uint8_t> out(64u * 64u * 4u, 0u);
    auto at = [&](uint32_t x, uint32_t y) { return &out[(static_cast<size_t>(y) * 64u + x) * 4u]; };
    for (uint32_t y = 0; y < h / f; ++y) {
        for (uint32_t x = 0; x < 64u; ++x) std::memcpy(at(x, y), &rgba[(static_cast<size_t>(y * f) * w + x * f) * 4u], 4u);
    }
    if (cape) return out;

    if (h != w) {
        // ImageBufferDownload: the left limbs of an old skin are mirrored copies of the right ones
        auto mirror = [&](uint32_t sx, uint32_t sy, uint32_t dx, uint32_t dy, uint32_t cw, uint32_t ch) {
            for (uint32_t y = 0; y < ch; ++y) {
                for (uint32_t x = 0; x < cw; ++x) std::memcpy(at(dx + cw - 1u - x, dy + y), at(sx + x, sy + y), 4u);
            }
        };
        for (const auto& [sx, dx] : {std::pair{0u, 16u}, std::pair{40u, 32u}}) {
            mirror(sx + 4u, 16u, dx + 4u, 48u, 4u, 4u);    // top
            mirror(sx + 8u, 16u, dx + 8u, 48u, 4u, 4u);    // bottom
            mirror(sx, 20u, dx + 8u, 52u, 4u, 12u);        // outer side becomes the inner one
            mirror(sx + 4u, 20u, dx + 4u, 52u, 4u, 12u);   // front
            mirror(sx + 8u, 20u, dx, 52u, 4u, 12u);        // inner side becomes the outer one
            mirror(sx + 12u, 20u, dx + 12u, 52u, 4u, 12u); // back
        }
        // A hat layer without a single transparent pixel is a painted background, not a hat
        bool any_clear = false;
        for (uint32_t y = 0; y < 16u && !any_clear; ++y) {
            for (uint32_t x = 32; x < 64u; ++x) any_clear |= at(x, y)[3] < 128u;
        }
        for (uint32_t y = 0; y < 16u && !any_clear; ++y) {
            for (uint32_t x = 32; x < 64u; ++x) at(x, y)[3] = 0u;
        }
    }
    // The base layer is always opaque
    auto opaque = [&](uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1) {
        for (uint32_t y = y0; y < y1; ++y) {
            for (uint32_t x = x0; x < x1; ++x) at(x, y)[3] = 255u;
        }
    };
    opaque(0, 0, 32, 16);
    opaque(0, 16, 64, 32);
    opaque(16, 48, 48, 64);
    return out;
}

/// Fetches one texture from the cache directory or the network.
std::vector<uint8_t> fetch_texture(const std::string& hash, bool cape) {
    const std::string dir = cache_dir_path() + "/skins";
    const std::string path = dir + "/" + hash + ".png";
    std::vector<uint8_t> png;
    const bool cached = read_cache_file(path, png, kMaxReply);
    if (!cached) png = http_get("/texture/" + hash);
    uint32_t w = 0, h = 0;
    std::vector<uint8_t> rgba;
    if (png.empty() || !decode_png_rgba(png.data(), png.size(), w, h, rgba)) return {};
    if (!cached) {
        mkdir(dir.c_str(), 0755);
        atomic_write_file(path, png.data(), png.size());
    }
    return normalize_skin(rgba, w, h, cape);
}

void SkinStore::run(const std::shared_ptr<State>& st) {
    for (;;) {
        std::pair<std::string, bool> job;
        {
            std::unique_lock lock(st->mu);
            st->cv.wait(lock, [&] { return st->stop || !st->todo.empty(); });
            if (st->stop) return;
            job = std::move(st->todo.front());
            st->todo.pop_front();
        }
        Image im{job.first, job.second, fetch_texture(job.first, job.second)};
        std::lock_guard lock(st->mu);
        st->done.push_back(std::move(im));
    }
}

void SkinStore::request(const std::string& hash, bool cape) {
    if (!is_hash(hash)) return;
    if (!state_) {
        state_ = std::make_shared<State>();
        std::thread([st = state_] { run(st); }).detach();
    }
    {
        std::lock_guard lock(state_->mu);
        state_->todo.emplace_back(hash, cape);
    }
    state_->cv.notify_one();
}

bool SkinStore::poll(Image& out) {
    if (!state_) return false;
    std::unique_lock lock(state_->mu, std::try_to_lock);
    if (!lock.owns_lock() || state_->done.empty()) return false;
    out = std::move(state_->done.front());
    state_->done.pop_front();
    return true;
}

SkinStore::~SkinStore() {
    if (!state_) return;
    {
        std::lock_guard lock(state_->mu);
        state_->stop = true;
    }
    state_->cv.notify_one();
}

}  // namespace ss
