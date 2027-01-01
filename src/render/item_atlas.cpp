#include "render/item_atlas.hpp"

#include "core/disk_cache.hpp"
#include "world/zip_png.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>

namespace ss {

namespace {

enum FallbackSlot : uint32_t {
    kFbGeneric = 0,
    kFbSword = 1,
    kFbBlock = 2,
    kFbOrb = 3,
    kFbApple = 4,
    kFbPotion = 5,
    kFbCompass = 6,
    kFbBed = 7,
    kFbArmor = 8,
    kFbCount = 9,
};

constexpr const char* kDyeNames[16] = {
    "white", "orange", "magenta", "light_blue",
    "yellow", "lime", "pink", "gray",
    "silver", "cyan", "purple", "blue",
    "brown", "green", "red", "black",
};

struct ItemTexSpec {
    int16_t id;
    int16_t damage;
    const char* rel_path;
};

constexpr ItemTexSpec kStaticItemSpecs[] = {
    {1, 0, "assets/minecraft/textures/blocks/stone.png"},
    {2, 0, "assets/minecraft/textures/blocks/grass_side.png"},
    {3, 0, "assets/minecraft/textures/blocks/dirt.png"},
    {4, 0, "assets/minecraft/textures/blocks/cobblestone.png"},
    {5, 0, "assets/minecraft/textures/blocks/planks_oak.png"},
    {5, 1, "assets/minecraft/textures/blocks/planks_spruce.png"},
    {5, 2, "assets/minecraft/textures/blocks/planks_birch.png"},
    {5, 3, "assets/minecraft/textures/blocks/planks_jungle.png"},
    {5, 4, "assets/minecraft/textures/blocks/planks_acacia.png"},
    {5, 5, "assets/minecraft/textures/blocks/planks_big_oak.png"},
    {7, 0, "assets/minecraft/textures/blocks/bedrock.png"},
    {12, 0, "assets/minecraft/textures/blocks/sand.png"},
    {12, 1, "assets/minecraft/textures/blocks/red_sand.png"},
    {13, 0, "assets/minecraft/textures/blocks/gravel.png"},
    {14, 0, "assets/minecraft/textures/blocks/gold_ore.png"},
    {15, 0, "assets/minecraft/textures/blocks/iron_ore.png"},
    {16, 0, "assets/minecraft/textures/blocks/coal_ore.png"},
    {17, 0, "assets/minecraft/textures/blocks/log_oak.png"},
    {18, 0, "assets/minecraft/textures/blocks/leaves_oak.png"},
    {19, 0, "assets/minecraft/textures/blocks/sponge.png"},
    {20, 0, "assets/minecraft/textures/blocks/glass.png"},
    {21, 0, "assets/minecraft/textures/blocks/lapis_ore.png"},
    {22, 0, "assets/minecraft/textures/blocks/lapis_block.png"},
    {23, 0, "assets/minecraft/textures/blocks/dispenser_front_horizontal.png"},
    {24, 0, "assets/minecraft/textures/blocks/sandstone_normal.png"},
    {25, 0, "assets/minecraft/textures/blocks/noteblock.png"},
    {29, 0, "assets/minecraft/textures/blocks/piston_top_sticky.png"},
    {30, 0, "assets/minecraft/textures/blocks/web.png"},
    {33, 0, "assets/minecraft/textures/blocks/piston_top_normal.png"},
    {41, 0, "assets/minecraft/textures/blocks/gold_block.png"},
    {42, 0, "assets/minecraft/textures/blocks/iron_block.png"},
    {44, 0, "assets/minecraft/textures/blocks/stone_slab_side.png"},
    {45, 0, "assets/minecraft/textures/blocks/brick.png"},
    {46, 0, "assets/minecraft/textures/blocks/tnt_side.png"},
    {47, 0, "assets/minecraft/textures/blocks/bookshelf.png"},
    {48, 0, "assets/minecraft/textures/blocks/cobblestone_mossy.png"},
    {49, 0, "assets/minecraft/textures/blocks/obsidian.png"},
    {50, 0, "assets/minecraft/textures/blocks/torch_on.png"},
    {53, 0, "assets/minecraft/textures/blocks/planks_oak.png"},
    {54, 0, "assets/minecraft/textures/blocks/planks_oak.png"},
    {56, 0, "assets/minecraft/textures/blocks/diamond_ore.png"},
    {57, 0, "assets/minecraft/textures/blocks/diamond_block.png"},
    {58, 0, "assets/minecraft/textures/blocks/crafting_table_front.png"},
    {61, 0, "assets/minecraft/textures/blocks/furnace_front_off.png"},
    {65, 0, "assets/minecraft/textures/blocks/ladder.png"},
    {67, 0, "assets/minecraft/textures/blocks/cobblestone.png"},
    {73, 0, "assets/minecraft/textures/blocks/redstone_ore.png"},
    {78, 0, "assets/minecraft/textures/blocks/snow.png"},
    {79, 0, "assets/minecraft/textures/blocks/ice.png"},
    {80, 0, "assets/minecraft/textures/blocks/snow.png"},
    {81, 0, "assets/minecraft/textures/blocks/cactus_side.png"},
    {82, 0, "assets/minecraft/textures/blocks/clay.png"},
    {84, 0, "assets/minecraft/textures/blocks/jukebox_top.png"},
    {85, 0, "assets/minecraft/textures/blocks/planks_oak.png"},
    {86, 0, "assets/minecraft/textures/blocks/pumpkin_face_off.png"},
    {87, 0, "assets/minecraft/textures/blocks/netherrack.png"},
    {88, 0, "assets/minecraft/textures/blocks/soul_sand.png"},
    {89, 0, "assets/minecraft/textures/blocks/glowstone.png"},
    {96, 0, "assets/minecraft/textures/blocks/trapdoor.png"},
    {98, 0, "assets/minecraft/textures/blocks/stonebrick.png"},
    {101, 0, "assets/minecraft/textures/blocks/iron_bars.png"},
    {102, 0, "assets/minecraft/textures/blocks/glass.png"},
    {103, 0, "assets/minecraft/textures/blocks/melon_side.png"},
    {106, 0, "assets/minecraft/textures/blocks/vine.png"},
    {110, 0, "assets/minecraft/textures/blocks/mycelium_side.png"},
    {111, 0, "assets/minecraft/textures/blocks/waterlily.png"},
    {112, 0, "assets/minecraft/textures/blocks/nether_brick.png"},
    {116, 0, "assets/minecraft/textures/blocks/enchanting_table_side.png"},
    {121, 0, "assets/minecraft/textures/blocks/end_stone.png"},
    {126, 0, "assets/minecraft/textures/blocks/planks_oak.png"},
    {129, 0, "assets/minecraft/textures/blocks/emerald_ore.png"},
    {130, 0, "assets/minecraft/textures/blocks/obsidian.png"},
    {133, 0, "assets/minecraft/textures/blocks/emerald_block.png"},
    {138, 0, "assets/minecraft/textures/blocks/beacon.png"},
    {139, 0, "assets/minecraft/textures/blocks/cobblestone.png"},
    {145, 0, "assets/minecraft/textures/blocks/anvil_base.png"},
    {146, 0, "assets/minecraft/textures/blocks/planks_oak.png"},
    {152, 0, "assets/minecraft/textures/blocks/redstone_block.png"},
    {154, 0, "assets/minecraft/textures/items/hopper.png"},
    {155, 0, "assets/minecraft/textures/blocks/quartz_block_side.png"},
    {158, 0, "assets/minecraft/textures/blocks/dropper_front_horizontal.png"},
    {165, 0, "assets/minecraft/textures/blocks/slime.png"},
    {168, 0, "assets/minecraft/textures/blocks/prismarine_rough.png"},
    {169, 0, "assets/minecraft/textures/blocks/sea_lantern.png"},
    {170, 0, "assets/minecraft/textures/blocks/hay_block_side.png"},
    {172, 0, "assets/minecraft/textures/blocks/hardened_clay.png"},
    {173, 0, "assets/minecraft/textures/blocks/coal_block.png"},
    {174, 0, "assets/minecraft/textures/blocks/ice_packed.png"},
    {179, 0, "assets/minecraft/textures/blocks/red_sandstone_normal.png"},

    {256, 0, "assets/minecraft/textures/items/iron_shovel.png"},
    {257, 0, "assets/minecraft/textures/items/iron_pickaxe.png"},
    {258, 0, "assets/minecraft/textures/items/iron_axe.png"},
    {259, 0, "assets/minecraft/textures/items/flint_and_steel.png"},
    {260, 0, "assets/minecraft/textures/items/apple.png"},
    {261, 0, "assets/minecraft/textures/items/bow_standby.png"},
    {261, ItemTextureAtlas::kBowPulling, "assets/minecraft/textures/items/bow_pulling_0.png"},
    {261, ItemTextureAtlas::kBowPulling + 1, "assets/minecraft/textures/items/bow_pulling_1.png"},
    {261, ItemTextureAtlas::kBowPulling + 2, "assets/minecraft/textures/items/bow_pulling_2.png"},
    {262, 0, "assets/minecraft/textures/items/arrow.png"},
    {263, 0, "assets/minecraft/textures/items/coal.png"},
    {264, 0, "assets/minecraft/textures/items/diamond.png"},
    {265, 0, "assets/minecraft/textures/items/iron_ingot.png"},
    {266, 0, "assets/minecraft/textures/items/gold_ingot.png"},
    {267, 0, "assets/minecraft/textures/items/iron_sword.png"},
    {268, 0, "assets/minecraft/textures/items/wood_sword.png"},
    {269, 0, "assets/minecraft/textures/items/wood_shovel.png"},
    {270, 0, "assets/minecraft/textures/items/wood_pickaxe.png"},
    {271, 0, "assets/minecraft/textures/items/wood_axe.png"},
    {272, 0, "assets/minecraft/textures/items/stone_sword.png"},
    {273, 0, "assets/minecraft/textures/items/stone_shovel.png"},
    {274, 0, "assets/minecraft/textures/items/stone_pickaxe.png"},
    {275, 0, "assets/minecraft/textures/items/stone_axe.png"},
    {276, 0, "assets/minecraft/textures/items/diamond_sword.png"},
    {277, 0, "assets/minecraft/textures/items/diamond_shovel.png"},
    {278, 0, "assets/minecraft/textures/items/diamond_pickaxe.png"},
    {279, 0, "assets/minecraft/textures/items/diamond_axe.png"},
    {280, 0, "assets/minecraft/textures/items/stick.png"},
    {281, 0, "assets/minecraft/textures/items/bowl.png"},
    {282, 0, "assets/minecraft/textures/items/mushroom_stew.png"},
    {283, 0, "assets/minecraft/textures/items/gold_sword.png"},
    {284, 0, "assets/minecraft/textures/items/gold_shovel.png"},
    {285, 0, "assets/minecraft/textures/items/gold_pickaxe.png"},
    {286, 0, "assets/minecraft/textures/items/gold_axe.png"},
    {287, 0, "assets/minecraft/textures/items/string.png"},
    {288, 0, "assets/minecraft/textures/items/feather.png"},
    {289, 0, "assets/minecraft/textures/items/gunpowder.png"},
    {290, 0, "assets/minecraft/textures/items/wood_hoe.png"},
    {291, 0, "assets/minecraft/textures/items/stone_hoe.png"},
    {292, 0, "assets/minecraft/textures/items/iron_hoe.png"},
    {293, 0, "assets/minecraft/textures/items/diamond_hoe.png"},
    {294, 0, "assets/minecraft/textures/items/gold_hoe.png"},
    {295, 0, "assets/minecraft/textures/items/seeds_wheat.png"},
    {296, 0, "assets/minecraft/textures/items/wheat.png"},
    {297, 0, "assets/minecraft/textures/items/bread.png"},
    {298, 0, "assets/minecraft/textures/items/leather_helmet.png"},
    {299, 0, "assets/minecraft/textures/items/leather_chestplate.png"},
    {300, 0, "assets/minecraft/textures/items/leather_leggings.png"},
    {301, 0, "assets/minecraft/textures/items/leather_boots.png"},
    {302, 0, "assets/minecraft/textures/items/chainmail_helmet.png"},
    {303, 0, "assets/minecraft/textures/items/chainmail_chestplate.png"},
    {304, 0, "assets/minecraft/textures/items/chainmail_leggings.png"},
    {305, 0, "assets/minecraft/textures/items/chainmail_boots.png"},
    {306, 0, "assets/minecraft/textures/items/iron_helmet.png"},
    {307, 0, "assets/minecraft/textures/items/iron_chestplate.png"},
    {308, 0, "assets/minecraft/textures/items/iron_leggings.png"},
    {309, 0, "assets/minecraft/textures/items/iron_boots.png"},
    {310, 0, "assets/minecraft/textures/items/diamond_helmet.png"},
    {311, 0, "assets/minecraft/textures/items/diamond_chestplate.png"},
    {312, 0, "assets/minecraft/textures/items/diamond_leggings.png"},
    {313, 0, "assets/minecraft/textures/items/diamond_boots.png"},
    {314, 0, "assets/minecraft/textures/items/gold_helmet.png"},
    {315, 0, "assets/minecraft/textures/items/gold_chestplate.png"},
    {316, 0, "assets/minecraft/textures/items/gold_leggings.png"},
    {317, 0, "assets/minecraft/textures/items/gold_boots.png"},
    {318, 0, "assets/minecraft/textures/items/flint.png"},
    {319, 0, "assets/minecraft/textures/items/porkchop_raw.png"},
    {320, 0, "assets/minecraft/textures/items/porkchop_cooked.png"},
    {321, 0, "assets/minecraft/textures/items/painting.png"},
    {322, 0, "assets/minecraft/textures/items/apple_golden.png"},
    {323, 0, "assets/minecraft/textures/items/sign.png"},
    {324, 0, "assets/minecraft/textures/items/door_wood.png"},
    {325, 0, "assets/minecraft/textures/items/bucket_empty.png"},
    {326, 0, "assets/minecraft/textures/items/bucket_water.png"},
    {327, 0, "assets/minecraft/textures/items/bucket_lava.png"},
    {330, 0, "assets/minecraft/textures/items/door_iron.png"},
    {331, 0, "assets/minecraft/textures/items/redstone_dust.png"},
    {332, 0, "assets/minecraft/textures/items/snowball.png"},
    {333, 0, "assets/minecraft/textures/items/boat.png"},
    {334, 0, "assets/minecraft/textures/items/leather.png"},
    {335, 0, "assets/minecraft/textures/items/bucket_milk.png"},
    {336, 0, "assets/minecraft/textures/items/brick.png"},
    {337, 0, "assets/minecraft/textures/items/clay_ball.png"},
    {338, 0, "assets/minecraft/textures/items/reeds.png"},
    {339, 0, "assets/minecraft/textures/items/paper.png"},
    {340, 0, "assets/minecraft/textures/items/book_normal.png"},
    {341, 0, "assets/minecraft/textures/items/slimeball.png"},
    {344, 0, "assets/minecraft/textures/items/egg.png"},
    {345, 0, "assets/minecraft/textures/items/compass.png"},
    {346, 0, "assets/minecraft/textures/items/fishing_rod_uncast.png"},
    {347, 0, "assets/minecraft/textures/items/clock.png"},
    {348, 0, "assets/minecraft/textures/items/glowstone_dust.png"},
    {349, 0, "assets/minecraft/textures/items/fish_cod_raw.png"},
    {350, 0, "assets/minecraft/textures/items/fish_cod_cooked.png"},
    {352, 0, "assets/minecraft/textures/items/bone.png"},
    {353, 0, "assets/minecraft/textures/items/sugar.png"},
    {354, 0, "assets/minecraft/textures/items/cake.png"},
    {355, 0, "assets/minecraft/textures/items/bed.png"},
    {356, 0, "assets/minecraft/textures/items/repeater.png"},
    {357, 0, "assets/minecraft/textures/items/cookie.png"},
    {358, 0, "assets/minecraft/textures/items/map_filled.png"},
    {359, 0, "assets/minecraft/textures/items/shears.png"},
    {360, 0, "assets/minecraft/textures/items/melon.png"},
    {363, 0, "assets/minecraft/textures/items/beef_raw.png"},
    {364, 0, "assets/minecraft/textures/items/beef_cooked.png"},
    {365, 0, "assets/minecraft/textures/items/chicken_raw.png"},
    {366, 0, "assets/minecraft/textures/items/chicken_cooked.png"},
    {367, 0, "assets/minecraft/textures/items/rotten_flesh.png"},
    {368, 0, "assets/minecraft/textures/items/ender_pearl.png"},
    {369, 0, "assets/minecraft/textures/items/blaze_rod.png"},
    {370, 0, "assets/minecraft/textures/items/ghast_tear.png"},
    {371, 0, "assets/minecraft/textures/items/gold_nugget.png"},
    {372, 0, "assets/minecraft/textures/items/nether_wart.png"},
    {373, 0, "assets/minecraft/textures/items/potion_bottle_drinkable.png"},
    {373, 1, "assets/minecraft/textures/items/potion_bottle_splash.png"},
    {374, 0, "assets/minecraft/textures/items/potion_bottle_empty.png"},
    {375, 0, "assets/minecraft/textures/items/spider_eye.png"},
    {376, 0, "assets/minecraft/textures/items/spider_eye_fermented.png"},
    {377, 0, "assets/minecraft/textures/items/blaze_powder.png"},
    {378, 0, "assets/minecraft/textures/items/magma_cream.png"},
    {379, 0, "assets/minecraft/textures/items/brewing_stand.png"},
    {380, 0, "assets/minecraft/textures/items/cauldron.png"},
    {381, 0, "assets/minecraft/textures/items/ender_eye.png"},
    {382, 0, "assets/minecraft/textures/items/melon_speckled.png"},
    {383, 0, "assets/minecraft/textures/items/spawn_egg.png"},
    {384, 0, "assets/minecraft/textures/items/experience_bottle.png"},
    {385, 0, "assets/minecraft/textures/items/fireball.png"},
    {386, 0, "assets/minecraft/textures/items/book_writable.png"},
    {387, 0, "assets/minecraft/textures/items/book_written.png"},
    {388, 0, "assets/minecraft/textures/items/emerald.png"},
    {389, 0, "assets/minecraft/textures/items/item_frame.png"},
    {390, 0, "assets/minecraft/textures/items/flower_pot.png"},
    {391, 0, "assets/minecraft/textures/items/carrot.png"},
    {392, 0, "assets/minecraft/textures/items/potato.png"},
    {393, 0, "assets/minecraft/textures/items/potato_baked.png"},
    {394, 0, "assets/minecraft/textures/items/potato_poisonous.png"},
    {396, 0, "assets/minecraft/textures/items/carrot_golden.png"},
    {399, 0, "assets/minecraft/textures/items/nether_star.png"},
    {400, 0, "assets/minecraft/textures/items/pumpkin_pie.png"},
    {401, 0, "assets/minecraft/textures/items/fireworks.png"},
    {403, 0, "assets/minecraft/textures/items/book_enchanted.png"},
    {404, 0, "assets/minecraft/textures/items/comparator.png"},
    {405, 0, "assets/minecraft/textures/items/netherbrick.png"},
    {406, 0, "assets/minecraft/textures/items/quartz.png"},
    {411, 0, "assets/minecraft/textures/items/rabbit_raw.png"},
    {412, 0, "assets/minecraft/textures/items/rabbit_cooked.png"},
    {413, 0, "assets/minecraft/textures/items/rabbit_stew.png"},
    {414, 0, "assets/minecraft/textures/items/rabbit_foot.png"},
    {415, 0, "assets/minecraft/textures/items/rabbit_hide.png"},
    {416, 0, "assets/minecraft/textures/items/wooden_armorstand.png"},
    {420, 0, "assets/minecraft/textures/items/lead.png"},
    {421, 0, "assets/minecraft/textures/items/name_tag.png"},
    {423, 0, "assets/minecraft/textures/items/mutton_raw.png"},
    {424, 0, "assets/minecraft/textures/items/mutton_cooked.png"},
};

void draw_bitmap_16(uint8_t* dst_atlas, uint32_t slot, const uint16_t rows[16], uint32_t rgba_le) {
    const uint32_t col = slot % ItemTextureAtlas::kCols;
    const uint32_t row = slot / ItemTextureAtlas::kCols;
    const uint32_t bx = col * ItemTextureAtlas::kTile;
    const uint32_t by = row * ItemTextureAtlas::kTile;
    const uint32_t scale = ItemTextureAtlas::kTile / 16u;
    for (uint32_t y = 0; y < 16u; ++y) {
        const uint16_t bits = rows[y];
        for (uint32_t x = 0; x < 16u; ++x) {
            if ((bits & static_cast<uint16_t>(0x8000u >> x)) == 0u) continue;
            for (uint32_t sy = 0; sy < scale; ++sy) {
                for (uint32_t sx = 0; sx < scale; ++sx) {
                    const size_t off = (static_cast<size_t>(by + y * scale + sy) * ItemTextureAtlas::kAtlasW +
                                        (bx + x * scale + sx)) * 4u;
                    std::memcpy(dst_atlas + off, &rgba_le, 4u);
                }
            }
        }
    }
}

void build_procedural_fallbacks(uint8_t* atlas) {
    static constexpr uint16_t kGeneric[16] = {
        0x0000,0x3FFC,0x7FFE,0x7FFE,0x7FFE,0x7FFE,0x7FFE,0x7FFE,
        0x7FFE,0x7FFE,0x7FFE,0x7FFE,0x7FFE,0x7FFE,0x3FFC,0x0000
    };
    static constexpr uint16_t kBlock[16] = {
        0x0000,0x7FFE,0x7FFE,0x7FFE,0x7FFE,0x7FFE,0x7FFE,0x7FFE,
        0x7FFE,0x7FFE,0x7FFE,0x7FFE,0x7FFE,0x7FFE,0x7FFE,0x0000
    };
    static constexpr uint16_t kSword[16] = {
        0x0000,0x0006,0x000E,0x001C,0x0038,0x0070,0x00E0,0x09C0,
        0x1B80,0x1F00,0x0F00,0x1D80,0x38C0,0x7000,0x6000,0x0000
    };
    static constexpr uint16_t kOrb[16] = {
        0x0000,0x07E0,0x1FF8,0x3FFC,0x7FFE,0x7FFE,0x7FFE,0x7FFE,
        0x7FFE,0x7FFE,0x7FFE,0x7FFE,0x3FFC,0x1FF8,0x07E0,0x0000
    };
    static constexpr uint16_t kApple[16] = {
        0x0080,0x0180,0x0E70,0x1FF8,0x3FFC,0x3FFC,0x3FFC,0x3FFC,
        0x3FFC,0x3FFC,0x3FFC,0x1FF8,0x1FF8,0x0E70,0x0000,0x0000
    };
    static constexpr uint16_t kPotion[16] = {
        0x03C0,0x03C0,0x0180,0x03C0,0x07E0,0x1FF8,0x3FFC,0x3FFC,
        0x3FFC,0x3FFC,0x3FFC,0x3FFC,0x1FF8,0x0FF0,0x0000,0x0000
    };
    static constexpr uint16_t kCompass[16] = {
        0x0000,0x07E0,0x1818,0x2004,0x4032,0x4062,0x80C1,0x8181,
        0x8381,0x8601,0x4402,0x4002,0x2004,0x1818,0x07E0,0x0000
    };
    static constexpr uint16_t kBed[16] = {
        0x0000,0x0000,0x0000,0x0000,0x6000,0x6000,0x7FFE,0x7FFE,
        0x7FFE,0x7FFE,0x7FFE,0x6006,0x6006,0x0000,0x0000,0x0000
    };
    static constexpr uint16_t kArmor[16] = {
        0x0000,0x381C,0x7FFE,0x7FFE,0xFFFF,0xFFFF,0x3FFC,0x3FFC,
        0x3FFC,0x3FFC,0x3FFC,0x3FFC,0x3FFC,0x1FF8,0x0000,0x0000
    };

    draw_bitmap_16(atlas, kFbGeneric, kGeneric, 0xFFFFFFFFu);
    draw_bitmap_16(atlas, kFbSword,   kSword,   0xFFEEDDBBu);
    draw_bitmap_16(atlas, kFbBlock,   kBlock,   0xFFFFFFFFu);
    draw_bitmap_16(atlas, kFbOrb,     kOrb,     0xFFBB8822u);
    draw_bitmap_16(atlas, kFbApple,   kApple,   0xFF44D8FFu);
    draw_bitmap_16(atlas, kFbPotion,  kPotion,  0xFFEE55CCu);
    draw_bitmap_16(atlas, kFbCompass, kCompass, 0xFF4466EEu);
    draw_bitmap_16(atlas, kFbBed,     kBed,     0xFF3333DDu);
    draw_bitmap_16(atlas, kFbArmor,   kArmor,   0xFFEECC88u);
}

}  // namespace

void ItemTextureAtlas::init_fallbacks() {
    pixels.assign(static_cast<size_t>(kAtlasW) * kAtlasH * 4u, 0u);
    slot_map_.clear();
    std::fill(std::begin(fast_slot_), std::end(fast_slot_), uint16_t{0xFFFFu});
    loaded_pack_icons = 0;
    next_slot_ = kFbCount;
    build_procedural_fallbacks(pixels.data());
}

void ItemTextureAtlas::blit_rgba_tile(uint32_t slot, const uint8_t* src, uint32_t w, uint32_t h) {
    if (w == 0 || h == 0 || slot >= kMaxSlots) return;
    // Animated vertical strips (compass/clock) use top square frame [0..w)
    const uint32_t crop_h = (h > w) ? w : h;
    const uint32_t col = slot % kCols;
    const uint32_t row = slot / kCols;
    const uint32_t bx = col * kTile;
    const uint32_t by = row * kTile;
    for (uint32_t y = 0; y < kTile; ++y) {
        const uint32_t sy = (y * crop_h) / kTile;
        for (uint32_t x = 0; x < kTile; ++x) {
            const uint32_t sx = (x * w) / kTile;
            const size_t soff = (static_cast<size_t>(sy) * w + sx) * 4u;
            const size_t doff = (static_cast<size_t>(by + y) * kAtlasW + (bx + x)) * 4u;
            std::memcpy(pixels.data() + doff, src + soff, 4u);
        }
    }
}

void ItemTextureAtlas::load(const std::string& pack_dir, const std::string& jar_path) {
    init_fallbacks();

    std::vector<std::string> archive_paths;
    // Prefer high-res Faithful 64x item/block PNGs first (838 items at 64x64!)
    archive_paths.push_back("assets/packs/faithful_64.zip");
    archive_paths.push_back("../assets/packs/faithful_64.zip");
    if (!pack_dir.empty()) {
        archive_paths.push_back(pack_dir + "/F8thful - 1.8.9 - v1.2.zip");
        archive_paths.push_back(pack_dir + "/OneCraft-1.8.zip");
    }
    if (!jar_path.empty()) {
        archive_paths.push_back(jar_path);
    }

    struct AtlasCacheHeader {
        uint32_t magic;
        uint32_t loaded_icons;
        uint32_t next_slot;
        uint32_t map_count;
        uint64_t key;
    };
    struct AtlasMapEntry {
        uint32_t key;
        uint32_t slot;
    };
    constexpr uint32_t kAtlasMagic = 0x53534933u;
    constexpr size_t kPixBytes = static_cast<size_t>(kAtlasW) * kAtlasH * 4u;
    uint64_t cache_key = fnv1a_str("SS_IATLAS_V5", 14695981039346656037ULL);
    cache_key = fingerprint_files(cache_key, archive_paths);
    const std::string cache_path = cache_dir_path() + "/item_atlas_v5.bin";

    std::vector<uint8_t> cached;
    if (read_cache_file(cache_path, cached, sizeof(AtlasCacheHeader) + kPixBytes + kMaxSlots * sizeof(AtlasMapEntry)) &&
        cached.size() >= sizeof(AtlasCacheHeader) + kPixBytes) {
        AtlasCacheHeader hdr{};
        std::memcpy(&hdr, cached.data(), sizeof(hdr));
        const size_t expected = sizeof(hdr) + kPixBytes + static_cast<size_t>(hdr.map_count) * sizeof(AtlasMapEntry);
        if (hdr.magic == kAtlasMagic && hdr.key == cache_key &&
            hdr.map_count <= kMaxSlots && cached.size() == expected) {
            std::memcpy(pixels.data(), cached.data() + sizeof(hdr), kPixBytes);
            loaded_pack_icons = hdr.loaded_icons;
            next_slot_ = hdr.next_slot;
            slot_map_.clear();
            std::fill(std::begin(fast_slot_), std::end(fast_slot_), uint16_t{0xFFFFu});
            const auto* entries = reinterpret_cast<const AtlasMapEntry*>(cached.data() + sizeof(hdr) + kPixBytes);
            for (uint32_t i = 0; i < hdr.map_count; ++i) {
                slot_map_[entries[i].key] = entries[i].slot;
                const int16_t id = static_cast<int16_t>(entries[i].key >> 16);
                const int16_t dmg = static_cast<int16_t>(entries[i].key & 0xFFFFu);
                if (dmg == 0 && id >= 0 && id < 512) {
                    fast_slot_[id] = static_cast<uint16_t>(entries[i].slot);
                }
            }
            return;
        }
    }

    std::vector<ZipArchive> archives;
    for (const auto& ap : archive_paths) {
        ZipArchive za;
        if (za.open(ap)) {
            archives.push_back(std::move(za));
        }
    }
    if (archives.empty()) return;

    std::vector<uint8_t> png_bytes;
    std::vector<uint8_t> rgba;
    auto try_alias_path = [](const std::string& p) -> std::string {
        const std::string old_items = "assets/minecraft/textures/items/";
        const std::string old_blocks = "assets/minecraft/textures/blocks/";
        bool is_item = false;
        std::string stem;
        if (p.rfind(old_items, 0) == 0 && p.size() > old_items.size() + 4) {
            is_item = true;
            stem = p.substr(old_items.size(), p.size() - old_items.size() - 4);
        } else if (p.rfind(old_blocks, 0) == 0 && p.size() > old_blocks.size() + 4) {
            stem = p.substr(old_blocks.size(), p.size() - old_blocks.size() - 4);
        } else {
            return {};
        }
        static constexpr struct { const char* old_n; const char* new_n; } kMap[] = {
            {"wood_sword", "wooden_sword"}, {"wood_shovel", "wooden_shovel"}, {"wood_pickaxe", "wooden_pickaxe"},
            {"wood_axe", "wooden_axe"}, {"wood_hoe", "wooden_hoe"}, {"gold_sword", "golden_sword"},
            {"gold_shovel", "golden_shovel"}, {"gold_pickaxe", "golden_pickaxe"}, {"gold_axe", "golden_axe"},
            {"gold_hoe", "golden_hoe"}, {"gold_helmet", "golden_helmet"}, {"gold_chestplate", "golden_chestplate"},
            {"gold_leggings", "golden_leggings"}, {"gold_boots", "golden_boots"},
            {"compass", "compass_16"}, {"clock", "clock_00"}, {"apple_golden", "golden_apple"},
            {"reeds", "sugar_cane"}, {"bow_standby", "bow"}, {"potion_bottle_drinkable", "potion"},
            {"potion_bottle_splash", "splash_potion"}, {"potion_bottle_empty", "glass_bottle"},
            {"fish_cod_raw", "cod"}, {"fish_cod_cooked", "cooked_cod"},
            {"porkchop_raw", "porkchop"}, {"porkchop_cooked", "cooked_porkchop"},
            {"beef_raw", "beef"}, {"beef_cooked", "cooked_beef"},
            {"chicken_raw", "chicken"}, {"chicken_cooked", "cooked_chicken"},
            {"mutton_raw", "mutton"}, {"mutton_cooked", "cooked_mutton"},
            {"rabbit_raw", "rabbit"}, {"rabbit_cooked", "cooked_rabbit"},
            {"book_normal", "book"}, {"book_enchanted", "enchanted_book"},
            {"book_writable", "writable_book"}, {"book_written", "written_book"},
            {"door_wood", "oak_door"}, {"door_iron", "iron_door"},
            {"sign", "oak_sign"}, {"boat", "oak_boat"},
            {"bucket_empty", "bucket"}, {"bucket_water", "water_bucket"},
            {"bucket_lava", "lava_bucket"}, {"bucket_milk", "milk_bucket"},
            {"slimeball", "slime_ball"}, {"seeds_wheat", "wheat_seeds"},
            {"redstone_dust", "redstone"}, {"netherbrick", "nether_brick"},
            {"wooden_armorstand", "armor_stand"}, {"fireball", "fire_charge"},
            {"melon_speckled", "glistering_melon_slice"}, {"potato_baked", "baked_potato"},
            {"carrot_golden", "golden_carrot"}, {"potato_poisonous", "poisonous_potato"},
            {"fishing_rod_uncast", "fishing_rod"}, {"map_filled", "filled_map"},
            {"fireworks", "firework_rocket"}, {"spider_eye_fermented", "fermented_spider_eye"},
            {"melon", "melon_slice"}, {"grass_side", "grass_block_side"},
            {"planks_oak", "oak_planks"}, {"planks_spruce", "spruce_planks"},
            {"planks_birch", "birch_planks"}, {"planks_jungle", "jungle_planks"},
            {"planks_acacia", "acacia_planks"}, {"planks_big_oak", "dark_oak_planks"},
            {"log_oak", "oak_log"}, {"leaves_oak", "oak_leaves"},
            {"torch_on", "torch"}, {"web", "cobweb"}, {"brick", "bricks"},
            {"stonebrick", "stone_bricks"}, {"waterlily", "lily_pad"},
            {"trapdoor", "oak_trapdoor"}, {"hardened_clay", "terracotta"},
            {"noteblock", "note_block"}, {"anvil_base", "anvil"},
            {"sandstone_normal", "sandstone"}, {"red_sandstone_normal", "red_sandstone"},
            {"cobblestone_mossy", "mossy_cobblestone"}, {"stone_slab_side", "smooth_stone_slab_side"},
            {"pumpkin_face_off", "carved_pumpkin"}, {"ice_packed", "packed_ice"},
            {"prismarine_rough", "prismarine"}, {"furnace_front_off", "furnace_front"},
            {"dispenser_front_horizontal", "dispenser_front"}, {"dropper_front_horizontal", "dropper_front"},
            {"piston_top_normal", "piston_top"}, {"slime", "slime_block"},
        };
        std::string mapped = stem;
        for (const auto& e : kMap) {
            if (stem == e.old_n) { mapped = e.new_n; break; }
        }
        if (mapped == stem) {
            if (stem.rfind("dye_powder_", 0) == 0) {
                std::string col = stem.substr(11);
                if (col == "silver") col = "light_gray";
                mapped = col + "_dye";
            } else if (stem.rfind("wool_colored_", 0) == 0) {
                std::string col = stem.substr(13);
                if (col == "silver") col = "light_gray";
                mapped = col + "_wool";
            } else if (stem.rfind("glass_", 0) == 0) {
                std::string col = stem.substr(6);
                if (col == "silver") col = "light_gray";
                mapped = col + "_stained_glass";
            } else if (stem.rfind("hardened_clay_stained_", 0) == 0) {
                std::string col = stem.substr(22);
                if (col == "silver") col = "light_gray";
                mapped = col + "_terracotta";
            }
        }
        return std::string(is_item ? "assets/minecraft/textures/item/" : "assets/minecraft/textures/block/") + mapped + ".png";
    };

    auto load_one = [&](int16_t id, int16_t damage, const std::string& rel_path) {
        const uint32_t key = make_key(id, damage);
        if (slot_map_.find(key) != slot_map_.end() || next_slot_ >= kMaxSlots) return;
        const std::string modern_path = try_alias_path(rel_path);
        for (const ZipArchive& za : archives) {
            const std::string* hit = nullptr;
            if (!modern_path.empty() && za.has(modern_path)) hit = &modern_path;
            else if (za.has(rel_path)) hit = &rel_path;
            if (!hit) continue;
            if (!za.read_file(*hit, png_bytes)) continue;
            uint32_t w = 0, h = 0;
            if (!decode_png_rgba(png_bytes.data(), png_bytes.size(), w, h, rgba)) continue;
            const uint32_t slot = next_slot_++;
            blit_rgba_tile(slot, rgba.data(), w, h);
            slot_map_[key] = slot;
            if (damage == 0 && id >= 0 && id < 512) {
                fast_slot_[id] = static_cast<uint16_t>(slot);
            }
            ++loaded_pack_icons;
            return;
        }
    };

    for (const ItemTexSpec& s : kStaticItemSpecs) {
        load_one(s.id, s.damage, s.rel_path);
    }
    for (int16_t d = 0; d < 16; ++d) {
        const char* nm = kDyeNames[d];
        load_one(35, d, std::string("assets/minecraft/textures/blocks/wool_colored_") + nm + ".png");
        load_one(171, d, std::string("assets/minecraft/textures/blocks/wool_colored_") + nm + ".png");
        load_one(95, d, std::string("assets/minecraft/textures/blocks/glass_") + nm + ".png");
        load_one(160, d, std::string("assets/minecraft/textures/blocks/glass_") + nm + ".png");
        load_one(159, d, std::string("assets/minecraft/textures/blocks/hardened_clay_stained_") + nm + ".png");
        // In 1.8.9 dye metadata 0=black(15), 15=white(0)
        load_one(351, static_cast<int16_t>(15 - d),
                 std::string("assets/minecraft/textures/items/dye_powder_") + nm + ".png");
    }

    // Every position of the compass needle and the clock: one file each in modern packs, one tall strip in 1.8 packs
    auto load_dial = [&](int16_t id, int count, const char* name) {
        for (const ZipArchive& za : archives) {
            char path[96];
            std::snprintf(path, sizeof(path), "assets/minecraft/textures/item/%s_%02d.png", name, count - 1);
            const bool modern = za.has(path);
            std::snprintf(path, sizeof(path), "assets/minecraft/textures/items/%s.png", name);
            if (!modern && !za.has(path)) continue;
            uint32_t w = 0, h = 0;
            if (!modern && (!za.read_file(path, png_bytes) || !decode_png_rgba(png_bytes.data(), png_bytes.size(), w, h, rgba) || w == 0 || h < w * static_cast<uint32_t>(count))) continue;
            for (int f = 0; f < count && next_slot_ < kMaxSlots; ++f) {
                const uint8_t* src = rgba.data() + (modern ? 0u : static_cast<size_t>(f) * w * w * 4u);
                if (modern) {
                    std::snprintf(path, sizeof(path), "assets/minecraft/textures/item/%s_%02d.png", name, f);
                    if (!za.read_file(path, png_bytes) || !decode_png_rgba(png_bytes.data(), png_bytes.size(), w, h, rgba)) continue;
                    src = rgba.data();
                }
                const uint32_t slot = next_slot_++;
                blit_rgba_tile(slot, src, w, w);
                slot_map_[make_key(id, static_cast<int16_t>(kDial + f))] = slot;
            }
            return;
        }
    };
    load_dial(345, 32, "compass");
    load_dial(347, 64, "clock");

    // OF-26: Scan OptiFine/MCPatcher CIT .properties rules inside loaded resource packs
    cit_rules_.clear();
    auto trim_sv = [](std::string_view sv) -> std::string_view {
        while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) sv.remove_prefix(1);
        while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back()))) sv.remove_suffix(1);
        return sv;
    };
    std::vector<uint8_t> prop_bytes;
    for (const ZipArchive& za : archives) {
        za.for_each_entry([&](const std::string& entry) {
            if (next_slot_ >= kMaxSlots || cit_rules_.size() >= 64u) return;
            const bool is_cit = (entry.rfind("assets/minecraft/mcpatcher/cit/", 0) == 0 ||
                                 entry.rfind("assets/minecraft/optifine/cit/", 0) == 0);
            if (!is_cit || entry.size() < 12 || entry.compare(entry.size() - 11, 11, ".properties") != 0) return;
            if (!za.read_file(entry, prop_bytes) || prop_bytes.empty()) return;
            std::string_view text(reinterpret_cast<const char*>(prop_bytes.data()), prop_bytes.size());
            int16_t item_id = -1;
            std::string name_pat, tex_ref;
            while (!text.empty()) {
                const size_t nl = text.find('\n');
                std::string_view line = trim_sv(nl == std::string_view::npos ? text : text.substr(0, nl));
                text = (nl == std::string_view::npos) ? std::string_view{} : text.substr(nl + 1);
                if (line.empty() || line[0] == '#') continue;
                const size_t eq = line.find('=');
                if (eq == std::string_view::npos) continue;
                const std::string_view k = trim_sv(line.substr(0, eq));
                const std::string_view v = trim_sv(line.substr(eq + 1));
                if (k == "items" || k == "matchItems") {
                    item_id = static_cast<int16_t>(std::atoi(std::string(v).c_str()));
                } else if (k == "nbt.display.Name") {
                    name_pat.assign(v.begin(), v.end());
                    if (name_pat.rfind("ipattern:", 0) == 0) name_pat.erase(0, 9);
                    else if (name_pat.rfind("pattern:", 0) == 0) name_pat.erase(0, 8);
                    name_pat.erase(std::remove(name_pat.begin(), name_pat.end(), '*'), name_pat.end());
                } else if (k == "texture") {
                    tex_ref.assign(v.begin(), v.end());
                }
            }
            if (item_id <= 0 || name_pat.empty() || tex_ref.empty()) return;
            if (tex_ref.size() < 4 || tex_ref.compare(tex_ref.size() - 4, 4, ".png") != 0) tex_ref += ".png";
            const size_t slash = entry.find_last_of('/');
            const std::string full_tex = (slash != std::string::npos ? entry.substr(0, slash + 1) : std::string{}) + tex_ref;
            if (!za.has(full_tex) || !za.read_file(full_tex, png_bytes)) return;
            uint32_t w = 0, h = 0;
            if (!decode_png_rgba(png_bytes.data(), png_bytes.size(), w, h, rgba)) return;
            const uint32_t slot = register_custom_slot(rgba.data(), w, h);
            if (slot < kMaxSlots) add_cit_rule(item_id, name_pat, slot);
        });
    }

    if (loaded_pack_icons > 0u) {
        const uint32_t map_cnt = static_cast<uint32_t>(slot_map_.size());
        std::vector<uint8_t> out(sizeof(AtlasCacheHeader) + kPixBytes + static_cast<size_t>(map_cnt) * sizeof(AtlasMapEntry));
        AtlasCacheHeader hdr{kAtlasMagic, loaded_pack_icons, next_slot_, map_cnt, cache_key};
        std::memcpy(out.data(), &hdr, sizeof(hdr));
        std::memcpy(out.data() + sizeof(hdr), pixels.data(), kPixBytes);
        auto* entries = reinterpret_cast<AtlasMapEntry*>(out.data() + sizeof(hdr) + kPixBytes);
        uint32_t idx = 0;
        for (const auto& [k, v] : slot_map_) {
            entries[idx++] = {k, v};
        }
        atomic_write_file(cache_path, out.data(), out.size());
    }
}

IconUV ItemTextureAtlas::slot_uv(uint32_t slot, bool tint_fallback) const {
    const float col = static_cast<float>(slot % kCols);
    const float row = static_cast<float>(slot / kCols);
    const float inv_u = static_cast<float>(kTile) / static_cast<float>(kAtlasW);
    const float inv_v = static_cast<float>(kTile) / static_cast<float>(kAtlasH);
    return {col * inv_u, row * inv_v, (col + 1.0f) * inv_u, (row + 1.0f) * inv_v, tint_fallback};
}

uint32_t ItemTextureAtlas::fallback_slot_for(int16_t id) const {
    if ((id >= 256 && id <= 258) || (id >= 267 && id <= 279) ||
        (id >= 283 && id <= 286) || (id >= 290 && id <= 294) || id == 359) {
        return kFbSword;
    }
    if (id == 261 || id == 345 || id == 346 || id == 347) return kFbCompass;
    if (id == 355) return kFbBed;
    if (id == 260 || id == 282 || id == 297 || id == 319 || id == 320 || id == 322 ||
        id == 349 || id == 350 || id == 357 || id == 360 || (id >= 363 && id <= 367) ||
        (id >= 391 && id <= 396) || id == 400 || (id >= 411 && id <= 413) || id == 423 || id == 424) {
        return kFbApple;
    }
    if (id == 373 || id == 384 || id == 335) return kFbPotion;
    if (id == 368 || id == 332 || id == 344 || id == 341 || id == 381 || id == 385) return kFbOrb;
    if (id >= 298 && id <= 317) return kFbArmor;
    if (id >= 1 && id < 256) return kFbBlock;
    return kFbGeneric;
}

IconUV ItemTextureAtlas::lookup(int16_t id, int16_t damage) const {
    if (id == 345) damage = static_cast<int16_t>(kDial + compass_frame);
    else if (id == 347) damage = static_cast<int16_t>(kDial + clock_frame);
    if (damage == 0 && id >= 0 && id < 512 && fast_slot_[id] != 0xFFFFu) {
        return slot_uv(fast_slot_[id], false);
    }
    if (id == 373) {
        const int16_t pot_key = (damage & 0x4000) ? 1 : 0;
        if (auto it = slot_map_.find(make_key(373, pot_key)); it != slot_map_.end()) {
            return slot_uv(it->second, false);
        }
    }
    if (auto it = slot_map_.find(make_key(id, damage)); it != slot_map_.end()) {
        return slot_uv(it->second, false);
    }
    if (damage != 0) {
        if (auto it = slot_map_.find(make_key(id, 0)); it != slot_map_.end()) {
            return slot_uv(it->second, false);
        }
    }
    const uint32_t fb = fallback_slot_for(id);
    const bool tint = (fb == kFbGeneric || fb == kFbBlock);
    return slot_uv(fb, tint);
}

uint32_t ItemTextureAtlas::register_custom_slot(const uint8_t* rgba, uint32_t w, uint32_t h) {
    if (!rgba || next_slot_ >= kMaxSlots) return kMaxSlots;
    const uint32_t slot = next_slot_++;
    blit_rgba_tile(slot, rgba, w, h);
    return slot;
}

void ItemTextureAtlas::add_cit_rule(int16_t item_id, std::string_view name_pattern, uint32_t slot) {
    if (name_pattern.empty() || slot >= kMaxSlots) return;
    std::string low;
    low.reserve(name_pattern.size());
    for (unsigned char c : name_pattern) low.push_back(static_cast<char>(std::tolower(c)));
    cit_rules_.push_back({item_id, std::move(low), slot});
}

IconUV ItemTextureAtlas::lookup_named(int16_t id, int16_t damage, std::string_view display_name) const {
    if (!cit_rules_.empty() && !display_name.empty()) {
        std::string low;
        low.reserve(display_name.size());
        for (size_t i = 0; i < display_name.size(); ++i) {
            const unsigned char c = static_cast<unsigned char>(display_name[i]);
            if (c == 0xC2u && i + 1 < display_name.size() && static_cast<unsigned char>(display_name[i + 1]) == 0xA7u) {
                i += 2;  // skip UTF-8 section sign + formatting code
                continue;
            }
            if (c == 0xA7u) { ++i; continue; }
            low.push_back(static_cast<char>(std::tolower(c)));
        }
        for (const CitRule& r : cit_rules_) {
            if (r.item_id == id && low.find(r.name_pattern) != std::string::npos) {
                return slot_uv(r.slot, false);
            }
        }
    }
    return lookup(id, damage);
}

}  // namespace ss
