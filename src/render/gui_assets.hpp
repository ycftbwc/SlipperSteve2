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
    static constexpr uint32_t kW = 2048;
    static constexpr uint32_t kH = 1280;
    static constexpr uint32_t kMaxGuiScale = 3;

    enum Sprite : uint8_t {
        HOTBAR, HOTBAR_SEL, XP_BG, XP_FILL,
        HEART_BG, HEART_FULL, HEART_HALF, HEART_GOLD_FULL, HEART_GOLD_HALF,
        ARMOR_EMPTY, ARMOR_HALF, ARMOR_FULL,
        FOOD_BG, FOOD_HALF, FOOD_FULL,
        BUTTON_OFF, BUTTON, BUTTON_HOVER,
        BOSS_BG, BOSS_FILL, JUMP_BG, JUMP_FILL,
        PING_5, PING_4, PING_3, PING_2, PING_1, PING_NONE,
        HEART_BG_BLINK, HEART_POISON_FULL, HEART_POISON_HALF, HEART_WITHER_FULL, HEART_WITHER_HALF,
        AIR_FULL, AIR_POP, MOUNT_BG, MOUNT_FULL, MOUNT_HALF,
        HUNGER_BG, HUNGER_FULL, HUNGER_HALF, CROSSHAIR, SATURATION_FULL, SATURATION_HALF,
        POTION_FIRST,
        SPRITE_COUNT = POTION_FIRST + 24
    };
    /// Icon of a status effect (Potion.statusIconIndex), false for effects without one.
    static bool potion_sprite(int effect_id, Sprite& out);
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

    /// Loads one container screen (inventory, generic_54, furnace, ...) into the atlas. Only one is kept.
    bool load_container(const std::string& name, uint32_t gui_scale);
    /// Atlas rectangle of a part of the loaded container texture, given in GUI pixels.
    Rect container_part(uint32_t x, uint32_t y, uint32_t w, uint32_t h) const;

    /// Frames of the burning block, for the view from inside a fire.
    static constexpr uint32_t kFireFrames = 16;
    static Rect fire_frame(uint32_t i) { return {static_cast<uint16_t>(1792u + (i % 8u) * 32u), static_cast<uint16_t>(800u + (i / 8u) * 32u), 32, 32}; }
    /// Where the picture of the own player for the inventory screen goes.
    static Rect portrait_rect(uint32_t scale) { return {1800, 580, static_cast<uint16_t>(49u * scale), static_cast<uint16_t>(70u * scale)}; }

    /// 8x8 player faces for chat and the player list. 0 and 1 are Steve and Alex.
    static constexpr uint32_t kMaxFaces = 1024;
    Rect face(uint32_t index) const;
    /// `rgba` is a 64x64 skin; the hat layer is drawn over the face.
    void set_face(uint32_t index, const uint8_t* rgba);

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
    std::vector<std::string> archives_;
    std::string container_;
    uint32_t container_scale_ = 0;
    bool container_ok_ = false;
    int unicode_fd_ = -1;   // 32 bytes (16x16 bits) per code point of the basic plane
};

}  // namespace ss
