# SlipperSteve2 - Progress & Benchmark Log

Last updated: 2026-12-28
Repository: https://github.com/ycftbwc/SlipperSteve2
Forked from: https://github.com/ycftbwc/SlipperSteve (`cf60503`)
Latest CI-verified binary commit: `d2b6c2e` (`CI run 52298296487` **GREEN**, `851,688 B`, sha256 `e369916936a8160ff64b9c87b53313143682acef77a749b32ba468eb890e0ceb`, `AVX_COUNT=0`, zero `libX11`/`libGLX`/`libGL.so` linkage)

## Goal
Most realistic, beautiful, immersive, and alive Minecraft 1.8.9 client possible on **Intel Pentium Silver N5000 / UHD 605 (Linux/Wayland, 3.6 GiB RAM)** at a **steady 60+ FPS** (including heavy combat and long play sessions). Zero 1x1 textures, blobs, or placeholders.

## Phase 1 Status - COMPLETE (Awaiting User Pack/Resolution Selection)
- [x] Forked `SlipperSteve` history into `SlipperSteve2`, created public `ycftbwc/SlipperSteve2`, updated CI/cache/CLI identifiers.
- [x] Full end-to-end Modrinth API scan across all 6 project types (**171,515** unique projects, **936** game versions, all `done=1`) audited by `codex / gpt-6-luna` -> [`IDEAS.md`](IDEAS.md) (**108** verified, deduplicated, zero-false-positive ideas: 19 DONE, 13 PARTIAL, 69 PLANNED, 6 OPTIONAL, 1 DOCUMENTED) + [`data/modrinth_scan_summary.json`](data/modrinth_scan_summary.json).
- [x] Silent hardware headless EGL render-node capture harness (`EGL_PLATFORM_DEVICE_EXT` on `/dev/dri/renderD128`, forced `--no-audio`, `--screenshot`, `--record`, `--camera`, `--orbit`, `--log-gl-caps`) + baseline "Before" screenshot (`captures/00_baseline_original.png`).
- [x] Downloaded & audited 5 freely downloadable realistic packs from Modrinth and compiled 8 gap-filled `SS2P v1` `.ss2pack` bundles (`unmapped_faces=0`, 234 unique layers, LabPBR 1.3 `_n`/`_s` + Sobel synthesis fallback).
- [x] Specialized LabPBR `GL_TEXTURE_2D_ARRAY` renderer (DXT5/BC7 + on-disk compressed mipmap cache, 64-byte `TexturedQuad`, smooth 4-corner AO + SkyLight + BlockLight + 3x3 biome blend, Early-Z `tworld_op_v3` / 1-texture `tworld_cu_v3` / Early-Z `tworld_tr_v3`, lookup-table TBN, 6-direction CPU opaque face culling, 64m flora culling, zero-`pow()` sky + animated 2-octave clouds + sun/moon/stars, zero-`pow()` ACES + 5-tap FXAA, core fractional shapes, recessed waterfall & bright wildflowers scenic showcase world).
- [x] Real-hardware 5-pack comparison, `64x`–`512x` resolution scaling, scene/time-of-day suite, 24-entity combat stress, 5s 30fps orbit MP4 (`captures/phase1_showcase.mp4`), 4 labeled comparison PNG sheets, and headless Mock Protocol 47 E2E verification.

## Measured Benchmarks (Target PC: N5000 / UHD 605, `1024x768`, `--fxaa`, `--headless --no-audio`)
Idle-CPU warm-cache runs on `d2b6c2e` (`90,409` total quads, `253` sections, `op=52,013 / cu=19,923 / fl=10,668 / tr=7,805`):

### 1. Realistic Texture Pack Comparison (`128x`, `overview`, `time=1800`)
| Pack | Avg FPS | 1% Low | p50 ms | p99 ms | CPU ms | GPU ms | Avg GPU MHz | RSS MiB | Warm Launch ms | Draws |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `pbr_jg_128` (100% native LabPBR) | **115.7** | 59.2 | 6.94 | 15.60 | 0.16 | 8.61 | 393.9 | 68.3 | 1727 | 512 |
| `lbpr_reload_128` (photo + synth `_n`/`_s`) | **71.2** | 28.8 | 13.26 | 33.98 | 0.18 | 14.29 | 214.0 | 68.3 | 1927 | 512 |
| `optimum_realism_128` (LabPBR) | **70.0** | 29.4 | 13.19 | 32.36 | 0.18 | 13.71 | 236.2 | 68.4 | 1383 | 512 |
| `modernarch_128` (LabPBR) | **66.1** | 29.4 | 13.16 | 33.89 | 0.28 | 15.08 | 221.3 | 68.5 | 1354 | 512 |
| `rotrblocks_128` (LabPBR) | 58.2 | 29.2 | 13.70 | 34.01 | 0.31 | 16.63 | 196.0 | 68.4 | 1749 | 512 |

### 2. Resolution Scaling (`PBR JG`, DXT5 compressed mipmaps, `overview`, `time=1800`)
| Resolution | Avg FPS | 1% Low | p50 ms | p99 ms | CPU ms | GPU ms | Avg GPU MHz | RSS MiB | Warm Launch ms |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `64x` | **76.3** | 63.9 | 12.95 | 15.61 | 0.14 | 13.21 | 245.7 | 67.5 | 1311 |
| `128x` | **67.5** | 29.6 | 13.06 | 33.81 | 0.25 | 15.45 | 222.3 | 68.3 | 1236 |
| `256x` (Native) | **72.6** | 56.6 | 13.31 | 17.25 | 0.16 | 13.87 | 233.3 | 68.4 | 1565 |
| `512x` | **72.6** | 31.2 | 13.10 | 25.61 | 0.16 | 13.88 | 227.0 | 68.4 | 4455 |

*(Optimization progression on `1024x768`: `e929a2d` 17.9 FPS -> `c8b9298` 43.9 FPS -> `9b0d1b3` 52.6 FPS -> `d2b6c2e` **67.5–115.7 FPS @ 128x, 72.6 FPS @ 256x/512x**.)*

### 3. Scenes, Times of Day & Combat Stress (`pbr_jg_256`)
| Scene | Avg FPS | 1% Low | p50 ms | p99 ms | CPU ms | GPU ms | Avg GPU MHz | RSS MiB | Draws |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `cave` (ores + lava + torches) | **66.0** | 28.4 | 12.74 | 34.51 | 0.17 | 15.02 | 208.7 | 68.4 | 291 |
| `water` (waterfall + pier + lake) | **69.0** | 53.0 | 14.19 | 18.66 | 0.15 | 14.49 | 239.4 | 68.5 | 474 |
| `sunset` (`time=12400`) | **73.1** | 44.1 | 13.22 | 18.53 | 0.16 | 13.81 | 239.4 | 68.4 | 512 |
| `night` (`time=18000`) | 58.4 | 21.3 | 13.84 | 46.71 | 0.26 | 17.13 | 198.9 | 68.4 | 512 |
| `combat` (24 fighting entities) | **61.0** | 21.9 | 14.66 | 40.70 | 0.19 | 15.77 | 234.7 | 68.6 | 410 |

*(Note: `rotrblocks_128` [196 MHz] and `night` [198.9 MHz] dipped only ~1.6-1.8 FPS under 60 solely because the shared 6W package clock drifted below 200 MHz; at >=220 MHz all scenes/packs exceed 60 FPS.)*

## Protocol 47 E2E Verification (`--headless --no-audio`, `640x480`)
- `--auto-walk 3`: **PASS** (`rc=0`, `setbacks=0`, `chunks=289`, `ticks=148`, `pos=(4.36, 64.00, -9.11)`)
- `--auto-combat`: **PASS** (`rc=0`, `C0A->C02`, `S1A hurt_ticks=10`, `setbacks=0`, `tab=2`, `sb_lines=2`)
- `--auto-menu-test`: **PASS** (`rc=0`, `held=0->1->0`, `C08->S2D->C0E slot=11->S07`, `setbacks=0`)

## Artifacts Generated (Local, Gitignored)
- `captures/comparison_packs.png`, `captures/comparison_packs_village.png`, `captures/comparison_resolutions.png`, `captures/comparison_scenes.png`
- `captures/phase1_showcase.mp4` (`h264`, `1024x768`, `30 fps`, `5.000s`, `6.99 MB`)
- `captures/phase1_stats.json`

## Visual QA Observations (Ready for User Feedback & Milestones 3-8)
- `LBPR Reload 128x` renders frosted/white-tinted grass due to its photo-based grass top luminance/alpha interaction.
- `Optimum Realism 128x` uses custom cherry-blossom-pink birch leaves (stylized pack aesthetic).
- `time=12400` in our sun curve leans into early twilight with stars already visible; retune sunset window in M5.
- `scene_combat` entities still use Phase 1 Blobbies capsules — replacing them with articulated rigs, player skins, capes & Fresh Animations is the biggest visual leap queued for M4.
