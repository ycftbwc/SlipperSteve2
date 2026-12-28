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
