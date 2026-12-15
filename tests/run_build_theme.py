#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The suites' build-theme step: the Chinese glyph file, the cell fonts, the built-in themes and the theme picker's
previews (scripts/build_cjk.py, build_fonts.py, build_theme.py, build_previews.py for each platform), built when what
they read has changed since the build this checkout last recorded, or when their outputs on disk are not what that
build wrote; otherwise not, saying so.

  python3 -I tests/run_build_theme.py

What the build reads: the menu's sources and the build (src/, tools/, third_party/, Makefile; the previews are drawn by
the menu's host build, the converter is built from tools/themec), the scripts, fonts, themes, texts and art (scripts/,
fonts/, themes/, lang/, art/), the font sources in out/src (the suites' "font-sources"), this file and
tests/content_stamp.py, and the tools: the C compiler, FreeType (Homebrew's, by its version's folder), rsvg-convert and
Python. Its outputs: out/fonts, out/cjk-tools, out/fonts-tools, out/themec (the converter), out/theme-src, out/theme and
out/previews (its scratch, out/theme-tmp, is not checked). A build that passes records the inputs' SHA-256 and every
output file's in out/stamps/build-theme.json; a later run with the same inputs and the same files on disk builds
nothing and its last line says so. No record, other inputs, an output file missing, added or changed, or anything that
cannot be read: the build runs.

The step holds out/stamps/theme.lock (exclusive) while it checks and builds; tests/layout_tour.py holds it shared for
its run, so a check never reads a theme folder that another run in this checkout is rebuilding (scripts/build_theme.py
empties it first). To build whatever the record says: run the scripts above, or remove the record."""
import fcntl
import json
import os
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
sys.dont_write_bytecode = True
import content_stamp  # noqa: E402

STAMPS = os.path.join(ROOT, "out", "stamps")
RECORD = os.path.join(STAMPS, "build-theme.json")
LOCK = os.path.join(STAMPS, "theme.lock")
INPUTS = ["Makefile", "src", "tools", "third_party", "scripts", "fonts", "themes", "lang", "art",
          "tests/run_build_theme.py", "tests/content_stamp.py"]
FONT_SOURCES = ["out/src/NotoSansSC-Regular.otf", "out/src/NotoSansSC-Medium.otf", "out/src/rounded-mplus-20150529.7z",
                "out/src/RecursiveMonoCslSt-Med.ttf", "out/src/ubuntu-font-family-0.83.zip",
                "out/src/DepartureMono-1.500.zip"]
OUTPUTS = ["out/fonts", "out/cjk-tools", "out/fonts-tools", "out/themec", "out/theme-src", "out/theme", "out/previews"]
SCRATCH = ["out/theme-tmp"]  # scripts/build_theme.py's working files: made by the build, not checked
STEPS = ["python3 -I scripts/build_cjk.py", "python3 -I scripts/build_fonts.py", "python3 -I scripts/build_theme.py",
         "python3 -I scripts/build_previews.py --platform rk3326", "python3 -I scripts/build_previews.py --platform h700"]


def inputs_sha256():
    tools = b"".join(content_stamp.command_output(a) for a in (
        [os.environ.get("CC", "cc"), "--version"], ["rsvg-convert", "--version"]))
    tools += os.path.realpath("/opt/homebrew/opt/freetype").encode() + sys.version.encode()
    return content_stamp.inputs_sha256(INPUTS, json.dumps(STEPS).encode() + tools, FONT_SOURCES)


def why_build(before):
    """None when the record says this build is done and its outputs are on disk as it wrote them; else why not."""
    try:
        with open(RECORD) as fh:
            rec = json.load(fh)
    except FileNotFoundError:
        return "no build recorded"
    except (OSError, ValueError) as e:
        return f"the record cannot be read ({e})"
    if rec.get("inputs") != before:
        return f"inputs {before[:12]}, the recorded build's {str(rec.get('inputs'))[:12]}"
    want, got = rec.get("outputs") or {}, content_stamp.outputs_sha256(OUTPUTS)
    if not want:
        return "the record lists no outputs"
    bad = sorted({p for p in want if got.get(p) != want[p]} | {p for p in got if p not in want})
    if bad:
        return f"{len(bad)} output files not as the recorded build wrote them ({', '.join(bad[:3])}{', ...' if len(bad) > 3 else ''})"
    print(f"build-theme: NOT REBUILT: its {rec.get('files', '?')} input files and tools are as at its build of "
          f"{rec.get('built', '?')}, and its {len(want)} output files as that build wrote them (inputs {before[:12]}; "
          f"{os.path.relpath(RECORD, ROOT)})", flush=True)
    return None


def main():
    os.makedirs(STAMPS, exist_ok=True)
    with open(LOCK, "w") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        try:
            before, files = inputs_sha256()
            why = why_build(before)
        except (OSError, subprocess.CalledProcessError) as e:
            before, why = None, f"the inputs or outputs could not be hashed ({e})"
        if why is None:
            return 0
        print(f"build-theme: {why}: building", flush=True)
        try:
            os.remove(RECORD)  # no record while the outputs change
        except FileNotFoundError:
            pass
        for step in STEPS:
            rc = subprocess.call(step.split(), cwd=ROOT)
            if rc:
                return rc
        if before:
            try:
                after, _ = inputs_sha256()
                outputs = content_stamp.outputs_sha256(OUTPUTS)
            except (OSError, subprocess.CalledProcessError):
                after = None
            if after != before:
                print("build-theme: the inputs changed during the build: no build recorded", flush=True)
                return 0
            tmp = RECORD + ".tmp"
            with open(tmp, "w") as fh:
                json.dump({"inputs": before, "files": files, "built": time.strftime("%Y-%m-%d %H:%M:%S"),
                           "outputs": outputs}, fh, indent=1, sort_keys=True)
            os.replace(tmp, RECORD)
            print(f"build-theme: built, {len(outputs)} output files recorded (inputs {before[:12]})", flush=True)
        return 0


if __name__ == "__main__":
    sys.exit(main())
