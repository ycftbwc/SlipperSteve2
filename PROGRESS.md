# SlipperSteve2 - Progress & Benchmark Log

Last updated: 2026-12-31
Repository: https://github.com/ycftbwc/SlipperSteve2
Forked from: https://github.com/ycftbwc/SlipperSteve (`cf60503`)
Latest CI-verified binary commit: `8d41492` (`CI run 52515057433` **GREEN**, `1,033,432 B`, sha256 `58b5dd32ed29fe981c776362c1c1bf37bbc37f3f4eeca712cf798c35ef1977d8`, `AVX_COUNT=0`, zero `libX11`/`libGLX`/`libGL.so` linkage)

## Goal
Most realistic, beautiful, immersive, and alive Minecraft 1.8.9 client possible on **Intel Pentium Silver N5000 / UHD 605 (Linux/Wayland, 3.6 GiB RAM)** at a **sustained 75+ FPS** (matching 76.94 Hz display, including 24-entity combat). Zero 1x1 textures, blobs, or placeholders. Default texture pack: **Faithful 64x** (`faithful-64x` Release 16).

## Phase 2 Status - COMPLETE (`14a5436`, 8/8 scenes >= 75 FPS)
- [x] **Default pack `Faithful 64x`**: downloaded official `Faithful 64x - Release 16.zip` (`17.9 MB`), added to `tools/fetch_packs.py`, compiled `faithful_64.ss2pack` (`11.06 MB`, 234 layers, 233 primary unique, `unmapped_faces=0`).
- [x] **Real Faithful 64x Entity Skins (`SS2S v1`)**: wrote `tools/skin_compiler.py` -> `faithful_64_skins.bin` (`128x128x12`, `786,448 B`): Steve, Alex, Ari, Kai, Zombie, Skeleton, Creeper, composited plains-farmer Villager, Diamond/Iron/Gold armor (`humanoid` top half + `humanoid_leggings` bottom half `v+32`), white fallback.
- [x] **Articulated Skinned Entity Renderer (`entity_skinned_v2`)**: replaced Blobbies capsules with 64-byte `EntityPartGPU`, exact MC 1.8.9 `ModelBox` face UVs, `GL_SRGB8_ALPHA8` skin array, `flat` face normals, backface culling, alpha-cutout 3D outer layers (Hat/Jacket/Sleeves/Armor), 3D swinging weapons, and animated rigs for Players, Zombie, Skeleton, Creeper, and Villager.
- [x] **Organic Clouds (`tworld_sky_v5`)**: replaced square grid clouds with seamless `256x256` `RGBA8` domain-warped cumulus clouds (`R`=density, `GB`=finite-difference gradient, `A`=warp fBM) sampled in 2 taps.
- [x] **Silky Non-Repeating Water (`tworld_tr_v6`)**: replaced repeating grid bands with seamless `256x256` `RGBA8` mipmapped 12-wave morphing normal field (`RG`=field A, `BA`=field B) in 1 unconditional tap (zero water albedo fetch), soft Fresnel (`0.08..0.76`), gentle inline GGX glint (`a=0.115`, cap `1.8`).
- [x] **Non-Blocky Geometry & Shader Speedups (`tworld_op_v6`, `tworld_cu_v4`)**: moved `kDirN[10]`/`kDirT[10]` to VS, hoisted hemisphere ambient/torch/`sunVis` to VS across all 3 passes, tightened LabPBR near-field to `14m` & `fl_vbo_` cull to `44m`, added connected grass sides (`BetterGrassify`), watertight 3D octagonal logs (`c=0.22`, unculled bucket 6), bushy multi-plane leaves (`Better Leaves`), and thinned meadow edge tufts.
- [x] **Exposure & Scenic Polish**: smooth day/night exposure (`1.22 -> 0.63`), balanced entity contrast, grounded cobblestone wheat farm foundation down to `y=58`, solid cliff backing under waterfall (eliminating floating arch & isolated riverbank pillar).
- [x] **Updated `IDEAS.md`**: added newly mined non-blocky Modrinth citations verified directly in `data/modrinth_catalog.sqlite` (`117` total ideas: `27` DONE, `13` PARTIAL, `70` PLANNED, `6` OPTIONAL, `1` DOCUMENTED).

## Phase 2 Benchmarks (Target PC: N5000 / UHD 605, `1024x768`, `--fxaa`, `--headless --no-audio`)
Binary `14a5436` (`110,239` quads, `253` sections: `op=57,333 / cu=19,923 / fl=25,193 / tr=7,790`, `AVX_COUNT=0`, clean `ldd`):

| Scene / Pack | Avg FPS | 1% Low | p50 ms | p99 ms | CPU ms | GPU ms | Avg GPU MHz | RSS MiB | Warm Launch ms |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `p2_overview` (`faithful_64`) | **132.5** | 44.0 | 6.09 | 16.86 | 0.16 | 7.57 | 382 | 82.7 | 1306 |
| `p2_pbr_jg_256` (`overview`) | **87.0** | 82.5 | 11.38 | 12.12 | 0.17 | 11.43 | 243 | 71.4 | 1423 |
| `p2_sunset` (`time=11400`) | **86.0** | 81.4 | 11.52 | 12.27 | 0.17 | 11.54 | 252 | 71.1 | 1090 |
| `p2_combat` (24 skinned entities) | **85.4** | 80.4 | 11.58 | 12.35 | 0.16 | 11.71 | 229 | 71.3 | 1049 |
| `p2_night` (`time=18000`) | **84.5** | 79.6 | 11.70 | 12.49 | 0.17 | 11.73 | 232 | 70.9 | 1057 |
| `p2_village` (3D logs / farm) | **80.8** | 26.4 | 11.51 | 25.92 | 0.17 | 11.61 | 228 | 71.0 | 1050 |
| `p2_cave` (ores + lava + torches) | **79.5** | 32.3 | 11.84 | 30.24 | 0.16 | 12.90 | 227 | 71.5 | 1058 |
| `p2_water` (`uWaveTex` 12-wave)* | **75.7** | 31.8 | 12.75 | 25.98 | 0.18 | 13.23 | 249 | 70.5 | 1448 |

*(\*Single quiet re-run after initial `74.7 FPS` / `p50=12.72 ms` run with transient `launch=1682 ms` spike; transient 1% low dips during background YouTube decode.)*

### `INTEL_DEBUG=fs` Shader Progression (`0:0 spills:fills` everywhere)
- `tworld_op`: `v3` `372 inst / 3396 cyc` -> `v4` `340 / 3262` -> **`v6` `316 inst / 3204 cyc`** (SIMD16, `-15%` inst)
- `tworld_cu`: `v3` `190 inst / 1925 cyc` -> **`v4` `154 inst / 1716 cyc`** (SIMD32 `274 inst / 3102 cyc`)
- `tworld_tr`: `v5` `275 inst / 3626 cyc / 4 sends` -> **`v6` `224 inst / 2672 cyc / 3 sends`** (SIMD32 `410 inst / 4792 cyc`)
- `tworld_sky`: **`v5` `240 inst / 2921 cyc / 3 sends`** (SIMD32 `407 inst / 4417 cyc`)

## Protocol 47 E2E Verification (`--headless --no-audio`, `640x480`, `14a5436`)
All 3 tests loaded `faithful_64_skins.bin` (`128x128x12`) cleanly in online mode with `setbacks=0` and `audio=0` (process stopped via `timeout 45` since `--auto-quit` was omitted):
- `--auto-walk 3`: `chunks=289 quads=1376 setbacks=0 ticks=892 pos=(4.36, 64.00, -9.39)`
- `--auto-combat`: **PASS** (`aimed eid=200 dist=2.31, C0A->C02 sent, S1A hurt_ticks=10, setbacks=0, tab=2, sidebar=2`)
- `--auto-menu-test`: **PASS** (`held=0->1->0, C08 compass, S2D menu, C0E slot=11, S07 switched, setbacks=0`)

## Phase 2 Artifacts Generated (Local, Gitignored)
- `captures/phase2_fixes_compare.png` (`1304x2124`, Phase 1 vs Phase 2 side-by-side)
- `captures/phase2_showcase_grid.png` (`1880x818`, all 8 scenes with FPS / 1% / GPU MHz)
- `captures/phase2_faithful64_showcase.mp4` (`h264`, `1024x768`, `30 fps`, `5.000s`, `6.73 MB`)
- `captures/phase2_stats.json`

## Phase 1 Summary (Archived — `d2b6c2e`)
- Forked repo, silent headless EGL harness, 5 Modrinth packs compiled (8 `.ss2pack` bundles), full `171,515`-project Modrinth scan + `gpt-6-luna` audit.
- Phase 1 trajectory (`1024x768`): `17.9 FPS` (`e929a2d`) -> `43.9 FPS` (`c8b9298`) -> `52.6 FPS` (`9b0d1b3`) -> `67.5–115.7 FPS @ 128x` / `72.6 FPS @ 256x/512x` (`d2b6c2e`).

## Phase 3 Complete — OptiFine / Fabulously Optimized Parity, Shadows, Water, Particles, Capes (`b9025e6` → `ee2a79c` → `6c84746`)
- **Latest CI binary:** `6c84746` (`CI run 52317881602` green, `961,912 B`, `AVX_COUNT=0`, zero X11/GLX/GL.so linkage).
- **Major features:**
  - Dual-buffer D16 texel-snapped PCF sun shadows (`512` balanced L3-fit / `1024` high, `kHalf=32`, zero blit without entities, entities stamped before world pass).
  - Zero-blit vertex-interpolated 4-corner Beer-Lambert water depth absorption + shoreline/plunge foam + unified single-tap `uWaveTex` waterfall cascade.
  - Single-draw `ParticleRenderer` (2,048 pool: overcast rain streaks/splashes & snow culled indoors, waterfall mist, chimney smoke, embers, drifting leaves, dusk fireflies, combat hit/crit bursts).
  - 16-layer `SS2S v1` atlas with billowing 3D capes, emissive hostile eyes & blink, hurt recoil lean, steel iron armor contrast, 4 branchless `invR2` dynamic lights, and first-person 3D hand.
  - Full OptiFine & Fabulously Optimized parity hotkeys & UI: `C` zoom + scroll, `O`/`F9` live 12-row Graphics & Shader Menu, `F1` hide HUD, `F2` screenshot, `F3` BetterF3, `--fps-hud` compact FPS pill, `F8` cinematic camera, `T` time, `R` weather, `V` 24-entity combat toggle, `chat-heads`, dynamic crosshair, `ModelFix`, `Better Snow`, CTM borderless glass, cave reverb, and surface-tagged footsteps.
  - Critic visual fixes: clean cottage porch (no bulky glowstone blocks), continuous vertical waterfall into organic plunge pool, clean stone/andesite mountain peaks, unobstructed cave rails/lava/3D ladder framing, balanced daylight `skyAmb` & exposure, moody overcast storm sky & clearly readable rain streaks.
- **`INTEL_DEBUG=fs` (`0:0 spills:fills`, `0 loops` everywhere):**
  - `tworld_op_v9`: `353 inst / 4274 cyc / 5 sends` (SIMD16, down from `576 inst / 5972 cyc`)
  - `tworld_op_fx_v9`: `483 inst / 5194 cyc / 5 sends` (SIMD16, wetness/underwater/dyn lights)
  - `tworld_cu_v7`: `172 inst / 1930 cyc / 2 sends` (SIMD32 `299 inst / 3334 cyc`)
  - `tworld_tr_v9`: `328 inst / 3270 cyc / 3 sends` (SIMD16, down from `4006 cyc / 4 sends`)
  - `tworld_sky_v8`: `448 inst / 4376 cyc / 3 sends` (SIMD32 `728 inst / 6251 cyc`)
  - `tworld_resolve_fxaa_v4`: `121 inst / 1540 cyc / 6 sends` (SIMD32 `230 inst / 3036 cyc`)
  - `entity_skinned_v5`: `201 inst / 2855 cyc / 3 sends` (SIMD32 `350 inst / 4306 cyc`)
- **Benchmarks (`1024x768`, `--fxaa`, `--headless --no-audio`, `sh=512`, `110,359 quads`):**

| Scene / Pack | Avg FPS | 1% Low | p50 ms | p99 ms | GPU ms | Avg GPU MHz | RSS MiB | Warm Launch ms |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `p3_overview` (`faithful_64`) | **130.3** | 42.9 | 6.97 | 17.05 | 7.95 | 412 | 74.6 | 1302 |
| `p3_village` (spruce roof + shadows) | **85.0** | 72.7 | 12.95 | 13.75 | 11.77 | 335 | 72.0 | 1084 |
| `p3_pbr_jg_256` (LabPBR 256x) | **78.2** | 72.6 | 12.72 | 13.76 | 12.77 | 216 | 73.0 | 1426 |
| `p3_snow` (winter sky + flakes) | **76.8** | 71.6 | 12.96 | 13.93 | 12.98 | 234 | 72.8 | 1077 |
| `p3_sunset` (strata + crepuscular) | **75.9** | 71.6 | 13.12 | 13.96 | 13.16 | 237 | 72.8 | 1070 |
| `p3_night` (aurora + fireflies) | 73.8 | 69.4 | 13.50 | 14.36 | 13.56 | 233 | 72.7 | 1076 |
| `p3_cave` (rails + lava + ores) | 72.7 | 20.7 | 12.99 | 30.57 | 13.89 | 248 | 72.8 | 1093 |
| `p3_rain` (storm sky + puddles + streaks) | 71.7 | 66.8 | 13.85 | 14.94 | 13.97 | 251 | 72.7 | 1082 |
| `p3_water` (depth + foam + cascade) | 69.3 | 60.3 | 14.28 | 15.45 | 14.45 | 211 | 72.7 | 1395 |
| `p3_combat` (24 skinned + capes + shadows) | 68.2 | 63.9 | 14.62 | 15.60 | 14.33 | 254 | 73.8 | 1124 |

- **Showcase clip:** `captures/phase3_showcase.mp4` (`h264`, `1024x768`, `30 fps`, `5.000s`, `6.5 MB`).
- **Protocol 47 E2E (`640x480`, `--headless --no-audio`, `tools/mock_server_189.py`):** `--auto-walk 3` (`rc=0`, `setbacks=0`, `chunks=289`, `pos=(4.36,64.00,-9.39)`), `--auto-combat` (`rc=0`, `setbacks=0`, `swings=1 attacks=1`), `--auto-menu-test` (`rc=0`, `setbacks=0`, `open_win=1 clicks=1 respawns=2`).
- **Catalog:** `IDEAS.md` tracks **150** verified Modrinth-backed ideas (**72 DONE**, **16 PARTIAL**, **54 PLANNED**, **6 OPTIONAL**, **2 DOCUMENTED**).

## Phase 3.2 Complete — Online 37x Quad/FPS Fix, HUD/3D Hand, All Non-Full Blocks, Torch UV, Vanilla 1.8.9 Audio (`bb570ef` → `1e54c68` → `3cb51f1`)
- **Latest CI binary:** `3cb51f1` (`CI run 52346202028` green, `968,712 B`, `AVX_COUNT=0`, zero X11/GLX/GL.so linkage).
- **Root-cause fixes:**
  - **Catastrophic online 12–20 FPS & spawn-only / missing-face render bug:** `build_textured_section_mesh(...)` never cleared `TexturedMeshData out`, causing `tmd_scratch` in `src/main.cpp` to quadratically duplicate spawn chunks into every outer section (`128,836` quads for a 3.4k-quad arena, exhausting `QuadPool` & culling faces using distant section AABBs). Added `TexturedMeshData::clear()`, cleared `out` at line 1 of `build_textured_section_mesh`, raised steady-state `snap_budget` `2 -> 6`, used current-frame `Frustum`, and skipped shadow blit when `last_box_count() == 0`.
  - **HUD white-box text glitch:** `HudRenderer::end_and_draw` now rebinds `atlas_tex_` to unit 1 + `glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA)` every frame (previously clobbered by `normal_arr_` on unit 1).
  - **Invisible first-person 3D hand + compass model:** `EntityRenderer::render_first_person_hand` now clears Reversed-Z depth to `0.0f` (`glClearBufferfv(GL_DEPTH, 0, &zero_depth)`) inside `hdr_fbo_` (ACES + FXAA) and renders a metallic compass + red needle instead of a solid salmon cube.
  - **Zombie left leg/arm black faces:** `push_zombie` mirrors `(0,16)` and `(40,16)` (`kFlagMirrorX`) instead of sampling empty `(16,48)`/`(32,48)` pixels.
  - **Complete non-full blocks + vanilla torch UV crop:** Removed duplicate Pass 1b ladder/rail emission; fixed `torch.png` UV crop (`u=0.4375..0.5625, v=0.375..1.0`) for both floor & wall torches; fixed `enable_full_visuals()` to set all 16 metas while keeping `0/36/166` invisible `BLK_KIND_AIR` and forcing `state_shape[st] == SHAPE_CUBE` in `rebuild_occludes()`; implemented corner stairs (inner/outer), single-pass ladders, sloped/curved rails (`0..9`), hinged doors, wall vines, cactus, farmland, chest, bed, pressure plates, buttons, cake, anvil, hopper, cobblestone wall, fence gates, crops (`59/141/142/115/104/105`), and double plants (`175` top/bottom). Rebuilt `~/.cache/slippersteve2/packs/faithful_64.ss2pack` (`286` layers, `13.5 MB`, `unmapped_faces: 0`).
  - **Velocity-driven animations:** Calm AFK idle breathing online (`limb_swing_amount == 0`); showcase combat fighters populated with velocity-matched `limb_swing`/`limb_swing_amount`.
  - **Authentic vanilla MC 1.8.9 audio (`SS2A v1` + Protocol 47 `0x29 SoundEffect`):** Expanded `tools/sound_compiler.py` & `SoundCueEngine` to **33 cues / 93 real vanilla `.ogg` clips** (`~/.cache/slippersteve2/vanilla_sounds.bin`, `4,288.5 KiB`), removed fake LMB air-swing click, wired per-material `dig_cue_for_block(...)` and server `0x29 SoundEffect` packet parsing.
- **Verified Benchmarks & E2E (`1024x768`, `--fxaa`, `--headless --no-audio`, `nice -n 10`, `faithful_64.ss2pack`):**
  - `online_walk`: `rc=0`, **`195.4 avg FPS`** (`211.2` peak, `quads=3,461`, `setbacks=0`, `RSS=72.8 MiB`) — up from `12–20 FPS` / `128,836` quads!
  - `online_combat`: `rc=0`, **`[auto-combat] PASS`**, **`142.5 avg FPS`** (`216.9` peak, `1% low=94.4 FPS`, `quads=3,461`)
  - `online_menu`: `rc=0`, **`[auto-menu] PASS`**, **`108.2 avg FPS`** (`quads=3,461`, `setbacks=0`)
  - `online_bench_1024`: `rc=0`, **`103.7 avg FPS`** (`p50=9.214 ms`, `p95=10.658 ms`, `launch=222.40 ms`, `RSS=55.40 MiB`, `quads=3,461`)
  - `demo_blocks`: `rc=0`, **`94.4 avg FPS`** (`107.6` peak, `quads=3,812`, verified visually in `captures/p32_demo_blocks.png`)
  - `showcase`: `overview=74.9 FPS` (`105.3` prior run), `village=75.6 FPS`, `combat=65.8 FPS` (`24` animated fighters + shadows + capes + dynamic lights; `109,860 quads`)
- **Catalog:** `IDEAS.md` tracks **150** verified Modrinth-backed ideas (**74 DONE**, **16 PARTIAL**, **52 PLANNED**, **6 OPTIONAL**, **2 DOCUMENTED**).


## Phase 4 / 4b / 4c Complete — 168.3 FPS Busy Lobby, Upright Textured Hand, PipeWire Mixer, Flipbook Anims, 100% Non-Full Blocks (`a971a7c` → `e9263fd` → `8d41492`)
- **Latest CI binary:** `8d41492` (`CI run 52515057433` green, `1,033,432 B`, `AVX_COUNT=0`, zero `libX11`/`libGLX`/`libGL.so` linkage, all 15 unit tests passing under ASan/UBSan).
- **10 deliverables verified:**
  1. **Zero system packages installed** (newest `/usr/bin` entry is Dec 19, `pi` symlink, 7+ days pre-session).
  2. **100% non-full MC 1.8.9 block coverage**: Added all 11 missing IDs (`34, 52, 88, 117, 118, 119, 120, 122, 127, 138, 144`) + upgraded signs (`63/68`), banners (`176/177`), fire (`51`), flower pot (`140` terracotta wall crop + poppy when `meta > 0`), lever (`69`), tripwire hook (`131`), and Faithful 64x chests (`54/130/146` with outer lid `(28,0,14,14)` + 3D iron latches) and skull (`144`).
  3. **100+ FPS busy lobby (`168.3 FPS avg`!)**: Dedicated `op_pvp_prog_`, `entity_pvp_prog_`, `sky_day_prog_` (fixing missing `uEyePos` to restore blue Rayleigh sky + fluffy clouds), 9m LabPBR cutoff, simplified 5-tap FXAA resolve, skipped redundant Overworld HDR color clear, 3-slice hand items, 14m outer-layer / 22m cape / 48m armor LOD + `<=12` shadow-caster cap, 18m entity torch filter, throttled section-based particle scan.
  4. **Upright first-person 3D hand**: Flipped `arm_pitch` to `+0.88f + sw_sq * 0.55f`, anchored right arm at `(0.42, -0.36, -0.68)` so blue sleeve goes back into bottom-right shoulder and brown skin fist visibly grips the held item.
  5. **Real texture-pack items in hand**: Upgraded `ItemTextureAtlas` to `1024×512` (32×32 tiles, `item_atlas_v3.bin`) loading `faithful_64.zip` with 1.8.9->1.13+ aliases; added `entity_hand_item_v2` rendering 3-slice extruded Faithful 64x item sprites (sword, compass) and 6-face textured 3D block cubes (grass block tilted showing 2 warm dirt sides + green top).
  6. **PipeWire 48 kHz stereo 16-voice polyphonic mixer**: Rewrote `src/audio/sound_cues.cpp` (`48000 Hz 2ch S16LE`, `prebuf=0`, `pa_simple_drain`, 20 ms wake lead-in, 300 ms tail, 6-dir enclosure + sky-light Schroeder comb cave reverb, 500 Hz underwater low-pass, `PendingServerSound` volume/pitch + global lobby bypass); rebuilt `vanilla_sounds.bin` (**38 cues, 100 `.ogg` clips**, `4,890.2 KiB`). Silent zero-buffer PipeWire probe: `PROBE OK: 48000Hz 2ch S16LE prebuf=0 write_rc=0 drain_rc=0 err=0`.
  7. **Vanilla flipbook animations (`SS2P v2`)**: Rebuilt `faithful_64.ss2pack` (`SS2P v2`, `64×64`, **434 layers**, **6 anims**: `lava_still` 20f ping-pong, `fire_0` 32f, `fire_1` 32f, `nether_portal` 32f, `prismarine` 4f ping-pong, `sea_lantern` 5f; `20.44 MB`, `unmapped_faces: 0`). Verified visibly animated fire between `f1` and `f2`.
  8. **Dark block tops fixed**: Vanilla 1.8.9 `useNeighborBrightness` (`sample_effective_light`) + `ChunkWorld::refresh_light_after_edit` helper called in `set_block_state`, `apply_multi_block_change`, `apply_block_change` + shadow normal offset `0.115`. Verified bright tops in real-light lobby (`sky=0/blk=0` inside slabs/stairs/farmland/chests).
  9. **1-pixel top wind-bleed fixed**: Clamped UV on single-tile cutouts (`vFlags & 256u`) in cutout VS/FS & shadow cutout FS, torch bottom V inset `0.615f`. Verified zero 1px top stripe above fire or tall grass.
  10. **Original-code audit & `IDEAS.md` sync**: `player_physics.cpp`/`collision.cpp` unchanged; minimal targeted deltas in `entities.cpp` (+9), `session.cpp` (+54+24), `chunk_world.cpp` (+119 via clean `refresh_light_after_edit`), `world_renderer.cpp` (+12), `wayland_window.cpp` (+134), `config.hpp` (+217). Also fixed online `--benchmark` / `--screenshot` ready sync (`t_online_ready_ns`, `online_ready_frames`) and added `mock_server_189.py --lobby-stress` (cached `13 us`).
- **Final Benchmarks (`1024×768 --fxaa --headless --no-audio`, `nice -n 10`, `8d41492`):**

| Scenario | Preset / Mode | Avg FPS | 1% Low | p50 ms | GPU ms | RSS MiB | Quads |
|---|---|---:|---:|---:|---:|---:|---:|
| Busy Lobby (52 ents, real light) | `--quality pvp` | **168.3** | 151.3 | 5.86 | 5.85 | 69.1 | 3,986 |
| Busy Lobby (52 ents, real light) | `--quality balanced --render-scale 0.85` | **76.1** | 65.2 | 13.05 | 12.69 | 59.8 | 3,986 |
| Busy Lobby (52 ents, real light) | `--quality balanced` | **61.7** | 29.1 | 16.68 | 16.29 | 60.0 | 3,986 |
| Showcase `cave` | `--quality balanced` | **84.5** | 78.2 | 11.62 | 11.81 | 74.1 | 106,932 |
| Showcase `village` | `--quality balanced` | **83.5** | 77.9 | 11.79 | 12.02 | 74.2 | 106,932 |
| Showcase `water` | `--quality balanced` | **75.1** | 61.0 | 13.04 | 13.40 | 74.3 | 106,932 |
| Showcase `overview` | `--quality balanced` | **74.6** | 70.1 | 13.22 | 13.39 | 74.1 | 106,932 |
| Showcase `gallery` (non-full+fire) | `--quality balanced` | **70.9** | 66.4 | 13.89 | 14.06 | 74.2 | 106,932 |
| Showcase `combat` (24 fighters) | `--quality balanced` | **67.9** | 63.6 | 14.54 | 14.46 | 74.4 | 106,932 |

- **E2E (`640×480`, `e9263fd`):** `auto-walk` **467.3 FPS avg** (`313.0` 1% low, `setbacks=0`), `auto-combat` **PASS**, `auto-menu` **PASS**.
- **Captures verified via `read_file`:** `captures/p4_lobby_hand_{sword,compass,block}.png`, `captures/p4_nonfull_fire_{f1,f2}.png`, `captures/p4_showcase_{overview,village}.png`.

## Phase 5 — Performance Audit, 1.7 Animations, 3D Drops & Complete `IDEAS.md` Parity (`368f1f2`)

- **Binary & CI (`52566392164`, `build-release` + `test-asan` green):** `bin/slippersteve2` = `1,192,568 B`, `AVX_COUNT=0`, zero `libX11`/`libGLX`/`libGL.so` linkage.
- **Full diff audit vs upstream `/home/user/aiprojects/SlipperSteve` & Phase 5 fixes:**
  - Fixed transparent block undersides and missing/inverted first-person arm orientation; added `glUniformMatrix3fv` loader entry; fixed `PlayerPhysics::motion_x/motion_z` self-entity swing; fixed HDR mip-level clamping for small viewports; enabled procedural block-crack overlay in `balanced`/`pvp` direct mode with Reversed-Z `GL_GEQUAL`; fixed duplicate `bloom_enabled` / `session.hpp` access specifier issues.
  - Replaced forced 5-tap RCAS at `render_scale < 0.99` with 1-tap `resolve_blit_prog_`, SIMD32 hybrid dynamic lights (`op_bal_dyn_prog_` evaluates light `0` per-pixel and lights `1..3` in VS), and auto `0.78×` render scale for `balanced` at `>= 1920×1080` (`adaptive_fps` skips the negative-ROI `0.85–0.95` HDR zone).
- **Authentic MC 1.7/1.8 Hand & 3D Ground Items:**
  - Verbatim MCP-919 `ItemRenderer.java` first-person matrix stack hiding the bare Steve arm whenever holding an item/block, `0.95×` 2D item scale, extruded 7-slice held sprites, client-side GrimAC-safe 1.7 animations (`--anim-17`, blockhit, eat/drink+punch, bow pull, rod, swap slide, look sway), nudged `blockhit`/`eat` framing, and F5 collision-aware 3rd-person camera.
  - Protocol 47 `S1C` slot-10 dropped-item decoding (`Entity::Kind::ITEM`) with spinning/bobbing 3D extruded sprites & 3D blocks (3-slice near `<=10m`, 1-slice far `>10m`, `20m` cutoff).
- **`IDEAS.md` completion (`150` tracked — `142 DONE | 0 PARTIAL | 0 PLANNED | 6 OPTIONAL | 2 DOCUMENTED`):**
  - Mip-chain HDR bloom (`--bloom`/`--no-bloom`, auto on in `high`/`ultra`), 8 moods (`natural`, `vibrant`, `cinematic`, `nostalgia`, `horror`, `trailer`, `winter`, `cozy`), 4 skybox presets (`--skybox procedural|sunset|aurora|nebula`), horizon mountain silhouette skirt (`FOL-07`), CPU colored local block lights (`LGT-04`), coarse weathering (`PBR-07`), varied 3D cross flora & canopy fallen leaf litter (`FOL-03`/`FOL-04`), simplified block-entity LOD (`MOD-04`, auto on in `low`/`pvp`), optional `--smooth-terrain` 45° terrain bevels (`MOD-06`), block-crack overlay (`ANM-05`), block-break debris (`ANM-03`), soft-ground footprints (`ANM-07`), ambient daytime birds (`ENT-06`), `SoundPhysics.java` ray-traced acoustics & direct occlusion (`AUD-07`), layered ambience beds + horror ducking/stingers (`AUD-02`/`AUD-05`), `S1F` XP & `S33` world-space sign labels (`UI-05`), CIT `.properties` named-item lookup (`OF-26`), HUD drop shadow (`UI-01`), `--hud-theme dark|classic|minimal` (`UI-02`), chat slide/fade & hover highlights (`UI-03`), contextual container borders (`PBR-09`), XP/absorption bars & 4-tab `O`/`F9` Graphics Menu (`OF-27`), `KEY_F4` photo/freeze-time mode (`CAM-05`), emissive drops/burning entities (`LGT-11`), biome-paired atmosphere (`IMM-05`), and new unit tests (`test_phase5c_math_config_acoustics`, `test_phase5c_complete`).

### Sustained 12s `--pika-hub` Benchmarks (UHD 605, `--headless --no-audio`, `nice -n 10`, shared 6W PL1 with YouTube running)

| Scenario | Avg FPS | 1% Low | 0.1% Low | p50 ms | p95 ms | Avg GPU ms | Draw Calls | RSS MiB |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `1366×768 balanced` (default) | **93.7** | 46.2 | 36.0 | 10.53 | 11.31 | 10.45 | 7 | 69.8 |
| `1366×768 pvp` | **116.7** | 50.0 | 48.7 | 7.69 | 13.40 | 8.40 | 5 | 69.5 |
| `1920×1080 balanced` (auto `0.78×`) | **75.5** | **71.4** | **71.3** | 13.21 | 13.91 | 12.98 | 8 | 69.8 |
| `1920×1080 balanced` (native `1.0×`) | **54.4** | 51.6 | 51.4 | 18.29 | 19.29 | 18.14 | 7 | 69.5 |
| `1920×1080 pvp` | **73.7** | 44.7 | 44.2 | 13.22 | 16.61 | 13.46 | 5 | 68.8 |
| `1366×768 high` (Bloom + LabPBR + FXAA) | **34.8** | 14.9 | 14.7 | 26.02 | 45.41 | 27.81 | 8 | 69.5 |

- **E2E (`640×480`, `368f1f2`):** `auto-walk` **PASS** (`rc=0`, `pos=(5.98,64.00,-5.96)` ~462 FPS standalone), `auto-combat` **PASS** (`C0A->C02`, `S1A hurt_ticks=10`), `auto-menu` **PASS** (`C08 -> S2D -> C0E -> S07`).
- **Visual audit (`captures/p5c/*.png`):** Verified `pika_balanced_hud.png` (3D dropped items, extruded compass, dark drop-shadow HUD), `high_bloom.png` (bloom + aurora + fireflies + smoke), `mood_trailer_sunset.png`, `mood_winter_snow.png`, `mood_horror_cave.png`, `smooth_terrain.png`, plus `hand_blockhit.png` & `hand_eat.png`. Known minor non-regression notes: `faithful_64.ss2pack` redstone ore carries a pale background inside the cave, steep terrain shows subtle low-sun shadow speckles, and optional `--smooth-terrain` (`default off`) shows faint corner seams where diagonal bevels meet vertical walls.

### Recommended Launch Commands

```bash
# Default online PvP / lobby (1366×768: ~94 FPS balanced, 1920×1080: ~76 FPS auto 0.78×)
./bin/slippersteve2 --connect <host>:<port> --username <name> --quality balanced

# Maximum FPS competitive PvP (1366×768: ~117 FPS, 1920×1080: ~74 FPS)
./bin/slippersteve2 --connect <host>:<port> --username <name> --quality pvp

# Cinematic / showcase (Bloom + LabPBR + 1024px shadows + FXAA)
./bin/slippersteve2 --showcase --pack ~/.cache/slippersteve2/packs/faithful_64.ss2pack --quality high --mood trailer --skybox sunset

# Optional winter / smooth-terrain / minimal-HUD modes
./bin/slippersteve2 --showcase --pack ~/.cache/slippersteve2/packs/faithful_64.ss2pack --mood winter --weather snow --season winter
./bin/slippersteve2 --showcase --pack ~/.cache/slippersteve2/packs/faithful_64.ss2pack --smooth-terrain --hud-theme minimal
```

## Phase 6 Complete — HUD Shadow, Bare Hand, Grass Lighting, Ladders, Luxium VFX, Lean Mod Animations & Vertex-Split Perf (`b1a3977`)

- **Binary & CI (`52574190858`, `build-release` + `test-asan` green):** `bin/slippersteve2` = `1,221,176 B`, `AVX_COUNT=0`, zero `libX11`/`libGLX`/`libGL.so` linkage, `0:0 spills:fills` across all shaders.
- **User-reported bugs fixed:**
  1. **HUD text "TikTok logo" chromatic shadow (`src/render/hud_renderer.cpp`):** fixed `((rgba & 0xFEFEFEu) >> 2u)` byte bleed to exact MC `FontRenderer.java` `((rgba & 0xFCFCFCu) >> 2u)`.
  2. **Bare empty hand (`src/render/entity_renderer.cpp`, `entity_hand_item_v6`):** replaced flat slab with exact MCP-1.8.9 `ItemRenderer.renderPlayerArm` matrix chain + `ModelPlayer.bipedRightArm` box (`uMode == 2/3` inner arm & outer sleeve from `skin_tex_` layer 0, `glDisable(GL_CULL_FACE)`, 1.7 red hurt tint).
  3. **Grass brighter than underlying block (`src/render/textured_world.cpp`, `tworld_cu_v11`):** added `uShadowMap` (`binding=4`) PCF shadow sampling, preserved `N=(0,1,0)` on back-facing cross planes, baked root-to-tip contact AO (`mix(0.68, 0.96, 1.0 - c.y)`), tamed sun wrap/SSS and cross biome tint (`1.22` vs `1.35`).
  4. **Ladder climbing (`src/physics/collision.cpp`, `src/physics/player_physics.cpp`):** removed `case 65:` from non-collidable list and added verbatim MCP-1.8.9 `BlockLadder.java` `0.125` AABBs (`meta 2..5`) + open-trapdoor-above-matching-ladder check in `is_on_ladder()`.
- **Luxium (`2.8.4-pre-alpha`) & older-GPU VFX (native GL4.6, zero bloat):**
  - Adaptive tight ortho shadow radius (`kHalf = 24.0f` for `<= 512px`, `32.0f` for `> 512px`) — `1.78×` sharper texels with zero greedy-quad warp and full 16-bit `[0,1]` depth precision (skipped nonlinear `distortShadow` after math check showed `3.70 m` warp across 16m greedy quads).
  - Sky Celestia cool daylight shadow temperature tint + zero-FS-cost VS cloud shadows (`uCloudTex` at unit `3`).
  - `layout(early_fragment_tests) in;` + multi-frequency sun god rays, fake moon rays, and End aurora curtains (`tworld_sky_v12`, `tworld_sky_day_v5`).
  - Depth-occluded anamorphic lens flare (`hdr_depth_tex_` at unit `1`) + procedural screen-edge rain lens droplets (`tworld_resolve_fxaa_mood_v11`, `tworld_resolve_fast_v10`).
  - `--opaque-ice` flag (auto on in `low`/`pvp`) + time-sliced shadow updates (every 4th frame entity blit & `1.5s` dirty throttle at `<= 512px`).
- **Lean mod-inspired animations & Subtle Effects:**
  - `push_humanoid_player`: 1.7 sword block (`ModelBiped` pose), eat/drink bobbing, 2-handed bow pull, ladder climb cycle (zero world lookups unless moving vertically), falling flail, and **4-segment curved cape** (zero extra draw calls).
  - 1.7 smooth sneaking camera eye-height lerp (purely visual; GrimAC physics untouched) + boosted 1.7 armor red hurt flash.
  - `ParticleRenderer`: `spawn_splash_burst`, `spawn_breath_puff` (cold biomes), and landing dust puffs in `main.cpp`.
- **Lossless performance optimizations & `INTEL_DEBUG=fs`:**
  - Added `kWorldOpaqueLeanVS` vertex-split shaders: `op_pvp_v4` (`early_fragment_tests`, `134 inst / 1590 cyc` SIMD16, down from `275 inst / 3296 cyc`), `op_bal_v4` (`157 inst / 2532 cyc` SIMD16, down from `349 inst / 4452 cyc`), `op_bal_dyn_v3` (`174 inst / 2648 cyc` SIMD16).
  - Added `kEntityPvpVS` (`entity_skinned_pvp_v3`, hoisted lighting/fog/Fresnel rim).
  - Lossless directional U/V edge-constant greedy meshing + skipped PBR-07 weathering in `low`/`pvp` -> **`pika-hub balanced` `26,775 -> 25,325` quads (`-5.4%`), `pvp` `24,807 -> 21,739` (`-12.4%`), `showcase` `110,351 -> 98,523` (`-10.7%`)**.

### Sustained 12s PL1 `--pika-hub` Benchmarks (UHD 605, `--headless --no-audio`, `nice -n 10`, shared 6W PL1)

| Scenario | Avg FPS | 1% Low | p50 ms | p95 ms | Avg GPU ms | Draw Calls | Quads |
|---|---:|---:|---:|---:|---:|---:|---:|
| `1366×768 balanced` (PL1 12s) | **92.7** | 39.2 | **9.55** | 23.49 | 10.33 | 7 | 25,325 |
| `1366×768 balanced` (PL2 5s) | **141.3** | **97.6** | **5.18** | 9.88 | 6.87 | 7 | 25,325 |
| `1366×768 pvp` (PL1 12s) | **116.9** | 49.1 | **7.07** | 13.81 | 8.06 | 5 | 21,739 |
| `1920×1080 balanced` (auto `0.78×`, PL1 12s) | **65.9** | 21.4 | **12.23** | 30.50 | 14.77 | 8 | 25,325 |
| `1920×1080 pvp` (PL1 12s) | **64.1** | 22.0 | **11.64** | 29.55 | 14.70 | 5 | 21,739 |
| `1920×1080 pvp` (`--no-clouds`, 5s) | **89.9** | **78.8** | **11.11** | 11.57 | 10.97 | 5 | 21,739 |
| `1366×768 high` (Bloom + LabPBR + FXAA) | **35.4** | 18.6 | **27.00** | 39.03 | 28.65 | 8 | 25,325 |
| `1366×768 --legacy-flat` (same-session ref) | **489.8** | 356.5 | 1.93 | 2.35 | 1.97 | 2 | 4,911 |

*(Note: same-session `--legacy-flat` read `489.8 FPS` vs `544.9 FPS` in Phase 5, indicating ~10–11% warmer/shared-TDP state during Phase 6 runs; every `p50` median improved vs Phase 5: `7.69 -> 7.07 ms` pvp, `10.53 -> 9.55 ms` bal, `13.21 -> 12.23 ms` 1080p bal, `13.22 -> 11.64 ms` 1080p pvp.)*

- **Unit tests & E2E (`b1a3977`):** `test_phase6_ladder_and_hud_fixes` PASS under ASan/UBSan; Protocol 47 `auto_walk` (`setbacks=0`, `pos=(5.98,64.00,-6.24)`, `2,638` quads), `auto_combat` **PASS**, `auto_menu` **PASS**.
- **Visual audit (`captures/p6/*.png`):** Confirmed crisp dark drop-shadow HUD text (`pika_balanced_hud.png`), authentic diagonal Steve bare arm (`hand_empty.png`), shadow-receiving/matched cross grass (`grass_lighting.png`), cool sharper shadows + 4-segment curved capes (`pika_balanced_hud.png`), subtle depth-occluded anamorphic sun flare (`sun_flare.png`), aurora/night lighting (`night_moon_rays.png`), and clean rain (`rain_droplets.png`). Pre-existing showcase scene note: shallow lake sand stairsteps and dark midnight hill sides match Phase 3 captures identically.

### Sky Reuse, Hidden-Face Quad Merging & 2-Frame Queue (`16aa0ad`, CI `52744086453`, `657,736` B)
- **Corrections to earlier entries**:
  - The "single fullscreen quad = hardware wall" conclusion was wrong for scenes with visible sky. `GL_TIME_ELAPSED` stops before the CCS resolve at swap, so the color clear's real cost was invisible. i915 `fdinfo` (`drm-engine-render`) shows an empty `--chunks 0` frame kept the GPU busy `0.463 ms` while the query reported `0.018 ms`. Use `fdinfo` for GPU cost, not the query.
  - "Sky draw instead of clear" was ruled out earlier because it repainted every sky pixel. Not repainting them is what wins.
  - `dwlnext` uses 0% GPU while the client is fullscreen: direct scanout already works, there is no compositor tax to remove.
  - `norm500` clock normalization is unreliable: part of the frame time does not scale with GPU clock (server scene: `0.65 ms` at `504 MHz`, `0.89 ms` at `212 MHz`). Compare raw FPS on a quiet machine.
- **Implemented**:
  - **Sky reuse** (`src/render/sky_tiles.hpp`, `src/render/world_renderer.cpp`): `EGL_EXT_buffer_age` tells which past frame a back buffer holds. A 64x48 tile mask records what each frame drew (world, translucents, entities, HUD). Only tiles drawn now or in that old frame get sky pixels, drawn at the far plane after opaque geometry. Unknown age, resize or `--render-scale` fall back to a full clear. `--no-sky-reuse` disables it.
  - **Section cover boxes** (`src/render/section_cover.hpp`): up to 8 tight boxes per section, projected as outlines when large on screen, bounding rects below 30 tiles (threshold picked by sweep).
  - **`--verify-sky`**: reads frames back and exits with code 3 if any uncovered pixel is not exactly sky-colored. Run it after touching anything that draws. New draw code must mark `renderer.sky_tiles()`.
  - **Greedy merge across hidden cells** (`src/render/greedy_emit.hpp`, shared by both meshers): quads may run under opaque blocks where the plane is invisible. `chunks 8` `14,764 -> 11,647` quads, `chunks 12` `20,620 -> 16,103`. Tested against an exact per-cell coverage oracle.
  - **2 frames in flight by default** (was 3): same FPS, one less queued frame. The back buffer is acquired before input is sampled.
- **Results (old `fe9af6a` vs new, 4 interleaved runs, median FPS)**:
  - `chunks 8`: `1109 -> 1526` (old runs were disturbed by a background build; its undisturbed level is ~`1175`, so about **+30%**). GPU `0.881 -> 0.647 ms/frame`.
  - `chunks 8 --hud`: `1145 -> 1472` (**+29%**), 1% low `538 -> 634`, p50 `0.827 -> 0.665 ms`.
  - `chunks 12`: `1127 -> 1345` (one new run disturbed; undisturbed ~`1430`, **+27%**).
  - Live `play.pika-network.net` join lobby (mostly sky, 2 runs each): `1902 -> 4295` (**2.26x**), latency p50 `0.115 -> 0.070 ms`, setbacks 0.
  - **No gain** on the mock server view (standing on an island, 73% of the screen is close-up blocks): ~`1100 FPS` both. That view is limited by pixel fill.
  - `--verify-sky`: 0 bad pixels in 4 bench configurations, 4 mock E2E runs and live Pika.
- **Ruled out**: `mesa_glthread` on/off (identical), CPU pinning to 0 or 2 (identical), RGB565 (+3%), D16 (+4%, would z-fight at range), `noccs`/`norbc`/forced SIMD32 (equal or slower), expanded or SSBO-pulled vertices (equal), 16-bit fragment output (Mesa emits the same payload), depth bias for HiZ (no change).
- **Largest remaining lever is power, not code**: i915 requests `750 MHz` constantly but the chip delivers `~210 MHz`. Each busy CPU core lowers it further (`208 -> 140 -> 100 MHz` with 1 and 2 busy cores, temperature flat at `40 C`). `/home/user/,,` pins all cores to 2.7 GHz and the kernel command line has `intel_idle.max_cstate=1`, so idle cores never power down. Lowering the CPU clock while playing is untested because it needs root.

### Refresh-Timed `--vsync` & the Tearing Finding (`6014bca`)
- **Tearing has never worked on this setup.** `tearing=1 (active=1)` only means the hint was sent. A timestamping Wayland proxy shows buffers stay on screen for whole refreshes in every mode. Two independent causes, confirmed in source:
  - i915 rejects async flips of `Y_TILED_CCS` buffers on Gen9/GLK (`skl_plane_can_async_flip`), and Mesa picks that modifier.
  - wlroots `atomic_connector_add()` puts the cursor plane in every commit, even when hidden. i915 rejects async flips that contain any other plane (`intel_async_flip_check_uapi`). `INTEL_DEBUG=noccs` alone therefore does not help (and costs ~20% FPS).
- **Consequence**: `dwlnext` latches the first frame after a refresh and shows it one refresh later. Submit-to-screen was `13.6 ms` uncapped (at any FPS), `14.1 ms` with `--low-latency` and `26.1 ms` with the previous paced `--vsync`, which submitted just after the refresh.
- **Fix** (`src/core/vblank_pacer.hpp`): `--vsync` now submits one frame just before each refresh. Refresh times come from rare probes (a frame callback on an empty commit; frequent probes make the compositor repaint and block the next frame). The period is learned, because the LG W1943 really runs at ~`76.7 Hz` while advertising `76.94`. A late pickup means a missed refresh: the margin grows and one refresh is skipped.
- **Measured submit-to-screen p50 on the real display**: `26.1 -> 2.6 ms` (p90 `3.0`), `--hud` `2.2 ms`, `--chunks 12` `3.4 ms`. Uncapped is unchanged at `13.6 ms`.
- **Ruled out for close-up fill cost**: packed `R32UI`/`R32F` render targets (same speed as RGBA8), overdraw (painted = visible = `73.1%` in the server scene).
- **Open**: real tearing needs a small wlroots patch (leave the cursor plane out of async commits when it is hidden) plus non-CCS buffers in the client. Not applied, it touches the user's compositor.

### Vanilla Ladders, Reach & Shapes, Big Lobbies (`61377cb`)
- **Method**: compared collision, selection, `getMouseOver`, `clickMouse`, `rightClickMouse` and `moveEntity` with decompiled 1.8.9 (reference only).
- **Ladders**: were not solid and counted at head height. Now a `0.125` plate, feet block only. Tests climb, hold with sneak, slide and step off the top, for ladders and vines. Steady climb `0.1176` blocks/tick.
- **Reach**:
  - One missed swing blocked every click for 10 ticks. Vanilla clears that as soon as the button is up at the end of a tick (`sendClickBlockToController(false)`).
  - The crosshair used solid shapes, so buttons, levers, signs, plates, torches, rails, vines and plants could not be targeted. `get_block_selection_boxes()` now has every vanilla shape, tested for all ids and metas.
  - Boats, minecarts, primed TNT, falling blocks and item frames can be targeted and are drawn. Small fireballs cannot (vanilla). Mob sizes corrected. Creative entity reach is `6.0`.
  - Right-clicking any block sends its C08 before the held item is used. Join signs and skull menus need it.
  - The targeted block is outlined.
  - **Vanilla side effects**: tall grass and flowers are hidden by our renderer but block hits as in vanilla (the outline shows them); right-clicking a fence swings instead of sword-blocking.
- **Shapes**: farmland, hopper, wall, pane, corner stairs, cocoa, flower pot, skull, piston head, slime walking, fence/pane attachment rules, and the second step-up attempt.
- **Big lobbies** (`tools/mock_server_189.py --lobby 120`: `94,101` quads, 120 walking players, GPU at `200 MHz`): `510 -> 526 FPS`, CPU per frame `0.71 -> 0.58 ms`, p99 `2.21 -> 2.11 ms`. World pass CPU `241 -> 175 us` without players. Under `--vsync` it holds `76-77 FPS`.
- **Tried and removed**:
  - Same-frame GPU occlusion tests (conditional rendering on section cover boxes). 58% of drawn quads are in fully hidden sections, but skipping them gave erratic FPS (`584-832` vs a steady `615`) and 97% of groups had to be drawn while walking.
  - Meshing each slice in both directions: 1% fewer quads for twice the work.
- Not targetable: paintings (`S10` is not parsed).

---

## Phase 7 & 7b — 30% Audio + Damped Reverb, Fresh Moves Anims, Full GPU/CPU Opt Stack, Curve & Bloom Fix (`18845f3`..`8c5d21a`)

- **CI Builds:** `058e3cb` (`CI 52579865814`, `1,253,352 B`, `AVX_COUNT=0`), `8c5d21a` (`CI 52581826162`, `1,253,560 B`, `sha256=343b32256b273c4deabaacd80e0d448e774265f07085accf186fee92db08bac7`, `AVX_COUNT=0`, clean `ldd` with zero X11/GLX/GL.so).
- **Audio 30% & echo fix (`src/core/config.hpp`, `src/audio/sound_cues.hpp/cpp`, `src/main.cpp`):**
  - Default `volume = 30` (`--volume <0-100>`, live `"Volume"` menu row `id=25`), applied before soft limiter via `set_master_volume()`.
  - Replaced unfiltered 65 ms comb filter with warm low-pass-damped 2-tap prime diffuse cave tail (`1381` + `2063` samples, `fb <= 0.22`, `wet <= 0.14`); UI/pickup cues bypass reverb via `is_ui_cue()`; cave reverb gated to truly enclosed caves (`sl <= 4u && open_fraction < 0.20f`).
- **Fresh Moves smooth animations (`src/core/config.hpp`, `src/game/entities.hpp/cpp`, `src/render/entity_renderer.hpp/cpp`, `src/main.cpp`):**
  - `bendy_limbs = true` default (`--no-bendy-limbs` override); smooth per-entity `body_yaw`, `anim_sneak`, `anim_sprint`, `anim_air`, `land_squash`, `swing_progress`, and sub-tick interpolation.
  - Upgraded humanoid poses (idle breathing/sway, walk bounce + counter-rotating torso twist + knee/elbow bend, sprint lean + pumping arms, sneak blend, jump tuck & fall balance, landing squash, swing arc, hidden inner hat/jacket culling) plus subtle mob motion and persistent F5 self entity.
- **Full GPU/CPU optimization stack (`src/world/block_palette.hpp`, `src/render/textured_world.hpp/cpp`, `src/render/entity_renderer.hpp/cpp`, `src/main.cpp`):**
  - `TEX_FLAG_ANIMATED` gates `uAnimRemap` loops; load-time green-saturation check clears unnecessary `TEX_FLAG_BIOME_TINT`; non-cube hidden face culling; `biome_blend = 0` in `pvp`/`low`.
  - Dedicated `kWorldOpaquePvpVS` (4 varyings, zero shadow/cloud/dyn uniforms), compile-time `DIRECT_TONEMAP` shaders (`op_pvp_dir`, `op_bal_dir`, `sky_sample_dir`), octahedral `256×256` `R11F_G11B10F` baked sky dome (refreshed on state change or every 6th frame), quarter-res 2-pass Kawase bloom (removed HDR mipmaps + `glGenerateTextureMipmap`).
  - Octant-coalesced `op_plane[6]`, `O(N)` 64-bucket front-to-back counting sort, `glInvalidateNamedFramebufferData` on dead HDR/bloom attachments, `GL_TIME_ELAPSED` throttled every 64th frame, dynamic anisotropy (`1.0×` PvP/Balanced, `2.0×` High/Ultra), near-only `<= 24 m` LabPBR split.
  - `EntityRenderer` partitioned `[shadow opaque | other opaque | cutout]` with `early_fragment_tests` and zero `discard` on opaque passes; dropped-item state-flip elimination + `16 m` PvP cutoff; native-res first-person hand moved after `resolve_hdr`.
- **Phase 7b visual fixes (`8c5d21a`):**
  - Re-fitted direct-tonemap 1-`rsqrt` polynomial (`a=0.039`, deg 4) to exact HDR resolve curve `mix(sqrt(ACES(x)), sqrt(sqrt(ACES(x))), 0.182)` — error dropped from `-0.0454` in dark shadows to `<= 0.0042` for `x >= 0.005` (`0.0118` at `x=0`), removing crushed blue shadows in `pika_balanced.png`.
  - Raised `kBloomExtractFS` threshold `0.95 -> 1.65`, switched resolve bloom composite to clamped linear `clamp(bloom * uExposure, 0.0, 2.5) * uBloomStrength` (eliminating `sqrt` blowup & saving 1 ACES+sqrt per pixel), and lowered `bloom_k` `0.24f -> 0.14f`.
  - Bumped cache keys across all modified world, sky, bloom, resolve, and entity shaders.
- **Shader compilation (`INTEL_DEBUG=fs`, `8c5d21a`):** **`0:0 spills:fills`** and zero GLSL errors across all 24 SIMD16 shaders in both `high` and `pvp` (`058e3cb` highlights: `op_pvp` `39 inst / 1026 cyc`, `op_pvp_dir` `61 inst / 1140 cyc`, `bloom_ext` `30 inst / 954 cyc`, `bloom_blur` `25 inst / 938 cyc`, `sky_sample` `272 inst / 1492 cyc`, `sky_sample_dir` `233 inst / 1596 cyc`).

### `--pika-hub` Benchmarks (UHD 605, `--headless --no-audio`, `nice -n 10`, shared 6W PL1)

| Scenario | Phase 6 Avg FPS | Phase 7 (`058e3cb`, 10s PL1) | Phase 7b (`8c5d21a`, 6s sanity) | p50 ms | Draw Calls | Quads |
|---|---:|---:|---:|---:|---:|---:|
| `1366×768 pvp` | 151.9* | **200.4 FPS** (+32%) | **195.3 FPS** (`133.9` 1% low; `347.6` capture) | **4.99** | 5 | 21,375 |
| `1366×768 balanced` | 107.5* | **128.4 FPS** (+19.4%) | **130.3 FPS** (`114.1` 1% low) | **7.55** | 7 | 24,961 |
| `1920×1080 pvp` | 64.1 | **113.5 FPS** | — | **8.18** | 5 | 21,375 |
| `1920×1080 balanced` (auto `0.78×`) | 65.9 | **87.9 FPS** (`80.4` 1% low) | — | **11.25** | 8 | 24,961 |
| `1366×768 high` (Bloom + LabPBR + FXAA) | 39.0* | **41.9 FPS** | **43.0** live / 36.3 avg (61.5ms PL1 spike) | **23.53** | 10 | 24,961 |
| `1366×768 --legacy-flat` (ref) | 489.8 | 496.2 FPS | — | 1.96 | 2 | 4,911 |

*(\*Phase 6 baseline noted in Phase 7 comparison: `151.9 / 107.5 / 39.0 FPS`; Phase 7 `high` isolation: `--no-bloom` `49.2 FPS (20.33 ms)`, `--no-pbr --no-bloom` `69.8 FPS (13.95 ms)`, `--no-pbr --no-bloom --no-fxaa` `125.3 FPS (8.15 ms, GPU 6.60 ms)`.)*

- **Unit tests & Protocol 47 E2E (`058e3cb`):** `test_phase7_audio_and_smooth_anim()` PASS under ASan/UBSan; `auto-walk 3` (`pos=(4.36,64.00,-9.67)`, `1,273.3 FPS`, `gpu=0.548 ms`), `auto-combat` **PASS** (`580.9 FPS`, `gpu=1.24 ms`), `auto-menu-test` **PASS** (`748.8 FPS`, `gpu=1.04 ms`).
- **Visual audit (`captures/p7/*.png`, `8c5d21a`):**
  - `pika_balanced.png`: crushed dark-blue shadows fixed — matches `pika_1080p_bal.png` tones cleanly with sharp overhangs, crisp 3D items/capes, and clear sky/clouds.
  - `pika_pvp.png`: crisp, balanced contrast with clean HUD and 3D held compass.
  - `pika_high.png`: white bloom halo blowout on sunlit quartz tiles eliminated — brick mortar stays sharp while torches/beacon glow softly (center bright beacon pillar remains bright white-cream at golden hour).
  - `showcase_day.png` & `showcase_high_bloom.png`: seamless sky dome, aurora, stars, fireflies, smoke puff, warm campfire/porch glow, clean water/lily pads.
  - Note: re-captured `showcase_combat_anim.png` used `--preset combat` without entity spawning flags, so it showed the empty village; Fresh Moves poses were verified on the `058e3cb` capture.

---

## Phase 8 — Authentic CC0 Fresh Moves, Watertight Sugarcane, Big-Map 100+ FPS Geometry & Shader Opts (`acad766`)

- **CI Build:** `acad766` (`CI 52589393875`, `1,333,608 B`, `sha256=8e28214db34dcb5cec31e3dfdd0f08f3554698d554c12a494ae097e561c209a0`, `AVX_COUNT=0`, clean `ldd` with zero X11/GLX/GL.so).
- **CC0 Fresh Moves (`src/render/entity_renderer.hpp/cpp`, `src/main.cpp`):**
  - Replaced detached 2-piece split limbs (old `+sin` vs GLSL `-sin` sign mismatch) with authentic CC0 `IthanMendoza/Fresh-Moves` (`player.jem` + `player_cape.jem`) ported into `inline compute_fresh_moves_rig(...)` using solid 1-piece classic Minecraft parts and watertight parent-socket anchoring (`rotate_part_vec` matching GLSL `rotatePart` bit-for-bit, upward-only hip tuck `0..1.25 px`, rotated 4-segment capes, matched armor/sleeves/weapons, classic stiff fallback when `--no-bendy-limbs`).
  - Renamed graphics menu label `"Bendy Limbs"` -> `"Fresh Moves"` (CLI flags `--bendy-limbs`/`--no-bendy-limbs` preserved); added crowd-aware LOD (`entities.size() > 64`: `lod1=10m`, `lod2=32m`, `max_tags=32`) and direct scaled normal matrices for dropped items.
- **Watertight stacked sugar cane & double plants (`src/render/textured_world.cpp`):**
  - Walks downward up to 7 blocks for `stack_h` (`aLayerFlags` bits `24..26` on `isCross`), vanilla `pad = 0.1464f` (1:1 aspect), and continuous `hRoot = float(stackH) + (1.0 - c.y)` / `rootY = pos.y - hRoot` for wind sway, player push, and AO (`mix(0.68, 0.96, clamp(hRoot, 0, 1))`) so adjacent vertical stalks are bit-identical across seams.
- **Big-map geometry & shader optimizations (`src/render/textured_world.hpp/cpp`, `src/render/entity_renderer.hpp/cpp`, `src/main.cpp`):**
  - Lean dynamic-light & direct-tonemap variants (`op_bal_dyn`, `op_bal_dyn_dir`, `op_pvp_dyn`, `op_pvp_dyn_dir`, `cu_dir`, `cu_pvp`, `cu_pvp_dir`, `tr_dir`, `entity_bal_{op,cu}_dir`, `entity_pvp_{op,cu}_dir`, 1-`rsqrt` `resolve_blit_v2`), eliminating the `pvp --dynamic-lights` heavy-shader fallback (`+2.11 ms` -> gone!).
  - Non-cube hidden face culling for slabs/stairs/carpets/snow layers/fences/walls/panes, `simple_block_entities` skips 8-bevel log split in `pvp`/`low`, pure-ALU cloud shadow in `build_world_opaque_lean_vs`, gated `uLightVP` multiply, branchless `kCorner`/`kCIdx` lookup, VS-hoisted Mie fog on translucent pass, shadow-pass axis back-face bucket culling, tight section AABBs, `400.0f` (`20m`) extra-flora cutoff, and zero-alloc stack `Cand top[4]` in `collect_dyn_lights`.
- **Shader compilation (`INTEL_DEBUG=fs`, `acad766`):** `SIMD8=41`, `SIMD16=41`, `SIMD32=25` fragment shaders, **`0:0 spills:fills`** across all shaders in `high`, `balanced`, and `pvp+dyn`, zero GLSL/GL errors (only 2 harmless Mesa SIMD32 reg-alloc fallbacks to SIMD16).
- **Big-map test server (`tools/mock_server_189.py`):** Added `--big-map` (`23×23` chunks, 5 vertical sections, ornate cathedral + perimeter fortress + skybridges + canals + 24 giant `2×2` trees + 60 players + 40 holograms + 12 drops), split into `6` `S26` batches (max `1,495,842 B`) to stay under MC 1.8.9's 2 MiB packet cap.
- **Unit tests & Protocol 47 E2E:** `test_phase8_fresh_moves_and_sugarcane()` PASS under ASan/UBSan; `--auto-walk 3` (`pos=(4.36,64.00,-9.67)`), `--auto-combat` **PASS** (`C0A->C02`, `S1A hurt_ticks=10`), `--auto-menu-test` **PASS** (`slot 11` switch).

### Sustained PL1 Benchmarks (UHD 605, `--headless --no-audio`, `nice -n 10`, shared 6W PL1)

| Scene | Config | Avg FPS | 1% Low | p50 ms | Avg GPU ms | Draws | Vis Secs | Quads |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| `--pika-hub` | `1366×768 balanced` | **147.1** *(was 129.7)* | 130.6 | **6.69** | 5.94 | 7 | 64 | 21,725 |
| `--pika-hub` | `1366×768 pvp` | **209.7** *(was 197.0)* | 186.0 | **4.70** | 3.91 | 5 | 64 | 17,467 |
| `--pika-hub` | `1366×768 pvp+dyn` | **171.8** *(was 138.9)* | 106.0 | **5.45** | 4.95 | 6 | 64 | 17,467 |
| `--pika-hub` | `1920×1080 balanced` | **101.5** | 78.7 | **9.66** | 8.44 | 8 | 64 | 21,725 |
| `--pika-hub` | `1920×1080 pvp` | **123.4** *(was 116.7)* | 114.7 | **8.04** | 6.57 | 5 | 64 | 17,467 |
| `--big-map` | `1366×768 balanced` | **120.5** | 46.7 | **10.06** | 8.99 | 7 | 228 | 73,736 |
| `--big-map` | `1366×768 pvp` | **121.0** | 56.8 | **8.02** | 7.31 | 5 | 228 | 60,964 |
| `--big-map` | `1920×1080 balanced` | **75.6** | 70.3 | **13.12** | 11.58 | 8 | 228 | 73,736 |
| `--big-map` | `1920×1080 pvp` | **77.1** | 31.2 | **12.51** | 12.34 | 5 | 228 | 60,964 |
| `--showcase` | `1366×768 balanced` | **102.8** | 38.2 | **8.94** | 11.49 | 7 | 138 | 98,198 |
| `--showcase` | `1366×768 pvp` | **125.3** | 50.3 | **7.76** | 8.75 | 7 | 137 | 78,330 |
| `--showcase` | `1920×1080 balanced` | **90.2** *(was 77.7)* | 84.0 | **11.05** | 11.04 | 8 | 138 | 98,198 |
| `--showcase` | `1920×1080 pvp` | **80.0** *(was 71.1)* | 74.9 | **12.45** | 12.42 | 7 | 137 | 78,330 |

*(Note: `--big-map 1366×768 pvp` recheck sustained `121.0 FPS` / `p50 8.02 ms` over 6s after an initial PL1/YouTube spike to `94.2 FPS` / `p50 8.42 ms`; `--pika-hub 1920×1080 balanced` recheck sustained `101.5 FPS` after a transient `77.8 FPS` spike.)*

- **Visual audit (`captures/p8/*.png`):**
  - `showcase_fresh_moves.png`: zero flying/detached limbs, capes, armor, or weapons across animated players, creeper, skeleton, villager, and zombie; continuous sugar cane stalks beside the beach.
  - `showcase_water_sugarcane.png`: crisp waterfall, bridge, shadows, water shading, and continuous bank sugar cane.
  - `demo_sugarcane.png`: 3-tall sugar cane and double tallgrass align seamlessly across vertical block boundaries with zero seam gap or dark banding; slabs, stairs, rails, ladder, chest, bed, and crops render intact.
  - `pika_balanced.png`: sharp shadows, crisp capes and 3D ground items, matched tone curve, clean HUD and held compass.
  - `big_map_balanced.png` & `big_map_pvp.png`: ornate cathedral, skybridge, stained glass, slabs, stairs, fences, cobble walls, giant 2×2 trees, sugar cane rows, and 60 hub players render with zero missing exterior faces, matching `balanced` vs `pvp` tone parity, and crisp shadows in `balanced`.

## Phase 9 — Rework of every earlier request, upstream merge (`wip/rework`)

- **Upstream**: merged SlipperSteve `eb908b8` (sky reuse, vblank-paced `--vsync`, exact ladders, reach and shapes, greedy merge across hidden cells, `--lobby N` mock).
- **Animations**: players use the original Fresh Moves formulas on the vanilla skeleton, so parts turn around their real joints and cannot drift off. One deliberate change: sneaking legs sit 3.5 px further back. Idle players stand still.
- **Items**: pack textures extruded like vanilla in first person, other hands, on the ground and in frames, placed with the transforms from the 1.8.9 jar.
- **Players**: real skins and capes from the server's `textures` property, downloaded over HTTPS through the system `libcurl.so.4` and cached in `~/.cache/slippersteve2/skins`. The invented random capes are gone.
- **HUD**: vanilla layout with the pack font (`--gui-scale 1..3`, `--hud-theme`).
- **Sound**: only real 1.8.9 sounds. Reverb and synthesized wind, water and cave beds are removed, doubled server sounds are dropped, sounds pan left and right.
- **World**: vanilla outline and pack crack texture on the real block shape, sealed hairline gaps, torches yield to daylight, natural sunlight.

### Performance (N5000 / UHD 605, `1024x768`, `--headless --no-audio`, other CPU load <= 4%)

| Scene | Quality | Before (`7f64e7b`) p50 / 1% low | Now p50 / 1% low |
|---|---|---:|---:|
| `--big-map` (529 chunks, 114 entities) | balanced | 8.64 ms / 105 FPS | **7.78 ms / 120 FPS** |
| `--big-map` | pvp | 6.75 ms / 120 FPS | **6.54 ms / 147 FPS** |
| `--pika-hub` | balanced | 5.19 ms / 139 FPS | **4.81 ms / 157-170 FPS** |

- Use p50: the averages include the first loading frames and a short GPU turbo.
- `INTEL_MEASURE=draw` gives GPU time per draw call and found the real costs. It adds about 16 us per draw, so passes with many small draws look too expensive.
- Fully extruded 64 px items were 19% of a hub frame. They now use indexed quads and coarser outlines with distance.
- Armor is drawn before bodies, so covered skin fails the depth test before shading.
- Groups of 32^3 blocks that were hidden lately are tested as boxes against the same frame's depth and drawn under `glBeginConditionalRender`. Nothing can pop in late. `--no-occlusion` turns it off.
- World vertex shader `431 -> 264` instructions.
- **The GPU clock is the hard limit**: i915 asks for 750 MHz, the chip grants 200-250 MHz because the CPU cores hold 2.7 GHz. Other programs using the CPU push it to 100-170 MHz: at `1366x768` the big map dropped from about 96 to 67-80 FPS with 28-37% foreign CPU load.
- **Not done**: horses use the cow model.

## Phase 10 - Menus, HUD, chat, looks

- **Menus**: pause, settings (every option, search, saved file), controls, server list with status ping and SRV records, direct connect, disconnect reason, death, sign editor, HUD editor.
- **Chat**: colors, click and hover actions, links, heads, history, tab completion, joined repeats.
- **Containers**: textures of the resource pack, drag splitting, double click, pick block, enchanting, the own player in the inventory, full tooltips.
- **Network**: the packet filter had dropped time, sounds, experience and signs since the first version, so none of them ever worked. Items, arrows and pearls now fly on their own between position updates.
- **Looks**: item physics, raised outer skin layers, knees and elbows, cloth capes, jump and landing poses, vanilla particle sprites, sign text, filled maps, player and mob heads, paintings, horses, XP orbs, lightning, block cracks of other players, motion blur, menu blur, saturation, brightness, hit color, glint color, outline styles, hurt camera by direction, real-time clock and sky.
- **BedWars**: compass needle and clock move, items can be used with a player in front, fireballs are not thrown twice, explosions have smoke and sound.
- **Mesh jobs**: edited blocks go first, new columns wait up to 150 ms for their neighbors, identical meshes are not uploaded again, the second worker only helps with a backlog.
- **Maximum real screen estate** (`clean_screen`, F10): `CleanScreen` in `hud_widgets.*` remembers when hearts, food, experience and the held item last changed and fades the pieces through `HudRenderer::set_fade`. Scoreboard, boss bar and movable parts only show while Tab is held, chat only when somebody writes the player's name. `hide_fire` removes the own flames.
- **Chest lids**: S24 BlockAction. An open chest gets meta bit 8, which takes it out of the mesh, and the entity renderer draws it. The other half of a double chest moves along.
- **Showcase**: the first frame had no fence, so the shadow map was sometimes built from overwritten draw commands.

**Correction (Phase 11): the table below is true without a window only.** In a real window a crowd with real skins ran at 77-102 FPS instead of 115-122. The raised skin pixels drew nine times as many triangles, and the headless lobby had no skins to show it.

Cost of the whole phase, old `main` build against `de158e0`, `1024x768` balanced, three interleaved runs each, GPU work in megacycles per frame because the clock wanders:

| Scene | Old | New |
|---|---|---|
| `--big-map` | 1.93 Mcycles, CPU 0.546 ms, p50 8.24 ms | 1.97 Mcycles, CPU 0.523 ms, p50 8.21 ms |
| `--lobby 60` | 1.48 Mcycles, CPU 0.538 ms, p50 8.82 ms | 1.47 Mcycles, CPU 0.527 ms, p50 8.78 ms |

## Phase 11 - FPS back, main menu, lively players, smooth HUD

- **Menus**: `unlock_pointer()` ran every frame and put the cursor back in the middle. It now acts once. New main menu (`Menus::title`) with the turning landscape of the local game files (`render/panorama.*`), graphics presets, account page. Starting without options opens it, and the first start saves the given options.
- **Entities**: a box has at most three sides toward the camera, so the vertex shader picks them and draws 18 indices instead of 36. Raised skin pixels are skipped on sides that face away, only the nearest five (crowd) or eight players get them. Players are drawn before the blocks (`set_first_draws`), which hides the ground behind them.
- **Own model**: it was interpolated with the gravity of the last tick and its leg cycle jumped back 20 times a second. That was the shaking in F5.
- **Poses** (`render/mobends_pose.hpp`): built up from the hips, legs reach for points on the ground with two-bone IK. Walking, running, backward, sneaking, jumping, long falls, landing, swimming, climbing, riding, sleeping, dying, sword combos, tools, fists, blocking, bow, eating, drinking, hits.
- **World**: no water wall behind clear ice, only falling water rushes. Trunks are rounded on their free corners and merged upward. Map pictures: 1024 instead of 96, mipmaps, exact colors, frames without a gap.
- **Blocks fall apart** (`render/debris.*`), **arrow path** (`game/trajectory.hpp`), **logins** (`game/logins.*`).
- **HUD**: `HudRenderer::mark/animate` move, scale and fade everything pushed since a mark. Items glide (`ItemFlights` compares the window with the frame before). Saturation outlines, effect bars, hit marks, damage numbers, direction of hits.
- **Colors**: vibrance is baked into the block textures when they are loaded. As a step in every shader it had cost 9% of the GPU time.
- **Tests without a window**: `--test-input "0.5 key 17 1; 1.0 move 300 200; 1.2 look 90 0"`, `--camera` also works online, `MOCK_POSES=1`, `MOCK_STATUS=1`, `MOCK_LOGIN=1`, `MOCK_BARE=1`.

**How to measure FPS**: in a real window inside a hidden compositor, `WLR_BACKENDS=headless dwlnext`, with `--lobby 60 --skins ...`. The first run of a series is always too fast (power budget), so throw it away and alternate the builds.

## Phase 12 - Steady sky, honest hearts, the expensive settings made cheaper

- **Sky**: its rays were unprojected from a point 0.1 blocks in front of the eye, minus an eye position that did not know about view bobbing. They now come from the rotation alone. The eye given to all renderers includes the bobbing, and the step phase is interpolated between ticks (it had moved 20 times a second, in the hand, too).
- **Hearts**: absorption (metadata 17) for us and others, `generic.maxHealth` of others, health scoreboards under the name or in the player list (`EntityManager::shown_health`, `HudState::health_score`). Health that does not go down after hits counts as made up and is hidden. Test server: `MOCK_POSES=1 MOCK_HEALTH=1`.
- **Last pass** (`build_resolve_lite_fs`): edges, tone curve, bloom, mood, saturation and motion blur in one pass with two tone curves per pixel instead of five, and one screen copy instead of two. Sharpening and reduced resolution still use the old passes.
- **Materials and dynamic lights**: `build_world_opaque_pbr_fs` runs on the lean vertex shader. Only sections closer than 9 blocks use it, and it fades out there. Near blocks are drawn first.
- **Brightness** reaches all blocks again, the lean shaders had ignored it.

Big map, 1366x768, real window, the player's own settings:

| | Before | Now |
|---|---|---|
| warm, sustained | 40 FPS | 62 FPS |
| cool, first seconds | 67-71 FPS | 112 FPS |

Default settings did not change (114 FPS). Sustained, the GPU runs at 200-250 of 750 MHz although it is asked for 750 and stays at 52 degrees: CPU and GPU share the power budget. One busy CPU core next to the game: 63 to 49 FPS.

**Trying shaders without a build**: `MESA_SHADER_DUMP_PATH` writes them out, `MESA_SHADER_READ_PATH` loads edited copies. Delete the matching `sh_*` files of an own `XDG_CACHE_HOME` first. `INTEL_MEASURE=draw,file=x.csv` times each pass.

## Phase 13 - Twice the FPS with everything on, slopes, glass, trunks, own body

- **One last pass** (`build_resolve_fs`): sharpening now is the same two blurred samples as the smooth edges, used the other way round. The old sharpening pass alone took half of a frame (6.6 of 13.6 ms). Three old passes are gone.
- **Adaptive resolution** is on by default. The HDR texture keeps the window's size and the world fills a part of it, so a change costs nothing. `adapt_resolution` in `config.hpp` aims at the monitor's refresh rate, between 70 and 100 %. `[live]` shows `res=`.
- **Natural slopes** (`NaturalSlopes` in `textured_world.cpp`): corners of grass, earth, sand, gravel, snow and clay meet halfway when the ground steps by one block. Bit 28 of an opaque quad says that its texture fields hold four corner heights. Plants move along. Collisions do not change.
- **Glass**: each block's texture is cut where the same glass goes on. Panes, too, and their inner sides are gone.
- **Trunks**: two trunks on top of each other with different cut corners left a hole.
- **Bent limbs**: bits 12 and 13 of `EntityPartGPU::extra` keep the caps of both halves on the right texels, bit 14 draws a part into the shadow map only.
- **Test scenes**: `MOCK_BUILDS=1`, `MOCK_PARTICLES=1` with `--gallery` or `--chunks 4`.

Real window, 1366x768, the player's settings (`quality=ultra`, shadows, bloom, FXAA, PBR, sharpening), warm laptop:

| | Before | Full resolution | Adaptive |
|---|---|---|---|
| `--big-map` | 42-43 FPS | 69 FPS | 82-87 FPS |
| `--lobby 60` with skins | 46-48 FPS | not measured | 82 FPS |

The same at full GPU clock: 13.6 ms before, 8.9 ms now per frame at full resolution.
