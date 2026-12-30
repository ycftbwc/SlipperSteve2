#pragma once

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace ss {

/// Skin and cape of one player as announced by the server (the signed "textures" profile property).
struct PlayerTextures {
    std::string skin;  // texture hash on textures.minecraft.net, empty = default skin
    std::string cape;
    bool slim = false;

    bool operator==(const PlayerTextures&) const = default;
};

/// Decodes the base64 JSON value of a "textures" property. Only textures.minecraft.net links are accepted, so a server
/// cannot make the client open arbitrary addresses.
PlayerTextures parse_textures_property(std::string_view base64_value);

/// Turns a 64x32 or 64x64 skin (or 64x32 cape) into a 64x64 RGBA image in the modern layout. Empty on bad input.
std::vector<uint8_t> normalize_skin(const std::vector<uint8_t>& rgba, uint32_t w, uint32_t h, bool cape);

/// Downloads player textures on one background thread and keeps them in the cache directory. The thread owns its state,
/// so closing the game never waits for the network.
class SkinStore {
public:
    struct Image {
        std::string hash;
        bool cape = false;
        std::vector<uint8_t> rgba;  // 64x64, empty = failed
    };

    ~SkinStore();
    void request(const std::string& hash, bool cape);
    bool poll(Image& out);

private:
    struct State {
        std::mutex mu;
        std::condition_variable cv;
        std::deque<std::pair<std::string, bool>> todo;
        std::deque<Image> done;
        bool stop = false;
    };
    static void run(const std::shared_ptr<State>& st);

    std::shared_ptr<State> state_;
};

}  // namespace ss
