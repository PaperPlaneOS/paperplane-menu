#!/bin/sh
# See smoke_cores.sh.
set -eu
cd "$(dirname "$0")/.."
# The chip's retroarch.cfg and retroarch-protected.cfg, rendered from frontend/templates into out/frontend-files/.
python3 -I scripts/render_frontend.py --platform rk3326 >/dev/null
. scripts/trixie_env.sh
mesa_ready >/dev/null
docker run --rm --name pp-menu-smoke --platform linux/arm64 --pull=never --network none -v "$PWD":/repo:ro \
  -v "$MESA_TARBALL":/mesa/mesa-install.tar.gz:ro $GLVND_MOUNTS "$TRIXIE_IMG" \
  sh /repo/tests/smoke_cores.sh
