#!/usr/bin/env python3
"""Builds the built-in themes' folders (Art Book Next, Pixel, Cart) into out/theme/<id>/ with the theme converter
(tools/themec, ppthemec) and checks every input and output against themes/<id>.json. Build tool only: it runs on the
Mac with the host's compiler and rsvg-convert. Run with python3 -I.

  python3 -I scripts/build_theme.py                    # build every theme, then compare inputs and outputs with the pins
  python3 -I scripts/build_theme.py --theme pixel      # one theme
  python3 -I scripts/build_theme.py --update           # build and write the pins (a deliberate change only)

Two steps per theme:
1. Prep (our build's business, never the converter's): a source folder out/theme-src/<id>/ with the theme's
   themes/<id>/theme.txt (format 2) and every picture and font it names, made from the theme's own files:
   - art-book-next: Art Book Next for ES-DE by anthonycaccese, CC BY-NC-SA 2.0, used with the author's permission; its
     files in PP_ABN_SRC, default themes/art-book-next/upstream (vendored unchanged; read only, never run). The artwork
     and fonts copied, the SVG logos turned into PNG with rsvg-convert (large enough for the largest logo box; the
     converter fits them).
   - pixel: PaperPlane's own background (themes/pixel/art-src/) and Pixel Perfect's console icons
     (themes/pixel/icons-src/SOURCE.txt), made as themes/pixel/art.json says: the banner of each screen size (the
     dinosaurs on the speech bubble, the bubble as wide as the screen, every art pixel a whole number of screen
     pixels), the speckle tile, the icons, the menu's own icon where art.json says menu:<KEY>; the fonts copied.
   - cart: PaperPlane's own artwork (themes/cart/README.txt), every file theme.txt names copied as it is; the home
     screen's carts made from the frames (tinted as the converter tints them, their overlays drawn on), a bare system's
     default label (frame.<SYS>.label: the discs), else the menu's own icon in the text's colour (PICO-8, Settings).
2. ppthemec --strict for every screen size a platform's devices have (SIZES), with the Chinese atlases of the menu's
   texts on the systems page (Noto Sans SC Medium, CJK_TEXTS) and the strings of the layout check (strings_text: every
   system's name and the page's texts in every language). Its packs, theme.txt and README.txt, the theme's OFL-*.txt
   licences and Noto Sans SC's go to out/theme/<id>/.
Each file read must have its pinned SHA-256 before anything is made from it."""
import argparse
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import time
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
from systems_list import chip_systems  # noqa: E402  the chips' lists (src/core/systems.h)
import lang_mo  # noqa: E402  the menu's catalogues

THEMEC = os.path.join(ROOT, "out", "themec", "ppthemec")  # Makefile: make themec
SRC_OUT = os.path.join(ROOT, "out", "theme-src")
TMP = os.path.join(ROOT, "out", "theme-tmp")

# The screen sizes per platform (Makefile PLATFORM): the H700 frontend serves every H700 panel size
# (src/core/ui.c pp_ui_layout_check's seven); rk3326 the V4 (720x540), the R36S (640x480), the R36 Plus
# (720x720) and the R36H Pro Max (1024x768).
SIZES = {
    "rk3326": [(720, 540), (640, 480), (720, 720), (1024, 768)],
    "h700": [(720, 540), (720, 480), (640, 480), (720, 720), (854, 480), (960, 720), (1024, 768)],
}
# Built and checked (the menu's layout check and the references cover every H700 panel size) but not shipped: no
# device has this size. A screen without its theme's pack shows Hangar (the theme is refused: there is no nearest-size
# pack); shipping it again is taking it out of this set.
NOT_SHIPPED = {(854, 480)}
# The Chinese atlases (the converter's --cjk): Noto Sans SC Medium (third_party/pins.json, fetched into out/src by
# scripts/fetch_sources.sh; OFL-1.1, fonts/OFL-NotoSansSC.txt) at every size a theme face is drawn at, holding only
# the wide characters of the systems page's own texts in lang/zh.po (CJK_TEXTS). Read by the menu only while the
# language is Chinese; other texts there fall back to the menu's own font.
CJK_FONT = os.path.join(ROOT, "out", "src", "NotoSansSC-Medium.otf")
CJK_LICENCE = os.path.join(ROOT, "fonts", "OFL-NotoSansSC.txt")
CJK_TEXTS = [  # (msgctxt, msgid): src/core/ui.c's systems page, main.c's clock and volume/light
    (None, "%s Search    Start Settings"), (None, "Start Settings"), (None, "Recent"), (None, "Settings"), (None, "%d game"),
    (None, "%s · %s"), (None, "%d:%02d am"), (None, "%d:%02d pm"), (None, "Vol %d"), (None, "Brightness %d")]
# The pack (src/features/themepack.h): its header's magic, one index entry's name bytes, the most items.
PACK_MAGIC = b"PPPACK2\0"
PACK_NAME = 56
PACK_MAX_ITEMS = 512
# Where the image keeps the layout check's strings (make_frontend.py), for the converter on the device:
# /frontend/paperplane/themes/strings.txt.
STRINGS_ARC = "themes/strings.txt"


def sha256(path):
    with open(path, "rb") as fh:
        return hashlib.sha256(fh.read()).hexdigest()


def run(cmd):
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode:
        sys.exit(f"build_theme: {' '.join(cmd)} failed:\n{r.stdout}{r.stderr}")
    return r


def converter():
    """The host converter, built here (make themec)."""
    r = subprocess.run(["make", "-s", "-C", ROOT, "themec"], capture_output=True, text=True)
    if r.returncode:
        sys.exit(f"build_theme: make themec failed:\n{r.stdout}{r.stderr}")
    return THEMEC


# ---- the layout check's strings ----

def system_titles():
    """Every system's name (src/core/systems.c's rows, C escapes decoded), in the chips' order."""
    with open(os.path.join(ROOT, "src", "core", "systems.c")) as fh:
        rows = dict(re.findall(r'^#define PP_SYS_(\w+)\s+\{ "\w+",\s+"[^"]*",\s+"((?:[^"\\]|\\.)*)"', fh.read(), re.M))
    return [rows[s].encode("latin-1").decode("unicode_escape").encode("latin-1").decode("utf-8") for s in chip_systems("rk3326")]


def c_format(fmt, *args):
    """A catalogue's printf text with %d, %02d and %s filled in order (the conversions these texts have)."""
    it = iter(args)
    return re.sub(r"%(0?\d*)([ds])", lambda m: ("%" + m.group(1) + m.group(2)) % next(it), fmt)


def catalogue(code):
    """{(msgctxt, msgid): [msgstr...]} of lang/<code>.po; None for English (the msgids)."""
    if code == "en":
        return None
    return {(e["msgctxt"], e["msgid"]): e["msgstr"] for e in lang_mo.parse(os.path.join(ROOT, "lang", f"{code}.po"))}


def strings_text():
    """The converter's --strings file: per language the systems' names and "Settings" (titles), the page's hint lines
    (hint: the search on X, on Select, off; rhint: the same with Recent games' hint), the game lists'
    footers (a system's, Ports', with the search and without), "9999 games", the clock at 12:59 am and pm, the volume and
    light messages, and the name-and-count line's form."""
    plural = {"en": lambda n: 0 if n == 1 else 1, "es": lambda n: int(n != 1), "pt": lambda n: int(n > 1), "zh": lambda n: 0}
    lines = ["# ppthemec strings (scripts/build_theme.py strings_text): the layout check's texts in every language"]
    for code in ["en"] + sorted(lang_mo.LANGS):
        cat = catalogue(code)

        def tr(msgid, n=None):
            if cat is None:
                return msgid if n is None or n == 1 else msgid.replace("game", "games")
            forms = cat.get((None, msgid))
            if not forms or not forms[0]:
                sys.exit(f"build_theme: lang/{code}.po has no {msgid!r}")
            return forms[plural[code](n)] if n is not None else forms[0]
        lines.append(f"lang {code}")
        lines += [f"title {t}" for t in system_titles() + [tr("Settings")]]

        def found(with_search, without):
            return [c_format(tr(with_search), b) for b in ("X", "Select")] + [tr(without)]
        home = found("%s Search    Start Settings", "Start Settings")
        lines += [f"hint {h}" for h in home] + [f"rhint {h}    Select {tr('Recent')}" for h in home]
        lines += [f"ghint {h}" for h in found("A Play    Y Restart    %s Search    L2/R2 Letter", "A Play    Y Restart    L/R Page    L2/R2 Letter") +
                  found("A Play    %s Search    L/R Page    L2/R2 Letter", "A Play    L/R Page    L2/R2 Letter")]
        lines.append("count " + c_format(tr("%d game", 9999), 9999))
        lines += ["clock " + c_format(tr("%d:%02d am"), 12, 59), "clock " + c_format(tr("%d:%02d pm"), 12, 59)]
        lines += ["osd " + c_format(tr("Vol %d"), 100), "osd " + c_format(tr("Brightness %d"), 10)]
        lines.append("join " + tr("%s · %s"))
    return "\n".join(lines) + "\n"


def wide(cp):
    import build_cjk
    return build_cjk.wide(cp)


def cjk_cps():
    """The wide code points of CJK_TEXTS' Chinese translations, rising."""
    texts = {(e["msgctxt"], e["msgid"]): e["msgstr"] for e in lang_mo.parse(os.path.join(ROOT, "lang", "zh.po"))}
    cps = set()
    for key in CJK_TEXTS:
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
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as fh:
        fh.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) +
                 chunk(b"IDAT", zlib.compress(rows, 9)) + chunk(b"IEND", b""))


def copy(src, dst):
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    shutil.copyfile(src, dst)


# ---- the themes ----

class Theme:
    """A built-in theme: its folder in themes/, its pins, its source folder made by prep, its output folder."""
    name = ""
    comment = source = ""
    tool_names = ()

    def __init__(self):
        self.texts_dir = os.path.join(ROOT, "themes", self.name)
        self.pins = os.path.join(ROOT, "themes", self.name + ".json")
        self.out = os.path.join(ROOT, "out", "theme", self.name)
        self.src_out = os.path.join(SRC_OUT, self.name)

    def licences(self):
        """The licence texts beside the packs: the theme's OFL-*.txt."""
        return sorted(n for n in os.listdir(self.texts_dir) if n.startswith("OFL-") and n.endswith(".txt"))

    def files_for(self, platform):
        """The theme files a platform's frontend ships (scripts/make_frontend.py): theme.txt, README.txt, the licences
        and the pack of each of the platform's screen sizes but NOT_SHIPPED's. Relative to the theme's output folder."""
        names = {"theme.txt", "README.txt", os.path.basename(CJK_LICENCE)} | set(self.licences())
        names |= {f"{w}x{h}.pack" for w, h in SIZES[platform] if (w, h) not in NOT_SHIPPED}
        return sorted(names)

    def own_inputs(self):
        """The files of themes/<id>/ the build reads (theme.txt, README.txt, the licences)."""
        return {f"themes/{self.name}/{n}": os.path.join(self.texts_dir, n) for n in ["theme.txt", "README.txt"] + self.licences()}


class ArtBookNext(Theme):
    """Art Book Next's artwork, logos and fonts."""
    name = "art-book-next"
    comment = ("Art Book Next for the menu's Theme setting (scripts/build_theme.py): the files it reads (inputs) and "
               "every file it makes (outputs), SHA-256. The theme is CC BY-NC-SA 2.0 by anthonycaccese, used with the "
               "author's permission; its fonts are SIL OFL 1.1. make_frontend.py packs only outputs that match.")
    source = ("Art Book Next for ES-DE, https://github.com/anthonycaccese/art-book-next-es-de (vendored: "
              "themes/art-book-next/upstream, PP_ABN_SRC)")
    tool_names = ("rsvg-convert",)
    # The logos are drawn from their SVGs inside this box, then fitted by the converter to each size's logo box (at
    # most 666 x 288 px, at 1024x768): about twice that, so the converter only scales down.
    LOGO_BOX = (1400, 600)
    FONTS = ("Mulish-Medium.ttf", "Mulish-Light.ttf", "ChangaOne-Italic.ttf")

    def upstream(self):
        return os.environ.get("PP_ABN_SRC") or os.path.join(self.texts_dir, "upstream")

    def named(self):
        """theme.txt's pictures (home.art.* and home.logo.* values), in the file's order."""
        out = []
        with open(os.path.join(self.texts_dir, "theme.txt")) as fh:
            for line in fh:
                m = re.match(r"\s*home\.(?:art|logo)\.\w+\s*=\s*(\S+\.png)\s*$", line)
                if m and m.group(1) not in out:
                    out.append(m.group(1))
        return out

    def inputs(self):
        """{name in the pins: path} of every file prep reads."""
        up, need = self.upstream(), {}
        for rel in self.named():
            base = os.path.basename(rel)[:-4]
            if rel.startswith("art/"):
                need[f"_inc/systems/artwork/{base}.png"] = os.path.join(up, f"_inc/systems/artwork/{base}.png")
            else:
                need[f"_inc/systems/logos/{base}.svg"] = os.path.join(up, f"_inc/systems/logos/{base}.svg")
        for f in self.FONTS:
            need[f"_inc/fonts/{f}"] = os.path.join(up, "_inc/fonts", f)
        need.update(self.own_inputs())
        return need

    def prep(self, inputs):
        d = self.src_out
        for rel in self.named():
            base = os.path.basename(rel)[:-4]
            if rel.startswith("art/"):
                copy(inputs[f"_inc/systems/artwork/{base}.png"], os.path.join(d, rel))
            else:
                os.makedirs(os.path.dirname(os.path.join(d, rel)), exist_ok=True)
                run(["rsvg-convert", "-w", str(self.LOGO_BOX[0]), "-h", str(self.LOGO_BOX[1]), "-a", "-o", os.path.join(d, rel),
                     inputs[f"_inc/systems/logos/{base}.svg"]])
        for f in self.FONTS:
            copy(inputs[f"_inc/fonts/{f}"], os.path.join(d, "fonts", f))


class Pixel(Theme):
    """Pixel's pictures composed as themes/pixel/art.json says."""
    name = "pixel"
    comment = ("Pixel for the menu's Theme setting (scripts/build_theme.py): the files it reads (inputs: themes/pixel/art.json "
               "and what it names) and every file it makes (outputs), SHA-256. The background is PaperPlane's own art. "
               "The console icons are from Pixel Perfect by Jessika Rocha, permission requested (see the icons' "
               "SOURCE.txt). Its fonts are SIL OFL 1.1. make_frontend.py packs only outputs that match.")
    source = ("PaperPlane (themes/pixel/art-src); Pixel Perfect by Jessika Rocha, "
              "https://github.com/jessikarochas/es-theme-pixel-perfect at 9f61a1482c2d435880e0c487b1dcd4a86fe21880 "
              "(console icons, vendored: themes/pixel/icons-src); Jersey 10 and VT323 "
              "from https://github.com/google/fonts (vendored: themes/pixel/fonts)")
    FONTS = ("fonts/Jersey10-Regular.ttf", "fonts/VT323-Regular.ttf")

    def recipe(self):
        with open(os.path.join(self.texts_dir, "art.json")) as fh:
            return json.load(fh)

    def inputs(self):
        r = self.recipe()
        b = r["background"]
        need = {f"themes/pixel/{n}": os.path.join(self.texts_dir, n)
                for n in ["art.json", b["dinos"], b["bubble"], b["tile"], *self.FONTS]}
        for f in r["icons"].values():
            if not f["from"].startswith("menu:"):
                need[f"themes/pixel/{f['from']}"] = os.path.join(self.texts_dir, f["from"])
        need.update(self.own_inputs())
        return need

    def background(self, r, w, h):
        """The banner for w x h as RGBA bytes: the speckle tile across the screen, the speech bubble as wide as the
        screen with its top bubble_top art rows below top, and the dinosaurs in the middle standing on it. The tile and
        bubble are drawn at scale, the dinosaurs at dinos_scale (their own art pixel), every art pixel whole."""
        b = r["background"]
        size = b["sizes"].get(f"{w}x{h}")
        if not size:
            sys.exit(f"build_theme: pixel: art.json has no background for {w}x{h}")
        k, kd, top = size["scale"], size["dinos_scale"], size["top"]
        tw, th, tile = png_read(os.path.join(self.texts_dir, b["tile"]))
        out = bytearray(w * h * 4)
        for y in range(h):
            row = (y // k % th) * tw
            for x in range(w):
                o = (row + x // k % tw) * 4
                out[(y * w + x) * 4:(y * w + x) * 4 + 4] = tile[o:o + 4]

        def put(px, sw, x, y, sx, sy):
            o = (sy * sw + sx) * 4
            if px[o + 3] and 0 <= x < w and 0 <= y < h:
                out[(y * w + x) * 4:(y * w + x) * 4 + 4] = px[o:o + 4]
        bw, bh, bp = png_read(os.path.join(self.texts_dir, b["bubble"]))
        keep_l, keep_r, mid = b["bubble_left"] * k, b["bubble_right"], b["bubble_column"]
        right_w = (bw - keep_r) * k
        y0 = top + b["bubble_top"] * k
        for y in range(bh * k):  # the bubble: its ends whole, its middle column repeated between them
            for x in range(w):
                sx = x // k if x < keep_l else keep_r + (x - (w - right_w)) // k if x >= w - right_w else mid
                put(bp, bw, x, y0 + y, sx, y // k)
        dw, dh, dp = png_read(os.path.join(self.texts_dir, b["dinos"]))
        left = (w - dw * kd) // 2
        for y in range(dh * kd):  # the dinosaurs, whole, in the middle, their feet on the bubble's top
            for x in range(dw * kd):
                put(dp, dw, left + x, y0 - dh * kd + y, x // kd, y // kd)
        return bytes(out)

    def tile(self, r):
        """The speckle tile at tile_scale, as (w, h, RGBA bytes)."""
        b, k = r["background"], r["background"]["tile_scale"]
        tw, th, tile = png_read(os.path.join(self.texts_dir, b["tile"]))
        out = bytearray()
        for y in range(th * k):
            for x in range(tw * k):
                o = ((y // k) * tw + x // k) * 4
                out += tile[o:o + 4]
        return tw * k, th * k, bytes(out)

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

    def prep(self, inputs):
        r, d = self.recipe(), self.src_out
        for size in r["background"]["sizes"]:
            w, h = (int(v) for v in size.split("x"))
            png_write(os.path.join(d, "art", f"home-{w}x{h}.png"), w, h, self.background(r, w, h))
        tw, th, tile = self.tile(r)
        png_write(os.path.join(d, r["background"]["tile_out"]), tw, th, tile)
        for _key, f in sorted(r["icons"].items()):
            dst = os.path.join(d, f["to"])
            if f["from"].startswith("menu:"):
                size = r["menu_icon"]["size"]
                png_write(dst, size, size, self.menu_icon(f["from"][5:], size, r))
            else:
                copy(inputs[f"themes/pixel/{f['from']}"], dst)
        for f in self.FONTS:
            copy(os.path.join(self.texts_dir, f), os.path.join(d, f))


class Cart(Theme):
    """Cart: PaperPlane's own artwork in themes/cart/, used as it is; the home screen's carts composed from the frames."""
    name = "cart"
    comment = ("Cart for the menu's Theme setting (scripts/build_theme.py): the files it reads (inputs: themes/cart/theme.txt "
               "and what it names) and every file it makes (outputs), SHA-256. The artwork is PaperPlane's own "
               "(GPL-3.0-or-later, themes/cart/README.txt); its font is SIL OFL 1.1. make_frontend.py packs only outputs "
               "that match.")
    source = "PaperPlane (themes/cart)"
    ICONS = "art/icons/"  # the home screen's pictures, made here (icon.<KEY> values under this folder)
    MENU_ICON_FILL = (4, 5)  # the menu's own icons: their shapes at this share of the box (as Pixel's)
    MENU_ICON_SIZE = 264

    def values(self):
        """theme.txt's [theme] keys (the size sections hold no file this prep makes)."""
        out = {}
        with open(os.path.join(self.texts_dir, "theme.txt")) as fh:
            for line in fh:
                line = line.strip()
                if line.startswith("["):
                    if line != "[theme]":
                        break
                    continue
                if "=" in line and not line.startswith("#"):
                    k, v = (t.strip() for t in line.split("=", 1))
                    out[k] = v
        return out

    def named(self):
        """Every file theme.txt names that is in themes/cart (all sections), in the file's order; not the icons."""
        out = []
        with open(os.path.join(self.texts_dir, "theme.txt")) as fh:
            for line in fh:
                m = re.match(r"\s*[\w.]+\s*=\s*(\S+\.(?:png|jpg|ttf))\s*$", line)
                if m and not m.group(1).startswith(self.ICONS) and m.group(1) not in out:
                    out.append(m.group(1))
        return out

    def inputs(self):
        need = {f"themes/cart/{rel}": os.path.join(self.texts_dir, rel) for rel in self.named()}
        need.update(self.own_inputs())
        return need

    @staticmethod
    def tint(px, t):
        """The converter's frame.<KEY>.tint (tools/themec tint_overlay) on straight-alpha RGBA bytes: each channel c of
        a pixel drawn at all becomes 2 c t / 255 under 128, else 255 - 2 (255 - c)(255 - t) / 255."""
        out = bytearray(px)
        for i in range(0, len(out), 4):
            if out[i + 3]:
                for k in range(3):
                    c = out[i + k]
                    out[i + k] = 2 * c * t[k] // 255 if c < 128 else 255 - 2 * (255 - c) * (255 - t[k]) // 255
        return bytes(out)

    @staticmethod
    def over(base, top):
        """top drawn over base, both straight-alpha RGBA bytes of one size."""
        out = bytearray(base)
        for i in range(0, len(out), 4):
            ta = top[i + 3]
            if not ta:
                continue
            ba = out[i + 3]
            a = ta * 255 + ba * (255 - ta)  # x 255
            for k in range(3):
                out[i + k] = (top[i + k] * ta * 255 + out[i + k] * ba * (255 - ta) + a // 2) // a
            out[i + 3] = (a + 127) // 255
        return bytes(out)

    def menu_icon(self, key, colour):
        """The menu's own icon of key (art/icons/icons.py) MENU_ICON_SIZE square in colour (rrggbb), as Pixel's."""
        sys.path.insert(0, os.path.join(ROOT, "art", "icons"))
        import icons
        shapes = dict(icons.ICONS).get(key)
        if not shapes:
            sys.exit(f"build_theme: cart: no menu icon {key}")
        size, (num, den) = self.MENU_ICON_SIZE, self.MENU_ICON_FILL
        n = (size * num + den // 2) // den
        cov = icons.render(shapes(), n)
        rgb = bytes.fromhex(colour)
        out = bytearray(size * size * 4)
        at = (size - n) // 2
        for y in range(n):
            for x in range(n):
                a = cov[y * n + x] * 17
                if a:
                    o = ((at + y) * size + at + x) * 4
                    out[o:o + 4] = rgb + bytes([a])
        return size, size, bytes(out)

    def prep(self, inputs):
        d, v = self.src_out, self.values()
        for rel in self.named():
            copy(inputs[f"themes/cart/{rel}"], os.path.join(d, rel))
        for key, rel in v.items():
            if not key.startswith("icon.") or not rel.startswith(self.ICONS):
                continue
            sysk = key[5:]
            frame = v.get(f"frame.{sysk}.picture")
            if frame:  # the system's cart as the Shelf draws it: tinted, its sides in their first colour, its overlay and its
                # upright picture over it, its label area as it is
                w, h, px = png_read(os.path.join(self.texts_dir, frame))
                if f"frame.{sysk}.tint" in v:
                    px = self.tint(px, bytes.fromhex(v[f"frame.{sysk}.tint"]))
                if f"frame.{sysk}.sides" in v:
                    _w, _h, spx = png_read(os.path.join(self.texts_dir, v[f"frame.{sysk}.sides"]))
                    px = self.over(px, self.tint(spx, bytes.fromhex(v[f"frame.{sysk}.sides.colours"].split(",")[0])))
                if f"frame.{sysk}.overlay" in v:
                    ow, oh, opx = png_read(os.path.join(self.texts_dir, v[f"frame.{sysk}.overlay"]))
                    if (ow, oh) != (w, h):
                        sys.exit(f"build_theme: cart: {v[f'frame.{sysk}.overlay']} is not {frame}'s size")
                    px = self.over(px, opx)
                if f"frame.{sysk}.upright" in v:
                    uw, uh, upx = png_read(os.path.join(self.texts_dir, v[f"frame.{sysk}.upright"]))
                    ux, uy = (int(n) for n in v[f"frame.{sysk}.upright.pos"].split())
                    whole = bytearray(w * h * 4)
                    for y in range(uh):
                        at = ((uy + y) * w + ux) * 4
                        whole[at:at + uw * 4] = upx[y * uw * 4:(y + 1) * uw * 4]
                    px = self.over(px, bytes(whole))
            elif v.get(f"frame.{sysk}.label"):  # bare (discs): its default label as the Shelf draws it, at its shape
                w, h, px = png_read(os.path.join(self.texts_dir, v[f"frame.{sysk}.label"]))
            else:  # no cart or label of its own (PICO-8, Settings): the menu's icon in the text's colour
                w, h, px = self.menu_icon(sysk, v["colour.text"])
            png_write(os.path.join(d, rel), w, h, px)


THEMES = {t.name: t for t in (ArtBookNext(), Pixel(), Cart())}


def build(theme, pins, update, tool):
    """Prep and convert one theme: (inputs' SHA-256, outputs' SHA-256, seconds the converter took)."""
    need = theme.inputs()
    got = {}
    for rel, p in sorted(need.items()):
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
    shutil.rmtree(theme.src_out, ignore_errors=True)
    os.makedirs(theme.src_out)
    copy(os.path.join(theme.texts_dir, "theme.txt"), os.path.join(theme.src_out, "theme.txt"))
    copy(os.path.join(theme.texts_dir, "README.txt"), os.path.join(theme.src_out, "README.txt"))
    theme.prep(need)
    tmp = os.path.join(TMP, theme.name)
    shutil.rmtree(tmp, ignore_errors=True)
    os.makedirs(tmp)
    cps, strings, report = os.path.join(tmp, "cjk.cps"), os.path.join(tmp, "strings.txt"), os.path.join(tmp, "report.txt")
    with open(cps, "w") as fh:
        fh.write("".join(f"{c}\n" for c in cjk_cps()))
    with open(strings, "w") as fh:
        fh.write(strings_text())
    shutil.rmtree(theme.out, ignore_errors=True)
    sizes = sorted({s for v in SIZES.values() for s in v})
    cmd = [tool, "--strict", "--copy-texts", "--strings", strings, "--cjk", CJK_FONT, "--cjk-cps", cps, "--report", report]
    for w, h in sizes:
        cmd += ["--size", f"{w}x{h}"]
    t0 = time.monotonic()
    r = subprocess.run(cmd + [theme.src_out, theme.out], capture_output=True, text=True,
                       env=dict(os.environ, ASAN_OPTIONS="detect_leaks=0"))
    seconds = time.monotonic() - t0
    text = ""
    if os.path.exists(report):
        with open(report) as fh:
            text = fh.read()
    # A built-in theme builds clean: only the scroll bars' advisory contrast may be noted.
    noise = [ln for ln in text.splitlines() if ln.startswith("warning:") and not ln.startswith("warning: readability: line ")]
    if r.returncode or noise:
        sys.exit(f"build_theme: {theme.name}: ppthemec exit {r.returncode}\n{text}{r.stdout}{r.stderr}")
    for n in theme.licences():
        copy(os.path.join(theme.texts_dir, n), os.path.join(theme.out, n))
    copy(CJK_LICENCE, os.path.join(theme.out, os.path.basename(CJK_LICENCE)))
    outs = {}
    for d, _, names in sorted(os.walk(theme.out)):
        for n in sorted(names):
            p = os.path.join(d, n)
            outs[os.path.relpath(p, theme.out)] = sha256(p)
    return got, outs, seconds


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


def tool_versions(names, tool):
    v = {"ppthemec": run([tool, "--version"]).stdout.split(" (")[0].strip()}
    if "rsvg-convert" in names:
        v["rsvg-convert"] = run(["rsvg-convert", "--version"]).stdout.splitlines()[0].strip()
    return v


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--update", action="store_true")
    ap.add_argument("--theme", choices=sorted(THEMES), action="append", help="only this theme (repeatable); default every one")
    args = ap.parse_args()
    tool = converter()
    for name in args.theme or list(THEMES):
        theme = THEMES[name]
        pins = {}
        if os.path.exists(theme.pins):
            with open(theme.pins) as fh:
                pins = json.load(fh)
        elif not args.update:
            sys.exit(f"build_theme: no {theme.pins}: run with --update once")
        got, outs, seconds = build(theme, pins, args.update, tool)
        total = sum(os.path.getsize(os.path.join(theme.out, r)) for r in outs)
        timing = f"converted in {seconds:.1f} s"
        if args.update:
            pins = {"comment": theme.comment, "source": theme.source, "tools": tool_versions(theme.tool_names, tool),
                    "inputs": got, "outputs": outs}
            with open(theme.pins, "w") as fh:
                json.dump(pins, fh, indent=1, sort_keys=False)
                fh.write("\n")
            print(f"build_theme: {name}: pins written, {len(outs)} files, {total} bytes, {timing}")
            continue
        want = pins.get("outputs", {})
        bad = sorted({r for r in outs if want.get(r) != outs[r]} | {r for r in want if r not in outs})
        if bad:
            sys.exit(f"build_theme: {name}: outputs differ from the pins: " + ", ".join(bad[:20]) + (" ..." if len(bad) > 20 else ""))
        print(f"build_theme: {name}: ok, {len(outs)} files, {total} bytes, as pinned, {timing}")


if __name__ == "__main__":
    main()
