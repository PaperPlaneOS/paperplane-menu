#!/usr/bin/env python3
"""Builds the menu's Chinese glyph file, out/fonts/cjk-sc.bin (format: src/core/cjk.h), and checks its inputs and
output against fonts/cjk-sc.json. Build tool only: it runs on the Mac with Homebrew's FreeType. Run with python3 -I:

  python3 -I scripts/build_cjk.py              build, then compare the inputs, the output and src/core/cjk_builtin.h
                                               with the pins
  python3 -I scripts/build_cjk.py --update     build and write the pins and src/core/cjk_builtin.h (a deliberate change)
  python3 -I scripts/build_cjk.py --measure    also print what Big5's common characters would add (nothing is changed)

The glyphs: every wide code point (WIDE, as src/core/draw.c pp_cp_wide) that Noto Sans SC Regular has and that is in
GB2312, in the 3500 common characters (fonts/cjk-tgh-3500.txt) or in a translation of lang/zh.po. The catalogue's
characters come first, in code point order, so that the menu's own text lies in the file's first pages; then the rest
in code point order. The font: out/src/NotoSansSC-Regular.otf (third_party/pins.json, scripts/fetch_sources.sh), OFL-1.1
(fonts/OFL-NotoSansSC.txt). FreeType's output can change with its version, so the output's SHA-256 is pinned.

src/core/cjk_builtin.h holds the file's glyphs for the language list's "简体中文" (src/core/lang.c), so that the list
draws them without opening the file."""
import argparse
import hashlib
import json
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
import lang_mo  # noqa: E402

PINS = os.path.join(ROOT, "fonts", "cjk-sc.json")
TGH = os.path.join(ROOT, "fonts", "cjk-tgh-3500.txt")
FONT = os.path.join(ROOT, "out", "src", "NotoSansSC-Regular.otf")
SOURCES = os.path.join(ROOT, "third_party", "pins.json")
OUT_DIR = os.path.join(ROOT, "out", "fonts")
OUT = os.path.join(OUT_DIR, "cjk-sc.bin")
TOOLS = os.path.join(ROOT, "out", "cjk-tools")
BUILTIN = os.path.join(ROOT, "src", "core", "cjk_builtin.h")
BREW = "/opt/homebrew/opt"
# The language list's name for Chinese (src/core/lang.c pp_langs): drawn from the menu's own glyphs.
BUILTIN_TEXT = "简体中文"
REC = 260
# Code points drawn two columns wide (src/core/draw.c pp_cp_wide: the same ranges).
WIDE = ((0x1100, 0x115F), (0x2E80, 0x303E), (0x3041, 0x33FF), (0x3400, 0x4DBF), (0x4E00, 0x9FFF), (0xA000, 0xA4CF),
        (0xAC00, 0xD7A3), (0xF900, 0xFAFF), (0xFE30, 0xFE4F), (0xFF01, 0xFF60), (0xFFE0, 0xFFE6), (0x20000, 0x3FFFD))


def wide(cp):
    return any(a <= cp <= b for a, b in WIDE)


def sha256(path):
    with open(path, "rb") as fh:
        return hashlib.sha256(fh.read()).hexdigest()


def run(cmd):
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit(f"build_cjk: {' '.join(cmd)} failed:\n{r.stdout}{r.stderr}")
    return r.stdout


def tool():
    os.makedirs(TOOLS, exist_ok=True)
    exe = os.path.join(TOOLS, "ppcjk")
    run(["cc", "-O2", "-Wall", f"-I{BREW}/freetype/include/freetype2", "-o", exe,
         os.path.join(ROOT, "scripts", "cjk", "ppcjk.c"), f"-L{BREW}/freetype/lib", "-lfreetype"])
    return exe


def gb2312():
    """GB2312's characters (rows 1-87), by Python's codec."""
    out = set()
    for hi in range(0xA1, 0xF8):
        for lo in range(0xA1, 0xFF):
            try:
                out.add(ord(bytes((hi, lo)).decode("gb2312")))
            except UnicodeDecodeError:
                pass
    return out


def big5_common():
    """Big5's common characters (A440-C67E), by Python's codec."""
    out = set()
    for hi in range(0xA4, 0xC7):
        for lo in list(range(0x40, 0x7F)) + list(range(0xA1, 0xFF)):
            if (hi, lo) > (0xC6, 0x7E):
                continue
            try:
                out.add(ord(bytes((hi, lo)).decode("big5")))
            except UnicodeDecodeError:
                pass
    return out


def tgh():
    with open(TGH, encoding="utf-8") as fh:
        chars = "".join(l.strip() for l in fh if not l.startswith("#"))
    if len(chars) != 3500:
        sys.exit(f"build_cjk: {TGH}: {len(chars)} characters, want 3500")
    return {ord(c) for c in chars}


def catalogue_cps():
    """The wide code points of lang/zh.po's translations, and of the language list's name."""
    cps = {ord(c) for c in BUILTIN_TEXT}
    for e in lang_mo.parse(os.path.join(ROOT, "lang", "zh.po")):
        if e["msgid"] or e["msgctxt"] is not None:
            cps |= {ord(c) for s in e["msgstr"] for c in s}
    return {c for c in cps if wide(c)}


def plan(exe):
    """The code points in record order, and the catalogue's (all of them must be in the font)."""
    have = {int(l) for l in run([exe, "cmap", FONT]).split()}
    ui = catalogue_cps()
    lacking = sorted(ui - have)
    if lacking:
        sys.exit("build_cjk: not in the font: " + " ".join(f"U+{c:04X}" for c in lacking))
    rest = {c for c in gb2312() | tgh() if wide(c) and c in have and c <= 0xFFFF} - ui
    return sorted(ui) + sorted(rest), ui, have


def records(data):
    """{code point: its REC-byte record} of a glyph file."""
    n = int.from_bytes(data[8:12], "little")
    at = int.from_bytes(data[12:16], "little")
    out = {}
    for i in range(n):
        e = data[32 + 4 * i:36 + 4 * i]
        cp, rec = int.from_bytes(e[:2], "little"), int.from_bytes(e[2:], "little")
        out[cp] = data[at + rec * REC:at + (rec + 1) * REC]
    return out


def builtin_header(data):
    recs = records(data)
    lines = ["/* Generated by scripts/build_cjk.py from fonts/cjk-sc.bin's glyphs. Do not edit.",
             " * The language list's name for Chinese, drawn without opening the glyph file (src/core/cjk.c). The glyphs",
             " * are bitmaps of Noto Sans SC Regular 2.004, Copyright 2014-2021 Adobe, SIL Open Font License 1.1",
             " * (fonts/OFL-NotoSansSC.txt). Records as in src/core/cjk.h: the 24 x 24, 32 x 32 and 20 x 20 cells. */",
             "#ifndef PP_CJK_BUILTIN_H", "#define PP_CJK_BUILTIN_H", "#include <stdint.h>", "",
             f"#define PP_CJK_BUILTIN {len(BUILTIN_TEXT)}",
             "static const uint16_t pp_cjk_builtin_cp[PP_CJK_BUILTIN] = { "
             + ", ".join(f"0x{ord(c):04X}" for c in BUILTIN_TEXT) + " };",
             f"static const uint8_t pp_cjk_builtin[PP_CJK_BUILTIN][{REC}] = {{"]
    for c in BUILTIN_TEXT:
        r = recs[ord(c)]
        lines.append(f"\t{{ /* {c} */")
        for i in range(0, REC, 20):
            lines.append("\t\t" + ",".join(f"0x{b:02x}" for b in r[i:i + 20]) + ",")
        lines.append("\t},")
    lines += ["};", "", "#endif", ""]
    return "\n".join(lines)


def measure(have, cps):
    extra = {c for c in big5_common() if wide(c) and c in have} - set(cps)
    n = len(cps) + len(extra)
    size = ((32 + 4 * n + 4095) // 4096) * 4096 + REC * n
    print(f"build_cjk: Big5 common would add {len(extra)} glyphs: {n} glyphs, {size} bytes "
          f"(+{size - os.path.getsize(OUT)} bytes)")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--update", action="store_true")
    ap.add_argument("--measure", action="store_true")
    args = ap.parse_args()
    with open(SOURCES) as fh:
        want_font = json.load(fh)["sources"]["noto_sans_sc_regular"]["sha256"]
    if not os.path.isfile(FONT) or sha256(FONT) != want_font:
        sys.exit(f"build_cjk: {FONT} missing or not as pinned: sh scripts/fetch_sources.sh")
    exe = tool()
    cps, ui, have = plan(exe)
    os.makedirs(OUT_DIR, exist_ok=True)
    lst = os.path.join(TOOLS, "cjk-sc.cps")
    with open(lst, "w") as fh:
        fh.write("".join(f"{c}\n" for c in cps))
    run([exe, "build", FONT, lst, OUT])
    with open(OUT, "rb") as fh:
        data = fh.read()
    header = builtin_header(data)
    got = {"inputs": {"NotoSansSC-Regular.otf": want_font, "fonts/cjk-tgh-3500.txt": sha256(TGH)},
           "glyphs": len(cps), "catalogue_glyphs": len(ui), "bytes": len(data), "output": sha256(OUT)}
    if args.update:
        pins = {"comment": "The menu's Chinese glyph file (scripts/build_cjk.py, format src/core/cjk.h): its inputs and its "
                           "output, SHA-256. lang/zh.po's characters are an input too: a translation with a character new "
                           "to the catalogue changes the output. OFL-1.1 (fonts/OFL-NotoSansSC.txt). make_frontend.py packs "
                           "only an output that matches.",
                "tools": {"freetype": os.path.basename(os.path.realpath(os.path.join(BREW, "freetype")))}, **got}
        with open(PINS, "w") as fh:
            json.dump(pins, fh, indent=1)
            fh.write("\n")
        with open(BUILTIN, "w") as fh:
            fh.write(header)
        print(f"build_cjk: pins written, {len(cps)} glyphs ({len(ui)} from the catalogue), {len(data)} bytes")
    else:
        if not os.path.exists(PINS):
            sys.exit(f"build_cjk: no {PINS}: run with --update once")
        with open(PINS) as fh:
            pins = json.load(fh)
        bad = [k for k in got if pins.get(k) != got[k]]
        if bad:
            sys.exit("build_cjk: differs from fonts/cjk-sc.json: " + ", ".join(bad) +
                     " (a new character in lang/zh.po: run with --update)")
        with open(BUILTIN) as fh:
            if fh.read() != header:
                sys.exit("build_cjk: src/core/cjk_builtin.h is not the file's glyphs: run with --update")
        print(f"build_cjk: ok, {len(cps)} glyphs, {len(data)} bytes, as pinned")
    if args.measure:
        measure(have, cps)


if __name__ == "__main__":
    main()
