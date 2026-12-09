#!/usr/bin/env python3
"""Builds the Art Book Next theme folder for the carousel screen (src/features/carousel.c) into
out/theme/art-book-next/, from the theme's own files and themes/art-book-next/theme.txt, and checks every input and
output against themes/art-book-next.json. Build tool only: it runs on the Mac with Homebrew's libpng, FreeType, liblz4
and rsvg-convert. Run with python3 -I.

  python3 -I scripts/build_theme.py            # build, then compare every input and output with the pins
  python3 -I scripts/build_theme.py --update   # build and write the pins (a deliberate change only)

The theme's files (Art Book Next for ES-DE by anthonycaccese, CC BY-NC-SA 2.0, used with the author's permission):
PP_ABN_SRC, default themes/art-book-next/upstream (vendored unchanged; read only, never run). Each file read must have
its pinned SHA-256 before anything is made from it.

Made for every screen size a platform's devices have (SIZES): one pack per size (src/features/themepack.h) holding each
system's artwork and logo fitted to the screen and glyph atlases of the theme's fonts at the sizes theme.txt gives
(the same sums as src/features/themefile.h), in PACK_ORDER; beside the packs theme.txt, README.txt and the OFL-*.txt
licences. Item formats: scripts/theme/ppimg.c and ppfont.c."""
import argparse
import hashlib
import json
import os
import shutil
import struct
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
from systems_list import chip_systems  # noqa: E402  the chips' lists (src/core/systems.h)
import lang_mo  # noqa: E402  the menu's catalogues

PINS = os.path.join(ROOT, "themes", "art-book-next.json")
TEXTS = os.path.join(ROOT, "themes", "art-book-next")
OUT = os.path.join(ROOT, "out", "theme", "art-book-next")
TOOLS = os.path.join(ROOT, "out", "theme-tools")
DEFAULT_SRC = os.path.join(TEXTS, "upstream")  # the theme's own files, vendored (upstream/SOURCE.txt)
BREW = "/opt/homebrew/opt"

# The menu's system folder (src/core/systems.c) -> the theme's system name (its artwork and logo file names).
THEIRS = {"GBA": "gba", "GBC": "gbc", "GB": "gb", "SGB": "sgb", "NES": "nes", "SNES": "snes", "N64": "n64",
          "MD": "megadrive", "SMS": "mastersystem", "GG": "gamegear", "SG1000": "sg-1000", "SEGACD": "megacd",
          "32X": "sega32x", "DC": "dreamcast", "PS": "psx", "PSP": "psp", "PCE": "pcengine", "NGP": "ngp",
          "NGPC": "ngpc", "WSC": "wonderswancolor", "PKM": "pokemini", "PICO8": "pico8", "PORTS": "ports"}
# The Settings entry's artwork (theme.txt files.settings) is the theme's "tools"; the fallback entry's
# (files.fallback) the theme's "_default".
EXTRA_THEIRS = {"files.settings": "tools", "files.fallback": "_default"}

# The screen sizes per platform (Makefile PLATFORM): the H700 frontend serves every H700 panel size
# (src/core/ui.c pp_ui_layout_check's seven); rk3326 the V4 (720x540) and the R36S V30 (640x480).
SIZES = {
    "rk3326": [(720, 540), (640, 480)],
    "h700": [(720, 540), (720, 480), (640, 480), (720, 720), (854, 480), (960, 720), (1024, 768)],
}
THEME_FILE = os.path.join(TEXTS, "theme.txt")  # the theme's values (src/features/themefile.h), read by the menu too
# The coverage curve of each font face's atlas (x1000, scripts/theme/ppfont.c): a little bolder for light
# text on dark. A build choice, not in theme.txt (the menu never needs it).
GAMMA = {"medium": 850, "light": 800, "logo": 900}
# The font faces' files in the theme's _inc/fonts (theme.xml fontRegular, fontLight, fontLogo).
FACES = {"medium": "Mulish-Medium.ttf", "light": "Mulish-Light.ttf", "logo": "ChangaOne-Italic.ttf"}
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
    (None, "A Open    Start Settings"), (None, "Recent"), (None, "Settings"), (None, "%d game"), (None, "%s \u00b7 %s"),
    (None, "%d:%02d am"), (None, "%d:%02d pm"), (None, "Vol %d"), (None, "Light %d")]
# The pack (src/features/themepack.h): its header's magic, one index entry's name bytes, the most items.
PACK_MAGIC = b"PPPACK1\0"
PACK_NAME = 56
PACK_MAX_ITEMS = 128
# PACK_ORDER: the items in the order the menu's loader asks for them at boot (src/features/carousel.c request): the
# fonts at Normal text size (help, status, info, name), the fallback and Settings entries' art, then each
# system's art and logo in the chips' order (src/core/systems.h), the first system being the one selected at
# boot; the fonts only Large text size uses last. One read near the start brings in the first screen's.


def millionths(v):
    """A theme.txt number as src/features/themefile.c keeps it: millionths, rounded half up."""
    whole, _, frac = v.partition(".")
    scale = 10 ** len(frac)
    return int(whole) * 1000000 + (int(frac or "0") * 1000000 * 2 + scale) // (2 * scale)


def of(m, n):
    """src/features/themefile.h tf_of: millionths of n, rounded."""
    return (m * n + 500000) // 1000000


def read_theme():
    """theme.txt's [all] keys and each shape's keys (with [all]'s defaults), as strings. The menu's parser
    (src/features/themefile.c) is the strict one; a unit test reads this same file with it."""
    every, shapes, cur = {}, {}, None
    with open(THEME_FILE) as fh:
        for line in fh:
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            if line == "[all]":
                cur = every
            elif line.startswith("[shape ") and line.endswith("]"):
                w, h = line[7:-1].split(":")
                cur = shapes.setdefault((int(w), int(h)), {})
            else:
                k, _, v = line.partition("=")
                cur[k.strip()] = v.strip()
    return every, {sh: {**every, **v} for sh, v in shapes.items()}


def shape_of(shapes, w, h):
    """The nearest shape (the same sum as src/features/themefile.c tf_shape_for; the first of a tie)."""
    best, bestd = None, None
    for sw, sh in shapes:
        d = abs(w * sh * 1000 // (h * sw) - 1000)
        if bestd is None or d < bestd:
            best, bestd = (sw, sh), d
    return shapes[best]


def font_px(every, role, large, h):
    return of(millionths(every[f"font.{role}.size{'_large' if large else ''}"]), h)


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


def tool_versions():
    v = {}
    for name, cmd in (("rsvg-convert", ["rsvg-convert", "--version"]),):
        v[name] = run(cmd).splitlines()[0].strip()
    for lib in ("libpng", "freetype", "lz4"):
        p = os.path.realpath(os.path.join(BREW, lib))
        v[lib] = os.path.basename(p)
    return v


def inputs_needed():
    """The theme's files this build reads: relative path -> what for."""
    need = {}
    for ours, theirs in THEIRS.items():
        need[f"_inc/systems/artwork/{theirs}.png"] = "art"
        need[f"_inc/systems/logos/{theirs}.svg"] = "logo"
    for theirs in EXTRA_THEIRS.values():
        need[f"_inc/systems/artwork/{theirs}.png"] = "art"
    for f in FACES.values():
        need[f"_inc/fonts/{f}"] = "font"
    return need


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


def build(src, pins, update):
    need = inputs_needed()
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
            sys.exit("build_theme: inputs differ from the pins: " + ", ".join(sorted(set(bad))))
    tools()
    if os.path.exists(OUT):
        shutil.rmtree(OUT)
    os.makedirs(OUT)
    tmp = os.path.join(ROOT, "out", "theme-tmp")
    shutil.rmtree(tmp, ignore_errors=True)
    os.makedirs(tmp)
    items = os.path.join(tmp, "items")  # every item, at its name; packed per size below
    every, shapes = read_theme()
    if every.get("art.fit") != "height":
        sys.exit("build_theme: theme.txt art.fit: only height is made")
    art_alpha = of(millionths(every["art.opacity"]), 255)
    sizes = sorted({s for v in SIZES.values() for s in v})
    keys = {**THEIRS, **{every[k]: v for k, v in EXTRA_THEIRS.items()}}
    ppimg, ppfont = os.path.join(TOOLS, "ppimg"), os.path.join(TOOLS, "ppfont")
    for h in sorted({h for _, h in sizes}):
        for ours, theirs in sorted(keys.items()):
            # The carousel's stripes are the screen's height; never wider than the source's shape.
            out = os.path.join(items, path_of(every["files.art"], h=h, key=ours))
            os.makedirs(os.path.dirname(out), exist_ok=True)
            run([ppimg, os.path.join(src, f"_inc/systems/artwork/{theirs}.png"), out, "4096", str(h), str(art_alpha)])
    for w, h in sizes:
        sh = shape_of(shapes, w, h)
        bw, bh = of(millionths(sh["logo.w"]), w), of(millionths(sh["logo.h"]), h)
        for ours, theirs in sorted(THEIRS.items()):
            png = os.path.join(tmp, f"logo-{w}x{h}-{ours}.png")
            out = os.path.join(items, path_of(every["files.logo"], w=w, h=h, key=ours))
            os.makedirs(os.path.dirname(out), exist_ok=True)
            run(["rsvg-convert", "-w", str(bw), "-h", str(bh), "-a", "-o", png, os.path.join(src, f"_inc/systems/logos/{theirs}.svg")])
            run([ppimg, png, out, str(bw), str(bh), "255"])
    fonts = sorted({(every[f"font.{r}.face"], font_px(every, r, large, h)) for r in ROLES for _, h in sizes for large in (0, 1)})
    for face, px in fonts:
        out = os.path.join(items, path_of(every["files.font"], face=face, px=px))
        os.makedirs(os.path.dirname(out), exist_ok=True)
        run([ppfont, os.path.join(src, "_inc/fonts", FACES[face]), str(px), out, str(GAMMA[face])])
    cps = os.path.join(tmp, "cjk.cps")
    with open(cps, "w") as fh:
        fh.write("".join(f"{c}\n" for c in cjk_cps()))
    for px in sorted({px for _, px in fonts}):
        out = os.path.join(items, path_of(every["files.font"], face=CJK_FACE, px=px))
        run([ppfont, CJK_FONT, str(px), out, str(CJK_GAMMA), cps])
    for w, h in sizes:
        write_pack(os.path.join(OUT, path_of(every["files.pack"], w=w, h=h)), items, pack_order(every, w, h))
    for name in texts():
        shutil.copy(os.path.join(TEXTS, name), os.path.join(OUT, name))
    shutil.copy(CJK_LICENCE, os.path.join(OUT, os.path.basename(CJK_LICENCE)))
    shutil.rmtree(tmp)
    outs = {}
    for d, _, names in sorted(os.walk(OUT)):
        for n in sorted(names):
            p = os.path.join(d, n)
            outs[os.path.relpath(p, OUT)] = sha256(p)
    return got, outs


def pack_order(every, w, h):
    """The item names of the w x h pack, in PACK_ORDER."""
    fonts = {large: [path_of(every["files.font"], face=every[f"font.{r}.face"], px=font_px(every, r, large, h)) for r in ROLES]
             for large in (0, 1)}
    names = fonts[0] + [path_of(every["files.art"], w=w, h=h, key=every[k]) for k in ("files.fallback", "files.settings")]
    for key in THEIRS:  # the chips' order (src/core/systems.h)
        names += [path_of(every["files.art"], w=w, h=h, key=key), path_of(every["files.logo"], w=w, h=h, key=key)]
    names += fonts[1]
    # The Chinese atlases last (Normal's, then Large's): English never reads them.
    names += [path_of(every["files.font"], face=CJK_FACE, px=font_px(every, r, large, h)) for large in (0, 1) for r in ROLES]
    return list(dict.fromkeys(names))  # each once, where it first comes


def write_pack(path, items, names):
    """A pack (src/features/themepack.h): the header, the index, then the items back to back."""
    if not 1 <= len(names) <= PACK_MAX_ITEMS:
        sys.exit(f"build_theme: {len(names)} items for {path}")
    blobs = []
    for n in names:
        if len(n.encode()) >= PACK_NAME:
            sys.exit(f"build_theme: item name {n} over {PACK_NAME - 1} bytes")
        with open(os.path.join(items, n), "rb") as fh:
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


def texts():
    """The menu's files beside the packs (theme.txt, README.txt, the OFL texts): themes/art-book-next's files, not its
    upstream/ folder."""
    return sorted(n for n in os.listdir(TEXTS) if os.path.isfile(os.path.join(TEXTS, n)))


def files_for(platform):
    """The theme files a platform's frontend ships (scripts/make_frontend.py): theme.txt and the texts, and the
    pack of each of its screen sizes (every system's art and logo in it: the chips' lists are checked to be the
    theme's systems). Relative to OUT."""
    every, shapes = read_theme()
    chip = "h700" if platform == "h700" else "rk3326"
    missing = [k for k in chip_systems(chip) if k not in THEIRS]
    if missing:
        sys.exit(f"build_theme: no Art Book Next art for {missing}")
    names = set(texts()) | {os.path.basename(CJK_LICENCE)}
    for w, h in SIZES[platform]:
        names.add(path_of(every["files.pack"], w=w, h=h))
    return sorted(names)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--update", action="store_true")
    ap.add_argument("--src", default=os.environ.get("PP_ABN_SRC", DEFAULT_SRC))
    args = ap.parse_args()
    pins = {}
    if os.path.exists(PINS):
        with open(PINS) as fh:
            pins = json.load(fh)
    elif not args.update:
        sys.exit(f"build_theme: no {PINS}: run with --update once")
    got, outs = build(args.src, pins, args.update)
    total = sum(os.path.getsize(os.path.join(OUT, r)) for r in outs)
    if args.update:
        pins = {
            "comment": "Art Book Next for the menu's Theme setting (scripts/build_theme.py): the theme's files it reads "
                       "(inputs) and every file it makes (outputs), SHA-256. The theme is CC BY-NC-SA 2.0 by anthonycaccese, used "
                       "with the author's permission; its fonts are SIL OFL 1.1. make_frontend.py packs only outputs that match.",
            "source": "Art Book Next for ES-DE, https://github.com/anthonycaccese/art-book-next-es-de (vendored: themes/art-book-next/upstream, PP_ABN_SRC)",
            "tools": tool_versions(),
            "inputs": got,
            "outputs": outs,
        }
        with open(PINS, "w") as fh:
            json.dump(pins, fh, indent=1, sort_keys=False)
            fh.write("\n")
        print(f"build_theme: pins written, {len(outs)} files, {total} bytes")
        return
    want = pins.get("outputs", {})
    bad = sorted({r for r in outs if want.get(r) != outs[r]} | {r for r in want if r not in outs})
    if bad:
        sys.exit("build_theme: outputs differ from the pins: " + ", ".join(bad[:20]) + (" ..." if len(bad) > 20 else ""))
    print(f"build_theme: ok, {len(outs)} files, {total} bytes, as pinned")


if __name__ == "__main__":
    main()
