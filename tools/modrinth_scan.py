#!/usr/bin/env python3
"""Resumable full end-to-end Modrinth catalog scanner across all 6 project types."""

import argparse
import json
import os
import sqlite3
import sys
import time
import urllib.error
import urllib.parse
import urllib.request

UA = "SlipperSteve2-IdeaScanner/1.0 (https://github.com/ycftbwc/SlipperSteve2)"
PROJECT_TYPES = ["shader", "datapack", "modpack", "plugin", "resourcepack", "mod"]
LIMIT = 100
STEP = 95  # 5-item overlap prevents misses during live uploads


def init_db(db_path: str) -> sqlite3.Connection:
    os.makedirs(os.path.dirname(db_path) or ".", exist_ok=True)
    conn = sqlite3.connect(db_path, timeout=30)
    conn.execute("PRAGMA journal_mode=WAL;")
    conn.execute("PRAGMA synchronous=NORMAL;")
    conn.execute(
        """
        CREATE TABLE IF NOT EXISTS projects (
            project_id TEXT PRIMARY KEY,
            project_type TEXT NOT NULL,
            slug TEXT NOT NULL,
            title TEXT NOT NULL,
            description TEXT NOT NULL,
            author TEXT,
            categories_json TEXT,
            versions_json TEXT,
            downloads INTEGER DEFAULT 0,
            follows INTEGER DEFAULT 0,
            date_created TEXT,
            date_modified TEXT,
            client_side TEXT,
            server_side TEXT,
            icon_url TEXT,
            license TEXT
        )
        """
    )
    conn.execute(
        """
        CREATE TABLE IF NOT EXISTS scan_state (
            project_type TEXT PRIMARY KEY,
            next_offset INTEGER NOT NULL DEFAULT 0,
            total_hits INTEGER NOT NULL DEFAULT 0,
            done INTEGER NOT NULL DEFAULT 0,
            updated_at REAL NOT NULL DEFAULT 0
        )
        """
    )
    conn.commit()
    return conn


def fetch_page(project_type: str, offset: int) -> tuple[dict, dict]:
    facets = json.dumps([[f"project_type:{project_type}"]])
    url = (
        f"https://api.modrinth.com/v2/search?limit={LIMIT}&offset={offset}"
        f"&index=newest&facets={urllib.parse.quote(facets)}"
    )
    backoff = 2.0
    for attempt in range(8):
        req = urllib.request.Request(url, headers={"User-Agent": UA, "Accept": "application/json"})
        try:
            with urllib.request.urlopen(req, timeout=30) as resp:
                hdrs = {k.lower(): v for k, v in resp.headers.items()}
                data = json.loads(resp.read().decode("utf-8"))
                return data, hdrs
        except urllib.error.HTTPError as e:
            if e.code == 429:
                reset_s = e.headers.get("X-Ratelimit-Reset") or e.headers.get("x-ratelimit-reset")
                wait = float(reset_s) + 1.0 if reset_s else backoff
                wait = max(1.0, min(wait, 90.0))
                print(f"[429] {project_type} off={offset}: sleeping {wait:.1f}s", flush=True)
                time.sleep(wait)
                backoff = min(backoff * 2.0, 60.0)
                continue
            if 500 <= e.code < 600:
                print(f"[{e.code}] {project_type} off={offset}: retry {attempt+1} in {backoff:.1f}s", flush=True)
                time.sleep(backoff)
                backoff = min(backoff * 2.0, 60.0)
                continue
            raise
        except Exception as e:
            print(f"[ERR] {project_type} off={offset}: {e}; retry {attempt+1} in {backoff:.1f}s", flush=True)
            time.sleep(backoff)
            backoff = min(backoff * 2.0, 60.0)
    raise RuntimeError(f"Failed to fetch {project_type} offset={offset} after retries")


def print_status(conn: sqlite3.Connection) -> None:
    rows = conn.execute("SELECT project_type, next_offset, total_hits, done FROM scan_state").fetchall()
    counts = dict(conn.execute("SELECT project_type, COUNT(*) FROM projects GROUP BY project_type").fetchall())
    state_map = {r[0]: r for r in rows}
    total_db = sum(counts.values())
    print(f"DB total unique projects: {total_db}")
    for pt in PROJECT_TYPES:
        st = state_map.get(pt)
        cnt = counts.get(pt, 0)
        if st:
            _, off, total, done = st
            pct = (min(off, total) / total * 100.0) if total > 0 else 0.0
            print(f"  {pt:14s}: db={cnt:>7d}  off={off:>7d}/{total:>7d} ({pct:5.1f}%)  done={done}")
        else:
            print(f"  {pt:14s}: db={cnt:>7d}  not started")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--db", default="data/modrinth_catalog.sqlite")
    parser.add_argument("--status", action="store_true")
    parser.add_argument("--min-interval", type=float, default=0.22, help="Min seconds between API requests (~4.5 req/s)")
    parser.add_argument("--types", default="", help="Comma-separated subset of project types (default: all 6)")
    args = parser.parse_args()

    conn = init_db(args.db)
    if args.status:
        print_status(conn)
        return 0

    types = [t.strip() for t in args.types.split(",") if t.strip()] if args.types else PROJECT_TYPES
    last_req_ts = 0.0
    t0 = time.monotonic()
    pages_fetched = 0

    for pt in types:
        row = conn.execute(
            "SELECT next_offset, total_hits, done FROM scan_state WHERE project_type=?",
            (pt,),
        ).fetchone()
        if row and row[2] == 1:
            print(f"[SKIP] {pt}: already done ({row[1]} total_hits)", flush=True)
            continue
        offset = row[0] if row else 0
        total_hits = row[1] if row else 0
        print(f"[START] {pt} from offset={offset}", flush=True)

        while True:
            elapsed = time.monotonic() - last_req_ts
            if elapsed < args.min_interval:
                time.sleep(args.min_interval - elapsed)
            last_req_ts = time.monotonic()

            data, hdrs = fetch_page(pt, offset)
            pages_fetched += 1
            hits = data.get("hits") or []
            total_hits = int(data.get("total_hits", total_hits))

            rows_to_insert = []
            for h in hits:
                pid = h.get("project_id")
                if not pid:
                    continue
                rows_to_insert.append(
                    (
                        pid,
                        h.get("project_type") or pt,
                        h.get("slug") or "",
                        h.get("title") or "",
                        h.get("description") or "",
                        h.get("author") or "",
                        json.dumps(h.get("categories") or [], ensure_ascii=False),
                        json.dumps(h.get("versions") or [], ensure_ascii=False),
                        int(h.get("downloads") or 0),
                        int(h.get("follows") or 0),
                        h.get("date_created") or "",
                        h.get("date_modified") or "",
                        h.get("client_side") or "",
                        h.get("server_side") or "",
                        h.get("icon_url") or "",
                        h.get("license") or "",
                    )
                )

            if rows_to_insert:
                conn.executemany(
                    """
                    INSERT OR REPLACE INTO projects (
                        project_id, project_type, slug, title, description, author,
                        categories_json, versions_json, downloads, follows,
                        date_created, date_modified, client_side, server_side,
                        icon_url, license
                    ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
                    """,
                    rows_to_insert,
                )

            next_offset = offset + STEP
            done = 1 if (len(hits) == 0 or next_offset >= total_hits or offset + len(hits) >= total_hits) else 0
            conn.execute(
                """
                INSERT OR REPLACE INTO scan_state (project_type, next_offset, total_hits, done, updated_at)
                VALUES (?, ?, ?, ?, ?)
                """,
                (pt, next_offset, total_hits, done, time.time()),
            )
            conn.commit()

            rem_s = hdrs.get("x-ratelimit-remaining")
            rst_s = hdrs.get("x-ratelimit-reset")
            if pages_fetched % 25 == 0 or done:
                dt = time.monotonic() - t0
                print(
                    f"  [{pt}] off={offset:>6d}/{total_hits:>6d} hits={len(hits):>3d} "
                    f"rl_rem={rem_s} pages={pages_fetched} elapsed={dt:.1f}s" + (" DONE" if done else ""),
                    flush=True,
                )

            if done:
                break
            if rem_s is not None:
                try:
                    rem = int(rem_s)
                    if rem < 15:
                        rst = float(rst_s) + 1.0 if rst_s else 15.0
                        rst = max(1.0, min(rst, 70.0))
                        print(f"  [RL] remaining={rem}, sleeping {rst:.1f}s", flush=True)
                        time.sleep(rst)
                except ValueError:
                    pass
            offset = next_offset

    print("=== FINAL SCAN STATUS ===", flush=True)
    print_status(conn)
    return 0


if __name__ == "__main__":
    sys.exit(main())
