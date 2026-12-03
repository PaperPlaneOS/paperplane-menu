#!/bin/sh
# A chip's retroarch-defaults.cfg: every setting as its RetroArch saves it with the chip's retroarch.cfg (rendered from
# frontend/templates/retroarch.cfg.in by scripts/render_frontend.py into out/frontend-files/<chip>/) and nothing else,
# for the patch's trim of the saved settings (PaperPlane's packages/retroarch/patches/0001, pp_trim_saved_config).
# One recipe for every chip
# (scripts/make_ra_defaults_inner.sh), in the SDK that built RetroArch (scripts/trixie_env.sh) with PaperPlane's Mesa
# install and glvnd's run-time libraries at /: its glibc and Mesa are the root's. Same binary and retroarch.cfg, same
# file. scripts/frontend.sh calls it after scripts/stage_packages.py (RetroArch from PaperPlane's build cache).
#   CHIP=rk3326  out/retroarch (the default)
#   CHIP=h700    out/h700-retroarch
# Environment: PAPERPLANE_BASE, MESA_TARBALL, GLVND_DIR, GL_BUILD_DIR (scripts/trixie_env.sh), RA_DIR (the build's
# folder: retroarch in, the defaults file out).
set -eu
cd "$(dirname "$0")/.."
. scripts/trixie_env.sh
CHIP=${CHIP:-rk3326}
case $CHIP in
  rk3326) RA_DIR=${RA_DIR:-out/retroarch} ;;
  h700) RA_DIR=${RA_DIR:-out/h700-retroarch} ;;
  *) echo "make_ra_defaults.sh: CHIP must be rk3326 or h700" >&2; exit 2 ;;
esac
CFG=$(python3 -I scripts/render_frontend.py --platform "$CHIP")/overlay/frontend/paperplane/retroarch.cfg
[ -f "$RA_DIR/retroarch" ] || { echo "no $RA_DIR/retroarch: python3 -I scripts/stage_packages.py --platform $CHIP"; exit 1; }
mesa_ready >/dev/null
sdk_image glibc retroarch >/dev/null
docker run --rm --name "pp-menu-ra-defaults-$CHIP-$$" --platform linux/arm64 --pull=never --network none \
  -e TZ=UTC -e LC_ALL=C -e CHIP="$CHIP" \
  -v "$CFG":/in/retroarch.cfg:ro -v "$MESA_TARBALL":/mesa/mesa-install.tar.gz:ro $GLVND_MOUNTS \
  -v "$PWD/scripts":/scripts:ro -v "$PWD/$RA_DIR":/out "$TRIXIE_IMG" sh /scripts/make_ra_defaults_inner.sh
ls -la "$RA_DIR/retroarch-defaults.cfg"
