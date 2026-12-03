#!/bin/sh
# Copy the file rules (fileops.c, fileops.h) from PaperPlane, which owns them, and record
# their SHA-256 in src/features/fileops.pin. Never edit src/features/fileops.c or .h here: change them in
# PaperPlane (tools/xfer/), commit there, then run this and commit here.
#
#   scripts/sync_fileops.sh PAPERPLANE_CHECKOUT [PAPERPLANE_COMMIT]
#
# PAPERPLANE_COMMIT defaults to PaperPlane's HEAD; the files are copied as they are there. The pin records
# both files' SHA-256. tests/test_menu.py (TestFileopsPin) fails if
# the copies differ from the pin; with PAPERPLANE_BASE set to a PaperPlane checkout it also compares them
# with PaperPlane's own files.
set -eu
base=${1:?usage: scripts/sync_fileops.sh PAPERPLANE_CHECKOUT [PAPERPLANE_COMMIT]}
at=${2:-HEAD}
here=$(cd "$(dirname "$0")/.." && pwd)
commit=$(git -C "$base" log -1 --format=%H "$at" -- tools/xfer/fileops.c tools/xfer/fileops.h)
[ -n "$commit" ] || { echo "no fileops in $base at $at" >&2; exit 1; }
for f in fileops.c fileops.h; do
    git -C "$base" show "$commit:tools/xfer/$f" >"$here/src/features/$f.new"
    mv -f "$here/src/features/$f.new" "$here/src/features/$f"
done
sum() { shasum -a 256 "$1" | cut -d' ' -f1; }
{
    printf '# src/features/fileops.c and src/features/fileops.h are PaperPlane'"'"'s (tools/xfer/), copied unchanged by\n'
    printf '# scripts/sync_fileops.sh. Change them in PaperPlane, never here.\n'
    printf 'fileops.c=%s\n' "$(sum "$here/src/features/fileops.c")"
    printf 'fileops.h=%s\n' "$(sum "$here/src/features/fileops.h")"
} >"$here/src/features/fileops.pin"
cat "$here/src/features/fileops.pin"
