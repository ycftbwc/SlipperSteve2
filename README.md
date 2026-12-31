# SlipperSteve2

Native C++20 fork of [SlipperSteve](https://github.com/ycftbwc/SlipperSteve) targeting maximum realism, beauty, immersion, and life on an **Intel Pentium Silver N5000 / UHD 605** running Linux/Wayland (`dwlnext`), holding a **steady 60+ FPS** including in heavy combat and long play sessions.

See [TASK.md](TASK.md), [PROGRESS.md](PROGRESS.md), and `IDEAS.md` (generated from the full Modrinth API scan).

## Build Policy

All C++ builds and ASan/UBSan tests run exclusively on **GitHub Actions** (`ubuntu-24.04`, Clang + lld + Ninja, `-march=goldmont-plus -mtune=goldmont-plus`, zero AVX verified via `objdump`).

```bash
python3 tools/ci_fetch.py
```

## Quick Start

```bash
# Play (vanilla HUD, balanced quality)
./bin/slippersteve2 --connect play.example.net --username NAME

# Lowest input delay without tearing: one frame per refresh, sent just before it
./bin/slippersteve2 --connect play.example.net --username NAME --vsync

# More FPS: no shadows
./bin/slippersteve2 --connect play.example.net --username NAME --quality pvp

# Smaller or bigger HUD
./bin/slippersteve2 --connect play.example.net --username NAME --gui-scale 1

# Silent benchmark without a window
./bin/slippersteve2 --headless --no-audio --benchmark --chunks 8
```

`--help` lists every option. The first start after an update compiles shaders and takes longer; later starts take about half a second.
