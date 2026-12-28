#!/usr/bin/env python3
"""Run silent headless UHD 605 Phase 1 benchmarks, screenshots, clip & Protocol 47 E2E."""

import glob
import json
import os
import re
import subprocess
import sys
import time

BIN = "./bin/slippersteve2"
PACK_DIR = os.path.expanduser("~/.cache/slippersteve2/packs")
OUT_JSON = "captures/phase1_stats.json"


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


def run_case(label: str, args: list[str], warmup: float = 5.0, seconds: float = 5.0, save_shot: str = "") -> dict | None:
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


def main() -> int:
    os.makedirs("captures", exist_ok=True)
    all_stats = {}

    # Quick smoke capture first (verify NOT black/broken before full suite)
    if "--smoke" in sys.argv:
        run_case("smoke_pbr_jg_128", [
            "--showcase", "--pack", f"{PACK_DIR}/pbr_jg_128.ss2pack",
            "--preset", "overview", "--time", "1800",
        ], warmup=0.5, seconds=1.5, save_shot="captures/cmp_pack_pbr_jg_128_overview.png")
        return 0

    # 1. All 5 realistic texture packs at 128x (overview sustained bench + village screenshot)
    packs_128 = [
        ("pbr_jg_128", "pbr_jg_128.ss2pack"),
        ("rotrblocks_128", "rotrblocks_128.ss2pack"),
        ("modernarch_128", "modernarch_128.ss2pack"),
        ("lbpr_reload_128", "lbpr_reload_128.ss2pack"),
        ("optimum_realism_128", "optimum_realism_128.ss2pack"),
    ]
    for name, fname in packs_128:
        path = os.path.join(PACK_DIR, fname)
        if not os.path.exists(path):
            continue
        st = run_case(
            f"pack_{name}",
            ["--showcase", "--pack", path, "--preset", "overview", "--time", "1800"],
            warmup=5.0, seconds=5.0,
            save_shot=f"captures/cmp_pack_{name}_overview.png",
        )
        if st:
            all_stats[f"pack_{name}"] = st
        run_case(
            f"pack_{name}_village",
            ["--showcase", "--pack", path, "--preset", "village", "--time", "1800"],
            warmup=0.0, seconds=0.0,
            save_shot=f"captures/cmp_pack_{name}_village.png",
        )

    # 2. Resolution scaling on PBR JG (64, 128, 256, and guarded 512)
    for res in [64, 128, 256, 512]:
        path = os.path.join(PACK_DIR, f"pbr_jg_{res}.ss2pack")
        if not os.path.exists(path):
            continue
        mem_av = read_mem_avail_mib()
        if res == 512 and mem_av > 0 and mem_av < 550.0:
            print(f"[SKIP] res_512: MemAvailable={mem_av:.0f} MiB < 550 MiB safety guard", flush=True)
            continue
        st = run_case(
            f"res_{res}",
            ["--showcase", "--pack", path, "--preset", "overview", "--time", "1800"],
            warmup=5.0, seconds=5.0,
            save_shot=f"captures/cmp_res_{res}.png",
        )
        if st:
            all_stats[f"res_{res}"] = st

    # 3. Best pack scenes + times of day + heavy combat stress (default pbr_jg_256 if >=60 FPS else pbr_jg_128)
    best_res = 256 if (all_stats.get("res_256", {}).get("avg_fps", 0) >= 60.0) else 128
    best_pack = os.path.join(PACK_DIR, f"pbr_jg_{best_res}.ss2pack")
    print(f"=== Scene & Combat Suite on pbr_jg_{best_res} ===", flush=True)
    for key, args in [
        ("scene_cave", ["--showcase", "--pack", best_pack, "--preset", "cave", "--time", "1800"]),
        ("scene_water", ["--showcase", "--pack", best_pack, "--preset", "water", "--time", "1800"]),
        ("scene_sunset", ["--showcase", "--pack", best_pack, "--preset", "overview", "--time", "12400"]),
        ("scene_night", ["--showcase", "--pack", best_pack, "--preset", "overview", "--time", "18000"]),
        ("scene_combat", ["--showcase", "--pack", best_pack, "--preset", "combat", "--time", "1800", "--combat-stress"]),
    ]:
        st = run_case(key, args, warmup=5.0, seconds=5.0, save_shot=f"captures/{key}.png")
        if st:
            all_stats[key] = st

    # 4. Record silent 5s 30fps orbit clip
    run_case(
        "orbit_clip",
        ["--showcase", "--pack", best_pack, "--preset", "overview", "--orbit", "--time", "1800",
         "--record", "captures/phase1_showcase.mp4", "--record-seconds", "5", "--record-fps", "30"],
        warmup=0.0, seconds=0.0,
    )

    with open(OUT_JSON, "w") as f:
        json.dump(all_stats, f, indent=2)
    print(f"Saved {OUT_JSON}", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
