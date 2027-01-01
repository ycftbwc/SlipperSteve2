#pragma once

#include "core/types.hpp"
#include "render/hud_renderer.hpp"

#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ss {

/// Flat pictures placed in the world: writing on signs, filled maps in item frames and in the hand.
class WorldText {
public:
    WorldText() = default;
    ~WorldText() { destroy(); }
    WorldText(const WorldText&) = delete;
    WorldText& operator=(const WorldText&) = delete;

    bool init();
    void destroy();

    /// Starts a new set of sign texts. They stay on the GPU until the next one.
    void begin_signs();
    /// Writes one centered line. `right` and `down` span one font pixel, `origin` is the top middle of the line.
    void sign_line(HudRenderer& hud, const Vec3& origin, const Vec3& right, const Vec3& down, std::string_view text, uint32_t rgba, float light);
    void end_signs();

    /// `colors` are the 128x128 palette indices of a map packet.
    void upload_map(int32_t id, uint32_t version, const std::vector<uint8_t>& colors);
    bool has_map(int32_t id) const { return map_layer_.contains(id); }
    /// Queues a map for this frame. `right` and `down` span the whole picture from its top left corner.
    void push_map(int32_t id, const Vec3& corner, const Vec3& right, const Vec3& down, float light);

    void draw_signs(const Mat4& view_proj, uint32_t atlas_tex, float day, float direct_exp);
    void draw_maps(const Mat4& view_proj, float direct_exp);

private:
    struct Vertex {
        float pos[3];
        float uv[2];
        uint32_t rgba;
        float layer;  // -1 = font atlas
    };
    static_assert(sizeof(Vertex) == 28);
    static constexpr uint32_t kMaxSignQuads = 16384, kMaxMapQuads = 1024, kMapLayers = 1024;
    static constexpr int32_t kMapMips = 5;

    void quad(std::vector<Vertex>& out, const Vec3& p, const Vec3& r, const Vec3& d, const float (&uv)[4], uint32_t rgba, float layer);
    void grow_maps();
    void draw(const Mat4& vp, uint32_t first, uint32_t quads, float direct_exp, const Vec3& light);

    struct Layer {
        uint32_t index = 0, version = 0;
        uint64_t used = 0;
    };
    uint32_t prog_ = 0, vao_ = 0, vbo_ = 0, ibo_ = 0, map_tex_ = 0;
    int32_t u_vp_ = -1, u_exp_ = -1, u_light_ = -1;
    std::vector<Vertex> signs_, maps_;
    std::vector<uint8_t> scratch_;
    std::unordered_map<int32_t, Layer> map_layer_;
    uint32_t sign_quads_ = 0, map_slot_ = 0, map_cap_ = 0;
    uint64_t clock_ = 0;
};

}  // namespace ss
