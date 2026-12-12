#!/bin/sh
# The device binaries, in Alpine: static, musl, one pp-menu for every chip (the chip is found at run time,
# src/core/chip.h; Makefile MCPU), and the theme converter ppthemec beside it (Makefile themec-device). Each is built
# once into out/device/ and copied to the H700's folder, out/device-h700/ (the names the scripts read; the binaries
# take any screen size), so both chips' frontend folders carry the same files. PLATFORM changes nothing here (kept for
# the callers).
# PP_VERSION: the version the binary reports (default git describe), as scripts/build_media.sh. No network.
# Both copies get their stamp (scripts/buildstamp.py): what they were built from, checked before they are packed.
# PAPERPLANE_BASE: the PaperPlane checkout (its build SDKs; default ../paperplane).
set -eu
cd "$(dirname "$0")/.."
# PaperPlane's musl SDK, set menu (scripts/sdk_env.sh).
. scripts/sdk_env.sh
# The built-in device facts (src/core/device_facts_default.h, tracked) must be what PaperPlane's device data gives: checked,
# never rewritten here (a build against another PaperPlane tree stops instead of changing the source). When PaperPlane's
# data changes, run python3 -I scripts/gen_device_facts.py and commit the header.
PAPERPLANE_BASE=$BASE python3 -I scripts/gen_device_facts.py --check
IMG=$(sdk_image musl menu)
ver=${PP_VERSION:-$(git describe --always --dirty 2>/dev/null || echo unknown)}
PAPERPLANE_BASE=$BASE PP_VERSION=$ver python3 -I scripts/buildstamp.py start menu
docker run --rm --name pp-menu-build-menu --platform linux/arm64 --network none -v "$PWD":/w -w /w "$IMG" \
  make device themec-device PP_VERSION="$ver" PLATFORM=rk3326
mkdir -p out/device-h700
cp out/device/pp-menu out/device-h700/pp-menu
cp out/device/ppthemec out/device-h700/ppthemec
python3 -I scripts/buildstamp.py done menu
ls -l out/device/pp-menu out/device-h700/pp-menu out/device/ppthemec out/device-h700/ppthemec
