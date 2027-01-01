#!/usr/bin/env python3
"""Minimal Protocol 47 (Minecraft 1.8.9) test server for Milestone 2 & 3 verification."""

import argparse
import json
import math
import socket
import struct
import threading
import time
import zlib


def pack_varint(val: int) -> bytes:
    val &= 0xFFFFFFFF
    out = bytearray()
    while True:
        b = val & 0x7F
        val >>= 7
        if val:
            out.append(b | 0x80)
        else:
            out.append(b)
            break
    return bytes(out)


def pack_str(s: str) -> bytes:
    b = s.encode("utf-8")
    return pack_varint(len(b)) + b


def pack_pos(x: int, y: int, z: int) -> bytes:
    v = ((x & 0x3FFFFFF) << 38) | ((y & 0xFFF) << 26) | (z & 0x3FFFFFF)
    return struct.pack(">Q", v)


def _nbt_str(s: str) -> bytes:
    b = s.encode("utf-8")
    return struct.pack(">H", len(b)) + b


def pack_slot(item_id: int, count: int = 1, damage: int = 0,
              display_name: str = None, lore=None) -> bytes:
    if item_id < 0:
        return struct.pack(">h", -1)
    head = struct.pack(">hbh", item_id, count, damage)
    if not display_name and not lore:
        return head + b"\x00"
    disp = bytearray()
    if display_name:
        disp.extend(b"\x08" + _nbt_str("Name") + _nbt_str(display_name))
    if lore:
        disp.extend(b"\x09" + _nbt_str("Lore") + struct.pack(">Bi", 8, len(lore)))
        for line in lore:
            disp.extend(_nbt_str(line))
    root = b"\x0A\x00\x00" + b"\x0A" + _nbt_str("display") + bytes(disp) + b"\x00\x00"
    return head + root


def recv_exact(sock: socket.socket, n: int) -> bytes:
    buf = bytearray()
    while len(buf) < n:
        chunk = sock.recv(n - len(buf))
        if not chunk:
            raise EOFError("Client disconnected")
        buf.extend(chunk)
    return bytes(buf)


def read_varint(sock: socket.socket) -> int:
    val = 0
    shift = 0
    while True:
        b = recv_exact(sock, 1)[0]
        val |= (b & 0x7F) << shift
        if not (b & 0x80):
            if val & 0x80000000:
                val -= 0x100000000
            return val
        shift += 7


def read_varint_buf(buf: bytes, pos: int):
    val = 0
    shift = 0
    while True:
        b = buf[pos]
        pos += 1
        val |= (b & 0x7F) << shift
        if not (b & 0x80):
            if val & 0x80000000:
                val -= 0x100000000
            return val, pos
        shift += 7


def read_str_buf(buf: bytes, pos: int):
    ln, pos = read_varint_buf(buf, pos)
    return buf[pos:pos + ln].decode("utf-8", "replace"), pos + ln


def build_pvp_chunk_section(cx: int, cz: int, sy: int, demo_blocks: bool = False, lobby_stress: bool = False, pika_hub: bool = False, big_map: bool = False) -> bytearray:
    """Builds 16x16x16 uint16 LE block-state array (id<<4 | meta) for a test BedWars arena."""
    blocks = bytearray(4096 * 2)
    base_x = cx * 16
    base_z = cz * 16
    base_y = sy * 16

    def set_b(lx: int, ly: int, lz: int, bid: int, meta: int = 0):
        idx = ((ly * 16 + lz) * 16 + lx) * 2
        st = (bid << 4) | meta
        blocks[idx] = st & 0xFF
        blocks[idx + 1] = (st >> 8) & 0xFF

    def set_w(wx: int, wy: int, wz: int, bid: int, meta: int = 0):
        if base_x <= wx < base_x + 16 and base_y <= wy < base_y + 16 and base_z <= wz < base_z + 16:
            set_b(wx - base_x, wy - base_y, wz - base_z, bid, meta)

    for lz in range(16):
        wz = base_z + lz
        for lx in range(16):
            wx = base_x + lx
            r2 = wx * wx + wz * wz
            # Central mid island (y=60..63)
            if r2 <= 22 * 22:
                for wy in range(60, 63):
                    if base_y <= wy < base_y + 16:
                        set_b(lx, wy - base_y, lz, 1)  # stone
                if base_y <= 63 < base_y + 16:
                    set_b(lx, 63 - base_y, lz, 24 if r2 < 81 else 2)  # sandstone / grass
                if r2 <= 4:
                    for wy in range(64, 72):
                        if base_y <= wy < base_y + 16:
                            set_b(lx, wy - base_y, lz, 133 if wy == 71 else 155)  # emerald / quartz
                if 12 <= abs(wx) <= 14 and 12 <= abs(wz) <= 14:
                    for wy in range(64, 76):
                        if base_y <= wy < base_y + 16:
                            set_b(lx, wy - base_y, lz, 41 if wy == 75 else 49)  # gold / obsidian
            # Cardinal wool bridges
            if (abs(wz) <= 1 and 20 <= abs(wx) <= 84) or (abs(wx) <= 1 and 20 <= abs(wz) <= 84):
                if base_y <= 63 < base_y + 16:
                    meta = 14 if abs(wx) <= 1 else 11  # red / blue wool
                    set_b(lx, 63 - base_y, lz, 35, meta)
            # 4 team islands at +/- 64
            for (ix, iz, meta) in [(64, 0, 14), (-64, 0, 11), (0, 64, 4), (0, -64, 5)]:
                d2 = (wx - ix) ** 2 + (wz - iz) ** 2
                if d2 <= 9 * 9:
                    for wy in range(61, 63):
                        if base_y <= wy < base_y + 16:
                            set_b(lx, wy - base_y, lz, 1)
                    if base_y <= 63 < base_y + 16:
                        set_b(lx, 63 - base_y, lz, 2)
                    if d2 <= 12:
                        for wy in range(64, 67):
                            if base_y <= wy < base_y + 16:
                                set_b(lx, wy - base_y, lz, 35, meta)
    if demo_blocks:
        # Solid grass garden deck directly in front of spawn (0.5, 65.5, -24.5) looking +Z
        for wz in range(-26, -10):
            for wx in range(-8, 9):
                set_w(wx, 62, wz, 1)
                set_w(wx, 63, wz, 2)
        # Water pool + sand + 3-tall sugar cane
        set_w(-5, 63, -17, 9); set_w(-5, 63, -16, 9); set_w(-4, 63, -17, 12); set_w(-4, 63, -16, 12)
        set_w(-4, 64, -17, 83); set_w(-4, 65, -17, 83); set_w(-4, 66, -17, 83)
        set_w(-4, 64, -16, 83); set_w(-4, 65, -16, 83)
        # Tall grass, fern, double tallgrass, wheat, flowers, carrots
        set_w(-3, 64, -17, 31, 1)
        set_w(-2, 64, -17, 31, 2)
        set_w(-1, 64, -17, 175, 2); set_w(-1, 65, -17, 175, 8)
        set_w(0, 63, -17, 60, 7); set_w(0, 64, -17, 59, 7)
        set_w(1, 63, -17, 60, 7); set_w(1, 64, -17, 141, 7)
        set_w(2, 64, -17, 38, 0)
        set_w(3, 64, -17, 37, 0)
        # Floor torch + wall-mounted torch on oak plank door frame
        set_w(0, 64, -18, 50, 5)
        set_w(-2, 65, -16, 50, 4)
        # Stairs (straight + corner), slab, fences, gate, wall, glass panes
        set_w(-4, 64, -16, 53, 2); set_w(-3, 64, -16, 53, 2); set_w(-3, 64, -15, 53, 0)
        set_w(-2, 64, -14, 67, 2)
        set_w(-1, 64, -14, 44, 0)
        set_w(0, 64, -14, 85, 0); set_w(1, 64, -14, 107, 0); set_w(2, 64, -14, 85, 0)
        set_w(3, 64, -14, 139, 0)
        set_w(-5, 64, -14, 102, 0); set_w(-5, 64, -15, 102, 0)
        # Oak door framed by planks
        set_w(-2, 64, -15, 5, 0); set_w(-2, 65, -15, 5, 0)
        set_w(-1, 64, -15, 64, 3); set_w(-1, 65, -15, 64, 8)
        set_w(0, 64, -15, 5, 0); set_w(0, 65, -15, 5, 0)
        # Chest, bed (moved clearly in view), cactus
        set_w(1, 64, -15, 54, 0)
        set_w(2, 64, -16, 26, 0)
        set_w(3, 63, -15, 12, 0); set_w(3, 64, -15, 81, 0); set_w(3, 65, -15, 81, 0)
        # Stone pillar with ladder (north face) and vine (west face)
        for wy in range(64, 67):
            set_w(4, wy, -15, 4, 0)
            set_w(4, wy, -16, 65, 2)
        set_w(3, 65, -16, 106, 8)
        # Flat + sloped rails
        set_w(5, 64, -18, 66, 0)
        set_w(5, 64, -17, 66, 0)
        set_w(5, 64, -16, 66, 5)
        set_w(5, 64, -15, 1, 0)
        # Invisible barrier (must emit 0 quads!)
        set_w(-6, 65, -17, 166, 0)
        # Carpet + pressure plate + stone button
        set_w(-2, 64, -16, 171, 14)
        set_w(-1, 64, -16, 70, 0)
        set_w(0, 65, -16, 77, 4)
    if GALLERY:
        # Everything new to look at: signs, maps, heads, paintings, ice, glass, water
        for wz in range(-30, -8):
            for wx in range(-10, 11):
                set_w(wx, 62, wz, 1)
                set_w(wx, 63, wz, 2)
        for wx in range(-9, 10):
            for wy in range(64, 72):
                set_w(wx, wy, -12, 5, 1)
        for i, wx in enumerate((-8, -6, -4)):
            set_w(wx, 65, -13, 68, 2)
        set_w(-7, 64, -16, 63, 8)
        set_w(-5, 64, -16, 63, 6)
        for i in range(5):
            set_w(-2 + i, 64, -15, 144, 1)
        set_w(4, 65, -13, 144, 2)
        for wx in range(5, 9):
            for wz in range(-19, -15):
                set_w(wx, 63, wz, 79)
        for wz in range(-19, -15):  # water right next to the ice, and under it
            set_w(9, 63, wz, 9)
            set_w(8, 62, wz, 9)
        for wy in range(64, 69):  # a thin and a thick trunk
            set_w(-9, wy, -18, 17, 0)
            for dx, dz in ((0, 0), (1, 0), (0, 1), (1, 1)):
                set_w(-10 + dx, wy, -15 + dz, 162, 1)
        for i in range(4):
            set_w(5 + i, 64, -14, (20, 95, 95, 79)[i], (0, 14, 3, 0)[i])
            set_w(5 + i, 65, -14, (20, 95, 95, 79)[i], (0, 14, 3, 0)[i])
    if lobby_stress:
        # Realistic bustling 1.8.9 server lobby plaza (non-full blocks, fire, chests, fountain, trees)
        for wz in range(-28, 18):
            for wx in range(-18, 19):
                set_w(wx, 62, wz, 1)
                set_w(wx, 63, wz, 98 if (abs(wx) <= 10 and -18 <= wz <= 8) else 2)
        # Decorative non-full gallery strip right in view from spawn (0.5, 65.5, -24.5) looking +Z
        set_w(-6, 63, -16, 87); set_w(-6, 64, -16, 51, 0)     # fire on netherrack
        set_w(-5, 64, -16, 54, 2)                              # chest facing -Z
        set_w(-4, 64, -16, 130, 2)                             # ender chest
        set_w(-3, 64, -16, 146, 2)                             # trapped chest
        set_w(-2, 64, -16, 145, 0)                             # anvil
        set_w(-1, 64, -16, 118, 3)                             # full cauldron
        set_w(0,  64, -16, 117, 7)                             # brewing stand
        set_w(1,  63, -16, 57); set_w(1, 64, -16, 138, 0)      # beacon
        set_w(2,  64, -16, 116, 0)                             # enchanting table
        set_w(3,  64, -16, 140, 1)                             # flower pot
        set_w(4,  64, -16, 63, 8)                              # sign
        set_w(5,  64, -16, 120, 4)                             # end portal frame + eye
        set_w(6,  64, -16, 144, 1)                             # skull
        set_w(-5, 63, -14, 60, 7); set_w(-5, 64, -14, 59, 7)   # farmland + wheat (dark-top stress!)
        set_w(-4, 64, -14, 44, 0)                              # stone slab
        set_w(-3, 64, -14, 53, 2)                              # oak stair
        set_w(-2, 64, -14, 34, 2)                              # piston head
        set_w(-1, 64, -14, 52, 0)                              # spawner
        set_w(0,  64, -14, 88, 0)                              # soul sand
        set_w(1,  64, -14, 122, 0)                             # dragon egg
        set_w(2,  64, -14, 31, 1)                              # tall grass
        set_w(3,  64, -14, 17, 3); set_w(3, 64, -15, 127, 8)   # jungle log + cocoa
        # Central water fountain
        for fx in range(-3, 4):
            for fz in range(-5, 2):
                edge = abs(fx) == 3 or fz == -5 or fz == 1
                set_w(fx, 64, fz, 44 if edge else 9, 0)
        for fy in range(64, 68):
            set_w(0, fy, -2, 155, 0)
        set_w(0, 68, -2, 8, 0)
        # Flanking oak trees
        for tx, tz in [(-12, -12), (12, -12), (-12, 6), (12, 6)]:
            for ty in range(64, 69):
                set_w(tx, ty, tz, 17, 0)
            for lx in range(tx - 2, tx + 3):
                for lz in range(tz - 2, tz + 3):
                    for ly in (67, 68, 69):
                        if ly == 69 and abs(lx - tx) + abs(lz - tz) > 2:
                            continue
                        if not (lx == tx and lz == tz and ly < 69):
                            set_w(lx, ly, lz, 18, 0)
    if big_map:
        # Massive 23x23-chunk ornate cathedral & perimeter fortress hub (120k-250k+ quads, 250+ visible sections)
        # Heavy real-world mix of slabs, stairs, fences, cobble walls, stained glass, water canals, giant leaf trees
        if -96 <= base_x <= 80 and -96 <= base_z <= 80:
            for lz in range(16):
                wz = base_z + lz
                az = abs(wz)
                for lx in range(16):
                    wx = base_x + lx
                    ax = abs(wx)
                    if ax > 88 or az > 88:
                        continue
                    # Deep stone foundation + landscaped plaza/meadow ground (y=60..63)
                    if base_y <= 60 < base_y + 16:
                        set_b(lx, 60 - base_y, lz, 1, 0)
                    if base_y <= 61 < base_y + 16:
                        set_b(lx, 61 - base_y, lz, 1 if (ax <= 66 and az <= 66) else 3, 0)
                    if base_y <= 62 < base_y + 16:
                        in_canal = ((ax in (8, 9, 10) and 28 <= az <= 60) or (az in (8, 9, 10) and 28 <= ax <= 60))
                        set_b(lx, 62 - base_y, lz, 12 if in_canal else (98 if (ax <= 34 and az <= 34) else 3), 0)
                    if base_y <= 63 < base_y + 16:
                        in_canal = ((ax in (8, 9, 10) and 28 <= az <= 60) or (az in (8, 9, 10) and 28 <= ax <= 60))
                        if in_canal:
                            set_b(lx, 63 - base_y, lz, 9, 0)
                        elif ax <= 34 and az <= 34:
                            pat = ((wx + wz) & 3) == 0
                            set_b(lx, 63 - base_y, lz, 155 if pat else 98, 2 if ((wx ^ wz) & 3) == 1 else 0)
                        elif ax <= 7 or az <= 7:
                            set_b(lx, 63 - base_y, lz, 98, 0)
                        elif ax in (11, 12) and 28 <= az <= 60 or az in (11, 12) and 28 <= ax <= 60:
                            set_b(lx, 63 - base_y, lz, 44, 8)  # top stone slab canal bank
                        else:
                            set_b(lx, 63 - base_y, lz, 2, 0)
                            if (wx * 7 + wz * 13) % 17 == 0 and ax < 62 and az < 62:
                                set_w(wx, 64, wz, 31, 1)
                    # Canal bank walls, fences & slab footbridges
                    if (ax == 11 and 28 <= az <= 60 and (az % 4 != 0)) or (az == 11 and 28 <= ax <= 60 and (ax % 4 != 0)):
                        if az in (40, 41, 42) or ax in (40, 41, 42):
                            pass
                        else:
                            set_w(wx, 64, wz, 139 if ((wx + wz) & 1) == 0 else 85, 0)
                    if (ax in (8, 9, 10, 11) and az in (40, 41, 42)) or (az in (8, 9, 10, 11) and ax in (40, 41, 42)):
                        set_w(wx, 64, wz, 44, 0)
                    # Central multi-story ornate cathedral (|wx|<=26, |wz|<=26, y=64..102)
                    if ax <= 26 and az <= 26:
                        on_wall = (ax == 26 or az == 26)
                        on_inner = (ax == 16 and az <= 16) or (az == 16 and ax <= 16)
                        on_rib = (ax % 6 == 0) or (az % 6 == 0)
                        gate = (ax <= 5 or az <= 5)
                        if on_wall:
                            for wy in range(64, 84):
                                if gate and wy <= 73:
                                    continue
                                if wy in (68, 69, 70, 71, 76, 77, 78, 79) and ((wx + wz) % 6 in (2, 3)):
                                    set_w(wx, wy, wz, 95, (wx + wz + wy) & 15)
                                elif wy == 83:
                                    set_w(wx, wy, wz, 44, 0)
                                else:
                                    set_w(wx, wy, wz, 155 if on_rib else 98, 0)
                        if on_inner:
                            for wy in range(64, 92):
                                if gate and wy <= 75:
                                    continue
                                if wy in (78, 79, 80, 81, 84, 85, 86) and ((wx + wz) % 4 in (1, 2)):
                                    set_w(wx, wy, wz, 160, (wx + wz) & 15)
                                else:
                                    set_w(wx, wy, wz, 155 if on_rib else 98, 0)
                        # Upper slab balconies + fence railings at y=74 and y=82
                        if (17 <= ax <= 25 and 17 <= az <= 25) or (17 <= ax <= 25 and az in (17, 25)) or (17 <= az <= 25 and ax in (17, 25)):
                            if not (ax <= 5 or az <= 5):
                                if 21 <= ax <= 25 or 21 <= az <= 25:
                                    set_w(wx, 74, wz, 44, 8)
                                    if ax == 21 or az == 21:
                                        set_w(wx, 75, wz, 85, 0)
                        # Stepped stair cathedral roof (y=84..93 over outer nave, y=92..100 over inner choir)
                        outer_d = max(ax, az)
                        if 17 <= outer_d <= 27:
                            ry = 83 + (27 - outer_d)
                            if 64 <= ry <= 102:
                                set_w(wx, ry, wz, 67 if (outer_d & 1) else 53, 2 if wz < 0 else 3)
                        if outer_d <= 16:
                            ry = 92 + (16 - outer_d) // 2
                            set_w(wx, ry, wz, 98 if (outer_d & 1) else 44, 0)
                            if outer_d == 0:
                                set_w(wx, ry + 1, wz, 89, 0)
                                set_w(wx, ry + 2, wz, 139, 0)
                        # Twin cathedral bell towers at (-16,-16) & (16,-16) + apse spires at (±16,16)
                        for tx, tz in ((-18, -18), (18, -18), (-18, 18), (18, 18)):
                            dx_t, dz_t = abs(wx - tx), abs(wz - tz)
                            if dx_t <= 3 and dz_t <= 3:
                                shell = (dx_t == 3 or dz_t == 3)
                                for wy in range(64, 102):
                                    if shell:
                                        if wy in (86, 87, 94, 95) and (dx_t == 0 or dz_t == 0):
                                            set_w(wx, wy, wz, 160, 11)
                                        elif wy == 101 and ((dx_t + dz_t) & 1):
                                            set_w(wx, wy, wz, 139, 0)
                                        else:
                                            set_w(wx, wy, wz, 155 if (dx_t == 3 and dz_t == 3) else 98, 0)
                                if dx_t <= 1 and dz_t <= 1:
                                    set_w(wx, 100, wz, 44, 8)
                                    if dx_t == 0 and dz_t == 0:
                                        set_w(wx, 101, wz, 89, 0)
                                        set_w(wx, 102, wz, 139, 0)
                        # Interior cathedral stair pews & glowstone chandeliers
                        if 6 <= az <= 14 and 3 <= ax <= 13 and (az % 2 == 0):
                            set_w(wx, 64, wz, 53, 2)
                        if ax in (0, 8) and az in (0, 8):
                            set_w(wx, 82, wz, 85, 0)
                            set_w(wx, 81, wz, 89, 0)
                    # Grand entrance staircases along the 4 avenues (|wx|<=5, 27<=|wz|<=31)
                    if ax <= 4 and 27 <= az <= 30:
                        set_w(wx, 64 + (30 - az), wz, 67, 2 if wz < 0 else 3)
                    # Perimeter fortress curtain wall at |wx|==64 or |wz|==64 with crenellations & arches
                    if (ax == 64 and az <= 64) or (az == 64 and ax <= 64):
                        gate = (ax <= 5 or az <= 5)
                        for wy in range(64, 79):
                            if gate and wy <= 72:
                                continue
                            if wy == 78:
                                set_w(wx, wy, wz, 44 if ((wx + wz) & 1) == 0 else 139, 0)
                            elif wy in (70, 71, 72) and ((wx + wz) % 6 in (2, 3)):
                                set_w(wx, wy, wz, 95, 11)
                            else:
                                set_w(wx, wy, wz, 98, 0)
                    if (ax == 63 and az <= 63) or (az == 63 and ax <= 63):
                        if not (ax <= 5 or az <= 5):
                            set_w(wx, 75, wz, 44, 8)
                            if ((wx + wz) % 8) == 0:
                                set_w(wx, 76, wz, 50, 5)
                    # 4 fortress corner bastions + elevated skybridges connecting to cathedral
                    for bx, bz in ((-64, -64), (64, -64), (-64, 64), (64, 64)):
                        dx_b, dz_b = abs(wx - bx), abs(wz - bz)
                        if dx_b <= 5 and dz_b <= 5:
                            shell = (dx_b == 5 or dz_b == 5)
                            for wy in range(64, 86):
                                if shell:
                                    if wy in (72, 73, 80, 81) and (dx_b == 0 or dz_b == 0):
                                        set_w(wx, wy, wz, 160, 4)
                                    elif wy == 85:
                                        set_w(wx, wy, wz, 139 if ((dx_b + dz_b) & 1) else 44, 0)
                                    else:
                                        set_w(wx, wy, wz, 155 if (dx_b == 5 and dz_b == 5) else 98, 0)
                            if dx_b <= 2 and dz_b <= 2:
                                set_w(wx, 85, wz, 89 if (dx_b == 0 and dz_b == 0) else 44, 0)
                    # Elevated stone-slab & fence skybridges linking outer wall (64) to cathedral (26)
                    if (ax <= 2 and 27 <= az <= 62) or (az <= 2 and 27 <= ax <= 62):
                        set_w(wx, 75, wz, 44, 8)
                        if ax == 2 or az == 2:
                            set_w(wx, 76, wz, 139 if ((wx + wz) & 1) == 0 else 85, 0)
                            if ((wx + wz) % 6) == 0:
                                set_w(wx, 77, wz, 50, 5)
            # 24 giant custom 2x2-trunk trees with dense layered leaf canopies!
            tree_coords = [
                (-48, -48), (-36, -48), (36, -48), (48, -48),
                (-48, -32), (48, -32), (-48, 32), (48, 32),
                (-48, 48), (-36, 48), (36, 48), (48, 48),
                (-36, -24), (36, -24), (-36, 24), (36, 24),
                (-24, -42), (24, -42), (-24, 42), (24, 42),
                (-54, -18), (54, -18), (-54, 18), (54, 18),
            ]
            for tx, tz in tree_coords:
                if abs(tx - (base_x + 8)) > 14 or abs(tz - (base_z + 8)) > 14:
                    continue
                for ty in range(64, 76):
                    for ox in (0, 1):
                        for oz in (0, 1):
                            set_w(tx + ox, ty, tz + oz, 17, 0)
                for ly in range(72, 81):
                    rad = 4 if ly in (73, 74, 75, 76) else (3 if ly in (72, 77, 78) else 2)
                    for lx in range(tx - rad, tx + rad + 2):
                        for lz in range(tz - rad, tz + rad + 2):
                            d2 = (lx - (tx + 0.5)) ** 2 + (lz - (tz + 0.5)) ** 2
                            if d2 <= (rad + 0.35) ** 2 and not (ly < 76 and lx in (tx, tx + 1) and lz in (tz, tz + 1)):
                                set_w(lx, ly, lz, 18, 0)
            # Sugar cane rows along the north canal banks (y=64..66)
            for scz in range(-50, -30, 3):
                for scx in (-11, 11):
                    for sy_off in (0, 1, 2):
                        set_w(scx, 64 + sy_off, scz, 83, 0)
            # Market stalls near spawn plaza (wool + fences + chests + lanterns)
            for mx in (-16, 16):
                for mz in (-46, -38):
                    set_w(mx, 64, mz, 54, 2)
                    set_w(mx - 2, 64, mz, 85, 0); set_w(mx - 2, 65, mz, 85, 0)
                    set_w(mx + 2, 64, mz, 85, 0); set_w(mx + 2, 65, mz, 85, 0)
                    for rx in range(mx - 2, mx + 3):
                        set_w(rx, 66, mz, 35, 14 if (rx & 1) else 0)
                    set_w(mx, 67, mz, 50, 5)
    if pika_hub:
        # Dense 17x17 Pika-Network-style multi-level hub:
        # - Solid ground + ornate castle walls/arches/towers/stained-glass skylights/banners/chests/trees
        # - Floating walkways at y=40..48 (explicitly tests block undersides at y<=48!) & y=68..72
        # - Rushing waterfall into central plaza lake + bridges + fences + stairs + slabs
        if -60 <= base_x <= 60 and -60 <= base_z <= 60:
            for lz in range(16):
                wz = base_z + lz
                for lx in range(16):
                    wx = base_x + lx
                    ax, az = abs(wx), abs(wz)
                    if ax <= 56 and az <= 56:
                        if base_y <= 61 < base_y + 16:
                            set_b(lx, 61 - base_y, lz, 1, 0)
                        if base_y <= 62 < base_y + 16:
                            set_b(lx, 62 - base_y, lz, 98 if (ax <= 24 and az <= 24) else 3, 0)
                        if base_y <= 63 < base_y + 16:
                            if ax <= 24 and az <= 24:
                                pat = ((wx + wz) & 3) == 0
                                set_b(lx, 63 - base_y, lz, 155 if pat else 98, 0)
                            elif (ax <= 4 or az <= 4):
                                set_b(lx, 63 - base_y, lz, 98, 2 if ((wx ^ wz) & 1) else 0)
                            else:
                                set_b(lx, 63 - base_y, lz, 2, 0)
                                if (wx * 7 + wz * 13) % 19 == 0:
                                    set_w(wx, 64, wz, 31, 1)
                        # Ornate outer castle curtain wall with crenellations & stained glass arches
                        if (ax == 26 and az <= 26) or (az == 26 and ax <= 26):
                            opening = (ax <= 4 or az <= 4)
                            for wy in range(64, 78):
                                if opening and wy <= 71:
                                    continue
                                if (wy in (67, 68, 69, 70)) and ((wx + wz) % 6 in (2, 3)):
                                    set_w(wx, wy, wz, 95, (wx + wz) & 15)
                                else:
                                    set_w(wx, wy, wz, 98 if wy < 76 else 44, 0)
                        # 4 corner towers with quartz ribs & lanterns
                        for tx, tz in ((-26, -26), (26, -26), (-26, 26), (26, 26)):
                            if abs(wx - tx) <= 3 and abs(wz - tz) <= 3:
                                shell = (abs(wx - tx) == 3 or abs(wz - tz) == 3)
                                for wy in range(64, 86):
                                    if shell:
                                        if wy in (69, 70, 77, 78) and (abs(wx - tx) == 0 or abs(wz - tz) == 0):
                                            set_w(wx, wy, wz, 160, 3)
                                        else:
                                            set_w(wx, wy, wz, 155 if (abs(wx - tx) == 3 and abs(wz - tz) == 3) else 98, 0)
                                if abs(wx - tx) <= 1 and abs(wz - tz) <= 1:
                                    set_w(wx, 86, wz, 89, 0)
                        # Central sunken lake & rushing waterfall from tower bridge
                        if ax <= 7 and 2 <= az <= 9 and wz > 0:
                            set_w(wx, 62, wz, 12, 0)
                            set_w(wx, 63, wz, 9, 0)
                        if ax == 0 and wz == 10:
                            for wy in range(64, 75):
                                set_w(wx, wy, wz, 98, 0)
                        if ax == 0 and wz == 9:
                            for wy in range(64, 74):
                                set_w(wx, wy, wz, 8, 0)
                        # Floating skywalk bridges at y=42 & y=46 (CRITICAL underside test at y<=48!)
                        if (abs(wz + 12) <= 2 and ax <= 18) or (abs(wx) <= 2 and -24 <= wz <= 10):
                            set_w(wx, 42, wz, 5, 0)
                            if abs(wz + 12) == 2 or abs(wx) == 2:
                                set_w(wx, 43, wz, 85, 0)
                        if -6 <= wx <= 6 and -20 <= wz <= -10:
                            set_w(wx, 46, wz, 98, 0)
                            if (wx in (-6, 6) or wz in (-20, -10)) and ((wx + wz) & 1) == 0:
                                set_w(wx, 47, wz, 139, 0)
                        # Upper lobby balcony ring at y=69 with slabs/stairs/torches/chests/banners
                        if 14 <= ax <= 17 and az <= 17 or 14 <= az <= 17 and ax <= 17:
                            if not (ax <= 3 or az <= 3):
                                set_w(wx, 69, wz, 44, 8)
                                if ax == 14 or az == 14:
                                    set_w(wx, 70, wz, 85, 0)
                                    if ((wx + wz) % 7) == 0:
                                        set_w(wx, 71, wz, 50, 5)
            # Scattered oak/spruce trees on outer lawn ring
            for tx in (-42, -34, 34, 42):
                for tz in (-42, -16, 16, 42):
                    for ty in range(64, 70):
                        set_w(tx, ty, tz, 17, 0)
                    for lx in range(tx - 2, tx + 3):
                        for lz in range(tz - 2, tz + 3):
                            for ly in (68, 69, 70, 71):
                                if ly == 71 and abs(lx - tx) + abs(lz - tz) > 2:
                                    continue
                                if not (lx == tx and lz == tz and ly < 70):
                                    set_w(lx, ly, lz, 18, 0)
            # Banners & chests near spawn plaza
            for bx in (-8, -4, 4, 8):
                set_w(bx, 64, -10, 54, 2)
                set_w(bx, 64, -8, 176, 8)
                set_w(bx, 65, -8, 50, 5)
    return blocks


def lobby_column(cx: int, cz: int) -> dict:
    """Dense decorated hub: rolling patterned ground, houses, pillars and trees. Returns {section_y: 8192 bytes}."""
    secs = {}

    def put(lx, wy, lz, bid, meta=0):
        sec = secs.setdefault(wy >> 4, bytearray(8192))
        struct.pack_into("<H", sec, (((wy & 15) << 8) | (lz << 4) | lx) * 2, (bid << 4) | meta)

    for lz in range(16):
        for lx in range(16):
            wx, wz = cx * 16 + lx, cz * 16 + lz
            h = 62 + int(2.2 * math.sin(wx * 0.11) + 2.2 * math.cos(wz * 0.13))
            if abs(wx) < 10 and abs(wz) < 10:
                h = 62
            for wy in range(48, h):
                put(lx, wy, lz, 1 if wy < h - 3 else 3)
            n = (wx * 73856093 ^ wz * 19349663) & 0xFFFF
            put(lx, h, lz, *((98, 0) if (wx % 12 < 3 or wz % 12 < 3) else (2, 0) if n % 5 else (159, n % 16)))
            bx, bz = wx % 24, wz % 24
            if (wx // 24 + wz // 24) % 2 and 6 <= bx <= 17 and 6 <= bz <= 17 and not (abs(wx) < 14 and abs(wz) < 14):
                wall = bx in (6, 17) or bz in (6, 17)
                for wy in range(h + 1, 78):
                    if wall:
                        glass = (wy % 5 in (2, 3)) and ((bx + bz) % 4 in (1, 2))
                        put(lx, wy, lz, *((20, 0) if glass else (35, (wx // 24 * 5 + wz // 24 * 3) % 16) if (wy + bx + bz) % 7 else (155, 0)))
                put(lx, 78 + min(bx - 6, 17 - bx, 3), lz, 45)
            elif n % 97 == 0 and not (abs(wx) < 12 and abs(wz) < 12):
                for wy in range(h + 1, h + 6):
                    put(lx, wy, lz, 17)
                for dy in range(3):
                    put(lx, h + 6 + dy, lz, 18)
            elif n % 23 == 1:
                put(lx, h + 1, lz, 31, 1)
    return {k: bytes(v) for k, v in secs.items()}


def build_lobby_payloads(radius: int) -> list:
    """S26 payloads of a few rows each, so no packet exceeds the protocol limit."""
    out = []
    for cz in range(-radius, radius + 1):
        cols, data = [], bytearray()
        for cx in range(-radius, radius + 1):
            secs = lobby_column(cx, cz)
            mask = 0
            for sy in sorted(secs):
                mask |= 1 << sy
                data.extend(secs[sy])
            data.extend(b"\xFF" * (len(secs) * 4096))
            data.extend(b"\x01" * 256)
            cols.append((cx, cz, mask))
        head = bytearray(b"\x01" + pack_varint(len(cols)))
        for c in cols:
            head.extend(struct.pack(">iiH", *c))
        out.append(bytes(head) + bytes(data))
    return out


def compute_real_lighting(blocks: bytearray):
    """Computes realistic MC 1.8.9 nibbles: sky=0/block=0 inside solid/slab/stair/farmland/chest blocks."""
    blk_light = bytearray(2048)
    sky_light = bytearray(2048)

    def get_bid(lx: int, ly: int, lz: int) -> int:
        idx = ((ly * 16 + lz) * 16 + lx) * 2
        return (blocks[idx] | (blocks[idx + 1] << 8)) >> 4

    def set_nibble(buf: bytearray, lx: int, ly: int, lz: int, val: int):
        idx = (ly * 16 + lz) * 16 + lx
        b = idx >> 1
        if idx & 1:
            buf[b] = (buf[b] & 0x0F) | ((val & 0x0F) << 4)
        else:
            buf[b] = (buf[b] & 0xF0) | (val & 0x0F)

    for ly in range(16):
        for lz in range(16):
            for lx in range(16):
                bid = get_bid(lx, ly, lz)
                if bid in (50, 51, 89, 138, 130):
                    set_nibble(blk_light, lx, ly, lz, 14)
                    set_nibble(sky_light, lx, ly, lz, 15)
                elif bid == 0 or bid in (8, 9, 18, 31, 37, 38, 59, 63, 66, 83, 106, 111, 127, 140, 144, 175):
                    set_nibble(sky_light, lx, ly, lz, 15)
                else:
                    # Realistic server storage: 0 light INSIDE slabs/stairs/farmland/chests/solid blocks!
                    set_nibble(sky_light, lx, ly, lz, 0)
                    set_nibble(blk_light, lx, ly, lz, 0)
    return blk_light, sky_light


_BULK_CACHE: dict[tuple[int, bool, bool, bool, bool], list[bytes]] = {}


def build_map_chunk_bulk_batches(radius: int, demo_blocks: bool = False, lobby_stress: bool = False, pika_hub: bool = False, big_map: bool = False) -> list[bytes]:
    cache_key = (radius, demo_blocks, lobby_stress, pika_hub, big_map)
    cached = _BULK_CACHE.get(cache_key)
    if cached is not None:
        return cached
    sec_ys = (2, 3, 4, 5, 6) if big_map else ((2, 3, 4, 5) if pika_hub else (3, 4))
    real_lit = (lobby_stress or pika_hub or big_map)
    max_raw = 1_500_000  # stay safely under MC 1.8.9's 2 MiB per-packet compressed data_len cap
    batches: list[bytes] = []
    cols = []
    data_buf = bytearray()

    def flush():
        if not cols:
            return
        out = bytearray()
        out.append(1)  # skyLightSent = true
        out.extend(pack_varint(len(cols)))
        for cx_i, cz_i, bm_i in cols:
            out.extend(struct.pack(">iiH", cx_i, cz_i, bm_i))
        out.extend(data_buf)
        batches.append(bytes(out))
        cols.clear()
        data_buf.clear()

    for cz in range(-radius, radius + 1):
        for cx in range(-radius, radius + 1):
            bitmask = 0
            col_blocks = bytearray()
            col_blk_l = bytearray()
            col_sky_l = bytearray()
            for bit in sec_ys:
                sec = build_pvp_chunk_section(cx, cz, bit, demo_blocks, lobby_stress, pika_hub, big_map)
                non_empty = any(sec)
                if non_empty or (bit == 3 and bitmask == 0):
                    bitmask |= (1 << bit)
                    col_blocks.extend(sec)
                    if real_lit and non_empty:
                        bl, sl = compute_real_lighting(sec)
                        col_blk_l.extend(bl)
                        col_sky_l.extend(sl)
                    else:
                        col_blk_l.extend(b"\x00" * 2048 if real_lit else b"\xFF" * 2048)
                        col_sky_l.extend(b"\xFF" * 2048)
            col_len = len(col_blocks) + len(col_blk_l) + len(col_sky_l) + 256
            if cols and len(data_buf) + col_len + (len(cols) + 1) * 10 > max_raw:
                flush()
            cols.append((cx, cz, bitmask))
            data_buf.extend(col_blocks)
            data_buf.extend(col_blk_l)
            data_buf.extend(col_sky_l)
            data_buf.extend(b"\x01" * 256)              # biomes

    flush()
    _BULK_CACHE[cache_key] = batches
    return batches


def build_map_chunk_bulk_payload(radius: int, demo_blocks: bool = False, lobby_stress: bool = False, pika_hub: bool = False, big_map: bool = False) -> bytes:
    return build_map_chunk_bulk_batches(radius, demo_blocks, lobby_stress, pika_hub, big_map)[0]


REAL_SKINS: list[str] = []


GALLERY = False
POSES = bool(__import__('os').environ.get('MOCK_POSES'))    # a row of players, one in every situation
STATUS = bool(__import__('os').environ.get('MOCK_STATUS'))  # hunger and potion effects
LOGIN = bool(__import__('os').environ.get('MOCK_LOGIN'))    # asks for /register, then for /login
BURN = bool(__import__('os').environ.get('MOCK_BURN'))
BUILDS = bool(__import__('os').environ.get('MOCK_BUILDS'))  # glass, panes, trunks and steps of earth to look at
PARTICLES = bool(__import__('os').environ.get('MOCK_PARTICLES'))  # every particle there is, in rows
HEALTH = bool(__import__('os').environ.get('MOCK_HEALTH'))  # the row of players shows every kind of health
PZ = float(__import__('os').environ.get('MOCK_PZ', '-3.5'))
BARE = bool(__import__('os').environ.get('MOCK_BARE'))  # lobby players without armor, close together
SCREEN = __import__('os').environ.get('MOCK_SCREEN', '')  # gallery: shop, death or title after two seconds
HIT_EVERY = int(__import__('os').environ.get('MOCK_HIT_EVERY', '40'))  # ticks between hits in the gallery
CAPES: list = []


def skin_uuid(n: int) -> bytes:
    return b"\x00" * 12 + struct.pack(">I", n)


class ClientSession:
    def __init__(self, conn: socket.socket, radius: int, demo_blocks: bool = False,
                 lobby_stress: bool = False, hold_slot: int = -1, pika_hub: bool = False,
                 big_map: bool = False, lobby_players: int = -1, lobby_chunks=None):
        self.conn = conn
        self.lobby_players = lobby_players
        self.lobby_chunks = lobby_chunks
        self.radius = radius
        self.demo_blocks = demo_blocks
        self.lobby_stress = lobby_stress
        self.pika_hub = pika_hub
        self.big_map = big_map
        self.hold_slot = hold_slot
        self.thr = -1
        self.tx_lock = threading.Lock()
        self.alive = True
        self.stats = {
            "keepalives": 0, "tx": 0, "flying": 0, "pos_moves": 0,
            "entity_actions": [], "last_pos": None, "chats": [], "brand": "",
            "held_changes": [], "uses": 0, "menu_clicks": [], "closes": [], "digs": [],
            "combat_seq": [],
        }

    def send_packet(self, pid: int, payload: bytes):
        inner = pack_varint(pid) + payload
        if self.thr < 0:
            pkt = pack_varint(len(inner)) + inner
        elif len(inner) < self.thr:
            body = pack_varint(0) + inner
            pkt = pack_varint(len(body)) + body
        else:
            comp = zlib.compress(inner, 1)
            body = pack_varint(len(inner)) + comp
            pkt = pack_varint(len(body)) + body
        with self.tx_lock:
            self.conn.sendall(pkt)

    def read_packet(self):
        plen = read_varint(self.conn)
        raw = recv_exact(self.conn, plen)
        if self.thr < 0:
            pid, pos = read_varint_buf(raw, 0)
            return pid, raw[pos:]
        dlen, pos = read_varint_buf(raw, 0)
        if dlen == 0:
            pid, pos2 = read_varint_buf(raw, pos)
            return pid, raw[pos2:]
        decomp = zlib.decompress(raw[pos:])
        pid, pos2 = read_varint_buf(decomp, 0)
        return pid, decomp[pos2:]

    def send_chat(self, text: str):
        js = json.dumps({"text": text})
        self.send_packet(0x02, pack_str(js) + b"\x00")

    def spawn_gallery(self):
        import base64
        import math
        import random
        F = lambda v: int(round(v * 32))
        js = lambda s: pack_str(json.dumps({"text": s}))
        for (x, y, z), lines in {(-8, 65, -13): ("§lBed Wars", "[Join]", "§28/16", "Solo"), (-6, 65, -13): ("Welcome", "§4to the", "§1gallery", "abcdefghijklmno"),
                                 (-4, 65, -13): ("", "§6§lGOLD", "", "shop"), (-7, 64, -16): ("standing", "sign", "two", "three"), (-5, 64, -16): ("turned", "a bit", "", "x")}.items():
            self.send_packet(0x33, pack_pos(x, y, z) + b"".join(js(l) for l in lines))
        # Map pictures, two frames side by side
        for m in range(2):
            px = bytes((((x // 16 + y // 16 + m) % 34 + 1) * 4 + 2) if (x - 64) ** 2 + (y - 64) ** 2 > 1600 else 30 * 4 + (x // 8) % 3 for y in range(128) for x in range(128))
            self.send_packet(0x34, pack_varint(m) + b"\x00" + pack_varint(0) + bytes([128, 128, 0, 0]) + pack_varint(len(px)) + px)
            eid = 820 + m
            self.send_packet(0x0E, pack_varint(eid) + struct.pack(">biiibb", 71, F(-2 + m), F(66), F(-13), 0, -128) + struct.pack(">ihhh", 2, 0, 0, 0))
            self.send_packet(0x1C, pack_varint(eid) + bytes([(5 << 5) | 8]) + pack_slot(358, 1, m) + b"\x7f")
        # A wall of 6x3 frames that makes one picture: rings with a diagonal line through them
        for m in range(18):
            col, row = m % 6, m // 6
            px = bytearray()
            for y in range(128):
                for x in range(128):
                    gx, gy = col * 128 + x - 384, row * 128 + y - 192
                    r = int(math.hypot(gx, gy))
                    px.append(18 * 4 + 2 if abs(gx - gy) < 5 else ((r // 24) % 12 + 13) * 4 + (r // 8) % 3)
            self.send_packet(0x34, pack_varint(100 + m) + b"\x00" + pack_varint(0) + bytes([128, 128, 0, 0]) + pack_varint(len(px)) + bytes(px))
            self.send_packet(0x0E, pack_varint(850 + m) + struct.pack(">biiibb", 71, F(5 - col), F(70 - row), F(-13), 0, -128) + struct.pack(">ihhh", 2, 0, 0, 0))
            self.send_packet(0x1C, pack_varint(850 + m) + bytes([(5 << 5) | 8]) + pack_slot(358, 1, 100 + m) + b"\x7f")
        self.send_packet(0x10, pack_varint(830) + pack_str("Pigscene") + pack_pos(7, 66, -13) + b"\x02")
        self.send_packet(0x10, pack_varint(831) + pack_str("Kebab") + pack_pos(1, 66, -13) + b"\x02")
        self.send_packet(0x10, pack_varint(832) + pack_str("Wanderer") + pack_pos(3, 66, -13) + b"\x02")
        for i in range(5):
            nbt = b"\x0a\x00\x00" + b"\x08" + _nbt_str("id") + _nbt_str("Skull") + b"\x01" + _nbt_str("SkullType") + bytes([i]) + b"\x01" + _nbt_str("Rot") + bytes([0]) + b"\x00"
            self.send_packet(0x35, pack_pos(-2 + i, 64, -15) + b"\x04" + nbt)
        for i, iid in enumerate([276, 264, 322, 35, 5, 368, 261, 46, 310, 266, 345, 397]):
            eid = 700 + i
            self.send_packet(0x0E, pack_varint(eid) + struct.pack(">biiibb", 2, F(-5.5 + i), F(64.6), F(-18.5), 0, 0) + struct.pack(">i", 0))
            self.send_packet(0x1C, pack_varint(eid) + bytes([(5 << 5) | 10]) + pack_slot(iid, 20 if iid in (35, 5, 264) else 1, 0) + b"\x7f")
        for i in range(6):
            self.send_packet(0x11, pack_varint(760 + i) + struct.pack(">iiih", F(-3 + i * 0.6), F(64.1), F(-20.5), (1, 5, 20, 80, 400, 2500)[i]))
        self.send_packet(0x0F, pack_varint(840) + struct.pack(">Biiibbbhhh", 100, F(-3.6), F(64), F(-19.0), 30, 0, 64, 0, 0, 0) + bytes([19, 0, (2 << 5) | 20]) + struct.pack(">i", 3) + b"\x7f")
        self.send_packet(0x0F, pack_varint(841) + struct.pack(">Biiibbbhhh", 100, F(4.2), F(64), F(-18.6), 100, 0, 64, 0, 0, 0) + bytes([19, 4, (2 << 5) | 20]) + struct.pack(">i", 0) + b"\x7f")
        # Players that run, jump, strafe and stand, with capes if asked for
        n = 6
        pl = bytearray(pack_varint(0) + pack_varint(n))
        for i in range(n):
            tex = {}
            if REAL_SKINS:
                tex["SKIN"] = {"url": "http://textures.minecraft.net/texture/" + REAL_SKINS[i % len(REAL_SKINS)]}
            if CAPES:
                tex["CAPE"] = {"url": "http://textures.minecraft.net/texture/" + CAPES[i % len(CAPES)]}
            val = base64.b64encode(json.dumps({"textures": tex}).encode()).decode()
            pl += skin_uuid(200 + i) + pack_str(f"Runner{i}") + pack_varint(1) + pack_str("textures") + pack_str(val) + b"\x00" + pack_varint(0) + pack_varint(20) + b"\x00"
        self.send_packet(0x38, bytes(pl))
        for i in range(n):
            self.send_packet(0x0C, pack_varint(500 + i) + skin_uuid(200 + i) + struct.pack(">iiibb", F(0), F(64), F(-21), 0, 0) + struct.pack(">h", (276, 0, 261, 276, 0, 322)[i]) + b"\x7f")
        self.send_packet(0x05, pack_pos(200, 64, -24))

        def animate():
            t = 0
            while self.alive:
                time.sleep(0.05)
                t += 1
                try:
                    for i in range(n):
                        flags = 0
                        if i < 3:  # sprinting back and forth in front of the camera, the second one jumping
                            span, speed = 12.0, 0.28
                            d = (t * speed + i * 6.0) % (2 * span)
                            fwd = d < span
                            x = -6.0 + (d if fwd else 2 * span - d)
                            z = -17.6 - i * 1.0
                            yaw = -90 if fwd else 90
                            jump = (t + i * 5) % 12
                            y = 64 + (max(0.0, 0.42 * jump - 0.04 * jump * jump) if i == 1 else 0.0)
                            flags = 8 | (1 if i == 2 else 0)
                        elif i == 3:  # walking circles
                            a = t * 0.05
                            x, z, y, yaw = 5 + math.cos(a) * 1.5, -19.5 + math.sin(a) * 1.5, 64, math.degrees(a)
                        elif i == 4:
                            x, z, y, yaw, flags = 3.4, -20.6, 64, 200, 2
                        else:
                            x, z, y, yaw = -2.6, -21.0, 64, 20 + 15 * math.sin(t * 0.05)
                        yb = int(yaw % 360 * 256 / 360) & 255
                        yb -= 256 if yb > 127 else 0
                        self.send_packet(0x18, pack_varint(500 + i) + struct.pack(">iiibb?", F(x), F(y), F(z), yb, 0, y == 64))
                        self.send_packet(0x19, pack_varint(500 + i) + struct.pack(">b", yb))
                        if t == 5:
                            self.send_packet(0x1C, pack_varint(500 + i) + bytes([0, flags, (3 << 5) | 6]) + struct.pack(">f", (20, 13.5, 6, 1, 18, 10)[i]) + b"\x7f")
                        if t == 6 and i == 0 and BURN:
                            self.send_packet(0x1C, pack_varint(1) + bytes([0, 1, 0x7f]))
                        if t % 30 == i * 4:
                            self.send_packet(0x0B, pack_varint(500 + i) + b"\x00")
                    if t % 20 == 0:
                        self.send_packet(0x2A, struct.pack(">i?fffffffi", 34, False, -1.6, 66, -22, 0.4, 0.3, 0.4, 0.0, 4))
                        self.send_packet(0x2A, struct.pack(">i?fffffffi", 26, False, 6.5, 65, -20, 0.3, 0.3, 0.3, 0.02, 12))
                        self.send_packet(0x2A, struct.pack(">i?fffffffi", 9, False, 0, 65, -22, 0.3, 0.3, 0.3, 0.3, 12))
                        self.send_packet(0x2A, struct.pack(">i?fffffffi", 37, False, -3, 64.5, -21, 0.2, 0.2, 0.2, 0.1, 20) + pack_varint(35 + (14 << 12)))
                    if t % 60 == 10:
                        self.send_packet(0x2C, pack_varint(900 + t) + b"\x01" + struct.pack(">iii", F(-14), F(64), F(4)))
                        self.send_packet(0x25, pack_varint(500) + pack_pos(3, 63, -17) + bytes([6]))
                    if t == 10:
                        for cx, state in ((-2, 54 << 4 | 2), (-1, 54 << 4 | 2), (1, 130 << 4 | 2), (3, 146 << 4 | 4)):
                            self.send_packet(0x23, pack_pos(cx, 64, -22) + pack_varint(state))
                    if t % 60 in (20, 50):  # lids: 1.5 s open, 1.5 s shut
                        for cx, block in ((-2, 54), (1, 130), (3, 146)):
                            self.send_packet(0x24, pack_pos(cx, 64, -22) + bytes([1, 1 if t % 60 == 20 else 0]) + pack_varint(block))
                    if t == 40 and SCREEN == "shop":
                        items = [pack_slot(-1) for _ in range(54)]
                        for at, (item, cnt, dmg, name) in {1: (35, 16, 14, "§aWool"), 2: (267, 1, 0, "§cIron Sword"), 3: (305, 1, 0, "§aChain Boots"), 4: (257, 1, 0, "§aPickaxe"),
                                                         5: (261, 1, 0, "§aBow"), 6: (373, 1, 8194, "§aSpeed II"), 7: (46, 1, 0, "§aTNT"), 19: (35, 16, 14, "§aWool"), 20: (159, 16, 14, "§aClay"),
                                                         21: (20, 4, 0, "§aGlass"), 22: (121, 12, 0, "§aEnd Stone"), 23: (65, 16, 0, "§aLadder"), 24: (5, 16, 0, "§aWood"), 25: (49, 4, 0, "§aObsidian"),
                                                         28: (322, 1, 0, "§aGolden Apple"), 29: (385, 1, 0, "§aFireball"), 30: (368, 1, 0, "§aEnder Pearl"), 31: (326, 1, 0, "§aWater"), 32: (344, 1, 0, "§aBridge Egg"),
                                                         33: (335, 1, 0, "§aMagic Milk"), 34: (19, 4, 0, "§aSponge"), 37: (345, 1, 0, "§aTracker")}.items():
                            items[at] = pack_slot(item, cnt, dmg, name, ["§7Cost: §f4 Iron", "", "§eClick to purchase!"])
                        self.send_packet(0x2D, b"\x02" + pack_str("minecraft:chest") + pack_str(json.dumps({"text": "Quick Buy"})) + b"\x36")
                        self.send_packet(0x30, struct.pack(">Bh", 2, len(items)) + b"".join(items))
                    if t == 40 and SCREEN == "death":
                        self.send_packet(0x06, struct.pack(">f", 0.0) + pack_varint(20) + struct.pack(">f", 5.0))
                    if t == 40 and SCREEN == "title":
                        self.send_packet(0x45, pack_varint(2) + struct.pack(">iii", 5, 80, 10))
                        self.send_packet(0x45, pack_varint(1) + pack_str(json.dumps({"text": "§eYou will respawn in §c3 §eseconds!"})))
                        self.send_packet(0x45, pack_varint(0) + pack_str(json.dumps({"text": "§cBED DESTROYED!"})))
                    if t == 60 and SCREEN == "title":
                        self.send_packet(0x06, struct.pack(">f", 17.0) + pack_varint(20) + struct.pack(">f", 5.0))
                    if t % HIT_EVERY == HIT_EVERY - 1:  # hit from the left, then from the right
                        side = 1 if t % (2 * HIT_EVERY) < HIT_EVERY else -1
                        self.send_packet(0x1A, struct.pack(">ib", 1, 2))
                        self.send_packet(0x12, pack_varint(1) + struct.pack(">hhh", 2400 * side, 1500, 0))
                except OSError:
                    return

        threading.Thread(target=animate, daemon=True).start()

    def spawn_builds(self):
        """Things whose neighbors matter: connected glass, rounded trunks, natural slopes. In front of the start, looking along -Z... +Z."""
        put = lambda x, y, z, b, m=0: self.send_packet(0x23, pack_pos(x, y, z) + pack_varint(b << 4 | m))
        # Walls of clear and stained glass with a hole and a step, panes next to them
        for i, (b, m) in enumerate(((20, 0), (95, 14), (95, 3), (102, 0), (160, 5))):
            for dx in range(4):
                for dy in range(4):
                    if (dx, dy) in ((1, 1), (3, 3)):
                        continue
                    put(12 - i * 5 + dx, 64 + dy, -8, b, m)
        # Ground that climbs: grass, then sand, with plants, a pit and a corner
        for x in range(-14, 15):
            for z in range(-30, -14):
                h = max(0, min(4, int(2.2 + 2.2 * __import__('math').sin(x * 0.45) * __import__('math').cos(z * 0.38))))
                b = 2 if x < 3 else 12 if x < 9 else 3
                for y in range(h):
                    put(x, 64 + y, z, 3 if b == 2 and y < h - 1 else b)
                if b == 2 and h > 0 and (x * 7 + z * 3) % 5 == 0:
                    put(x, 64 + h, z, 31, 1)
        # Trunks: single, 2x2 with a shorter neighbor, a branch, on stone, under planks, two kinds
        for x, z, n in ((-12, -12, 4), (-9, -12, 4), (-8, -12, 2), (-5, -12, 3), (-4, -12, 3), (-5, -11, 4), (-4, -11, 1), (0, -12, 4), (3, -12, 2), (6, -12, 3)):
            for y in range(n):
                put(x, 64 + y, z, 17, 0)
        put(-11, 66, -12, 17, 4)
        put(1, 65, -12, 1)
        put(0, 66, -13, 5)
        put(3, 66, -12, 5)
        put(6, 65, -12, 162, 1)
        put(7, 65, -12, 17, 0)

    def spawn_particles(self):
        """Every particle of the game in rows of eleven, again and again."""
        def run():
            while self.alive:
                time.sleep(0.25)
                try:
                    for pid in range(3, 42):
                        x, y = 5.5 - (pid % 11), 67.2 - (pid // 11) * 0.9
                        data = b"" if pid not in (36, 37, 38) else pack_varint(264) + pack_varint(0) if pid == 36 else pack_varint((31 << 4 | 1) if pid == 37 else 2 << 4)
                        self.send_packet(0x2A, struct.pack(">i?fffffffi", pid, False, x, y, PZ, 0.1, 0.1, 0.1, 0.0, 2) + data)
                except OSError:
                    return
        threading.Thread(target=run, daemon=True).start()

    def spawn_poses(self):
        """One player per situation, left to right as the camera at the start sees them."""
        import base64
        import math
        F = lambda v: int(round(v * 32))
        names = ["idle", "walk", "run", "back", "sneak", "sword", "fists", "block", "bow", "eat", "jump", "fall", "swim", "climb", "sleep", "die", "ride"]
        n = len(names)
        held = {"sword": 276, "block": 267, "bow": 261, "eat": 322, "run": 276, "jump": 276}
        pl = bytearray(pack_varint(0) + pack_varint(n))
        for i, name in enumerate(names):
            tex = {"SKIN": {"url": "http://textures.minecraft.net/texture/" + REAL_SKINS[i % len(REAL_SKINS)]}} if REAL_SKINS else {}
            val = base64.b64encode(json.dumps({"textures": tex}).encode()).decode()
            pl += skin_uuid(300 + i) + pack_str(name) + pack_varint(1) + pack_str("textures") + pack_str(val) + b"\x00" + pack_varint(0) + pack_varint(20) + b"\x00"
        self.send_packet(0x38, bytes(pl))
        row = lambda i: (9.0 - (i % 9) * 2.1, 64.0, -17.0 if i < 9 else -12.0)

        def spawn(i):
            name = names[i]
            x, y, z = row(i)
            self.send_packet(0x0C, pack_varint(600 + i) + skin_uuid(300 + i) + struct.pack(">iiibb", F(x), F(y), F(z), -128, 0) + struct.pack(">h", held.get(names[i], 0)) + b"\x7f")
            self.send_packet(0x1C, pack_varint(600 + i) + bytes([(3 << 5) | 6]) + struct.pack(">f", 20.0) + b"\x7f")
            if HEALTH:
                # entity health, absorption, biggest health, scoreboard (None = no entry)
                hp, gold, most, score = [(20, 0, 20, None), (13.5, 4, 20, None), (33, 0, 40, None), (1, 0, 20, 14), (12, 4, 20, 16), (0.5, 0, 20, None),
                                         (20, 8, 20, None), (7, 0, 20, 7), (1, 0, 20, 24)][i % 9]
                self.send_packet(0x20, pack_varint(600 + i) + struct.pack(">i", 1) + pack_str("generic.maxHealth") + struct.pack(">d", most) + pack_varint(0))
                self.send_packet(0x1C, pack_varint(600 + i) + bytes([(3 << 5) | 6]) + struct.pack(">f", hp) + bytes([(3 << 5) | 17]) + struct.pack(">f", gold) + b"\x7f")
                if score is not None:
                    self.send_packet(0x3C, pack_str(name) + pack_varint(0) + pack_str("hp") + pack_varint(score))

        if HEALTH:
            self.send_packet(0x3B, pack_str("hp") + struct.pack(">b", 0) + pack_str("§c❤") + pack_str("integer"))
            self.send_packet(0x3D, struct.pack(">b", 2) + pack_str("hp"))
            # Golden apple: our own absorption
            self.send_packet(0x1C, pack_varint(1) + bytes([(3 << 5) | 17]) + struct.pack(">f", 4.0) + b"\x7f")
            self.send_packet(0x06, struct.pack(">f", 15.0) + pack_varint(18) + struct.pack(">f", 5.0))
        for i, name in enumerate(names):
            x, y, z = row(i)
            bx, bz = math.floor(x), math.floor(z)
            if name == "swim":
                for wx in range(bx - 1, bx + 2):
                    for wy in (64, 65):
                        self.send_packet(0x23, pack_pos(wx, wy, bz) + pack_varint(9 << 4))
            if name == "climb":
                for wy in range(64, 70):
                    self.send_packet(0x23, pack_pos(bx, wy, bz + 1) + pack_varint(1 << 4))
                    self.send_packet(0x23, pack_pos(bx, wy, bz) + pack_varint(65 << 4 | 2))
            if name == "ride":
                self.send_packet(0x0E, pack_varint(650) + struct.pack(">biiibb", 10, F(x), F(64), F(z), 0, 0) + struct.pack(">i", 0))
            spawn(i)
            if name == "ride":
                self.send_packet(0x1B, struct.pack(">iib", 600 + i, 650, 0))
            if name == "sleep":
                self.send_packet(0x0A, pack_varint(600 + i) + pack_pos(bx, 64, bz))

        def animate():
            t = 0
            while self.alive:
                time.sleep(0.05)
                t += 1
                try:
                    for i, name in enumerate(names):
                        if name in ("sleep", "ride"):
                            continue
                        x, y, z = row(i)
                        flags, ground, yaw = 0, True, 180
                        speed = {"walk": 0.2, "run": 0.28, "back": 0.2, "sneak": 0.065, "swim": 0.1}.get(name, 0.0)
                        if speed:
                            # Back and forth along X, seen from the side
                            d = (t * speed) % 3.2
                            x += (d if d < 1.6 else 3.2 - d) - 0.8
                            yaw = (-90 if d < 1.6 else 90) + (180 if name == "back" else 0)
                        flags |= {"sneak": 2, "run": 8, "block": 16, "bow": 16, "eat": 16}.get(name, 0)
                        if name == "eat" and t % 50 > 32:
                            flags = 0
                        if name == "bow" and t % 60 > 40:
                            flags = 0
                        if name == "jump":
                            j = t % 20
                            y += max(0.0, 0.42 * j - 0.04 * j * j)
                            ground = j > 10
                        if name == "fall":
                            j = t % 30
                            y += max(0.0, 12.0 - 1.2 * j)
                            ground = j >= 10
                        if name == "climb":
                            j = t % 60
                            y += (j if j < 30 else 60 - j) * 0.12
                            z += 0.3
                            yaw, ground = 0, False
                        yb = int(yaw % 360 * 256 / 360) & 255
                        yb -= 256 if yb > 127 else 0
                        if name == "die" and t % 60 >= 30:
                            if t % 60 == 30:
                                self.send_packet(0x1A, struct.pack(">ib", 600 + i, 3))
                            continue
                        if name == "die" and t % 60 == 0:
                            self.send_packet(0x13, pack_varint(1) + pack_varint(600 + i))
                            spawn(i)
                        self.send_packet(0x18, pack_varint(600 + i) + struct.pack(">iiibb?", F(x), F(y), F(z), yb, 0, ground))
                        self.send_packet(0x19, pack_varint(600 + i) + struct.pack(">b", yb))
                        if t % 10 == 1:
                            self.send_packet(0x1C, pack_varint(600 + i) + bytes([0, flags]) + b"\x7f")
                        if name in ("sword", "fists") and t % 7 == 0:
                            self.send_packet(0x0B, pack_varint(600 + i) + b"\x00")
                except OSError:
                    return

        threading.Thread(target=animate, daemon=True).start()

    def spawn_crowd(self):
        """Lobby players that never stop walking in circles around the hub, 20 updates per second."""
        n = self.lobby_players
        pos = {}
        for i in range(n):
            r, a = 3.0 + (i * 7 % (14 if BARE else 40)), i * 2.399
            x, z = int(r * math.cos(a) * 32), int(r * math.sin(a) * 32)
            eid = 1000 + i
            uid = b"\x00" * 12 + struct.pack(">I", eid)
            props = pack_varint(0)
            if REAL_SKINS:  # like a real server: everybody wears a skin, some a cape
                tex = {"SKIN": {"url": "http://textures.minecraft.net/texture/" + REAL_SKINS[i % len(REAL_SKINS)]}}
                if CAPES and i % 3 == 0:
                    tex["CAPE"] = {"url": "http://textures.minecraft.net/texture/" + CAPES[i % len(CAPES)]}
                val = __import__("base64").b64encode(json.dumps({"textures": tex}).encode()).decode()
                props = pack_varint(1) + pack_str("textures") + pack_str(val) + b"\x00"
            self.send_packet(0x38, pack_varint(0) + pack_varint(1) + uid + pack_str(f"Lobby{i}") + props +
                             pack_varint(0) + pack_varint(20) + b"\x00")
            self.send_packet(0x0C, pack_varint(eid) + uid + struct.pack(">iiibb", x, 63 * 32, z, i % 127, 0) +
                             struct.pack(">h", 276 if i % 2 else 0) + b"\x7f")
            for slot, item in ((1, 309), (2, 308), (3, 307), (4, 306)):
                if i % 3 and not BARE:
                    self.send_packet(0x04, pack_varint(eid) + struct.pack(">h", slot) + pack_slot(item, 1, 0))
            pos[eid] = a

        def walk():
            tick = 0
            while self.alive:
                time.sleep(0.05)
                tick += 1
                try:
                    for eid, a in pos.items():
                        t = a + tick * 0.08
                        self.send_packet(0x17, pack_varint(eid) + struct.pack(
                            ">bbbbb?", int(5 * math.cos(t)), 0, int(5 * math.sin(t)),
                            (int(t * 40.7) + 128) % 256 - 128, 0, True))
                except Exception:
                    return

        threading.Thread(target=walk, daemon=True).start()

    def run(self):
        try:
            pid, pl = self.read_packet()  # Handshake
            proto, pos = read_varint_buf(pl, 0)
            host, pos = read_str_buf(pl, pos)
            port = struct.unpack(">H", pl[pos:pos + 2])[0]
            next_state, _ = read_varint_buf(pl, pos + 2)
            if next_state == 1:
                self.read_packet()
                info = json.dumps({"version": {"name": "1.8.9", "protocol": 47}, "players": {"max": 100, "online": 1}})
                self.send_packet(0x00, pack_str(info))
                pid, pl = self.read_packet()
                self.send_packet(0x01, pl)
                return

            pid, pl = self.read_packet()  # LoginStart
            username, _ = read_str_buf(pl, 0)
            print(f"[mock] LoginStart user={username} proto={proto}")

            # Enable compression threshold 256
            self.send_packet(0x03, pack_varint(256))
            self.thr = 256

            # LoginSuccess
            self.send_packet(0x02, pack_str("00000000-0000-3000-8000-000000000001") + pack_str(username))

            # JoinGame
            self.send_packet(0x01, struct.pack(">iBbBB", 1, 0, 0, 1, 20) + pack_str("default") + b"\x00")
            if self.lobby_chunks:
                for pl_chunk in self.lobby_chunks:
                    self.send_packet(0x26, pl_chunk)
                self.send_packet(0x08, struct.pack(">dddffB", 0.5, 63.0, -8.5, 0.0, 5.0, 0))
                self.spawn_crowd()
            else:
                # Stream PvP arena chunks (S26 MapChunkBulk, split under MC 1.8.9 2 MiB packet limit)
                for batch in build_map_chunk_bulk_batches(self.radius, self.demo_blocks, self.lobby_stress, self.pika_hub, self.big_map):
                    self.send_packet(0x26, batch)
                # PosLook (spawn overlooking mid, demo garden, lobby plaza, or big-map cathedral avenue)
                if self.big_map:
                    self.send_packet(0x08, struct.pack(">dddffB", 0.5, 67.5, -52.5, 0.0, 6.0, 0))
                elif self.pika_hub:
                    self.send_packet(0x08, struct.pack(">dddffB", 0.5, 65.8, -20.5, 0.0, 10.0, 0))
                elif self.lobby_stress:
                    self.send_packet(0x08, struct.pack(">dddffB", 0.5, 65.8, -22.5, 0.0, 12.0, 0))
                elif self.demo_blocks:
                    self.send_packet(0x08, struct.pack(">dddffB", 0.0, 65.5, -22.5, 0.0, 14.0, 0))
                else:
                    self.send_packet(0x08, struct.pack(">dddffB", 0.5, 66.0, -24.5, 0.0, 12.0, 0))
                # Send S29 SoundEffect (real vanilla 1.8.9 sound packet smoke test)
                if self.lobby_stress:
                    self.send_packet(0x29, pack_str("note.pling") + struct.pack(">iiifB", 4, 66 * 8, -22 * 8, 2.0, 63))
                    self.send_packet(0x29, pack_str("fire.fire") + struct.pack(">iiifB", -48, 64 * 8, -128, 1.0, 63))
                else:
                    self.send_packet(0x29, pack_str("random.orb") + struct.pack(">iiifB", 4, 66 * 8, -24 * 8, 0.5, 63))
            # Send S32 ConfirmTransaction (unaccepted -> client must reply C0F)
            self.send_packet(0x32, struct.pack(">bhB", 0, 101, 0))
            # Send hotbar items
            sel_slot = self.hold_slot if 0 <= self.hold_slot <= 8 else 0
            self.send_packet(0x09, struct.pack(">b", sel_slot))
            if self.lobby_stress:
                self.send_packet(0x2F, struct.pack(">bh", 0, 36) + pack_slot(276, 1, 0, "§bLobby Sword"))
                self.send_packet(0x2F, struct.pack(">bh", 0, 37) + pack_slot(345, 1, 0, "§aGame Selector", ["§7Right-click to open menu"]))
                self.send_packet(0x2F, struct.pack(">bh", 0, 38) + pack_slot(2, 64, 0, "§2Grass Block"))
                self.send_packet(0x2F, struct.pack(">bh", 0, 39) + pack_slot(322, 8, 0, "§eGolden Apple"))
            else:
                self.send_packet(0x2F, struct.pack(">bh", 0, 36) + pack_slot(345, 1, 0, "§aGame Selector", ["§7Right-click to open menu"]))
                self.send_packet(0x2F, struct.pack(">bh", 0, 37) + pack_slot(276, 1, 0, "§bPvP Sword"))
                self.send_packet(0x2F, struct.pack(">bh", 0, 38) + pack_slot(322, 8, 0, "§eGolden Apple"))
                for k, item in enumerate((261, 2, 50, 278)):  # bow, grass block, torch, pickaxe
                    self.send_packet(0x2F, struct.pack(">bh", 0, 39 + k) + pack_slot(item, 1, 0))
                self.send_packet(0x2F, struct.pack(">bh", 0, 44) + pack_slot(262, 64, 0))
            # Send M7 Tab list (S38 + S47), Scoreboard Sidebar/Team (S3B..S3E), ActionBar (S02 pos=2)
            self_uuid = b"\x00" * 6 + b"\x30\x00\x80\x00" + b"\x00" * 5 + b"\x01"
            bot_uuid = b"\x00" * 15 + b"\x02"
            tab_pl = bytearray(pack_varint(0) + pack_varint(2))
            for u_b, uname, ping in [(self_uuid, username, 12), (bot_uuid, "BotPvP", 24)]:
                tab_pl.extend(u_b + pack_str(uname) + pack_varint(0) + pack_varint(0) + pack_varint(ping) + b"\x00")
            self.send_packet(0x38, bytes(tab_pl))
            if REAL_SKINS:
                # Give the crowd real skins, like SkinsRestorer does on offline-mode servers
                import base64
                pl = bytearray(pack_varint(0) + pack_varint(60))
                for n in range(60):
                    h = REAL_SKINS[n % len(REAL_SKINS)]
                    val = base64.b64encode(('{"textures":{"SKIN":{"url":"http://textures.minecraft.net/texture/%s"}}}' % h).encode()).decode()
                    pl.extend(skin_uuid(200 + n) + pack_str(f"Player{n}") + pack_varint(1) + pack_str("textures") + pack_str(val) + b"\x00" +
                              pack_varint(0) + pack_varint(20) + b"\x00")
                self.send_packet(0x38, bytes(pl))
            self.send_packet(0x47, pack_str(json.dumps({"text": "SlipperSteve Arena"})) + pack_str(json.dumps({"text": "1.8.9 PvP"})))
            self.send_packet(0x3B, pack_str("pvp") + struct.pack(">b", 0) + pack_str("§eSLIPPER PVP") + pack_str("integer"))
            self.send_packet(0x3D, struct.pack(">b", 1) + pack_str("pvp"))
            self.send_packet(0x3E, pack_str("red") + struct.pack(">b", 0) + pack_str("Red") + pack_str("§c[RED] ") + pack_str("") + struct.pack(">b", 1) + pack_str("always") + struct.pack(">b", 12) + pack_varint(1) + pack_str("BotPvP"))
            self.send_packet(0x3C, pack_str("Mode: Duels") + pack_varint(0) + pack_str("pvp") + pack_varint(2))
            self.send_packet(0x3C, pack_str("Kills: 3") + pack_varint(0) + pack_str("pvp") + pack_varint(1))
            self.send_packet(0x02, pack_str(json.dumps({"text": "Combat Ready"})) + b"\x02")
            # Spawn opponent BotPvP (eid=200) + Zombie (eid=201)
            if self.pika_hub or self.big_map:
                bx, by, bz = int(round(-2.5 * 32)), int(round(64.0 * 32)), int(round((-48.0 if self.big_map else -19.5) * 32))
                zx, zy, zz = int(round(4.0 * 32)), int(round(64.0 * 32)), int(round((-48.0 if self.big_map else -20.0) * 32))
            elif self.demo_blocks:
                bx, by, bz = int(round(-6.0 * 32)), int(round(64.0 * 32)), int(round(-19.5 * 32))
                zx, zy, zz = int(round(6.0 * 32)), int(round(64.0 * 32)), int(round(-19.5 * 32))
            else:
                bx, by, bz = int(round(0.5 * 32)), int(round(64.0 * 32)), int(round(-22.2 * 32))
                zx, zy, zz = int(round(4.0 * 32)), int(round(64.0 * 32)), int(round(-20.0 * 32))
            self.send_packet(0x0C, pack_varint(200) + bot_uuid + struct.pack(">iiibb", bx, by, bz, -128, 0) + struct.pack(">h", 276) + b"\x7f")
            self.send_packet(0x04, pack_varint(200) + struct.pack(">h", 3) + pack_slot(311, 1, 0))
            self.send_packet(0x0F, pack_varint(201) + struct.pack(">Biiibbbhhh", 54, zx, zy, zz, 0, 0, 0, 0, 0, 0) + b"\x7f")
            if self.lobby_stress:
                # 30 animated players + 12 mobs + 8 hologram armor stand markers (realistic busy lobby!)
                import math
                armor_sets = [(310, 311, 312, 313), (306, 307, 308, 309), (314, 315, 316, 317), (-1, -1, -1, -1)]
                for i in range(30):
                    eid = 300 + i
                    ring = 6.0 if (i % 3 == 0) else (9.5 if (i % 3 == 1) else 13.5)
                    ang = (i * 2.0 * math.pi / 30.0)
                    px = int(round(math.cos(ang) * ring * 32.0))
                    pz = int(round((-8.0 + math.sin(ang) * ring) * 32.0))
                    py = int(round(64.0 * 32.0))
                    yaw_b = int(round(((math.degrees(math.atan2(-math.cos(ang), -math.sin(ang)))) % 360.0) * 256.0 / 360.0)) & 0xFF
                    if yaw_b >= 128:
                        yaw_b -= 256
                    pu = b"\x00" * 14 + struct.pack(">H", 100 + i)
                    held_id = 50 if i in (3, 18) else (276 if (i % 2 == 0) else 261)
                    self.send_packet(0x0C, pack_varint(eid) + pu + struct.pack(">iiibb", px, py, pz, yaw_b, 0) + struct.pack(">h", held_id) + b"\x7f")
                    aset = armor_sets[i & 3]
                    if aset[0] > 0:
                        self.send_packet(0x04, pack_varint(eid) + struct.pack(">h", 3) + pack_slot(aset[1], 1, 0))
                        self.send_packet(0x04, pack_varint(eid) + struct.pack(">h", 4) + pack_slot(aset[0], 1, 0))
                mobs = [54, 51, 50, 120]
                for i in range(12):
                    eid = 400 + i
                    ang = i * 2.0 * math.pi / 12.0 + 0.25
                    mx = int(round(math.cos(ang) * 11.5 * 32.0))
                    mz = int(round((-8.0 + math.sin(ang) * 11.5) * 32.0))
                    self.send_packet(0x0F, pack_varint(eid) + struct.pack(">Biiibbbhhh", mobs[i & 3], mx, int(64 * 32), mz, 0, 0, 0, 0, 0, 0) + b"\x7f")
                for i in range(8):
                    eid = 450 + i
                    hx = int(round((-7.0 + i * 2.0) * 32.0))
                    hz = int(round(-12.0 * 32.0))
                    # Armor stand (type=30) with index 10 byte bit 0x10 = marker flag
                    meta = bytes([0, 0x20, 10, 0x10, 0x7F])  # invisible marker, like real hologram plugins
                    self.send_packet(0x0F, pack_varint(eid) + struct.pack(">Biiibbbhhh", 30, hx, int(66.5 * 32), hz, 0, 0, 0, 0, 0, 0) + meta)
            if self.pika_hub or self.big_map:
                import math
                armor_sets = [(310, 311, 312, 313), (306, 307, 308, 309), (314, 315, 316, 317), (298, 299, 300, 301)]
                cz_off = -34.0 if self.big_map else -4.0
                for i in range(60):
                    eid = 500 + i
                    ring = 7.0 + (i % 4) * 5.0
                    ang = i * 2.0 * math.pi / 60.0
                    px = int(round(math.cos(ang) * ring * 32.0))
                    pz = int(round((cz_off + math.sin(ang) * ring) * 32.0))
                    yaw_b = int(round(((math.degrees(math.atan2(-math.cos(ang), -math.sin(ang)))) % 360.0) * 256.0 / 360.0)) & 0xFF
                    if yaw_b >= 128:
                        yaw_b -= 256
                    pu = b"\x00" * 14 + struct.pack(">H", 200 + i)
                    held_id = 50 if (i % 15 == 0) else (276 if (i % 3 == 0) else (261 if (i % 3 == 1) else 322))
                    self.send_packet(0x0C, pack_varint(eid) + pu + struct.pack(">iiibb", px, int(64 * 32), pz, yaw_b, 0) + struct.pack(">h", held_id) + b"\x7f")
                    aset = armor_sets[i & 3]
                    self.send_packet(0x04, pack_varint(eid) + struct.pack(">h", 4) + pack_slot(aset[0], 1, 0))
                    self.send_packet(0x04, pack_varint(eid) + struct.pack(">h", 3) + pack_slot(aset[1], 1, 0))
                    self.send_packet(0x04, pack_varint(eid) + struct.pack(">h", 2) + pack_slot(aset[2], 1, 0))
                    self.send_packet(0x04, pack_varint(eid) + struct.pack(">h", 1) + pack_slot(aset[3], 1, 0))
                for i in range(40):
                    eid = 600 + i
                    hx = int(round((-10.0 + (i % 10) * 2.2) * 32.0))
                    hy = int(round((65.5 + (i // 10) * 0.45) * 32.0))
                    hz = int(round((-11.0 - (i // 10) * 1.5) * 32.0))
                    meta = bytes([0, 0x20, 10, 0x10, 0x7F])  # invisible marker, like real hologram plugins
                    self.send_packet(0x0F, pack_varint(eid) + struct.pack(">Biiibbbhhh", 30, hx, hy, hz, 0, 0, 0, 0, 0, 0) + meta)
                # 12 dropped ground items (S0E SpawnObject type=2 + S1C EntityMetadata idx=10 type=5 ItemStack!)
                drop_items = [276, 264, 322, 2, 5, 368, 261, 46, 310, 266, 345, 50]
                for i, iid in enumerate(drop_items):
                    eid = 700 + i
                    ix = int(round((-5.5 + i * 1.0) * 32.0))
                    iy = int(round(64.25 * 32.0))
                    iz = int(round(-16.0 * 32.0))
                    self.send_packet(0x0E, pack_varint(eid) + struct.pack(">biiibb", 2, ix, iy, iz, 0, 0) + struct.pack(">i", 0))
                    meta_item = bytes([(5 << 5) | 10]) + pack_slot(iid, 1 if iid >= 260 else 16, 0) + b"\x7F"
                    self.send_packet(0x1C, pack_varint(eid) + meta_item)
            if GALLERY:
                self.spawn_gallery()
            if BUILDS:
                self.spawn_builds()
            if PARTICLES:
                self.spawn_particles()
            if POSES:
                self.spawn_poses()
            if STATUS:
                # Hungry, some saturation, three effects that run out at different times
                self.send_packet(0x06, struct.pack(">f", 15.0) + pack_varint(13) + struct.pack(">f", 7.0))
                for eff, amp, dur in ((1, 1, 1800), (5, 0, 300), (10, 0, 120)):
                    self.send_packet(0x1D, pack_varint(1) + struct.pack(">bb", eff, amp) + pack_varint(dur) + b"\x00")
            if LOGIN:
                self.send_chat("Please register with the command: /register <password> <confirmPassword>")
            self.send_chat("Welcome to Mock189! Type /register or /login or /switch.")

            def keepalive_loop():
                ka = 1
                while self.alive:
                    time.sleep(1.0)
                    if not self.alive:
                        break
                    try:
                        self.send_packet(0x00, pack_varint(ka))
                        ka += 1
                    except Exception:
                        break

            threading.Thread(target=keepalive_loop, daemon=True).start()

            while self.alive:
                pid, pl = self.read_packet()
                if pid == 0x00:
                    self.stats["keepalives"] += 1
                elif pid == 0x02:
                    tgt, p2 = read_varint_buf(pl, 0)
                    act, _ = read_varint_buf(pl, p2)
                    self.stats["combat_seq"].append(("C02", tgt, act))
                    if tgt == 200 and act == 1:
                        # 20 health, 7.5 less per hit, dead after the third
                        self.bot_health = getattr(self, "bot_health", 20.0) - 7.5
                        self.send_packet(0x1C, pack_varint(200) + bytes([(3 << 5) | 6]) + struct.pack(">f", max(0.0, self.bot_health)) + b"\x7f")
                        self.send_packet(0x1A, struct.pack(">ib", 200, 2 if self.bot_health > 0 else 3))
                        self.send_packet(0x15, pack_varint(200) + struct.pack(">bbb?", 0, 8, 12, False))
                        self.send_chat("Hit BotPvP!")
                elif pid == 0x03:
                    self.stats["flying"] += 1
                elif pid == 0x04:
                    self.stats["flying"] += 1
                    self.stats["pos_moves"] += 1
                    x, y, z = struct.unpack(">ddd", pl[:24])
                    self.stats["last_pos"] = (round(x, 2), round(y, 2), round(z, 2))
                elif pid == 0x05:
                    self.stats["flying"] += 1
                elif pid == 0x06:
                    self.stats["flying"] += 1
                    x, y, z = struct.unpack(">ddd", pl[:24])
                    self.stats["last_pos"] = (round(x, 2), round(y, 2), round(z, 2))
                elif pid == 0x07:
                    st_val, _ = read_varint_buf(pl, 0)
                    self.stats["digs"].append(st_val)
                elif pid == 0x08:
                    self.stats["uses"] += 1
                    if self.hold_slot > 0:
                        continue  # holding something to look at, not the menu compass
                    slots = [pack_slot(-1) for _ in range(27)]
                    slots[11] = pack_slot(355, 1, 14, "§cBedWars", ["§7Click to join Arena-1!"])
                    slots[15] = pack_slot(368, 1, 0, "§bSkyWars", ["§7Solo Insane"])
                    self.send_packet(0x2D, b"\x01" + pack_str("minecraft:chest") + pack_str(json.dumps({"text": "Server Menu"})) + b"\x1B")
                    self.send_packet(0x30, struct.pack(">Bh", 1, len(slots)) + b"".join(slots))
                elif pid == 0x09:
                    held = struct.unpack(">h", pl[:2])[0]
                    self.stats["held_changes"].append(held)
                elif pid == 0x0A:
                    self.stats["combat_seq"].append(("C0A",))
                elif pid == 0x0D:
                    self.stats["closes"].append(pl[0])
                elif pid == 0x0E:
                    wid, slot, btn, action, mode = struct.unpack(">Bhbhb", pl[:7])
                    item_id = struct.unpack(">h", pl[7:9])[0]
                    self.stats["menu_clicks"].append((wid, slot, btn, action, mode, item_id))
                    if wid == 1 and slot == 11:
                        self.send_packet(0x2E, struct.pack(">B", 1))
                        self.send_packet(0x07, struct.pack(">iBB", 1, 0, 0) + pack_str("default"))
                        self.send_packet(0x07, struct.pack(">iBB", 0, 0, 0) + pack_str("default"))
                        self.send_packet(0x26, build_map_chunk_bulk_payload(self.radius))
                        self.send_packet(0x08, struct.pack(">dddffB", 0.5, 68.0, 20.5, 180.0, 10.0, 0))
                        self.send_packet(0x2F, struct.pack(">bh", 0, 36) + pack_slot(267, 1, 0, "§fArena Sword"))
                        self.send_chat("Joined BedWars!")
                elif pid == 0x0B:
                    eid, p2 = read_varint_buf(pl, 0)
                    act, _ = read_varint_buf(pl, p2)
                    self.stats["entity_actions"].append(act)
                elif pid == 0x0F:
                    self.stats["tx"] += 1
                elif pid == 0x17:
                    ch, pos = read_str_buf(pl, 0)
                    if ch == "MC|Brand":
                        brand, _ = read_str_buf(pl, pos)
                        self.stats["brand"] = brand
                elif pid == 0x01:
                    msg, _ = read_str_buf(pl, 0)
                    self.stats["chats"].append(msg)
                    if msg.startswith("/register"):
                        self.send_chat("Registered successfully!")
                    elif msg.startswith("/login"):
                        self.send_chat("Logged in successfully!")
                    elif msg.startswith("/switch"):
                        # Simulate BungeeCord/Velocity server switch
                        self.send_packet(0x07, struct.pack(">iBB", 1, 1, 0) + pack_str("default"))
                        self.send_packet(0x07, struct.pack(">iBB", 0, 1, 0) + pack_str("default"))
                        self.send_packet(0x26, build_map_chunk_bulk_payload(self.radius))
                        self.send_packet(0x08, struct.pack(">dddffB", 0.5, 68.0, 20.5, 180.0, 10.0, 0))
                        self.send_chat("Switched to Arena-1!")
                        # Also send dynamic S23 BlockChange
                        self.send_packet(0x23, pack_pos(0, 74, 0) + pack_varint((41 << 4) | 0))
                elif pid == 0x14:
                    txt, _ = read_str_buf(pl, 0)
                    matches = [m for m in ["/login", "/register", "/switch", "/server"] if m.startswith(txt)]
                    payload = bytearray(pack_varint(len(matches)))
                    for m in matches:
                        payload.extend(pack_str(m))
                    self.send_packet(0x3A, bytes(payload))
        except EOFError:
            pass
        finally:
            self.alive = False
            print(f"[mock] Session ended stats={self.stats}")
            self.conn.close()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=25569)
    ap.add_argument("--chunks", type=int, default=8)
    ap.add_argument("--demo-blocks", action="store_true")
    ap.add_argument("--lobby-stress", action="store_true")
    ap.add_argument("--pika-hub", action="store_true")
    ap.add_argument("--big-map", action="store_true")
    ap.add_argument("--hold-slot", type=int, default=-1)
    ap.add_argument("--once", action="store_true")
    ap.add_argument("--lobby", type=int, default=-1, metavar="PLAYERS",
                    help="serve a dense decorated hub with this many walking players")
    ap.add_argument("--skins", default="", metavar="HASH,HASH", help="texture hashes to hand out to the crowd")
    ap.add_argument("--gallery", action="store_true", help="signs, maps, heads, paintings, particles, running players")
    ap.add_argument("--capes", default="", metavar="HASH,HASH", help="cape texture hashes for the gallery's players")
    args = ap.parse_args()
    global GALLERY
    GALLERY = args.gallery
    CAPES.extend(h for h in args.capes.split(",") if h)
    REAL_SKINS.extend(h for h in args.skins.split(",") if h)
    lobby = build_lobby_payloads(args.chunks) if args.lobby >= 0 else None

    chunks = 11 if (args.big_map and args.chunks == 8) else args.chunks
    if args.pika_hub or args.lobby_stress or args.big_map:
        bs = build_map_chunk_bulk_batches(chunks, args.demo_blocks, args.lobby_stress, args.pika_hub, args.big_map)
        print(f"[mock] Built {len(bs)} S26 batches (max={max(len(b) for b in bs)} B)", flush=True)
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind((args.host, args.port))
    srv.listen(8)
    print(f"[mock] Listening on {args.host}:{args.port} (chunks={chunks}, demo={args.demo_blocks}, lobby={args.lobby_stress}, pika={args.pika_hub}, big={args.big_map}, slot={args.hold_slot})", flush=True)

    while True:
        conn, _ = srv.accept()
        sess = ClientSession(conn, chunks, args.demo_blocks, args.lobby_stress, args.hold_slot, args.pika_hub, args.big_map, args.lobby, lobby)
        if args.once:
            sess.run()
            break
        threading.Thread(target=sess.run, daemon=True).start()


if __name__ == "__main__":
    main()
