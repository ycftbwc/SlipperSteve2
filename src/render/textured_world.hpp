#pragma once

#include "core/types.hpp"
#include "physics/collision.hpp"
#include "render/frustum.hpp"
#include "render/quad_pool.hpp"
#include "world/block_palette.hpp"
#include "world/chunk_world.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ss {

// 64-byte hardware-VF-friendly quad supporting greedy cubes, fractional slabs/stairs/torches/fences/ladders/rails,
// diagonal crossed foliage, octagonal log bevels, smooth 4-corner AO + SkyLight + BlockLight, and biome tinting.
struct alignas(16) TexturedQuad {
    float p0[3];           //  0..11: corner (0,0) world pos
    uint32_t layer_flags;  // 12..15: tex_layer[0..15] | tex_flags[16..23] | face[24..26] | ao_flip[27] | is_cross[28] | is_water_top[29] | is_bevel[30]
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
    std::vector<TexturedQuad> op_face[7];   // 0..5 axis faces (CPU backface-culled), 6 = diagonal log bevels
    std::vector<TexturedQuad> cutout_culled;// full-cube leaves & spawner (drawn with GL_CULL_FACE enabled!)
    std::vector<TexturedQuad> cutout;       // double-sided plants, ladders, rails, vines, fire, torches
    std::vector<TexturedQuad> flora;        // distance-culled small tufts/flowers/bush cards
    std::vector<TexturedQuad> translucent;
    uint64_t vis_mask = 0xFFFFFFFFFULL;
    bool empty() const {
        for (int f = 0; f < 7; ++f) {
            if (!op_face[f].empty()) return false;
        }
        return cutout_culled.empty() && cutout.empty() && flora.empty() && translucent.empty();
    }
    void clear() {
        for (int f = 0; f < 7; ++f) op_face[f].clear();
        cutout_culled.clear();
        cutout.clear();
        flora.clear();
        translucent.clear();
        vis_mask = 0xFFFFFFFFFULL;
    }
};

struct TexturedMeshOptions {
    int biome_blend = 1;     // 0=1x1, 1=3x3, 2=5x5
    bool better_snow = true;
    bool ctm = true;
    bool emit_extra_flora = true;
    bool smooth_terrain = false;
    bool simple_block_entities = false;
    bool opaque_ice = false;
    bool skull_blocks = false;  // plain cubes for heads, for worlds without tile entities
};

struct TexturedSectionMesh {
    SectionKey key{};
    uint64_t mesh_hash = 0;
    int32_t ox = 0, oy = 0, oz = 0;
    uint32_t op_first[7]{};
    uint32_t op_count[7]{};
    float op_plane[6]{};     // tight per-bucket culling planes: [+X min, +Y min, +Z min, -X max, -Y max, -Z max]
    QuadAlloc op_alloc{};    // single contiguous allocation for all 7 opaque buckets!
    uint32_t cuc_first = 0, cuc_count = 0;
    uint32_t cu_first = 0, cu_count = 0;
    uint32_t fl_first = 0, fl_count = 0;
    uint32_t tr_first = 0, tr_count = 0;
    QuadAlloc cuc_alloc{};
    QuadAlloc cu_alloc{};
    QuadAlloc fl_alloc{};
    QuadAlloc tr_alloc{};
    uint64_t vis_mask = 0xFFFFFFFFFULL;
    int32_t neighbors[6]{-1, -1, -1, -1, -1, -1};
    float bx = 0, by = 0, bz = 0;
    float ex = 8, ey = 8, ez = 8;
    float spawn_sec = -10.0f;
    uint32_t occ_group = 0;
    bool is_air_only = false;
    bool alive = true;
};

struct DynamicLight {
    Vec3 pos{};
    float radius = 8.0f;
    Vec3 color{1.0f, 0.72f, 0.38f};
    float intensity = 1.0f;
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
    Mat4 light_vp{};
    bool shadows_active = false;
    DynamicLight dyn_lights[4]{};
    int dyn_light_count = 0;
    float wetness = 0.0f;
    bool underwater = false;
};

struct PackAnimInfo {
    uint16_t base_layer = 0;
    uint16_t frame_count = 1;
    uint16_t frametime_ticks = 2;
    uint16_t flags = 0;  // bit0 = ping-pong
};

struct Ss2PackMeta {
    uint32_t tile_res = 0;
    uint32_t layer_count = 0;
    size_t pixel_data_offset = 0;
    std::vector<PackAnimInfo> anims;
    std::string path;
};

bool load_ss2pack_meta(const std::string& path, BlockPalette& pal, Ss2PackMeta& out_meta);

void build_textured_section_mesh_padded(
    const ChunkWorld::PaddedTexturedSection& sec,
    int32_t cx, int32_t sy, int32_t cz,
    const BlockPalette& pal,
    TexturedMeshData& out,
    const TexturedMeshOptions& opts = {});

void build_textured_section_mesh(
    const ChunkWorld& world,
    int32_t cx, int32_t sy, int32_t cz,
    const BlockPalette& pal,
    TexturedMeshData& out,
    const TexturedMeshOptions& opts = {});

struct CompletedTexturedMesh {
    SectionKey key;
    uint32_t generation = 0;
    uint32_t seq = 0;
    uint64_t hash = 0;  // of everything in `data`
    TexturedMeshData data;
};

class TexturedMesherPool {
public:
    TexturedMesherPool() = default;
    ~TexturedMesherPool();

    TexturedMesherPool(const TexturedMesherPool&) = delete;
    TexturedMesherPool& operator=(const TexturedMesherPool&) = delete;

    void start(const BlockPalette* palette, size_t num_threads = 2);
    void stop();
    void enqueue(ChunkWorld::DirtyTexturedSnapshot&& snap, const TexturedMeshOptions& opts);
    void clear_queues();
    void drain_completed(size_t max_count, std::vector<CompletedTexturedMesh>& out);
    bool try_pop_completed(CompletedTexturedMesh& out);
    size_t pending_jobs() const;

private:
    struct Job {
        ChunkWorld::DirtyTexturedSnapshot snap;
        TexturedMeshOptions opts;
    };
    void worker_loop(size_t index);

    const BlockPalette* palette_ = nullptr;
    std::atomic<bool> stop_flag_{false};
    std::vector<std::thread> workers_;
    mutable std::mutex job_mu_;
    std::condition_variable job_cv_;
    std::deque<Job> job_queue_;
    std::deque<Job> urgent_queue_;
    std::mutex done_mu_;
    std::deque<CompletedTexturedMesh> done_queue_;
};

struct TexturedRenderStats {
    uint32_t draw_calls = 0;
    uint32_t visible_sections = 0;
    uint64_t quads_drawn = 0;
    uint64_t quads_hidden = 0;  // behind closer blocks, left to the GPU's visibility test
    uint64_t gpu_elapsed_ns = 0;
    uint64_t cpu_submit_ns = 0;
    bool shadow_rebuilt = false;
};

struct TexturedFrameParams {
    Vec3 eye{};
    Mat4 view_proj{};
    float time_sec = 0.0f;
    float time_of_day = 1800.0f;
    float render_dist_blocks = 128.0f;
    float near_plane = 0.05f;
    float far_plane = 512.0f;
    bool fxaa = true;
    bool clouds_enabled = true;
    bool fog_enabled = true;
    int shadow_res = 512;
    int dimension = 0;         // 0=Overworld, -1=Nether, 1=End
    int skybox_mode = 0;       // 0=procedural 1=sunset 2=aurora 3=nebula
    int mood_id = 0;           // 0=Natural, 1=Vibrant, 2=Cinematic, 3=Nostalgia, 4=Horror
    float wetness = 0.0f;      // 0..1 rain puddle gloss
    float snow_amount = 0.0f;  // 0..1 cool winter sky/haze
    float hurt_vignette = 0.0f;
    float low_hp_vignette = 0.0f;
    float on_fire_vignette = 0.0f;
    bool underwater = false;
    bool in_lava = false;
    float pbr_strength = 1.0f; // 0.35 (vanilla-preserving) .. 1.0 (full LabPBR)
    bool pbr_maps = false;     // normal/spec array fetches (default off in balanced/pvp, on in high/ultra)
    float exposure_bias = 1.0f;
    float render_scale = 1.0f;
    bool fast_pvp = false;
    bool occlusion_culling = true;
    bool spherical_culling = true;
    bool rcas_sharpen = false;
    float rcas_strength = 0.25f;
    bool bloom_enabled = false;
    float saturation = 1.0f;
    uint32_t trail_tex = 0;    // motion blur: the last picture and how much of it stays
    float trail_keep = 0.0f;
    float wind_x = 1.0f;
    float wind_z = 0.45f;
    Vec3 player_pos{0.0f, -1000.0f, 0.0f};
    Vec3 season_tint{1.0f, 1.0f, 1.0f};
    DynamicLight dyn_lights[4]{};
    int dyn_light_count = 0;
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
              const std::string& tex_compress, BlockPalette& pal, int shadow_res = 512);
    /// 0..1, how much pale colors of the block textures are strengthened. Set before init, it costs nothing afterwards.
    void set_vibrance(float v) { vibrance_ = v; }
    bool init_streaming(uint32_t win_w, uint32_t win_h, const std::string& pack_path,
                        const std::string& tex_compress, BlockPalette& pal, int shadow_res = 512);
    void destroy();
    void resize(uint32_t win_w, uint32_t win_h);
    void set_shadow_res(int shadow_res);

    void upload_world_from_chunks(const ChunkWorld& world, const BlockPalette& pal,
                                  const TexturedMeshOptions& opts = {});
    void upsert_section(const SectionKey& key, const TexturedMeshData& md, float now_sec, uint64_t hash = 0);
    void upsert_empty_air_section(const SectionKey& key);
    void remove_section(const SectionKey& key);
    void clear_sections();
    void mark_shadow_dirty() { shadow_world_dirty_ = true; }
    void wait_slot(uint32_t slot);
    void mark_frame_complete(uint32_t slot);
    /// The last resolve mixed in the trail already.
    bool trail_applied() const { return trail_applied_; }
    bool is_direct_pvp_active() const { return direct_pvp_active_; }
    float direct_exposure() const { return direct_pvp_active_ ? direct_exposure_ : 0.0f; }
    float last_exposure() const { return direct_exposure_; }
    uint32_t last_target_fbo() const { return last_target_fbo_; }
    void set_target_fbo(uint32_t fbo) { last_target_fbo_ = fbo; }
    /// Runs inside begin_hdr_pass, after the clear and before the blocks. What is drawn there hides the ground behind it,
    /// so a crowd of players saves more pixels than it costs. last_lighting() and direct_exposure() are already right.
    void set_first_draws(std::function<void()> f) { first_draws_ = std::move(f); }

    uint64_t total_quads() const { return total_quads_; }
    uint32_t total_sections() const { return live_section_count_; }
    uint32_t tile_res() const { return pack_meta_.tile_res; }
    uint32_t layer_count() const { return pack_meta_.layer_count; }
    const std::string& tex_format_name() const { return tex_format_name_; }
    uint32_t shadow_tex() const { return active_shadow_tex_; }
    uint32_t hdr_fbo() const { return hdr_fbo_; }
    uint32_t hdr_depth_tex() const { return hdr_depth_tex_; }
    uint32_t albedo_arr() const { return albedo_arr_; }
    bool is_streaming() const { return streaming_; }

    // Prepares lighting + world shadow map BEFORE begin_hdr_pass.
    // Returns true (and binds shadow_fbo_ for entity depth draws) only when entity shadows should be stamped;
    // when false, active_shadow_tex_ points directly at world_shadow_tex_ with zero FBO blit!
    bool prepare_shadows(const TexturedFrameParams& p, bool will_draw_entity_shadows, Mat4& out_light_vp);
    TexturedRenderStats begin_hdr_pass(const TexturedFrameParams& p);
    // Optional hook right after begin_hdr_pass to stamp moving entities into the active shadow_fbo_.
    bool begin_entity_shadow_pass(Mat4& out_light_vp);
    void end_entity_shadow_pass();
    // Draws translucent pass (vertex-interpolated Beer-Lambert water + foam + waterfall) into hdr_fbo_.
    void draw_translucent_pass(const TexturedFrameParams& p, TexturedRenderStats& stats);
    // Resolves HDR -> target_fbo (ACES Filmic + mood grading + optional FXAA).
    void resolve_hdr(const TexturedFrameParams& p, TexturedRenderStats& stats,
                     uint32_t target_fbo = 0);
    /// Vanilla block damage overlay: destroy_stage_0..9 on the real shape of the block being mined (progress <= 0 hides it).
    void set_block_crack(const SmallBoxList& shape, float progress) {
        crack_shape_ = shape;
        crack_progress_ = progress;
    }
    /// Vanilla selection outline around the targeted block (null hides it).
    struct OutlineStyle {
        Vec3 color{0.0f, 0.0f, 0.0f};
        float width = 2.0f, line_alpha = 0.4f, fill_alpha = 0.0f;
    };
    void set_outline_style(const OutlineStyle& s) { outline_style_ = s; }
    /// 0 = as dark as it should be, 1 = fullbright.
    void set_min_light(float brightness);
    /// Blocks other players are breaking, with the destroy stage 0..9.
    std::vector<std::pair<SmallBoxList, int>>& other_cracks() { return other_cracks_; }
    void set_block_outline(const AABB* box) {
        outline_active_ = (box != nullptr);
        if (box) outline_box_ = *box;
    }
    /// Uploads ten square RGBA8 destroy stages of `res` pixels each, stored back to back.
    void upload_destroy_stages(const std::vector<uint8_t>& rgba, uint32_t res);
    // Draws translucent pass and resolves HDR -> target_fbo.
    void end_hdr_and_resolve(const TexturedFrameParams& p, TexturedRenderStats& stats,
                             uint32_t target_fbo = 0);

    const Frustum& last_frustum() const { return last_frustum_; }
    const WorldLightingState& last_lighting() const { return last_light_; }

private:
    bool init_common(uint32_t win_w, uint32_t win_h, const std::string& pack_path,
                     const std::string& tex_compress, BlockPalette& pal, int shadow_res, bool streaming);
    bool create_shaders();
    bool create_hdr_fbo();
    void destroy_hdr_fbo();
    bool create_shadow_fbos(int res);
    void destroy_shadow_fbos();
    void create_procedural_textures();
    bool upload_pack_textures(const std::string& tex_compress);
    void update_world_shadow(const TexturedFrameParams& p, const Vec3& sun_dir, TexturedRenderStats& stats);
    bool ensure_pool_alloc(uint32_t& vbo, uint32_t& cap, RangePool& pool, uint32_t count, QuadAlloc& out_a);
    void link_neighbors(uint32_t idx);
    void unlink_neighbors(uint32_t idx);
    void free_section_allocs(TexturedSectionMesh& sm);
    bool use_direct_pvp(const TexturedFrameParams& p) const;

    struct DrawArraysIndirectCommand {
        uint32_t count;
        uint32_t instance_count;
        uint32_t first;
        uint32_t base_instance;
    };
    static constexpr uint32_t kMaxMdiCmds = 16384u;
    static constexpr uint32_t kMdiSlots = 3u;

    bool streaming_ = false;
    uint32_t op_pbr_prog_[4]{};  // HDR, direct, and both with dynamic lights
    uint32_t op_fx_prog_ = 0;
    uint32_t op_bal_prog_ = 0;
    uint32_t op_bal_direct_prog_ = 0;
    uint32_t op_bal_dyn_prog_ = 0;
    uint32_t op_bal_dyn_direct_prog_ = 0;
    uint32_t op_pvp_prog_ = 0;
    uint32_t op_pvp_direct_prog_ = 0;
    uint32_t op_pvp_dyn_prog_ = 0;
    uint32_t op_pvp_dyn_direct_prog_ = 0;
    uint32_t cu_prog_ = 0;
    uint32_t cu_direct_prog_ = 0;
    uint32_t cu_pvp_prog_ = 0;
    uint32_t cu_pvp_direct_prog_ = 0;
    uint32_t tr_prog_ = 0;
    uint32_t tr_direct_prog_ = 0;
    uint32_t sky_prog_ = 0;
    uint32_t sky_day_prog_ = 0;
    uint32_t sky_bake_prog_ = 0;
    uint32_t sky_sample_prog_ = 0;
    uint32_t sky_sample_direct_prog_ = 0;
    uint32_t bloom_ext_prog_ = 0;
    uint32_t bloom_blur_prog_ = 0;
    uint32_t shadow_op_prog_ = 0;
    uint32_t shadow_cu_prog_ = 0;
    uint32_t resolve_fxaa_prog_ = 0;
    uint32_t resolve_fxaa_mood_prog_ = 0;
    uint32_t resolve_lite_prog_[2]{};  // without and with smooth edges
    uint32_t resolve_fast_prog_ = 0;
    uint32_t resolve_blit_prog_ = 0;
    uint32_t crack_prog_ = 0;
    int32_t crack_u_vp_ = -1, crack_u_lo_ = -1, crack_u_hi_ = -1, crack_u_stage_ = -1;
    uint32_t crack_tex_ = 0;
    SmallBoxList crack_shape_{};
    float crack_progress_ = 0.0f;
    uint32_t outline_prog_ = 0;
    int32_t outline_u_vp_ = -1, outline_u_lo_ = -1, outline_u_hi_ = -1, outline_u_color_ = -1;
    OutlineStyle outline_style_;
    float min_light_ = 0.0f;
    std::vector<std::pair<SmallBoxList, int>> other_cracks_;
    bool outline_active_ = false;
    AABB outline_box_{};
    void draw_block_overlays(const TexturedFrameParams& p, TexturedRenderStats& stats);
    uint32_t dummy_vao_ = 0;
    uint32_t quad_vao_ = 0;
    uint32_t op_vbo_ = 0, cuc_vbo_ = 0, cu_vbo_ = 0, fl_vbo_ = 0, tr_vbo_ = 0;
    uint32_t op_cap_ = 0, cuc_cap_ = 0, cu_cap_ = 0, fl_cap_ = 0, tr_cap_ = 0;
    uint32_t op_count_ = 0, cuc_count_ = 0, cu_count_ = 0, fl_count_ = 0, tr_count_ = 0;
    uint32_t mdi_vbo_ = 0;
    DrawArraysIndirectCommand* mdi_ptr_ = nullptr;
    uint32_t mdi_slot_ = 0;
    uint32_t mdi_cursor_ = 0;
    void* fences_[kMdiSlots]{};
    uint64_t total_quads_ = 0;
    uint32_t live_section_count_ = 0;

    RangePool op_pool_{1048576u};
    RangePool cuc_pool_{262144u};
    RangePool cu_pool_{262144u};
    RangePool fl_pool_{262144u};
    RangePool tr_pool_{131072u};
    std::unordered_map<SectionKey, uint32_t, SectionKeyHash> section_map_;
    std::vector<uint32_t> free_sections_;
    std::vector<uint8_t> bfs_visited_;
    struct BfsNode { uint32_t idx; uint8_t enter_face; uint8_t forbid_mask; };
    std::vector<BfsNode> bfs_queue_;
    std::vector<uint32_t> op_fx_secs_;
    std::vector<uint32_t> op_pbr_secs_;
    std::vector<uint32_t> op_fade_secs_;
    std::vector<uint32_t> vis_sort_tmp_;
    bool direct_pvp_active_ = false;
    bool trail_applied_ = false;
    float direct_exposure_ = 0.72f;
    uint32_t last_target_fbo_ = 0;
    int32_t anim_remap_[32]{};
    int n_anim_ = 0;
    float vibrance_ = 0.0f;
    std::function<void()> first_draws_;

    uint32_t albedo_arr_ = 0;
    float albedo_aniso_ = 2.0f;
    uint32_t normal_arr_ = 0;
    uint32_t spec_arr_ = 0;
    uint32_t cloud_tex_ = 0;
    uint32_t wave_tex_ = 0;
    Ss2PackMeta pack_meta_{};
    std::string tex_format_name_ = "none";

    // Octahedral baked sky dome (Luxium sky_bake technique)
    uint32_t sky_bake_fbo_ = 0;
    uint32_t sky_bake_tex_ = 0;
    bool sky_bake_valid_ = false;
    int last_bake_dim_ = -999;
    int last_bake_skybox_ = -1;
    bool last_bake_clouds_ = true;
    bool last_bake_uw_ = false;
    bool last_bake_lava_ = false;
    float last_bake_tod_ = -9999.0f;
    float last_bake_wet_ = -1.0f;
    float last_bake_snow_ = -1.0f;

    uint32_t hdr_fbo_ = 0;
    uint32_t hdr_color_tex_ = 0;
    uint32_t hdr_depth_tex_ = 0;
    uint32_t bloom_fbo_a_ = 0;
    uint32_t bloom_tex_a_ = 0;
    uint32_t bloom_fbo_b_ = 0;
    uint32_t bloom_tex_b_ = 0;
    uint32_t bloom_w_ = 256;
    uint32_t bloom_h_ = 192;
    uint32_t win_w_ = 1024;
    uint32_t win_h_ = 768;
    uint32_t hdr_w_ = 1024;
    uint32_t hdr_h_ = 768;
    float hdr_scale_ = 1.0f;
    float adapted_exposure_ = 0.85f;

    int shadow_res_ = 512;
    uint32_t world_shadow_fbo_ = 0;
    uint32_t world_shadow_tex_ = 0;
    uint32_t shadow_fbo_ = 0;
    uint32_t shadow_tex_ = 0;
    uint32_t active_shadow_tex_ = 0;
    bool shadow_prepared_ = false;
    bool shadow_world_dirty_ = true;
    bool shadow_valid_ = false;
    float last_shadow_rebuild_sec_ = -10.0f;
    Vec3 last_shadow_eye_{1e9f, 1e9f, 1e9f};
    Vec3 last_shadow_sun_{0.0f, 1.0f, 0.0f};
    Mat4 light_vp_{};

    uint32_t gpu_query_ = 0;
    bool query_pending_ = false;
    bool query_active_ = false;
    uint32_t query_start_frame_ = 0;
    uint32_t frame_idx_ = 0;

    Frustum last_frustum_{};
    WorldLightingState last_light_{};
    std::vector<TexturedSectionMesh> sections_;
    std::vector<uint32_t> vis_secs_;

    // Occlusion of whole 32^3 groups. A group that was hidden lately is held back until everything else is drawn, then its
    // bounding box is tested against that same frame's depth and the GPU itself skips the draw if no pixel passed. Results
    // read back a few frames later only decide which groups are worth testing, so nothing ever pops in late.
    struct OccGroup {
        Vec3 mn{}, mx{};
        uint64_t frame = 0;
        uint32_t quads = 0;
        int32_t draw = -1;       // index into occ_draws_ this frame
        bool hidden = false;
        bool keep_visible = false;
    };
    struct OccDraw {
        uint32_t group = 0, query = 0;
        std::vector<uint32_t> secs;
    };
    static constexpr uint32_t kOccLag = 5;         // one more than the frames the GPU can be behind
    static constexpr uint32_t kOccQueries = 96;    // per frame
    static constexpr uint32_t kOccMinQuads = 192;  // smaller groups are cheaper to draw than to test
    uint32_t occ_group_for(const SectionKey& key);
    void occ_split_visible(const TexturedFrameParams& p, bool enabled);
    void occ_test_boxes(const TexturedFrameParams& p);
    /// Draws one kind of geometry of every held back group. `push` appends a section's commands.
    template <typename Push>
    void occ_draw_hidden(uint32_t vbo, TexturedRenderStats& stats, Push&& push);
    uint32_t occ_prog_ = 0;
    int32_t occ_u_vp_ = -1, occ_u_min_ = -1, occ_u_max_ = -1;
    uint32_t occ_queries_[kOccLag][kOccQueries]{};
    std::vector<uint32_t> occ_pending_[kOccLag];   // group per query
    std::unordered_map<SectionKey, uint32_t, SectionKeyHash> occ_map_;
    std::vector<OccGroup> occ_groups_;
    std::vector<uint32_t> occ_frame_groups_;
    std::vector<uint32_t> occ_retest_;
    std::vector<OccDraw> occ_draws_;
    uint32_t occ_draw_count_ = 0;
    uint64_t occ_frame_ = 0;

    struct WorldUniforms {
        int32_t vp = -1, light_vp = -1, eye = -1, sun_dir = -1, sun_col = -1;
        int32_t sky_zen = -1, sky_hor = -1, ground_col = -1;
        int32_t time = -1, fog_params = -1, torch_flicker = -1;
        int32_t shadow_en = -1, wetness = -1, underwater = -1, in_lava = -1, fog_en = -1;
        int32_t depth_params = -1, chunk_fade = -1;
        int32_t dyn_count = -1, dyn_vtx_start = -1, dyn_pos_r = -1, dyn_col = -1;
        int32_t anim_count = -1, anim_remap = -1;
        int32_t wind_vec = -1, player_pos = -1, season_tint = -1;
        int32_t pbr_strength = -1, mood_id = -1, direct_exp = -1;
        int32_t clouds_en = -1, day_factor = -1;
        int32_t amb_down = -1, amb_rise = -1, amb_base = -1, block_light = -1, glow = -1, block_day = -1, sun_light = -1;
        int32_t fog_color = -1, fog_sun = -1, shadow_mat = -1, cloud_amt = -1, dyn_exp = -1;
    };
    WorldUniforms op_pbr_u_[4]{}, op_fx_u_{}, op_bal_u_{}, op_bal_dir_u_{}, op_bal_dyn_u_{}, op_bal_dyn_dir_u_{};
    WorldUniforms op_pvp_u_{}, op_pvp_dir_u_{}, op_pvp_dyn_u_{}, op_pvp_dyn_dir_u_{};
    WorldUniforms cu_u_{}, cu_dir_u_{}, cu_pvp_u_{}, cu_pvp_dir_u_{}, tr_u_{}, tr_dir_u_{};
    int32_t tr_u_wave_cs_ = -1, tr_dir_u_wave_cs_ = -1;
    int32_t sh_op_vp_ = -1, sh_cu_vp_ = -1, sh_cu_time_ = -1;
    int32_t s_u_inv_vp_ = -1, s_u_eye_ = -1, s_u_sun_dir_ = -1, s_u_time_ = -1;
    int32_t s_u_tod_ = -1, s_u_zen_ = -1, s_u_hor_ = -1, s_u_day_ = -1;
    int32_t s_u_clouds_ = -1, s_u_dim_ = -1, s_u_underwater_ = -1, s_u_in_lava_ = -1, s_u_wetness_ = -1, s_u_moon_right_ = -1, s_u_direct_exp_ = -1;
    int32_t s_d_inv_vp_ = -1, s_d_eye_ = -1, s_d_sun_dir_ = -1, s_d_zen_ = -1, s_d_hor_ = -1;
    int32_t s_d_time_ = -1, s_d_day_ = -1, s_d_clouds_ = -1, s_d_wetness_ = -1, s_d_direct_exp_ = -1;
    int32_t sb_u_sun_dir_ = -1, sb_u_zen_ = -1, sb_u_hor_ = -1, sb_u_time_ = -1, sb_u_day_ = -1;
    int32_t sb_u_clouds_ = -1, sb_u_wetness_ = -1, sb_u_dim_ = -1, sb_u_uw_ = -1, sb_u_lava_ = -1;
    struct SkySampleLocs {
        int32_t inv_vp = -1, eye = -1, sun_dir = -1, moon_right = -1;
        int32_t time = -1, tod = -1, day = -1, sun_clear = -1, direct_exp = -1;
    };
    SkySampleLocs ss_u_{}, ss_dir_u_{};
    int32_t bl_ext_inv_hdr_ = -1;
    int32_t bl_blur_inv_bloom_ = -1;
    int32_t r_fxaa_inv_res_ = -1, r_fxaa_exposure_ = -1, r_fxaa_rcas_ = -1;
    int32_t r_fxaa_m_inv_res_ = -1, r_fxaa_m_exposure_ = -1, r_fxaa_m_mood_ = -1, r_fxaa_m_vig_ = -1, r_fxaa_m_uw_ = -1, r_fxaa_m_extra_ = -1, r_fxaa_m_rcas_ = -1;
    int32_t r_fxaa_m_sun_ = -1, r_fxaa_m_wetness_ = -1, r_fxaa_m_time_ = -1;
    int32_t r_fast_inv_res_ = -1, r_fast_exposure_ = -1, r_fast_mood_ = -1, r_fast_vig_ = -1, r_fast_uw_ = -1, r_fast_extra_ = -1, r_fast_rcas_ = -1;
    int32_t r_fast_sun_ = -1, r_fast_wetness_ = -1, r_fast_time_ = -1;
    int32_t r_fxaa_m_bloom_ = -1, r_fast_bloom_ = -1;
    int32_t r_blit_exposure_ = -1;
};

}  // namespace ss
