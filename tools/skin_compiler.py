#!/usr/bin/env python3
"""Compile real Minecraft entity skins & armor textures from Faithful 64x into an SS2S v1 binary atlas.

Format (SS2S v1):
  Header (16 bytes): magic="SS2S" (4B), version=1 (u32), res=128 (u32), layers=12 (u32)
  Payload: `layers` contiguous RGBA8 images of size `res * res * 4` bytes (row 0 = top).

Logical UV space inside every layer is 64x64 (scaled by `res / 64`).
Classic 2:1 (64x32) textures are placed into the top half [0 .. res/2).
For armor layers (8..10), `humanoid_leggings` (2:1) is placed into the bottom half [res/2 .. res)
so leggings UVs map directly with v + 32 while staying in 12 compact layers.

Run with: uv run --with pillow python3 tools/skin_compiler.py
"""

import argparse
import io
import os
import struct
import sys
import zipfile

from PIL import Image

MAGIC = b"SS2S"
VERSION = 1
DEFAULT_RES = 128
LAYER_COUNT = 12

# Layer assignments (must match C++ EntityRenderer):
#   0 = steve
#   1 = alex (mapped onto wide model; Faithful wide/alex matches standard 4px arms cleanly)
#   2 = ari
#   3 = kai
#   4 = zombie
#   5 = skeleton
#   6 = creeper
#   7 = villager (base + plains type + farmer profession)
#   8 = diamond armor (top: humanoid, bottom: humanoid_leggings)
#   9 = iron armor    (top: humanoid, bottom: humanoid_leggings)
#  10 = gold armor    (top: humanoid, bottom: humanoid_leggings)
#  11 = solid white   (weapons, projectiles, tinted fallback)


def load_rgba(zf: zipfile.ZipFile, path: str) -> Image.Image:
    with zf.open(path, "r") as fp:
        return Image.open(io.BytesIO(fp.read())).convert("RGBA")


def fit_skin_layer(im: Image.Image, res: int) -> Image.Image:
    w, h = im.size
    canvas = Image.new("RGBA", (res, res), (0, 0, 0, 0))
    if w >= h * 2 - 1:
        # Classic 2:1 (64x32 logical) -> top half [0 .. res/2)
        half = im.resize((res, res // 2), Image.Resampling.NEAREST)
        canvas.paste(half, (0, 0))
    else:
        # Modern 1:1 (64x64 logical) -> full res x res
        full = im.resize((res, res), Image.Resampling.NEAREST)
        canvas.paste(full, (0, 0))
    return canvas


def build_armor_layer(zf: zipfile.ZipFile, material: str, res: int) -> Image.Image:
    canvas = Image.new("RGBA", (res, res), (0, 0, 0, 0))
    top_path = f"assets/minecraft/textures/entity/equipment/humanoid/{material}.png"
    bot_path = f"assets/minecraft/textures/entity/equipment/humanoid_leggings/{material}.png"
    top_im = load_rgba(zf, top_path).resize((res, res // 2), Image.Resampling.NEAREST)
    canvas.paste(top_im, (0, 0))
    if bot_path in zf.namelist():
        bot_im = load_rgba(zf, bot_path).resize((res, res // 2), Image.Resampling.NEAREST)
        canvas.paste(bot_im, (0, res // 2))
    return canvas


def build_villager_layer(zf: zipfile.ZipFile, res: int) -> Image.Image:
    names = set(zf.namelist())
    base = load_rgba(zf, "assets/minecraft/textures/entity/villager/villager.png")
    type_path = "assets/minecraft/textures/entity/villager/type/plains.png"
    prof_path = "assets/minecraft/textures/entity/villager/profession/farmer.png"
    if type_path in names:
        t_im = load_rgba(zf, type_path)
        if t_im.size != base.size:
            t_im = t_im.resize(base.size, Image.Resampling.NEAREST)
        base = Image.alpha_composite(base, t_im)
    if prof_path in names:
        p_im = load_rgba(zf, prof_path)
        if p_im.size != base.size:
            p_im = p_im.resize(base.size, Image.Resampling.NEAREST)
        base = Image.alpha_composite(base, p_im)
    return fit_skin_layer(base, res)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--zip", default="assets/packs/faithful_64.zip")
    ap.add_argument("--res", type=int, default=DEFAULT_RES)
    ap.add_argument("--out", default=os.path.expanduser("~/.cache/slippersteve2/packs/faithful_64_skins.bin"))
    ap.add_argument("--preview", default="")
    args = ap.parse_args()

    res = args.res
    if res < 64 or res > 512:
        print(f"Invalid res={res}", file=sys.stderr)
        return 1

    layers: list[tuple[str, Image.Image]] = []
    with zipfile.ZipFile(args.zip, "r") as zf:
        def add_zip(name: str, zpath: str):
            im = load_rgba(zf, zpath)
            layers.append((name, fit_skin_layer(im, res)))

        add_zip("steve", "assets/minecraft/textures/entity/player/wide/steve.png")
        add_zip("alex", "assets/minecraft/textures/entity/player/wide/alex.png")
        add_zip("ari", "assets/minecraft/textures/entity/player/wide/ari.png")
        add_zip("kai", "assets/minecraft/textures/entity/player/wide/kai.png")
        add_zip("zombie", "assets/minecraft/textures/entity/zombie/zombie.png")
        add_zip("skeleton", "assets/minecraft/textures/entity/skeleton/skeleton.png")
        add_zip("creeper", "assets/minecraft/textures/entity/creeper/creeper.png")
        layers.append(("villager", build_villager_layer(zf, res)))
        layers.append(("armor_diamond", build_armor_layer(zf, "diamond", res)))
        layers.append(("armor_iron", build_armor_layer(zf, "iron", res)))
        layers.append(("armor_gold", build_armor_layer(zf, "gold", res)))
        layers.append(("white", Image.new("RGBA", (res, res), (255, 255, 255, 255))))

    assert len(layers) == LAYER_COUNT, f"Expected {LAYER_COUNT} layers, got {len(layers)}"

    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    tmp = args.out + ".tmp"
    with open(tmp, "wb") as fp:
        fp.write(struct.pack("<4sIII", MAGIC, VERSION, res, len(layers)))
        for name, im in layers:
            raw = im.tobytes("raw", "RGBA")
            assert len(raw) == res * res * 4
            fp.write(raw)
            alpha = im.getchannel("A")
            nz = sum(1 for a in alpha.get_flattened_data() if a > 128) if hasattr(alpha, "get_flattened_data") else sum(1 for a in alpha.getdata() if a > 128)
            print(f"  layer {len(raw)}B {name:14s}: opaque={nz}/{res*res} ({100.0*nz/(res*res):.1f}%)")
    os.replace(tmp, args.out)
    print(f"Wrote {args.out} ({os.path.getsize(args.out)} bytes, SS2S v{VERSION}, {res}x{res}x{len(layers)})")

    if args.preview:
        os.makedirs(os.path.dirname(os.path.abspath(args.preview)), exist_ok=True)
        cols = 4
        rows = (len(layers) + cols - 1) // cols
        sheet = Image.new("RGBA", (cols * (res + 4) + 4, rows * (res + 4) + 4), (32, 36, 44, 255))
        for idx, (_, im) in enumerate(layers):
            cx = 4 + (idx % cols) * (res + 4)
            cy = 4 + (idx // cols) * (res + 4)
            bg = Image.new("RGBA", (res, res), (64, 72, 86, 255))
            sheet.paste(Image.alpha_composite(bg, im), (cx, cy))
        sheet.convert("RGB").save(args.preview)
        print(f"Wrote preview -> {args.preview}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
