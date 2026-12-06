#!/bin/sh
# See smoke_retroarch_pads.sh. Needs out/h700-retroarch and out/retroarch (scripts/stage_packages.py), and PaperPlane's Mesa
# install and glvnd's trees (scripts/trixie_env.sh). Both chips' RetroArch (the same patches), one after the other, or only the
# one named: sh tests/run_smoke_retroarch_pads.sh [rk3326|h700].
set -eu
cd "$(dirname "$0")/.."
# The chip's retroarch.cfg and retroarch-protected.cfg, rendered from frontend/templates into out/frontend-files/.
python3 -I scripts/render_frontend.py --platform h700 >/dev/null
python3 -I scripts/render_frontend.py --platform h700 --device rg40xxh >/dev/null
. scripts/trixie_env.sh
case ${1:-} in '' | rk3326 | h700) ;; *) echo "usage: $0 [rk3326|h700]" >&2; exit 2 ;; esac
for chip in ${1:-h700 rk3326}; do
  if [ $chip = h700 ]; then built out/h700-retroarch/retroarch; else built out/retroarch/retroarch; fi
done
mesa_ready >/dev/null
rc=0
for chip in ${1:-h700 rk3326}; do
  docker run --rm --name "pp-menu-ra-pads-$chip-$$" --platform linux/arm64 --pull=never --network none -e CHIP=$chip \
    -v "$PWD":/repo:ro -v "$MESA_TARBALL":/mesa/mesa-install.tar.gz:ro $GLVND_MOUNTS "$TRIXIE_IMG" \
    sh /repo/tests/smoke_retroarch_pads.sh || rc=1
done
exit $rc
