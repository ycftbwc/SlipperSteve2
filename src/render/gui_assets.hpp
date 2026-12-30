#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ss {

/// Font, HUD sprites and block damage stages read from the player's own resource packs, packed for the HUD atlas.
/// Every size is baked at its exact pixel size, so the HUD can sample with GL_NEAREST and stay sharp.
class GuiAssets {
public:
    static constexpr uint32_t kW = 1024;
    static constexpr uint32_t kH = 1024;
    static constexpr uint32_t kMaxGuiScale = 3;

    enum Sprite : uint8_t {
        HOTBAR, HOTBAR_SEL, XP_BG, XP_FILL,
        HEART_BG, HEART_FULL, HEART_HALF, HEART_GOLD_FULL, HEART_GOLD_HALF,
        ARMOR_EMPTY, ARMOR_HALF, ARMOR_FULL,
        FOOD_BG, FOOD_HALF, FOOD_FULL,
        SPRITE_COUNT
    };
    struct Rect {
        uint16_t x = 0, y = 0, w = 0, h = 0;
    };
    struct Glyph {
        Rect cell{};             // atlas pixels
        float w = 0.0f;          // drawn width in GUI pixels (the em is 8)
        float advance = 0.0f;    // pen advance in GUI pixels
    };

    std::vector<uint8_t> pixels;          // kW * kH RGBA
    std::vector<uint8_t> destroy_stages;  // 10 square RGBA images
    uint32_t destroy_res = 0;
    bool has_sprites = false;
    std::vector<Rect> dirty;              // cells written since the last upload

    ~GuiAssets();
    GuiAssets();
    GuiAssets(const GuiAssets&) = delete;
    GuiAssets& operator=(const GuiAssets&) = delete;

    /// `font8x8` is the built-in fallback (95 glyphs from ' ', 8 rows, bit 0 = left pixel).
    void load(const std::string& pack_dir, const std::string& jar_path, const uint8_t (*font8x8)[8]);

    Rect sprite(Sprite s, uint32_t gui_scale) const { return sprites_[gui_scale - 1u][s]; }
    /// Glyph for a code point, using the baked size closest to `px` screen pixels per em.
    Glyph glyph(uint32_t cp, float px);
    float advance(uint32_t cp);

    /// Position of a code point in ascii.png, or -1 (FontRenderer's fixed table).
    static int ascii_index(uint32_t cp);
    /// Reads one UTF-8 code point and advances `i`; broken bytes become U+FFFD.
    static uint32_t next_code_point(std::string_view s, size_t& i);

private:
    struct DynGlyph {
        uint32_t cp = 0;
        uint16_t slot = 0;
        float w = 0.0f;
        bool present = false;
    };

    void bake_fallback(const uint8_t (*font8x8)[8]);
    bool bake_packs(const std::vector<std::string>& archives);
    const DynGlyph& dynamic_glyph(uint32_t cp);

    float ascii_w_[256]{};  // drawn width in GUI pixels
    Rect sprites_[kMaxGuiScale][SPRITE_COUNT]{};
    std::vector<DynGlyph> dyn_;
    int unicode_fd_ = -1;   // 32 bytes (16x16 bits) per code point of the basic plane
};

}  // namespace ss
