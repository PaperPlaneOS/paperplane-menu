#!/bin/sh
# Every core loaded by an image root's own loader and libraries, with all symbols bound at load. ROOT: a staged root,
# such as PaperPlane's work/make-image/<device>-paperplane/a/rootfs after its tools/make_image.sh paperplane. The
# loader program is built in the shared build environment (scripts/trixie_env.sh), whose glibc is the root's.
set -eu
ROOT=$(CDPATH='' cd -- "${1:?usage: sh tests/load_cores_image.sh ROOT}" && pwd)
cd "$(dirname "$0")/.."
. scripts/trixie_env.sh
docker run --rm --name pp-menu-coreload --platform linux/arm64 --pull=never --network none -v "$PWD":/repo:ro \
  -v "$ROOT":/rootfs:ro "$TRIXIE_IMG" sh -c '
  set -eu
  R=/rootfs
  gcc -O1 -o /tmp/coreload /repo/tests/coreload.c -ldl
  $R/usr/lib/aarch64-linux-gnu/ld-linux-aarch64.so.1 --library-path $R/usr/lib/aarch64-linux-gnu \
    /tmp/coreload $R/frontend/paperplane/cores/*.so'
