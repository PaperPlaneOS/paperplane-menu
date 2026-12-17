#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Makes the theme kit download, paperplane-theme-kit-<version>.zip: the theme preview (tools/theme_preview.py) as
source that builds on its first run with the computer's own C compiler, so no prebuilt program meets macOS's download
checks and it runs on arm64 and x86_64 alike. Run with python3 -I.

  python3 -I scripts/make_theme_kit.py [--version V] [--out DIR]

The zip holds one folder, paperplane-theme-kit-<version>/:
  README.md                  kit/README.md
  kit/...                    the rest of kit/ (the guide's files, the starter theme, examples), as they are in git
  tools/theme_preview.py, tests/tourlib.py, scripts/systems_list.py   the preview
  Makefile, src/, tools/themec/, third_party/   what the host menu, its media helper and the converter are built from
  LICENSE, THIRD_PARTY.md
  data/fonts/                the cell fonts' glyph files (out/fonts/, scripts/build_fonts.py; checked against
                             fonts/cellfonts.json) and their licences
  data/strings.txt           the converter's layout strings in every language (scripts/build_theme.py strings_text)
  paperplane-theme-kit.json  the version and the commit; tools/theme_preview.py takes its presence as the kit
Files are the git-tracked ones under those paths, as they are in the working tree. Default --version: the commit, as
every build takes it (git describe --always --dirty --exclude='*' --abbrev=12: a tag never changes it); default --out:
out/kit/. Prints the zip's path."""
import argparse
import hashlib
import json
import os
import subprocess
import sys
import time
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
sys.dont_write_bytecode = True
import build_theme  # noqa: E402  strings_text: the converter's --strings file

TRACKED = ["Makefile", "LICENSE", "THIRD_PARTY.md", "src", "third_party", "tools/themec", "tools/theme_preview.py",
           "tests/tourlib.py", "scripts/systems_list.py", "kit"]
FONT_DIR = os.path.join(ROOT, "out", "fonts")
FONT_LICENCES = {"rounded": "LICENSE-RoundedMplus.txt", "recursive": "OFL-Recursive.txt",
                 "ubuntu": "LICENCE-UbuntuFont.txt", "departure": "OFL-DepartureMono.txt"}
ZIP_TIME = (2026, 1, 1, 0, 0, 0)  # every entry's date: the same zip from the same files


def git(*args):
    return subprocess.run(["git", "-C", ROOT] + list(args), capture_output=True, text=True, check=True).stdout


def entries(version):
    """[(path in the kit, bytes or a file to read, mode)]."""
    out = []
    for rel in git("ls-files", "-z", "--", *TRACKED).split("\0"):
        if not rel:
            continue
        path = os.path.join(ROOT, rel)
        if not os.path.isfile(path):  # deleted in the working tree
            continue
        name = "README.md" if rel == "kit/README.md" else rel
        out.append((name, path, os.stat(path).st_mode & 0o777))
    with open(os.path.join(ROOT, "fonts", "cellfonts.json")) as fh:
        fonts = json.load(fh)["fonts"]
    for key, licence in FONT_LICENCES.items():
        f = fonts[key]
        path = os.path.join(FONT_DIR, f["file"])
        with open(path, "rb") as fh:
            if hashlib.sha256(fh.read()).hexdigest() != f["output"]:
                raise SystemExit(f"{path}: not the pinned glyph file (fonts/cellfonts.json): python3 -I scripts/build_fonts.py")
        out.append((f"data/fonts/{f['file']}", path, 0o644))
        out.append((f"data/fonts/{licence}", os.path.join(ROOT, "fonts", licence), 0o644))
    out.append(("data/strings.txt", build_theme.strings_text().encode(), 0o644))
    commit = git("rev-parse", "HEAD").strip()
    meta = {"version": version, "commit": commit}
    out.append(("paperplane-theme-kit.json", (json.dumps(meta, indent=1) + "\n").encode(), 0o644))
    return sorted(out)


def make(version, out_dir):
    top = f"paperplane-theme-kit-{version}"
    os.makedirs(out_dir, exist_ok=True)
    path = os.path.join(out_dir, top + ".zip")
    tmp = path + ".new"
    with zipfile.ZipFile(tmp, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for name, src, mode in entries(version):
            info = zipfile.ZipInfo(f"{top}/{name}", ZIP_TIME)
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = (0o100000 | mode) << 16
            if isinstance(src, bytes):
                data = src
            else:
                with open(src, "rb") as fh:
                    data = fh.read()
            z.writestr(info, data)
    os.replace(tmp, path)
    return path


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--version", help="the kit's version (default: the commit, as every build takes it)")
    ap.add_argument("--out", default=os.path.join(ROOT, "out", "kit"), help="the zip's folder (default out/kit/)")
    args = ap.parse_args()
    version = args.version or git("describe", "--always", "--dirty", "--exclude=*", "--abbrev=12").strip()
    if not version or "/" in version or version.startswith("."):
        ap.error(f"--version: {version!r}")
    t0 = time.monotonic()
    path = make(version, os.path.abspath(args.out))
    print(f"{path} ({os.path.getsize(path) / 1e6:.1f} MB, {time.monotonic() - t0:.1f} s)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
