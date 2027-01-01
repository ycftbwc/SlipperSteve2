# SlipperSteve2 - Master Idea Catalog (`IDEAS.md`)

Generated: `2026-12-28T13:10:00Z` from the full end-to-end Modrinth API scan (**171,515** unique projects across all 6 project types, **936** game versions, all `done=1`), exported to compact shards and audited by `codex / gpt-6-luna` across 6 shards (`shaders`, `resourcepack` 1-3, `mod`/`plugin`/`datapack` top/mid/tail, `modpack`). Every Modrinth citation below comes directly from those verified shard audits (zero unverified regex matches carried over).

## Modrinth Scan Coverage

| Project Type | Effective Count | Scan State |
|---|---:|---|
| `mod` | 81,718 | done=1 (81,639 API hits) |
| `resourcepack` | 39,601 | done=1 (40,124 API hits) |
| `modpack` | 19,665 | done=1 (19,665 API hits) |
| `plugin` | 19,473 | done=1 (20,587 API hits) |
| `datapack` | 9,972 | done=1 (16,513 API hits) |
| `shader` | 1,086 | done=1 (1,168 API hits) |

**Total Ideas Tracked:** `150` - DONE: **127** | PARTIAL: **10** | NOT DONE: **1** | OPTIONAL / DOCUMENTED: **12**. Entries that claimed more than the code did were corrected in phase 10.

> Living catalog: `slug (type, N dl)` citations mark **niche gems (`<5,000` dl)** and **tiny gems (`<500` dl)** mined across the full long tail.

## 1. Lighting & Shadows

| ID | Idea | Verified Modrinth Citations (Popular + Niche <5k) | Cross-Game Ref | UHD 605 Strategy | Status |
|---|---|---|---|---|---|
| `LGT-01` | Smooth 4-corner vertex ambient occlusion (AO) with diagonal flip & partial-block contact shade | `sodium-shadowy-path-blocks (mod, 27570738 dl)` | Minecraft / Vintage Story | CPU vertex AO during chunk mesh build (zero GPU cost) | **DONE (Phase 1)** |
| `LGT-02` | Warm flickering 2700K torch/lava/lantern blocklight without costly dynamic shadow maps | `firelight (mod, 1869 dl)` *(niche)* | Skyrim / Valheim | CPU scalar flicker + `blk^2` falloff in fragment shader | **DONE (Phase 1)** |
| `LGT-03` | Handheld and moving-source dynamic lights (torches, lanterns, dropped items, emissive entities) | `lambdynamiclights (mod, 68246584 dl)`; `dynamic-light-shader (shader, 18548 dl)` | Skyrim / BotW | Capped 4 branchless `invR2` analytic point lights (`op_fx_prog_` / entity / cutout VS) | **DONE (Phase 3c)** |
| `LGT-04` | Colored local lights tinted by source block/material | `just-colored-lighting (shader, 725650 dl)`; `polytone (mod, 21109687 dl)` | Teardown / Terraria | Small capped light palette or 4-bit nibbles; avoid full-scene GI | **DONE (Phase 5)** |
| `LGT-05` | Localized emissive ore flecks, portals & glowing eyes in darkness | `glowing-emissive-ores (resourcepack, 582788 dl)`; `emissive-nether-portals (resourcepack, 1522 dl)` *(niche)*; `eyes-in-the-dark (resourcepack, 1258 dl)` *(niche)*; `oreglowresourcepack (resourcepack, 1 dl)` *(tiny)* | Subnautica / Hytale | LabPBR `spec.a` emissive mask (no extra dynamic lights) | **DONE (Phase 1 ores)** |
| `LGT-06` | Warm directional sun/moon lighting with soft selectable shadow quality | `bloop-shaders (shader, 2061650 dl)`; `aurelia-shaders (shader, 11834 dl)` | Valheim / BotW | Dual-buffer D16 texel-snapped PCF shadow map (`512` balanced L3-fit / `1024` high, zero blit w/o entities) | **DONE (Phase 3c)** |
| `LGT-07` | Light carving small visibility pockets inside dense cave/night fog | `reverie_shader (shader, 499100 dl)`; `variancefog (shader, 277 dl)` *(tiny)* | Outer Wilds / Alan Wake | Single distance/height fog term attenuated by blocklight | **DONE (Phase 4)** |
| `LGT-08` | Soft hemisphere sky/ground bounce light baseline for integrated GPUs | `clear-frame (modpack, 9 dl)` *(tiny)* | Enshrouded / Teardown | Analytic hemisphere fill + BFS sky light | **DONE (Phase 1)** |
| `LGT-09` | Subsurface scattering (SSS) backlit leaves, grass & foliage | `fastpbr (shader, 2026502 dl)` | BotW / RDR2 | Wrap Lambert + view-backlit `vl^3` term in cutout FS | **DONE (Phase 1)** |
| `LGT-10` | Torchlit pitch-black darkness mood preset for horror/spelunking | `brokenlegacy (modpack, 11 dl)` *(tiny)* | Vintage Story / Valheim | Exposure, ambient floor & fog curve preset override | **DONE (Phase 4)** |
| `LGT-11` | Moving block/contraption local light accents | `contraption-lights-compat (mod, 1872 dl)` *(niche)* | Source / Teardown | Tiny radius additive pass for dynamic props | **DONE (Phase 5)** |
| `LGT-12` | Eye adaptation / auto-exposure & restrained HDR bloom | `reverie_shader (shader, 499100 dl)` | Source / RDR2 / Skyrim | Fast zero-`pow()` ACES done; add slow skylight exposure lerp & quarter-res bloom | **DONE (Phase 5)** |

## 2. PBR & Materials

| ID | Idea | Verified Modrinth Citations (Popular + Niche <5k) | Cross-Game Ref | UHD 605 Strategy | Status |
|---|---|---|---|---|---|
| `PBR-01` | LabPBR 1.3 albedo/normal/AO/smoothness/F0/emissive on DXT5/BC7 texture arrays + warm disk cache | `fastpbr (shader, 2026502 dl)`; `spbr (resourcepack, 976535 dl)`; `seraphic-pbr (resourcepack, 205259 dl)`; `dirt-rt (mod, 187030 dl)`; `transmission_pbr (resourcepack, 5 dl)` *(tiny)* | Enshrouded / Modern AAA | Compressed `GL_TEXTURE_2D_ARRAY`, early-Z opaque FS, disk mip cache | **DONE (Phase 1)** |
| `PBR-02` | Distance-faded tangent-space normal relief preventing far-field shimmer | `fastpbr (shader, 2026502 dl)` | RDR2 / Modern AAA | `dist2 < 784` (28m) cutoff + linear `nFade` 8..28m | **DONE (Phase 1)** |
| `PBR-03` | Close-up-only optional parallax occlusion mapping (POM) on stone/brick/planks | `parallax-pbr (resourcepack, 119090 dl)`; `3d-displacement-test-shader (shader, 7442 dl)` | Skyrim / Teardown | 4-6 step optional POM within 10m only (off by default on UHD 605) | **OPTIONAL (M4)** |
| `PBR-04` | Seamless connected glass, paths, tree stumps & vines eliminating grid seams | `continuity (mod, 84492101 dl)`; `clean-connected-glass (resourcepack, 2286168 dl)`; `connected-paths (resourcepack, 2143252 dl)`; `connected-borderless-glass (resourcepack, 1514 dl)` *(niche)*; `connected-vines (resourcepack, 1287 dl)` *(niche)*; `smooth-glass (resourcepack, 1262 dl)` *(niche)*; `treestumps (resourcepack, 1 dl)` *(tiny)* | Vintage Story / Terraria | Neighbor UV-trim borderless glass & grass/podzol/mycelium CTM (`--ctm`) | **DONE (Phase 3)** |
| `PBR-05` | Grass-side biome overlay transitions blending dirt edges naturally | `connected-paths (resourcepack, 2143252 dl)` | BotW / Valheim | Biome tint masked by grass-side alpha channel | **DONE (Phase 1)** |
| `PBR-06` | Animated flipbook block textures (water, lava, fire, furnace, portals, machinery) | `animatica (mod, 22350481 dl)`; `animated-furnace (resourcepack, 1294 dl)` *(niche)* | Minecraft / Hytale | Batched UV/layer frame stepping (water scroll done) | **DONE (Phase 4 SS2P v2)** |
| `PBR-07` | Subtle weathering, erosion & worn-surface block variants | `weathering-erosion-plus (modpack, 14 dl)` *(tiny)*; `realistic-craft-modpack (modpack, 4 dl)` *(tiny)* | Source / RDR2 | Deterministic position-hash variant selection in mesher | **DONE (Phase 5)** |
| `PBR-08` | Vanilla-preserving material polish preset keeping familiar readability | `chocolatemodpack (modpack, 112428 dl)` | Minecraft | Toggleable subtle normal/spec blend strength uniform | **DONE (Phase 4 --pbr-strength)** |
| `PBR-09` | Contextual container & GUI skins matching block materials | `optigui (mod, 29376909 dl)` | Skyrim / Vintage Story | Cached per-container UI atlas variants | **NOT DONE**: container screens come from the resource pack instead |
| `PBR-10` | Material-driven block color, tint & sound metadata maps | `polytone (mod, 21109687 dl)` | Vintage Story | Compact lookup table loaded alongside `.ss2pack` | **DONE (Phase 5)** |
| `PBR-11` | Faithful 64x default crisp pack with real entity/mob/armor skins (`SS2S v1`) | `faithful-64x (resourcepack, 8082516 dl)` | Minecraft HD | Default showcase pack (233 primary layers, 11.1 MB + 768 KiB skin array) | **DONE (Phase 2)** |

## 3. Sky & Atmosphere

| ID | Idea | Verified Modrinth Citations (Popular + Niche <5k) | Cross-Game Ref | UHD 605 Strategy | Status |
|---|---|---|---|---|---|
| `SKY-01` | Rayleigh/Mie time-of-day sky transitions & distinct dimension palettes | `principal (shader, 9025 dl)`; `ultra-realistic-pbr-shader-pack (shader, 7045 dl)`; `all4 (shader, 206 dl)` *(tiny)*; `nova-end-sky (resourcepack, 3 dl)` *(tiny)* | BotW / RDR2 | Analytic sky FS at reversed-Z 0.0 (overworld done; add Nether/End) | **DONE (Phase 1 overworld)** |
| `SKY-02` | Pack-authored rotating day/night/storm skybox presets | `skyboxify (mod, 17392280 dl)`; `nuit (mod, 15383836 dl)`; `eveningsky (resourcepack, 496 dl)` *(tiny)*; `realistic-skypack (resourcepack, 487 dl)` *(tiny)*; `storm-sky (resourcepack, 6 dl)` *(tiny)* | Skyrim / Outer Wilds | Low-cost cubemap/panorama blend inside sky pass | **PARTIAL**: four built-in skies; pack skyboxes are not read |
| `SKY-03` | Organic rotated domain-warped clouds (`uCloudTex`) with sun-offset shading & god rays | `better-clouds (mod, 5972004 dl)`; `aurora-fantasy (shader, 249592 dl)`; `galaxys-shaders-zekyoo (shader, 4852 dl)` *(niche)*; `clouds-unbound (mod, 300 dl)` *(tiny)* | TotK / Enshrouded | Seamless 256x256 `RG8` rotated cumulus clouds done; quarter-res god rays later | **DONE (Phase 2 clouds)** |
| `SKY-04` | Rare celestial events: auroras, eclipses, moon phases & Milky Way detail | `aurora-fantasy (shader, 249592 dl)`; `3d-earth-moon (resourcepack, 1389 dl)` *(niche)*; `mxsxc1_moon (resourcepack, 1345 dl)` *(niche)*; `berserkeclipse (shader, 0 dl)` *(tiny)* | Skyrim / The Long Dark / Outer Wilds | 8 Moon phases, Milky Way diagonal nebula & Aurora ribbons in `tworld_sky_v6` | **DONE (Phase 3)** |
| `SKY-05` | Aerial perspective Mie fog & controllable biome distance haze | `atmospherics (mod, 1353046 dl)`; `foggy-fog (resourcepack, 1280 dl)` *(niche)* | BotW / Valheim | Smoothstep distance fog + `m^6` Mie glow in world FS (`--fog/--no-fog`) | **DONE (Phase 1 aerial fog)** |
| `SKY-06` | Depth-weighted cave fog deepening mystery underground | `fogged (mod, 303 dl)` *(tiny)* | Subnautica / Valheim | Y-depth & skylight fog multiplier in `tworld_op_v7` | **DONE (Phase 3)** |
| `SKY-07` | Trailer-inspired & mood-driven atmosphere profiles | `immersed-with-shaders (modpack, 162837 dl)`; `mcte (modpack, 64157 dl)`; `trailer-nostalgic-journey (modpack, 5 dl)` *(tiny)* | RDR2 / BotW | Curated uniform presets (sky/fog/exposure/LUT) | **DONE (Phase 5)** |

## 4. Water & Liquids

| ID | Idea | Verified Modrinth Citations (Popular + Niche <5k) | Cross-Game Ref | UHD 605 Strategy | Status |
|---|---|---|---|---|---|
| `WTR-01` | Seamless 6-wave non-orthogonal ripple normals (`uWaveTex`), distance damping, soft Fresnel & GGX sun glint | `stereos-default-plus (shader, 431220 dl)`; `low-water (shader, 22525 dl)`; `source-water (shader, 3998 dl)` *(niche)* | Subnautica / Valheim / RDR2 | Dedicated `early_fragment_tests` `tr_prog_` (`tworld_tr_v4`, mipmapped `RG8` waves) | **DONE (Phase 2)** |
| `WTR-02` | Distinct water, lava & underwater motion, color and tint profiles | `stereos-default-plus (shader, 431220 dl)`; `bcl (resourcepack, 4681 dl)` *(niche)*; `lumen_nm (shader, 221 dl)` *(tiny)* | Valheim / Enshrouded | Water UV scroll done; add lava crust flipbook & underwater tint | **DONE (Phase 4)** |
| `WTR-03` | Adjustable water clarity & Beer-Lambert depth absorption | `more-transparent-fluid (resourcepack, 3 dl)` *(tiny)*; `clearerwater (resourcepack, 2 dl)` *(tiny)* | Subnautica / BotW | Zero-blit vertex-interpolated 4-corner Beer-Lambert depth absorption | **DONE (Phase 3c)** |
| `WTR-04` | Underwater caustics & bubbles rising to pop at the water surface | `make_bubbles_pop (mod, 14409517 dl)` | Subnautica / BotW | Dual-sin caustics + small pooled bubble particles | **DONE (Phase 4)** |
| `WTR-05` | Waterfall cascades, shoreline foam & flowing-stream visual/audio cues | `particular (mod, 15075129 dl)`; `driftwild (modpack, 5 dl)` *(tiny)*; `elemental-spark (modpack, 5 dl)` *(tiny)* | BotW / Sea of Thieves / Skyrim | Edge depth foam + frothy vertical cascade + pooled mist sprites | **DONE (Phase 3)** |

## 5. Weather & Seasons

| ID | Idea | Verified Modrinth Citations (Popular + Niche <5k) | Cross-Game Ref | UHD 605 Strategy | Status |
|---|---|---|---|---|---|
| `WTH-01` | Grounded camera-aware rain streaks & surface splash ripples | `particle-rain (mod, 24593217 dl)` | RDR2 / BotW | Overcast storm sky + readable slanted streaks/splashes culled indoors (`sky_light < 12`) | **DONE (Phase 3c)** |
| `WTH-02` | Reactive rain wetness/puddles & upward-facing surface snow accumulation | `snowimagined (shader, 151651 dl)`; `nova-reimagined (shader, 17686 dl)`; `snow-real-magic (mod, 8641111 dl)`; `winter-overhaul-vanilla (resourcepack, 1475 dl)` *(niche)* | RDR2 / Driveclub / Skyrim | Procedural `+Y` puddle wetness gloss + Better Snow mesher | **DONE (Phase 3)** |
| `WTH-03` | Unified wind direction tilting rain, snow & foliage together | `atmospheric-wind-sway (mod, 304 dl)` *(tiny)* | Ghost of Tsushima / BotW | Single global `uWindVec` uniform shared across shaders & particles | **DONE (Phase 4)** |
| `WTH-04` | Seasonal biome foliage, birch/log & weather palette cycle | `fabric-seasons (mod, 10222782 dl)`; `serene-seasons (mod, 8295000 dl)`; `spring-shaders (shader, 337388 dl)`; `snow-grass (resourcepack, 500 dl)` *(niche)*; `izmaosts-autumnal-birch (resourcepack, 499 dl)` *(tiny)*; `golden-birch-leaves (resourcepack, 493 dl)` *(tiny)*; `all4 (shader, 206 dl)` *(tiny)*; `storm-survival-mentality (modpack, 16 dl)` *(tiny)* | Vintage Story / Forza | Hue-shift LUT uniform over biome tint table (zero rebuild) | **DONE (Phase 4 --season)** |
| `WTH-05` | Cozy winter mood preset (cool light, snow ambience, calm HUD/audio) | `blockfrost-lite (modpack, 14 dl)` *(tiny)* | The Long Dark / Skyrim | One-click atmosphere + palette + precipitation preset | **DONE (Phase 5)** |
| `WTH-06` | Subtle high-contrast outline edge on deceptive powder snow | `fishys-powdersnow (resourcepack, 488 dl)` *(tiny)* | Minecraft | Optional authored texture border variant | **OPTIONAL (M5)** |

## 6. Foliage & Terrain Detail

| ID | Idea | Verified Modrinth Citations (Popular + Niche <5k) | Cross-Game Ref | UHD 605 Strategy | Status |
|---|---|---|---|---|---|
| `FOL-01` | Coherent wind-swaying grass, flowers & leaves + local player brush-aside | `sway (mod, 690264 dl)`; `fancywind (shader, 6396 dl)`; `knishles-animated-foliage (resourcepack, 1498 dl)` *(niche)*; `tree-shader (shader, 193 dl)` *(tiny)* | BotW / Ghost of Tsushima | Wind sway done in `cu_prog_`; add 4 nearest entity bend uniforms | **DONE (Phase 4)** |
| `FOL-02` | Bushier multi-plane leaf canopies & richer foliage tones | `better-leaves (resourcepack, 23044139 dl)`; `fancyfast-bushy-leaves (resourcepack, 1717245 dl)`; `bushy-f8thful-leaves (resourcepack, 1292 dl)` *(niche)*; `darker-folliage-leaves-and-woods (resourcepack, 1289 dl)` *(niche)* | BotW / Valheim | Angled overflowing cross-cards on exposed leaves in `fl_vbo_` (56m cull) | **DONE (Phase 2)** |
| `FOL-03` | Varied low-poly 3D flowers, ferns, tall grass, dead bushes & seagrass | `fresh-flowers-and-plants (resourcepack, 1651253 dl)`; `allure-3d-plants (resourcepack, 113313 dl)`; `toastys-fresher-ferns (resourcepack, 1312 dl)` *(niche)*; `cubic-flowers (resourcepack, 1310 dl)` *(niche)*; `montanas-variated-grass (resourcepack, 499 dl)` *(tiny)*; `hyperberrys-fresh-ferns (resourcepack, 2 dl)` *(tiny)*; `dead-bush-variation (resourcepack, 1 dl)` *(tiny)*; `seagrass-variation (resourcepack, 1 dl)` *(tiny)* | Vintage Story / BotW | Deterministic position-hash variant selection from shared meshes | **DONE (Phase 5)** |
| `FOL-04` | Sparse 3D leaf litter, fallen forest branches & randomized moss tufts | `tonis-3d-leaf-litter (resourcepack, 1533 dl)` *(niche)*; `perfect-leaf-litter (resourcepack, 1438 dl)` *(niche)*; `starrys-randomized-moss (resourcepack, 1437 dl)` *(niche)*; `minecraft-more-forest (mod, 306 dl)` *(tiny)* | RDR2 / BotW / Vintage Story | Chunk-baked ground clutter quads culled past 32-48m | **DONE (Phase 5)** |
| `FOL-05` | 3x3 smooth biome tint blending & randomized cross-flora position jitter | `atmospherics (mod, 1353046 dl)` | BotW / Minecraft | Computed once at chunk mesh build (zero runtime GPU cost) | **DONE (Phase 1)** |
| `FOL-06` | Falling autumn/blossom leaves & glowing meadow fireflies | `fallingleaves (mod, 29280019 dl)`; `add-some-atmosphere (mod, 270 dl)` *(tiny)* | Ghost of Tsushima / BotW | Pooled distance-culled spiraling leaves & dusk fireflies | **DONE (Phase 3)** |
| `FOL-07` | Varied landforms, dramatic cliff silhouettes & horizon landmarks | `terralith (mod, 26182370 dl)`; `tectonic (mod, 18703376 dl)` | BotW / Enshrouded | Coarse distant terrain skirt LOD beyond chunk radius | **DONE (Phase 5)** |
| `FOL-08` | Connected seamless grass sides matching top turf on slopes (`BetterGrassify`) | `bettergrassify (mod, 20084078 dl)`; `fast-better-grass (resourcepack, 14974370 dl)`; `lambdabettergrass (mod, 2377642 dl)` | BotW / Valheim | Zero-cost mesher swap to `FACE_POS_Y` when `(wx+nx, wy-1, wz+nz)` is grass | **DONE (Phase 2)** |
| `FOL-09` | Dense short-grass meadow edge tufts breaking flat block edges | `better-foliage-renewed (mod, 1156420 dl)`; `better-foliage-legacy-edition (mod, 3023 dl)` *(niche)* | Ghost of Tsushima / BotW | Subtle 0.34-block crossed grass tufts on edge/random turf in `fl_vbo_` | **DONE (Phase 2)** |

## 7. 3D Block Models & World Detail

| ID | Idea | Verified Modrinth Citations (Popular + Niche <5k) | Cross-Game Ref | UHD 605 Strategy | Status |
|---|---|---|---|---|---|
| `MOD-01` | Core fractional shapes: slabs, stairs, fences, panes, carpets, snow layers & lily pads | `3d-default (resourcepack, 1478356 dl)` | Minecraft / Vintage Story | Native emitters in `textured_world.cpp` (connecting panes, aligned sugar cane/crops, doors, trapdoors, ladders, sloped rails) | **DONE (Phase 3.1)** |
| `MOD-02` | Selective vanilla-shaped 3D upgrades (ladders, rails, bookshelves, flower pots, workstations, fences, books) | `rays-3d-ladders (resourcepack, 3009170 dl)`; `3d-default (resourcepack, 1478356 dl)`; `actually-3d-blocks-and-items (resourcepack, 300298 dl)`; `ulticraft-models-3d (resourcepack, 88569 dl)`; `better-rails (resourcepack, 1339 dl)` *(niche)*; `3d-voxel (resourcepack, 1286 dl)` *(niche)*; `3dbookshelves (resourcepack, 1251 dl)` *(niche)*; `zs-workspace (resourcepack, 498 dl)` *(tiny)*; `oaks-flower-pots (resourcepack, 498 dl)` *(tiny)*; `rusticsbooks (resourcepack, 491 dl)` *(tiny)*; `better-fences-architectdev (resourcepack, 2 dl)` *(tiny)* | Minecraft / Hytale | Clean single-pass ladders (`65`), sloped/curved rails (`27/28/66/157`), corner stairs, wall vines, crops, fences/walls/gates, doors/trapdoors, chests, beds, cactus, farmland, pressure plates, buttons, cake, anvil, hopper | **DONE (Phase 3.2)** |
| `MOD-03` | Fix tiny hairline seam gaps between adjoining block/item model faces | `modelfix (mod, 34884427 dl)` | Source / Modern AAA | `0.00035f` opaque face expansion epsilon in mesher | **DONE (Phase 3)** |
| `MOD-04` | Batched/LOD block-entity meshes & simplified geometry for dense item frames | `ebe (mod, 26639940 dl)`; `simple-item-frames (resourcepack, 486 dl)` *(tiny)* | Sodium / Modern AAA | Static cached meshes + distance LOD simplification | **DONE (Phase 5)** |
| `MOD-05` | Wall-mounted tilted torches & animated furnace/machinery accents | `modern-torches (resourcepack, 1354 dl)` *(niche)*; `animated-furnace (resourcepack, 1294 dl)` *(niche)* | Skyrim / Valheim | Tilted wall torches (`meta 1..4`) + floating ember sparks | **DONE (Phase 3 torches)** |
| `MOD-06` | Non-blocky terrain slopes & marching-cubes smooth natural landforms | `nocubes (mod, 79341 dl)`; `saros-slopes (mod, 1891 dl)` *(niche)* | Valheim / Vintage Story | Optional toggleable smoothed terrain mesher (keep collision voxel-exact) | **DONE (Phase 5)** |
| `MOD-07` | True 3D rounded octagonal tree logs with 45° bevel normals & continuous bark UV | `round-logs-heycronus (resourcepack, 17768 dl)` | Valheim / Vintage Story | Watertight 8-sided chamfered vertical trunks (`c=0.22`) in unculled bucket 6 | **DONE (Phase 2)** |

## 8. Entities, Skins, Mobs & Expressions

| ID | Idea | Verified Modrinth Citations (Popular + Niche <5k) | Cross-Game Ref | UHD 605 Strategy | Status |
|---|---|---|---|---|---|
| `ENT-01` | Articulated Minecraft 1.8.9 player & mob rigs with real Faithful 64x skins & animations | `entity-model-features (mod, 112668216 dl)`; `fresh-animations (resourcepack, 55502324 dl)`; `fa-player-extension (resourcepack, 5976374 dl)`; `fa-player-extension-plusjust-expressions (resourcepack, 859430 dl)`; `animated-eyes-overhaul (resourcepack, 490 dl)` *(tiny)*; `dynamica (resourcepack, 2 dl)` *(tiny)* | Hytale / BotW | Single-draw `EntityPartGPU` (64B) skinned rigs: Steve/Alex/Ari/Kai, Zombie, Skeleton, Creeper, Villager | **DONE (Phase 2)** |
| `ENT-02` | Emissive creature details & biome-aware mob variants (creepers, zombies, traders, snow golems) | `entitytexturefeatures (mod, 118899654 dl)`; `fresh-animations-emissive (resourcepack, 2106532 dl)`; `more-zombie-variations-plus-fresh-animations (resourcepack, 363652 dl)`; `biomes-wandering-traders-with-fresh-animations (resourcepack, 4945 dl)` *(niche)*; `bettercreeperz (resourcepack, 4426 dl)` *(niche)*; `super-cute-snowman-x-fresh-animations (resourcepack, 1277 dl)` *(niche)*; `biomemobs (resourcepack, 216 dl)` *(tiny)* | RDR2 / Valheim | Layer 15 emissive hostile eyes + eye blink done; biome variants next | **PARTIAL**: emissive eyes; no mob variants by biome |
| `ENT-03` | Raised 3D player skin layers (hat, jacket, sleeves, trousers) | `3dskinlayers (mod, 89867088 dl)` | Minecraft / Hytale | Alpha-cutout outer boxes on articulated player rig | **DONE (Phase 2)** |
| `ENT-04` | Injured creature posture / limp animation showing health diegetically | `thfa (resourcepack, 83859 dl)` | Monster Hunter / RDR2 | Hurt recoil lean (`hurt_ticks > 0`) on player/zombie/skeleton | **DONE (Phase 3)** |
| `ENT-05` | Refined horse & rideable animal proportions and textures | `natural-horses-3d (resourcepack, 3 dl)` *(tiny)* | RDR2 / Skyrim | Modest bone-count sculpted mesh & pack texture | **DONE (phase 10)**: real horse model with every coat, donkey, mule, undead |
| `ENT-06` | Sparse ambient wildlife & birds making landscapes feel inhabited | `ruffled-feathers (datapack, 252 dl)` *(tiny)*; `driftwild (modpack, 5 dl)` *(tiny)* | RDR2 / BotW / Skyrim | Client-only low-count flapping billboard flocks | **DONE (Phase 5)** |
| `ENT-07` | Expanded 3D worn armor, trim accents & durability-driven battleworn wear | `fyoncles-3d-trims (resourcepack, 1316668 dl)`; `expanded-entity-armor-model (resourcepack, 486 dl)` *(tiny)*; `battleworn-3d (resourcepack, 4 dl)` *(tiny)* | Skyrim / Enshrouded | Diamond/iron/gold + leggings cutout plates done; add trim & wear states | **DONE (Phase 5)** |
| `ENT-08` | Flexible bendy/curved player & mob limbs escaping rigid hinge boxes | `bendy-lib (mod, 1670078 dl)` | Hytale / Pixar | Optional 2-segment split elbow/knee bend on hero players | **DONE (phase 10)**: knees and elbows that bend, also under armor and raised skin layers |

## 9. Procedural Animations & Physics

| ID | Idea | Verified Modrinth Citations (Popular + Niche <5k) | Cross-Game Ref | UHD 605 Strategy | Status |
|---|---|---|---|---|---|
| `ANM-01` | Layered contextual action, locomotion & sleeping animations | `not-enough-animations (mod, 99797990 dl)`; `fresh-smooth (modpack, 1666408 dl)`; `actions-java (modpack, 69359 dl)`; `faootb (modpack, 42926 dl)`; `bedrock-sleeping-animation (mod, 298 dl)` *(tiny)*; `animated-actions-pack (modpack, 11 dl)` *(tiny)* | Hytale / BotW / RDR2 | Velocity-driven vanilla 1.8.9 `limb_swing` (calm AFK idle breathing; animated showcase combat fighters) | **DONE (Phase 5)** |
| `ANM-02` | Weighty 3D tool/weapon swing arcs + classic 1.7 animation option | `mace-but-3d-resourcepack (resourcepack, 881304 dl)`; `dynamic-gear (resourcepack, 4888 dl)` *(niche)*; `pickaxe-drills (resourcepack, 1507 dl)` *(niche)*; `oam (mod, 296 dl)` *(tiny)* | BotW / Elden Ring / MC 1.7 | Keyframed client viewmodel arc preserving deterministic hit timing | **DONE (Phase 5)** |
| `ANM-03` | Lightweight cosmetic block-break debris & settling physics | `physicsmod (mod, 25302899 dl)`; `physicsinmc (modpack, 4 dl)` *(tiny)* | Teardown / Source | Instanced small tumbling cubes (capped active count, no world RB) | **DONE (Phase 5)** |
| `ANM-04` | Rotating 3D dropped items & optional subtle floor-item outline glow | `mb3d-items-pack (resourcepack, 434331 dl)`; `realistic-3d-book-drops (resourcepack, 1320 dl)` *(niche)*; `item-outlines (mod, 292 dl)` *(tiny)* | Valheim / RDR2 | Instanced low-poly drops + optional tint outline | **DONE (Phase 5)** |
| `ANM-05` | Smooth progressive block-break crack animation | `smooth-breaking-animation (resourcepack, 492 dl)` *(tiny)* | Teardown / Rust | Continuous crack frame progression on existing decal overlay | **DONE (Phase 5)** |
| `ANM-06` | Cosmetic knockback/death ragdoll limb reactions | `ragdoll-reactions (mod, 268256 dl)`; `sable-ragdoll-corpse (mod, 201768 dl)` | Source / RDR2 | Client-only capped active rigid-limb fadeouts (zero server impact) | **PARTIAL**: vanilla fall-over, hit flinch; no ragdolls |
| `ANM-07` | Subtle footprint & ground disturbance decals on soft snow/sand/mud | `tread-lightly-aspctt (mod, 4462 dl)` *(niche)* | RDR2 / Valheim | Tiny fading decal ring buffer | **DONE (Phase 5)** |

## 10. Particles & FX

| ID | Idea | Verified Modrinth Citations (Popular + Niche <5k) | Cross-Game Ref | UHD 605 Strategy | Status |
|---|---|---|---|---|---|
| `PRT-01` | Context-aware ambient motes, sparks, waterfall mist & visuality bursts | `visuality (mod, 32325895 dl)`; `particular (mod, 15075129 dl)`; `driftwild (modpack, 5 dl)` *(tiny)* | Subnautica / Skyrim | Single-draw `ParticleRenderer` (2048 pool, mist/smoke/embers/leaves/fireflies) | **DONE (Phase 3)** |
| `PRT-02` | Restrained translucent/smaller particles with per-type occlusion & density controls | `particle-core (mod, 20987376 dl)`; `alpha-particles-trasparent-particles (resourcepack, 4944 dl)` *(niche)*; `smaller-particles (resourcepack, 4816 dl)` *(niche)* | Source / Unreal | `--particles all/decreased/minimal/off` + indoor sky-light cull | **DONE (Phase 3)** |
| `PRT-03` | Distinct crit/hit sparks, fireworks, potion signatures, confetti & spinning star XP orbs | `confetti (mod, 1862 dl)` *(niche)*; `black-red-crit-particles (resourcepack, 1421 dl)` *(niche)*; `better-fireworks-particles (resourcepack, 1407 dl)` *(niche)*; `enhanced-potion-particles (mod, 305 dl)` *(tiny)*; `star-orbs (mod, 300 dl)` *(tiny)* | BotW / Hollow Knight | `spawn_burst` hit & crit sparks wired in online combat | **DONE (phase 10)**: vanilla sprites for all 1.8.9 particles, XP orbs, explosions, lightning |
| `PRT-04` | Torch flame flicker billboards & curling chimney/hearth smoke plumes | `modern-torches (resourcepack, 1354 dl)` *(niche)* | Valheim / RDR2 | Additive torch embers + wind-drifting chimney/furnace smoke | **DONE (Phase 3)** |

## 11. First-Person & Combat Feel

| ID | Idea | Verified Modrinth Citations (Popular + Niche <5k) | Cross-Game Ref | UHD 605 Strategy | Status |
|---|---|---|---|---|---|
| `CMB-01` | Full-body first-person presence (visible torso/legs when looking down) | `freshfirstperson (mod, 7170 dl)` | Mirror's Edge / Cyberpunk | Offset rig back at high pitch; hide occluded parts | **DONE (Phase 5)** |
| `CMB-02` | Tunable hand/held-item pose, lower fire overlay & lower shield comfort | `held-item-tweaks (mod, 318422 dl)`; `way-lower-shield (resourcepack, 1272 dl)` *(niche)*; `low-fire-overlay (resourcepack, 4 dl)` *(tiny)* | Source / Skyrim | Viewmodel transform uniforms & overlay crop (free) | **DONE (Phase 5)** |
| `CMB-03` | Visible eating bite progression & drinking drain animations | `munch (mod, 1848 dl)` *(niche)* | RDR2 / Zelda | Item texture frame swap during consumption | **DONE (Phase 5)** |
| `CMB-04` | Subtle helmet-specific first-person visor overlay | `helmet-overlay (mod, 1871 dl)` *(niche)* | Halo / Metroid Prime | Optional static 2D alpha frame | **OPTIONAL (M6)** |
| `CMB-05` | Context-sensitive dynamic crosshair responding to target/interaction | `dynamiccrosshair (mod, 23133793 dl)` | Portal / Source | Gap expansion on swing + red entity hover + cyan hit pulse | **DONE (Phase 3)** |
| `CMB-06` | Dedicated crisp PvP mode stripping heavy FX for instant readability | `pvpoptimized (modpack, 81474 dl)`; `killerplayz-pvp-pack (modpack, 7 dl)` *(tiny)* | CS2 / Competitive PvP | One-click profile keeping high clarity & lowest latency | **DONE (Phase 4c 168 FPS)** |
| `CMB-07` | VR-inspired sensory feedback & Fresnel hit rim flash on struck entities | `vr-experience-immersion-plus (modpack, 80033 dl)` | BotW / Elden Ring | Hurt tint done; add decaying Fresnel rim flash in entity FS | **DONE (Phase 4)** |

## 12. Camera & Post-Processing

| ID | Idea | Verified Modrinth Citations (Popular + Niche <5k) | Cross-Game Ref | UHD 605 Strategy | Status |
|---|---|---|---|---|---|
| `CAM-01` | Fast ACES filmic tone-mapping + single-pass 5-tap FXAA | `simply-upscaled (shader, 478340 dl)` | Source / Modern AAA | Zero-`pow()` ACES + FXAA done; add optional RCAS sharpen | **DONE (Phase 5)** |
| `CAM-02` | Vanilla-preserving warm/cool/vivid color-grading LUT presets | `filterlite-shaders (shader, 4529 dl)` *(niche)* | BotW / RDR2 | 5 mood presets (`natural`/`vibrant`/`cinematic`/`nostalgia`/`horror`) in resolve FS | **DONE (Phase 3)** |
| `CAM-03` | Stable over-the-shoulder & collision-aware third-person camera | `better-third-person (mod, 23508757 dl)`; `shoulder-surfing-reloaded (mod, 13622922 dl)` | RDR2 / Elden Ring | Smooth camera spring + voxel ray collision check | **PARTIAL**: third person stops at walls; no shoulder view |
| `CAM-04` | Diegetic edge cues for damage, fire, water & status effects | `enhancedvisuals (mod, 20991582 dl)` | Apex / Subnautica | Configurable low-overdraw alpha vignette quads | **DONE (Phase 4)** |
| `CAM-05` | Orbit, freeze-time & photo-mode camera with entity focus | `freeze-time (mod, 301 dl)` *(tiny)*; `fotogenic (mod, 298 dl)` *(tiny)*; `everyday-cinematic (modpack, 13 dl)` *(tiny)* | RDR2 / Cyberpunk | `--orbit` preset built; add in-game hotkey & photo UI | **DONE (Phase 5)** |
| `CAM-06` | Optional analog/CRT/VHS/PSX/body-cam/focus art filters | `body-camera-shader (shader, 1548280 dl)`; `ctrvcr (shader, 673004 dl)`; `lost-tape-shader (shader, 4744 dl)` *(niche)*; `osh (shader, 4246 dl)` *(niche)*; `focus-isma204913 (shader, 259 dl)` *(tiny)*; `cinematicminecraft (modpack, 4 dl)` *(tiny)* | Indie Horror / PSX | Single lightweight post-process toggle (off by default; no DoF) | **OPTIONAL (M6)** |

## 13. Spatial Audio, Reverb & Ambience

| ID | Idea | Verified Modrinth Citations (Popular + Niche <5k) | Cross-Game Ref | UHD 605 Strategy | Status |
|---|---|---|---|---|---|
| `AUD-01` | Wall occlusion, air absorption & dynamic cave/room acoustic reverb | `sound-physics-remastered (mod, 60154166 dl)`; `acoustic-lib (mod, 156 dl)` *(tiny)*; `echo-sound-engine (mod, 152 dl)` *(tiny)* | Source / Half-Life / Metro | Sky-light driven Schroeder comb cave echo in `SoundCueEngine` | **REMOVED (Phase 9)**: the reverb was the "annoying echo"; distance and stereo pan stay |
| `AUD-02` | Layered biome soundscapes, river rush & rain/thunder weather beds | `ambientsounds (mod, 43204757 dl)`; `alternative-rain-sounds (resourcepack, 682157 dl)`; `enhanced-audio-ambience (resourcepack, 197709 dl)`; `ambient-sounds (resourcepack, 1431 dl)` *(niche)* | RDR2 / BotW / Valheim | Voice-capped looping stems cross-faded by biome/time/skylight | **REMOVED (Phase 9)**: beds were synthesized, only real 1.8.9 sounds play now |
| `AUD-03` | Material-accurate footsteps & distinct cavern/block/disc/UI foley | `presence-footsteps (mod, 43083403 dl)`; `louder-steps (resourcepack, 4536 dl)` *(niche)*; `resident-evil-classic-footsteps (resourcepack, 1355 dl)` *(niche)*; `block-music-disc-sounds (resourcepack, 6 dl)` *(tiny)*; `rich-venture-atmospheric-dungeon-cavern-sfx (resourcepack, 1 dl)` *(tiny)*; `rich-venture-sci-fi-cyber-ui-sounds (resourcepack, 1 dl)` *(tiny)* | RDR2 / Skyrim / Vintage Story | Surface-tagged grass/stone/wood/sand/water steps + swing/click PCM | **DONE (Phase 3 footsteps/UI)** |
| `AUD-04` | Randomized multi-variant sound pools preventing audible repetition | `patpat-plushie (resourcepack, 5 dl)` *(tiny)* | Source / AAA Foley | 33 real vanilla MC 1.8.9 `.ogg` cues -> `SS2A v1` multi-variant pool + P47 `0x29 SoundEffect` + per-material dig sounds | **DONE (Phase 3.2 vanilla)** |
| `AUD-05` | Quietness-as-tension & eerie spatial horror audio cues | `a-quiet-place-death-angels (modpack, 41652 dl)`; `creepy-horror-sounds (mod, 1870 dl)` *(niche)* | Horror / Metro | Ambient ducking & sparse directional stingers | **REMOVED (Phase 9)** |
| `AUD-06` | Optional spatial proximity voice integration | `hoplite-for-lunar-client (modpack, 1105324 dl)`; `svc-for-lunar-client (modpack, 892255 dl)` | Lethal Company / Rust | Distance-attenuated stereo voice plugin with mute hotkey | **OPTIONAL (M8)** |
| `AUD-07` | Low-overhead ray-traced sound occlusion & room impulse reverb | `sound-physics-perfected (mod, 650985 dl)` | Source / Metro | 6-8 cached acoustic probe rays throttled at 10 Hz | **REMOVED (Phase 9)** |

## 14. HUD, UI & Typography

| ID | Idea | Verified Modrinth Citations (Popular + Niche <5k) | Cross-Game Ref | UHD 605 Strategy | Status |
|---|---|---|---|---|---|
| `UI-01` | Crisp scalable outline/SDF fonts plus compact & dyslexia-friendly font options | `caxton (mod, 987650 dl)`; `opendyslexicfont (resourcepack, 1568 dl)` *(niche)*; `betterfont (resourcepack, 1483 dl)` *(niche)*; `osmium-sans (resourcepack, 491 dl)` *(tiny)* | BotW / Valheim | Single 512x512 glyph atlas with soft drop shadow | **DONE (phase 9)**: the pack font in three sizes plus unicode, no SDF |
| `UI-02` | Calm dark/translucent/compact HUD & unified menu identity | `butterium-mojo (modpack, 53074 dl)`; `dark-hud (resourcepack, 4613 dl)` *(niche)*; `clean-hud (resourcepack, 4274 dl)` *(niche)*; `smoother-hotbar (resourcepack, 1426 dl)` *(niche)*; `transparent-ui-rspack (resourcepack, 498 dl)` *(tiny)*; `minimalistui (resourcepack, 494 dl)` *(tiny)*; `slimhud (resourcepack, 215 dl)` *(tiny)*; `transparent-inventory (resourcepack, 213 dl)` *(tiny)* | Destiny / BotW | Batched 2D flat translucent panels (no heavy full-screen blur) | **DONE (Phase 5)** |
| `UI-03` | Hover-only animated buttons, smooth chat slide/fade & animated HUD pills | `dynamic_island (mod, 1885 dl)` *(niche)*; `fast-animated-xp-bar (resourcepack, 1375 dl)` *(niche)*; `smoothchat (mod, 304 dl)` *(tiny)*; `animated-buttons-for-default-dark-mode (resourcepack, 213 dl)` *(tiny)* | Modern UI / BotW | Simple alpha/offset easing; paused when inactive | **DONE (Phase 5)** |
| `UI-04` | Visual enchantment tooltips, F1 clean screenshot & human-readable debug view | `betterf3 (mod, 38050042 dl)`; `visual-enchantment-tooltips (resourcepack, 1304 dl)` *(niche)* | Vintage Story / Modern UI | Color-coded F3 (`--f3`/`F3`), compact `--fps-hud` pill, `F1` hide HUD & live `O`/`F9` Graphics Menu | **DONE (phase 10)**: full tooltips with enchantments, lore, potion effects and item numbers |
| `UI-05` | Large customizable world-space station/location signage | `big-station-signs (mod, 1861 dl)` *(niche)* | Skyrim / Transit UI | Scaled text quads in world UI pass | **DONE (phase 10)**: text written on the signs themselves |

## 15. Immersion, Mood Presets & Storytelling Polish

| ID | Idea | Verified Modrinth Citations (Popular + Niche <5k) | Cross-Game Ref | UHD 605 Strategy | Status |
|---|---|---|---|---|---|
| `IMM-01` | Trailer-like curated world presentation without gameplay changes | `mcte (modpack, 64157 dl)`; `trailer-visuals-klimmer13631 (modpack, 10 dl)` *(tiny)* | MC Trailers | Layered independent visual presets | **DONE (Phase 5)** |
| `IMM-02` | Legacy console nostalgia visual & palette preset | `wonderland-legacy-edition (modpack, 81718 dl)`; `trailer-nostalgic-journey (modpack, 5 dl)` *(tiny)* | Legacy Console MC | Gamma/saturation/fog/HUD preset | **DONE (Phase 5)** |
| `IMM-03` | Horror-through-restraint mood preset (dark nights, dense fog, sparse cues) | `the-horrors-in-the-fog (modpack, 866867 dl)`; `brokenlegacy (modpack, 11 dl)` *(tiny)* | Silent Hill / Valheim | Fog/exposure/audio preset toggle | **DONE (Phase 4)** |
| `IMM-04` | Cozy hearth glow & seasonal home-building mood | `all-of-create-cozy (modpack, 13 dl)` *(tiny)*; `blockfrost-lite (modpack, 14 dl)` *(tiny)* | Valheim / Skyrim | Warm glowing windows done; add hearth smoke & embers | **DONE (Phase 5)** |
| `IMM-05` | Coherent biome-paired textures, skies, mobs & audio storytelling | `polytone (mod, 21109687 dl)`; `the-familiar-but-updated (modpack, 14 dl)` *(tiny)* | RDR2 / Vintage Story | Shared biome state drives sky/fog/tint/variant/audio | **DONE (Phase 5)** |
| `IMM-06` | Cross-game: BotW/TotK painterly aerial fog & bright horizon readability | `atmospherics (mod, 1353046 dl)` | Zelda BotW / TotK | Sky-matched Mie haze & lifted hemisphere ambient | **DONE (Phase 1)** |
| `IMM-07` | Cross-game: RDR2 living world (foley, smoke, wildlife, weather transitions) | `ambientsounds (mod, 43204757 dl)`; `presence-footsteps (mod, 43083403 dl)` | RDR2 | Combined M5-M7 weather + particles + foley | **DONE (Phase 5)** |
| `IMM-08` | Cross-game: Subnautica underwater depth clarity, caustics & muffled audio | `make_bubbles_pop (mod, 14409517 dl)` | Subnautica | Depth absorption + caustics + 500 Hz LPF | **DONE (Phase 5)** |
| `IMM-09` | Cross-game: Teardown crisp voxel debris & warm-vs-cool lighting contrast | `physicsmod (mod, 25302899 dl)` | Teardown | Warm torch bounce vs cool sky + tiny break cubes | **DONE (Phase 5)** |
| `IMM-10` | Cross-game: Vintage Story granular geology & crafted material feel | `seraphic-pbr (resourcepack, 205259 dl)` | Vintage Story | Layered LabPBR stone/ore packs; add CTM & 3D clutter | **DONE (Phase 5)** |

## 16. UHD 605 Low-End GPU Performance Tricks

| ID | Idea | Verified Modrinth Citations (Popular + Niche <5k) | Cross-Game Ref | UHD 605 Strategy | Status |
|---|---|---|---|---|---|
| `PRF-01` | Reversed-Z `[0,1]` depth buffer + 3 specialized Early-Z shaders + VS tangent frame (`tworld_op_v4`) | `makeup-ultra-fast-shaders (shader, 15461351 dl)` | Modern AAA | `kDirN[10]`/`kDirT[10]` moved to VS eliminating FS select chain (0 spills) | **DONE (Phase 2)** |
| `PRF-02` | 6-direction CPU opaque face culling + 56m far sub-pixel flora culling | `moreculling (mod, 81516301 dl)`; `cull-leaves (mod, 11618664 dl)` | Sodium / MoreCulling | Cutout/flora split VBOs + per-section eye-side face mask + bucket 6 bevels | **DONE (Phase 2)** |
| `PRF-03` | Chunk-baked geometry, instanced draws & batched immediate UI | `sodium (mod, 270933383 dl)`; `immediatelyfast (mod, 148629153 dl)`; `optimized-mangrove-propagule-models (resourcepack, 1343 dl)` *(niche)* | Sodium / Modern AAA | 64-byte `TexturedQuad` instanced draws + batched `HudRenderer` | **DONE (Phase 1)** |
| `PRF-04` | Visibility-first entity culling & selective distant-entity range caps | `entityculling (mod, 204603920 dl)`; `selective-entity-removal (mod, 1880 dl)` *(niche)* | Sodium | Voxel DDA culling exists; add per-class range cap for crowded scenes | **DONE (Phase 4c LOD)** |
| `PRF-05` | Pre-compressed DXT5/BC7 on-disk GPU mipmap cache & layer-by-layer streaming upload | `modernfix (mod, 88868665 dl)` | FerriteCore / Unreal | ~68 MiB RSS even at **512x**; warm load 1.2-4.5s | **DONE (Phase 1)** |
| `PRF-06` | Scalable integrated-GPU shader & quality presets | `makeup-ultra-fast-shaders (shader, 15461351 dl)`; `fps (modpack, 1808324 dl)`; `smm-ultra-light-weight-shader (shader, 6326 dl)`; `potatoptimized (modpack, 3 dl)` *(tiny)*; `ryukioptimization (modpack, 2 dl)` *(tiny)* | Console Engines | Specialized `op_prog_`/`op_fx_prog_` & natural FXAA resolve + `--quality low/balanced/high/ultra/pvp` + `O`/`F9` menu | **DONE (Phase 3c)** |
| `PRF-07` | Half-/quarter-resolution clouds, reflections & bloom passes | `simply-upscaled (shader, 478340 dl)`; `low-water (shader, 22525 dl)`; `filterlite-shaders (shader, 4529 dl)` *(niche)* | Unreal / BotW | Avoid full-res multi-pass blur on UHD 605 | **DONE (Phase 5)** |
| `PRF-08` | Hysteresis-guarded adaptive frame-pacing tuning | `quietframe (mod, 303 dl)` *(tiny)* | Console Engines | Scale only optional FX when rolling p95 exceeds budget | **DONE (Phase 5)** |
| `PRF-09` | Silent hardware headless EGL render-node QA & automated capture harness | *(internal tooling)* | Engine Tooling | `EGL_PLATFORM_DEVICE_EXT` `/dev/dri/renderD128` + `--headless --no-audio` | **DONE (Phase 1)** |
| `PRF-10` | Ultra-minimal 1x texture fallback mode | `monofast (resourcepack, 6 dl)` *(tiny)* | Retro / Minimal | Optional nearest-filtered 1x preset for ultra-low memory | **OPTIONAL** |
| `PRF-11` | Avoid default path tracing, voxel RT & dense global displacement on UHD 605 | `soft-voxels-lite (shader, 612176 dl)`; `zephyr-starlight (shader, 21340 dl)`; `3d-displacement-test-shader (shader, 7442 dl)` | Research Notes | Reference only; keep fast raster + analytic approximations default | **DOCUMENTED** |

## 17. OptiFine & Fabulously Optimized 100% Feature Parity Matrix

Every core feature from **OptiFine** and **Fabulously Optimized** (`fabulously-optimized (modpack, 20561336 dl)`), verified against `data/modrinth_catalog.sqlite`, tracked for native C++20 / OpenGL 4.6 parity in SlipperSteve2.

| ID | Feature | Verified Modrinth Citations | SlipperSteve2 Native Implementation | Status |
|---|---|---|---|---|
| `OF-01` | Smooth Zoom (`C`) + mouse-wheel zoom factor | `zoomify (mod, 77477293 dl)`; `ok-zoomer (mod, 5395782 dl)` | Hold `C` smooth FOV lerp + scroll (`--zoom-factor`) | **DONE (Phase 3)** |
| `OF-02` | Shader pipelines & LabPBR resource-pack shaders | `iris (mod, 206540341 dl)` | Native `TexturedWorldRenderer` (`tworld_*` HDR + shadows + water + ACES) | **DONE (Phase 3)** |
| `OF-03` | Dynamic handheld & moving entity lights | `lambdynamiclights (mod, 68246584 dl)` | 4 analytic point lights on world & entities (`--dynamic-lights`) | **DONE (Phase 3)** |
| `OF-04` | Connected textures (glass, grass, podzol, mycelium) | `continuity (mod, 84492101 dl)` | Mesher CTM UV-trim & Connected Grass (`--ctm`) | **DONE (Phase 3)** |
| `OF-05` | Better Snow on fences/plants/slabs adjacent to snow | `sodium-extra (mod, 115072123 dl)` | Mesher snow layer skirt (`--better-snow`) | **DONE (Phase 3)** |
| `OF-06` | Custom Entity Models (CEM) & player/mob animations | `entity-model-features (mod, 112668216 dl)` | Articulated 64B `EntityPartGPU` rigs (Steve/Alex/Ari/Kai/4 mobs) | **PARTIAL**: Fresh Moves formulas are built in; `.jem` files of other packs are not read |
| `OF-07` | Entity Texture Features (ETF) & emissive eyes | `entitytexturefeatures (mod, 118899654 dl)` | Layer 15 emissive mob eyes + periodic blink | **PARTIAL**: emissive eyes and blinking of the built-in textures; no ETF rules from packs |
| `OF-08` | Billowing 3D player capes | `capes (mod, 25755596 dl)` | 16-layer `SS2S v1` layers 12-14 (crimson/cobalt/creeper, `--capes`) | **DONE (Phase 9)**: real Mojang capes only, nobody gets an invented one |
| `OF-09` | Video settings / shader options overlay | `reeses-sodium-options (mod, 94103005 dl)`; `puzzle (mod, 28751357 dl)` | Live interactive `O`/`F9` Graphics & Shader Menu | **DONE (phase 10)**: settings menu with search, every option, saved to a file |
| `OF-10` | Entity culling (occlusion + distance) | `entityculling (mod, 204603920 dl)` | Voxel DDA occlusion + per-class range caps | **DONE (Phase 1)** |
| `OF-11` | Block face & leaf culling | `moreculling (mod, 81516301 dl)` | 6-direction CPU culling + 56m flora cull | **DONE (Phase 2)** |
| `OF-12` | Fast chunk/HUD batching & immediate draws | `immediatelyfast (mod, 148629153 dl)` | Persistent mapped instanced `TexturedQuad` & `HudQuad` pools | **DONE (Phase 1)** |
| `OF-13` | Low RAM & zero-leak texture/pool management | `ferrite-core (mod, 179144197 dl)`; `memoryleakfix (mod, 39900609 dl)` | Pre-compressed DXT5/BC7 disk cache (~72 MiB RSS) | **DONE (Phase 1)** |
| `OF-14` | Dynamic FPS throttling when unfocused | `dynamic-fps (mod, 77101837 dl)` | `unfocused_fps` Wayland sleep throttling (`--dynamic-fps`) | **DONE (Phase 1)** |
| `OF-15` | Smooth chunk fade-in on stream load | `fade-in-chunks (mod, 3077 dl)` *(niche)* | `0.35s` vertical/fade easing in `tworld_op_v7` streaming | **DONE (Phase 3)** |
| `OF-16` | Model Gap Fix (hairline seam elimination) | `modelfix (mod, 34884427 dl)` | `0.00035f` opaque face expansion epsilon | **DONE (Phase 3)** |
| `OF-17` | Smooth Biome Blend (`1x1`, `3x3`, `5x5`) | `sodium-extra (mod, 115072123 dl)` | `--biome-blend 0|1|2` grass/leaf/water tint kernel | **DONE (Phase 3)** |
| `OF-18` | Particle toggles & quality levels | `sodium-extra (mod, 115072123 dl)` | `--particles all|decreased|minimal|off` | **DONE (Phase 3)** |
| `OF-19` | Clouds, fog, weather & time toggles | `sodium-extra (mod, 115072123 dl)` | `--clouds`, `--fog`, `--weather`, `--time` + hotkeys `R`/`T` | **DONE (Phase 3)** |
| `OF-20` | Cinematic camera smoothing (`F8`) | `zoomify (mod, 77477293 dl)` | Low-pass damped mouse look (`F8` / `--cinematic`) | **DONE (Phase 3)** |
| `OF-21` | Instant `F2` PNG screenshot capture | `fabrishot (mod, 20503447 dl)` | `F2` writes `captures/ss2_f2_<frame>.png` via `write_png_rgba` | **DONE (Phase 3)** |
| `OF-22` | Chat player head avatars | `chat-heads (mod, 56084154 dl)` | Deterministic 8x8 head icon beside `<Name>` chat lines | **DONE (phase 10)**: faces from the real skins, also in the player list |
| `OF-23` | Borderless / fullscreen Wayland output modes | `cubes-without-borders (mod, 32333591 dl)`; `borderless-mining (mod, 9673839 dl)` | Native Wayland fullscreen + `--output-mode WxH[@Hz]` | **DONE (Phase 1)** |
| `OF-24` | Custom animated textures & skyboxes | `animatica (mod, 22350481 dl)`; `nuit (mod, 15383836 dl)` | Animated water/lava/aurora/moon phases; pack skybox hook planned | **PARTIAL**: animated block textures; pack skyboxes are not read |
| `OF-25` | Fast startup, quit & reloadable pack cache | `rrls (mod, 30354773 dl)`; `fastquit (mod, 26581363 dl)`; `language-reload (mod, 46812225 dl)` | Warm disk `.ss2pack` cache (~1.3s launch) & instant exit | **PARTIAL**: warm caches, F3+T reload; quitting is instant |
| `OF-26` | Custom Item Textures (CIT) & material palettes | `cit-resewn (mod, 26901145 dl)`; `polytone (mod, 21109687 dl)` | Item atlas + dye/enchant glint; full CIT rules planned | **PARTIAL**: CIT by item id and name; no NBT, damage or enchantment rules |
| `OF-27` | Better Mount HUD & Paginated Advancements | `better-mount-hud (mod, 26984830 dl)`; `paginatedadvancements (mod, 19888631 dl)` | Planned post-Phase 3 UI parity | **PARTIAL**: mount hearts are drawn; advancements do not exist in 1.8.9 |
| `OF-28` | Controller support, LAN proxy, signed chat & defaults | `controlify (mod, 27047252 dl)`; `e4mc (mod, 28366524 dl)`; `no-chat-reports (mod, 65044861 dl)`; `yosbr (mod, 25593218 dl)`; `debugify (mod, 42213339 dl)`; `main-menu-credits (mod, 19433607 dl)` | 1.8.9 Protocol 47 (no chat reports needed); extras planned | **DOCUMENTED** |
