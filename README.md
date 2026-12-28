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
# Baseline / showcase run
./bin/slippersteve2 --benchmark --chunks 8
./bin/slippersteve2 --screenshot captures/test.png --camera 0,72,-28,0,15
```
