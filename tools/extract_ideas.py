#!/usr/bin/env python3
"""Mine all rows in data/modrinth_catalog.sqlite into data/modrinth_scan_summary.json and IDEAS.md."""

import argparse
import datetime
import json
import os
import re
import sqlite3
import sys
from collections import Counter

# (idea_id, category, title, regex_pattern, cross_game_ref, uhd605_strategy, status)
IDEA_SPECS = [
    # --- 1. Lighting & Shadows ---
    ("LGT-01", "Lighting & Shadows", "Smooth 4-corner vertex ambient occlusion (AO) with diagonal flip", r"\b(ambient occlusion|smooth lighting|ssao|rtao|cavity)\b", "Minecraft/Vintage Story", "CPU vertex AO (free GPU cost)", "DONE (Phase 1)"),
    ("LGT-02", "Lighting & Shadows", "Warm flickering 2700K torch/lava/lantern blocklight", r"\b(warm light|colored light|torch light|flicker|dynamic light)\b", "Skyrim/Valheim", "Shader flicker sin/cos + blk^2.15", "DONE (Phase 1)"),
    ("LGT-03", "Lighting & Shadows", "Handheld dynamic light (torch/lantern/glowing items in hand & dropped)", r"\b(dynamic light|lambdynamiclights|hold.*torch|hand.*light|lucid)\b", "Skyrim/BotW", "1-2 analytic point lights in FS (~0.1ms)", "PLANNED (M4)"),
    ("LGT-04", "Lighting & Shadows", "Colored blocklight propagation (redstone/soul/sea lantern/stained glass tint)", r"\b(colored lighting|rgb light|radiance|shimmer|coloured light)\b", "Teardown/Terraria", "4-bit R/G/B/Sky nibbles or 8 sparse lights", "PLANNED (M4)"),
    ("LGT-05", "Lighting & Shadows", "Single-cascade sun shadow map (1024x1024 PCF/VSM)", r"\b(shadow map|real.?time shadow|sun shadow|soft shadow|contact shadow)\b", "Valheim/BotW", "1024px D16 depth cascade around player (~0.8ms)", "PLANNED (M5)"),
    ("LGT-06", "Lighting & Shadows", "Screen-space contact shadows under foliage, fences & feet", r"\b(contact shadow|micro shadow|ground shadow|entity shadow)\b", "RDR2/Enshrouded", "Blob + 4-tap depth raymarch near eye", "PLANNED (M5)"),
    ("LGT-07", "Lighting & Shadows", "Volumetric god rays / crepuscular light shafts through trees & caves", r"\b(god.?ray|light shaft|volumetric light|crepuscular|sunbeam)\b", "BotW/Valheim/Skyrim", "Half-res radial sun blur (4-6 taps, ~0.4ms)", "PLANNED (M5)"),
    ("LGT-08", "Lighting & Shadows", "HDR bloom around torches, lava, sun & glowing ores", r"\b(bloom|glow|hdr|emissive|halo|glare)\b", "Subnautica/Enshrouded", "Quarter-res 2-pass separable Kawase bloom", "PLANNED (M4)"),
    ("LGT-09", "Lighting & Shadows", "Eye adaptation / auto-exposure between sunny outdoors & dark caves", r"\b(exposure|auto.?exposure|eye adapt|adaptation|tonemap|aces)\b", "Source/RDR2/Skyrim", "ACES filmic done; add slow skylight lerp", "PARTIAL (Phase 1 ACES)"),
    ("LGT-10", "Lighting & Shadows", "Emissive ore veins, eyes, runes, armor trims & potion glow", r"\b(emissive|glowing ore|glowing eye|bioluminesc)\b", "Subnautica/Hytale", "LabPBR spec.a + HDR threshold", "DONE (Phase 1 ores)"),
    ("LGT-11", "Lighting & Shadows", "Cave bounce light & skylight bleeding past archways", r"\b(global illumination|gi\b|bounce light|indirect light|radiosity)\b", "Enshrouded/Teardown", "Hemisphere sky/ground bounce + BFS sky", "DONE (Phase 1 hemi)"),
    ("LGT-12", "Lighting & Shadows", "Subsurface scattering (SSS) backlit leaves, grass & snow", r"\b(subsurface|sss\b|translucen|backlit|foliage light)\b", "BotW/RDR2", "Wrap Lambert + view-backlit pow3 term", "DONE (Phase 1)"),
    ("LGT-13", "Lighting & Shadows", "Fake moonlit silver rim-light on night silhouettes", r"\b(moonlight|night light|rim light|night vision|darkness)\b", "Skyrim/Valheim", "Night hemisphere + Fresnel moon rim", "PARTIAL (Phase 1)"),
    ("LGT-14", "Lighting & Shadows", "Stained-glass colored light shafts / tinted shadows", r"\b(stained glass|tinted light|colored shadow|caustic)\b", "Skyrim/Vintage Story", "Analytic tinted projection below stained panes", "PLANNED (M5)"),
    ("LGT-15", "Lighting & Shadows", "True pitch-black deep caves with subtle bioluminescent fungus/dust", r"\b(true darkness|darker cave|deep dark|pitch black)\b", "Vintage Story/Valheim", "Lower cave ambient floor + firefly/spore glow", "PLANNED (M4)"),
    ("LGT-16", "Lighting & Shadows", "Lightning flash world illumination + delayed thunder", r"\b(lightning|thunder|storm light|flash)\b", "RDR2/BotW", "Transient directional light pulse + shadow flip", "PLANNED (M5)"),
    ("LGT-17", "Lighting & Shadows", "Screen-space reflections / cubemap sky specular on wet stone & metal", r"\b(reflection|ssr\b|cubemap|glossy|mirror)\b", "RDR2/Source", "Analytic sky env + puddle Fresnel", "PARTIAL (Phase 1 env)"),
    ("LGT-18", "Lighting & Shadows", "Color grading & LUT mood shift per biome/dimension/time", r"\b(color grad|lut\b|cinematic|palette|vibran|filmic)\b", "BotW/RDR2/Skyrim", "3-way lift/gamma/gain uniform (0.01ms)", "PLANNED (M4)"),

    # --- 2. PBR & Material Realism ---
    ("PBR-01", "PBR & Materials", "Full LabPBR 1.3 albedo + normal + AO + height + smoothness + F0 + emissive", r"\b(labpbr|pbr\b|normal map|specular|roughness|metallic)\b", "Enshrouded/Modern AAA", "DXT5/BC7 GL_TEXTURE_2D_ARRAY + GGX", "DONE (Phase 1)"),
    ("PBR-02", "PBR & Materials", "GPU-compressed BC3/DXT5 & BC7 mipmapped texture arrays w/ disk cache", r"\b(mipmap|anisotrop|texture.*opt|compress|vram|ktx)\b", "Source/Modern AAA", "DXT5 + 8x aniso + on-disk compressed cache", "DONE (Phase 1)"),
    ("PBR-03", "PBR & Materials", "Distance-faded normal relief preventing far-field shimmer", r"\b(anti.?alias|shimmer|moire|sharpen|mip bias)\b", "RDR2/Modern AAA", "Smooth nFade 12..100m", "DONE (Phase 1)"),
    ("PBR-04", "PBR & Materials", "Parallax occlusion mapping (POM) on close-up stone, brick & planks", r"\b(parallax|pom\b|depth.*map|height.*map|bump)\b", "Skyrim/Teardown", "4-6 step cheap POM only within 10m (optional)", "OPTIONAL (M4)"),
    ("PBR-05", "PBR & Materials", "Dynamic rain wetness (darker albedo, high smoothness, puddle masks)", r"\b(puddle|wetness|wet surface|rain.*reflect|slick)\b", "RDR2/Driveclub/BotW", "Noise puddle mask on +Y faces during rain", "PLANNED (M5)"),
    ("PBR-06", "PBR & Materials", "Connected textures (CTM) for glass, bookshelves, sandstone & planks", r"\b(connected texture|ctm\b|continuity|fusion|borderless glass)\b", "Vintage Story/Terraria", "Neighbor bitmask layer selector in mesher", "PLANNED (M3)"),
    ("PBR-07", "PBR & Materials", "Randomized tile rotation / natural variation on grass, dirt, stone, sand", r"\b(random.*texture|variat|tile break|repeat|alternate)\b", "BotW/Vintage Story", "Per-voxel hash rotation/flip (breaks tiling)", "PLANNED (M3)"),
    ("PBR-08", "PBR & Materials", "Grass/dirt/sand overlay transitions & edge fringes (Better Grass)", r"\b(better grass|fast better grass|dirt path|edge blend|transition)\b", "BotW/Valheim", "Biome overlay mask in grass side alpha", "DONE (Phase 1 side)"),
    ("PBR-09", "PBR & Materials", "Moss, snow & frost accumulation overlays on exposed top faces", r"\b(snow.*layer|frost|mossy|overgrown|accumulation|icicle)\b", "Skyrim/RDR2", "Procedural noise snow/moss blend on +Y in cold/rain", "PLANNED (M5)"),
    ("PBR-10", "PBR & Materials", "Animated block textures (water, lava, fire, prismarine, sea lantern, portal)", r"\b(animated texture|flipbook|flowing lava|animated block|portal texture)\b", "Minecraft/Hytale", "Multi-frame layer interpolation or UV scroll", "PARTIAL (Phase 1 water)"),
    ("PBR-11", "PBR & Materials", "Detail micro-noise breakup on large flat surfaces", r"\b(micro.?detail|detail noise|grime|weathering|wear)\b", "Source/RDR2", "1 cheap world-space noise mul in FS", "PLANNED (M3)"),
    ("PBR-12", "PBR & Materials", "Fresnel metallic glint on diamond/gold/iron ores & tools", r"\b(metallic|gold|ore glint|sparkle|shine)\b", "Vintage Story/Deep Rock", "LabPBR F0 + GGX specular", "DONE (Phase 1)"),
    ("PBR-13", "PBR & Materials", "Block cracking / progressive damage decal overlay with debris chips", r"\b(break.*overlay|crack|mining.*anim|damage.*texture)\b", "Teardown/Rust", "Multi-stage crack decal + chip burst", "PLANNED (M6)"),
    ("PBR-14", "PBR & Materials", "HD entity, armor, tool & item textures matched to world pack", r"\b(3d item|hd item|armor texture|realistic item|equipment)\b", "Skyrim/Enshrouded", "Load pack items/entities into PBR atlas", "PLANNED (M4)"),

    # --- 3. Sky, Atmosphere & Clouds ---
    ("SKY-01", "Sky & Atmosphere", "Rayleigh/Mie physical atmospheric sky gradient (day/golden/night)", r"\b(atmospher|rayleigh|mie|sky.*grad|sunset|golden hour)\b", "BotW/RDR2", "Analytic FS sky dome at z=0", "DONE (Phase 1)"),
    ("SKY-02", "Sky & Atmosphere", "Soft animated multi-layer procedural clouds lit by sun & sunset", r"\b(volumetric cloud|realistic cloud|better cloud|fluffy cloud|cloud)\b", "BotW/RDR2/Valheim", "4-octave fBm cloud deck in sky FS", "DONE (Phase 1)"),
    ("SKY-03", "Sky & Atmosphere", "True 3D volumetric / layered voxel cloud slabs with shadows", r"\b(3d cloud|cloud layer|simple cloud|cloud shadow)\b", "TotK/Enshrouded", "Low-slice layered quads + cloud shadow noise", "PLANNED (M5)"),
    ("SKY-04", "Sky & Atmosphere", "Sun disk, Mie halo, lens flare & subtle sun corona", r"\b(sun flare|lens flare|realistic sun|cubic sun|sun halo)\b", "RDR2/Subnautica", "Sky disk + occluded additive flare quad", "PARTIAL (Phase 1 disk)"),
    ("SKY-05", "Sky & Atmosphere", "Moon phases, soft lunar halo & faint Milky Way nebula band", r"\b(moon phase|milky way|galaxy|nebula|night sky|dramatic sky)\b", "Skyrim/Outer Wilds", "Procedural starfield + nebula band in sky FS", "PARTIAL (Phase 1 stars)"),
    ("SKY-06", "Sky & Atmosphere", "Aurora borealis ribbons in cold/taiga/snow night skies", r"\b(aurora|northern light|polar light)\b", "Skyrim/The Long Dark", "2-sine ribbon curtain in sky FS at night", "PLANNED (M5)"),
    ("SKY-07", "Sky & Atmosphere", "Shooting stars / meteor streaks across night sky", r"\b(shooting star|meteor|comet|falling star)\b", "BotW/Outer Wilds", "Rare timed line streak on sky dome", "PLANNED (M5)"),
    ("SKY-08", "Sky & Atmosphere", "Aerial perspective distance fog with warm Mie sun in-scattering", r"\b(fog|aerial|haze|distant horizon|mist|distance fog)\b", "BotW/Valheim/Skyrim", "Smoothstep fog + pow6 Mie scatter", "DONE (Phase 1)"),
    ("SKY-09", "Sky & Atmosphere", "Biome-tinted morning valley mist & swamp/forest ground fog", r"\b(ground fog|valley fog|biome fog|swamp fog|morning mist)\b", "RDR2/Valheim", "Height-exponential fog term in world FS", "PLANNED (M5)"),
    ("SKY-10", "Sky & Atmosphere", "Subtle rainbow arc after rain clears while sun is low", r"\b(rainbow|after rain|prism sky)\b", "BotW/RDR2", "Analytic arc in sky FS opposite sun", "PLANNED (M5)"),
    ("SKY-11", "Sky & Atmosphere", "Extended low-detail distant terrain horizon (Distant Horizons LOD)", r"\b(distant horizon|lod\b|farplane|bobby|voxy|render distance)\b", "BotW/Enshrouded", "Coarse 4x4/8x8 heightfield skirt beyond chunk radius", "PLANNED (M5)"),
    ("SKY-12", "Sky & Atmosphere", "Dramatic storm sky darkening with rolling thunderclouds", r"\b(storm sky|overcast|dark cloud|dramatic sky|hyper realistic sky)\b", "RDR2/Valheim", "Cloud density & sun attenuation driven by storm", "PLANNED (M5)"),
    ("SKY-13", "Sky & Atmosphere", "Heat haze shimmer above lava pools & hot desert midday", r"\b(heat haze|heat distortion|mirage|shimmer)\b", "BotW/RDR2", "UV wobble near lava/desert in resolve pass", "OPTIONAL (M6)"),
    ("SKY-14", "Sky & Atmosphere", "Eclipse & blood-moon rare atmospheric events", r"\b(blood moon|eclipse|red moon|lunar event)\b", "BotW/Terraria", "Sky/sun color palette preset override", "PLANNED (M5)"),

    # --- 4. Water & Liquids ---
    ("WTR-01", "Water & Liquids", "Animated dual-scrolling ripple normal waves + gentle vertex swell", r"\b(water wave|ripple|realistic water|better water|water shader)\b", "Subnautica/Valheim", "Dual rippleGrad + vertex sin/cos swell", "DONE (Phase 1)"),
    ("WTR-02", "Water & Liquids", "Schlick Fresnel sky reflection + sun GGX sparkle glint", r"\b(water reflect|fresnel|sun glint|sparkling water)\b", "RDR2/BotW", "Sky env Fresnel + GGX sparkle", "DONE (Phase 1)"),
    ("WTR-03", "Water & Liquids", "Depth-based Beer-Lambert water absorption & shoreline transparency", r"\b(water depth|absorption|clear water|murky water|turbidity)\b", "Subnautica/BotW", "Sample hdr_depth_tex linear diff below water", "PLANNED (M5)"),
    ("WTR-04", "Water & Liquids", "Animated underwater caustics dancing on sandy river/lake beds", r"\b(caustic|underwater light|sun dappled)\b", "Subnautica/BotW", "Projected Voronoi/dual-sin caustic below y=62", "PLANNED (M5)"),
    ("WTR-05", "Water & Liquids", "White shoreline foam & waterfall base splash rings", r"\b(foam|shoreline|waterfall|wake|splash)\b", "BotW/Sea of Thieves", "Linear depth edge threshold + scrolling foam noise", "PLANNED (M5)"),
    ("WTR-06", "Water & Liquids", "Dynamic rain ripples expanding across exposed water surfaces", r"\b(rain ripple|water drop|rain.*water)\b", "RDR2/Skyrim", "Tiling expanding-ring normal texture on water", "PLANNED (M5)"),
    ("WTR-07", "Water & Liquids", "Refracted submerged screen distortion + underwater blue fog/bubbles", r"\b(underwater|refract|submerged|drowning|bubble)\b", "Subnautica/BotW", "Underwater tint, Snell fog & rising bubble particles", "PLANNED (M5)"),
    ("WTR-08", "Water & Liquids", "Glowing viscous lava flow with dark crust cracks & heat embers", r"\b(lava|magma|molten|nether lava)\b", "Valheim/Enshrouded", "Scrolling emissive crust mask + popping ember sparks", "PARTIAL (Phase 1 glow)"),
    ("WTR-09", "Water & Liquids", "Entity/player water wake rings & footstep splash droplets", r"\b(wake|swimming.*splash|water.*particle|step.*splash)\b", "RDR2/BotW", "Expanding ring decal + droplet sprites at y=water", "PLANNED (M6)"),
    ("WTR-10", "Water & Liquids", "Waterfall spray mist & roar volume attenuation", r"\b(waterfall|cascade|rapids|spray|river flow)\b", "Skyrim/BotW", "Billowing alpha mist billboards + spatial noise", "PLANNED (M6)"),

    # --- 5. Weather & Seasons ---
    ("WTH-01", "Weather & Seasons", "Angled wind-driven rain streaks with ground splash rings", r"\b(rain|better rain|pretty rain|realistic rain|storm)\b", "RDR2/BotW", "Instanced camera-aligned stretched streak quads", "PLANNED (M5)"),
    ("WTH-02", "Weather & Seasons", "Soft drifting 3D snowflakes with turbulence", r"\b(snow|blizzard|snowfall|winter|flurry)\b", "Skyrim/RDR2", "Instanced soft alpha snow billboards", "PLANNED (M5)"),
    ("WTH-03", "Weather & Seasons", "Seasonal foliage & grass palette shifts (Spring/Summer/Autumn/Winter)", r"\b(season|serene season|autumn|fall leaves|spring)\b", "Vintage Story/Forza", "Uniform hue shift over biome tint LUT", "PLANNED (M5)"),
    ("WTH-04", "Weather & Seasons", "Dynamic wind gusts synchronized across foliage, clouds, particles & sound", r"\b(wind|gust|breeze|sway|blowing)\b", "BotW/Ghost of Tsushima", "Global windDir/windGust uniform driving all shaders", "PLANNED (M5)"),
    ("WTH-05", "Weather & Seasons", "Wind-borne drifting dandelion seeds, pollen & cherry/autumn leaves", r"\b(falling leave|blossom|petal|pollen|dandelion|ambient particle)\b", "Ghost of Tsushima/BotW", "GPU-simulated fluttering leaf/petal quads near player", "PLANNED (M6)"),
    ("WTH-06", "Weather & Seasons", "Desert sandstorm / dust haze in arid biomes", r"\b(sandstorm|dust storm|desert wind|tumbleweed)\b", "RDR2/Mad Max", "Directional dust fog tint + streaking sand particles", "PLANNED (M5)"),
    ("WTH-07", "Weather & Seasons", "Screen-edge subtle raindrops & frost vignette (optional)", r"\b(screen.*rain|wet lens|frost.*edge|breath)\b", "RDR2/Skyrim", "Subtle resolve shader droplet normal mask", "OPTIONAL (M5)"),
    ("WTH-08", "Weather & Seasons", "Cold-biome visible exhaled breath vapor puffs", r"\b(breath|cold.*vapor|winter.*immersion|frosty)\b", "RDR2/Skyrim", "Small drifting white sprite near head in cold air", "PLANNED (M6)"),

    # --- 6. Foliage, Flora & Terrain Detail ---
    ("FOL-01", "Foliage & Terrain", "Gentle sinusoidal wind sway on grass, flowers, crops & leaves", r"\b(waving|swaying|wind.*grass|sway.*leave)\b", "BotW/Valheim", "Vertex shader wind phase", "DONE (Phase 1)"),
    ("FOL-02", "Foliage & Terrain", "Bushy / fluffy multi-plane rotated leaf canopies (Better Leaves)", r"\b(better leaves|bushy leaves|round tree|fluffy leaves|3d foliage)\b", "BotW/Valheim", "Extra angled leaf cross-cards on outer edges", "PLANNED (M3)"),
    ("FOL-03", "Foliage & Terrain", "Player & entity grass bend / push-away on collision", r"\b(grass bend|interactive foliage|flatten grass|trample|step.*grass)\b", "BotW/Ghost of Tsushima", "Pass 4 closest entity XYZ uniforms to cross VS", "PLANNED (M6)"),
    ("FOL-04", "Foliage & Terrain", "Rounder stylized tree bark, roots & fallen mossy logs", r"\b(fallen tree|dynamic tree|tree root|better tree|nature)\b", "Valheim/Vintage Story", "Procedural root/branch trim quads on showcase/local", "PLANNED (M3)"),
    ("FOL-05", "Foliage & Terrain", "Clover, pebbles, twigs, moss tufts & micro-flora scattering", r"\b(pebble|twig|clover|wildflower|flora|ground clutter|moss)\b", "BotW/RDR2/Vintage Story", "Zero-collision small instanced clutter quads", "PLANNED (M3)"),
    ("FOL-06", "Foliage & Terrain", "Drifting hanging cave glow-vines & ceiling stalactite drips", r"\b(stalactite|stalagmite|dripstone|hanging vine|cave vine)\b", "Vintage Story/Terraria", "Crossed vine cards + animated falling drop particles", "PLANNED (M3)"),
    ("FOL-07", "Foliage & Terrain", "Fireflies glowing & bobbing over meadows/swamps at dusk & night", r"\b(firefl|glowbug|meadow.*light|night.*bug)\b", "BotW/RDR2", "32-64 additive warm pulsing sprites near grass", "PLANNED (M6)"),
    ("FOL-08", "Foliage & Terrain", "3D raised snow drift layers & footpath depression", r"\b(snow drift|footstep|footprint|snow trail|snow path)\b", "RDR2/Skyrim", "Ring buffer of recent footprint decals on snow/sand", "PLANNED (M6)"),
    ("FOL-09", "Foliage & Terrain", "3x3 smooth biome tint blending for grass, leaves & water", r"\b(biome blend|smooth biome|biome color|colormap)\b", "BotW/Minecraft", "3x3 biome RGB average in mesher", "DONE (Phase 1)"),
    ("FOL-10", "Foliage & Terrain", "Per-block randomized height/position jitter on crops, flowers & reeds", r"\b(tall grass|bushy grass|colorful grass|flower.*variat|random offset)\b", "BotW/Vintage Story", "Deterministic hash offset in mesher", "DONE (Phase 1 jitter)"),

    # --- 7. Block Models & World Detail ---
    ("MOD-01", "Block Models & Detail", "True fractional slabs, oriented stairs, fences, panes, carpets, snow & lilies", r"\b(3d model|block model|stair|fence|slab|lily|carpet)\b", "Minecraft/Vintage Story", "Shape emitters in textured_world.cpp", "DONE (Phase 1 core)"),
    ("MOD-02", "Block Models & Detail", "Full 1.8.9 exotic block shapes (chests, beds, doors, trapdoors, ladders, rails, anvils, enchanting tables, cauldrons, hoppers, brewing stands, signs, banners, heads, redstone)", r"\b(3d.*door|3d.*rail|3d.*ladder|3d.*chest|3d.*bed|better.*block|vanillatweaks)\b", "Minecraft/Hytale", "JSON/procedural 1.8.9 box model table in mesher", "PLANNED (M3)"),
    ("MOD-03", "Block Models & Detail", "3D recessed framed windows, beveled logs & indented bookshelf spines", r"\b(3d.*bookshelf|3d.*ore|recessed|extruded|bevel)\b", "Teardown/Vintage Story", "Low-poly 2-4 box detail within 24m LOD", "PLANNED (M3)"),
    ("MOD-04", "Block Models & Detail", "Wall-mounted tilted torches with real wooden handle + animated flame", r"\b(3d torch|better torch|lantern|campfire|sconce)\b", "Skyrim/Valheim", "Tilted box by meta + animated flame billboard", "PARTIAL (Phase 1 upright)"),
    ("MOD-05", "Block Models & Detail", "3D glowing/extruded rails, ladders & iron bar crosses", r"\b(3d rail|3d ladder|3d iron bar|3d crop|3d sugarcane)\b", "Minecraft/Vintage Story", "Instanced extruded sub-box emitter", "PLANNED (M3)"),
    ("MOD-06", "Block Models & Detail", "Smooth curved/beveled block selection outline with subtle pulse", r"\b(outline|selection box|block highlight|wireframe)\b", "BotW/Vintage Story", "Thin rounded shader box replacing harsh black lines", "PLANNED (M3)"),
    ("MOD-07", "Block Models & Detail", "Hanging rope/chain sway on signs, lanterns & chandeliers", r"\b(lantern|chain|rope|hanging|chandelier|sway.*sign)\b", "RDR2/Valheim", "Subtle pendulum matrix on hanging decor", "PLANNED (M3)"),
    ("MOD-08", "Block Models & Detail", "3D bookshelves, potion racks & fluttering cloth banners", r"\b(banner|flag|cloth|cape|tapestry|curtain)\b", "Skyrim/BotW", "Multi-strip sine cloth wave vertex shader", "PLANNED (M3)"),
    ("MOD-09", "Block Models & Detail", "Smooth chest lid open/close easing & item pop-out", r"\b(chest.*anim|animated chest|container.*anim|loot)\b", "BotW/Skyrim", "Animated hinge angle on block entity", "PLANNED (M4)"),
    ("MOD-10", "Block Models & Detail", "3D extruded ground items spinning, bobbing & resting flat on ground", r"\b(item physic|dropped item|3d item|realistic item)\b", "Valheim/RDR2", "Real item drop orientation + shadow blob", "PLANNED (M4)"),

    # --- 8. Entity Models, Skins & Expressions ---
    ("ENT-01", "Entities & Skins", "Full articulated humanoid player/zombie/skeleton rigs (head, torso, arms, legs, outer skin layer)", r"\b(player model|skin layer|3d skin|custom entity|entity model|emf\b)\b", "Hytale/Minecraft", "Replace Blobbies with articulated PBR-lit box rigs", "PLANNED (M4)"),
    ("ENT-02", "Entities & Skins", "Download/load real player skins (Mojang/Crafatar cache or local) + 3D extruded hair/jacket/hat", r"\b(3d skin layer|skin.*layer|cape|elytra|cosmetic)\b", "Minecraft/Hytale", "Cache PNG skins + extruded outer layer quads", "PLANNED (M4)"),
    ("ENT-03", "Entities & Skins", "Expressive blinking eyes, eyebrow tilt & subtle head tracking (Fresh Animations style)", r"\b(fresh animation|blink|facial|eye track|expression|look at)\b", "Hytale/BotW", "UV blink timer + head yaw/pitch look-at", "PLANNED (M4)"),
    ("ENT-04", "Entities & Skins", "Full mob variety silhouettes (creeper, spider, enderman, pig, cow, sheep, chicken, villager, horse, wolf)", r"\b(mob variant|better mob|realistic mob|animal|wildlife|critter)\b", "RDR2/Valheim", "Articulated rigs per 1.8.9 entity type ID", "PLANNED (M4)"),
    ("ENT-05", "Entities & Skins", "3D fitted worn armor plates (leather dye, chain, iron, gold, diamond + enchant glint)", r"\b(3d armor|armor.*model|enchant.*glint|better armor|trim)\b", "Skyrim/Enshrouded", "Armored rig overlay + scrolling purple Fresnel glint", "PLANNED (M4)"),
    ("ENT-06", "Entities & Skins", "Flowing player capes & scarves driven by velocity/wind Verlet strips", r"\b(cape|cloak|scarf|physics.*cape|wavey cape)\b", "BotW/Journey/RDR2", "5-segment chain physics per nearby player", "PLANNED (M4)"),
    ("ENT-07", "Entities & Skins", "Ambient wildlife (butterflies, soaring birds, fish shadows, bees, bats)", r"\b(ambient.*mob|butterfly|bird|fish|dragonfly|crow|owl|squirrel)\b", "RDR2/BotW/Skyrim", "Lightweight client-only flapping billboard flocks", "PLANNED (M6)"),
    ("ENT-08", "Entities & Skins", "Soft shadow/glow & visible held items/shields/bows on entities", r"\b(held item|back tool|sheathed|quiver|weapon.*back)\b", "Skyrim/BotW", "Attach held item matrix to right hand bone", "PLANNED (M4)"),
    ("ENT-09", "Entities & Skins", "Subtle breathing idle chest rise & weight shift when standing still", r"\b(idle anim|breathing|bob|subtle anim)\b", "RDR2/Source", "Slow sine offset on torso/shoulders", "PLANNED (M4)"),
    ("ENT-10", "Entities & Skins", "Gender/height/biome coat texture variation on passive mobs & villagers", r"\b(random.*mob|biome.*mob|etf\b|entity texture|variant)\b", "RDR2/Minecraft", "Hash-selected texture tint/variant per EID", "PLANNED (M4)"),

    # --- 9. Procedural Animations & Physics ---
    ("ANM-01", "Animations & Physics", "Fluid procedural walk/run/sprint/sneak/swim/jump/fall limb animations", r"\b(better animation|mo.?bends|player animation|fresh moves|walk anim)\b", "Hytale/BotW/RDR2", "Phase-coupled knee/elbow/spine spring curves", "PLANNED (M4)"),
    ("ANM-02", "Animations & Physics", "Fluid sword slash combos, bow draw flex, eating & shield/block poses", r"\b(combat anim|epic fight|better combat|sword.*swing|attack anim)\b", "BotW/Elden Ring", "Keyframed arc + easing + subtle torso twist", "PLANNED (M4)"),
    ("ANM-03", "Animations & Physics", "Hit stagger, directional knockback recoil & brief death collapse/ragdoll", r"\b(ragdoll|physics mod|corpse|death anim|stagger|knockback anim)\b", "Source/Teardown", "Lightweight 4-body angular collapse impulse", "PLANNED (M6)"),
    ("ANM-04", "Animations & Physics", "3D shattering block break debris cubes tumbling & bouncing on floor", r"\b(block.*debris|shatter|physics|crumb|fracture|destruction)\b", "Teardown/Noita", "Instanced tiny UV-mapped cubes (max 256 active)", "PLANNED (M6)"),
    ("ANM-05", "Animations & Physics", "Smooth arrow/pearl/snowball flight trails & stuck-arrow wobble", r"\b(arrow trail|projectile trail|stuck arrow|quiver|bow)\b", "BotW/Skyrim", "Ribbon trail + damped sin wobble on impact", "PLANNED (M6)"),
    ("ANM-06", "Animations & Physics", "Smoother boat/minecart banking tilt & oar wake ripples", r"\b(boat|minecart|banking|tilt|vehicle|rail)\b", "Valheim/RDR2", "Velocity roll/pitch spring filter", "PLANNED (M4)"),
    ("ANM-07", "Animations & Physics", "Falling tree sway & splinter burst on break", r"\b(tree fall|falling tree|chop|timber|lumber)\b", "Valheim/The Forest", "Client-side brief tip/splinter visual on wood break", "OPTIONAL (M6)"),
    ("ANM-08", "Animations & Physics", "Fluid water-splash, jump-land crouch squash & dust puff", r"\b(squash|stretch|landing anim|jump anim|parkour)\b", "Hytale/Celeste", "Spring-damped scale/pitch bob on land", "PLANNED (M4)"),
    ("ANM-09", "Animations & Physics", "Dynamic fishing line catenary curve & bobber dip splash", r"\b(fishing|bobber|catenary|line)\b", "RDR2/Stardew", "8-segment parabola line strip", "PLANNED (M4)"),
    ("ANM-10", "Animations & Physics", "Door swing easing, lever pull & pressure plate depression", r"\b(door anim|smooth door|animated block|interactive)\b", "Source/Skyrim", "Interpolated hinge angle over 200ms", "PLANNED (M4)"),

    # --- 10. Particles & Environmental Effects ---
    ("PRT-01", "Particles & FX", "Soft additive spark bursts, slash arcs & crit star streaks on hit", r"\b(hit particle|crit particle|spark|slash|blood|impact)\b", "BotW/Hollow Knight", "Instanced soft billboard pool (max 1024)", "PLANNED (M6)"),
    ("PRT-02", "Particles & FX", "Rising campfire/chimney smoke plumes curling smoothly in wind", r"\b(smoke|chimney|campfire smoke|plume)\b", "Valheim/RDR2", "Soft alpha growing sprites rising w/ wind vector", "PLANNED (M6)"),
    ("PRT-03", "Particles & FX", "Footstep dust puffs (grass, sand, stone, snow, dirt colored)", r"\b(footstep.*dust|dust.*puff|sprint dust|running particle)\b", "BotW/RDR2", "3-4 tinted puffs per step on land/sprint", "PLANNED (M6)"),
    ("PRT-04", "Particles & FX", "Floating ambient cave dust motes, sunlit forest spores & embers", r"\b(dust mote|spore|ember|ash|cave particle|ambient)\b", "Subnautica/Skyrim", "64-128 slow curl-drifting particles in local box", "PLANNED (M6)"),
    ("PRT-05", "Particles & FX", "Torch flame flicker billboards + drifting warm ember sparks", r"\b(torch.*particle|flame|candle|fire particle|spark)\b", "Skyrim/Dark Souls", "Additive multi-frame flame + rising spark", "PLANNED (M6)"),
    ("PRT-06", "Particles & FX", "Subtle sword swing crescent ribbon trail (alpha faded)", r"\b(sword trail|weapon trail|slash effect|arc|swoosh)\b", "BotW/Monster Hunter", "4-frame triangle ribbon attached to sword tip", "PLANNED (M6)"),
    ("PRT-07", "Particles & FX", "Potion swirl bubbles, ender teleport violet bursts & enchantment runes", r"\b(enchant.*particle|portal particle|potion particle|magic|rune)\b", "Hytale/Skyrim", "Soft colored glow sprites", "PLANNED (M6)"),
    ("PRT-08", "Particles & FX", "Water dripping from rain-soaked overhangs & cavern ceilings", r"\b(drip|water drop|ceiling drip|leak)\b", "Source/Vintage Story", "Ray-up solid check + falling streak + tiny splash", "PLANNED (M6)"),
    ("PRT-09", "Particles & FX", "Explosion shockwave ring, billowing smoke, flash & debris burst", r"\b(explosion|tnt|shockwave|blast|smoke ring)\b", "Teardown/Battlefield", "HDR flash + expanding ring + smoke + flying chunks", "PLANNED (M6)"),
    ("PRT-10", "Particles & FX", "Steam hiss wisps where water meets lava or hot torches meet rain", r"\b(steam|hiss|vapor|fizz)\b", "BotW/Subnautica", "Soft white puff emitter on fluid contact", "PLANNED (M6)"),
    ("PRT-11", "Particles & FX", "Falling autumn/blossom leaves gently spiraling downward", r"\b(leaf particle|falling leaf|blossom|cherry)\b", "Ghost of Tsushima", "Instanced fluttering rotated leaf quads", "PLANNED (M6)"),
    ("PRT-12", "Particles & FX", "Particle soft fade near camera & depth-buffer soft particles", r"\b(soft particle|billboard|particle.*fade|particle.*rain)\b", "Source/Unreal", "Compare frag z against hdr_depth_tex linear diff", "PLANNED (M6)"),

    # --- 11. Combat Feel & First-Person ---
    ("CMB-01", "Combat & First-Person", "Detailed first-person swaying hand/sword/item with subtle breathing & equip bob", r"\b(first.?person|hand sway|held.*model|view model|bobbing|swing)\b", "Source/Skyrim/BotW", "Separate FP depth-clear pass with spring lag", "PLANNED (M6)"),
    ("CMB-02", "Combat & First-Person", "Subtle micro hit-stop / directional camera punch on heavy crit", r"\b(hitstop|hit stop|screen shake|camera shake|impact|punch)\b", "Hollow Knight/BotW", "Tiny optional visual shake + crit zoom kick (PvP-safe)", "PLANNED (M6)"),
    ("CMB-03", "Combat & First-Person", "White/red Fresnel impact rim flash on struck entities", r"\b(hit flash|damage flash|hurt color|hit color|damage tint)\b", "BotW/Elden Ring", "Smooth decaying hurt rim intensity in entity FS", "PARTIAL (Phase 1 tint)"),
    ("CMB-04", "Combat & First-Person", "Clean animated damage indicator vignette & directional hit arc", r"\b(damage indicator|hit indicator|hurt.*overlay|blood screen|directional)\b", "Apex/Source", "Radial fade arc pointing toward damage source", "PLANNED (M6)"),
    ("CMB-05", "Combat & First-Person", "Smooth weapon draw/bow zoom FOV easing + arrow tension tremor", r"\b(zoom|bow.*zoom|fov|spyglass|dynamic fov)\b", "BotW/Source", "Configurable smooth FOV lerp (off option for PvP)", "PLANNED (M6)"),
    ("CMB-06", "Combat & First-Person", "Floating crisp damage/crit/combo spark popups (optional)", r"\b(damage number|floating damage|combo|hit counter|health bar)\b", "Terraria/Borderlands", "Lightweight billboard digits (optional)", "OPTIONAL (M7)"),
    ("CMB-07", "Combat & First-Person", "Visible first-person legs & torso when looking straight down", r"\b(real.*first.?person|body|legs|look down|immersive.*view)\b", "Mirror's Edge/Cyberpunk", "Offset torso/legs rig backward when pitch > 55 deg", "PLANNED (M6)"),
    ("CMB-08", "Combat & First-Person", "Item-use animation polish (drink tilt, sword block parry, food crumbs)", r"\b(old animation|1\.7 animation|blockhit|eating anim|parry)\b", "Minecraft 1.7/BotW", "1.7/1.8 smooth attack-while-block curve + crumb puffs", "PLANNED (M6)"),

    # --- 12. Camera & Motion ---
    ("CAM-01", "Camera & Motion", "Spring-damped walk head-bob, landing dip & sprint lean roll", r"\b(camera overhaul|better camera|head bob|strafe tilt|roll|tilt)\b", "Mirror's Edge/Source", "Configurable subtle spring tilt on strafe/turn", "PLANNED (M6)"),
    ("CAM-02", "Camera & Motion", "Optional subtle depth-of-field tilt when opening inventory/menus", r"\b(depth of field|dof\b|blur.*menu|menu blur|blur)\b", "BotW/Modern UI", "2-pass quarter-res box blur behind UI panels", "PLANNED (M7)"),
    ("CAM-03", "Camera & Motion", "Optional smooth cinematic camera orbit & dolly zoom key (replay/photo mode)", r"\b(freecam|replay|cinematic|photo mode|camera mod|smooth camera)\b", "RDR2/Cyberpunk", "Orbit & preset system built in; add hotkey", "PARTIAL (Phase 1 orbit)"),
    ("CAM-04", "Camera & Motion", "Adaptive sharpening & clean 1-pass FXAA post-ACES", r"\b(fxaa|smaa|taa|cas\b|sharpen|anti.?alias)\b", "Source/Modern AAA", "1-pass FXAA done; add optional RCAS sharpen", "PARTIAL (Phase 1 FXAA)"),
    ("CAM-05", "Camera & Motion", "Underwater camera sway & gentle chromatic edge tint", r"\b(underwater.*effect|chromatic|distortion|camera effect)\b", "Subnautica", "Tiny UV sine ripple when eye is inside water block", "PLANNED (M5)"),
    ("CAM-06", "Camera & Motion", "Subtle vignette & film grain suppression", r"\b(vignette|film|post.?process|shader effect)\b", "RDR2/Inside", "1-line radial darkening in resolve FS", "PLANNED (M5)"),

    # --- 13. Spatial Audio, Reverb & Ambience ---
    ("AUD-01", "Spatial Audio & Ambience", "Real Minecraft/custom OGG sound playback via PipeWire/PulseAudio mixer", r"\b(sound|audio|ogg|sfx|sound pack|resource.*sound)\b", "All games", "Zero-dep miniaudio/stb_vorbis mixer via dlopen pulse", "PLANNED (M7)"),
    ("AUD-02", "Spatial Audio & Ambience", "3D HRTF / stereo panning + distance attenuation + air absorption low-pass", r"\b(spatial|positional|3d audio|binaural|hrtf|surround)\b", "RDR2/Source/CS2", "Per-voice L/R pan + distance LPF", "PLANNED (M7)"),
    ("AUD-03", "Spatial Audio & Ambience", "Dynamic cave/room/hallway acoustic reverb via raycast probe", r"\b(sound physics|reverb|echo|acoustic|cave.*sound|occlusion)\b", "Source/Half-Life/Metro", "8-ray room size probe -> Schroeder/FDN reverb mix", "PLANNED (M7)"),
    ("AUD-04", "Spatial Audio & Ambience", "Material-accurate footsteps (grass, stone, wood, sand, snow, gravel, metal, water)", r"\b(presence footstep|footstep|step sound|walking sound|foley)\b", "RDR2/Skyrim/Vintage Story", "Velocity-scaled layered foley + wet multiplier", "PLANNED (M7)"),
    ("AUD-05", "Spatial Audio & Ambience", "Layered biome ambience (forest birds, wind in pines, crickets, river rush, cave drips)", r"\b(ambientsounds|ambient sound|bird|cricket|nature sound|atmosphere sound)\b", "RDR2/BotW/Valheim", "Seamless looping stems cross-faded by biome/time/Y", "PLANNED (M7)"),
    ("AUD-06", "Spatial Audio & Ambience", "Weather audio (soft rain on leaves vs stone vs roof, thunder rumble delay)", r"\b(rain sound|thunder sound|weather sound|muffled rain|interior rain)\b", "RDR2/BotW", "Skylight-driven LPF muffling when indoors!", "PLANNED (M7)"),
    ("AUD-07", "Spatial Audio & Ambience", "Underwater muffled low-pass filter & deep sonar ambience", r"\b(underwater sound|muffled|submerged audio|water audio)\b", "Subnautica/BotW", "Switch master biquad LPF to 500 Hz underwater", "PLANNED (M7)"),
    ("AUD-08", "Spatial Audio & Ambience", "Subtle dynamic weapon/armor Foley clink on sprint, jump & sword swing", r"\b(armor sound|sword sound|clink|foley|weapon sound|equip sound)\b", "Skyrim/RDR2", "Tiny velocity-triggered metallic/leather layer", "PLANNED (M7)"),
    ("AUD-09", "Spatial Audio & Ambience", "Rich acoustic block-break, block-place & resonant hit/crit audio", r"\b(hit sound|crit sound|impact sound|block sound|combat sound)\b", "BotW/Hollow Knight", "Pitch-jittered layered PCM samples", "PARTIAL (Phase 1 cues)"),
    ("AUD-10", "Spatial Audio & Ambience", "Directional wind whistle through high cliffs & open arches", r"\b(wind sound|howling|cave wind|mountain wind)\b", "Skyrim/BotW", "Elevation & sky exposure cross-fade", "PLANNED (M7)"),
    ("AUD-11", "Spatial Audio & Ambience", "Dynamic low-health heartbeat & subtle bow tension creak", r"\b(heartbeat|low health|bow sound|tension|breathing)\b", "RDR2/CS2", "Soft fade-in below 6 HP", "PLANNED (M7)"),
    ("AUD-12", "Spatial Audio & Ambience", "Audio occlusion behind solid walls & closed doors", r"\b(sound occlusion|muffle|wall.*sound|door.*sound)\b", "R6 Siege/Source", "Single DDA ray eye->source toggles gentle LPF", "PLANNED (M7)"),

    # --- 14. HUD, UI & Typography ---
    ("UI-01", "HUD & UI", "Crisp high-DPI smooth SDF/vector font replacing blocky 8x8 bitmap", r"\b(font|smooth font|modern font|typography|unicode font|hd font)\b", "BotW/Valheim", "Single 512x512 crisp font atlas w/ soft drop shadow", "PLANNED (M7)"),
    ("UI-02", "HUD & UI", "Translucent frosted-glass UI panels with smooth blur & thin borders", r"\b(glass ui|frosted|translucent gui|modern ui|blur gui|dark ui)\b", "Destiny/BotW", "Quarter-res backdrop blur behind open menus", "PLANNED (M7)"),
    ("UI-03", "HUD & UI", "Diegetic crisp animated heart/food/armor bars with smooth drain trail", r"\b(heart|health bar|hud|animated hud|rpg hud|apple skin)\b", "BotW/Elden Ring", "Smooth delayed white damage bar", "PLANNED (M7)"),
    ("UI-04", "HUD & UI", "Subtle diegetic compass ribbon & biome arrival title banner", r"\b(compass|biome title|location banner|traveler|area title)\b", "Skyrim/BotW/RDR2", "Fade-in elegant serif banner on biome change", "PLANNED (M7)"),
    ("UI-05", "HUD & UI", "Smooth slide/fade transitions for hotbar highlight, chat, tooltips & screens", r"\b(smooth gui|fade|animation gui|tooltip|modern chat|chat heads)\b", "BotW/Modern UI", "Exponential ease-out transitions (~150ms)", "PLANNED (M7)"),
    ("UI-06", "HUD & UI", "Clean world-space floating tooltips (Jade/Waila style) when inspecting blocks", r"\b(jade|waila|hwyla|tooltip|block info|what am i looking)\b", "Vintage Story/Modern", "Optional minimal floating pill", "OPTIONAL (M7)"),
    ("UI-07", "HUD & UI", "Clean server switcher with live latency bars, MOTD colors & icon thumbnails", r"\b(server list|multiplayer|ping|motd|server icon|launcher)\b", "Minecraft/Steam", "Upgrade existing F6 switcher with cached PNG icons", "PLANNED (M7)"),
    ("UI-08", "HUD & UI", "In-game visual settings drawer (live pack/res/time/fog/FXAA/audio sliders)", r"\b(settings|config|video option|sodium|iris|shader option)\b", "Source/Modern AAA", "Clean overlay toggling every optional effect live", "PLANNED (M7)"),

    # --- 15. Cross-Game & Niche Immersion ---
    ("IMM-01", "Immersion & Polish", "Rich sky-colored loading/fade-in transition instead of abrupt pop-in", r"\b(fade.*chunk|chunk.*fade|loading screen|smooth chunk|chunk animator)\b", "BotW/Enshrouded", "150ms alpha/y-slide chunk fade-in on load", "PLANNED (M8)"),
    ("IMM-02", "Immersion & Polish", "Subtle ambient villager/camp life (hearth smoke, lantern sway, floating embers)", r"\b(cozy|hearth|fireplace|camp|life|immersive|village)\b", "Skyrim/Valheim/RDR2", "Scene-aware particle & light emitters", "PLANNED (M8)"),
    ("IMM-03", "Immersion & Polish", "Gentle breath-of-wind horizon birds & distant silhouettes", r"\b(bird|flock|seagull|distant.*life|wildlife)\b", "BotW/RDR2/Skyrim", "Tiny V-shaped gliding silhouettes near clouds", "PLANNED (M6)"),
    ("IMM-04", "Immersion & Polish", "Interactive water lilies bobbing & ripples under player feet", r"\b(lily|pond|swamp|lotus|aquatic)\b", "BotW/RDR2", "Vertex bob matching water wave phase", "PLANNED (M6)"),
    ("IMM-05", "Immersion & Polish", "Warm interior window glow visible from outside at dusk/night", r"\b(window|lantern|warm glow|cozy|town|night.*city)\b", "Valheim/Skyrim", "Interior blocklight leaking through cutout glass", "DONE (Phase 1)"),
    ("IMM-06", "Immersion & Polish", "Subtle chromatic/warmth transition entering Nether/End/deep caves", r"\b(nether|end\b|dimension|crimson|ash|portal effect)\b", "Enshrouded/Valheim", "Uniform tint/fog/ambient palette by dimension ID", "PLANNED (M8)"),
    ("IMM-07", "Immersion & Polish", "Dynamic low-light subtle lantern glow on held torch without shaders", r"\b(glow|hand.*light|lantern|mining helmet|torch.*offhand)\b", "Terraria/Skyrim", "Point light attached to eye pos when torch held", "PLANNED (M4)"),
    ("IMM-08", "Immersion & Polish", "Diegetic wetness darkening on player skin/armor during rain & swimming", r"\b(wet|soak|rain.*armor|drip.*player)\b", "RDR2/Death Stranding", "Smoothness boost + albedo darken on entity FS", "PLANNED (M5)"),
    ("IMM-09", "Immersion & Polish", "Cross-game: Zelda BotW/TotK painterly aerial fog & horizon readability", r"\b(zelda|botw|painterly|stylized|ghibli|anime)\b", "BotW/TotK", "Color-matched sky/fog + warm Mie rim", "DONE (Phase 1)"),
    ("IMM-10", "Immersion & Polish", "Cross-game: RDR2 living world dust/birds/chimney smoke/footprint storytelling", r"\b(rdr|realism|living world|realistic sound|nature)\b", "RDR2", "Combined weather + foley + micro-particles", "PLANNED (M6-M7)"),
    ("IMM-11", "Immersion & Polish", "Cross-game: Vintage Story granular material craft & rich geology textures", r"\b(geology|stone variant|ore|mineral|craft|strata)\b", "Vintage Story", "Layered LabPBR stone/ore packs + rock variants", "PARTIAL (Phase 1)"),
    ("IMM-12", "Immersion & Polish", "Cross-game: Teardown crisp voxel debris + warm bounce light contrast", r"\b(destruction|voxel|debris|physic)\b", "Teardown", "High-contrast warm blocklight vs cool sky shadow", "PARTIAL (Phase 1)"),
    ("IMM-13", "Immersion & Polish", "Cross-game: Subnautica underwater depth clarity, caustics & muffled audio", r"\b(subnautica|ocean|coral|kelp|reef|deep sea)\b", "Subnautica", "Depth absorption + caustics + LPF", "PLANNED (M5/M7)"),
    ("IMM-14", "Immersion & Polish", "Cross-game: Valheim mist, bonfire smoke, warm hearth vs cold storm contrast", r"\b(valheim|nordic|viking|mist|bonfire|cozy)\b", "Valheim", "Golden hearth + cool night/storm contrast", "PARTIAL (Phase 1)"),

    # --- 16. Performance Tricks Enabling Realism on UHD 605 ---
    ("PRF-01", "UHD 605 Perf Tech", "Reversed-Z [0,1] depth buffer eliminating z-fighting & boosting HiZ", r"\b(reversed.?z|z.?fight|depth precision|hiz)\b", "Modern AAA", "glClipControl ZERO_TO_ONE + GL_GEQUAL", "DONE (Phase 1)"),
    ("PRF-02", "UHD 605 Perf Tech", "Zero-allocation instanced hardware vertex-fetch draws (3-4 draws total)", r"\b(sodium|embeddium|vulkanmod|instanc|batch|draw call)\b", "Sodium/Modern AAA", "1 draw opaque + 1 cutout + 1 sky + 1 translucent", "DONE (Phase 1)"),
    ("PRF-03", "UHD 605 Perf Tech", "Silent hardware headless EGL render-node pipeline + automated visual QA", r"\b(headless|benchmark|profiler|spark|frame time)\b", "Engine Tooling", "EGL_PLATFORM_DEVICE_EXT /dev/dri/renderD128", "DONE (Phase 1)"),
    ("PRF-04", "UHD 605 Perf Tech", "Half-res / quarter-res separable bloom, god rays & depth fog passes", r"\b(half.?res|quarter.?res|upscal|fsr|performance shader|potato shader)\b", "Unreal/BotW", "Run heavy post-FX at 1/2 or 1/4 res on UHD 605", "PLANNED (M5)"),
    ("PRF-05", "UHD 605 Perf Tech", "Dynamic chunk/LOD culling + BFS cave visibility mask + frustum culling", r"\b(culling|entity culling|immediatelyfast|moreculling|occlusion)\b", "Sodium/MoreCulling", "Existing BFS CaveCulling + frustum + sphere cull", "DONE (base)"),
    ("PRF-06", "UHD 605 Perf Tech", "Pre-compressed DXT5/BC7 on-disk GPU mipmap cache for <200ms warm load", r"\b(cache|startup|fastload|modernfix|ferritecore|memory)\b", "ModernFix/FerriteCore", "glGetCompressedTextureImage disk cache", "DONE (Phase 1)"),
    ("PRF-07", "UHD 605 Perf Tech", "Adaptive resolution / dynamic FX budget preserving steady 60+ FPS in combat", r"\b(dynamic.*fps|adaptive|target fps|auto.*scale|frame pac)\b", "Console Engines", "Optional dynamic render-scale 0.85..1.0 in stress", "PLANNED (M8)"),
    ("PRF-08", "UHD 605 Perf Tech", "Texture streaming & layer deduplication fitting 256x+ packs inside 3.6 GiB RAM", r"\b(memory leak|ram|memory opt|alloc|stream)\b", "FerriteCore/Unreal", "Layer-by-layer streaming upload (234 unique layers)", "DONE (Phase 1)"),
]


def effective_type(proj_type: str, cats: list[str]) -> str:
    if proj_type != "mod":
        return proj_type
    cset = set(cats)
    if "datapack" in cset and len(cset & {"fabric", "forge", "neoforge", "quilt"}) == 0:
        return "datapack"
    if len(cset & {"paper", "spigot", "bukkit", "purpur", "velocity", "bungeecord", "waterfall", "sponge"}) > 0 and \
       len(cset & {"fabric", "forge", "neoforge", "quilt"}) == 0:
        return "plugin"
    return "mod"


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--db", default="data/modrinth_catalog.sqlite")
    parser.add_argument("--out-md", default="IDEAS.md")
    parser.add_argument("--out-summary", default="data/modrinth_scan_summary.json")
    args = parser.parse_args()

    conn = sqlite3.connect(args.db)
    scan_state = conn.execute("SELECT project_type, next_offset, total_hits, done FROM scan_state").fetchall()

    # Load all rows once (compact tuple)
    rows = conn.execute(
        "SELECT project_type, slug, title, description, categories_json, versions_json, downloads FROM projects"
    ).fetchall()
    total_projects = len(rows)

    type_counts = Counter()
    cat_counts = Counter()
    versions_seen = set()
    compiled = [(spec, re.compile(spec[3], re.IGNORECASE)) for spec in IDEA_SPECS]
    # For each idea: track top popular hits AND niche (<5000 dl) hits AND ultra-niche (<500 dl) hits!
    idea_top: dict[str, list[tuple]] = {s[0]: [] for s in IDEA_SPECS}
    idea_niche: dict[str, list[tuple]] = {s[0]: [] for s in IDEA_SPECS}
    idea_total_matches = Counter()

    for pt, slug, title, desc, cats_j, vers_j, dl in rows:
        try:
            cats = json.loads(cats_j) if cats_j else []
        except Exception:
            cats = []
        try:
            vers = json.loads(vers_j) if vers_j else []
        except Exception:
            vers = []
        eff_pt = effective_type(pt, cats)
        type_counts[eff_pt] += 1
        for c in cats:
            cat_counts[c] += 1
        for v in vers:
            versions_seen.add(v)

        hay = f"{slug} {title} {desc}"
        rec = (int(dl or 0), slug, eff_pt, (title or "")[:50])
        for spec, rx in compiled:
            if rx.search(hay):
                iid = spec[0]
                idea_total_matches[iid] += 1
                # Maintain top 3 popular
                tl = idea_top[iid]
                if len(tl) < 3:
                    tl.append(rec)
                    tl.sort(reverse=True)
                elif rec[0] > tl[-1][0]:
                    tl[-1] = rec
                    tl.sort(reverse=True)
                # Maintain up to 2 niche gems (50..4999 downloads)
                if 25 <= rec[0] < 5000:
                    nl = idea_niche[iid]
                    if len(nl) < 2:
                        nl.append(rec)
                        nl.sort(reverse=True)
                    elif rec[0] > nl[-1][0] and (rec[0] < 2000 or nl[-1][0] < 200):
                        nl[-1] = rec
                        nl.sort(reverse=True)

    scan_ts = datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    summary = {
        "scan_completed_at": scan_ts,
        "total_unique_projects": total_projects,
        "scan_state": [
            {"project_type": r[0], "next_offset": r[1], "total_hits": r[2], "done": bool(r[3])}
            for r in scan_state
        ],
        "effective_type_counts": dict(type_counts.most_common()),
        "top_categories": dict(cat_counts.most_common(40)),
        "unique_game_versions": len(versions_seen),
        "ideas_cataloged": len(IDEA_SPECS),
        "idea_match_counts": dict(idea_total_matches),
    }
    os.makedirs(os.path.dirname(args.out_summary) or ".", exist_ok=True)
    with open(args.out_summary, "w", encoding="utf-8") as sf:
        json.dump(summary, sf, indent=2)

    # Render IDEAS.md grouped by category
    by_cat: dict[str, list[tuple]] = {}
    for spec in IDEA_SPECS:
        by_cat.setdefault(spec[1], []).append(spec)

    status_counts = Counter(s[6].split(" ")[0] for s in IDEA_SPECS)
    lines = [
        "# SlipperSteve2 — Master Idea Catalog (`IDEAS.md`)",
        "",
        f"Generated: `{scan_ts}` from full end-to-end Modrinth API scan (**{total_projects:,}** unique projects across all 6 project types, **{len(versions_seen)}** game versions, popular + niche `<5k` tail projects).",
        "",
        "## Modrinth Scan Coverage",
        "",
        "| Project Type | Effective Count | Scan State |",
        "|---|---:|---|",
    ]
    st_map = {r[0]: r for r in scan_state}
    for pt in ["mod", "resourcepack", "plugin", "modpack", "datapack", "shader"]:
        sr = st_map.get(pt)
        done_txt = f"done={sr[3]} ({sr[2]:,} API hits)" if sr else "n/a"
        lines.append(f"| `{pt}` | {type_counts.get(pt, 0):,} | {done_txt} |")

    lines += [
        "",
        f"**Total Ideas Tracked:** `{len(IDEA_SPECS)}` — "
        + " | ".join(f"{k}: **{v}**" for k, v in status_counts.most_common()),
        "",
        "> This file is a living, resumable checklist. Re-run `python3 tools/modrinth_scan.py` (resumes from SQLite) and `python3 tools/extract_ideas.py` anytime to refresh matches.",
        "",
    ]

    for cat, specs in by_cat.items():
        lines.append(f"## {cat}")
        lines.append("")
        lines.append("| ID | Idea | Modrinth Matches (Top + Niche `<5k`) | Cross-Game Ref | UHD 605 Strategy | Status |")
        lines.append("|---|---|---|---|---|---|")
        for spec in specs:
            iid, _, title, _, xgame, strat, status = spec
            srcs = []
            for dl, slug, ept, _ in idea_top[iid][:2]:
                srcs.append(f"`{slug}` ({ept}, {dl:,} dl)")
            for dl, slug, ept, _ in idea_niche[iid][:1]:
                srcs.append(f"*{slug}* ({ept}, {dl:,} dl niche)")
            src_txt = "; ".join(srcs) if srcs else "*(cross-game/original)*"
            src_txt += f" — [{idea_total_matches[iid]:,} hits]"
            lines.append(f"| `{iid}` | {title} | {src_txt} | {xgame} | {strat} | **{status}** |")
        lines.append("")

    with open(args.out_md, "w", encoding="utf-8") as mf:
        mf.write("\n".join(lines) + "\n")

    print(f"Wrote {args.out_summary} and {args.out_md} ({len(IDEA_SPECS)} ideas, {total_projects:,} projects scanned).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
