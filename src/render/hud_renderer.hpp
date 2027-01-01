#pragma once

#include "core/mc_text.hpp"
#include "render/gui_assets.hpp"
#include "render/item_atlas.hpp"
#include "render/sky_tiles.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ss {

struct HudQuad {
    float x, y, w, h;
    uint32_t uv0;   // packUnorm2x16(u0, v0)
    uint32_t uv1;   // packUnorm2x16(u1, v1)
    uint8_t r, g, b, a;
};
static_assert(sizeof(HudQuad) == 28, "HudQuad must be 28 bytes");

class HudRenderer {
public:
    HudRenderer() = default;
    ~HudRenderer();

    HudRenderer(const HudRenderer&) = delete;
    HudRenderer& operator=(const HudRenderer&) = delete;

    bool init(const std::string& pack_dir = {}, const std::string& jar_path = {});
    /// Item icons fill the top of the atlas; their V coordinates shrink by this factor.
    static constexpr uint32_t kAtlasW = ItemTextureAtlas::kAtlasW;
    static constexpr uint32_t kGuiY = ItemTextureAtlas::kAtlasH;
    static constexpr uint32_t kAtlasH = kGuiY + GuiAssets::kH;
    static constexpr float kItemVScale = static_cast<float>(kGuiY) / static_cast<float>(kAtlasH);
    void destroy();

    void begin_frame(uint32_t frame_slot);
    void upload_item_atlas(const uint8_t* rgba);
    uint32_t atlas_tex() const { return atlas_tex_; }
    void push_rect(float x, float y, float w, float h, uint32_t rgba);
    void push_textured_rect(float x, float y, float w, float h,
                            float u0, float v0, float u1, float v1, uint32_t rgba = 0xFFFFFFFFu);
    /// Draws text with section-sign formatting; `rgba` colors what has no color code of its own.
    void push_text(float x, float y, float scale, uint32_t rgba, std::string_view text, bool shadow = true);
    /// Pixel width push_text() will use, so labels can be centered with the proportional font.
    float text_width(std::string_view text, float scale = 1.0f);
    /// Breaks formatted text into lines of at most `max_w` pixels; colors continue on the next line.
    void wrap_text(std::string_view text, float max_w, float scale, std::vector<std::string>& out, std::string_view indent = {});
    /// Drives the scrambling of obfuscated text, 20 per second.
    void set_tick(uint64_t tick) { tick_ = tick; }
    void push_part(float x, float y, float w, float h, const GuiAssets::Rect& r, uint32_t rgba = 0xFFFFFFFFu) { push_atlas_rect(x, y, w, h, r, rgba); }
    void push_face(uint32_t index, float x, float y, float size, uint32_t rgba = 0xFFFFFFFFu) { push_atlas_rect(x, y, size, size, gui_.face(index), rgba); }
    void push_border(float x, float y, float w, float h, float t, uint32_t rgba);
    /// Vertical gradient in a few bands.
    void push_gradient(float x, float y, float w, float h, uint32_t top, uint32_t bottom);
    GuiAssets& gui_mut() { return gui_; }
    /// Opacity of everything pushed from now on, until the next frame or the next call.
    void set_fade(float a) { fade_ = a < 0.02f ? 0.0f : a > 1.0f ? 1.0f : a; }
    /// Everything pushed since `mark` can be moved, scaled around a point and faded together.
    size_t mark() const { return staging_.size(); }
    void animate(size_t from, float scale, float cx, float cy, float dx, float dy, float alpha) {
        for (size_t i = from; i < staging_.size(); ++i) {
            HudQuad& q = staging_[i];
            q.x = cx + (q.x - cx) * scale + dx;
            q.y = cy + (q.y - cy) * scale + dy;
            q.w *= scale;
            q.h *= scale;
            q.a = static_cast<uint8_t>(static_cast<float>(q.a) * (alpha < 0.0f ? 0.0f : alpha > 1.0f ? 1.0f : alpha));
        }
    }
    /// Copies a piece of a framebuffer (top left origin) into the atlas.
    void copy_to_atlas(uint32_t fbo, uint32_t fb_h, int x, int y, const GuiAssets::Rect& to);
    void push_sprite(GuiAssets::Sprite s, float x, float y, uint32_t gui_scale, float fraction = 1.0f, uint32_t rgba = 0xFFFFFFFFu);
    const GuiAssets& gui() const { return gui_; }
    void push_crosshair(uint32_t win_w, uint32_t win_h, uint32_t rgba = 0xE6FFFFFFu);
    void push_hitmarker(uint32_t win_w, uint32_t win_h, uint32_t rgba = 0xFF33EEFFu);
    void push_cursor(float x, float y);
    void end_and_draw(uint32_t win_w, uint32_t win_h, bool already_2d_state = false, SkyTiles* sky = nullptr);
    uint32_t last_quad_count() const { return last_quad_count_; }

private:
    void push_glyphs(float x, float y, float scale, uint32_t rgba, std::string_view text, bool shadow_pass);
    void push_atlas_rect(float x, float y, float w, float h, const GuiAssets::Rect& r, uint32_t rgba);

    GuiAssets gui_;
    std::vector<uint8_t> dirty_px_;
    uint64_t tick_ = 0;
    static constexpr uint32_t kHudSlots = 4;
    static constexpr uint32_t kMaxQuads = 8192;

    uint32_t program_ = 0;
    int32_t u_screen_loc_ = -1;
    uint32_t vao_ = 0;
    uint32_t atlas_tex_ = 0;
    uint32_t atlas_fbo_ = 0;
    float fade_ = 1.0f;
    uint32_t faded(uint32_t c) const { return (c & 0xFFFFFFu) | (static_cast<uint32_t>(static_cast<float>(c >> 24) * fade_) << 24); }
    uint32_t ring_vbo_ = 0;
    HudQuad* ring_ptr_ = nullptr;
    std::vector<HudQuad> staging_;
    std::vector<HudQuad> last_uploaded_;
    uint32_t cached_slot_ = 0;
    uint32_t cached_count_ = 0;
    uint64_t cached_hash_ = 0;
    TileMask cached_tiles_{};
    uint32_t cached_tiles_w_ = 0;
    uint32_t cached_tiles_h_ = 0;
    uint32_t last_quad_count_ = 0;
    uint32_t last_win_w_ = 0;
    uint32_t last_win_h_ = 0;

    uint32_t white_uv_ = 0;
    uint32_t cursor_uv0_ = 0;
    uint32_t cursor_uv1_ = 0;
};

}  // namespace ss
