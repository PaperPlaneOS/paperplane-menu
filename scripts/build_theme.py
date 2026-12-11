#!/usr/bin/env python3
"""Builds the carousel themes' folders for the systems screen (src/features/carousel.c) into out/theme/<name>/, from each
theme's own files and themes/<name>/theme.txt, and checks every input and output against themes/<name>.json. Build
tool only: it runs on the Mac with Homebrew's libpng, FreeType, liblz4 and rsvg-convert. Run with python3 -I.

  python3 -I scripts/build_theme.py                    # build every theme, then compare inputs and outputs with the pins
  python3 -I scripts/build_theme.py --theme pixel      # one theme
  python3 -I scripts/build_theme.py --update           # build and write the pins (a deliberate change only)

The themes (THEMES):
- art-book-next: Art Book Next for ES-DE by anthonycaccese, CC BY-NC-SA 2.0, used with the author's permission; its
  files in PP_ABN_SRC, default themes/art-book-next/upstream (vendored unchanged; read only, never run). The stripes
  layout: each system's artwork as tall as the screen and its logo fitted to the theme's logo box.
- pixel: after Pixel Perfect by Jessika Rocha, its pictures stand-ins (themes/pixel/stand-in/SOURCE.txt), made as
  themes/pixel/art.json says. The row layout: one background picture per screen size and each system's icon at the
  theme's two sizes; its fonts drawn as pixels (scripts/theme/ppfont.c mono@UNITS).
Each file read must have its pinned SHA-256 before anything is made from it.

Made for every screen size a platform's devices have (SIZES): one pack per size (src/features/themepack.h) holding the
theme's pictures for that size and glyph atlases of its fonts at the sizes theme.txt gives (the same sums as
src/features/themefile.h), in the theme's pack order; beside the packs theme.txt, README.txt and the OFL-*.txt licences.
Item formats: scripts/theme/ppimg.c and ppfont.c."""
import argparse
import hashlib
import json
import os
import shutil
import struct
import subprocess
import sys
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
from systems_list import chip_systems  # noqa: E402  the chips' lists (src/core/systems.h)
import lang_mo  # noqa: E402  the menu's catalogues

TOOLS = os.path.join(ROOT, "out", "theme-tools")
BREW = "/opt/homebrew/opt"

# The screen sizes per platform (Makefile PLATFORM): the H700 frontend serves every H700 panel size
# (src/core/ui.c pp_ui_layout_check's seven); rk3326 the V4 (720x540) and the R36S V30 (640x480).
SIZES = {
    "rk3326": [(720, 540), (640, 480)],
    "h700": [(720, 540), (720, 480), (640, 480), (720, 720), (854, 480), (960, 720), (1024, 768)],
}
ROLES = ["help", "status", "info", "name"]
# The Chinese atlases (src/features/carousel.c CJK_FACE): Noto Sans SC Medium (third_party/pins.json, fetched into out/src
# by scripts/fetch_sources.sh; OFL-1.1, fonts/OFL-NotoSansSC.txt) at every role's size, holding only the wide characters
# of the carousel's own texts in lang/zh.po (CAROUSEL_TEXTS; carousel.c's layout rule checks they are all there).
# Read by the menu only while the language is Chinese; other texts in the carousel fall back to the bitmap font.
CJK_FACE = "cjk"
CJK_FONT = os.path.join(ROOT, "out", "src", "NotoSansSC-Medium.otf")
CJK_GAMMA = 850
CJK_LICENCE = os.path.join(ROOT, "fonts", "OFL-NotoSansSC.txt")
CAROUSEL_TEXTS = [  # (msgctxt, msgid): src/core/ui.c draw_artbook / artbook_items, main.c's clock and volume/light
    (None, "A Open    Start Settings"), (None, "Recent"), (None, "Settings"), (None, "%d game"), (None, "%s · %s"),
    (None, "%d:%02d am"), (None, "%d:%02d pm"), (None, "Vol %d"), (None, "Light %d")]
# The pack (src/features/themepack.h): its header's magic, one index entry's name bytes, the most items.
PACK_MAGIC = b"PPPACK1\0"
PACK_NAME = 56
PACK_MAX_ITEMS = 128


def millionths(v):
    """A theme.txt number as src/features/themefile.c keeps it: millionths, rounded half up."""
    whole, _, frac = v.partition(".")
    scale = 10 ** len(frac)
    return int(whole) * 1000000 + (int(frac or "0") * 1000000 * 2 + scale) // (2 * scale)


def of(m, n):
    """src/features/themefile.h tf_of: millionths of n, rounded."""
    return (m * n + 500000) // 1000000


def read_theme(path):
    """theme.txt's [all] keys, and each [shape W:H] and [size WxH] section's keys with [all]'s defaults, as strings, in
    the file's order: {("shape"|"size", w, h): {key: value}}. The menu's parser (src/features/themefile.c) is the strict
    one; a unit test reads the same files with it."""
    every, sections, cur = {}, {}, None
    with open(path) as fh:
        for line in fh:
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            if line == "[all]":
                cur = every
            elif line.startswith("[shape ") and line.endswith("]"):
                w, h = line[7:-1].split(":")
                cur = sections.setdefault(("shape", int(w), int(h)), {})
            elif line.startswith("[size ") and line.endswith("]"):
                w, h = line[6:-1].split("x")
                cur = sections.setdefault(("size", int(w), int(h)), {})
            else:
                k, _, v = line.partition("=")
                cur[k.strip()] = v.strip()
    return every, {sec: {**every, **v} for sec, v in sections.items()}


def section_of(sections, w, h):
    """The section for a w x h screen (the same rule as src/features/themefile.c tf_shape_for): its [size], else the
    nearest shape (the first of a tie)."""
    if ("size", w, h) in sections:
        return sections[("size", w, h)]
    best, bestd = None, None
    for kind, sw, sh in sections:
        if kind != "shape":
            continue
        d = abs(w * sh * 1000 // (h * sw) - 1000)
        if bestd is None or d < bestd:
            best, bestd = (kind, sw, sh), d
    if best is None:
        sys.exit(f"build_theme: no section for {w}x{h}")
    return sections[best]


def px_of(value, n):
    """A per-shape value in pixels of a screen side of n: "52px" as it is, a fraction as the menu rounds it."""
    return int(value[:-2]) if value.endswith("px") else of(millionths(value), n)


def font_px(sec, role, large, h):
    return px_of(sec[f"font.{role}.size{'_large' if large else ''}"], h)


def path_of(pattern, w=0, h=0, key="", face="", px=0):
    return pattern.replace("{w}", str(w)).replace("{h}", str(h)).replace("{key}", key).replace("{face}", face).replace("{px}", str(px))


def sha256(path):
    with open(path, "rb") as fh:
        return hashlib.sha256(fh.read()).hexdigest()


def run(cmd):
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit(f"build_theme: {' '.join(cmd)} failed:\n{r.stdout}{r.stderr}")
    return r.stdout


def tools():
    """The two C tools, built here with Homebrew's libraries."""
    os.makedirs(TOOLS, exist_ok=True)
    here = os.path.join(ROOT, "scripts", "theme")
    run(["cc", "-O2", "-Wall", f"-I{BREW}/libpng/include", f"-I{BREW}/lz4/include", "-o", os.path.join(TOOLS, "ppimg"),
         os.path.join(here, "ppimg.c"), f"-L{BREW}/libpng/lib", f"-L{BREW}/lz4/lib", "-lpng", "-llz4"])
    run(["cc", "-O2", "-Wall", f"-I{BREW}/freetype/include/freetype2", f"-I{BREW}/lz4/include", "-o", os.path.join(TOOLS, "ppfont"),
         os.path.join(here, "ppfont.c"), f"-L{BREW}/freetype/lib", f"-L{BREW}/lz4/lib", "-lfreetype", "-llz4", "-lm"])


def tool_versions(names):
    v = {}
    if "rsvg-convert" in names:
        v["rsvg-convert"] = run(["rsvg-convert", "--version"]).splitlines()[0].strip()
    for lib in ("libpng", "freetype", "lz4"):
        p = os.path.realpath(os.path.join(BREW, lib))
        v[lib] = os.path.basename(p)
    return v


def wide(cp):
    import build_cjk
    return build_cjk.wide(cp)


def cjk_cps():
    """The wide code points of CAROUSEL_TEXTS' Chinese translations, rising."""
    texts = {(e["msgctxt"], e["msgid"]): e["msgstr"] for e in lang_mo.parse(os.path.join(ROOT, "lang", "zh.po"))}
    cps = set()
    for key in CAROUSEL_TEXTS:
        if key not in texts:
            sys.exit(f"build_theme: lang/zh.po has no {key[1]!r}")
        cps |= {ord(c) for s in texts[key] for c in s if wide(ord(c))}
    return sorted(cps)


# ---- PNG, for the pictures composed here (8-bit RGB or RGBA, not interlaced: what the pinned inputs are) ----

def png_read(path):
    """(w, h, RGBA bytes) of an 8-bit RGB or RGBA PNG without interlace; anything else stops the build."""
    with open(path, "rb") as fh:
        data = fh.read()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        sys.exit(f"build_theme: {path}: not a PNG")
    at, idat, head = 8, b"", None
    while at < len(data):
        n, tag = struct.unpack_from(">I4s", data, at)
        body = data[at + 8:at + 8 + n]
        if tag == b"IHDR":
            head = struct.unpack(">IIBBBBB", body)
        elif tag == b"IDAT":
            idat += body
        at += 12 + n
    if not head or head[2] != 8 or head[3] not in (2, 6) or head[6]:
        sys.exit(f"build_theme: {path}: only 8-bit RGB or RGBA without interlace")
    w, h, bpp = head[0], head[1], 4 if head[3] == 6 else 3
    raw, stride = zlib.decompress(idat), w * bpp
    out, prev = bytearray(), bytearray(stride)
    for y in range(h):
        f, line = raw[y * (stride + 1)], bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for i in range(stride):
            a = line[i - bpp] if i >= bpp else 0
            b, c = prev[i], prev[i - bpp] if i >= bpp else 0
            if f == 1:
                line[i] = (line[i] + a) & 255
            elif f == 2:
                line[i] = (line[i] + b) & 255
            elif f == 3:
                line[i] = (line[i] + (a + b) // 2) & 255
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[i] = (line[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
            elif f:
                sys.exit(f"build_theme: {path}: filter {f}")
        prev = line
        if bpp == 4:
            out += line
        else:
            for x in range(w):
                out += line[3 * x:3 * x + 3] + b"\xff"
    return w, h, bytes(out)


def png_write(path, w, h, rgba):
    def chunk(tag, body):
        return struct.pack(">I", len(body)) + tag + body + struct.pack(">I", zlib.crc32(tag + body) & 0xFFFFFFFF)
    rows = b"".join(b"\0" + rgba[y * w * 4:(y + 1) * w * 4] for y in range(h))
    with open(path, "wb") as fh:
        fh.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) +
                 chunk(b"IDAT", zlib.compress(rows, 9)) + chunk(b"IEND", b""))


# ---- the themes ----

class Theme:
    """A carousel theme: its folder in themes/, its pins, its output folder, and how its items are made."""
    name = ""
    comment = source = ""
    tool_names = ()

    def __init__(self):
        self.texts_dir = os.path.join(ROOT, "themes", self.name)
        self.pins = os.path.join(ROOT, "themes", self.name + ".json")
        self.out = os.path.join(ROOT, "out", "theme", self.name)
        self.theme_file = os.path.join(self.texts_dir, "theme.txt")

    def read(self):
        return read_theme(self.theme_file)

    def texts(self):
        """The files beside the packs: theme.txt, README.txt and the OFL texts of the theme's folder."""
        return sorted(n for n in os.listdir(self.texts_dir) if os.path.isfile(os.path.join(self.texts_dir, n)) and
                      (n in ("theme.txt", "README.txt") or (n.startswith("OFL-") and n.endswith(".txt"))))

    def files_for(self, platform):
        """The theme files a platform's frontend ships (scripts/make_frontend.py): theme.txt and the texts, and the
        pack of each of its screen sizes (every system's pictures in it: the chips' lists are checked to be the
        theme's systems). Relative to the theme's output folder."""
        every, _ = self.read()
        chip = "h700" if platform == "h700" else "rk3326"
        missing = [k for k in chip_systems(chip) if k not in self.systems()]
        if missing:
            sys.exit(f"build_theme: no {self.name} pictures for {missing}")
        names = set(self.texts()) | {os.path.basename(CJK_LICENCE)}
        for w, h in SIZES[platform]:
            names.add(path_of(every["files.pack"], w=w, h=h))
        return sorted(names)

    def fonts(self, every, sections, sizes):
        """Every (face, px) the theme's roles use at the sizes, Normal and Large text."""
        return sorted({(every[f"font.{r}.face"], font_px(section_of(sections, w, h), r, large, h))
                       for r in ROLES for w, h in sizes for large in (0, 1)})

    def font_names(self, every, sections, w, h, large):
        sec = section_of(sections, w, h)
        return [path_of(every["files.font"], face=every[f"font.{r}.face"], px=font_px(sec, r, large, h)) for r in ROLES]

    def cjk_names(self, every, sections, w, h):
        sec = section_of(sections, w, h)
        return [path_of(every["files.font"], face=CJK_FACE, px=font_px(sec, r, large, h)) for large in (0, 1) for r in ROLES]

    def item_path(self, items, name, w, h):
        """Where an item of the w x h pack was made (every item at its name: Art Book Next's names hold the size)."""
        return os.path.join(items, name)


class ArtBookNext(Theme):
    """The stripes layout from Art Book Next's artwork, logos and fonts."""
    name = "art-book-next"
    comment = ("Art Book Next for the menu's Theme setting (scripts/build_theme.py): the theme's files it reads (inputs) and "
               "every file it makes (outputs), SHA-256. The theme is CC BY-NC-SA 2.0 by anthonycaccese, used with the "
               "author's permission; its fonts are SIL OFL 1.1. make_frontend.py packs only outputs that match.")
    source = ("Art Book Next for ES-DE, https://github.com/anthonycaccese/art-book-next-es-de (vendored: "
              "themes/art-book-next/upstream, PP_ABN_SRC)")
    tool_names = ("rsvg-convert",)
    # The menu's system folder (src/core/systems.c) -> the theme's system name (its artwork and logo file names).
    THEIRS = {"GBA": "gba", "GBC": "gbc", "GB": "gb", "SGB": "sgb", "NES": "nes", "SNES": "snes", "N64": "n64",
              "MD": "megadrive", "SMS": "mastersystem", "GG": "gamegear", "SG1000": "sg-1000", "SEGACD": "megacd",
              "32X": "sega32x", "DC": "dreamcast", "PS": "psx", "PSP": "psp", "PCE": "pcengine", "NGP": "ngp",
              "NGPC": "ngpc", "WSC": "wonderswancolor", "PKM": "pokemini", "PICO8": "pico8", "PORTS": "ports"}
    # The Settings entry's artwork (theme.txt files.settings) is the theme's "tools"; the fallback entry's
    # (files.fallback) the theme's "_default".
    EXTRA_THEIRS = {"files.settings": "tools", "files.fallback": "_default"}
    # The coverage curve of each font face's atlas (x1000, scripts/theme/ppfont.c): a little bolder for light
    # text on dark. A build choice, not in theme.txt (the menu never needs it).
    GAMMA = {"medium": 850, "light": 800, "logo": 900}
    # The font faces' files in the theme's _inc/fonts (theme.xml fontRegular, fontLight, fontLogo).
    FACES = {"medium": "Mulish-Medium.ttf", "light": "Mulish-Light.ttf", "logo": "ChangaOne-Italic.ttf"}

    def default_src(self):
        return os.environ.get("PP_ABN_SRC") or os.path.join(self.texts_dir, "upstream")

    def systems(self):
        return self.THEIRS

    def inputs_needed(self, src):
        """The theme's files this build reads: relative path -> what for."""
        need = {}
        for ours, theirs in self.THEIRS.items():
            need[f"_inc/systems/artwork/{theirs}.png"] = "art"
            need[f"_inc/systems/logos/{theirs}.svg"] = "logo"
        for theirs in self.EXTRA_THEIRS.values():
            need[f"_inc/systems/artwork/{theirs}.png"] = "art"
        for f in self.FACES.values():
            need[f"_inc/fonts/{f}"] = "font"
        return need

    def make_items(self, src, items, tmp, every, sections, sizes):
        if every.get("art.fit") != "height":
            sys.exit("build_theme: theme.txt art.fit: only height is made")
        art_alpha = of(millionths(every["art.opacity"]), 255)
        keys = {**self.THEIRS, **{every[k]: v for k, v in self.EXTRA_THEIRS.items()}}
        ppimg, ppfont = os.path.join(TOOLS, "ppimg"), os.path.join(TOOLS, "ppfont")
        for h in sorted({h for _, h in sizes}):
            for ours, theirs in sorted(keys.items()):
                # The carousel's stripes are the screen's height; never wider than the source's shape.
                out = os.path.join(items, path_of(every["files.art"], h=h, key=ours))
                os.makedirs(os.path.dirname(out), exist_ok=True)
                run([ppimg, os.path.join(src, f"_inc/systems/artwork/{theirs}.png"), out, "4096", str(h), str(art_alpha)])
        for w, h in sizes:
            sec = section_of(sections, w, h)
            bw, bh = of(millionths(sec["logo.w"]), w), of(millionths(sec["logo.h"]), h)
            for ours, theirs in sorted(self.THEIRS.items()):
                png = os.path.join(tmp, f"logo-{w}x{h}-{ours}.png")
                out = os.path.join(items, path_of(every["files.logo"], w=w, h=h, key=ours))
                os.makedirs(os.path.dirname(out), exist_ok=True)
                run(["rsvg-convert", "-w", str(bw), "-h", str(bh), "-a", "-o", png, os.path.join(src, f"_inc/systems/logos/{theirs}.svg")])
                run([ppimg, png, out, str(bw), str(bh), "255"])
        for face, px in self.fonts(every, sections, sizes):
            out = os.path.join(items, path_of(every["files.font"], face=face, px=px))
            os.makedirs(os.path.dirname(out), exist_ok=True)
            run([ppfont, os.path.join(src, "_inc/fonts", self.FACES[face]), str(px), out, str(self.GAMMA[face])])
        return items

    def pack_order(self, every, sections, w, h):
        """The item names of the w x h pack, in the order the menu's loader asks for them at boot
        (src/features/carousel.c request): the fonts at Normal text size (help, status, info, name), the fallback
        and Settings entries' art, then each system's art and logo in the chips' order (src/core/systems.h), the
        first system being the one selected at boot; the fonts only Large text size uses last; the Chinese atlases
        last of all (English never reads them). One read near the start brings in the first screen's."""
        names = self.font_names(every, sections, w, h, 0) + [path_of(every["files.art"], w=w, h=h, key=every[k])
                                                               for k in ("files.fallback", "files.settings")]
        for key in self.THEIRS:  # the chips' order (src/core/systems.h)
            names += [path_of(every["files.art"], w=w, h=h, key=key), path_of(every["files.logo"], w=w, h=h, key=key)]
        names += self.font_names(every, sections, w, h, 1) + self.cjk_names(every, sections, w, h)
        return list(dict.fromkeys(names))  # each once, where it first comes


class Pixel(Theme):
    """The row layout from themes/pixel/art.json: a background per screen size, the systems' icons at two sizes."""
    name = "pixel"
    comment = ("Pixel for the menu's Theme setting (scripts/build_theme.py): the files it reads (inputs: themes/pixel/art.json "
               "and what it names) and every file it makes (outputs), SHA-256. The pictures are stand-ins from Pixel Perfect "
               "by Jessika Rocha, licence unresolved (themes/pixel/stand-in/SOURCE.txt); its fonts "
               "are SIL OFL 1.1. make_frontend.py packs only outputs that match.")
    source = ("Pixel Perfect by Jessika Rocha, https://github.com/jessikarochas/es-theme-pixel-perfect at "
              "9f61a1482c2d435880e0c487b1dcd4a86fe21880 (stand-ins, vendored: themes/pixel/stand-in); Jersey 10 and VT323 "
              "from https://github.com/google/fonts (vendored: themes/pixel/fonts)")

    def default_src(self):
        return self.texts_dir

    def recipe(self, src=None):
        with open(os.path.join(src or self.texts_dir, "art.json")) as fh:
            return json.load(fh)

    def systems(self):
        return {k: v for k, v in self.recipe()["icons"].items() if not k.startswith("_")}

    def inputs_needed(self, src):
        r = self.recipe(src)
        need = {"art.json": "recipe", r["background"]["file"]: "background"}
        for f in r["icons"].values():
            if not f.startswith("menu:"):
                need[f] = "icon"
        for face in r["faces"].values():
            need[face["file"]] = "font"
        return need

    def background(self, src, r, w, h):
        """The background picture for w x h as RGBA bytes: the backdrop's speckles tiled, then the banner (the cats in
        the middle, the speech bubble as wide as the screen), every source pixel scale[0]/scale[1] screen pixels
        (nearest), its top at top."""
        b = r["background"]
        sw, sh, px = png_read(os.path.join(src, b["file"]))
        size = b["sizes"].get(f"{w}x{h}")
        if not size:
            sys.exit(f"build_theme: pixel: art.json has no background for {w}x{h}")
        num, den = size["scale"]
        top = size["top"]
        colour = bytes.fromhex(b["colour"]) + b"\xff"

        def src_px(x, y):
            return px[(y * sw + x) * 4:(y * sw + x) * 4 + 4]

        def scaled(n):
            return n * num // den

        out = bytearray(w * h * 4)
        b0, b1 = b["backdrop_rows"]
        tile_h = scaled(b1 - b0)
        for y in range(h):  # the backdrop, its rows tiled down and its columns across
            sy = b0 + (y % tile_h) * den // num
            for x in range(w):
                o = (y * w + x) * 4
                out[o:o + 4] = src_px((x * den // num) % sw, sy)
        backdrop = bytes(out)
        c0, c1 = b["cats_rows"]
        cats_w, left = scaled(sw), (w - scaled(sw)) // 2
        for y in range(scaled(c1 - c0)):  # the cats, whole, in the middle
            sy = c0 + y * den // num
            for x in range(max(0, -left), min(cats_w, w - left)):
                o = ((top + y) * w + left + x) * 4
                out[o:o + 4] = src_px(x * den // num, sy)
        u0, u1 = b["bubble_rows"]
        keep_l, keep_r, mid = b["bubble_left"], b["bubble_right"], b["bubble_column"]
        right_w = scaled(sw - keep_r)
        for y in range(scaled(u1 - u0)):  # the bubble: its ends whole, its middle column repeated between them
            sy = u0 + y * den // num
            oy = top + scaled(c1 - c0) + y
            for x in range(w):
                if x < scaled(keep_l):
                    sx = x * den // num
                elif x >= w - right_w:
                    sx = keep_r + (x - (w - right_w)) * den // num
                else:
                    sx = mid
                p = src_px(sx, sy)
                o = (oy * w + x) * 4
                out[o:o + 4] = backdrop[o:o + 4] if p == colour else p  # the beige round it keeps the speckles
        return bytes(out)

    def menu_icon(self, key, size, r):
        """The menu's own icon (art/icons/icons.py) of key, as RGBA bytes size x size: its shapes drawn at fill of the
        box, in menu_icon's colour, in the middle."""
        sys.path.insert(0, os.path.join(ROOT, "art", "icons"))
        import icons
        shapes = dict(icons.ICONS).get(key)
        if not shapes:
            sys.exit(f"build_theme: pixel: no menu icon {key}")
        num, den = r["menu_icon"]["fill"]
        n = (size * num + den // 2) // den
        cov = icons.render(shapes(), n)  # 0..15 a pixel
        rgb = bytes.fromhex(r["menu_icon"]["colour"])
        out = bytearray(size * size * 4)
        at = (size - n) // 2
        for y in range(n):
            for x in range(n):
                a = cov[y * n + x] * 17
                if a:
                    o = ((at + y) * size + at + x) * 4
                    out[o:o + 4] = rgb + bytes([a])
        return bytes(out)

    def make_items(self, src, items, tmp, every, sections, sizes):
        r = self.recipe(src)
        ppimg, ppfont = os.path.join(TOOLS, "ppimg"), os.path.join(TOOLS, "ppfont")
        for w, h in sizes:
            sec = section_of(sections, w, h)
            png = os.path.join(tmp, f"background-{w}x{h}.png")
            png_write(png, w, h, self.background(src, r, w, h))
            out = os.path.join(items, f"{w}x{h}", every["files.background"])
            os.makedirs(os.path.dirname(out), exist_ok=True)
            run([ppimg, png, out, str(w), str(h), "255"])
            for pattern, size_key in (("files.icon", "icon.size"), ("files.icon_selected", "icon.size_selected")):
                box = px_of(sec[size_key], h)
                for key, f in sorted(r["icons"].items()):
                    out = os.path.join(items, f"{w}x{h}", path_of(every[pattern], key=key))
                    os.makedirs(os.path.dirname(out), exist_ok=True)
                    if f.startswith("menu:"):
                        png = os.path.join(tmp, f"menu-{f[5:]}-{box}.png")
                        png_write(png, box, box, self.menu_icon(f[5:], box, r))
                    else:
                        png = os.path.join(src, f)
                    run([ppimg, png, out, str(box), str(box), "255"])
        for face, px in self.fonts(every, sections, sizes):
            out = os.path.join(items, "fonts", path_of(every["files.font"], face=face, px=px))
            os.makedirs(os.path.dirname(out), exist_ok=True)
            spec = r["faces"][face]
            run([ppfont, os.path.join(src, spec["file"]), str(px), out, f"mono@{spec['grid']}"])
        return os.path.join(items, "fonts")

    def item_path(self, items, name, w, h):
        """Pictures are made per screen size, fonts once."""
        sized = os.path.join(items, f"{w}x{h}", name)
        return sized if os.path.exists(sized) else os.path.join(items, "fonts", name)

    def pack_order(self, every, sections, w, h):
        """As Art Book Next's: the Normal fonts, the background, the fallback and Settings icons, each system's
        selected and plain icon in the chips' order, the Large fonts, the Chinese atlases."""
        names = self.font_names(every, sections, w, h, 0) + [every["files.background"]]
        for key in [every["files.fallback"], every["files.settings"]] + list(self.systems()):
            names += [path_of(every["files.icon_selected"], key=key), path_of(every["files.icon"], key=key)]
        names += self.font_names(every, sections, w, h, 1) + self.cjk_names(every, sections, w, h)
        return list(dict.fromkeys(names))


THEMES = {t.name: t for t in (ArtBookNext(), Pixel())}


def build(theme, src, pins, update):
    need = theme.inputs_needed(src)
    got = {}
    for rel in sorted(need):
        p = os.path.join(src, rel)
        if not os.path.isfile(p) or os.path.islink(p):
            sys.exit(f"build_theme: missing {p}")
        got[rel] = sha256(p)
    if not os.path.isfile(CJK_FONT):
        sys.exit(f"build_theme: missing {CJK_FONT}: sh scripts/fetch_sources.sh")
    got["NotoSansSC-Medium.otf"] = sha256(CJK_FONT)
    with open(os.path.join(ROOT, "third_party", "pins.json")) as fh:
        if json.load(fh)["sources"]["noto_sans_sc_medium"]["sha256"] != got["NotoSansSC-Medium.otf"]:
            sys.exit(f"build_theme: {CJK_FONT} is not as pinned in third_party/pins.json")
    if not update:
        want = pins.get("inputs", {})
        bad = [r for r in got if want.get(r) != got[r]] + [r for r in want if r not in got]
        if bad:
            sys.exit(f"build_theme: {theme.name}: inputs differ from the pins: " + ", ".join(sorted(set(bad))))
    tools()
    if os.path.exists(theme.out):
        shutil.rmtree(theme.out)
    os.makedirs(theme.out)
    tmp = os.path.join(ROOT, "out", "theme-tmp", theme.name)
    shutil.rmtree(tmp, ignore_errors=True)
    os.makedirs(tmp)
    items = os.path.join(tmp, "items")  # every item, at its name; packed per size below
    every, sections = theme.read()
    sizes = sorted({s for v in SIZES.values() for s in v})
    fonts_dir = theme.make_items(src, items, tmp, every, sections, sizes)
    cps = os.path.join(tmp, "cjk.cps")
    with open(cps, "w") as fh:
        fh.write("".join(f"{c}\n" for c in cjk_cps()))
    for px in sorted({px for _, px in theme.fonts(every, sections, sizes)}):
        out = os.path.join(fonts_dir, path_of(every["files.font"], face=CJK_FACE, px=px))
        os.makedirs(os.path.dirname(out), exist_ok=True)
        run([os.path.join(TOOLS, "ppfont"), CJK_FONT, str(px), out, str(CJK_GAMMA), cps])
    for w, h in sizes:
        write_pack(os.path.join(theme.out, path_of(every["files.pack"], w=w, h=h)),
                   lambda n, w=w, h=h: theme.item_path(items, n, w, h), theme.pack_order(every, sections, w, h))
    for name in theme.texts():
        shutil.copy(os.path.join(theme.texts_dir, name), os.path.join(theme.out, name))
    shutil.copy(CJK_LICENCE, os.path.join(theme.out, os.path.basename(CJK_LICENCE)))
    shutil.rmtree(tmp)
    outs = {}
    for d, _, names in sorted(os.walk(theme.out)):
        for n in sorted(names):
            p = os.path.join(d, n)
            outs[os.path.relpath(p, theme.out)] = sha256(p)
    return got, outs


def write_pack(path, where, names):
    """A pack (src/features/themepack.h): the header, the index, then the items back to back. where(name): the file
    an item was made into."""
    if not 1 <= len(names) <= PACK_MAX_ITEMS:
        sys.exit(f"build_theme: {len(names)} items for {path}")
    blobs = []
    for n in names:
        if len(n.encode()) >= PACK_NAME:
            sys.exit(f"build_theme: item name {n} over {PACK_NAME - 1} bytes")
        with open(where(n), "rb") as fh:
            blobs.append(fh.read())
    at = 16 + 64 * len(names)
    size = at + sum(len(b) for b in blobs)
    index = b""
    for n, b in zip(names, blobs):
        index += n.encode().ljust(PACK_NAME, b"\0") + struct.pack("<II", at, len(b))
        at += len(b)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as fh:
        fh.write(PACK_MAGIC + struct.pack("<II", len(names), size) + index + b"".join(blobs))


def read_pack(path):
    """{name: bytes} of a pack, checked as src/features/themepack.c checks it (for tests)."""
    with open(path, "rb") as fh:
        data = fh.read()
    if data[:8] != PACK_MAGIC:
        raise ValueError("not a pack")
    n, size = struct.unpack_from("<II", data, 8)
    if not 1 <= n <= PACK_MAX_ITEMS or size != len(data):
        raise ValueError("bad header")
    out, at = {}, 16 + 64 * n
    for i in range(n):
        e = data[16 + 64 * i:16 + 64 * (i + 1)]
        name = e[:PACK_NAME].rstrip(b"\0").decode("ascii")
        off, ln = struct.unpack_from("<II", e, PACK_NAME)
        if off != at or ln < 1 or name in out or b"\0" in e[:len(name)]:
            raise ValueError(f"item {i}")
        out[name] = data[off:off + ln]
        at += ln
    if at != size:
        raise ValueError("bytes after the items")
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--update", action="store_true")
    ap.add_argument("--theme", choices=sorted(THEMES), action="append", help="only this theme (repeatable); default every one")
    args = ap.parse_args()
    for name in args.theme or list(THEMES):
        theme = THEMES[name]
        pins = {}
        if os.path.exists(theme.pins):
            with open(theme.pins) as fh:
                pins = json.load(fh)
        elif not args.update:
            sys.exit(f"build_theme: no {theme.pins}: run with --update once")
        got, outs = build(theme, theme.default_src(), pins, args.update)
        total = sum(os.path.getsize(os.path.join(theme.out, r)) for r in outs)
        if args.update:
            pins = {"comment": theme.comment, "source": theme.source, "tools": tool_versions(theme.tool_names),
                    "inputs": got, "outputs": outs}
            with open(theme.pins, "w") as fh:
                json.dump(pins, fh, indent=1, sort_keys=False)
                fh.write("\n")
            print(f"build_theme: {name}: pins written, {len(outs)} files, {total} bytes")
            continue
        want = pins.get("outputs", {})
        bad = sorted({r for r in outs if want.get(r) != outs[r]} | {r for r in want if r not in outs})
        if bad:
            sys.exit(f"build_theme: {name}: outputs differ from the pins: " + ", ".join(bad[:20]) + (" ..." if len(bad) > 20 else ""))
        print(f"build_theme: {name}: ok, {len(outs)} files, {total} bytes, as pinned")


if __name__ == "__main__":
    main()
