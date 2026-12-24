#!/bin/sh
# Files on a real FAT filesystem (tests/fat_check.c). macOS only, with hdiutil: an 8 MB FAT disk
# image in a new temporary folder, attached without showing in the Finder, detached and removed
# at the end. Never a card or a device.
set -eu
cd "$(dirname "$0")/.."
if [ "$(uname)" != Darwin ]; then echo "test_files_fat: macOS only, skipped"; exit 0; fi
tmp=$(mktemp -d /tmp/pp-fat.XXXXXX)
trap 'hdiutil detach -quiet "$tmp/mnt" >/dev/null 2>&1 || true; rm -rf "$tmp"' EXIT
mkdir "$tmp/mnt"
cc -std=gnu11 -O1 -g -Wall -Wextra -Wno-unused-parameter -DPP_FO_TEST_HOOKS -pthread -o "$tmp/fat_check" \
  tests/fat_check.c src/features/fileops.c src/core/listing.c src/core/setnames.c src/core/systems.c src/core/log.c
hdiutil create -quiet -size 8m -fs MS-DOS -volname PPFAT -layout NONE "$tmp/fat.dmg"
hdiutil attach -quiet -nobrowse -mountpoint "$tmp/mnt" "$tmp/fat.dmg"
"$tmp/fat_check" "$tmp/mnt"
