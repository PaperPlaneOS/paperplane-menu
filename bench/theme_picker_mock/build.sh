#!/bin/sh
# Builds the first-boot theme picker mock-ups: the previews (previews.py, the host build at each size), then mock.c
# (ui.c included, the host build's sources without main.c) drawing the picker, and each shipped preview as the
# menu's picture file (PPIMGZ1, out/theme-tools/ppimg from scripts/build_theme.py) to give its size.
#   bench/theme_picker_mock/build.sh OUT_DIR
set -eu
cd "$(dirname "$0")/../.."
OUT=${1:?OUT_DIR}
PRE=out/theme_picker_mock/previews
mkdir -p "$OUT" out/theme_picker_mock
python3 -I bench/theme_picker_mock/previews.py "$PRE"
SRCS=$(make -n -B PLATFORM=h700 out/host-h700/pp-menu-host | grep -o 'src/[^ ]*\.c' | grep -v -e '^src/core/main\.c$' -e '^src/core/ui\.c$' | tr '\n' ' ')
# shellcheck disable=SC2086
cc -std=gnu11 -O1 -g -w -DPP_VERSION='"mock"' -DPP_HOST_CHIP=pp_chip_h700 -Isrc/core -Isrc/features \
  -Isrc/platform/linux -Isrc/platform/host -Isrc/chip/mainline -Isrc/chip/rk3326 -Isrc/chip/h700 -DPP_HOST \
  -DPP_FO_TEST_HOOKS -pthread -o out/theme_picker_mock/mock bench/theme_picker_mock/mock.c $SRCS -lz
TZ=UTC out/theme_picker_mock/mock "$PRE" "$OUT"
for f in "$OUT"/thumbs/*.png; do
  wh=$(od -A n -t u1 -j 16 -N 8 "$f" | awk 'NR==1{print $3*256+$4, $7*256+$8}')
  # shellcheck disable=SC2086
  out/theme-tools/ppimg "$f" "${f%.png}.ppz" $wh 255 >/dev/null
done
ls -l "$OUT"/thumbs/*.ppz "$OUT"/thumbs/*.png | awk '{print $5, $9}'
