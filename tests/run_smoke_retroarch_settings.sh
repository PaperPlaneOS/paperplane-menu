#!/bin/sh
# See smoke_retroarch_settings.sh. Needs out/retroarch/retroarch and out/cores (scripts/stage_packages.py).
set -eu
cd "$(dirname "$0")/.."
# The chip's retroarch.cfg and retroarch-protected.cfg, rendered from frontend/templates into out/frontend-files/.
python3 -I scripts/render_frontend.py --platform rk3326 >/dev/null
. scripts/trixie_env.sh
built out/retroarch/retroarch out/retroarch/retroarch-defaults.cfg out/cores/gpsp_libretro.so
mesa_ready >/dev/null
docker run --rm --name pp-menu-ra-settings --platform linux/arm64 --pull=never --network none -v "$PWD":/repo:ro \
  -v "$MESA_TARBALL":/mesa/mesa-install.tar.gz:ro $GLVND_MOUNTS "$TRIXIE_IMG" \
  sh /repo/tests/smoke_retroarch_settings.sh
