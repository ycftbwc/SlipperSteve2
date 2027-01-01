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
# Play: opens the main menu. Name, servers, graphics and keys are chosen there and saved.
./bin/slippersteve2

# Straight to a server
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

## In the game

| Key | What it does |
|---|---|
| Esc | Pause menu: settings, controls, server list, HUD editor |
| O or F9 | Settings with search. Everything is saved in `~/.config/slippersteve2/settings.conf` |
| Middle mouse button | Short press: pick block. Hold: look around while you keep running straight (off on Hypixel, which bans it) |
| Right Shift | Move and resize HUD parts |
| F6 | Server list with player count and ping |
| F / C / F5 | Toggle sprint / zoom (scroll to change it) / camera view |
| F10 | Maximum real screen estate: only the world, the crosshair and name tags. Hearts, food, hotbar and hand come back for a moment when something changes, hold Tab to see everything |
| F1 / F2 / F3 / F4 / F7 / F8 / F11 | Hide HUD / screenshot / debug / photo mode / scoreboard / cinematic camera / fullscreen |

Every key can be changed under Controls. `--set KEY=VALUE` changes one setting for a single run, for example `--set motion_blur=40`.

What costs FPS, most expensive first: shadows (`--quality pvp` turns them off), 3D skin layers in crowds, motion blur. "Best FPS" in the pause menu sets all of it at once.

Servers with their own accounts: the client answers `/login` and `/register` by itself, with a random password per server. They are kept in `~/.config/slippersteve2/logins.txt`, readable only by you, and shown under Main menu > Account.

See [checklist.md](checklist.md) for what works, what is being tested and what is missing.
