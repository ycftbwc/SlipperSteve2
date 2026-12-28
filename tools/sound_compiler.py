#!/usr/bin/env python3
"""Compile real vanilla Minecraft 1.8.9 .ogg sounds into ~/.cache/slippersteve2/vanilla_sounds.bin (SS2A v1)."""

from __future__ import annotations

import argparse
import json
import os
import struct
import subprocess
import sys
from pathlib import Path

DEFAULT_ASSETS = Path("/home/user/archive/Minecraft/yenimc/assets")
DEFAULT_OUT = Path.home() / ".cache/slippersteve2/vanilla_sounds.bin"
SAMPLE_RATE = 44100

# Matches ss::SoundCue enum order in src/audio/sound_cues.hpp (0..10)
CUE_SOURCES: list[tuple[str, list[str], float]] = [
    ("Hit", [
        "minecraft/sounds/damage/hit1.ogg",
        "minecraft/sounds/damage/hit2.ogg",
        "minecraft/sounds/damage/hit3.ogg",
    ], 0.85),
    ("Crit", [
        "minecraft/sounds/damage/hit1.ogg",
        "minecraft/sounds/damage/hit2.ogg",
        "minecraft/sounds/damage/hit3.ogg",
    ], 1.00),
    ("Hurt", [
        "minecraft/sounds/damage/fallsmall.ogg",
        "minecraft/sounds/damage/hit1.ogg",
        "minecraft/sounds/damage/hit2.ogg",
    ], 0.90),
    ("Block", [
        "minecraft/sounds/dig/wood1.ogg",
        "minecraft/sounds/dig/wood2.ogg",
        "minecraft/sounds/dig/wood3.ogg",
        "minecraft/sounds/dig/wood4.ogg",
    ], 0.65),
    ("StepGrass", [
        "minecraft/sounds/step/grass1.ogg",
        "minecraft/sounds/step/grass2.ogg",
        "minecraft/sounds/step/grass3.ogg",
        "minecraft/sounds/step/grass4.ogg",
        "minecraft/sounds/step/grass5.ogg",
        "minecraft/sounds/step/grass6.ogg",
    ], 0.30),
    ("StepStone", [
        "minecraft/sounds/step/stone1.ogg",
        "minecraft/sounds/step/stone2.ogg",
        "minecraft/sounds/step/stone3.ogg",
        "minecraft/sounds/step/stone4.ogg",
        "minecraft/sounds/step/stone5.ogg",
        "minecraft/sounds/step/stone6.ogg",
    ], 0.30),
    ("StepWood", [
        "minecraft/sounds/step/wood1.ogg",
        "minecraft/sounds/step/wood2.ogg",
        "minecraft/sounds/step/wood3.ogg",
        "minecraft/sounds/step/wood4.ogg",
        "minecraft/sounds/step/wood5.ogg",
        "minecraft/sounds/step/wood6.ogg",
    ], 0.30),
    ("StepSand", [
        "minecraft/sounds/step/sand1.ogg",
        "minecraft/sounds/step/sand2.ogg",
        "minecraft/sounds/step/sand3.ogg",
        "minecraft/sounds/step/sand4.ogg",
        "minecraft/sounds/step/sand5.ogg",
    ], 0.30),
    ("StepWater", [
        "minecraft/sounds/liquid/splash.ogg",
        "minecraft/sounds/liquid/splash2.ogg",
        "minecraft/sounds/liquid/swim1.ogg",
        "minecraft/sounds/liquid/swim2.ogg",
    ], 0.35),
    ("SwordSwing", [
        "minecraft/sounds/random/wood_click.ogg",
        "minecraft/sounds/step/cloth1.ogg",
        "minecraft/sounds/step/cloth2.ogg",
    ], 0.45),
    ("MenuClick", [
        "minecraft/sounds/random/click.ogg",
    ], 0.65),
]


def decode_ogg_to_s16le(path: Path, gain: float) -> bytes:
    proc = subprocess.run(
        [
            "ffmpeg", "-v", "error", "-i", str(path),
            "-af", f"volume={gain:.3f}",
            "-f", "s16le", "-acodec", "pcm_s16le",
            "-ac", "1", "-ar", str(SAMPLE_RATE),
            "pipe:1",
        ],
        check=True,
        capture_output=True,
    )
    # Trim to max 1.2s so the cache stays tiny and playback is snappy
    max_bytes = int(SAMPLE_RATE * 1.2) * 2
    data = proc.stdout[:max_bytes]
    # Ensure 2-byte aligned
    return data[: len(data) & ~1]


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--assets", type=Path, default=DEFAULT_ASSETS)
    ap.add_argument("--out", type=Path, default=DEFAULT_OUT)
    args = ap.parse_args()

    idx_path = args.assets / "indexes" / "1.8.json"
    if not idx_path.is_file():
        print(f"[sound_compiler] Missing index: {idx_path}", file=sys.stderr)
        return 1

    with idx_path.open("r", encoding="utf-8") as f:
        objs = json.load(f)["objects"]

    entries: list[tuple[int, bytes]] = []
    for cue_idx, (name, rel_paths, gain) in enumerate(CUE_SOURCES):
        count = 0
        for rel in rel_paths:
            meta = objs.get(rel)
            if not meta:
                continue
            h = meta["hash"]
            ogg_path = args.assets / "objects" / h[:2] / h
            if not ogg_path.is_file():
                continue
            pcm = decode_ogg_to_s16le(ogg_path, gain)
            if len(pcm) >= 64:
                entries.append((cue_idx, pcm))
                count += 1
        print(f"  [{cue_idx:2d}] {name:10s}: {count} vanilla variants")

    if not entries:
        print("[sound_compiler] No sounds compiled!", file=sys.stderr)
        return 1

    args.out.parent.mkdir(parents=True, exist_ok=True)
    tmp = args.out.with_suffix(".bin.tmp")
    with tmp.open("wb") as f:
        # SS2A v1 header: magic[4], version(u32), sample_rate(u32), num_cues(u32), num_entries(u32)
        f.write(struct.pack("<4s4I", b"SS2A", 1, SAMPLE_RATE, len(CUE_SOURCES), len(entries)))
        for cue_idx, pcm in entries:
            n_samples = len(pcm) // 2
            f.write(struct.pack("<2I", cue_idx, n_samples))
            f.write(pcm)
    os.replace(tmp, args.out)
    size_kb = args.out.stat().st_size / 1024.0
    print(f"[sound_compiler] Wrote {args.out} ({size_kb:.1f} KiB, {len(entries)} vanilla clips)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
