#!/usr/bin/env python3
"""Download and audit 5 top freely downloadable realistic Minecraft texture packs from Modrinth."""

import json
import os
import sys
import urllib.request
import zipfile
from collections import Counter

UA = "SlipperSteve2-PackFetcher/1.0 (https://github.com/ycftbwc/SlipperSteve2)"
OUT_DIR = "assets/packs"

# (local_stem, modrinth_slug, preferred_substring)
PACKS = [
    ("faithful_64", "faithful-64x", "Release"),
    ("rotrblocks_128", "rotrblocks", "128x"),
    ("modernarch_128", "modernarch", "128x"),
    ("lbpr_reload_128", "lb-photo-realism-reload", "1.21.8"),
    ("optimum_realism_64", "optimum-realism", "64x"),
    ("pbr_jg_256", "pbr-jg", "JG"),
]


def get_json(url: str):
    req = urllib.request.Request(url, headers={"User-Agent": UA})
    with urllib.request.urlopen(req, timeout=30) as r:
        return json.loads(r.read().decode("utf-8"))


def download_file(url: str, dest: str, expected_size: int) -> None:
    if os.path.exists(dest) and expected_size > 0 and os.path.getsize(dest) == expected_size:
        print(f"  [SKIP] {dest} already downloaded ({expected_size/1048576:.1f} MB)", flush=True)
        return
    tmp = dest + ".part"
    req = urllib.request.Request(url, headers={"User-Agent": UA})
    print(f"  [GET]  {url} -> {dest} ({expected_size/1048576:.1f} MB)", flush=True)
    with urllib.request.urlopen(req, timeout=120) as r, open(tmp, "wb") as f:
        got = 0
        while True:
            chunk = r.read(1024 * 1024)
            if not chunk:
                break
            f.write(chunk)
            got += len(chunk)
    os.replace(tmp, dest)
    print(f"  [DONE] {dest} ({got/1048576:.1f} MB)", flush=True)


def png_size(data: bytes) -> tuple[int, int]:
    if len(data) >= 24 and data[:8] == b"\x89PNG\r\n\x1a\n" and data[12:16] == b"IHDR":
        w = int.from_bytes(data[16:20], "big")
        h = int.from_bytes(data[20:24], "big")
        return w, h
    return 0, 0


def audit_zip(path: str) -> dict:
    blocks = 0
    normals = 0
    specs = 0
    items = 0
    entities = 0
    env = 0
    modern = 0
    legacy = 0
    widths = Counter()
    with zipfile.ZipFile(path, "r") as zf:
        for info in zf.infolist():
            n = info.filename.lower()
            if not n.endswith(".png"):
                continue
            if "/textures/block/" in n or "/textures/blocks/" in n:
                if "/textures/block/" in n:
                    modern += 1
                else:
                    legacy += 1
                base = os.path.basename(n)
                if base.endswith("_n.png"):
                    normals += 1
                elif base.endswith("_s.png"):
                    specs += 1
                else:
                    blocks += 1
                    if blocks <= 200:
                        try:
                            with zf.open(info, "r") as fp:
                                w, h = png_size(fp.read(32))
                                if w > 0:
                                    widths[w] += 1
                        except Exception:
                            pass
            elif "/textures/item/" in n or "/textures/items/" in n:
                items += 1
            elif "/textures/entity/" in n:
                entities += 1
            elif "/textures/environment/" in n or "/sky/" in n or "/colormap/" in n:
                env += 1
    top_res = widths.most_common(3)
    return {
        "blocks": blocks,
        "normals": normals,
        "specs": specs,
        "items": items,
        "entities": entities,
        "env": env,
        "modern_paths": modern,
        "legacy_paths": legacy,
        "sample_widths": top_res,
    }


def main() -> int:
    os.makedirs(OUT_DIR, exist_ok=True)
    report = {}
    for stem, slug, pref in PACKS:
        print(f"=== {stem} ({slug}) ===", flush=True)
        vers = get_json(f"https://api.modrinth.com/v2/project/{slug}/version")
        chosen = None
        for v in vers:
            files = v.get("files") or []
            pf = next((x for x in files if x.get("primary")), files[0] if files else None)
            if not pf or not pf["filename"].lower().endswith(".zip"):
                continue
            if pref.lower() in pf["filename"].lower() or pref.lower() in (v.get("version_number") or "").lower():
                chosen = (v, pf)
                break
        if chosen is None:
            for v in vers:
                files = v.get("files") or []
                pf = next((x for x in files if x.get("primary")), files[0] if files else None)
                if pf and pf["filename"].lower().endswith(".zip"):
                    chosen = (v, pf)
                    break
        if chosen is None:
            print(f"  [ERR] No zip found for {slug}", file=sys.stderr)
            continue
        v, pf = chosen
        dest = os.path.join(OUT_DIR, f"{stem}.zip")
        download_file(pf["url"], dest, int(pf.get("size") or 0))
        audit = audit_zip(dest)
        audit["filename"] = pf["filename"]
        audit["version"] = v.get("version_number")
        audit["size_mb"] = round(os.path.getsize(dest) / 1048576, 1)
        audit["url"] = pf["url"]
        report[stem] = audit
        print(
            f"  [AUDIT] blocks={audit['blocks']} _n={audit['normals']} _s={audit['specs']} "
            f"items={audit['items']} ent={audit['entities']} env={audit['env']} "
            f"res={audit['sample_widths']} modern={audit['modern_paths']} legacy={audit['legacy_paths']}",
            flush=True,
        )

    with open(os.path.join(OUT_DIR, "audit.json"), "w") as f:
        json.dump(report, f, indent=2)
    print(f"Wrote {OUT_DIR}/audit.json", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
