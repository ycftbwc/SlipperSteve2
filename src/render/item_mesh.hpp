#pragma once

#include "core/types.hpp"
#include "render/item_atlas.hpp"
#include "world/block_palette.hpp"

#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ss {

struct EntityLightParams;

/// Draws items the way vanilla does: flat icons become 1/16 thick models with a side face along every outline pixel,
/// blocks become textured cubes. Everything queued for a pass is drawn with one instanced draw per distinct model.
class ItemMeshRenderer {
public:
    struct Style {
        uint32_t rgb = 0xFFFFFFu;    // 0xRRGGBB
        float light = 1.0f;          // local brightness 0..1
        float hurt = 0.0f;
        bool enchanted = false;
        bool tint_top_only = false;  // grass block: top and the fringe on its sides
    };
    struct Vertex {
        float pos[3];
        uint16_t uv[2];
        int8_t normal[3];
        uint8_t face;
    };
    static_assert(sizeof(Vertex) == 20);

    bool init();
    void destroy();
    void set_atlas(const ItemTextureAtlas* atlas, uint32_t atlas_tex, uint32_t block_array);

    /// Model space spans -0.5..0.5 like vanilla's centered item quads.
    void add(const Mat4& model, int16_t id, int16_t damage, std::string_view name, const BlockPalette* pal, Style style);
    void set_look(const Vec3& hit_color, float hit_strength, const Vec3& glint) {
        hit_color_ = hit_color;
        hit_strength_ = hit_strength;
        glint_ = glint;
    }
    bool empty() const { return queue_.empty(); }
    /// Draws and clears the queue.
    void flush(const Mat4& view_proj, const Vec3& eye, const EntityLightParams& light, bool first_person, float time_sec);

    static bool is_block_model(int16_t id);
    /// Builds the extruded model of one square RGBA image (`stride` pixels per row), four vertices per quad. UVs are 0..1
    /// inside the image. `cell` is the outline resolution in pixels: 1 follows every pixel, 0 leaves the sides out.
    static void build_sprite(const uint8_t* rgba, uint32_t stride, uint32_t size, uint32_t cell, std::vector<Vertex>& out);
    /// Outline detail for an item this far away: a coarser step is only used once it is about a screen pixel.
    static uint32_t lod_for(float dist2) { return dist2 < 20.0f ? 0u : dist2 < 80.0f ? 1u : dist2 < 400.0f ? 2u : 3u; }

private:
    struct Instance {
        float m[12];       // rows of the 3x4 model matrix
        float uv[4];       // atlas offset and size
        uint32_t color;    // RGB + light
        uint32_t flags;    // hurt 0..7, enchanted 8, block 9, grass block 10, has holes 12
        uint16_t layer[6]; // +Z -Z +X -X +Y -Y
    };
    static_assert(sizeof(Instance) == 84);
    struct Mesh {
        uint32_t first = 0, count = 0;  // vertices, indices
    };
    struct Queued {
        uint32_t mesh_key;
        Instance inst;
    };

    static constexpr uint32_t kSlots = 6;           // world and first person passes of three frames
    static constexpr uint32_t kMaxInstances = 512;
    static constexpr uint32_t kMaxVertices = 262144;
    static constexpr uint32_t kBlockKey = 0xFFFFFFFFu;
    static constexpr uint32_t kLodShift = 24;
    static constexpr uint32_t kMaxMeshQuads = 16384;  // what 16-bit indices reach

    const Mesh* mesh_for(uint32_t key);

    const ItemTextureAtlas* atlas_ = nullptr;
    uint32_t atlas_tex_ = 0, block_array_ = 0;
    uint32_t program_ = 0, vao_ = 0, vbo_ = 0, ibo_ = 0, inst_vbo_ = 0;
    Instance* inst_ptr_ = nullptr;
    uint32_t slot_ = 0, vertex_end_ = 0;
    std::unordered_map<uint32_t, Mesh> meshes_;
    std::vector<Queued> queue_;
    std::vector<Vertex> scratch_;
    int32_t u_vp_ = -1, u_eye_ = -1, u_sun_dir_ = -1, u_sun_ = -1, u_amb_ = -1, u_time_ = -1, u_exp_ = -1, u_fog_ = -1, u_sky_ = -1, u_hit_ = -1, u_glint_ = -1;
    Vec3 hit_color_{1.0f, 0.12f, 0.10f}, glint_{0.42f, 0.16f, 0.68f};
    float hit_strength_ = 0.68f;
};

}  // namespace ss
