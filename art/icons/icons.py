#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""PaperPlane system icons: the source art, and the generator for src/features/icons_data.h.

Original artwork, GPL-3.0-or-later like the rest of this repository (LICENSE): plain silhouettes of generic machines,
built from a few shapes on a 64 x 64 grid, added or cut out to show the background. No console logo, brand name or
product photo is used or traced. Style: one colour (the menu draws them in the text colour), about 4 units of margin,
cut-outs at least 3 units wide, a gap of about 2 units between parts; colour machines show three dots in their screen.

Output: one set per size in PP_ICON_SIZES (src/features/icons.h), each drawn from the shapes' coordinates, never
resampled: 4 x 4 samples per pixel, 4-bit coverage, run-length coded ((length - 1) << 4 | coverage, row after row).
Pure Python, so the bytes are the same on every machine.

  python3 -I art/icons/icons.py                  # writes src/features/icons_data.h
  python3 -I art/icons/icons.py --check          # exit 1 if src/features/icons_data.h is not up to date
  python3 -I art/icons/icons.py --preview F.png  # a contact sheet, white on the menu's colours
"""
import math
import os
import re
import struct
import sys
import zlib

SIZE = 64  # the shapes' grid, and the small set's size
SUB = 4  # samples per pixel along each axis
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
OUT = os.path.join(ROOT, "src", "features", "icons_data.h")
sys.path.insert(0, os.path.join(ROOT, "scripts"))
import systems_list  # noqa: E402  the chips' lists of systems (src/core/systems.h)


def set_sizes():
    """Every set's size: PP_ICON_SIZES in src/features/icons.h, smallest first, the first SIZE."""
    with open(os.path.join(ROOT, "src", "features", "icons.h")) as fh:
        m = re.search(r"^#define PP_ICON_SIZES ([0-9, ]+)$", fh.read(), re.M)
    if not m:
        sys.exit("src/features/icons.h: no #define PP_ICON_SIZES")
    sizes = [int(v) for v in m.group(1).split(",")]
    if sizes[0] != SIZE or sizes != sorted(set(sizes)):
        sys.exit(f"src/features/icons.h: PP_ICON_SIZES must start at {SIZE} and grow")
    return sizes


SIZES = set_sizes()


# ---- shapes: each is (bounding box, inside test) ----

def rrect(x0, y0, x1, y1, r=0.0):
    r = min(r, (x1 - x0) / 2, (y1 - y0) / 2)

    def inside(x, y):
        if x < x0 or x > x1 or y < y0 or y > y1:
            return False
        cx = min(max(x, x0 + r), x1 - r)
        cy = min(max(y, y0 + r), y1 - r)
        return (x - cx) ** 2 + (y - cy) ** 2 <= r * r + 1e-9
    return (x0, y0, x1, y1), inside


def circle(cx, cy, r):
    return (cx - r, cy - r, cx + r, cy + r), lambda x, y: (x - cx) ** 2 + (y - cy) ** 2 <= r * r


def ellipse(cx, cy, rx, ry):
    return (cx - rx, cy - ry, cx + rx, cy + ry), lambda x, y: ((x - cx) / rx) ** 2 + ((y - cy) / ry) ** 2 <= 1.0


def capsule(x0, y0, x1, y1, r):
    """A line from (x0, y0) to (x1, y1), r wide on each side, with round ends."""
    dx, dy = x1 - x0, y1 - y0
    ll = dx * dx + dy * dy

    def inside(x, y):
        t = 0.0 if ll == 0 else max(0.0, min(1.0, ((x - x0) * dx + (y - y0) * dy) / ll))
        px, py = x0 + t * dx, y0 + t * dy
        return (x - px) ** 2 + (y - py) ** 2 <= r * r
    return (min(x0, x1) - r, min(y0, y1) - r, max(x0, x1) + r, max(y0, y1) + r), inside


def poly(points):
    xs = [p[0] for p in points]
    ys = [p[1] for p in points]

    def inside(x, y):
        c = False
        n = len(points)
        for i in range(n):
            ax, ay = points[i]
            bx, by = points[(i + 1) % n]
            if (ay > y) != (by > y) and x < ax + (y - ay) * (bx - ax) / (by - ay):
                c = not c
        return c
    return (min(xs), min(ys), max(xs), max(ys)), inside


def add(shape):
    return (True, shape)


def cut(shape):
    return (False, shape)


# ---- parts used by several icons ----

def dpad(cx, cy, arm=10.0, w=3.6):
    """A cross, cut out."""
    h = arm / 2
    return [cut(rrect(cx - h, cy - w / 2, cx + h, cy + w / 2, 0.6)),
            cut(rrect(cx - w / 2, cy - h, cx + w / 2, cy + h, 0.6))]


def buttons(pairs, r=2.6):
    return [cut(circle(x, y, r)) for x, y in pairs]


def colour_dots(cx, cy, step=6.0, r=1.9):
    """Three dots in a screen: this machine has a colour screen."""
    return [add(circle(cx + i * step, cy, r)) for i in (-1, 0, 1)]


def ring(cx, cy, r_out, r_in):
    return [add(circle(cx, cy, r_out)), cut(circle(cx, cy, r_in))]


def gap(shape):
    """Cuts a margin before a part is added on top of another."""
    return cut(shape)


# ---- the icons, by system folder (src/core/systems.c) ----

def gba():
    # Handheld held sideways: wide body, shoulder buttons, screen in the middle.
    return ([add(rrect(9, 14, 25, 22, 3)), add(rrect(39, 14, 55, 22, 3)),
             add(rrect(3, 17, 61, 50, 11)),
             cut(rrect(20, 22, 44, 42, 2))]
            + dpad(12, 33, 10) + buttons([(50.5, 36), (55.5, 30.5)]))


def gb():
    # Upright handheld: screen in a frame at the top, speaker lines at the bottom right.
    return ([add(rrect(14, 4, 50, 60, 5)),
             cut(rrect(18, 8, 46, 31, 3)), add(rrect(21, 11, 43, 28, 1.5))]
            + dpad(23, 42.5, 10) + buttons([(38.5, 45), (44, 40.5)], 2.5)
            + [cut(capsule(25.5, 53, 28.5, 53, 1.1)), cut(capsule(31.5, 53, 34.5, 53, 1.1))]
            + [cut(capsule(40 + i * 3, 57, 43 + i * 3, 53, 0.9)) for i in range(2)])


def gbc():
    # Upright handheld, smaller, colour screen.
    return ([add(rrect(15, 6, 49, 58, 6)),
             cut(rrect(19, 10, 45, 31, 2.5))]
            + colour_dots(32, 20.5)
            + dpad(24, 43, 10) + buttons([(39.5, 45.5), (44.5, 40.5)], 2.5)
            + [cut(capsule(28.5, 53, 35.5, 53, 1.1))])


def sgb():
    # A television with a small upright handheld on its screen: handheld games on the TV.
    return ([add(rrect(3, 9, 61, 51, 6)), add(rrect(22, 51, 42, 57, 1.5)),
             cut(rrect(8, 14, 56, 46, 4)),
             add(rrect(25, 18, 39, 43, 2)), cut(rrect(27.5, 20.5, 36.5, 29, 1)),
             cut(circle(29.5, 36, 1.8)), cut(circle(34.5, 37.5, 1.8))])


def nes():
    # Boxy home console: a raised top, a slot and two controller ports in front.
    return ([add(rrect(9, 15, 55, 23, 2)), add(rrect(3, 21, 61, 49, 3)),
             cut(rrect(3, 21, 61, 23, 0)),
             cut(rrect(9, 35, 31, 39, 1)),
             cut(rrect(37, 34, 44, 42, 1)), cut(rrect(48, 34, 55, 42, 1)),
             cut(rrect(9, 43, 18, 45, 0.8))])


def pad_with_four():
    """A rounded gamepad with a d-pad and four buttons in a diamond."""
    return ([add(rrect(9, 18, 23, 26, 3)), add(rrect(41, 18, 55, 26, 3)),
             add(capsule(18, 36, 46, 36, 14))]
            + dpad(17.5, 36, 10.5)
            + buttons([(47, 30.5), (47, 41.5), (41.5, 36), (52.5, 36)], 2.7)
            + [cut(capsule(27, 40, 29.5, 37.5, 1.1)), cut(capsule(33, 40, 35.5, 37.5, 1.1))])


def snes():
    return pad_with_four()


def n64():
    # A gamepad with three handles: a wide top, d-pad on the left, a stick on the middle handle,
    # buttons on the right.
    return ([add(rrect(4, 12, 60, 33, 10)),
             add(capsule(12.5, 26, 11, 52, 6.5)), add(capsule(32, 28, 32, 54, 6)),
             add(capsule(51.5, 26, 53, 52, 6.5))]
            + dpad(14, 22.5, 10, 3.4)
            + [cut(circle(32, 39, 4.2)), add(circle(32, 39, 2.4)), cut(circle(32, 21, 1.7))]
            + buttons([(44.5, 26), (50.5, 20.5)], 2.6))


def md():
    # Crescent gamepad with three buttons in a slanting row.
    # Centred top to bottom in the box.
    return ([add(ellipse(32, 33, 29, 17)), cut(ellipse(32, 56, 13, 9))]
            + dpad(16, 31, 10.5)
            + buttons([(41, 36.5), (48, 33), (55, 29.5)], 3)
            + [cut(capsule(29, 24, 35, 24, 1.2))])


def sms():
    # Rectangular gamepad with a cord. Centred top to bottom, cord included.
    return ([add(capsule(32, 28, 32, 18, 1.6)), add(capsule(32, 18, 41, 12, 1.6)),
             add(rrect(5, 27, 59, 53, 4))]
            + dpad(17, 40, 11) + buttons([(42, 40), (51, 40)], 3.6))


def gg():
    # Wide handheld with round ends and a large screen.
    return ([add(capsule(17, 34, 47, 34, 15.5)),
             cut(rrect(20.5, 22, 43.5, 46, 2.5))]
            + dpad(11, 34, 9.5, 3.4) + buttons([(50.5, 38), (56, 32)], 2.5))


def sg1000():
    # A joystick: ball, stick and a base with a fire button.
    return ([add(rrect(9, 41, 55, 57, 4)), add(circle(46.5, 38.5, 3.5)),
             cut(rrect(15, 48, 29, 51, 1)),
             add(capsule(30, 41, 30, 20, 3)), add(circle(30, 16, 8.5))])


def segacd():
    # A disc above a flat console.
    return ([add(rrect(5, 41, 59, 57, 3)), cut(rrect(11, 47, 37, 50, 1)), cut(circle(51, 49, 2.2)),
             gap(circle(32, 22, 19.5)), add(circle(32, 22, 17)), cut(circle(32, 22, 5))])


def x32():
    # An add-on that plugs into the top of a console: two blocks, with vents on the upper one.
    return ([add(rrect(5, 41, 59, 57, 3)), cut(rrect(11, 48, 31, 51, 1)),
             gap(rrect(23, 31, 41, 41, 0)),
             add(rrect(25, 30, 39, 41, 0)),
             add(rrect(13, 9, 51, 32, 5))]
            + [cut(capsule(20, y, 44, y, 1.1)) for y in (16, 21, 26)])


def dc():
    # A gamepad with a memory card standing in a slot at its top: the card's small screen shows.
    # A stick at the top left, a d-pad below it, four buttons on the right.
    return ([add(capsule(17, 24, 47, 24, 14)),
             add(capsule(14, 30, 11.5, 52, 7.5)), add(capsule(50, 30, 52.5, 52, 7.5)),
             cut(rrect(23.5, 6, 40.5, 31, 2)), add(rrect(26, 8.5, 38, 28.5, 1.5)),
             cut(rrect(28.5, 11, 35.5, 18, 1)),
             cut(circle(13.5, 22, 5.2)), add(circle(13.5, 22, 3.0))]
            + dpad(14, 39, 9.5, 3.3)
            + buttons([(50.5, 17.5), (50.5, 30.5), (44.5, 24), (56.5, 24)], 2.5))


def ps():
    # Disc console: a flat box with a round lid and two buttons.
    return ([add(rrect(3, 18, 61, 52, 5)),
             cut(circle(24, 35, 13)), add(circle(24, 35, 10.5)), cut(circle(24, 35, 2.6)),
             cut(circle(46, 27, 2.4)), cut(circle(54, 27, 2.4)),
             cut(rrect(41, 41, 57, 44, 1))])


def psp():
    # A wide handheld with a wide screen: a d-pad over a small stick on the left, four buttons on the right.
    return ([add(capsule(17, 32, 47, 32, 15)),
             cut(rrect(19.5, 23, 44.5, 41, 1.5)),
             cut(circle(10.5, 39, 2.6)), add(circle(10.5, 39, 1.2))]
            + dpad(10.5, 27.5, 8.5, 3.2)
            + buttons([(53, 24), (53, 33), (48.5, 28.5), (57.5, 28.5)], 1.9))


def pce():
    # A game card: a label and gold contacts at the bottom, a corner cut off.
    return ([add(rrect(13, 6, 51, 58, 4)), cut(poly([(41, 5), (52, 5), (52, 16)])),
             cut(rrect(18, 12, 46, 37, 2))]
            + [cut(rrect(18.5 + 6 * i, 45, 21.5 + 6 * i, 54, 0.5)) for i in range(5)])


def arcade():
    # An upright cabinet from the front: a sign, a screen, a stick and two buttons on a wider panel, a coin door.
    return [add(rrect(14, 4, 50, 60, 3)), cut(rrect(18, 8, 46, 13, 1)),
            cut(rrect(18, 17, 46, 35, 1.5)),
            cut(rrect(9, 37, 55, 48, 0)), add(rrect(10, 39, 54, 46, 2)),
            cut(circle(22, 42.5, 2.2)), cut(circle(37, 42.5, 1.9)), cut(circle(44, 42.5, 1.9)),
            cut(rrect(27, 51, 37, 57, 1))]


def neogeo():
    # A wide joystick panel: a ball-top stick on the left, four buttons in an arc.
    return ([add(rrect(3, 24, 61, 54, 5)), cut(circle(17, 40, 7.5)), add(circle(17, 40, 4.5)),
             cut(rrect(12.8, 15, 21.2, 38, 0)), add(rrect(15.4, 15, 18.6, 40, 0)), add(circle(17, 13, 6.5))]
            + buttons([(32, 42), (39, 36), (47, 34.5), (55, 36.5)], 2.9)
            + [cut(rrect(34, 48, 50, 50, 1))])


def a2600():
    # The wooden-front console: ribs across its top, six switches, a cartridge slot between them.
    return ([add(poly([(9, 16), (55, 16), (61, 44), (3, 44)])), add(rrect(3, 46, 61, 53, 2))]
            + [cut(rrect(12, y, 52, y + 2, 1)) for y in (20, 24.5)]
            + [cut(rrect(24, 31, 40, 39, 1.5))]
            + [cut(capsule(x, 33, x, 37, 1.6)) for x in (10.5, 15.5, 20.5, 43.5, 48.5, 53.5)])


def lynx():
    # A very wide handheld with a screen in the middle: a cross left, two pairs of buttons right.
    return ([add(rrect(1.5, 17, 62.5, 47, 10)), cut(rrect(18, 21, 44, 40, 2))]
            + dpad(10, 32, 10, 3.4)
            + buttons([(50, 25), (55.5, 28.5), (50, 39), (55.5, 35.5)], 2.1)
            + [cut(capsule(27, 43.5, 35, 43.5, 1.0))]
            + colour_dots(31, 30.5))


def ngp_body():
    """Small handheld held sideways, very round, with a clicking stick."""
    return ([add(rrect(3, 17, 61, 51, 16)),
             cut(rrect(20.5, 22, 43.5, 41, 2)),
             cut(circle(12.5, 34, 6)), add(circle(12.5, 34, 3.6))]
            + buttons([(50.5, 37), (55.5, 31)], 2.6))


def ngp():
    return ngp_body() + [cut(capsule(26, 46, 38, 46, 1.1))]


def ngpc():
    return ngp_body() + colour_dots(32, 31.5) + [cut(capsule(26, 46, 38, 46, 1.1))]


def wsc():
    # Handheld held sideways with buttons for both ways of holding it, colour screen.
    return ([add(rrect(3, 17, 61, 50, 7)),
             cut(rrect(18.5, 21, 45.5, 44, 2))]
            + colour_dots(32, 32.5)
            + buttons([(11, 28), (11, 39), (6.5, 33.5), (15.5, 33.5)], 2.0)
            + buttons([(52, 29), (56.5, 36.5)], 2.6)
            + [cut(rrect(26, 46, 38, 48, 0.8))])


def ws():
    # The same handheld with a one-colour screen.
    return ([add(rrect(3, 17, 61, 50, 7)),
             cut(rrect(18.5, 21, 45.5, 44, 2))]
            + buttons([(11, 28), (11, 39), (6.5, 33.5), (15.5, 33.5)], 2.0)
            + buttons([(52, 29), (56.5, 36.5)], 2.6)
            + [cut(rrect(26, 46, 38, 48, 0.8))])


def supa():
    # Wide handheld with a big square screen in a frame between its grips, a cross left, two buttons right.
    return ([add(rrect(2, 13, 62, 53, 11)),
             cut(rrect(18, 15, 46, 43, 2.5)), add(rrect(21, 18, 43, 40, 1.5))]
            + dpad(10.5, 33, 10)
            + buttons([(52, 36), (57, 30)], 2.4)
            + [cut(capsule(26.5, 48, 29.5, 48, 1.1)), cut(capsule(34.5, 48, 37.5, 48, 1.1))])


def pkm():
    # A tiny handheld on a key ring.
    return (ring(32, 10, 7.5, 4.5) + [add(rrect(30.4, 15, 33.6, 23, 0)),
                                      add(rrect(15, 21, 49, 58, 7)),
                                      cut(rrect(20, 26, 44, 41, 2)),
                                      cut(circle(25, 49.5, 3.2)), cut(circle(32, 49.5, 3.2)),
                                      cut(circle(39, 49.5, 3.2))])


def pico8():
    # A small computer: a monitor with a pixel heart, and a keyboard.
    heart = [".X.X.", "XXXXX", "XXXXX", ".XXX.", "..X.."]
    shapes = [add(rrect(10, 4, 54, 38, 4)), cut(rrect(15, 9, 49, 33, 2)),
              add(rrect(28, 38, 36, 44, 0)),
              add(poly([(8, 45), (56, 45), (61, 58), (3, 58)]))]
    for r, row in enumerate(heart):
        for c, ch in enumerate(row):
            if ch == "X":
                shapes.append(add(rrect(24.5 + c * 3, 12.5 + r * 3, 27.5 + c * 3, 15.5 + r * 3, 0)))
    for i in range(6):
        shapes.append(cut(rrect(12 + i * 7, 48, 16.5 + i * 7, 50.5, 0.5)))
    for i in range(5):
        shapes.append(cut(rrect(14 + i * 8, 53, 19.5 + i * 8, 55.5, 0.5)))
    return shapes


def ports_icon():
    # A game's box (Ports: games of every kind, PortMaster's): a case with its spine, a play sign on the front.
    return [add(rrect(12, 5, 52, 59, 3)), cut(rrect(18, 5, 21, 59, 0)),
            cut(poly([(29, 21), (29, 43), (46, 32)]))]


def settings_icon():
    # A gear.
    shapes = [add(circle(32, 32, 17))]
    for k in range(8):
        a = k * math.pi / 4
        c, s = math.cos(a), math.sin(a)
        pts = []
        for (u, v) in ((-4.2, 13), (4.2, 13), (3.2, 25), (-3.2, 25)):
            pts.append((32 + u * c - v * s, 32 + u * s + v * c))
        shapes.append(add(poly(pts)))
    shapes.append(cut(circle(32, 32, 7.5)))
    return shapes


def fallback():
    # A plain cartridge, for a system that has no icon of its own.
    return ([add(rrect(13, 5, 51, 59, 3)), cut(rrect(13, 4, 21, 10, 0)), cut(rrect(43, 4, 51, 10, 0)),
             cut(rrect(18, 13, 46, 38, 2))]
            + [cut(capsule(20, y, 44, y, 1.0)) for y in (45, 50, 55)])


def shift(shape, dx, dy):
    (x0, y0, x1, y1), inside = shape
    return (x0 + dx, y0 + dy, x1 + dx, y1 + dy), (lambda x, y: inside(x - dx, y - dy))


# Order: as on screen (src/core/systems.h, every chip's list), then the menu's own two. The key is the folder
# name. An icon goes into a build only if its chip's list has the system (guard, below).
ICONS = [
    ("GBA", gba), ("GBC", gbc), ("GB", gb), ("SGB", sgb), ("NES", nes), ("SNES", snes), ("N64", n64),
    ("MD", md), ("SMS", sms), ("GG", gg), ("SG1000", sg1000), ("SEGACD", segacd),
    ("32X", x32), ("DC", dc), ("PS", ps), ("PSP", psp), ("PCE", pce),
    ("ARCADE", arcade), ("NEOGEO", neogeo), ("NGP", ngp), ("NGPC", ngpc), ("WSC", wsc), ("WS", ws), ("SUPA", supa),
    ("A2600", a2600), ("LYNX", lynx), ("PKM", pkm),
    ("PICO8", pico8), ("PORTS", ports_icon), ("_settings", settings_icon), ("_fallback", fallback),
]


def chips_of(key):
    """The chips whose list (src/core/systems.h) has this system; every chip for the menu's icons (_settings ...)."""
    if key.startswith("_"):
        return list(systems_list.CHIPS)
    chips = [c for c in systems_list.CHIPS if key in systems_list.chip_systems(c)]
    if not chips:
        sys.exit(f"icon {key}: no chip's list in src/core/systems.h has that system")
    return chips


def guard(key):
    """None for an icon every chip has; else the #if for the chips that have it (PP_CHIP_<name>,
    src/core/systems.h): a chip whose list lacks a system has nothing of its icon."""
    chips = chips_of(key)
    if len(chips) == len(systems_list.CHIPS):
        return None
    return "#if " + " || ".join(f"defined(PP_CHIP_{c.upper()})" for c in chips)


# ---- raster ----

def render(shapes, size=SIZE):
    """Coverage 0..15 per pixel of a size x size icon, row by row: the shapes' 64-unit grid scaled
    to size, each sample tested at its place on that grid."""
    n = size * SUB
    u = n / SIZE  # samples per unit of the shapes' grid (4.0 at 64: the same numbers as before)
    grid = bytearray(n * n)
    for sign, ((x0, y0, x1, y1), inside) in shapes:
        sx0 = max(0, int(math.floor(x0 * u)))
        sy0 = max(0, int(math.floor(y0 * u)))
        sx1 = min(n - 1, int(math.ceil(x1 * u)))
        sy1 = min(n - 1, int(math.ceil(y1 * u)))
        v = 1 if sign else 0
        for sy in range(sy0, sy1 + 1):
            y = (sy + 0.5) / u
            row = sy * n
            for sx in range(sx0, sx1 + 1):
                if inside((sx + 0.5) / u, y):
                    grid[row + sx] = v
    out = bytearray(size * size)
    for py in range(size):
        for px in range(size):
            cov = 0
            for j in range(SUB):
                base = (py * SUB + j) * n + px * SUB
                cov += sum(grid[base:base + SUB])
            out[py * size + px] = (cov * 15 * 2 + SUB * SUB) // (SUB * SUB * 2)  # rounded
    return bytes(out)


def rle(pixels):
    out = bytearray()
    i = 0
    while i < len(pixels):
        v = pixels[i]
        j = i
        while j < len(pixels) and pixels[j] == v and j - i < 16:
            j += 1
        out.append(((j - i - 1) << 4) | v)
        i = j
    return bytes(out)


def unrle(data):
    out = bytearray()
    for b in data:
        out += bytes([b & 15]) * ((b >> 4) + 1)
    return bytes(out)


def icon_set(size, prefix, table_name, total):
    """One set: an array per icon, then the table of them, in ICONS' order. total[0]: RLE bytes."""
    lines, table = [], []
    for key, fn in ICONS:
        px = render(fn(), size)
        data = rle(px)
        assert unrle(data) == px
        total[0] += len(data)
        name = prefix + key.strip("_").lower()
        only = guard(key)
        if only:
            lines.append(only)
        lines.append(f"static const uint8_t {name}[{len(data)}] = {{")
        for k in range(0, len(data), 24):
            lines.append("\t" + ", ".join(f"0x{b:02x}" for b in data[k:k + 24]) + ",")
        lines.append("};")
        if only:
            lines.append("#endif")
            table.append(only)
        table.append(f'\t{{ "{key}", {name}, sizeof {name} }},')
        if only:
            table.append("#endif")
    lines += ["", f"static const struct pp_icon_rle {table_name}[PP_ICON_COUNT] = {{"]
    lines += table
    lines += ["};", ""]
    return lines


def header(totals=None):
    """src/features/icons_data.h's text; totals, if given, gets each set's RLE bytes."""
    names = ", ".join(str(n) for n in SIZES)
    lines = [
        "/* SPDX-License-Identifier: GPL-3.0-or-later */",
        "/* PaperPlane system icons. Generated by art/icons/icons.py from the shapes there: do not edit.",
        " * Original artwork. No console logo, brand name or product photo.",
        f" * One set of the same shapes per size, {names} px (PP_ICON_SIZES, src/features/icons.h). Each icon:",
        " * coverage 0-15, run-length coded row after row, one byte per run: (length - 1) << 4 | coverage.",
        " * Decoded by src/features/icons.c on first use. */",
        "#ifndef PP_ICONS_DATA_H",
        "#define PP_ICONS_DATA_H",
        "",
        "#include <stdint.h>",
        "#include \"systems.h\" /* this build's chip, PP_CHIP_<name>: the icons of its systems */",
        "",
        f"#define PP_ICON_SIZE {SIZE}",
        f"#define PP_ICON_SETS {len(SIZES)}",
        f"#define PP_ICON_MAX_SIZE {SIZES[-1]}",
        f"#define PP_ICON_ALL_PIXELS {sum(n * n for n in SIZES)} /* one icon at every size */",
    ]
    # The count for each chip: the icons of its list's systems and the menu's own.
    first = True
    for chip in systems_list.CHIPS:
        count = sum(1 for key, _fn in ICONS if chip in chips_of(key))
        lines += [("#if" if first else "#elif") + f" defined(PP_CHIP_{chip.upper()})", f"#define PP_ICON_COUNT {count}"]
        first = False
    lines += ["#endif"]
    lines += [
        "",
        "struct pp_icon_rle { const char *key; const uint8_t *rle; unsigned len; };",
        "/* A set: its size, where its icons go in an icon's PP_ICON_ALL_PIXELS, its icons. */",
        "struct pp_icon_set { int px; unsigned at; const struct pp_icon_rle *src; };",
        "",
    ]
    sets, at = [], 0
    for n in SIZES:
        total = [0]
        lines += icon_set(n, f"icon_{n}_", f"pp_icon_src_{n}", total)
        if totals is not None:
            totals.append((n, total[0]))
        sets.append(f"\t{{ {n}, {at}, pp_icon_src_{n} }},")
        at += n * n
    lines += ["static const struct pp_icon_set pp_icon_sets[PP_ICON_SETS] = {"] + sets + ["};", ""]
    lines += ["#endif", ""]
    return "\n".join(lines)


def png(path, w, h, rgb):
    raw = b"".join(b"\0" + rgb[y * w * 3:(y + 1) * w * 3] for y in range(h))

    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    with open(path, "wb") as fh:
        fh.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
                 + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def preview(path):
    """All icons on the menu's background: the 64 x 64 set doubled, then each bigger set as drawn."""
    cols, cell = 6, max(2 * SIZE, SIZES[-1]) + 16
    rows = (len(ICONS) + cols - 1) // cols
    w, h = cols * cell, len(SIZES) * rows * cell
    bg, fg = (0x10, 0x14, 0x19), (0xE8, 0xEA, 0xED)
    img = bytearray(bytes(bg) * (w * h))
    for half, (size, scale) in enumerate([(SIZE, 2)] + [(n, 1) for n in SIZES[1:]]):
        for n, (key, fn) in enumerate(ICONS):
            px = render(fn(), size)
            side = size * scale
            ox = (n % cols) * cell + (cell - side) // 2
            oy = (half * rows + n // cols) * cell + (cell - side) // 2
            for y in range(side):
                for x in range(side):
                    a = px[(y // scale) * size + x // scale] * 17
                    i = ((oy + y) * w + ox + x) * 3
                    for c in range(3):
                        img[i + c] = (fg[c] * a + bg[c] * (255 - a) + 127) // 255
    png(path, w, h, bytes(img))


def main(argv):
    totals = []
    text = header(totals)
    if "--check" in argv:
        with open(OUT) as fh:
            ok = fh.read() == text
        print("src/features/icons_data.h is up to date" if ok else "src/features/icons_data.h differs: run art/icons/icons.py")
        return 0 if ok else 1
    if "--preview" in argv:
        preview(argv[argv.index("--preview") + 1])
        return 0
    with open(OUT, "w") as fh:
        fh.write(text)
    print(f"wrote {OUT}: {len(ICONS)} icons; RLE bytes per set: "
          + ", ".join(f"{n} px {b}" for n, b in totals))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
