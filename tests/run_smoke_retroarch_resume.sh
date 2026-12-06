#!/bin/sh
# See smoke_retroarch_resume.sh. Needs out/retroarch, out/cores, out/h700-retroarch and out/h700-cores (scripts/
# stage_packages.py), and PaperPlane's Mesa install and glvnd's trees (scripts/trixie_env.sh) for both chips' RetroArch. Both
# chips, one after the other, or only the one named: sh tests/run_smoke_retroarch_resume.sh [rk3326|h700].
set -eu
cd "$(dirname "$0")/.."
# The chip's retroarch.cfg and retroarch-protected.cfg, rendered from frontend/templates into out/frontend-files/.
python3 -I scripts/render_frontend.py --platform rk3326 >/dev/null
python3 -I scripts/render_frontend.py --platform h700 >/dev/null
. scripts/trixie_env.sh
case ${1:-} in '' | rk3326 | h700) ;; *) echo "usage: $0 [rk3326|h700]" >&2; exit 2 ;; esac
for chip in ${1:-rk3326 h700}; do
  case $chip in
  rk3326) built out/retroarch/retroarch out/cores/gpsp_libretro.so out/system-files/ppsspp-system.tar ;;
  h700) built out/h700-retroarch/retroarch out/h700-cores/gpsp_libretro.so out/h700-system-files/ppsspp-system.tar ;;
  esac
done
mesa_ready >/dev/null
rc=0
for chip in ${1:-rk3326 h700}; do
  # --shm-size: PPSSPP keeps the PSP's memory in a /dev/shm file (Docker's own is 64 MB; the device's is a tmpfs of half
  # its memory, PaperPlane's boot.sh).
  docker run --rm --name "pp-menu-ra-resume-$chip-$$" --shm-size 256m --platform linux/arm64 --pull=never --network none \
    -e CHIP=$chip \
    -v "$PWD":/repo:ro -v "$MESA_TARBALL":/mesa/mesa-install.tar.gz:ro $GLVND_MOUNTS "$TRIXIE_IMG" \
    sh /repo/tests/smoke_retroarch_resume.sh || rc=1
done
exit $rc
