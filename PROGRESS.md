# SlipperSteve2 — Progress & Benchmark Log

Last updated: 2026-12-28
Repository: https://github.com/ycftbwc/SlipperSteve2
Forked from: https://github.com/ycftbwc/SlipperSteve (`cf60503`)

## Goal
Most realistic, beautiful, immersive, and alive Minecraft 1.8.9 client possible on **Intel Pentium Silver N5000 / UHD 605 (Linux/Wayland, 3.6 GiB RAM)** at a **steady 60+ FPS** (including heavy combat and long play sessions). Zero 1x1 textures, blobs, or placeholders.

## Phase 1 Status
- [x] Forked `SlipperSteve` history into `SlipperSteve2`, created public `ycftbwc/SlipperSteve2`, updated CI/cache/CLI identifiers.
- [ ] Full end-to-end Modrinth catalog scan across all 6 project types -> `IDEAS.md`.
- [ ] Capture harness (`--screenshot`, `--record`, `--camera`, `--orbit`, `--log-gl-caps`) + baseline "Before" screenshot & benchmark.
- [ ] Realistic texture pack download & gap-filling `.ss2pack` compiler (LabPBR `_n`/`_s`, Sobel normal synthesis).
- [ ] `GL_TEXTURE_2D_ARRAY` LabPBR world renderer + smooth 1.8.9 lighting/AO + biome tint + atmospheric sky + HDR/ACES + basic non-cube shapes + scenic showcase world.
- [ ] Real-hardware texture pack & resolution comparison (64x/128x/256x/512x) + combat-stress benchmarks + screenshots & MP4 clip.

## Measured Benchmarks (Target PC: N5000 / UHD 605)
*(Pending Phase 1 CI build and hardware runs.)*
