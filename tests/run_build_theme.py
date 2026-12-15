#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The suites' build-theme step, in two stages, each built when what it reads has changed since the build this checkout
last recorded for it, or when its outputs on disk are not what that build wrote; otherwise not, saying so.

  python3 -I tests/run_build_theme.py

1. themes: the Chinese glyph file, the cell fonts and the built-in themes (scripts/build_cjk.py, build_fonts.py, then
   build_theme.py for the three themes at once). They do not run the menu. What they read (THEME_INPUTS): their
   scripts and the modules they import, the glyph tools' C files, the pins, fonts and texts (fonts/, lang/*.po), the
   themes (themes/), the four menu sources the scripts parse (the systems' table and names, the icon sizes, the
   built-in Chinese glyphs), the converter's build (tools/themec: every file the compiler reads for it, as
   `make themec-deps` lists them, and the command `make -n themec` gives), the font sources in out/src (the suites'
   "font-sources"), this file and tests/content_stamp.py, PP_ABN_SRC (and its files when set), and the tools: the C
   compiler, make, FreeType (Homebrew's, by its version's folder), rsvg-convert, bsdtar and Python. Outputs: out/fonts,
   out/cjk-tools, out/fonts-tools, out/themec (the converter), out/theme-src and out/theme (its scratch,
   out/theme-tmp, is not checked). Before it builds, the converter is removed, so that it is built again from what was
   hashed.
2. previews: the theme picker's previews (scripts/build_previews.py, both platforms at once), drawn by the menu's own
   host build: they read the whole menu (src/, tools/, third_party/, Makefile), the scripts, fonts, themes, texts and
   art, and what stage 1 built (its record). Output: out/previews.

A stage that passes records its inputs' SHA-256 and every output file's in out/stamps/<record> (build-theme.json,
build-previews.json); a later run with the same inputs and the same files on disk builds nothing of it. No record, other
inputs, an output file missing, added or changed, or anything that cannot be read: the stage runs.

The step holds out/stamps/theme.lock (exclusive) while it checks and builds; tests/layout_tour.py holds it shared for
its run, so a check never reads a theme folder that another run in this checkout is rebuilding (scripts/build_theme.py
empties it first). To build whatever the records say: run the scripts above, or remove the records."""
import fcntl
import hashlib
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
LOCK = os.path.join(STAMPS, "theme.lock")
WRAPPER = ["tests/run_build_theme.py", "tests/content_stamp.py"]
# What scripts/build_cjk.py, build_fonts.py and build_theme.py read from the repository (git pathspecs).
THEME_INPUTS = [
    "scripts/build_cjk.py", "scripts/build_fonts.py", "scripts/build_theme.py",
    "scripts/lang_mo.py", "scripts/systems_list.py", "art",  # imported: the catalogues, the systems' lists, the icons
    "scripts/cjk", "scripts/font",  # the glyph tools (ppcjk, ppcells), built with the C compiler and FreeType
    "fonts", "themes", "lang/*.po", "third_party/pins.json",
    "src/core/systems.c", "src/core/systems.h", "src/features/icons.h", "src/core/cjk_builtin.h",
] + WRAPPER
# Every build of the menu (the previews' host build) reads all of these.
MENU_INPUTS = ["Makefile", "src", "tools", "third_party", "scripts", "fonts", "themes", "lang", "art"] + WRAPPER
FONT_SOURCES = ["out/src/NotoSansSC-Regular.otf", "out/src/NotoSansSC-Medium.otf", "out/src/rounded-mplus-20150529.7z",
                "out/src/RecursiveMonoCslSt-Med.ttf", "out/src/ubuntu-font-family-0.83.zip",
                "out/src/DepartureMono-1.500.zip"]
THEMEC = "out/themec/ppthemec"
# Each stage's steps: groups run one after another, the commands of a group at once (each theme and each platform
# writes folders of its own; the converter is built before them, so none of them builds it).
STAGES = [
    {"name": "themes", "record": "build-theme.json",
     "steps": [["python3 -I scripts/build_cjk.py"], ["python3 -I scripts/build_fonts.py"], ["make -s themec"],
               ["python3 -I scripts/build_theme.py --theme art-book-next", "python3 -I scripts/build_theme.py --theme pixel",
                "python3 -I scripts/build_theme.py --theme cart"]],
     "outputs": ["out/fonts", "out/cjk-tools", "out/fonts-tools", "out/themec", "out/theme-src", "out/theme"]},
    {"name": "previews", "record": "build-previews.json",
     "steps": [["make -s themec"],
               ["python3 -I scripts/build_previews.py --platform rk3326", "python3 -I scripts/build_previews.py --platform h700"]],
     "outputs": ["out/previews"]},
]


def make_output(args):
    r = subprocess.run(["make", "-s", "-C", ROOT] + args, capture_output=True, check=True)
    return r.stdout


def themec_files():
    """Every file the compiler reads for the converter (make themec-deps: cc -MM), from the repository's root or
    absolute (the SDK's settings file)."""
    words = make_output(["themec-deps"]).decode().replace("\\\n", " ").split()
    files = sorted({w for w in words if not w.endswith(":")})
    if not files:
        raise OSError("make themec-deps listed no file")
    return files


def tools_text(names):
    return b"".join(content_stamp.command_output(a) for a in names)


def theme_inputs():
    """(SHA-256, number of files) of stage 1's inputs."""
    extra = tools_text([[os.environ.get("CC", "cc"), "--version"], ["make", "--version"], ["rsvg-convert", "--version"],
                        ["bsdtar", "--version"]])
    extra += os.path.realpath("/opt/homebrew/opt/freetype").encode() + sys.version.encode()
    # The converter's build command (its flags, sources and compiler), with a fixed version: the version it embeds is
    # only what ppthemec --version prints, which no theme file holds.
    extra += make_output(["-n", "-B", THEMEC, "PP_VERSION=stamp"])
    abn = os.environ.get("PP_ABN_SRC")  # scripts/build_theme.py: Art Book Next's files from elsewhere
    extra += f"\nPP_ABN_SRC={abn}\n".encode()
    if abn:
        extra += json.dumps(content_stamp.outputs_sha256([os.path.abspath(abn)]), sort_keys=True).encode()
    return content_stamp.inputs_sha256(THEME_INPUTS, json.dumps(STAGES[0]["steps"]).encode() + extra,
                                       FONT_SOURCES + themec_files())


def record_digest(stage):
    """The SHA-256 of a stage's record (its inputs and outputs), or raises when there is none."""
    with open(os.path.join(STAMPS, stage["record"]), "rb") as fh:
        return hashlib.sha256(fh.read()).hexdigest()


def preview_inputs():
    """(SHA-256, number of files) of stage 2's inputs: the menu's build and what stage 1 recorded."""
    extra = tools_text([[os.environ.get("CC", "cc"), "--version"], ["make", "--version"]]) + sys.version.encode()
    extra += f"\nthemes {record_digest(STAGES[0])}\n".encode()
    return content_stamp.inputs_sha256(MENU_INPUTS, json.dumps(STAGES[1]["steps"]).encode() + extra)


INPUTS = {"themes": theme_inputs, "previews": preview_inputs}


def why_build(stage, before):
    """None when the record says this stage is built and its outputs are on disk as it wrote them; else why not."""
    record = os.path.join(STAMPS, stage["record"])
    try:
        with open(record) as fh:
            rec = json.load(fh)
    except FileNotFoundError:
        return "no build recorded"
    except (OSError, ValueError) as e:
        return f"the record cannot be read ({e})"
    if rec.get("inputs") != before:
        return f"inputs {before[:12]}, the recorded build's {str(rec.get('inputs'))[:12]}"
    want, got = rec.get("outputs") or {}, content_stamp.outputs_sha256(stage["outputs"])
    if not want:
        return "the record lists no outputs"
    bad = sorted({p for p in want if got.get(p) != want[p]} | {p for p in got if p not in want})
    if bad:
        more = ", ..." if len(bad) > 3 else ""
        return f"{len(bad)} output files not as the recorded build wrote them ({', '.join(bad[:3])}{more})"
    print(f"build-theme: {stage['name']} NOT REBUILT: its {rec.get('files', '?')} input files and tools are as at its "
          f"build of {rec.get('built', '?')}, and its {len(want)} output files as that build wrote them (inputs "
          f"{before[:12]}; {os.path.relpath(record, ROOT)})", flush=True)
    return None


def run_stage(stage):
    """(exit status, a word for the summary line)."""
    record = os.path.join(STAMPS, stage["record"])
    try:
        before, files = INPUTS[stage["name"]]()
        why = why_build(stage, before)
    except (OSError, subprocess.CalledProcessError) as e:
        before, why = None, f"the inputs or outputs could not be hashed ({e})"
    if why is None:
        return 0, "not rebuilt"
    print(f"build-theme: {stage['name']}: {why}: building", flush=True)
    try:
        os.remove(record)  # no record while the outputs change
    except FileNotFoundError:
        pass
    if stage["name"] == "themes":
        try:
            os.remove(os.path.join(ROOT, THEMEC))  # built again (make themec) from what was hashed
        except FileNotFoundError:
            pass
    for group in stage["steps"]:
        procs = [subprocess.Popen(c.split(), cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT) for c in group]
        rcs = []
        for p in procs:  # each command's output whole, in the group's order
            out, _ = p.communicate()
            sys.stdout.write(out.decode(errors="replace"))
            sys.stdout.flush()
            rcs.append(p.returncode)
        if any(rcs):
            return next(rc for rc in rcs if rc), "failed"
    if not before:
        return 0, "built (not recorded)"
    try:
        after, _ = INPUTS[stage["name"]]()
        outputs = content_stamp.outputs_sha256(stage["outputs"])
    except (OSError, subprocess.CalledProcessError):
        after = None
    if after != before:
        print(f"build-theme: {stage['name']}: the inputs changed during the build: no build recorded", flush=True)
        return 0, "built (not recorded)"
    tmp = record + ".tmp"
    with open(tmp, "w") as fh:
        json.dump({"inputs": before, "files": files, "built": time.strftime("%Y-%m-%d %H:%M:%S"),
                   "outputs": outputs}, fh, indent=1, sort_keys=True)
    os.replace(tmp, record)
    return 0, f"built ({len(outputs)} output files recorded, inputs {before[:12]})"


def main():
    os.makedirs(STAMPS, exist_ok=True)
    with open(LOCK, "w") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        said = []
        for stage in STAGES:
            rc, word = run_stage(stage)
            said.append(f"{stage['name']} {word}")
            if rc:
                print(f"build-theme: {', '.join(said)}", flush=True)
                return rc
        print(f"build-theme: {', '.join(said)}", flush=True)
        return 0


if __name__ == "__main__":
    sys.exit(main())
