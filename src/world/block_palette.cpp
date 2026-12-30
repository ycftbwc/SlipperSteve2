#include "world/block_palette.hpp"
#include "core/disk_cache.hpp"
#include "physics/collision.hpp"
#include "world/zip_png.hpp"

#include <cstring>
#include <vector>

namespace ss {

namespace {

constexpr uint32_t rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    return static_cast<uint32_t>(r) |
           (static_cast<uint32_t>(g) << 8) |
           (static_cast<uint32_t>(b) << 16) |
           (static_cast<uint32_t>(a) << 24);
}

constexpr uint32_t kDyeColors[16] = {
    rgba(235, 235, 235),  // 0 white
    rgba(219, 125, 62),   // 1 orange
    rgba(179, 80, 188),   // 2 magenta
    rgba(107, 138, 201),  // 3 light_blue
    rgba(225, 198, 48),   // 4 yellow
    rgba(65, 174, 56),    // 5 lime
    rgba(208, 132, 153),  // 6 pink
    rgba(64, 64, 64),     // 7 gray
    rgba(154, 161, 161),  // 8 silver
    rgba(46, 110, 137),   // 9 cyan
    rgba(126, 61, 181),   // 10 purple
    rgba(46, 56, 141),    // 11 blue
    rgba(79, 50, 31),     // 12 brown
    rgba(53, 70, 27),     // 13 green
    rgba(150, 52, 48),    // 14 red
    rgba(25, 22, 22),     // 15 black
};

constexpr const char* kDyeTextureSuffix[16] = {
    "white", "orange", "magenta", "light_blue",
    "yellow", "lime", "pink", "gray",
    "silver", "cyan", "purple", "blue",
    "brown", "green", "red", "black",
};

constexpr uint32_t kWoodColors[6] = {
    rgba(162, 130, 78),   // 0 oak
    rgba(115, 85, 50),    // 1 spruce
    rgba(210, 198, 142),  // 2 birch
    rgba(170, 122, 86),   // 3 jungle
    rgba(186, 104, 60),   // 4 acacia
    rgba(68, 44, 24),     // 5 dark_oak
};

constexpr uint32_t kClayColors[16] = {
    rgba(209, 178, 161), rgba(161, 83, 37),  rgba(149, 88, 108), rgba(113, 108, 137),
    rgba(186, 133, 35),  rgba(103, 117, 52), rgba(161, 78, 78),  rgba(57, 42, 35),
    rgba(135, 106, 97),  rgba(86, 91, 91),   rgba(118, 70, 86),  rgba(74, 59, 91),
    rgba(77, 51, 35),    rgba(76, 83, 42),   rgba(143, 61, 46),  rgba(37, 22, 16),
};

}  // namespace

void BlockPalette::init_defaults(bool remove_ground_foliage) {
    std::memset(state_color, 0, sizeof(state_color));
    std::memset(state_kind, BLK_KIND_AIR, sizeof(state_kind));
    loaded_pack_textures = 0;

    auto set_all_meta = [&](int id, uint32_t col, uint8_t kind = BLK_KIND_OPAQUE) {
        if (id < 0 || id >= 256) return;
        for (int m = 0; m < 16; ++m) {
            const int st = (id << 4) | m;
            state_color[st] = col;
            state_kind[st] = kind;
        }
    };
    auto set_meta = [&](int id, int meta, uint32_t col, uint8_t kind = BLK_KIND_OPAQUE) {
        const int st = ((id & 0xFF) << 4) | (meta & 0xF);
        state_color[st] = col;
        state_kind[st] = kind;
    };

    // Baseline neutral stone/gray fallback for unknown solid blocks so nothing disappears
    for (int id = 1; id < 198; ++id) {
        set_all_meta(id, rgba(145, 145, 145), BLK_KIND_OPAQUE);
    }

    // Air, non-hitbox clutter, and paper-thin decoration blocks
    set_all_meta(0, 0u, BLK_KIND_AIR);
    set_all_meta(6, 0u, BLK_KIND_AIR);    // sapling
    set_all_meta(27, 0u, BLK_KIND_AIR);   // golden_rail
    set_all_meta(28, 0u, BLK_KIND_AIR);   // detector_rail
    set_all_meta(30, rgba(220, 220, 220, 150), BLK_KIND_TRANSLUCENT);  // web
    set_all_meta(36, 0u, BLK_KIND_AIR);   // piston_extension
    set_all_meta(50, 0u, BLK_KIND_AIR);   // torch (no hitbox)
    set_all_meta(51, 0u, BLK_KIND_AIR);   // fire (does not alter movement bounds)
    set_all_meta(55, 0u, BLK_KIND_AIR);   // redstone_wire
    set_all_meta(63, 0u, BLK_KIND_AIR);   // standing_sign
    set_all_meta(66, 0u, BLK_KIND_AIR);   // rail
    set_all_meta(68, 0u, BLK_KIND_AIR);   // wall_sign
    set_all_meta(69, 0u, BLK_KIND_AIR);   // lever
    set_all_meta(70, 0u, BLK_KIND_AIR);   // stone_pressure_plate
    set_all_meta(72, 0u, BLK_KIND_AIR);   // wooden_pressure_plate
    set_all_meta(75, 0u, BLK_KIND_AIR);   // unlit_redstone_torch
    set_all_meta(76, 0u, BLK_KIND_AIR);   // redstone_torch
    set_all_meta(77, 0u, BLK_KIND_AIR);   // stone_button
    set_all_meta(90, 0u, BLK_KIND_AIR);   // portal (does not impede movement)
    set_all_meta(93, 0u, BLK_KIND_AIR);   // unpowered_repeater
    set_all_meta(94, 0u, BLK_KIND_AIR);   // powered_repeater
    set_all_meta(111, 0u, BLK_KIND_AIR);  // waterlily (flat decoration)
    set_all_meta(119, 0u, BLK_KIND_AIR);  // end_portal (no hitbox)
    set_all_meta(127, 0u, BLK_KIND_AIR);  // cocoa
    set_all_meta(131, 0u, BLK_KIND_AIR);  // tripwire_hook
    set_all_meta(132, 0u, BLK_KIND_AIR);  // tripwire
    set_all_meta(140, 0u, BLK_KIND_AIR);  // flower_pot (no hitbox)
    set_all_meta(143, 0u, BLK_KIND_AIR);  // wooden_button
    set_all_meta(144, 0u, BLK_KIND_AIR);  // skull
    set_all_meta(147, 0u, BLK_KIND_AIR);  // light_weighted_pressure_plate
    set_all_meta(148, 0u, BLK_KIND_AIR);  // heavy_weighted_pressure_plate
    set_all_meta(149, 0u, BLK_KIND_AIR);  // unpowered_comparator
    set_all_meta(150, 0u, BLK_KIND_AIR);  // powered_comparator
    set_all_meta(157, 0u, BLK_KIND_AIR);  // activator_rail
    set_all_meta(166, 0u, BLK_KIND_AIR);  // barrier
    set_all_meta(171, 0u, BLK_KIND_AIR);  // carpet (flat 1/16 decoration)
    set_all_meta(176, 0u, BLK_KIND_AIR);  // standing_banner (no hitbox)
    set_all_meta(177, 0u, BLK_KIND_AIR);  // wall_banner (no hitbox)

    // Unconditionally cull all ground foliage/crops/vines that do not impede movement
    (void)remove_ground_foliage;
    for (int id : {31, 32, 37, 38, 39, 40, 59, 83, 104, 105, 115, 141, 142, 175}) {
        set_all_meta(id, 0u, BLK_KIND_AIR);
    }

    // Core terrain & PvP blocks
    set_all_meta(1, rgba(128, 128, 132));
    set_meta(1, 1, rgba(154, 108, 92));   // granite
    set_meta(1, 2, rgba(154, 108, 92));
    set_meta(1, 3, rgba(206, 206, 208));  // diorite
    set_meta(1, 4, rgba(206, 206, 208));
    set_meta(1, 5, rgba(132, 134, 130));  // andesite
    set_meta(1, 6, rgba(132, 134, 130));

    set_all_meta(2, rgba(86, 168, 70));    // grass
    set_all_meta(3, rgba(134, 96, 67));    // dirt
    set_all_meta(4, rgba(112, 112, 112));  // cobblestone
    for (int m = 0; m < 6; ++m) {
        set_meta(5, m, kWoodColors[m]);    // planks
        set_meta(53, 0, kWoodColors[0]);
        set_meta(125, m, kWoodColors[m]);  // double_wooden_slab
        set_meta(126, m, kWoodColors[m]);  // wooden_slab
        set_meta(126, m | 8, kWoodColors[m]);
    }
    set_all_meta(7, rgba(64, 64, 68));     // bedrock
    set_all_meta(8, rgba(46, 104, 212, 145), BLK_KIND_TRANSLUCENT);   // flowing_water
    set_all_meta(9, rgba(46, 104, 212, 145), BLK_KIND_TRANSLUCENT);   // water
    set_all_meta(10, rgba(235, 96, 24));   // flowing_lava
    set_all_meta(11, rgba(235, 96, 24));   // lava
    set_all_meta(12, rgba(219, 208, 160)); // sand
    set_meta(12, 1, rgba(178, 98, 44));    // red_sand
    set_all_meta(13, rgba(132, 126, 124)); // gravel
    set_all_meta(14, rgba(144, 140, 110)); // gold_ore
    set_all_meta(15, rgba(138, 132, 126)); // iron_ore
    set_all_meta(16, rgba(105, 105, 108)); // coal_ore
    set_all_meta(17, rgba(102, 78, 48));   // log
    set_all_meta(162, rgba(96, 84, 72));   // log2
    set_all_meta(18, rgba(62, 130, 52));   // leaves
    set_all_meta(161, rgba(62, 130, 52));  // leaves2
    set_all_meta(19, rgba(196, 194, 86));  // sponge
    set_all_meta(20, rgba(200, 232, 242, 95), BLK_KIND_TRANSLUCENT);   // glass
    set_all_meta(21, rgba(100, 116, 148)); // lapis_ore
    set_all_meta(22, rgba(36, 72, 168));   // lapis_block
    set_all_meta(24, rgba(218, 209, 158)); // sandstone
    set_all_meta(26, rgba(186, 48, 46));   // bed
    set_all_meta(41, rgba(244, 206, 56));  // gold_block
    set_all_meta(42, rgba(218, 222, 224)); // iron_block
    set_all_meta(43, rgba(164, 164, 164)); // double_stone_slab
    set_all_meta(44, rgba(164, 164, 164)); // stone_slab
    set_all_meta(45, rgba(152, 78, 62));   // brick_block
    set_all_meta(46, rgba(212, 60, 48));   // tnt
    set_all_meta(47, rgba(146, 116, 74));  // bookshelf
    set_all_meta(48, rgba(98, 122, 98));   // mossy_cobblestone
    set_all_meta(49, rgba(36, 26, 52));    // obsidian
    set_all_meta(54, rgba(158, 112, 54));  // chest
    set_all_meta(56, rgba(114, 152, 158)); // diamond_ore
    set_all_meta(57, rgba(94, 218, 212));  // diamond_block
    set_all_meta(58, rgba(150, 108, 68));  // crafting_table
    set_all_meta(60, rgba(96, 64, 38));    // farmland
    set_all_meta(61, rgba(108, 108, 108)); // furnace
    set_all_meta(62, rgba(128, 104, 88));  // lit_furnace
    set_all_meta(64, rgba(146, 112, 66));  // wooden_door
    set_all_meta(65, rgba(158, 128, 82, 150), BLK_KIND_TRANSLUCENT);  // ladder
    set_all_meta(67, rgba(112, 112, 112)); // stone_stairs
    set_all_meta(71, rgba(206, 210, 214)); // iron_door
    for (int m = 0; m < 16; ++m) {
        if ((m & 7) <= 1) set_meta(78, m, 0u, BLK_KIND_AIR);          // 0- and 1-layer snow culled
        else              set_meta(78, m, rgba(242, 248, 250), BLK_KIND_OPAQUE);
    }
    set_all_meta(79, rgba(138, 178, 245, 145), BLK_KIND_TRANSLUCENT); // ice
    set_all_meta(80, rgba(242, 248, 250)); // snow
    set_all_meta(81, rgba(42, 128, 48));   // cactus
    set_all_meta(82, rgba(158, 166, 178)); // clay
    set_all_meta(85, rgba(162, 130, 78));  // fence
    set_all_meta(86, rgba(208, 126, 36));  // pumpkin
    set_all_meta(87, rgba(112, 54, 52));   // netherrack
    set_all_meta(88, rgba(84, 64, 52));    // soul_sand
    set_all_meta(89, rgba(242, 206, 112)); // glowstone
    set_all_meta(91, rgba(232, 160, 48));  // lit_pumpkin
    set_all_meta(98, rgba(122, 122, 124)); // stonebrick
    set_all_meta(101, rgba(110, 114, 118, 175), BLK_KIND_TRANSLUCENT); // iron_bars
    set_all_meta(102, rgba(200, 232, 242, 95), BLK_KIND_TRANSLUCENT); // glass_pane
    struct WoodVariant { int id; uint8_t wood_idx; };
    static constexpr WoodVariant kFenceGates[6] = {
        {107, 0}, {183, 1}, {184, 2}, {185, 3}, {186, 5}, {187, 4},
    };
    for (const WoodVariant& fg : kFenceGates) {
        for (int m = 0; m < 16; ++m) {
            if ((m & 4) != 0) set_meta(fg.id, m, 0u, BLK_KIND_AIR);  // open fence gate has no hitbox
            else              set_meta(fg.id, m, kWoodColors[fg.wood_idx], BLK_KIND_OPAQUE);
        }
    }
    static constexpr WoodVariant kWoodExtras[10] = {
        {188, 1}, {189, 2}, {190, 3}, {191, 5}, {192, 4},  // wood fences
        {193, 1}, {194, 2}, {195, 3}, {196, 4}, {197, 5},  // wood doors
    };
    for (const WoodVariant& we : kWoodExtras) {
        set_all_meta(we.id, kWoodColors[we.wood_idx]);
    }
    set_all_meta(106, rgba(58, 118, 44, 150), BLK_KIND_TRANSLUCENT);  // vine (climbable)
    set_all_meta(108, rgba(152, 78, 62));  // brick_stairs
    set_all_meta(109, rgba(122, 122, 124));// stone_brick_stairs
    set_all_meta(110, rgba(110, 96, 116)); // mycelium
    set_all_meta(112, rgba(56, 30, 36));   // nether_brick
    set_all_meta(113, rgba(56, 30, 36));   // nether_brick_fence
    set_all_meta(114, rgba(56, 30, 36));   // nether_brick_stairs
    set_all_meta(121, rgba(220, 222, 164));// end_stone
    set_all_meta(128, rgba(218, 209, 158));// sandstone_stairs
    set_all_meta(129, rgba(118, 150, 128));// emerald_ore
    set_all_meta(130, rgba(36, 48, 52));   // ender_chest
    set_all_meta(133, rgba(48, 208, 108)); // emerald_block
    set_all_meta(134, kWoodColors[1]);
    set_all_meta(135, kWoodColors[2]);
    set_all_meta(136, kWoodColors[3]);
    set_all_meta(138, rgba(128, 228, 220));// beacon
    set_all_meta(139, rgba(112, 112, 112));// cobblestone_wall
    set_all_meta(152, rgba(176, 34, 24));  // redstone_block
    set_all_meta(155, rgba(232, 228, 220));// quartz_block
    set_all_meta(156, rgba(232, 228, 220));// quartz_stairs
    set_all_meta(163, kWoodColors[4]);
    set_all_meta(164, kWoodColors[5]);
    set_all_meta(165, rgba(112, 198, 96, 175), BLK_KIND_TRANSLUCENT); // slime
    set_all_meta(168, rgba(96, 162, 148)); // prismarine
    set_all_meta(169, rgba(188, 226, 214));// sea_lantern
    set_all_meta(170, rgba(206, 172, 68)); // hay_block
    set_all_meta(172, rgba(152, 94, 68));  // hardened_clay
    set_all_meta(173, rgba(24, 24, 26));   // coal_block
    set_all_meta(174, rgba(158, 194, 244));// packed_ice
    set_all_meta(179, rgba(180, 92, 38));  // red_sandstone
    set_all_meta(180, rgba(180, 92, 38));
    set_all_meta(181, rgba(180, 92, 38));
    set_all_meta(182, rgba(180, 92, 38));

    for (int m = 0; m < 16; ++m) {
        set_meta(35, m, kDyeColors[m], BLK_KIND_OPAQUE);   // wool
        set_meta(159, m, kClayColors[m], BLK_KIND_OPAQUE); // stained_hardened_clay
        const uint32_t dc = kDyeColors[m];
        const uint32_t tc = (dc & 0x00FFFFFFu) | (135u << 24);
        set_meta(95, m, tc, BLK_KIND_TRANSLUCENT);         // stained_glass
        set_meta(160, m, tc, BLK_KIND_TRANSLUCENT);        // stained_glass_pane
    }

    // Exhaustive sweep: any block state that cannot alter player movement is culled
    for (uint16_t st = 0; st < 4096u; ++st) {
        if (!block_affects_movement(st)) {
            state_color[st] = 0u;
            state_kind[st] = BLK_KIND_AIR;
        }
    }
    for (uint16_t st = 0; st < 4096u; ++st) {
        state_shape[st] = SHAPE_CUBE;
        for (int f = 0; f < 6; ++f) {
            face_layer[st][f] = 0xFFFFu;
            face_flags[st][f] = 0u;
        }
    }
    full_visuals_enabled = false;
    rebuild_occludes();
}

void BlockPalette::enable_full_visuals() {
    full_visuals_enabled = true;
    auto set_vis = [&](int id, uint8_t kind, uint8_t shape) {
        for (int m = 0; m < 16; ++m) {
            const int st = (id << 4) | m;
            state_kind[st] = kind;
            state_shape[st] = shape;
            if (state_color[st] == 0u && kind != BLK_KIND_AIR) {
                state_color[st] = rgba(160, 160, 160);
            }
        }
    };

    for (int id = 1; id < 198; ++id) {
        for (int m = 0; m < 16; ++m) {
            const int st = (id << 4) | m;
            state_kind[st] = BLK_KIND_OPAQUE;
            state_shape[st] = SHAPE_CUBE;
            if (state_color[st] == 0u) {
                state_color[st] = rgba(160, 160, 160);
            }
        }
    }
    // Truly invisible / technical blocks stay AIR
    set_vis(0, BLK_KIND_AIR, SHAPE_CUBE);    // air
    set_vis(36, BLK_KIND_AIR, SHAPE_CUBE);   // piston_extension
    set_vis(166, BLK_KIND_AIR, SHAPE_CUBE);  // barrier

    // Water & translucent blocks
    set_vis(8, BLK_KIND_TRANSLUCENT, SHAPE_WATER);
    set_vis(9, BLK_KIND_TRANSLUCENT, SHAPE_WATER);
    set_vis(20, BLK_KIND_TRANSLUCENT, SHAPE_CUBE);   // clear glass
    set_vis(79, BLK_KIND_TRANSLUCENT, SHAPE_CUBE);   // ice
    set_vis(90, BLK_KIND_TRANSLUCENT, SHAPE_CUBE);   // portal
    set_vis(95, BLK_KIND_TRANSLUCENT, SHAPE_CUBE);   // stained glass
    set_vis(160, BLK_KIND_TRANSLUCENT, SHAPE_PANE);  // stained glass pane
    set_vis(165, BLK_KIND_TRANSLUCENT, SHAPE_CUBE);  // slime

    // Cutout alpha-tested foliage, flora, crops, signs, hooks, banners
    set_vis(6, BLK_KIND_CUTOUT, SHAPE_CROSS);     // sapling
    set_vis(18, BLK_KIND_CUTOUT, SHAPE_CUBE);     // leaves
    set_vis(161, BLK_KIND_CUTOUT, SHAPE_CUBE);    // leaves2
    set_vis(30, BLK_KIND_CUTOUT, SHAPE_CROSS);    // cobweb
    set_vis(31, BLK_KIND_CUTOUT, SHAPE_CROSS);    // tallgrass / fern / deadbush
    set_vis(32, BLK_KIND_CUTOUT, SHAPE_CROSS);    // deadbush
    set_vis(37, BLK_KIND_CUTOUT, SHAPE_CROSS);    // dandelion
    set_vis(38, BLK_KIND_CUTOUT, SHAPE_CROSS);    // poppy / flowers
    set_vis(39, BLK_KIND_CUTOUT, SHAPE_CROSS);    // brown mushroom
    set_vis(40, BLK_KIND_CUTOUT, SHAPE_CROSS);    // red mushroom
    set_vis(50, BLK_KIND_CUTOUT, SHAPE_TORCH);    // torch
    set_vis(51, BLK_KIND_CUTOUT, SHAPE_FIRE);     // fire (4 sloped walls + 2 center planes)
    set_vis(52, BLK_KIND_CUTOUT, SHAPE_CUBE);     // mob spawner (cutout iron cage)
    set_vis(55, BLK_KIND_CUTOUT, SHAPE_PRESSURE_PLATE);  // redstone wire (flat cutout)
    set_vis(59, BLK_KIND_CUTOUT, SHAPE_CROSS);    // wheat
    set_vis(63, BLK_KIND_OPAQUE, SHAPE_SIGN);     // standing sign
    set_vis(65, BLK_KIND_CUTOUT, SHAPE_LADDER);   // ladder
    set_vis(68, BLK_KIND_OPAQUE, SHAPE_SIGN);     // wall sign
    set_vis(69, BLK_KIND_OPAQUE, SHAPE_LEVER);    // lever
    set_vis(27, BLK_KIND_CUTOUT, SHAPE_RAIL);     // powered rail
    set_vis(28, BLK_KIND_CUTOUT, SHAPE_RAIL);     // detector rail
    set_vis(66, BLK_KIND_CUTOUT, SHAPE_RAIL);     // rail
    set_vis(157, BLK_KIND_CUTOUT, SHAPE_RAIL);    // activator rail
    for (int id : {64, 71, 193, 194, 195, 196, 197}) {
        set_vis(id, BLK_KIND_CUTOUT, SHAPE_DOOR);
    }
    set_vis(96, BLK_KIND_CUTOUT, SHAPE_TRAPDOOR);   // wooden trapdoor
    set_vis(167, BLK_KIND_CUTOUT, SHAPE_TRAPDOOR);  // iron trapdoor
    set_vis(75, BLK_KIND_CUTOUT, SHAPE_TORCH);      // redstone torch off
    set_vis(76, BLK_KIND_CUTOUT, SHAPE_TORCH);      // redstone torch on
    set_vis(83, BLK_KIND_CUTOUT, SHAPE_CROSS);      // sugar cane
    set_vis(101, BLK_KIND_CUTOUT, SHAPE_PANE);      // iron bars
    set_vis(102, BLK_KIND_CUTOUT, SHAPE_PANE);      // glass pane
    set_vis(104, BLK_KIND_CUTOUT, SHAPE_CROSS);     // pumpkin stem
    set_vis(105, BLK_KIND_CUTOUT, SHAPE_CROSS);     // melon stem
    set_vis(106, BLK_KIND_CUTOUT, SHAPE_VINE);      // vines (wall-mounted)
    set_vis(111, BLK_KIND_CUTOUT, SHAPE_LILY);      // lily pad
    set_vis(115, BLK_KIND_CUTOUT, SHAPE_CROSS);     // nether wart
    set_vis(131, BLK_KIND_CUTOUT, SHAPE_TRIPWIRE_HOOK); // tripwire hook
    set_vis(132, BLK_KIND_CUTOUT, SHAPE_PRESSURE_PLATE);  // tripwire
    set_vis(140, BLK_KIND_OPAQUE, SHAPE_POT);       // flower pot
    set_vis(141, BLK_KIND_CUTOUT, SHAPE_CROSS);     // carrots
    set_vis(142, BLK_KIND_CUTOUT, SHAPE_CROSS);     // potatoes
    set_vis(175, BLK_KIND_CUTOUT, SHAPE_CROSS);     // double plant
    set_vis(176, BLK_KIND_OPAQUE, SHAPE_BANNER);    // standing banner
    set_vis(177, BLK_KIND_OPAQUE, SHAPE_BANNER);    // wall banner

    // Slabs (lower / upper based on meta & 8)
    for (int id : {44, 126, 182}) {
        for (int m = 0; m < 16; ++m) {
            const int st = (id << 4) | m;
            state_kind[st] = BLK_KIND_OPAQUE;
            state_shape[st] = (m & 8) ? SHAPE_SLAB_TOP : SHAPE_SLAB_BOTTOM;
        }
    }
    // Stairs
    for (int id : {53, 67, 108, 109, 114, 128, 134, 135, 136, 156, 163, 164, 180}) {
        set_vis(id, BLK_KIND_OPAQUE, SHAPE_STAIR);
    }
    // Fences, walls & fence gates
    for (int id : {85, 113, 188, 189, 190, 191, 192}) {
        set_vis(id, BLK_KIND_OPAQUE, SHAPE_FENCE);
    }
    set_vis(139, BLK_KIND_OPAQUE, SHAPE_WALL);
    for (int id : {107, 183, 184, 185, 186, 187}) {
        set_vis(id, BLK_KIND_OPAQUE, SHAPE_FENCE_GATE);
    }
    // Non-full solid utility & deco blocks
    set_vis(26, BLK_KIND_OPAQUE, SHAPE_BED);
    set_vis(54, BLK_KIND_OPAQUE, SHAPE_CHEST);
    set_vis(130, BLK_KIND_OPAQUE, SHAPE_CHEST);
    set_vis(146, BLK_KIND_OPAQUE, SHAPE_CHEST);
    set_vis(60, BLK_KIND_OPAQUE, SHAPE_FARMLAND);
    set_vis(70, BLK_KIND_OPAQUE, SHAPE_PRESSURE_PLATE);
    set_vis(72, BLK_KIND_OPAQUE, SHAPE_PRESSURE_PLATE);
    set_vis(147, BLK_KIND_OPAQUE, SHAPE_PRESSURE_PLATE);
    set_vis(148, BLK_KIND_OPAQUE, SHAPE_PRESSURE_PLATE);
    set_vis(77, BLK_KIND_OPAQUE, SHAPE_BUTTON);
    set_vis(143, BLK_KIND_OPAQUE, SHAPE_BUTTON);
    set_vis(81, BLK_KIND_OPAQUE, SHAPE_CACTUS);
    set_vis(92, BLK_KIND_OPAQUE, SHAPE_CAKE);
    set_vis(93, BLK_KIND_OPAQUE, SHAPE_LOW_SLAB);
    set_vis(94, BLK_KIND_OPAQUE, SHAPE_LOW_SLAB);
    set_vis(149, BLK_KIND_OPAQUE, SHAPE_LOW_SLAB);
    set_vis(150, BLK_KIND_OPAQUE, SHAPE_LOW_SLAB);
    set_vis(151, BLK_KIND_OPAQUE, SHAPE_LOW_SLAB);
    set_vis(178, BLK_KIND_OPAQUE, SHAPE_LOW_SLAB);
    set_vis(116, BLK_KIND_OPAQUE, SHAPE_ENCHANT_TABLE);
    set_vis(117, BLK_KIND_CUTOUT, SHAPE_BREWING_STAND);
    set_vis(118, BLK_KIND_OPAQUE, SHAPE_CAULDRON);
    set_vis(119, BLK_KIND_OPAQUE, SHAPE_END_PORTAL);
    set_vis(120, BLK_KIND_OPAQUE, SHAPE_END_PORTAL_FRAME);
    set_vis(122, BLK_KIND_OPAQUE, SHAPE_DRAGON_EGG);
    set_vis(127, BLK_KIND_OPAQUE, SHAPE_COCOA);
    set_vis(138, BLK_KIND_CUTOUT, SHAPE_BEACON);
    set_vis(144, BLK_KIND_OPAQUE, SHAPE_SKULL);
    set_vis(34, BLK_KIND_OPAQUE, SHAPE_PISTON_HEAD);
    set_vis(88, BLK_KIND_OPAQUE, SHAPE_SOUL_SAND);
    set_vis(145, BLK_KIND_OPAQUE, SHAPE_ANVIL);
    set_vis(154, BLK_KIND_OPAQUE, SHAPE_HOPPER);

    // Carpet & snow layers
    set_vis(171, BLK_KIND_OPAQUE, SHAPE_CARPET);
    for (int m = 0; m < 16; ++m) {
        state_kind[(78 << 4) | m] = BLK_KIND_OPAQUE;
        state_shape[(78 << 4) | m] = SHAPE_SNOW_LAYER;
    }

    // Keep full lava opaque emissive
    set_vis(10, BLK_KIND_OPAQUE, SHAPE_CUBE);
    set_vis(11, BLK_KIND_OPAQUE, SHAPE_CUBE);

    rebuild_occludes();
}

void BlockPalette::rebuild_occludes() {
    auto is_full_occluder_id = [](uint16_t id) -> bool {
        switch (id) {
            case 18: case 161:                              // leaves
            case 26:                                        // bed
            case 34:                                        // piston head
            case 44: case 126: case 182:                    // slabs
            case 52:                                        // mob spawner
            case 53: case 67: case 108: case 109: case 114:
            case 128: case 134: case 135: case 136: case 156:
            case 163: case 164: case 180:                   // stairs
            case 54: case 130: case 146:                    // chests
            case 60:                                        // farmland
            case 63: case 68: case 69:                      // signs, lever
            case 64: case 71: case 96: case 167:
            case 193: case 194: case 195: case 196: case 197: // doors/trapdoors
            case 70: case 72: case 147: case 148:           // pressure plates
            case 77: case 143:                              // buttons
            case 78:                                        // snow layer
            case 81:                                        // cactus
            case 85: case 107: case 113: case 139:
            case 183: case 184: case 185: case 186: case 187:
            case 188: case 189: case 190: case 191: case 192: // fences/walls/gates
            case 88:                                        // soul sand
            case 92:                                        // cake
            case 93: case 94: case 149: case 150:           // repeaters/comparators
            case 116: case 117: case 118: case 119: case 120: case 122:
            case 127: case 131: case 138: case 140: case 144:
            case 145: case 151: case 154: case 176: case 177: case 178: // utility partial blocks
            case 171:                                       // carpet
                return false;
            default:
                return true;
        }
    };
    for (uint16_t st = 0; st < 4096u; ++st) {
        state_occludes[st] = (state_kind[st] == BLK_KIND_OPAQUE &&
                              state_shape[st] == SHAPE_CUBE &&
                              is_full_occluder_id(st >> 4)) ? 1u : 0u;
    }
}

void BlockPalette::load_from_local_packs(const std::string& pack_dir, const std::string& jar_path, bool remove_ground_foliage) {
    init_defaults(remove_ground_foliage);

    std::vector<std::string> candidate_paths;
    if (!pack_dir.empty()) {
        candidate_paths.push_back(pack_dir + "/OneCraft-1.8.zip");
        candidate_paths.push_back(pack_dir + "/F8thful - 1.8.9 - v1.2.zip");
    }
    if (!jar_path.empty()) {
        candidate_paths.push_back(jar_path);
    }

    struct PaletteCacheHeader {
        uint32_t magic;
        uint32_t loaded_textures;
        uint64_t key;
    };
    constexpr uint32_t kPalMagic = 0x53535032u;
    uint64_t cache_key = fnv1a_str("SS_PAL_V3", 14695981039346656037ULL);
    const uint8_t rgf_byte = remove_ground_foliage ? 1u : 0u;
    cache_key = fnv1a_64(&rgf_byte, 1u, cache_key);
    cache_key = fingerprint_files(cache_key, candidate_paths);
    const std::string cache_path = cache_dir_path() + "/palette_v2.bin";

    std::vector<uint8_t> cached;
    constexpr size_t kExpectedBytes = sizeof(PaletteCacheHeader) + sizeof(state_color) + sizeof(state_kind);
    if (read_cache_file(cache_path, cached, kExpectedBytes + 16u) && cached.size() == kExpectedBytes) {
        PaletteCacheHeader hdr{};
        std::memcpy(&hdr, cached.data(), sizeof(hdr));
        if (hdr.magic == kPalMagic && hdr.key == cache_key) {
            std::memcpy(state_color, cached.data() + sizeof(hdr), sizeof(state_color));
            std::memcpy(state_kind, cached.data() + sizeof(hdr) + sizeof(state_color), sizeof(state_kind));
            loaded_pack_textures = hdr.loaded_textures;
            rebuild_occludes();
            return;
        }
    }

    std::vector<ZipArchive> archives;
    for (const std::string& p : candidate_paths) {
        ZipArchive z;
        if (z.open(p)) {
            archives.push_back(std::move(z));
        }
    }
    if (archives.empty()) return;

    auto sample_tex = [&](const char* tex_name, bool force_opaque, uint32_t& out_col) -> bool {
        const std::string full = std::string("assets/minecraft/textures/blocks/") + tex_name + ".png";
        std::vector<uint8_t> raw, rgba_buf;
        for (const ZipArchive& z : archives) {
            if (!z.read_file(full, raw)) continue;
            uint32_t w = 0, h = 0;
            if (decode_png_rgba(raw.data(), raw.size(), w, h, rgba_buf)) {
                const uint32_t c = average_png_rgba(rgba_buf.data(), w, h, force_opaque);
                if (c != 0u) {
                    out_col = c;
                    ++loaded_pack_textures;
                    return true;
                }
            }
        }
        return false;
    };

    auto apply_all_meta = [&](int id, const char* tex, bool force_opaque = true) {
        uint32_t c = 0;
        if (!sample_tex(tex, force_opaque, c)) return;
        for (int m = 0; m < 16; ++m) {
            const int st = (id << 4) | m;
            if (state_kind[st] == BLK_KIND_AIR) continue;
            state_color[st] = c;
        }
    };
    auto apply_meta = [&](int id, int meta, const char* tex, bool force_opaque = true) {
        const int st = (id << 4) | (meta & 0xF);
        if (state_kind[st] == BLK_KIND_AIR) return;
        uint32_t c = 0;
        if (!sample_tex(tex, force_opaque, c)) return;
        state_color[st] = c;
    };

    apply_all_meta(1, "stone");
    apply_meta(1, 1, "stone_granite");
    apply_meta(1, 3, "stone_diorite");
    apply_meta(1, 5, "stone_andesite");
    apply_all_meta(2, "grass_top");
    for (int m = 0; m < 16; ++m) {
        uint32_t c = state_color[(2 << 4) | m];
        const uint8_t r = c & 0xFFu, g = (c >> 8) & 0xFFu, b = (c >> 16) & 0xFFu;
        if (r == g && g == b) {
            state_color[(2 << 4) | m] = rgba(
                static_cast<uint8_t>((r * 121u) / 255u),
                static_cast<uint8_t>((g * 192u) / 255u),
                static_cast<uint8_t>((b * 90u) / 255u));
        }
    }
    apply_all_meta(3, "dirt");
    apply_all_meta(4, "cobblestone");
    apply_meta(5, 0, "planks_oak");
    apply_meta(5, 1, "planks_spruce");
    apply_meta(5, 2, "planks_birch");
    apply_meta(5, 3, "planks_jungle");
    apply_meta(5, 4, "planks_acacia");
    apply_meta(5, 5, "planks_big_oak");
    apply_all_meta(7, "bedrock");
    apply_all_meta(12, "sand");
    apply_meta(12, 1, "red_sand");
    apply_all_meta(13, "gravel");
    apply_all_meta(14, "gold_ore");
    apply_all_meta(15, "iron_ore");
    apply_all_meta(16, "coal_ore");
    apply_all_meta(17, "log_oak");
    apply_all_meta(18, "leaves_oak");
    for (int m = 0; m < 16; ++m) {
        uint32_t c = state_color[(18 << 4) | m];
        const uint8_t r = c & 0xFFu, g = (c >> 8) & 0xFFu, b = (c >> 16) & 0xFFu;
        if (r == g && g == b) {
            const uint32_t lc = rgba(
                static_cast<uint8_t>((r * 89u) / 255u),
                static_cast<uint8_t>((g * 174u) / 255u),
                static_cast<uint8_t>((b * 48u) / 255u));
            state_color[(18 << 4) | m] = lc;
            state_color[(161 << 4) | m] = lc;
        }
    }
    apply_all_meta(20, "glass", false);
    apply_all_meta(22, "lapis_block");
    apply_all_meta(24, "sandstone_normal");
    apply_all_meta(41, "gold_block");
    apply_all_meta(42, "iron_block");
    apply_all_meta(45, "brick");
    apply_all_meta(46, "tnt_side");
    apply_all_meta(48, "cobblestone_mossy");
    apply_all_meta(49, "obsidian");
    apply_all_meta(56, "diamond_ore");
    apply_all_meta(57, "diamond_block");
    apply_all_meta(79, "ice", false);
    apply_all_meta(80, "snow");
    apply_all_meta(87, "netherrack");
    apply_all_meta(89, "glowstone");
    apply_all_meta(98, "stonebrick");
    apply_all_meta(112, "nether_brick");
    apply_all_meta(121, "end_stone");
    apply_all_meta(133, "emerald_block");
    apply_all_meta(152, "redstone_block");
    apply_all_meta(155, "quartz_block_side");
    apply_all_meta(168, "prismarine_rough");
    apply_all_meta(169, "sea_lantern");
    apply_all_meta(172, "hardened_clay");
    apply_all_meta(173, "coal_block");
    apply_all_meta(174, "ice_packed");
    apply_all_meta(179, "red_sandstone_normal");

    for (int m = 0; m < 16; ++m) {
        std::string wtex = std::string("wool_colored_") + kDyeTextureSuffix[m];
        apply_meta(35, m, wtex.c_str(), true);
        std::string ctex = std::string("hardened_clay_stained_") + kDyeTextureSuffix[m];
        apply_meta(159, m, ctex.c_str(), true);
        std::string gtex = std::string("glass_") + kDyeTextureSuffix[m];
        uint32_t gc = 0;
        if (sample_tex(gtex.c_str(), false, gc)) {
            const uint32_t tc = (gc & 0x00FFFFFFu) | (135u << 24);
            state_color[(95 << 4) | m] = tc;
            state_color[(160 << 4) | m] = tc;
        }
    }

    if (loaded_pack_textures > 0u) {
        std::vector<uint8_t> out(kExpectedBytes);
        PaletteCacheHeader hdr{kPalMagic, loaded_pack_textures, cache_key};
        std::memcpy(out.data(), &hdr, sizeof(hdr));
        std::memcpy(out.data() + sizeof(hdr), state_color, sizeof(state_color));
        std::memcpy(out.data() + sizeof(hdr) + sizeof(state_color), state_kind, sizeof(state_kind));
        atomic_write_file(cache_path, out.data(), out.size());
    }
    rebuild_occludes();
}

const BlockMaterialInfo& material_for_block(uint16_t bid) {
    // 0=stone, 1=wood, 2=grass, 3=sand, 4=gravel, 5=metal, 6=glass, 7=wool, 8=snow, 9=water
    static constexpr BlockMaterialInfo kStone{0, 0.14f, 0.86f, 0.0f, 0.0f, 0.0f, false};
    static constexpr BlockMaterialInfo kWood{1, 0.34f, 0.58f, 0.0f, 0.0f, 0.0f, false};
    static constexpr BlockMaterialInfo kGrass{2, 0.62f, 0.24f, 0.0f, 0.0f, 0.0f, true};
    static constexpr BlockMaterialInfo kSand{3, 0.68f, 0.20f, 0.0f, 0.0f, 0.0f, true};
    static constexpr BlockMaterialInfo kGravel{4, 0.48f, 0.34f, 0.0f, 0.0f, 0.0f, false};
    static constexpr BlockMaterialInfo kMetal{5, 0.08f, 0.94f, 0.0f, 0.0f, 0.0f, false};
    static constexpr BlockMaterialInfo kGlass{6, 0.12f, 0.78f, 0.0f, 0.0f, 0.0f, false};
    static constexpr BlockMaterialInfo kWool{7, 0.88f, 0.10f, 0.0f, 0.0f, 0.0f, true};
    static constexpr BlockMaterialInfo kSnow{8, 0.82f, 0.12f, 0.0f, 0.0f, 0.0f, true};
    static constexpr BlockMaterialInfo kWater{9, 0.26f, 0.64f, 0.0f, 0.0f, 0.0f, true};
    static constexpr BlockMaterialInfo kTorch{1, 0.34f, 0.50f, 1.0f, 0.66f, 0.28f, false};
    static constexpr BlockMaterialInfo kLava{0, 0.30f, 0.40f, 1.0f, 0.36f, 0.08f, false};
    static constexpr BlockMaterialInfo kSeaLantern{6, 0.12f, 0.78f, 0.58f, 0.92f, 1.0f, false};
    static constexpr BlockMaterialInfo kRedstoneLamp{6, 0.14f, 0.76f, 1.0f, 0.54f, 0.22f, false};
    static constexpr BlockMaterialInfo kGlowstone{6, 0.18f, 0.72f, 1.0f, 0.78f, 0.42f, false};
    static constexpr BlockMaterialInfo kPortal{6, 0.25f, 0.60f, 0.62f, 0.32f, 1.0f, false};
    static constexpr BlockMaterialInfo kBeacon{6, 0.10f, 0.85f, 0.52f, 0.95f, 1.0f, false};
    static constexpr BlockMaterialInfo kRedTorch{1, 0.34f, 0.50f, 1.0f, 0.18f, 0.12f, false};

    switch (bid) {
        case 8: case 9: return kWater;
        case 10: case 11: return kLava;
        case 50: case 51: return kTorch;
        case 76: return kRedTorch;
        case 89: return kGlowstone;
        case 90: return kPortal;
        case 124: return kRedstoneLamp;
        case 138: return kBeacon;
        case 169: return kSeaLantern;
        case 2: case 18: case 31: case 32: case 37: case 38: case 39: case 40:
        case 59: case 81: case 83: case 86: case 103: case 106: case 110: case 111:
        case 115: case 141: case 142: case 161: case 170: case 175:
            return kGrass;
        case 3: case 12: case 60: case 88:
            return kSand;
        case 13: case 82:
            return kGravel;
        case 5: case 17: case 25: case 26: case 47: case 53: case 54: case 58:
        case 63: case 64: case 65: case 68: case 72: case 84: case 85: case 96:
        case 99: case 100: case 107: case 125: case 126: case 134: case 135:
        case 136: case 146: case 158: case 162: case 163: case 164:
        case 183: case 184: case 185: case 186: case 187:
        case 188: case 189: case 190: case 191: case 192:
        case 193: case 194: case 195: case 196: case 197:
            return kWood;
        case 41: case 42: case 57: case 71: case 101: case 118: case 133:
        case 145: case 147: case 148: case 152: case 154: case 167:
            return kMetal;
        case 20: case 79: case 95: case 102: case 160: case 174:
            return kGlass;
        case 35: case 171:
            return kWool;
        case 78: case 80:
            return kSnow;
        default:
            return kStone;
    }
}

}  // namespace ss
