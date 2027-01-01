#pragma once

#include <cstdint>
#include <string>

namespace ss {

/// The slowly turning landscape behind the main menu, from the player's own game files.
class Panorama {
public:
    Panorama() = default;
    ~Panorama() { destroy(); }
    Panorama(const Panorama&) = delete;
    Panorama& operator=(const Panorama&) = delete;

    /// Loads on first use. False when the pictures are missing.
    bool draw(const std::string& jar_path, uint32_t fbo, uint32_t w, uint32_t h, float time_sec);
    void destroy();

private:
    bool load(const std::string& jar_path);

    uint32_t prog_ = 0, vao_ = 0, cube_ = 0;
    int32_t u_view_ = -1;
    bool tried_ = false;
};

}  // namespace ss
