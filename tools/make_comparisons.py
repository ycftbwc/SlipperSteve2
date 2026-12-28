#!/usr/bin/env python3
"""Create labeled side-by-side comparison grids from captured PNG screenshots."""

import argparse
import os
from PIL import Image, ImageDraw, ImageFont


def load_font(size: int):
    for p in [
        "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf",
        "/usr/share/fonts/dejavu/DejaVuSans-Bold.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
    ]:
        if os.path.exists(p):
            return ImageFont.truetype(p, size)
    return ImageFont.load_default()


def make_grid(items: list[tuple[str, str]], cols: int, out_path: str, cell_w: int = 512, cell_h: int = 384, title: str = ""):
    valid = [(lbl, path) for lbl, path in items if os.path.exists(path)]
    if not valid:
        print(f"[SKIP] {out_path}: no input PNGs found")
        return
    rows = (len(valid) + cols - 1) // cols
    banner_h = 44 if title else 0
    label_h = 30
    pad = 8
    total_w = cols * cell_w + (cols + 1) * pad
    total_h = banner_h + rows * (cell_h + label_h) + (rows + 1) * pad
    canvas = Image.new("RGB", (total_w, total_h), (18, 20, 26))
    draw = ImageDraw.Draw(canvas)
    f_title = load_font(22)
    f_lbl = load_font(15)

    if title:
        draw.text((pad + 4, 10), title, fill=(240, 244, 250), font=f_title)

    for idx, (lbl, path) in enumerate(valid):
        r = idx // cols
        c = idx % cols
        x = pad + c * (cell_w + pad)
        y = banner_h + pad + r * (cell_h + label_h + pad)
        img = Image.open(path).convert("RGB").resize((cell_w, cell_h), Image.Resampling.LANCZOS)
        canvas.paste(img, (x, y))
        draw.rectangle([x, y + cell_h, x + cell_w, y + cell_h + label_h], fill=(28, 32, 42))
        draw.text((x + 8, y + cell_h + 7), lbl, fill=(235, 240, 248), font=f_lbl)

    os.makedirs(os.path.dirname(out_path) or ".", exist_ok=True)
    canvas.save(out_path, optimize=True)
    print(f"Saved {out_path} ({total_w}x{total_h}, {len(valid)} tiles)")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--mode", choices=["packs", "res", "scenes", "all"], default="all")
    parser.add_argument("--stats-json", default="")
    args = parser.parse_args()

    stats = {}
    if args.stats_json and os.path.exists(args.stats_json):
        import json
        stats = json.load(open(args.stats_json))

    def fmt(lbl, key):
        s = stats.get(key)
        if not s:
            return lbl
        return f"{lbl} | {s['avg_fps']:.1f} FPS (1% {s['low_1pct_fps']:.1f}) | {s['rss_mib']:.0f} MiB"

    if args.mode in ("packs", "all"):
        make_grid(
            [
                ("Baseline (SlipperSteve 1x1 flat)", "captures/00_baseline_original.png"),
                (fmt("PBR JG 128x (LabPBR 100%)", "pack_pbr_jg_128"), "captures/cmp_pack_pbr_jg_128_overview.png"),
                (fmt("rotrBLOCKS 128x (LabPBR)", "pack_rotrblocks_128"), "captures/cmp_pack_rotrblocks_128_overview.png"),
                (fmt("ModernArch 128x (LabPBR)", "pack_modernarch_128"), "captures/cmp_pack_modernarch_128_overview.png"),
                (fmt("LBPR Reload 128x (Synth _n/_s)", "pack_lbpr_reload_128"), "captures/cmp_pack_lbpr_reload_128_overview.png"),
                (fmt("Optimum Realism 128x (LabPBR)", "pack_optimum_realism_128"), "captures/cmp_pack_optimum_realism_128_overview.png"),
            ],
            cols=3,
            out_path="captures/comparison_packs.png",
            title="SlipperSteve2 — Realistic Pack Comparison (Intel N5000 / UHD 605, 1024x768, Silent Headless EGL)",
        )
        make_grid(
            [
                ("PBR JG 128x — Village", "captures/cmp_pack_pbr_jg_128_village.png"),
                ("rotrBLOCKS 128x — Village", "captures/cmp_pack_rotrblocks_128_village.png"),
                ("ModernArch 128x — Village", "captures/cmp_pack_modernarch_128_village.png"),
                ("LBPR Reload 128x — Village", "captures/cmp_pack_lbpr_reload_128_village.png"),
                ("Optimum Realism 128x — Village", "captures/cmp_pack_optimum_realism_128_village.png"),
            ],
            cols=3,
            out_path="captures/comparison_packs_village.png",
            title="SlipperSteve2 — Village Close-Up Pack Comparison",
        )

    if args.mode in ("res", "all"):
        make_grid(
            [
                (fmt("PBR JG 64x", "res_64"), "captures/cmp_res_64.png"),
                (fmt("PBR JG 128x", "res_128"), "captures/cmp_res_128.png"),
                (fmt("PBR JG 256x (Native)", "res_256"), "captures/cmp_res_256.png"),
                (fmt("PBR JG 512x", "res_512"), "captures/cmp_res_512.png"),
            ],
            cols=2,
            out_path="captures/comparison_resolutions.png",
            title="SlipperSteve2 — Resolution Scaling Comparison (PBR JG, Intel N5000 / UHD 605, 1024x768)",
        )

    if args.mode in ("scenes", "all"):
        make_grid(
            [
                (fmt("Cave (Ores + Lava + Torches)", "scene_cave"), "captures/scene_cave.png"),
                (fmt("Water / Waterfall / Pier", "scene_water"), "captures/scene_water.png"),
                (fmt("Golden Sunset (time=12400)", "scene_sunset"), "captures/scene_sunset.png"),
                (fmt("Starry Night (time=18000)", "scene_night"), "captures/scene_night.png"),
                (fmt("Combat Stress (24 entities)", "scene_combat"), "captures/scene_combat.png"),
            ],
            cols=3,
            out_path="captures/comparison_scenes.png",
            title="SlipperSteve2 — Lighting, Atmosphere, Water, Cave & Heavy Combat Showcase",
        )


if __name__ == "__main__":
    main()
