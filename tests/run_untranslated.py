#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The suites' untranslated checks (tests/layout_tour.py --untranslated ARGS), run when what they read has changed since
their last pass in this checkout, and otherwise not, saying so.

  python3 -I tests/run_untranslated.py all --jobs 4             tests/layout_tour.py --untranslated all --jobs 4
  python3 -I tests/run_untranslated.py all --lang zh --jobs 4

What the check reads: the menu's sources and the build (src/, third_party/, tools/, Makefile), the texts and catalogues
(lang/), the themes, fonts, frontend files and scripts the tour builds and loads (themes/, fonts/, frontend/, art/,
scripts/), the tour itself, its test media's script and this file, and the C compiler. Their content (every file git tracks or would
track there, the working tree's) and the arguments make one SHA-256. A pass records it in
out/layout/untranslated/<arguments>.pass; a later run with the same SHA-256 does not run the check again and its last
line says so. No record (a new checkout), a different SHA-256, a record that cannot be read, or anything that cannot be
hashed: the check runs. A pass is recorded only when the inputs are still the same at its end. To run the check
whatever the record says: tests/layout_tour.py --untranslated ARGS, or remove the record."""
import hashlib
import os
import re
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
RECORDS = os.path.join(ROOT, "out", "layout", "untranslated")
# Everything the check's build and run read, as git pathspecs from the repository's root.
INPUTS = ["Makefile", "src", "third_party", "tools", "lang", "themes", "fonts", "frontend", "art", "scripts",
          "tests/layout_tour.py", "tests/make_test_media.sh", "tests/run_untranslated.py"]


def inputs_sha256(args):
    """The SHA-256 of the arguments, the C compiler's version and every input file's path and content; the number of
    files. Raises on anything it cannot read."""
    out = subprocess.run(["git", "-C", ROOT, "ls-files", "-z", "--cached", "--others", "--exclude-standard", "--"]
                         + INPUTS, capture_output=True, check=True).stdout
    paths = sorted(set(p for p in out.decode("utf-8", "surrogateescape").split("\0") if p))
    h = hashlib.sha256()
    h.update(("\0".join(args) + "\n").encode())
    cc = subprocess.run([os.environ.get("CC", "cc"), "--version"], capture_output=True, check=True).stdout
    h.update(cc)
    n = 0
    for rel in paths:
        full = os.path.join(ROOT, rel)
        if os.path.islink(full):
            data = b"link:" + os.readlink(full).encode("utf-8", "surrogateescape")
        elif os.path.isfile(full):
            with open(full, "rb") as fh:
                data = fh.read()
        elif not os.path.lexists(full):
            data = b"gone"  # tracked, deleted in the working tree
        else:
            continue  # a submodule or another git tree's folder: none here
        h.update(rel.encode("utf-8", "surrogateescape") + b"\0" + hashlib.sha256(data).digest())
        n += 1
    return h.hexdigest(), n


def record_path(args):
    return os.path.join(RECORDS, re.sub(r"[^A-Za-z0-9._-]+", "_", "_".join(args)).strip("_") + ".pass")


def main(args):
    try:
        before, files = inputs_sha256(args)
    except (OSError, subprocess.CalledProcessError) as e:
        print(f"untranslated: the inputs could not be hashed ({e}): the check runs", flush=True)
        before = None
    record = record_path(args)
    if before:
        try:
            with open(record) as fh:
                saved = dict(line.rstrip("\n").split("=", 1) for line in fh if "=" in line)
        except (OSError, ValueError):
            saved = {}
        if saved.get("sha256") == before:
            print(f"untranslated {' '.join(args)}: NOT RERUN: its {files} input files and the compiler are as at its "
                  f"pass of {saved.get('passed', '?')} (inputs {before[:12]}; {os.path.relpath(record, ROOT)})",
                  flush=True)
            return 0
        print(f"untranslated {' '.join(args)}: inputs {before[:12]}, "
              + (f"last pass with {saved['sha256'][:12]}" if saved.get("sha256") else "no pass recorded")
              + ": the check runs", flush=True)
    rc = subprocess.call([sys.executable, "-I", os.path.join(HERE, "layout_tour.py"), "--untranslated"] + args)
    if rc == 0 and before:
        try:
            after, _ = inputs_sha256(args)
        except (OSError, subprocess.CalledProcessError):
            after = None
        if after == before:
            os.makedirs(RECORDS, exist_ok=True)
            tmp = record + ".tmp"
            with open(tmp, "w") as fh:
                fh.write(f"sha256={before}\npassed={time.strftime('%Y-%m-%d %H:%M:%S')}\n")
            os.replace(tmp, record)
        else:
            print("untranslated: the inputs changed during the run: no pass recorded", flush=True)
    return rc


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
