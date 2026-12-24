#!/usr/bin/env python3
# SPDX-License-Identifier: CC0-1.0
"""Draws the example theme's pictures: a background for every system in art/bg/, named by the system's ES-DE name
(gba.png, megadrive.png ...) as theme.txt's background.system pattern asks, plain.png for the other screens, one
icon a system in art/icons/, and the Shelf's cartridge frame, art/frames/cart.png, its cover window at
FRAME_COVER. Everything is made from numbers alone, so the pictures carry no one else's rights.
Python 3 standard library only; the same files every run.

  python3 make_art.py"""
import colorsys
import math
import os
import struct
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
BG_W, BG_H = 480, 360  # small: smooth gradients scale up without showing it
ICON = 256
FRAME_W, FRAME_H = 240, 300
FRAME_COVER = (28, 56, 184, 208)  # x y w h of the cover window in the frame (theme.txt's frame._default.cover)
INK = (0xf4, 0xec, 0xe0)

# Each system's key, its ES-DE name (the background's file name) and its icon's shape.
SYSTEMS = [
    ("GBA", "gba", "handheld"), ("GBC", "gbc", "handheld"), ("GB", "gb", "handheld"), ("SGB", "sgb", "controller"),
    ("NES", "nes", "controller"), ("SNES", "snes", "controller"), ("N64", "n64", "controller"),
    ("MD", "megadrive", "controller"), ("SMS", "mastersystem", "controller"), ("GG", "gamegear", "handheld"),
    ("SG1000", "sg-1000", "controller"), ("SEGACD", "segacd", "disc"), ("32X", "sega32x", "controller"),
    ("DC", "dreamcast", "disc"), ("PS", "psx", "disc"), ("PSP", "psp", "handheld"), ("PCE", "pcengine", "controller"),
    ("ARCADE", "arcade", "stick"), ("NEOGEO", "neogeo", "stick"), ("NGP", "ngp", "handheld"),
    ("NGPC", "ngpc", "handheld"), ("WSC", "wonderswancolor", "handheld"), ("WS", "wonderswan", "handheld"),
    ("SUPA", "supervision", "handheld"), ("A2600", "atari2600", "controller"),
    ("LYNX", "atarilynx", "handheld"), ("PKM", "pokemini", "handheld"),
    ("PICO8", "pico8", "cube"), ("PORTS", "ports", "stick"),
]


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


def hsl(h, s, l):
    return tuple(v * 255 for v in colorsys.hls_to_rgb(h, l, s))


def mix(a, b, t):
    return tuple(x + (y - x) * t for x, y in zip(a, b))


def background(hue):
    """A dark vertical gradient in the hue, with one soft circle of it lighter at the top right."""
    top, bottom, glow = hsl(hue, 0.45, 0.16), hsl(hue, 0.40, 0.07), hsl(hue, 0.55, 0.30)
    rows = []
    for y in range(BG_H):
        row = bytearray()
        for x in range(BG_W):
            c = mix(top, bottom, y / (BG_H - 1))
            d = math.hypot(x - 0.8 * BG_W, y - 0.25 * BG_H) / (0.45 * BG_H)
            if d < 1:
                c = mix(c, glow, 0.5 * (1 - d) ** 2)
            row += bytes(int(v + 0.5) for v in c)
        rows.append(bytes(row))
    return rows


# Icon shapes as signed distances in pixels (negative inside), on a 256-pixel square.
def box(x, y, cx, cy, hw, hh, r):
    qx, qy = abs(x - cx) - hw + r, abs(y - cy) - hh + r
    return math.hypot(max(qx, 0), max(qy, 0)) + min(max(qx, qy), 0) - r


def circle(x, y, cx, cy, r):
    return math.hypot(x - cx, y - cy) - r


def cut(a, b):
    return max(a, -b)


def join(*ds):
    return min(ds)


def cross(x, y, cx, cy, arm, thick):
    return join(box(x, y, cx, cy, arm, thick, 3), box(x, y, cx, cy, thick, arm, 3))


def rot(x, y, a):
    dx, dy = x - 128, y - 128
    return 128 + dx * math.cos(a) - dy * math.sin(a), 128 + dx * math.sin(a) + dy * math.cos(a)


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


def icon(shape):
    rows = []
    for y in range(ICON):
        row = bytearray()
        for x in range(ICON):
            a = min(1.0, max(0.0, 0.5 - shape(x + 0.5, y + 0.5)))  # one pixel of anti-aliasing
            row += bytes(INK) + bytes((int(a * 255 + 0.5),))
        rows.append(bytes(row))
    return rows


def frame():
    """A cartridge in mid grey (a tint colours it): a rounded body with grip lines across its top, a darker window
    for the cover; the corners outside the body clear."""
    x0, y0, w, h = FRAME_COVER
    rows = []
    for y in range(FRAME_H):
        row = bytearray()
        for x in range(FRAME_W):
            a = min(1.0, max(0.0, 0.5 - box(x + 0.5, y + 0.5, FRAME_W / 2, FRAME_H / 2, FRAME_W / 2 - 2, FRAME_H / 2 - 2, 18)))
            grey = 0x90
            if 14 <= y < 44 and (y // 6) % 2 == 0 and 40 <= x < FRAME_W - 40:
                grey = 0x78  # the grip lines
            if x0 - 4 <= x < x0 + w + 4 and y0 - 4 <= y < y0 + h + 4:
                grey = 0x50  # the window's rim
            row += bytes((grey, grey, grey, int(a * 255 + 0.5)))
        rows.append(bytes(row))
    return rows


def write(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as fh:
        fh.write(data)


def main():
    write(os.path.join(HERE, "art", "bg", "plain.png"), png(BG_W, BG_H, background(0.08), False))
    icons = {}
    for i, (key, name, shape) in enumerate(SYSTEMS):
        write(os.path.join(HERE, "art", "bg", name + ".png"), png(BG_W, BG_H, background(i / len(SYSTEMS)), False))
        if shape not in icons:
            icons[shape] = png(ICON, ICON, icon(SHAPES[shape]), True)
        write(os.path.join(HERE, "art", "icons", key.lower() + ".png"), icons[shape])
    write(os.path.join(HERE, "art", "icons", "_settings.png"), png(ICON, ICON, icon(SHAPES["gear"]), True))
    write(os.path.join(HERE, "art", "frames", "cart.png"), png(FRAME_W, FRAME_H, frame(), True))


if __name__ == "__main__":
    main()
