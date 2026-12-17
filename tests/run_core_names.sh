#!/bin/sh
# Each core the chips pack (out/cores, out/h700-cores; scripts/stage_packages.py) gives RetroArch the name
# scripts/stage_packages.py CORE_LIBRARY_NAME has for it: the folder of its shader preset (scripts/make_frontend.py), which
# RetroArch looks for by that name alone, so a core whose name changed would quietly lose it. Each core is loaded in the
# shared build environment (scripts/trixie_env.sh) with PaperPlane's Mesa, and asked with retro_get_system_info
# (tests/coreload.c).
set -eu
cd "$(dirname "$0")/.."
. scripts/trixie_env.sh
built out/cores/gpsp_libretro.so out/h700-cores/gpsp_libretro.so
mesa_ready >/dev/null
out=$(docker run --rm --name "pp-menu-core-names-$$" --platform linux/arm64 --pull=never --network none \
  -v "$PWD":/repo:ro -v "$MESA_TARBALL":/mesa/mesa-install.tar.gz:ro $GLVND_MOUNTS "$TRIXIE_IMG" sh -c '
  set -eu
  tar -xzf /mesa/mesa-install.tar.gz -C / && cp -a /mesa/glvnd/usr/. /usr/ && ldconfig
  gcc -O1 -o /tmp/coreload /repo/tests/coreload.c -ldl
  /tmp/coreload /repo/out/cores/*.so /repo/out/h700-cores/*.so') || { printf '%s\n' "$out"; echo CORE-NAMES-FAILED; exit 1; }
printf '%s\n' "$out" | python3 -I -c '
import os, re, sys
sys.path.insert(0, "scripts")
import stage_packages as sp
got = {}
for line in sys.stdin:
    m = re.match(r"ok /repo/(out/[\w-]+)/(\S+) api=\d+ name=(.*) version=", line)
    if m:
        got[(m.group(1), m.group(2))] = m.group(3)
bad = 0
for chip in ("rk3326", "h700"):
    folder = sp.OUT[chip][1]
    for core in sp.cores_of(chip):
        name, want = got.get((folder, core)), sp.CORE_LIBRARY_NAME.get(core)
        if name is None or name != want:
            print(f"FAIL {folder}/{core}: named {name!r}, CORE_LIBRARY_NAME has {want!r}")
            bad = 1
        else:
            print(f"OK   {folder}/{core}: {name}")
print("CORE-NAMES-FAILED" if bad else "CORE-NAMES-OK")
sys.exit(bad)
'
