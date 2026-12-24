#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The per-system background test themes (never shipped), assembled into source folders for the converter and the
device:

  python3 -I tests/themes/bgsys/assemble.py [--light] [--out DIR]

Writes DIR/bgsys-row/ (the row home view and the Shelf with Flip and the opening zoom: the Shelf test theme,
tests/themes/shelf-test, with row.txt beside this file added) and DIR/bgsys-art/ (the artwork home view and List +
preview: art.txt), DIR out/bgsys/ by default. Each system's background is drawn here: a dark gradient in the system's
own hue with rings; the home's icons are the menu's own (art/icons/icons.py). By default every system has a picture,
800x600 with a fine grain, so a pack holds them about as large as photos (for real read and fade times); with
--light (the layout tour's reference frames) only six systems have one, small and plain. Standard library only."""
import argparse
import importlib.util
import os
import re
import shutil
import struct
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(HERE)))
sys.path.insert(0, os.path.join(ROOT, "art", "icons"))
import icons  # noqa: E402  (the menu's own icons)

# The systems of the menu's list (src/core/systems.h) and ES-DE's theme names (tools/themec/keys.h TK_SYSTEM_THEMES).
SYSTEMS = [("GBA", "gba"), ("GBC", "gbc"), ("GB", "gb"), ("SGB", "sgb"), ("NES", "nes"), ("SNES", "snes"), ("N64", "n64"),
           ("MD", "megadrive"), ("SMS", "mastersystem"), ("GG", "gamegear"), ("SG1000", "sg-1000"), ("SEGACD", "segacd"),
           ("32X", "sega32x"), ("DC", "dreamcast"), ("PS", "psx"), ("PSP", "psp"), ("PCE", "pcengine"),
           ("ARCADE", "arcade"), ("NEOGEO", "neogeo"), ("NGP", "ngp"), ("NGPC", "ngpc"), ("WSC", "wonderswancolor"),
           ("WS", "wonderswan"), ("SUPA", "supervision"), ("A2600", "atari2600"), ("LYNX", "atarilynx"), ("PKM", "pokemini"),
           ("PICO8", "pico8"), ("PORTS", "ports")]
# --light: the systems with a picture (the others show the theme's own background).
LIGHT = ("GBA", "GB", "NES", "SNES", "PS", "MD")


def fail(msg):
    print("assemble.py: " + msg, file=sys.stderr)
    sys.exit(1)


def png_rows(path, w, h, rows, alpha=False):
    """A PNG from rows(y) -> bytes of one row (RGB, or RGBA with alpha)."""
    def chunk(t, b):
        return struct.pack(">I", len(b)) + t + b + struct.pack(">I", zlib.crc32(t + b) & 0xFFFFFFFF)
    raw = b"".join(b"\0" + rows(y) for y in range(h))
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as fh:
        fh.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6 if alpha else 2, 0, 0, 0)) +
                 chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))


def hue(i, n):
    """A dark colour for system i of n: its hue round the wheel, at most 64 a channel (light text reads on it)."""
    h = i * 6.0 / n
    k = int(h) % 6
    f = h - int(h)
    v = [(1, f, 0), (1 - f, 1, 0), (0, 1, f), (0, 1 - f, 1), (f, 0, 1), (1, 0, 1 - f)][k]
    return tuple(int(14 + 50 * c) for c in v)


def background(path, w, h, colour, seed, grain):
    """A system's background: its colour fading darker down and right, two rings round a point off the middle, and a
    fine grain (grain: as photos are, so LZ4 in the pack keeps them about as large)."""
    cx, cy = w * (0.3 + 0.4 * ((seed * 37) % 10) / 10), h * (0.35 + 0.3 * ((seed * 53) % 10) / 10)
    r1, r2 = 0.22 * h, 0.38 * h

    def rows(y):
        out = bytearray(w * 3)
        dy2 = (y - cy) ** 2
        for x in range(w):
            d = ((x - cx) ** 2 + dy2) ** 0.5
            shade = 1.0 - 0.45 * (x / w + y / h) / 2
            if abs(d - r1) < 6 or abs(d - r2) < 3:
                shade += 0.35
            g = (x * 73856093 ^ y * 19349663 ^ seed * 83492791) * 2654435761 if grain else 0
            o = 3 * x
            out[o] = max(0, min(255, int(colour[0] * shade) + ((g >> 8 & 31) - 16 if grain else 0)))
            out[o + 1] = max(0, min(255, int(colour[1] * shade) + ((g >> 16 & 31) - 16 if grain else 0)))
            out[o + 2] = max(0, min(255, int(colour[2] * shade) + ((g >> 24 & 31) - 16 if grain else 0)))
        return bytes(out)
    png_rows(path, w, h, rows)


def icon(path, key, size, colour):
    """The menu's own icon of key, its shapes at 4/5 of size, in colour (as Pixel's and Cart's)."""
    shapes = dict(icons.ICONS).get(key)
    if not shapes:
        fail(f"no menu icon {key}")
    n = size * 4 // 5
    cov = icons.render(shapes(), n)
    at = (size - n) // 2

    def rows(y):
        out = bytearray(size * 4)
        if at <= y < at + n:
            for x in range(n):
                a = cov[(y - at) * n + x] * 17
                if a:
                    o = (at + x) * 4
                    out[o:o + 4] = bytes(colour) + bytes([a])
        return bytes(out)
    png_rows(path, size, size, rows, alpha=True)


def stripe(path, w, h, colour):
    """An artwork stripe: the system's colour, lighter at the top, a band across its middle."""
    def rows(y):
        s = 1.4 - 0.8 * y / h + (0.5 if abs(y - h // 2) < h // 20 else 0)
        c = bytes(max(0, min(255, int(v * s))) for v in colour)
        return c * w
    png_rows(path, w, h, rows)


def shelf_test():
    """tests/themes/shelf-test/assemble.py as a module (its frames, slot strips and theme text)."""
    path = os.path.join(ROOT, "tests", "themes", "shelf-test", "assemble.py")
    spec = importlib.util.spec_from_file_location("shelf_test_assemble", path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def backgrounds(out, light, name_of):
    """Every system's background (--light: LIGHT's), under art/bg/ by name_of(key, theme)."""
    w, h = (200, 150) if light else (800, 600)
    for i, (key, theme) in enumerate(SYSTEMS):
        if light and key not in LIGHT:
            continue
        background(os.path.join(out, "art", "bg", name_of(key, theme) + ".png"), w, h, hue(i, len(SYSTEMS)), i + 1, not light)


def row_theme(out, light):
    st = shelf_test()
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)
    covers = {k: v[1] for k, v in st.carts(out).items()}
    covers.update({k: v[1] for k, v in st.placeholders(out).items()})
    text = st.theme_text(covers, None, None)
    for pattern, line in ((r"^theme\.name = .*$", "theme.name = Backgrounds (row)"),
                          (r"^theme\.credits\.1 = .*$", "theme.credits.1 = Frames, slot, backgrounds: drawn by assemble.py; icons: the menu's own"),
                          (r"^theme\.description = .*$", "theme.description = Per-system backgrounds on the row home view and the Shelf, for testing."),
                          (r"^view\.home = .*\n", ""), (r"^background\.dim = .*$", "background.dim = 0.4")):
        text, n = re.subn(pattern, line, text, count=1, flags=re.M)
        if n != 1:
            fail(f"shelf-test theme.txt: {pattern} not found once")
    text = re.sub(r"\A(#.*\n)+", "# Per-system backgrounds (row): a test theme, never shipped. tests/themes/bgsys/assemble.py writes it.\n", text)
    with open(os.path.join(HERE, "row.txt")) as fh:
        extra = fh.read()
    head, _, sized = extra.partition("[size 720x720]")
    keys = "".join(f"icon.{k} = art/icons/{k}.png\n" for k, _ in SYSTEMS) + "icon._settings = art/icons/_settings.png\n"
    keys += "icon._default = art/icons/_fallback.png\n"
    # The theme's sections start at its first [size]: the row's keys go before it, 720x720's into its own section.
    first = text.index("\n[size ")
    text = text[:first] + "\n" + head.rstrip() + "\n" + keys + text[first:]
    text = re.sub(r"(\[size 720x720\]\n)", lambda m: m.group(1) + sized.strip() + "\n", text, count=1)
    with open(os.path.join(out, "theme.txt"), "w") as fh:
        fh.write(text)
    for k, _ in SYSTEMS:
        icon(os.path.join(out, "art", "icons", k + ".png"), k, 160, (0xF4, 0xED, 0xE4))
    for k in ("_settings", "_fallback"):
        icon(os.path.join(out, "art", "icons", k + ".png"), k, 160, (0xF4, 0xED, 0xE4))
    backgrounds(out, light, lambda key, theme: key)
    w, h = (200, 150) if light else (800, 600)
    background(os.path.join(out, "art", "bg", "home-snes.png"), w, h, (70, 20, 60), 91, not light)
    background(os.path.join(out, "art", "bg", "settings.png"), w, h, (40, 40, 44), 92, not light)
    for i, (key, _) in enumerate(SYSTEMS):  # square pictures for 720x720 (the rest show the theme's own there)
        if key in ("GBA", "SNES"):
            background(os.path.join(out, "art", "bg", "square", key + ".png"), 180, 180, hue(i + 3, len(SYSTEMS)), 50 + i, False)


def art_theme(out, light):
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)
    with open(os.path.join(HERE, "art.txt")) as fh:
        text = fh.read()
    text += "\n# The stripes: each system's own colour.\n"
    text += "".join(f"home.art.{k} = art/stripes/{k}.png\n" for k, _ in SYSTEMS)
    text += "home.art._settings = art/stripes/_settings.png\nhome.art._default = art/stripes/_settings.png\n"
    with open(os.path.join(out, "theme.txt"), "w") as fh:
        fh.write(text)
    sw, sh = (60, 180) if light else (120, 360)
    for i, (key, _) in enumerate(SYSTEMS):
        stripe(os.path.join(out, "art", "stripes", key + ".png"), sw, sh, hue(i, len(SYSTEMS)))
    stripe(os.path.join(out, "art", "stripes", "_settings.png"), sw, sh, (50, 50, 56))
    backgrounds(out, light, lambda key, theme: theme)
    background(os.path.join(out, "art", "bg", "plain.png"), 200, 150, (30, 32, 40), 99, False)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--light", action="store_true", help="six systems' pictures, small and plain (the layout tour)")
    ap.add_argument("--out", default=os.path.join(ROOT, "out", "bgsys"), help="the folder for bgsys-row/ and bgsys-art/")
    a = ap.parse_args()
    row_theme(os.path.join(a.out, "bgsys-row"), a.light)
    art_theme(os.path.join(a.out, "bgsys-art"), a.light)
    print(f"wrote {a.out}/bgsys-row/ and {a.out}/bgsys-art/")


if __name__ == "__main__":
    main()
