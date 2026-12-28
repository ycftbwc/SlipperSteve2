#pragma once

#include "core/types.hpp"
#include "render/frustum.hpp"
#include "world/block_palette.hpp"
#include "world/chunk_world.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace ss {

// 64-byte hardware-VF-friendly quad supporting greedy cubes, fractional slabs/stairs/torches/fences,
// diagonal crossed foliage, smooth 4-corner AO + SkyLight + BlockLight, and biome tinting.
struct alignas(16) TexturedQuad {
    float p0[3];           //  0..11: corner (0,0) world pos
    uint32_t layer_flags;  // 12..15: tex_layer[0..15] | tex_flags[16..23] | face[24..26] | ao_flip[27] | is_cross[28] | is_water_top[29]
    float du[3];           // 16..27: U edge vector (corner (1,0) - corner (0,0))
    uint32_t sky_blk;      // 28..31: sky0..3 (4b each bits 0..15) | blk0..3 (4b each bits 16..31)
    float dv[3];           // 32..43: V edge vector (corner (0,1) - corner (0,0))
    uint32_t ao_tint;      // 44..47: ao0..3 (2b each bits 0..7) | biome_tint RGB8 (bits 8..31)
    float uv0[2];          // 48..55: base UV (u0, v0)
    float uv_size[2];      // 56..63: UV span (du, dv)
};
static_assert(sizeof(TexturedQuad) == 64, "TexturedQuad must be 64 bytes");

enum QuadBucketKind : uint8_t {
    QBK_OPAQUE = 0,
    QBK_CUTOUT = 1,
    QBK_TRANSLUCENT = 2,
};

struct TexturedMeshData {
    std::vector<TexturedQuad> op_face[7];  // 0..5 axis faces (CPU backface-culled), 6 = diagonal log bevels
    std::vector<TexturedQuad> cutout;
    std::vector<TexturedQuad> flora;
    std::vector<TexturedQuad> translucent;
};

struct TexturedSectionMesh {
    SectionKey key{};
    int32_t ox = 0, oy = 0, oz = 0;
    uint32_t op_first[7]{};
    uint32_t op_count[7]{};
    uint32_t cu_first = 0, cu_count = 0;
    uint32_t fl_first = 0, fl_count = 0;
    uint32_t tr_first = 0, tr_count = 0;
    float bx = 0, by = 0, bz = 0;
    float ex = 8, ey = 8, ez = 8;
};

struct WorldLightingState {
    Vec3 sun_dir{0.35777088f, 0.89442719f, 0.26832816f};
    Vec3 sun_col{2.35f, 2.20f, 1.95f};
    Vec3 sky_zen{0.05f, 0.20f, 0.72f};
    Vec3 sky_hor{0.42f, 0.62f, 0.88f};
    Vec3 ground_col{0.14f, 0.13f, 0.10f};
    float fog_inv = 1.0f / 100.0f;
    float fog_bias = -0.62f / 0.78f;
    float torch_flicker = 1.0f;
    float day_factor = 1.0f;
};

struct Ss2PackMeta {
    uint32_t tile_res = 0;
    uint32_t layer_count = 0;
    std::string path;
};

// Loads an SS2P v1 .ss2pack header + face table into `pal` and streams layers directly to GL texture arrays.
bool load_ss2pack_meta(const std::string& path, BlockPalette& pal, Ss2PackMeta& out_meta);

// Builds textured quads (opaque, cutout, translucent) for one 16x16x16 section with smooth AO,
// 4-corner SkyLight/BlockLight, 3x3 biome tint blending, and non-cube shapes (cross, slab, stair, torch, water, carpet, snow, fence, pane, lily).
void build_textured_section_mesh(
    const ChunkWorld& world,
    int32_t cx, int32_t sy, int32_t cz,
    const BlockPalette& pal,
    TexturedMeshData& out);

struct TexturedRenderStats {
    uint32_t draw_calls = 0;
    uint32_t visible_sections = 0;
    uint64_t quads_drawn = 0;
    uint64_t gpu_elapsed_ns = 0;
    uint64_t cpu_submit_ns = 0;
};

struct TexturedFrameParams {
    Vec3 eye{};
    Mat4 view_proj{};
    float time_sec = 0.0f;
    float time_of_day = 1800.0f;  // MC ticks 0..24000
    float render_dist_blocks = 128.0f;
    bool fxaa = true;
    uint32_t win_w = 1024;
    uint32_t win_h = 768;
};

class TexturedWorldRenderer {
public:
    TexturedWorldRenderer() = default;
    ~TexturedWorldRenderer();

    TexturedWorldRenderer(const TexturedWorldRenderer&) = delete;
    TexturedWorldRenderer& operator=(const TexturedWorldRenderer&) = delete;

    bool init(uint32_t win_w, uint32_t win_h, const std::string& pack_path,
              const std::string& tex_compress, BlockPalette& pal);
    void destroy();
    void resize(uint32_t win_w, uint32_t win_h);

    void upload_world_from_chunks(const ChunkWorld& world, const BlockPalette& pal);
    uint64_t total_quads() const { return total_quads_; }
    uint32_t total_sections() const { return static_cast<uint32_t>(sections_.size()); }
    uint32_t tile_res() const { return pack_meta_.tile_res; }
    uint32_t layer_count() const { return pack_meta_.layer_count; }
    const std::string& tex_format_name() const { return tex_format_name_; }

    // Renders world (opaque + cutout + atmospheric sky dome + translucent water/glass) into HDR FBO.
    // Returns true on success. EntityRenderer can render into HDR FBO right after `render_world_into_hdr`.
    TexturedRenderStats begin_hdr_pass(const TexturedFrameParams& p);
    // Draws translucent pass + resolves HDR -> ACES filmic + optional FXAA into default framebuffer.
    void end_hdr_and_resolve(const TexturedFrameParams& p, TexturedRenderStats& stats,
                             uint32_t target_fbo = 0);

    const Frustum& last_frustum() const { return last_frustum_; }
    const WorldLightingState& last_lighting() const { return last_light_; }

private:
    bool create_shaders();
    bool create_hdr_fbo();
    void destroy_hdr_fbo();
    void create_procedural_textures();
    bool upload_pack_textures(const std::string& tex_compress);

    uint32_t op_prog_ = 0;
    uint32_t cu_prog_ = 0;
    uint32_t tr_prog_ = 0;
    uint32_t sky_prog_ = 0;
    uint32_t resolve_fxaa_prog_ = 0;
    uint32_t resolve_fast_prog_ = 0;
    uint32_t dummy_vao_ = 0;
    uint32_t quad_vao_ = 0;
    uint32_t op_vbo_ = 0, cu_vbo_ = 0, fl_vbo_ = 0, tr_vbo_ = 0;
    uint32_t op_cap_ = 0, cu_cap_ = 0, fl_cap_ = 0, tr_cap_ = 0;
    uint32_t op_count_ = 0, cu_count_ = 0, fl_count_ = 0, tr_count_ = 0;
    uint64_t total_quads_ = 0;

    uint32_t albedo_arr_ = 0;
    uint32_t normal_arr_ = 0;
    uint32_t spec_arr_ = 0;
    uint32_t cloud_tex_ = 0;
    uint32_t wave_tex_ = 0;
    Ss2PackMeta pack_meta_{};
    std::string tex_format_name_ = "none";

    uint32_t hdr_fbo_ = 0;
    uint32_t hdr_color_tex_ = 0;
    uint32_t hdr_depth_tex_ = 0;
    uint32_t win_w_ = 1024;
    uint32_t win_h_ = 768;

    uint32_t gpu_query_ = 0;
    bool query_pending_ = false;
    bool query_active_ = false;
    uint32_t frame_idx_ = 0;

    Frustum last_frustum_{};
    WorldLightingState last_light_{};
    std::vector<TexturedSectionMesh> sections_;
    std::vector<uint32_t> vis_secs_;

    // Uniform locations
    struct WorldUniforms {
        int32_t vp = -1, eye = -1, sun_dir = -1, sun_col = -1;
        int32_t sky_zen = -1, sky_hor = -1, ground_col = -1;
        int32_t time = -1, fog_params = -1, torch_flicker = -1;
    };
    WorldUniforms op_u_{}, cu_u_{}, tr_u_{};
    int32_t s_u_inv_vp_ = -1, s_u_eye_ = -1, s_u_sun_dir_ = -1, s_u_time_ = -1;
    int32_t s_u_zen_ = -1, s_u_hor_ = -1, s_u_day_ = -1;
    int32_t r_fxaa_inv_res_ = -1, r_fxaa_exposure_ = -1, r_fast_exposure_ = -1;
};

}  // namespace ss
