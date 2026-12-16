#!/usr/bin/env python3
# SPDX-License-Identifier: CC0-1.0
"""Draws the starter theme's pictures: the backgrounds in art/bg/ (plain.png for every screen without its own
picture, gba.png and snes.png for two systems' game lists and home) and one icon a system in art/icons/ (a handheld,
a controller, a disc and a few others, in one light colour). Everything is made from numbers alone, so the pictures
carry no one else's rights. Python 3 standard library only; the same files every run.

  python3 make_art.py

Change the colours or shapes below and run it again, or replace any picture with your own of the same name."""
import math
import os
import struct
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
BG_W, BG_H = 800, 600  # 4:3; the converter scales each picture to cover every screen size
ICON = 256  # icons are square; the converter scales them to the row's icon sizes
INK = (0xee, 0xf0, 0xf8)  # the icons' colour

# Backgrounds: name: (top colour, bottom colour, circles as (centre x, centre y, radius, colour, opacity); the centre
# a share of the width and height, the radius a share of the height).
BACKGROUNDS = {
    "plain": ((0x1b, 0x1f, 0x3a), (0x0d, 0x10, 0x1e),
              [(0.82, 0.18, 0.30, (0x3a, 0x4a, 0x8c), 0.30), (0.10, 0.92, 0.22, (0x2a, 0x6a, 0x7a), 0.25)]),
    "gba": ((0x2a, 0x17, 0x45), (0x12, 0x0a, 0x22),
            [(0.78, 0.30, 0.34, (0x6a, 0x3a, 0xa8), 0.30), (0.20, 0.80, 0.18, (0xa8, 0x5a, 0xc8), 0.20)]),
    "snes": ((0x24, 0x22, 0x30), (0x10, 0x10, 0x18),
             [(0.70, 0.25, 0.26, (0x8a, 0x84, 0xb0), 0.22), (0.88, 0.70, 0.20, (0xb0, 0x3a, 0x4a), 0.22),
              (0.30, 0.85, 0.16, (0x3a, 0x6a, 0xb0), 0.22)]),
}

# Each system's icon (the system keys of the theme's icon.<SYS> lines; _settings is the Settings entry).
ICONS = {
    "handheld": ["GBA", "GBC", "GB", "GG", "NGP", "NGPC", "WSC", "WS", "SUPA", "PKM", "PSP"],
    "controller": ["SGB", "NES", "SNES", "N64", "MD", "SMS", "SG1000", "32X", "PCE"],
    "disc": ["SEGACD", "DC", "PS"],
    "cube": ["PICO8"],
    "stick": ["PORTS"],
    "gear": ["_settings"],
}


def mix(a, b, t):
    return tuple(x + (y - x) * t for x, y in zip(a, b))


def png(w, h, rows, alpha):
    """An 8-bit RGB or RGBA PNG; each row filtered with Sub (flat runs become zeros)."""
    n = 4 if alpha else 3
    raw = bytearray()
    for row in rows:
        raw.append(1)
        raw += bytes((row[i] - (row[i - n] if i >= n else 0)) & 0xFF for i in range(len(row)))

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    head = struct.pack(">IIBBBBB", w, h, 8, 6 if alpha else 2, 0, 0, 0)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", head) + chunk(b"IDAT", zlib.compress(bytes(raw), 9))
            + chunk(b"IEND", b""))


def background(top, bottom, circles):
    rows = []
    for y in range(BG_H):
        base = mix(top, bottom, y / (BG_H - 1))
        row = bytearray()
        for x in range(BG_W):
            c = base
            for cx, cy, r, colour, opacity in circles:
                d = math.hypot(x - cx * BG_W, y - cy * BG_H) / (r * BG_H)
                if d < 1:
                    c = mix(c, colour, opacity * min(1.0, (1 - d) * 8))  # an edge an eighth of the radius wide
            row += bytes(int(v + 0.5) for v in c)
        rows.append(bytes(row))
    return rows


# Shapes as signed distances in pixels (negative inside), on a 256-pixel square.
def box(x, y, cx, cy, hw, hh, r):
    qx, qy = abs(x - cx) - hw + r, abs(y - cy) - hh + r
    return math.hypot(max(qx, 0), max(qy, 0)) + min(max(qx, qy), 0) - r


def circle(x, y, cx, cy, r):
    return math.hypot(x - cx, y - cy) - r


def cut(a, b):
    """a with b taken out."""
    return max(a, -b)


def join(*ds):
    return min(ds)


def cross(x, y, cx, cy, arm, thick):
    return join(box(x, y, cx, cy, arm, thick, 3), box(x, y, cx, cy, thick, arm, 3))


SHAPES = {
    "handheld": lambda x, y: cut(cut(cut(box(x, y, 128, 128, 70, 104, 22), box(x, y, 128, 88, 50, 40, 6)),
                                     cross(x, y, 98, 180, 18, 6)),
                                 join(circle(x, y, 152, 186, 9), circle(x, y, 170, 170, 9))),
    "controller": lambda x, y: cut(cut(box(x, y, 128, 128, 108, 50, 46), cross(x, y, 74, 128, 24, 8)),
                                   join(circle(x, y, 172, 140, 11), circle(x, y, 196, 116, 11))),
    "disc": lambda x, y: cut(join(cut(circle(x, y, 128, 128, 104), circle(x, y, 128, 128, 66)),
                                  cut(circle(x, y, 128, 128, 50), circle(x, y, 128, 128, 16))),
                             circle(x, y, 128, 128, 16)),
    "cube": lambda x, y: cut(box(x, y, 128, 128, 92, 92, 14),
                             join(*(box(x, y, 82 + 46 * (i % 3), 82 + 46 * (i // 3), 14, 14, 3)
                                    for i in range(9) if i % 2 == 0))),
    "stick": lambda x, y: join(circle(x, y, 128, 70, 34), box(x, y, 128, 130, 9, 40, 4),
                               box(x, y, 128, 192, 84, 26, 18)),
    "gear": lambda x, y: cut(join(circle(x, y, 128, 128, 70),
                                  *(box(*rot(x, y, i * math.pi / 4), 128, 128 - 80, 15, 18, 4) for i in range(8))),
                             circle(x, y, 128, 128, 30)),
}


def rot(x, y, a):
    """The point turned by a round the icon's centre (for the gear's teeth)."""
    dx, dy = x - 128, y - 128
    return 128 + dx * math.cos(a) - dy * math.sin(a), 128 + dx * math.sin(a) + dy * math.cos(a)


def icon(shape):
    rows = []
    for y in range(ICON):
        row = bytearray()
        for x in range(ICON):
            a = min(1.0, max(0.0, 0.5 - shape(x + 0.5, y + 0.5)))  # one pixel of anti-aliasing
            row += bytes(INK) + bytes((int(a * 255 + 0.5),))
        rows.append(bytes(row))
    return rows


def write(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as fh:
        fh.write(data)


def main():
    for name, (top, bottom, circles) in BACKGROUNDS.items():
        write(os.path.join(HERE, "art", "bg", name + ".png"), png(BG_W, BG_H, background(top, bottom, circles), False))
    for kind, systems in ICONS.items():
        data = png(ICON, ICON, icon(SHAPES[kind]), True)
        for system in systems:
            write(os.path.join(HERE, "art", "icons", system.lower() + ".png"), data)


if __name__ == "__main__":
    main()
