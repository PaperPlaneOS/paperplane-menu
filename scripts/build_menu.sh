#!/bin/sh
# The device binary, in Alpine: static, musl, one pp-menu for every chip (the chip is found at run time,
# src/core/chip.h; Makefile MCPU). It is built once into out/device/pp-menu and copied to the H700's
# folder, out/device-h700/pp-menu (the name the scripts read; the binary takes any screen size), so both chips'
# frontend folders carry the same file. PLATFORM changes nothing here (kept for the callers).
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
  make device PP_VERSION="$ver" PLATFORM=rk3326
mkdir -p out/device-h700
cp out/device/pp-menu out/device-h700/pp-menu
python3 -I scripts/buildstamp.py done menu
ls -l out/device/pp-menu out/device-h700/pp-menu
