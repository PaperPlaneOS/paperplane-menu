#!/bin/sh
# See smoke_cores.sh.
set -eu
cd "$(dirname "$0")/.."
# The chip's retroarch.cfg and retroarch-protected.cfg, rendered from frontend/templates into out/frontend-files/.
python3 -I scripts/render_frontend.py --platform rk3326 >/dev/null
. scripts/trixie_env.sh
built out/retroarch/retroarch out/cores/gpsp_libretro.so out/system-files/ppsspp-system.tar
mesa_ready >/dev/null
# --shm-size: PPSSPP keeps the PSP's memory in a /dev/shm file (Docker's own is 64 MB; the device's is a tmpfs of half its
# memory, PaperPlane's boot.sh).
docker run --rm --name pp-menu-smoke --shm-size 256m --platform linux/arm64 --pull=never --network none -v "$PWD":/repo:ro \
  -v "$MESA_TARBALL":/mesa/mesa-install.tar.gz:ro $GLVND_MOUNTS "$TRIXIE_IMG" \
  sh /repo/tests/smoke_cores.sh
