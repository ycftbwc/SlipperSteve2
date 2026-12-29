#!/usr/bin/env python3
"""Compile prioritized realistic texture packs into a streaming .ss2pack (SS2P v1) LabPBR bundle.

Run with: uv run --with pillow --with numpy python3 tools/pack_compiler.py ...
"""

import argparse
import hashlib
import json
import os
import struct
import sys
import zipfile
from dataclasses import dataclass

import numpy as np
from PIL import Image

MAGIC = b"SS2P"
VERSION = 2

ANIMATED_STEMS: dict[str, tuple[int, int]] = {
    # stem: (default_frametime_ticks, flags: bit0=ping_pong)
    "fire_0": (1, 0),
    "fire_1": (1, 0),
    "lava_still": (2, 1),
    "nether_portal": (1, 0),
    "sea_lantern": (5, 0),
    "prismarine": (40, 1),
    "command_block_front": (10, 0),
}

# Must match C++ world/block_palette.hpp
TEX_FLAG_BIOME_TINT = 1 << 0
TEX_FLAG_GRASS_SIDE_OVERLAY = 1 << 1
TEX_FLAG_EMISSIVE = 1 << 2
TEX_FLAG_WIND_SWAY = 1 << 3
TEX_FLAG_WATER = 1 << 4
TEX_FLAG_CUTOUT = 1 << 5
TEX_FLAG_TRANSLUCENT = 1 << 6
TEX_FLAG_RAND_ROT = 1 << 7

# Face order: 0=+X, 1=-X, 2=+Y, 3=-Y, 4=+Z, 5=-Z
WOOD_18 = ["oak", "spruce", "birch", "jungle", "acacia", "big_oak"]
WOOD_MOD = ["oak", "spruce", "birch", "jungle", "acacia", "dark_oak"]
COLORS_18 = [
    "white", "orange", "magenta", "light_blue", "yellow", "lime", "pink", "gray",
    "silver", "cyan", "purple", "blue", "brown", "green", "red", "black",
]
COLORS_MOD = [
    "white", "orange", "magenta", "light_blue", "yellow", "lime", "pink", "gray",
    "light_gray", "cyan", "purple", "blue", "brown", "green", "red", "black",
]
RED_FLOWERS_18 = ["rose", "blue_orchid", "allium", "houstonia", "tulip_red", "tulip_orange", "tulip_white", "tulip_pink", "oxeye_daisy"]
RED_FLOWERS_MOD = ["poppy", "blue_orchid", "allium", "azure_bluet", "red_tulip", "orange_tulip", "white_tulip", "pink_tulip", "oxeye_daisy"]


def _c(*names: str) -> list[str]:
    return list(names)


@dataclass
class FaceSpec:
    candidates: list[str]
    flags: int = 0
    material: str = "matte"  # matte|stone|wood|metal|gem|glass|water|foliage|emissive|sand|dirt|cloth|ice|snow|lava
    overlay_candidates: list[str] | None = None


def block_face_specs(bid: int, meta: int) -> tuple[FaceSpec, ...]:
    """Returns 6 FaceSpecs (+X,-X,+Y,-Y,+Z,-Z) or empty tuple for air."""
    def all6(fs: FaceSpec) -> tuple[FaceSpec, ...]:
        return (fs, fs, fs, fs, fs, fs)

    def top_bot_side(top: FaceSpec, bot: FaceSpec, side: FaceSpec) -> tuple[FaceSpec, ...]:
        return (side, side, top, bot, side, side)

    def top_side(top: FaceSpec, side: FaceSpec) -> tuple[FaceSpec, ...]:
        return (side, side, top, top, side, side)

    if bid == 0:
        return ()
    if bid == 1:  # stone + variants
        m = meta % 7
        tbl = [
            (_c("stone"), "stone"),
            (_c("granite", "stone_granite"), "stone"),
            (_c("polished_granite", "stone_granite_smooth"), "polished"),
            (_c("diorite", "stone_diorite"), "stone"),
            (_c("polished_diorite", "stone_diorite_smooth"), "polished"),
            (_c("andesite", "stone_andesite"), "stone"),
            (_c("polished_andesite", "stone_andesite_smooth"), "polished"),
        ]
        names, mat = tbl[m]
        return all6(FaceSpec(names, TEX_FLAG_RAND_ROT if m in (0, 1, 3, 5) else 0, mat))
    if bid == 2:  # grass
        return top_bot_side(
            FaceSpec(_c("grass_block_top", "grass_top"), TEX_FLAG_BIOME_TINT | TEX_FLAG_RAND_ROT, "foliage"),
            FaceSpec(_c("dirt"), TEX_FLAG_RAND_ROT, "dirt"),
            FaceSpec(_c("grass_block_side", "grass_side"), TEX_FLAG_GRASS_SIDE_OVERLAY, "dirt",
                     overlay_candidates=_c("grass_block_side_overlay", "grass_side_overlay")),
        )
    if bid == 3:  # dirt / coarse_dirt / podzol
        if meta == 1:
            return all6(FaceSpec(_c("coarse_dirt", "dirt_coarse"), TEX_FLAG_RAND_ROT, "dirt"))
        if meta == 2:
            return top_bot_side(
                FaceSpec(_c("podzol_top", "dirt_podzol_top"), TEX_FLAG_RAND_ROT, "dirt"),
                FaceSpec(_c("dirt"), TEX_FLAG_RAND_ROT, "dirt"),
                FaceSpec(_c("podzol_side", "dirt_podzol_side"), 0, "dirt"),
            )
        return all6(FaceSpec(_c("dirt"), TEX_FLAG_RAND_ROT, "dirt"))
    if bid == 4:
        return all6(FaceSpec(_c("cobblestone"), 0, "stone"))
    if bid == 5:  # planks
        w = meta % 6
        return all6(FaceSpec(_c(f"{WOOD_MOD[w]}_planks", f"planks_{WOOD_18[w]}"), 0, "wood"))
    if bid == 6:  # sapling
        w = meta % 6
        return all6(FaceSpec(_c(f"{WOOD_MOD[w]}_sapling", f"sapling_{WOOD_18[w]}"), TEX_FLAG_CUTOUT | TEX_FLAG_WIND_SWAY, "foliage"))
    if bid == 7:
        return all6(FaceSpec(_c("bedrock"), TEX_FLAG_RAND_ROT, "stone"))
    if bid in (8, 9):
        return all6(FaceSpec(_c("water_still"), TEX_FLAG_TRANSLUCENT | TEX_FLAG_WATER | TEX_FLAG_BIOME_TINT, "water"))
    if bid in (10, 11):
        return all6(FaceSpec(_c("lava_still"), TEX_FLAG_EMISSIVE, "lava"))
    if bid == 12:
        if meta == 1:
            return all6(FaceSpec(_c("red_sand", "sand_red"), TEX_FLAG_RAND_ROT, "sand"))
        return all6(FaceSpec(_c("sand"), TEX_FLAG_RAND_ROT, "sand"))
    if bid == 13:
        return all6(FaceSpec(_c("gravel"), TEX_FLAG_RAND_ROT, "stone"))
    if bid == 14:
        return all6(FaceSpec(_c("gold_ore"), 0, "ore_gold"))
    if bid == 15:
        return all6(FaceSpec(_c("iron_ore"), 0, "ore_iron"))
    if bid == 16:
        return all6(FaceSpec(_c("coal_ore"), 0, "stone"))
    if bid == 17:  # log
        w = meta & 3
        return top_side(
            FaceSpec(_c(f"{WOOD_MOD[w]}_log_top", f"log_{WOOD_18[w]}_top"), 0, "wood"),
            FaceSpec(_c(f"{WOOD_MOD[w]}_log", f"log_{WOOD_18[w]}"), 0, "bark"),
        )
    if bid == 18:  # leaves
        w = meta & 3
        return all6(FaceSpec(_c(f"{WOOD_MOD[w]}_leaves", f"leaves_{WOOD_18[w]}"), TEX_FLAG_CUTOUT | TEX_FLAG_BIOME_TINT | TEX_FLAG_WIND_SWAY, "foliage"))
    if bid == 19:
        return all6(FaceSpec(_c("wet_sponge", "sponge_wet") if (meta & 1) else _c("sponge"), 0, "matte"))
    if bid == 20:
        return all6(FaceSpec(_c("glass"), TEX_FLAG_CUTOUT, "glass"))
    if bid == 21:
        return all6(FaceSpec(_c("lapis_ore"), 0, "ore_gem"))
    if bid == 22:
        return all6(FaceSpec(_c("lapis_block"), 0, "polished"))
    if bid == 23:  # dispenser
        return top_bot_side(
            FaceSpec(_c("furnace_top"), 0, "stone"),
            FaceSpec(_c("furnace_top"), 0, "stone"),
            FaceSpec(_c("dispenser_front", "dispenser_front_horizontal"), 0, "stone"),
        )
    if bid == 24:  # sandstone
        top_n = _c("sandstone_top")
        bot_n = _c("sandstone_bottom")
        if meta == 1:
            side_n = _c("chiseled_sandstone", "sandstone_carved")
        elif meta == 2:
            side_n = _c("cut_sandstone", "sandstone_smooth")
        else:
            side_n = _c("sandstone", "sandstone_normal")
        return top_bot_side(FaceSpec(top_n, 0, "stone"), FaceSpec(bot_n, 0, "stone"), FaceSpec(side_n, 0, "stone"))
    if bid == 25:
        return all6(FaceSpec(_c("note_block", "noteblock"), 0, "wood"))
    if bid == 26:  # bed (meta & 8 = head with white pillow; foot = red blanket)
        top_tex = _c("white_wool", "wool_colored_white") if (meta & 8) else _c("red_wool", "wool_colored_red")
        side_tex = _c("red_wool", "wool_colored_red")
        return top_bot_side(
            FaceSpec(top_tex, 0, "cloth"),
            FaceSpec(_c("oak_planks", "planks_oak"), 0, "wood"),
            FaceSpec(side_tex, 0, "cloth"),
        )
    if bid == 27:
        return all6(FaceSpec(_c("powered_rail", "rail_golden"), TEX_FLAG_CUTOUT, "metal"))
    if bid == 28:
        return all6(FaceSpec(_c("detector_rail", "rail_detector"), TEX_FLAG_CUTOUT, "metal"))
    if bid in (29, 33):
        return top_bot_side(
            FaceSpec(_c("piston_top_sticky" if bid == 29 else "piston_top", "piston_top_normal"), 0, "wood"),
            FaceSpec(_c("piston_bottom"), 0, "stone"),
            FaceSpec(_c("piston_side"), 0, "stone"),
        )
    if bid == 30:
        return all6(FaceSpec(_c("cobweb", "web"), TEX_FLAG_CUTOUT, "cloth"))
    if bid == 31:  # tallgrass
        if meta == 0:
            return all6(FaceSpec(_c("dead_bush", "deadbush"), TEX_FLAG_CUTOUT | TEX_FLAG_WIND_SWAY, "foliage"))
        if meta == 2:
            return all6(FaceSpec(_c("fern"), TEX_FLAG_CUTOUT | TEX_FLAG_BIOME_TINT | TEX_FLAG_WIND_SWAY, "foliage"))
        return all6(FaceSpec(_c("short_grass", "grass", "tallgrass"), TEX_FLAG_CUTOUT | TEX_FLAG_BIOME_TINT | TEX_FLAG_WIND_SWAY, "foliage"))
    if bid == 32:
        return all6(FaceSpec(_c("dead_bush", "deadbush"), TEX_FLAG_CUTOUT | TEX_FLAG_WIND_SWAY, "foliage"))
    if bid == 34:  # piston_head
        return top_bot_side(
            FaceSpec(_c("piston_top", "piston_top_normal"), 0, "wood"),
            FaceSpec(_c("piston_inner", "piston_bottom"), 0, "wood"),
            FaceSpec(_c("piston_side"), 0, "stone"),
        )
    if bid == 35:  # wool
        c = meta & 15
        return all6(FaceSpec(_c(f"{COLORS_MOD[c]}_wool", f"wool_colored_{COLORS_18[c]}"), 0, "cloth"))
    if bid == 37:
        return all6(FaceSpec(_c("dandelion", "flower_dandelion"), TEX_FLAG_CUTOUT | TEX_FLAG_WIND_SWAY, "foliage"))
    if bid == 38:
        idx = meta % len(RED_FLOWERS_MOD)
        return all6(FaceSpec(_c(RED_FLOWERS_MOD[idx], f"flower_{RED_FLOWERS_18[idx]}"), TEX_FLAG_CUTOUT | TEX_FLAG_WIND_SWAY, "foliage"))
    if bid == 39:
        return all6(FaceSpec(_c("brown_mushroom", "mushroom_brown"), TEX_FLAG_CUTOUT, "foliage"))
    if bid == 40:
        return all6(FaceSpec(_c("red_mushroom", "mushroom_red"), TEX_FLAG_CUTOUT, "foliage"))
    if bid == 41:
        return all6(FaceSpec(_c("gold_block"), 0, "metal_gold"))
    if bid == 42:
        return all6(FaceSpec(_c("iron_block"), 0, "metal"))
    if bid in (43, 44):  # slabs
        sm = meta & 7
        if sm == 0:
            return top_side(FaceSpec(_c("smooth_stone", "stone_slab_top"), 0, "polished"),
                            FaceSpec(_c("smooth_stone_slab_side", "stone_slab_side"), 0, "stone"))
        if sm == 1:
            return top_side(FaceSpec(_c("sandstone_top"), 0, "stone"), FaceSpec(_c("sandstone"), 0, "stone"))
        if sm == 2:
            return all6(FaceSpec(_c("oak_planks", "planks_oak"), 0, "wood"))
        if sm == 3:
            return all6(FaceSpec(_c("cobblestone"), 0, "stone"))
        if sm == 4:
            return all6(FaceSpec(_c("bricks", "brick"), 0, "stone"))
        if sm == 5:
            return all6(FaceSpec(_c("stone_bricks", "stonebrick"), 0, "stone"))
        if sm == 6:
            return all6(FaceSpec(_c("nether_bricks", "nether_brick"), 0, "stone"))
        return all6(FaceSpec(_c("quartz_block_top"), 0, "polished"))
    if bid == 45:
        return all6(FaceSpec(_c("bricks", "brick"), 0, "stone"))
    if bid == 46:
        return top_bot_side(FaceSpec(_c("tnt_top"), 0, "matte"), FaceSpec(_c("tnt_bottom"), 0, "matte"), FaceSpec(_c("tnt_side"), 0, "matte"))
    if bid == 47:
        return top_side(FaceSpec(_c("oak_planks", "planks_oak"), 0, "wood"), FaceSpec(_c("bookshelf"), 0, "wood"))
    if bid == 48:
        return all6(FaceSpec(_c("mossy_cobblestone", "cobblestone_mossy"), 0, "stone"))
    if bid == 49:
        return all6(FaceSpec(_c("obsidian"), 0, "polished"))
    if bid == 50:
        return all6(FaceSpec(_c("torch", "torch_on"), TEX_FLAG_CUTOUT | TEX_FLAG_EMISSIVE, "emissive"))
    if bid == 51:
        f0 = FaceSpec(_c("fire_0", "fire_layer_0"), TEX_FLAG_CUTOUT | TEX_FLAG_EMISSIVE | TEX_FLAG_WIND_SWAY, "lava")
        f1 = FaceSpec(_c("fire_1", "fire_layer_1", "fire_0"), TEX_FLAG_CUTOUT | TEX_FLAG_EMISSIVE | TEX_FLAG_WIND_SWAY, "lava")
        return (f0, f0, f1, f0, f0, f0)
    if bid == 52:
        return all6(FaceSpec(_c("spawner", "mob_spawner"), TEX_FLAG_CUTOUT, "metal"))
    if bid == 53:
        return all6(FaceSpec(_c("oak_planks", "planks_oak"), 0, "wood"))
    if bid == 54:
        return (
            FaceSpec(_c("__chest_normal_side__"), 0, "wood"),
            FaceSpec(_c("__chest_normal_side__"), 0, "wood"),
            FaceSpec(_c("__chest_normal_top__"), 0, "wood"),
            FaceSpec(_c("__chest_normal_top__"), 0, "wood"),
            FaceSpec(_c("__chest_normal_front__"), 0, "wood"),
            FaceSpec(_c("__chest_normal_side__"), 0, "wood"),
        )
    if bid == 55:
        return all6(FaceSpec(_c("redstone_dust_line0", "redstone_block"), TEX_FLAG_CUTOUT | TEX_FLAG_EMISSIVE, "emissive"))
    if bid == 56:
        return all6(FaceSpec(_c("diamond_ore"), 0, "ore_gem"))
    if bid == 57:
        return all6(FaceSpec(_c("diamond_block"), 0, "gem"))
    if bid == 58:
        return top_bot_side(
            FaceSpec(_c("crafting_table_top"), 0, "wood"),
            FaceSpec(_c("oak_planks", "planks_oak"), 0, "wood"),
            FaceSpec(_c("crafting_table_front", "crafting_table_side"), 0, "wood"),
        )
    if bid == 59:
        stage = min(7, meta)
        return all6(FaceSpec(_c(f"wheat_stage{stage}", f"wheat_stage_{stage}"), TEX_FLAG_CUTOUT | TEX_FLAG_WIND_SWAY, "foliage"))
    if bid == 60:
        return top_bot_side(
            FaceSpec(_c("farmland_moist", "farmland_wet") if meta > 0 else _c("farmland", "farmland_dry"), 0, "dirt"),
            FaceSpec(_c("dirt"), 0, "dirt"),
            FaceSpec(_c("dirt"), 0, "dirt"),
        )
    if bid in (61, 62):
        front = _c("furnace_front_on") if bid == 62 else _c("furnace_front", "furnace_front_off")
        em = TEX_FLAG_EMISSIVE if bid == 62 else 0
        return (
            FaceSpec(_c("furnace_side"), 0, "stone"),
            FaceSpec(_c("furnace_side"), 0, "stone"),
            FaceSpec(_c("furnace_top"), 0, "stone"),
            FaceSpec(_c("furnace_top"), 0, "stone"),
            FaceSpec(front, em, "emissive" if bid == 62 else "stone"),
            FaceSpec(_c("furnace_side"), 0, "stone"),
        )
    if bid in (63, 68):
        return all6(FaceSpec(_c("oak_planks", "planks_oak"), 0, "wood"))
    if bid == 64:
        if meta & 8:
            return all6(FaceSpec(_c("oak_door_top", "door_wood_upper"), TEX_FLAG_CUTOUT, "wood"))
        return all6(FaceSpec(_c("oak_door_bottom", "door_wood_lower"), TEX_FLAG_CUTOUT, "wood"))
    if bid == 65:
        return all6(FaceSpec(_c("ladder"), TEX_FLAG_CUTOUT, "wood"))
    if bid == 66:
        return all6(FaceSpec(_c("rail", "rail_normal"), TEX_FLAG_CUTOUT, "metal"))
    if bid == 67:
        return all6(FaceSpec(_c("cobblestone"), 0, "stone"))
    if bid == 70:
        return all6(FaceSpec(_c("stone"), 0, "stone"))
    if bid == 71:
        if meta & 8:
            return all6(FaceSpec(_c("iron_door_top", "door_iron_upper"), TEX_FLAG_CUTOUT, "metal"))
        return all6(FaceSpec(_c("iron_door_bottom", "door_iron_lower"), TEX_FLAG_CUTOUT, "metal"))
    if bid == 72:
        return all6(FaceSpec(_c("oak_planks", "planks_oak"), 0, "wood"))
    if bid == 77:
        return all6(FaceSpec(_c("stone"), 0, "stone"))
    if bid == 92:  # cake
        return top_bot_side(
            FaceSpec(_c("cake_top"), 0, "cloth"),
            FaceSpec(_c("cake_bottom"), 0, "cloth"),
            FaceSpec(_c("cake_side"), 0, "cloth"),
        )
    if bid in (93, 94):
        return top_side(FaceSpec(_c("repeater_on" if bid == 94 else "repeater", "repeater_off"), 0, "stone"),
                        FaceSpec(_c("smooth_stone_slab_side", "stone_slab_side"), 0, "stone"))
    if bid == 73:
        return all6(FaceSpec(_c("redstone_ore"), 0, "ore_gem"))
    if bid == 74:
        return all6(FaceSpec(_c("redstone_ore"), TEX_FLAG_EMISSIVE, "emissive"))
    if bid == 75:
        return all6(FaceSpec(_c("redstone_torch_off"), TEX_FLAG_CUTOUT, "wood"))
    if bid == 76:
        return all6(FaceSpec(_c("redstone_torch", "redstone_torch_on"), TEX_FLAG_CUTOUT | TEX_FLAG_EMISSIVE, "emissive"))
    if bid in (78, 80):
        return all6(FaceSpec(_c("snow"), TEX_FLAG_RAND_ROT, "snow"))
    if bid == 79:
        return all6(FaceSpec(_c("ice"), TEX_FLAG_TRANSLUCENT, "ice"))
    if bid == 81:
        return top_side(FaceSpec(_c("cactus_top"), 0, "foliage"), FaceSpec(_c("cactus_side"), 0, "foliage"))
    if bid == 82:
        return all6(FaceSpec(_c("clay"), TEX_FLAG_RAND_ROT, "dirt"))
    if bid == 83:
        return all6(FaceSpec(_c("sugar_cane", "reeds"), TEX_FLAG_CUTOUT | TEX_FLAG_BIOME_TINT | TEX_FLAG_WIND_SWAY, "foliage"))
    if bid == 84:
        return top_side(FaceSpec(_c("jukebox_top"), 0, "wood"), FaceSpec(_c("jukebox_side"), 0, "wood"))
    if bid in (85, 107, 183, 184, 185, 186, 187, 188, 189, 190, 191, 192):
        wmap = {85: 0, 107: 0, 183: 1, 184: 2, 185: 3, 186: 5, 187: 4, 188: 1, 189: 2, 190: 3, 191: 5, 192: 4}
        w = wmap.get(bid, 0)
        return all6(FaceSpec(_c(f"{WOOD_MOD[w]}_planks", f"planks_{WOOD_18[w]}"), 0, "wood"))
    if bid == 86:
        return top_side(FaceSpec(_c("pumpkin_top"), 0, "matte"), FaceSpec(_c("pumpkin_side"), 0, "matte"))
    if bid == 87:
        return all6(FaceSpec(_c("netherrack"), TEX_FLAG_RAND_ROT, "stone"))
    if bid == 88:
        return all6(FaceSpec(_c("soul_sand"), TEX_FLAG_RAND_ROT, "dirt"))
    if bid == 89:
        return all6(FaceSpec(_c("glowstone"), TEX_FLAG_EMISSIVE, "emissive"))
    if bid == 90:
        return all6(FaceSpec(_c("nether_portal", "portal"), TEX_FLAG_TRANSLUCENT | TEX_FLAG_EMISSIVE, "emissive"))
    if bid == 91:
        return top_side(FaceSpec(_c("pumpkin_top"), 0, "matte"), FaceSpec(_c("jack_o_lantern", "pumpkin_face_on"), TEX_FLAG_EMISSIVE, "emissive"))
    if bid == 95:
        c = meta & 15
        return all6(FaceSpec(_c(f"{COLORS_MOD[c]}_stained_glass", f"glass_{COLORS_18[c]}"), TEX_FLAG_TRANSLUCENT, "glass"))
    if bid == 96:
        return all6(FaceSpec(_c("oak_trapdoor", "trapdoor"), TEX_FLAG_CUTOUT, "wood"))
    if bid == 97:
        return all6(FaceSpec(_c("stone"), 0, "stone"))
    if bid == 98:
        tbl = [
            _c("stone_bricks", "stonebrick"),
            _c("mossy_stone_bricks", "stonebrick_mossy"),
            _c("cracked_stone_bricks", "stonebrick_cracked"),
            _c("chiseled_stone_bricks", "stonebrick_carved"),
        ]
        return all6(FaceSpec(tbl[meta & 3], 0, "stone"))
    if bid == 99:
        return all6(FaceSpec(_c("brown_mushroom_block", "mushroom_block_skin_brown"), 0, "wood"))
    if bid == 100:
        return all6(FaceSpec(_c("red_mushroom_block", "mushroom_block_skin_red"), 0, "matte"))
    if bid == 101:
        return all6(FaceSpec(_c("iron_bars"), TEX_FLAG_CUTOUT, "metal"))
    if bid == 102:
        return all6(FaceSpec(_c("glass"), TEX_FLAG_CUTOUT, "glass"))
    if bid == 103:
        return top_side(FaceSpec(_c("melon_top"), 0, "matte"), FaceSpec(_c("melon_side"), 0, "matte"))
    if bid == 104:
        return all6(FaceSpec(_c("pumpkin_stem", "pumpkin_stem_disconnected"), TEX_FLAG_CUTOUT | TEX_FLAG_BIOME_TINT | TEX_FLAG_WIND_SWAY, "foliage"))
    if bid == 105:
        return all6(FaceSpec(_c("melon_stem", "melon_stem_disconnected"), TEX_FLAG_CUTOUT | TEX_FLAG_BIOME_TINT | TEX_FLAG_WIND_SWAY, "foliage"))
    if bid == 106:
        return all6(FaceSpec(_c("vine"), TEX_FLAG_CUTOUT | TEX_FLAG_BIOME_TINT | TEX_FLAG_WIND_SWAY, "foliage"))
    if bid == 115:
        st = min(2, meta)
        return all6(FaceSpec(_c(f"nether_wart_stage{st}", f"nether_wart_stage_{st}"), TEX_FLAG_CUTOUT, "foliage"))
    if bid == 108:
        return all6(FaceSpec(_c("bricks", "brick"), 0, "stone"))
    if bid == 109:
        return all6(FaceSpec(_c("stone_bricks", "stonebrick"), 0, "stone"))
    if bid == 110:
        return top_bot_side(
            FaceSpec(_c("mycelium_top"), TEX_FLAG_RAND_ROT, "dirt"),
            FaceSpec(_c("dirt"), 0, "dirt"),
            FaceSpec(_c("mycelium_side"), 0, "dirt"),
        )
    if bid == 111:
        return all6(FaceSpec(_c("lily_pad", "waterlily"), TEX_FLAG_CUTOUT | TEX_FLAG_BIOME_TINT, "foliage"))
    if bid in (112, 113, 114):
        return all6(FaceSpec(_c("nether_bricks", "nether_brick"), 0, "stone"))
    if bid == 116:
        return top_bot_side(FaceSpec(_c("enchanting_table_top"), 0, "polished"), FaceSpec(_c("obsidian"), 0, "polished"), FaceSpec(_c("enchanting_table_side"), 0, "polished"))
    if bid == 117:  # brewing_stand (FACE_POS_Y=base plate, sides=cutout stand arms)
        return top_bot_side(
            FaceSpec(_c("brewing_stand_base"), 0, "stone"),
            FaceSpec(_c("brewing_stand_base"), 0, "stone"),
            FaceSpec(_c("brewing_stand"), TEX_FLAG_CUTOUT, "metal"),
        )
    if bid == 118:  # cauldron (+Y=top rim, -Y=bottom, -Z=inner, others=side)
        return (
            FaceSpec(_c("cauldron_side"), 0, "metal"),
            FaceSpec(_c("cauldron_side"), 0, "metal"),
            FaceSpec(_c("cauldron_top"), 0, "metal"),
            FaceSpec(_c("cauldron_bottom"), 0, "metal"),
            FaceSpec(_c("cauldron_side"), 0, "metal"),
            FaceSpec(_c("cauldron_inner", "cauldron_bottom"), 0, "metal"),
        )
    if bid == 119:  # end_portal
        return all6(FaceSpec(_c("black_wool", "wool_colored_black", "obsidian"), TEX_FLAG_EMISSIVE, "emissive"))
    if bid == 120:  # end_portal_frame (meta & 4 stores eye texture on FACE_NEG_Y for mesher)
        bot = FaceSpec(_c("end_portal_frame_eye"), 0, "gem") if (meta & 4) else FaceSpec(_c("end_stone"), 0, "stone")
        return top_bot_side(
            FaceSpec(_c("end_portal_frame_top"), 0, "stone"),
            bot,
            FaceSpec(_c("end_portal_frame_side"), 0, "stone"),
        )
    if bid == 121:
        return all6(FaceSpec(_c("end_stone"), TEX_FLAG_RAND_ROT, "stone"))
    if bid == 122:
        return all6(FaceSpec(_c("dragon_egg"), 0, "polished"))
    if bid == 127:
        st = min(2, (meta >> 2) & 3)
        return all6(FaceSpec(_c(f"cocoa_stage{st}", f"cocoa_stage_{st}"), 0, "wood"))
    if bid == 123:
        return all6(FaceSpec(_c("redstone_lamp", "redstone_lamp_off"), 0, "glass"))
    if bid == 124:
        return all6(FaceSpec(_c("redstone_lamp_on"), TEX_FLAG_EMISSIVE, "emissive"))
    if bid in (125, 126):
        w = (meta & 7) % 6
        return all6(FaceSpec(_c(f"{WOOD_MOD[w]}_planks", f"planks_{WOOD_18[w]}"), 0, "wood"))
    if bid == 128:
        return all6(FaceSpec(_c("sandstone"), 0, "stone"))
    if bid == 129:
        return all6(FaceSpec(_c("emerald_ore"), 0, "ore_gem"))
    if bid == 130:  # ender_chest
        return (
            FaceSpec(_c("__chest_ender_side__"), 0, "polished"),
            FaceSpec(_c("__chest_ender_side__"), 0, "polished"),
            FaceSpec(_c("__chest_ender_top__"), 0, "polished"),
            FaceSpec(_c("__chest_ender_top__"), 0, "polished"),
            FaceSpec(_c("__chest_ender_front__"), 0, "polished"),
            FaceSpec(_c("__chest_ender_side__"), 0, "polished"),
        )
    if bid == 133:
        return all6(FaceSpec(_c("emerald_block"), 0, "gem"))
    if bid == 138:  # beacon (+Y=core, -Y=obsidian, sides=glass cutout)
        return top_bot_side(
            FaceSpec(_c("beacon"), TEX_FLAG_EMISSIVE, "emissive"),
            FaceSpec(_c("obsidian"), 0, "polished"),
            FaceSpec(_c("glass"), TEX_FLAG_CUTOUT, "glass"),
        )
    if bid in (134, 135, 136, 163, 164):
        wmap = {134: 1, 135: 2, 136: 3, 163: 4, 164: 5}
        w = wmap[bid]
        return all6(FaceSpec(_c(f"{WOOD_MOD[w]}_planks", f"planks_{WOOD_18[w]}"), 0, "wood"))
    if bid == 139:
        return all6(FaceSpec(_c("mossy_cobblestone", "cobblestone_mossy") if meta == 1 else _c("cobblestone"), 0, "stone"))
    if bid == 140:  # flower_pot (crop opaque terracotta wall so borders never render black)
        return top_bot_side(
            FaceSpec(_c("dirt"), 0, "dirt"),
            FaceSpec(_c("__flower_pot_wall__", "flower_pot"), 0, "stone"),
            FaceSpec(_c("__flower_pot_wall__", "flower_pot"), 0, "stone"),
        )
    if bid == 141:
        st = min(3, meta >> 1)
        return all6(FaceSpec(_c(f"carrots_stage{st}", f"carrots_stage_{st}"), TEX_FLAG_CUTOUT | TEX_FLAG_WIND_SWAY, "foliage"))
    if bid == 142:
        st = min(3, meta >> 1)
        return all6(FaceSpec(_c(f"potatoes_stage{st}", f"potatoes_stage_{st}"), TEX_FLAG_CUTOUT | TEX_FLAG_WIND_SWAY, "foliage"))
    if bid == 143:
        return all6(FaceSpec(_c("oak_planks", "planks_oak"), 0, "wood"))
    if bid == 144:  # skull
        return (
            FaceSpec(_c("__skull_side__"), 0, "stone"),
            FaceSpec(_c("__skull_side__"), 0, "stone"),
            FaceSpec(_c("__skull_top__"), 0, "stone"),
            FaceSpec(_c("__skull_top__"), 0, "stone"),
            FaceSpec(_c("__skull_front__"), 0, "stone"),
            FaceSpec(_c("__skull_side__"), 0, "stone"),
        )
    if bid == 145:
        return top_side(FaceSpec(_c("anvil_top", "anvil_top_damaged_0"), 0, "metal"),
                        FaceSpec(_c("anvil", "anvil_base"), 0, "metal"))
    if bid == 146:  # trapped_chest
        return (
            FaceSpec(_c("__chest_trapped_side__"), 0, "wood"),
            FaceSpec(_c("__chest_trapped_side__"), 0, "wood"),
            FaceSpec(_c("__chest_trapped_top__"), 0, "wood"),
            FaceSpec(_c("__chest_trapped_top__"), 0, "wood"),
            FaceSpec(_c("__chest_trapped_front__"), 0, "wood"),
            FaceSpec(_c("__chest_trapped_side__"), 0, "wood"),
        )
    if bid == 147:
        return all6(FaceSpec(_c("gold_block"), 0, "metal_gold"))
    if bid == 148:
        return all6(FaceSpec(_c("iron_block"), 0, "metal"))
    if bid in (149, 150):
        return top_side(FaceSpec(_c("comparator_on" if bid == 150 else "comparator", "comparator_off"), 0, "stone"),
                        FaceSpec(_c("smooth_stone_slab_side", "stone_slab_side"), 0, "stone"))
    if bid in (151, 178):
        top_n = _c("daylight_detector_inverted_top") if bid == 178 else _c("daylight_detector_top")
        return top_side(FaceSpec(top_n, 0, "polished"), FaceSpec(_c("daylight_detector_side"), 0, "wood"))
    if bid == 154:
        return top_side(FaceSpec(_c("hopper_top"), 0, "metal"), FaceSpec(_c("hopper_outside"), 0, "metal"))
    if bid == 157:
        return all6(FaceSpec(_c("activator_rail", "rail_activator"), TEX_FLAG_CUTOUT, "metal"))
    if bid == 167:
        return all6(FaceSpec(_c("iron_trapdoor"), TEX_FLAG_CUTOUT, "metal"))
    if bid in (193, 194, 195, 196, 197):
        dmap = {193: 1, 194: 2, 195: 3, 196: 4, 197: 5}
        w = dmap[bid]
        part_m = "top" if (meta & 8) else "bottom"
        part_18 = "upper" if (meta & 8) else "lower"
        return all6(FaceSpec(_c(f"{WOOD_MOD[w]}_door_{part_m}", f"door_{WOOD_18[w]}_{part_18}"), TEX_FLAG_CUTOUT, "wood"))
    if bid == 152:
        return all6(FaceSpec(_c("redstone_block"), 0, "gem"))
    if bid == 153:
        return all6(FaceSpec(_c("nether_quartz_ore", "quartz_ore"), 0, "ore_gem"))
    if bid == 155:
        if meta == 1:
            return top_side(FaceSpec(_c("chiseled_quartz_block_top", "quartz_block_chiseled_top"), 0, "polished"),
                            FaceSpec(_c("chiseled_quartz_block", "quartz_block_chiseled"), 0, "polished"))
        if meta == 2:
            return top_side(FaceSpec(_c("quartz_pillar_top", "quartz_block_lines_top"), 0, "polished"),
                            FaceSpec(_c("quartz_pillar", "quartz_block_lines"), 0, "polished"))
        return all6(FaceSpec(_c("quartz_block_top"), 0, "polished"))
    if bid == 156:
        return all6(FaceSpec(_c("quartz_block_top"), 0, "polished"))
    if bid == 159:
        c = meta & 15
        return all6(FaceSpec(_c(f"{COLORS_MOD[c]}_terracotta", f"hardened_clay_stained_{COLORS_18[c]}"), 0, "stone"))
    if bid == 160:
        c = meta & 15
        return all6(FaceSpec(_c(f"{COLORS_MOD[c]}_stained_glass", f"glass_{COLORS_18[c]}"), TEX_FLAG_TRANSLUCENT, "glass"))
    if bid == 161:
        w = 4 + (meta & 1)
        return all6(FaceSpec(_c(f"{WOOD_MOD[w]}_leaves", f"leaves_{WOOD_18[w]}"), TEX_FLAG_CUTOUT | TEX_FLAG_BIOME_TINT | TEX_FLAG_WIND_SWAY, "foliage"))
    if bid == 162:
        w = 4 + (meta & 1)
        return top_side(FaceSpec(_c(f"{WOOD_MOD[w]}_log_top", f"log_{WOOD_18[w]}_top"), 0, "wood"),
                        FaceSpec(_c(f"{WOOD_MOD[w]}_log", f"log_{WOOD_18[w]}"), 0, "bark"))
    if bid == 165:
        return all6(FaceSpec(_c("slime_block", "slime"), TEX_FLAG_TRANSLUCENT, "glass"))
    if bid == 168:
        if meta == 1:
            return all6(FaceSpec(_c("prismarine_bricks"), 0, "polished"))
        if meta == 2:
            return all6(FaceSpec(_c("dark_prismarine", "prismarine_dark"), 0, "polished"))
        return all6(FaceSpec(_c("prismarine"), 0, "stone"))
    if bid == 169:
        return all6(FaceSpec(_c("sea_lantern"), TEX_FLAG_EMISSIVE, "emissive"))
    if bid == 170:
        return top_side(FaceSpec(_c("hay_block_top"), 0, "matte"), FaceSpec(_c("hay_block_side"), 0, "matte"))
    if bid == 171:
        c = meta & 15
        return all6(FaceSpec(_c(f"{COLORS_MOD[c]}_wool", f"wool_colored_{COLORS_18[c]}"), 0, "cloth"))
    if bid == 172:
        return all6(FaceSpec(_c("terracotta", "hardened_clay"), 0, "stone"))
    if bid == 173:
        return all6(FaceSpec(_c("coal_block"), 0, "stone"))
    if bid == 174:
        return all6(FaceSpec(_c("packed_ice", "ice_packed"), 0, "ice"))
    if bid == 175:
        sub = meta & 7
        is_top = (meta & 8) != 0
        if sub == 0:
            tex = _c("sunflower_front", "sunflower_top", "double_plant_sunflower_front") if is_top else _c("sunflower_bottom", "double_plant_sunflower_bottom")
            return all6(FaceSpec(tex, TEX_FLAG_CUTOUT | TEX_FLAG_WIND_SWAY, "foliage"))
        if sub == 1:
            tex = _c("lilac_top", "double_plant_syringa_top") if is_top else _c("lilac_bottom", "double_plant_syringa_bottom")
            return all6(FaceSpec(tex, TEX_FLAG_CUTOUT | TEX_FLAG_WIND_SWAY, "foliage"))
        if sub == 3:
            tex = _c("large_fern_top", "double_plant_fern_top") if is_top else _c("large_fern_bottom", "double_plant_fern_bottom")
            return all6(FaceSpec(tex, TEX_FLAG_CUTOUT | TEX_FLAG_BIOME_TINT | TEX_FLAG_WIND_SWAY, "foliage"))
        if sub == 4:
            tex = _c("rose_bush_top", "double_plant_rose_top") if is_top else _c("rose_bush_bottom", "double_plant_rose_bottom")
            return all6(FaceSpec(tex, TEX_FLAG_CUTOUT | TEX_FLAG_WIND_SWAY, "foliage"))
        if sub == 5:
            tex = _c("peony_top", "double_plant_paeonia_top") if is_top else _c("peony_bottom", "double_plant_paeonia_bottom")
            return all6(FaceSpec(tex, TEX_FLAG_CUTOUT | TEX_FLAG_WIND_SWAY, "foliage"))
        tex = _c("tall_grass_top", "double_plant_grass_top") if is_top else _c("tall_grass_bottom", "double_plant_grass_bottom")
        return all6(FaceSpec(tex, TEX_FLAG_CUTOUT | TEX_FLAG_BIOME_TINT | TEX_FLAG_WIND_SWAY, "foliage"))
    if bid == 179:
        return top_side(FaceSpec(_c("red_sandstone_top"), 0, "stone"), FaceSpec(_c("red_sandstone", "red_sandstone_normal"), 0, "stone"))
    if bid in (176, 177):  # banners
        return top_bot_side(
            FaceSpec(_c("white_wool", "wool_colored_white"), 0, "cloth"),
            FaceSpec(_c("oak_planks", "planks_oak"), 0, "wood"),
            FaceSpec(_c("white_wool", "wool_colored_white"), 0, "cloth"),
        )
    if bid in (180, 181, 182):
        return all6(FaceSpec(_c("red_sandstone", "red_sandstone_normal"), 0, "stone"))
    # Default safe stone/cobble fallback for obscure redstone/rail/technical blocks so ZERO 1x1 remains
    return all6(FaceSpec(_c("stone", "cobblestone"), 0, "stone"))


class ZipPackIndex:
    def __init__(self, path: str, label: str):
        self.path = path
        self.label = label
        self.zf = zipfile.ZipFile(path, "r")
        self.by_stem: dict[str, str] = {}
        self.normals: dict[str, str] = {}
        self.specs: dict[str, str] = {}
        self.entities: dict[str, str] = {}
        self.mcmeta: dict[str, str] = {}
        for info in self.zf.infolist():
            n = info.filename.replace("\\", "/")
            nl = n.lower()
            if nl.endswith(".png.mcmeta") and ("/textures/block/" in nl or "/textures/blocks/" in nl):
                stem = os.path.basename(nl)[:-len(".png.mcmeta")]
                if stem not in self.mcmeta:
                    self.mcmeta[stem] = n
                continue
            if not nl.endswith(".png"):
                continue
            if "/textures/entity/" in nl:
                rel = nl.split("/textures/entity/", 1)[1][:-4]
                if rel not in self.entities:
                    self.entities[rel] = n
                continue
            if "/textures/block/" not in nl and "/textures/blocks/" not in nl:
                continue
            # Skip mipmap/sub-overlays unless direct name
            base = os.path.basename(nl)[:-4]
            if base.endswith("_n"):
                stem = base[:-2]
                if stem not in self.normals:
                    self.normals[stem] = n
            elif base.endswith("_s"):
                stem = base[:-2]
                if stem not in self.specs:
                    self.specs[stem] = n
            else:
                if base not in self.by_stem:
                    self.by_stem[base] = n

    def read_rgba(self, member: str, crop_square: bool = True) -> np.ndarray:
        with self.zf.open(member, "r") as fp:
            img = Image.open(fp).convert("RGBA")
        if crop_square and img.height > img.width and img.height % img.width == 0:
            img = img.crop((0, 0, img.width, img.width))
        elif crop_square and img.height != img.width:
            side = min(img.width, img.height)
            img = img.crop((0, 0, side, side))
        return np.array(img, dtype=np.uint8, copy=True)

    def read_mcmeta_frametime(self, stem: str, fallback: int) -> int:
        m = self.mcmeta.get(stem)
        if not m:
            return fallback
        try:
            with self.zf.open(m, "r") as fp:
                data = json.loads(fp.read().decode("utf-8", "replace"))
            ft = int(data.get("animation", {}).get("frametime", fallback))
            return max(1, min(60, ft))
        except Exception:
            return fallback

    def extract_virtual_textures(self) -> dict[str, np.ndarray]:
        virt: dict[str, np.ndarray] = {}
        for kind in ("normal", "ender", "trapped"):
            m = self.entities.get(f"chest/{kind}")
            if not m:
                continue
            with self.zf.open(m, "r") as fp:
                img = Image.open(fp).convert("RGBA")
            s = max(1, img.width // 64)
            def box(x: int, y: int, w: int, h: int) -> Image.Image:
                return img.crop((x * s, y * s, (x + w) * s, (y + h) * s))
            # Handle both modern 1.15+ (outer lid top at (28,0,14,14), lid flipped) and 1.8.9 chest atlases
            is_modern = (img.width == img.height and kind in ("normal", "ender", "trapped"))
            top_im = box(28, 0, 14, 14).transpose(Image.Transpose.FLIP_TOP_BOTTOM) if is_modern else box(14, 0, 14, 14)
            if is_modern:
                # 1.15+ chest atlas stores lid vertically flipped: lid front at (14,14,14,5), body front at (14,33,14,10)
                lid_f = box(14, 14, 14, 5).transpose(Image.Transpose.FLIP_TOP_BOTTOM)
                body_f = box(14, 33, 14, 10).transpose(Image.Transpose.FLIP_TOP_BOTTOM)
                lid_s = box(0, 14, 14, 5).transpose(Image.Transpose.FLIP_TOP_BOTTOM)
                body_s = box(0, 33, 14, 10).transpose(Image.Transpose.FLIP_TOP_BOTTOM)
            else:
                lid_f = box(14, 14, 14, 5)
                body_f = box(14, 33, 14, 10)
                lid_s = box(0, 14, 14, 5)
                body_s = box(0, 33, 14, 10)
            front_im = Image.new("RGBA", (14 * s, 14 * s))
            front_im.paste(lid_f, (0, 0))
            front_im.paste(body_f, (0, 4 * s))
            latch = box(1, 1, 2, 4)
            front_im.paste(latch, (6 * s, 3 * s), latch)
            side_im = Image.new("RGBA", (14 * s, 14 * s))
            side_im.paste(lid_s, (0, 0))
            side_im.paste(body_s, (0, 4 * s))
            virt[f"__chest_{kind}_top__"] = np.array(top_im, dtype=np.uint8, copy=True)
            virt[f"__chest_{kind}_front__"] = np.array(front_im, dtype=np.uint8, copy=True)
            virt[f"__chest_{kind}_side__"] = np.array(side_im, dtype=np.uint8, copy=True)
        sk_m = self.entities.get("skeleton/skeleton")
        if sk_m:
            with self.zf.open(sk_m, "r") as fp:
                sk = Image.open(fp).convert("RGBA")
            s = max(1, sk.width // 64)
            virt["__skull_front__"] = np.array(sk.crop((8 * s, 8 * s, 16 * s, 16 * s)), dtype=np.uint8, copy=True)
            virt["__skull_side__"] = np.array(sk.crop((0 * s, 8 * s, 8 * s, 16 * s)), dtype=np.uint8, copy=True)
            virt["__skull_top__"] = np.array(sk.crop((8 * s, 0 * s, 16 * s, 8 * s)), dtype=np.uint8, copy=True)
        fp_m = self.by_stem.get("flower_pot")
        if fp_m:
            with self.zf.open(fp_m, "r") as fp:
                pot = Image.open(fp).convert("RGBA")
            s = max(1, pot.width // 64)
            virt["__flower_pot_wall__"] = np.array(pot.crop((20 * s, 40 * s, 44 * s, 64 * s)), dtype=np.uint8, copy=True)
        return virt


def resize_rgba(arr: np.ndarray, res: int, is_normal: bool = False) -> np.ndarray:
    if arr.shape[0] == res and arr.shape[1] == res:
        return arr.copy()
    img = Image.fromarray(arr, mode="RGBA")
    resample = Image.Resampling.NEAREST if (arr.shape[0] <= 16 and res >= 64) else Image.Resampling.LANCZOS
    # Actually Lanczos looks blurry on 16x16 vanilla fallbacks; use nearest for 16px, Lanczos otherwise!
    img = img.resize((res, res), resample=resample)
    out = np.asarray(img, dtype=np.uint8).copy()
    if is_normal:
        # Renormalize tangent XY vector
        nx = (out[:, :, 0].astype(np.float32) / 127.5) - 1.0
        ny = (out[:, :, 1].astype(np.float32) / 127.5) - 1.0
        l2 = nx * nx + ny * ny
        over = l2 > 0.99
        if np.any(over):
            inv = 0.99 / np.sqrt(l2[over] + 1e-6)
            nx[over] *= inv
            ny[over] *= inv
            out[:, :, 0] = np.clip((nx + 1.0) * 127.5, 0, 255).astype(np.uint8)
            out[:, :, 1] = np.clip((ny + 1.0) * 127.5, 0, 255).astype(np.uint8)
    return out


def synthesize_normal_ao_height(albedo: np.ndarray, strength: float = 2.2) -> np.ndarray:
    rgb = albedo[:, :, :3].astype(np.float32) / 255.0
    luma = 0.2126 * rgb[:, :, 0] + 0.7152 * rgb[:, :, 1] + 0.0722 * rgb[:, :, 2]
    # Seamless wrap padding for Sobel derivatives
    p = np.pad(luma, 1, mode="wrap")
    gx = (p[:-2, 2:] + 2.0 * p[1:-1, 2:] + p[2:, 2:]) - (p[:-2, :-2] + 2.0 * p[1:-1, :-2] + p[2:, :-2])
    gy = (p[2:, :-2] + 2.0 * p[2:, 1:-1] + p[2:, 2:]) - (p[:-2, :-2] + 2.0 * p[:-2, 1:-1] + p[:-2, 2:])
    nx = -gx * strength
    ny = gy * strength  # OpenGL tangent Y+ up
    nz = np.ones_like(nx)
    inv_len = 1.0 / np.sqrt(nx * nx + ny * ny + nz * nz + 1e-6)
    nx *= inv_len
    ny *= inv_len
    # Local cavity AO from luminance relative to neighborhood mean
    mean4 = 0.25 * (p[:-2, 1:-1] + p[2:, 1:-1] + p[1:-1, :-2] + p[1:-1, 2:])
    ao = np.clip(0.86 + (luma - mean4) * 1.4, 0.35, 1.0)
    out = np.empty_like(albedo)
    out[:, :, 0] = np.clip((nx * 0.5 + 0.5) * 255.0, 0, 255).astype(np.uint8)
    out[:, :, 1] = np.clip((ny * 0.5 + 0.5) * 255.0, 0, 255).astype(np.uint8)
    out[:, :, 2] = np.clip(ao * 255.0, 0, 255).astype(np.uint8)
    out[:, :, 3] = np.clip(luma * 255.0, 0, 255).astype(np.uint8)
    return out


def default_spec_for_material(albedo: np.ndarray, mat: str) -> np.ndarray:
    h, w, _ = albedo.shape
    out = np.zeros((h, w, 4), dtype=np.uint8)
    # Channels: R=smoothness(0..255), G=F0/metal(0..255), B=porosity/SSS, A=emissive_norm(0=none, 255=max)
    defaults = {
        "matte":      (35,  10,  20,   0),
        "dirt":       (28,  10,  40,   0),
        "sand":       (45,  12,  30,   0),
        "bark":       (40,  10,  15,   0),
        "wood":       (65,  12,  10,   0),
        "stone":      (58,  14,  20,   0),
        "polished":   (175, 22,   0,   0),
        "cloth":      (20,  10,  50,   0),
        "snow":       (110, 14, 140,   0),
        "ice":        (235, 20,  80,   0),
        "glass":      (245, 25,   0,   0),
        "water":      (248, 18,   0,   0),
        "foliage":    (48,  10, 165,   0),
        "metal":      (200, 232,  0,   0),
        "metal_gold": (215, 240,  0,   0),
        "gem":        (230, 110,  0,   0),
        "ore_iron":   (70,  18,  15,   0),
        "ore_gold":   (85,  22,  15,   0),
        "ore_gem":    (95,  30,  15,   0),
        "emissive":   (90,  16,   0, 210),
        "lava":       (120, 14,   0, 245),
    }
    r, g, b, a = defaults.get(mat, (45, 10, 20, 0))
    out[:, :, 0] = r
    out[:, :, 1] = g
    out[:, :, 2] = b
    out[:, :, 3] = a
    # Subtle micro-variation from albedo luminance for dielectric materials
    rgb = albedo[:, :, :3].astype(np.float32) / 255.0
    luma = 0.2126 * rgb[:, :, 0] + 0.7152 * rgb[:, :, 1] + 0.0722 * rgb[:, :, 2]
    if mat in ("stone", "polished", "wood", "bark", "dirt", "sand"):
        out[:, :, 0] = np.clip(r + (luma - 0.5) * 40.0, 8, 245).astype(np.uint8)
    elif mat in ("ore_iron", "ore_gold", "ore_gem"):
        sat = np.max(rgb, axis=2) - np.min(rgb, axis=2)
        shiny = (sat > 0.16) | (luma > 0.62)
        out[shiny, 0] = 210
        out[shiny, 1] = 235 if mat != "ore_gem" else 90
        if mat == "ore_gem":
            out[shiny, 3] = 55
    elif mat == "emissive":
        out[:, :, 3] = np.clip((luma ** 1.15) * 255.0, 0, 255).astype(np.uint8)
    elif mat == "lava":
        out[:, :, 3] = np.clip((0.55 + luma * 0.65) * 255.0, 110, 255).astype(np.uint8)
    return out


def normalize_labpbr_spec(spec: np.ndarray, mat: str) -> np.ndarray:
    """Convert LabPBR 1.3 emissive alpha (255 = NO emission, 0..254 = emissive) to 0..255 linear emissive."""
    out = spec.copy()
    raw_a = out[:, :, 3]
    em = np.where(raw_a >= 255, 0, raw_a).astype(np.uint8)
    if mat in ("lava", "emissive") and np.max(em) < 40:
        em[:] = 210 if mat == "emissive" else 245
    out[:, :, 3] = em
    return out


def find_texture(packs: list[ZipPackIndex], candidates: list[str]):
    for pi, pack in enumerate(packs):
        for cand in candidates:
            if cand in pack.by_stem:
                return pi, pack, cand, pack.by_stem[cand]
    return None


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--packs", nargs="+", required=True, help="Prioritized pack zip/jar paths (highest priority first)")
    parser.add_argument("--res", type=int, default=128, choices=[32, 64, 128, 256, 512])
    parser.add_argument("--out", required=True, help="Output .ss2pack path")
    parser.add_argument("--report", default="", help="Optional JSON report path")
    args = parser.parse_args()

    packs = [ZipPackIndex(p, os.path.basename(p)) for p in args.packs]
    res = args.res

    # Cache compiled unique layers keyed by (pack_idx, stem, overlay_stem, flags_mask, mat)
    layer_cache: dict[tuple, int] = {}
    layers_albedo: list[np.ndarray] = []
    layers_normal: list[np.ndarray] = []
    layers_spec: list[np.ndarray] = []
    anims: list[tuple[int, int, int, int]] = []  # (base_layer, frame_count, frametime_ticks, flags)
    virtual_textures: dict[str, tuple[int, np.ndarray]] = {}
    for pi, pack in enumerate(packs):
        for vname, varr in pack.extract_virtual_textures().items():
            if vname not in virtual_textures:
                virtual_textures[vname] = (pi, varr)

    table = [(0xFFFF, 0)] * (4096 * 6)
    hit_by_pack = [0] * len(packs)
    normals_native = 0
    normals_synth = 0
    specs_native = 0
    specs_synth = 0
    unmapped = 0

    unique_hits_by_pack = [0] * len(packs)

    def push_single_layer(albedo: np.ndarray, pack: ZipPackIndex, stem: str, fs: FaceSpec, ov_found, flags: int) -> int:
        nonlocal normals_native, normals_synth, specs_native, specs_synth
        albedo = resize_rgba(albedo, res, is_normal=False)
        if (flags & TEX_FLAG_GRASS_SIDE_OVERLAY) != 0:
            top_strip = albedo[: max(1, res // 3), :, :3].astype(np.float32)
            already_green = float(np.mean(top_strip[:, :, 1] - top_strip[:, :, 0])) > 14.0
            if ov_found is not None and not already_green:
                ov_rgba = resize_rgba(ov_found[1].read_rgba(ov_found[3], crop_square=True), res, is_normal=False)
                albedo[:, :, 3] = ov_rgba[:, :, 3]
            else:
                flags &= ~TEX_FLAG_GRASS_SIDE_OVERLAY
                albedo[:, :, 3] = 255
        elif (flags & TEX_FLAG_CUTOUT) == 0 and (flags & TEX_FLAG_TRANSLUCENT) == 0:
            albedo[:, :, 3] = 255

        if stem in pack.normals:
            nrm = resize_rgba(pack.read_rgba(pack.normals[stem], crop_square=True), res, is_normal=True)
            normals_native += 1
        else:
            strength = 1.6 if fs.material in ("wood", "cloth", "snow") else (2.4 if fs.material in ("stone", "cobble", "bark", "dirt") else 1.2)
            nrm = synthesize_normal_ao_height(albedo, strength=strength)
            normals_synth += 1

        if stem in pack.specs:
            spc = resize_rgba(pack.read_rgba(pack.specs[stem], crop_square=True), res, is_normal=False)
            spc = normalize_labpbr_spec(spc, fs.material)
            specs_native += 1
        else:
            spc = default_spec_for_material(albedo, fs.material)
            specs_synth += 1

        layer_idx = len(layers_albedo)
        if layer_idx >= 1024:
            return len(layers_albedo) - 1
        layers_albedo.append(albedo)
        layers_normal.append(nrm)
        layers_spec.append(spc)
        return layer_idx

    def get_or_add_layer(fs: FaceSpec) -> tuple[int, int]:
        nonlocal unmapped
        # Virtual entity-cropped textures (chests, skulls)
        if fs.candidates and fs.candidates[0] in virtual_textures:
            vname = fs.candidates[0]
            pi, varr = virtual_textures[vname]
            key = (pi, vname, None, fs.flags & (TEX_FLAG_GRASS_SIDE_OVERLAY | TEX_FLAG_CUTOUT), fs.material)
            if key in layer_cache:
                return layer_cache[key], fs.flags
            hit_by_pack[pi] += 1
            unique_hits_by_pack[pi] += 1
            flags = fs.flags
            lid = push_single_layer(varr, packs[pi], vname, fs, None, flags)
            layer_cache[key] = lid
            return lid, flags

        found = find_texture(packs, fs.candidates)
        if found is None:
            unmapped += 1
            return 0, fs.flags
        pi, pack, stem, member = found
        hit_by_pack[pi] += 1
        ov_key = None
        ov_found = None
        if fs.overlay_candidates:
            ov_found = find_texture(packs, fs.overlay_candidates)
            if ov_found is not None:
                ov_key = (ov_found[0], ov_found[2])
        key = (pi, stem, ov_key, fs.flags & (TEX_FLAG_GRASS_SIDE_OVERLAY | TEX_FLAG_CUTOUT), fs.material)
        if key in layer_cache:
            return layer_cache[key], fs.flags

        unique_hits_by_pack[pi] += 1
        flags = fs.flags

        # Check animated flipbook strip
        if stem in ANIMATED_STEMS and len(anims) < 16:
            strip = pack.read_rgba(member, crop_square=False)
            sh, sw, _ = strip.shape
            n_frames = min(32, sh // sw) if sw > 0 and sh >= sw * 2 else 1
            if n_frames >= 2 and len(layers_albedo) + n_frames < 1024:
                base_layer = len(layers_albedo)
                def_ft, aflags = ANIMATED_STEMS[stem]
                ft = pack.read_mcmeta_frametime(stem, def_ft)
                if stem == "prismarine":
                    ft = 40  # gentle visual pulse instead of 15s wait
                for fi in range(n_frames):
                    frame_arr = strip[fi * sw : (fi + 1) * sw, :sw, :]
                    push_single_layer(frame_arr, pack, stem, fs, ov_found, flags)
                anims.append((base_layer, n_frames, ft, aflags))
                layer_cache[key] = base_layer
                return base_layer, flags

        albedo = pack.read_rgba(member, crop_square=True)
        if (flags & TEX_FLAG_GRASS_SIDE_OVERLAY) != 0:
            top_strip = albedo[: max(1, albedo.shape[0] // 3), :, :3].astype(np.float32)
            already_green = float(np.mean(top_strip[:, :, 1] - top_strip[:, :, 0])) > 14.0
            if ov_found is None or already_green:
                flags &= ~TEX_FLAG_GRASS_SIDE_OVERLAY
        layer_idx = push_single_layer(albedo, pack, stem, fs, ov_found, fs.flags)
        layer_cache[key] = layer_idx
        return layer_idx, flags

    # Populate all 1.8.9 block states (id 0..255, meta 0..15)
    for bid in range(256):
        for meta in range(16):
            state = (bid << 4) | meta
            specs = block_face_specs(bid, meta)
            if not specs:
                continue
            for f in range(6):
                lid, fl = get_or_add_layer(specs[f])
                table[state * 6 + f] = (lid, fl)

    layer_count = len(layers_albedo)
    os.makedirs(os.path.dirname(args.out) or ".", exist_ok=True)
    tmp = args.out + ".tmp"
    with open(tmp, "wb") as fp:
        fp.write(struct.pack("<4sIII", MAGIC, VERSION, res, layer_count))
        for lid, fl in table:
            fp.write(struct.pack("<HH", lid, fl))
        fp.write(struct.pack("<I", len(anims)))
        for base_l, nf, ft, aflags in anims:
            fp.write(struct.pack("<HHHH", base_l, nf, ft, aflags))
        for i in range(layer_count):
            fp.write(layers_albedo[i].tobytes())
            fp.write(layers_normal[i].tobytes())
            fp.write(layers_spec[i].tobytes())
    os.replace(tmp, args.out)

    fsize_mb = os.path.getsize(args.out) / 1048576.0
    summary = {
        "out": args.out,
        "version": VERSION,
        "res": res,
        "layers": layer_count,
        "anims": [{"base": b, "frames": nf, "frametime": ft, "flags": af} for b, nf, ft, af in anims],
        "size_mb": round(fsize_mb, 2),
        "primary_unique": unique_hits_by_pack[0],
        "gap_fill_unique": sum(unique_hits_by_pack[1:-1]) if len(packs) > 2 else 0,
        "vanilla_unique": unique_hits_by_pack[-1] if len(packs) > 1 else 0,
        "normals_native": normals_native,
        "normals_synth": normals_synth,
        "specs_native": specs_native,
        "specs_synth": specs_synth,
        "unmapped_faces": unmapped,
        "packs": [{"label": p.label, "unique_layers": unique_hits_by_pack[i], "face_hits": hit_by_pack[i]} for i, p in enumerate(packs)],
    }
    print(json.dumps(summary, indent=2))
    if args.report:
        with open(args.report, "w") as rf:
            json.dump(summary, rf, indent=2)
    return 0


if __name__ == "__main__":
    sys.exit(main())
