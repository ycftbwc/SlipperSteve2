#pragma once

#include <cstdint>
#include <string>

namespace ss {

enum BlockRenderKind : uint8_t {
    BLK_KIND_AIR = 0,
    BLK_KIND_OPAQUE = 1,
    BLK_KIND_TRANSLUCENT = 2,
    BLK_KIND_CUTOUT = 3,
};

enum BlockVisualShape : uint8_t {
    SHAPE_CUBE = 0,
    SHAPE_CROSS = 1,
    SHAPE_SLAB_BOTTOM = 2,
    SHAPE_SLAB_TOP = 3,
    SHAPE_STAIR = 4,
    SHAPE_TORCH = 5,
    SHAPE_WATER = 6,
    SHAPE_CARPET = 7,
    SHAPE_SNOW_LAYER = 8,
    SHAPE_FENCE = 9,
    SHAPE_PANE = 10,
    SHAPE_LILY = 11,
    SHAPE_LADDER = 12,
    SHAPE_RAIL = 13,
    SHAPE_DOOR = 14,
    SHAPE_TRAPDOOR = 15,
    SHAPE_VINE = 16,
    SHAPE_CACTUS = 17,
    SHAPE_FARMLAND = 18,
    SHAPE_CHEST = 19,
    SHAPE_BED = 20,
    SHAPE_PRESSURE_PLATE = 21,
    SHAPE_BUTTON = 22,
    SHAPE_ENCHANT_TABLE = 23,
    SHAPE_CAKE = 24,
    SHAPE_LOW_SLAB = 25,
    SHAPE_WALL = 26,
    SHAPE_FENCE_GATE = 27,
    SHAPE_SOUL_SAND = 28,
    SHAPE_ANVIL = 29,
    SHAPE_HOPPER = 30,
    SHAPE_SIGN = 31,
    SHAPE_BANNER = 32,
    SHAPE_FIRE = 33,
    SHAPE_POT = 34,
    SHAPE_LEVER = 35,
    SHAPE_TRIPWIRE_HOOK = 36,
    SHAPE_PISTON_HEAD = 37,
    SHAPE_BREWING_STAND = 38,
    SHAPE_CAULDRON = 39,
    SHAPE_END_PORTAL = 40,
    SHAPE_END_PORTAL_FRAME = 41,
    SHAPE_DRAGON_EGG = 42,
    SHAPE_COCOA = 43,
    SHAPE_BEACON = 44,
    SHAPE_SKULL = 45,
};

enum TexFlags : uint16_t {
    TEX_FLAG_BIOME_TINT = 1u << 0,
    TEX_FLAG_GRASS_SIDE_OVERLAY = 1u << 1,
    TEX_FLAG_EMISSIVE = 1u << 2,
    TEX_FLAG_WIND_SWAY = 1u << 3,
    TEX_FLAG_WATER = 1u << 4,
    TEX_FLAG_CUTOUT = 1u << 5,
    TEX_FLAG_TRANSLUCENT = 1u << 6,
    TEX_FLAG_RAND_ROT = 1u << 7,
    TEX_FLAG_ANIMATED = 1u << 8,
};

struct BlockMaterialInfo {
    uint8_t sound_group = 0;           // 0=stone,1=wood,2=grass,3=sand,4=gravel,5=metal,6=glass,7=wool,8=snow,9=water
    float acoustic_absorption = 0.25f; // 0..1 high-freq absorption per bounce
    float acoustic_reflectivity = 0.55f;
    float light_r = 0.0f;
    float light_g = 0.0f;
    float light_b = 0.0f;
    bool footstep_soft = false;
};

const BlockMaterialInfo& material_for_block(uint16_t bid);

struct BlockPalette {
    uint32_t state_color[4096]{};
    uint8_t state_kind[4096]{};
    uint8_t state_occludes[4096]{};
    uint8_t state_shape[4096]{};
    uint16_t face_layer[4096][6]{};
    uint16_t face_flags[4096][6]{};
    uint32_t loaded_pack_textures = 0;
    bool full_visuals_enabled = false;

    void init_defaults(bool remove_ground_foliage = true);
    void enable_full_visuals();
    void load_from_local_packs(const std::string& pack_dir, const std::string& jar_path, bool remove_ground_foliage);
    void rebuild_occludes();

    uint32_t color_for_state(uint16_t state) const {
        return (state < 4096u) ? state_color[state] : 0u;
    }

    uint8_t kind_for_state(uint16_t state) const {
        return (state < 4096u) ? state_kind[state] : BLK_KIND_AIR;
    }

    bool occludes_for_state(uint16_t state) const {
        return (state < 4096u) ? (state_occludes[state] != 0u) : false;
    }

    uint8_t shape_for_state(uint16_t state) const {
        return (state < 4096u) ? state_shape[state] : SHAPE_CUBE;
    }

    uint16_t layer_for_face(uint16_t state, uint32_t face) const {
        return (state < 4096u && face < 6u) ? face_layer[state][face] : 0xFFFFu;
    }

    uint16_t flags_for_face(uint16_t state, uint32_t face) const {
        return (state < 4096u && face < 6u) ? face_flags[state][face] : 0u;
    }
};

}  // namespace ss
