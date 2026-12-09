#!/usr/bin/env python3
"""Builds the menu's cell font glyph files, out/fonts/<file> (format and files: src/core/cellfont.h), and checks their
inputs and outputs against fonts/cellfonts.json. Build tool only: it runs on the Mac with Homebrew's FreeType. Run with
python3 -I:

  python3 -I scripts/build_fonts.py            build, then compare the inputs and the outputs with the pins
  python3 -I scripts/build_fonts.py --update   build and write the pins (a deliberate change)

Each font's source is pinned in third_party/pins.json (scripts/fetch_sources.sh puts it in out/src); a font in an
archive is taken out of it with bsdtar into an empty folder of out/fonts-tools/ (nothing in it is run). The glyphs are
drawn by scripts/font/ppcells.c: smooth (anti-aliased) for an outline font, pixel (1-bit, a whole multiple of its
pixel grid) for a pixel font. FreeType's output can change with its version, so each output's SHA-256 is pinned.
Each file goes beside the menu with its licence (FONTS' "licence")."""
import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PINS = os.path.join(ROOT, "fonts", "cellfonts.json")
SOURCES = os.path.join(ROOT, "third_party", "pins.json")
TOOLS = os.path.join(ROOT, "out", "fonts-tools")
OUT_DIR = os.path.join(ROOT, "out", "fonts")
BREW = "/opt/homebrew/opt"
# Settings > Appearance > Font's fonts (src/core/cellfont.h pp_font_infos, the same files): the source (a key of
# third_party/pins.json), the font file in it (None: the source is the font), how it is drawn, the glyph file, the
# licence files that go beside it.
FONTS = {
    "rounded": {"source": "rounded_mplus", "member": "rounded-mplus-1m-medium.ttf", "mode": "smooth",
                "file": "rounded.bin", "licence": ["fonts/LICENSE-RoundedMplus.txt"]},
    "recursive": {"source": "recursive_mono_casual", "member": None, "mode": "smooth",
                  "file": "recursive.bin", "licence": ["fonts/OFL-Recursive.txt"]},
    # The Ubuntu Font Licence 1.0, 2(c): a modified version (a change of format counts) keeps the original's name and
    # adds "derivative X": Ubuntu Mono derivative PaperPlane.
    "ubuntu": {"source": "ubuntu_font_family", "member": "ubuntu-font-family-0.83/UbuntuMono-B.ttf", "mode": "smooth",
               "file": "ubuntu-mono-derivative-paperplane.bin", "licence": ["fonts/LICENCE-UbuntuFont.txt"]},
    "departure": {"source": "departure_mono", "member": "DepartureMono-1.500/DepartureMono-Regular.otf", "mode": "pixel",
                  "file": "departure.bin", "licence": ["fonts/OFL-DepartureMono.txt"]},
}


def sha256(path):
    with open(path, "rb") as fh:
        return hashlib.sha256(fh.read()).hexdigest()


def run(cmd):
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit(f"build_fonts: {' '.join(cmd)} failed:\n{r.stdout}{r.stderr}")
    return r.stdout


def font_file(name, f, sources):
    """The font's file: the pinned source, or the member taken out of it."""
    src = sources[f["source"]]
    path = os.path.join(ROOT, "out", "src", src["archive"])
    if not os.path.isfile(path) or sha256(path) != src["sha256"]:
        sys.exit(f"build_fonts: {path} missing or not as pinned: sh scripts/fetch_sources.sh")
    if not f["member"]:
        return path, {src["archive"]: src["sha256"]}
    folder = os.path.join(TOOLS, name)
    shutil.rmtree(folder, ignore_errors=True)
    os.makedirs(folder)
    run(["bsdtar", "-x", "-f", path, "-C", folder, f["member"]])
    font = os.path.join(folder, f["member"])
    return font, {src["archive"]: src["sha256"], os.path.basename(f["member"]): sha256(font)}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--update", action="store_true")
    args = ap.parse_args()
    with open(SOURCES) as fh:
        sources = json.load(fh)["sources"]
    os.makedirs(TOOLS, exist_ok=True)
    exe = os.path.join(TOOLS, "ppcells")
    run(["cc", "-O2", "-Wall", f"-I{BREW}/freetype/include/freetype2", "-o", exe,
         os.path.join(ROOT, "scripts", "font", "ppcells.c"), f"-L{BREW}/freetype/lib", "-lfreetype", "-lm"])
    os.makedirs(OUT_DIR, exist_ok=True)
    got = {}
    for name, f in FONTS.items():
        font, inputs = font_file(name, f, sources)
        out = os.path.join(OUT_DIR, f["file"])
        run([exe, f["mode"], font, out])
        got[name] = {"inputs": inputs, "mode": f["mode"], "file": f["file"], "bytes": os.path.getsize(out),
                     "output": sha256(out)}
    if args.update:
        pins = {"comment": "The menu's cell font glyph files (scripts/build_fonts.py, format src/core/cellfont.h): their "
                           "inputs and outputs, SHA-256. Each under its font's licence (THIRD_PARTY.md). make_frontend.py "
                           "packs only outputs that match.",
                "tools": {"freetype": os.path.basename(os.path.realpath(os.path.join(BREW, "freetype")))},
                "fonts": got}
        with open(PINS, "w") as fh:
            json.dump(pins, fh, indent=1)
            fh.write("\n")
        print("build_fonts: pins written, " + ", ".join(f"{n} {g['bytes']} bytes" for n, g in got.items()))
        return
    if not os.path.exists(PINS):
        sys.exit(f"build_fonts: no {PINS}: run with --update once")
    with open(PINS) as fh:
        pins = json.load(fh)["fonts"]
    bad = [n for n in got if pins.get(n) != got[n]] + [n for n in pins if n not in got]
    if bad:
        sys.exit("build_fonts: differs from fonts/cellfonts.json: " + ", ".join(bad))
    print(f"build_fonts: ok, {len(got)} fonts, as pinned")


if __name__ == "__main__":
    main()
