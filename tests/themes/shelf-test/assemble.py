#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The Shelf test theme (never shipped): plain stand-in pictures drawn here (carts, a slot strip, a background and
placeholder frames) and theme.txt (beside this file), assembled into a source folder for the converter and the
device:

  python3 -I tests/themes/shelf-test/assemble.py [--launch zoom] [--stand-ins DIR]

Writes out/shelf-test/ (and with --launch zoom also out/shelf-test-zoom/: the same theme with the zoom launch). With
--stand-ins DIR the theme goes to DIR instead, named "Shelf stand-ins" (the tests and tests/layout_tour.py's
reference frames use it). Each frame's cover rectangle is the window it is drawn with, written into the assembled
theme.txt. Standard library only."""
import argparse
import os
import re
import shutil
import struct
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(HERE)))
OUT = os.path.join(ROOT, "out")


def fail(msg):
    print("assemble.py: " + msg, file=sys.stderr)
    sys.exit(1)


# ---- PNG ----

def png_write(path, w, h, px):
    """An RGBA PNG of px(x, y) -> (r, g, b, a)."""
    rows = b"".join(b"\0" + b"".join(bytes(px(x, y)) for x in range(w)) for y in range(h))

    def chunk(t, b):
        return struct.pack(">I", len(b)) + t + b + struct.pack(">I", zlib.crc32(t + b) & 0xFFFFFFFF)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as fh:
        fh.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) +
                 chunk(b"IDAT", zlib.compress(rows, 9)) + chunk(b"IEND", b""))


# ---- placeholders ----

def shape_px(w, h, inside, window, body, edge, well):
    """A cart-like picture: inside(x, y) its outline, a 4-pixel darker edge, a darker window (x, y, w, h)."""
    wx, wy, ww, wh = window

    def px(x, y):
        if not inside(x, y):
            return (0, 0, 0, 0)
        if not all(inside(x + dx, y + dy) for dx, dy in ((-4, 0), (4, 0), (0, -4), (0, 4))):
            return edge + (255,)
        if wx <= x < wx + ww and wy <= y < wy + wh:
            return well + (255,)
        if wx - 3 <= x < wx + ww + 3 and wy - 3 <= y < wy + wh + 3:
            return edge + (255,)
        return body + (255,)
    return px


def rounded(w, h, r):
    def inside(x, y):
        if not (0 <= x < w and 0 <= y < h):
            return False
        dx = max(r - x, 0, x - (w - 1 - r))
        dy = max(r - y, 0, y - (h - 1 - r))
        return dx * dx + dy * dy <= r * r
    return inside


def placeholders(out):
    """The placeholder frames and label: each plainly a stand-in (flat colours, a cart's outline, its window darker).
    Returns {system: (file, cover rectangle)}."""
    made = {}
    # SNES: a wide grey cart, ridges along its top, the label window across its face.
    w, h, win = 360, 250, (36, 30, 288, 160)
    base = rounded(w, h, 18)

    def snes(x, y):
        return base(x, y) and not (y < 12 and 120 <= x < 240)
    px = shape_px(w, h, snes, win, (0xa8, 0xa8, 0xb0), (0x6a, 0x6a, 0x72), (0x58, 0x58, 0x60))
    png_write(os.path.join(out, "frames/snes.png"), w, h, lambda x, y: (0x90, 0x90, 0x98, 255) if 200 < y < 236 and x % 24 < 12 and 60 < x < 300 and base(x, y) else px(x, y))
    made["SNES"] = ("frames/snes.png", win)
    # N64: a dark cart with shoulders, the label window high on its face.
    w, h, win = 320, 260, (50, 40, 220, 160)
    base = rounded(w, h, 14)

    def n64(x, y):
        return base(x, y) and not (y < 30 and (x < 30 or x >= w - 30))
    png_write(os.path.join(out, "frames/n64.png"), w, h, shape_px(w, h, n64, win, (0x48, 0x48, 0x50), (0x26, 0x26, 0x2c), (0x30, 0x30, 0x36)))
    made["N64"] = ("frames/n64.png", win)
    # Folders: a card with a tab.
    w, h, win = 300, 220, (20, 44, 260, 156)
    base = rounded(w, h, 10)

    def folder(x, y):
        return base(x, y) and (y >= 24 or 0 <= x < 120)
    png_write(os.path.join(out, "frames/folder.png"), w, h, shape_px(w, h, folder, win, (0xc8, 0xa4, 0x6a), (0x8a, 0x6a, 0x3a), (0x6e, 0x54, 0x2e)))
    made["_folder"] = ("frames/folder.png", win)
    # PSP: a disc case with a round window. The mask (its alpha: where the cover shows) is the window's circle with a
    # soft 1-pixel edge; the overlay (drawn over the cover) rings the window and lays a shine across it.
    w, h, win = 280, 300, (40, 50, 200, 200)
    cx, cy, rad = 140, 150, 100
    base = rounded(w, h, 24)
    png_write(os.path.join(out, "frames/psp.png"), w, h, shape_px(w, h, base, win, (0x3a, 0x3e, 0x48), (0x1c, 0x1e, 0x24), (0x24, 0x26, 0x2c)))

    def mask(x, y):
        d = ((x + 0.5 - cx) ** 2 + (y + 0.5 - cy) ** 2) ** 0.5
        return (255, 255, 255, max(0, min(255, round((rad + 0.5 - d) * 255))))
    png_write(os.path.join(out, "frames/psp-mask.png"), w, h, mask)

    def over(x, y):
        d2 = (x + 0.5 - cx) ** 2 + (y + 0.5 - cy) ** 2
        if d2 > (rad + 1) ** 2:
            return (0, 0, 0, 0)
        if d2 > (rad - 5) ** 2:
            return (0x10, 0x12, 0x16, 255)
        if 0 <= (x - cx) + (y - cy) + 70 < 26:
            return (255, 255, 255, 70)
        return (0, 0, 0, 0)
    png_write(os.path.join(out, "frames/psp-overlay.png"), w, h, over)
    made["PSP"] = ("frames/psp.png", win)
    # SNES's default label: a light card with a coloured band (scaled to fill the cover window).
    png_write(os.path.join(out, "frames/snes-label.png"), 240, 135,
              lambda x, y: (0x50, 0x3c, 0x8c, 255) if 18 <= y < 40 else (0x32, 0x28, 0x5a, 255) if x < 6 or x >= 234 or y < 6 or y >= 129
              else (0xe8, 0xe4, 0xf0, 255))
    return made


def carts(out):
    """The GBA, GB and GBC carts, the slot strips and the background: plain shapes in flat colours. Returns {system:
    (file, cover rectangle)}."""
    made = {}
    body, edge, well = (0x9c, 0x9c, 0xa4), (0x5e, 0x5e, 0x66), (0x8d, 0x8d, 0x90)
    # GBA: a wide cart with a step down at each top corner, the label window across its face.
    w, h, win = 340, 200, (40, 44, 260, 124)
    base = rounded(w, h, 14)

    def gba(x, y):
        return base(x, y) and not (y < 16 and (x < 60 or x >= w - 60))
    png_write(os.path.join(out, "frames/gba.png"), w, h, shape_px(w, h, gba, win, body, edge, well))
    made["GBA"] = ("frames/gba.png", win)
    # GB and GBC: tall carts with a ribbed band across the top, the label window under it.
    w, h = 300, 320
    base = rounded(w, h, 12)
    for sysk, win in (("GB", (34, 84, 232, 204)), ("GBC", (34, 96, 232, 192))):
        px = shape_px(w, h, base, win, body, edge, well)

        def tall(x, y, px=px):
            return (0x84, 0x84, 0x8c, 255) if 20 <= y < 56 and 40 <= x < 260 and x % 16 < 8 else px(x, y)
        name = f"frames/{sysk.lower()}.png"
        png_write(os.path.join(out, name), w, h, tall)
        made[sysk] = (name, win)
    # The slot: a dark strip as wide as the screen. Its back fills the mouth; its front leaves the mouth open for the
    # cart going in; plugged, the mouth shows the seated cart's edge.
    for kind in ("back", "front", "plugged"):
        def strip(x, y, kind=kind):
            mouth = 200 <= x < 520 and 8 <= y < 40
            if kind == "back":
                return (0x10, 0x10, 0x12, 255)
            if mouth:
                return (0x5a, 0x5a, 0x62, 255) if kind == "plugged" else (0, 0, 0, 0)
            return (0x30, 0x30, 0x34, 255)
        png_write(os.path.join(out, f"frames/slot-{kind}.png"), 720, 48, strip)
    # The background: a dark gradient.
    png_write(os.path.join(out, "art/background.png"), 720, 480, lambda x, y: (0x30 + y // 16, 0x24 + y // 24, 0x18 + x // 48, 255))
    return made


# ---- the theme ----

def theme_text(covers, launch, name):
    """theme.txt with the drawn frames' cover rectangles, and the launch motion and name of the variant."""
    with open(os.path.join(HERE, "theme.txt")) as fh:
        text = fh.read()
    for sysk, rect in covers.items():
        line = f"frame.{sysk}.cover = " + " ".join(str(v) for v in rect)
        text, n = re.subn(rf"^frame\.{re.escape(sysk)}\.cover = .*$", line, text, flags=re.M)
        if n != 1:
            fail(f"theme.txt: frame.{sysk}.cover not found once")
    if launch:
        text, n = re.subn(r"^shelf\.launch = .*$", f"shelf.launch = {launch}", text, flags=re.M)
        text, m = re.subn(r"^theme\.name = .*$", f"theme.name = {name}", text, flags=re.M)
        if n != 1 or m != 1:
            fail("theme.txt: shelf.launch or theme.name not found once")
    return text


def assemble(out, launch, name):
    """The theme drawn into out (made afresh)."""
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)
    covers = {k: v[1] for k, v in carts(out).items()}
    covers.update({k: v[1] for k, v in placeholders(out).items()})
    with open(os.path.join(out, "theme.txt"), "w") as fh:
        fh.write(theme_text(covers, launch, name))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--launch", choices=["zoom"], help="also out/shelf-test-zoom/: the zoom launch")
    ap.add_argument("--stand-ins", dest="stand", metavar="DIR", help="the theme into DIR, named Shelf stand-ins")
    a = ap.parse_args()
    if a.stand:
        assemble(a.stand, None, None)
        path = os.path.join(a.stand, "theme.txt")
        with open(path) as fh:
            text = fh.read()
        with open(path, "w") as fh:
            fh.write(text.replace("theme.name = Shelf test", "theme.name = Shelf stand-ins"))
        print(f"wrote {a.stand}/")
        return
    variants = [("shelf-test", None, None)]
    if a.launch:
        variants.append(("shelf-test-zoom", a.launch, "Shelf test zoom"))
    for folder, launch, name in variants:
        out = os.path.join(OUT, folder)
        assemble(out, launch, name)
        print(f"wrote {os.path.relpath(out, ROOT)}/")


if __name__ == "__main__":
    main()
