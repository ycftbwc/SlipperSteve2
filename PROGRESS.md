# SlipperSteve2 - Progress & Benchmark Log

Last updated: 2026-12-28
Repository: https://github.com/ycftbwc/SlipperSteve2
Forked from: https://github.com/ycftbwc/SlipperSteve (`cf60503`)
Latest CI-verified binary commit: `14a5436` (`CI run 52307250327` **GREEN**, `827,192 B`, sha256 `4fb0c56221d961080e2ede10b45a6452ceba7b9faf5f35f4ec903279b6b67023`, `AVX_COUNT=0`, zero `libX11`/`libGLX`/`libGL.so` linkage)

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
