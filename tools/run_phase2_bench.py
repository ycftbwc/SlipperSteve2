#!/usr/bin/env python3
"""Run silent headless UHD 605 Phase 2 benchmarks (Faithful 64x default, 75+ FPS target),
record 5s 30fps showcase clip, and generate showcase + before/after comparison grids."""

import glob
import json
import os
import subprocess
import sys
import time

BIN = "./bin/slippersteve2"
PACK_DIR = os.path.expanduser("~/.cache/slippersteve2/packs")
OUT_JSON = "captures/phase2_stats.json"


def read_gpu_freq_mhz() -> int:
    for p in glob.glob("/sys/class/drm/card*/gt_act_freq_mhz") + glob.glob("/sys/class/drm/card*/device/gt_act_freq_mhz"):
        try:
            return int(open(p).read().strip())
        except Exception:
            pass
    return -1


def read_mem_avail_mib() -> float:
    try:
        for line in open("/proc/meminfo"):
            if line.startswith("MemAvailable:"):
                return int(line.split()[1]) / 1024.0
    except Exception:
        pass
    return -1.0


def run_case(label: str, args: list[str], warmup: float = 4.0, seconds: float = 5.0, save_shot: str = "") -> dict | None:
    cmd = ["nice", "-n", "10", BIN, "--headless", "--no-audio", "--width", "1024", "--height", "768"] + args
    if save_shot:
        cmd += ["--screenshot", save_shot, "--screenshot-frame", "15"]
    if seconds > 0:
        cmd += ["--benchmark", "--warmup", f"{warmup:.1f}", "--seconds", f"{seconds:.1f}", "--json"]
    print(f"[RUN] {label} | mem_avail={read_mem_avail_mib():.0f} MiB | gpu_mhz={read_gpu_freq_mhz()}", flush=True)
    t0 = time.monotonic()
    p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    freqs = []
    while p.poll() is None:
        f = read_gpu_freq_mhz()
        if f > 0:
            freqs.append(f)
        time.sleep(0.25)
    out, err = p.communicate()
    dt = time.monotonic() - t0
    if p.returncode != 0:
        print(f"  [FAIL] rc={p.returncode} stderr={err.strip()[:400]}", flush=True)
        return None
    gpu_end = read_gpu_freq_mhz()
    avg_mhz = round(sum(freqs) / len(freqs), 1) if freqs else gpu_end
    stats = None
    for line in out.splitlines():
        line = line.strip()
        if line.startswith("{") and '"avg_fps"' in line:
            stats = json.loads(line)
            stats["gpu_mhz_end"] = gpu_end
            stats["avg_gpu_mhz"] = avg_mhz
            stats["wall_s"] = round(dt, 2)
    if stats:
        print(
            f"  [OK] {stats['avg_fps']:6.1f} FPS | 1%={stats['low_1pct_fps']:5.1f} | "
            f"p50={stats['p50_ms']:5.2f}ms p99={stats['p99_ms']:5.2f}ms | "
            f"cpu={stats['avg_cpu_ms']:.2f} gpu={stats['avg_gpu_ms']:.2f}ms | "
            f"mhz={stats['avg_gpu_mhz']:.0f} | RSS={stats['rss_mib']:.1f} MiB | "
            f"launch={stats['launch_ms']:.0f}ms | quads={stats['total_quads']}",
            flush=True,
        )
    else:
        print(f"  [OK] shot/clip done in {dt:.1f}s (gpu_mhz={gpu_end})", flush=True)
    return stats


def build_grids(all_stats: dict) -> None:
    try:
        from PIL import Image, ImageDraw, ImageFont
    except ImportError:
        print("[WARN] Pillow unavailable in current Python; run with uv run --with pillow for grids", flush=True)
        return

    def load_font(sz: int):
        for p in [
            "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf",
            "/usr/share/fonts/dejavu/DejaVuSans-Bold.ttf",
            "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
        ]:
            if os.path.exists(p):
                return ImageFont.truetype(p, sz)
        return ImageFont.load_default()

    def make_grid(items: list[tuple[str, str]], cols: int, out_path: str, cell_w: int, cell_h: int, title: str):
        valid = [(lbl, path) for lbl, path in items if os.path.exists(path)]
        if not valid:
            return
        rows = (len(valid) + cols - 1) // cols
        banner_h, label_h, pad = 44, 30, 8
        tw = cols * cell_w + (cols + 1) * pad
        th = banner_h + rows * (cell_h + label_h) + (rows + 1) * pad
        canvas = Image.new("RGB", (tw, th), (18, 20, 26))
        draw = ImageDraw.Draw(canvas)
        ft, fl = load_font(20), load_font(14)
        draw.text((pad + 4, 11), title, fill=(240, 244, 250), font=ft)
        for idx, (lbl, path) in enumerate(valid):
            r, c = divmod(idx, cols)
            x = pad + c * (cell_w + pad)
            y = banner_h + pad + r * (cell_h + label_h + pad)
            img = Image.open(path).convert("RGB").resize((cell_w, cell_h), Image.Resampling.LANCZOS)
            canvas.paste(img, (x, y))
            draw.rectangle([x, y + cell_h, x + cell_w, y + cell_h + label_h], fill=(28, 32, 42))
            draw.text((x + 8, y + cell_h + 7), lbl, fill=(235, 240, 248), font=fl)
        canvas.save(out_path, optimize=True)
        print(f"Saved {out_path} ({tw}x{th})", flush=True)

    def fmt(lbl: str, key: str) -> str:
        s = all_stats.get(key)
        if not s:
            return lbl
        return f"{lbl} | {s['avg_fps']:.1f} FPS (1% {s['low_1pct_fps']:.1f}) | {s['avg_gpu_mhz']:.0f} MHz"

    make_grid(
        [
            (fmt("Faithful 64x - Overview", "p2_overview"), "captures/p2_overview.png"),
            (fmt("Faithful 64x - Village / 3D Logs", "p2_village"), "captures/p2_village.png"),
            (fmt("Faithful 64x - Water (uWaveTex)", "p2_water"), "captures/p2_water.png"),
            (fmt("Faithful 64x - Cave & Ores", "p2_cave"), "captures/p2_cave.png"),
            (fmt("Golden Sunset (time=11400)", "p2_sunset"), "captures/p2_sunset.png"),
            (fmt("Starry Night (time=18000)", "p2_night"), "captures/p2_night.png"),
            (fmt("Combat: 24 Skinned Entities", "p2_combat"), "captures/p2_combat.png"),
            (fmt("PBR JG 256x - Overview", "p2_pbr_jg_256"), "captures/p2_pbr_jg_256.png"),
        ],
        cols=4,
        out_path="captures/phase2_showcase_grid.png",
        cell_w=460, cell_h=345,
        title="SlipperSteve2 Phase 2 - Faithful 64x Default, Organic Clouds/Water, 3D Logs/Leaves, Skinned Mobs (1024x768, Silent EGL)",
    )

    make_grid(
        [
            ("BEFORE (Phase 1): Square Clouds", "captures/cmp_pack_pbr_jg_128_overview.png"),
            ("AFTER (Phase 2): Organic uCloudTex + Faithful 64x", "captures/p2_overview.png"),
            ("BEFORE (Phase 1): Repeating Water Bands", "captures/scene_water.png"),
            ("AFTER (Phase 2): Silky 6-Wave uWaveTex Water", "captures/p2_water.png"),
            ("BEFORE (Phase 1): Blobbies Placeholders", "captures/scene_combat.png"),
            ("AFTER (Phase 2): Articulated Faithful 64x Skins & Armor", "captures/p2_combat.png"),
            ("BEFORE (Phase 1): Blocky Logs / Hard Grass", "captures/cmp_pack_pbr_jg_128_village.png"),
            ("AFTER (Phase 2): 3D Octagonal Logs, Bushy Leaves, BetterGrass", "captures/p2_village.png"),
        ],
        cols=2,
        out_path="captures/phase2_fixes_compare.png",
        cell_w=640, cell_h=480,
        title="SlipperSteve2 - Phase 1 vs Phase 2 Visual Fixes (Intel N5000 / UHD 605, 1024x768)",
    )


def main() -> int:
    os.makedirs("captures", exist_ok=True)
    if "--grids-only" in sys.argv:
        stats = json.load(open(OUT_JSON)) if os.path.exists(OUT_JSON) else {}
        build_grids(stats)
        return 0

    f64 = os.path.join(PACK_DIR, "faithful_64.ss2pack")
    pbr256 = os.path.join(PACK_DIR, "pbr_jg_256.ss2pack")
    all_stats = {}

    cases = [
        ("p2_overview", ["--showcase", "--pack", f64, "--preset", "overview", "--time", "1800"]),
        ("p2_village", ["--showcase", "--pack", f64, "--preset", "village", "--time", "1800"]),
        ("p2_cave", ["--showcase", "--pack", f64, "--preset", "cave", "--time", "1800"]),
        ("p2_water", ["--showcase", "--pack", f64, "--preset", "water", "--time", "1800"]),
        ("p2_sunset", ["--showcase", "--pack", f64, "--preset", "overview", "--time", "11400"]),
        ("p2_night", ["--showcase", "--pack", f64, "--preset", "overview", "--time", "18000"]),
        ("p2_combat", ["--showcase", "--pack", f64, "--preset", "combat", "--time", "1800", "--combat-stress"]),
        ("p2_pbr_jg_256", ["--showcase", "--pack", pbr256, "--preset", "overview", "--time", "1800"]),
    ]

    for key, args in cases:
        st = run_case(key, args, warmup=4.0, seconds=5.0, save_shot=f"captures/{key}.png")
        if st:
            all_stats[key] = st

    if "--no-clip" not in sys.argv:
        run_case(
            "p2_orbit_clip",
            ["--showcase", "--pack", f64, "--preset", "overview", "--orbit", "--time", "1800",
             "--record", "captures/phase2_faithful64_showcase.mp4", "--record-seconds", "5", "--record-fps", "30"],
            warmup=0.0, seconds=0.0,
        )

    with open(OUT_JSON, "w") as f:
        json.dump(all_stats, f, indent=2)
    print(f"Saved {OUT_JSON}", flush=True)
    build_grids(all_stats)
    return 0


if __name__ == "__main__":
    sys.exit(main())
