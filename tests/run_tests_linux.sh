#!/bin/sh
# The tests whose behaviour can differ on arm64 Linux with musl, against a static build: the libc and the kernel of the
# device binary, which the Mac run does not exercise.
#   sh tests/run_tests_linux.sh              every part below, in order
#   sh tests/run_tests_linux.sh build        make unit, the host build and the theme converter with musl, and the shim
#   sh tests/run_tests_linux.sh menu [K N]   tests/test_menu.py's tests marked @linux (PP_TEST_LINUX=1: what they go
#                                            through, at its LINUX_* reasons) against the musl build; K N: only shard K of N
#                                            (0-based; PaperPlane's tools/run_suites.py shares out its tests, by
#                                            the times in PP_SUITE_TIMES, a times.json of the runner's, if set)
#   sh tests/run_tests_linux.sh device       tests/test_device_path.py, the real device sources through the shim
#   sh tests/run_tests_linux.sh checks       h700-mainline-check and gfx-check
#   sh tests/run_tests_linux.sh gamescard    gamescard-check: the games card on loop devices, so a privileged container
# The parts after build read what it built; tests/run_suites.sh runs them in parallel (tests/suites.json).
set -eu
cd "$(dirname "$0")/.."
# The Python tests run in the shared build environment (it has python3).
. scripts/trixie_env.sh
# The C builds and checks in PaperPlane's musl SDK, set menu.
MENU_IMG=$(sdk_tag musl menu)
id=$$

build() {
	docker run --rm --name "pp-menu-unit-linux-$id" --platform linux/arm64 -v "$PWD":/w -w /w "$MENU_IMG" \
	  make HOSTOUT=out/host-musl SAN=-static CC=cc unit
	docker run --rm --name "pp-menu-build-host-$id" --platform linux/arm64 -v "$PWD":/w -w /w "$MENU_IMG" \
	  make HOSTOUT=out/host-musl SAN=-static CC=cc host
	# The theme converter the community themes' tests run (the Mac's out/themec build does not run here).
	docker run --rm --name "pp-menu-build-themec-$id" --platform linux/arm64 -v "$PWD":/w -w /w "$MENU_IMG" \
	  make DEVOUT=out/host-musl CC=cc themec-device
	docker run --rm --name "pp-menu-build-shim-$id" --platform linux/arm64 -v "$PWD":/w -w /w "$MENU_IMG" make shim
}

# The media tests use the device's own pp-media (scripts/build_media.sh), static,
# and the synthetic clips and pictures from tests/make_test_media.sh, made on the Mac.
menu() {
	if [ $# -eq 2 ]; then
		base=$(CDPATH='' cd -- "${PAPERPLANE_BASE:-../paperplane}" && pwd)
		times=
		[ -n "${PP_SUITE_TIMES:-}" ] && [ -f "$PP_SUITE_TIMES" ] && times=/pp/times.json
		# test_menu's "exclude" (tests/suites.json): the real-time checks of its timing job run there, alone.
		skip=$(python3 -I -c 'import json; print(",".join(next(j for j in json.load(open("tests/suites.json"))["jobs"]
if j["name"] == "test_menu").get("exclude", [])))')
		set -- -v "$base/tools/run_suites.py":/pp/run_suites.py:ro ${times:+-v "$PP_SUITE_TIMES":/pp/times.json:ro} \
		  "$TRIXIE_IMG" python3 -I /pp/run_suites.py --shard /repo/tests/test_menu.py "$1" "$2" tests "$times" "$skip"
	else
		set -- "$TRIXIE_IMG" python3 -I /repo/tests/test_menu.py
	fi
	docker run --rm --name "pp-menu-test-linux-$id" --platform linux/arm64 -v "$PWD":/repo -w /tmp \
	  -e PP_MENU_BIN=/repo/out/host-musl/pp-menu-host -e PP_THEMEC_BIN=/repo/out/host-musl/ppthemec -e PP_TEST_FRAMES=/tmp/frames \
	  -e PP_MEDIA_BIN=/repo/out/device/pp-media -e PP_TEST_MEDIA=/repo/out/testmedia -e PP_TEST_LINUX=1 "$@"
}

device() {
	docker run --rm --name "pp-menu-test-device-$id" --platform linux/arm64 -v "$PWD":/repo -w /tmp \
	  -e PP_SHIM_BIN=/repo/out/shim/pp-menu-shim -e PP_TEST_FRAMES=/repo/out/test-frames \
	  "$TRIXIE_IMG" python3 -I /repo/tests/test_device_path.py
}

checks() {
	# PLATFORM=h700: its device code (gpio-keys table, lid switch, backlight class, no mixer writes, fb0
	# and never card0) against a stand-in mainline kernel.
	docker run --rm --name "pp-menu-h700m-check-$id" --platform linux/arm64 -v "$PWD":/w -w /w "$MENU_IMG" \
	  make h700-mainline-check
	# The carousel's NEON row loops and whole-frame copy, byte for byte against the C ones and blit.c's.
	docker run --rm --name "pp-menu-gfx-check-$id" --platform linux/arm64 -v "$PWD":/w -w /w "$MENU_IMG" \
	  make CC=cc gfx-check
}

gamescard() {
	docker run --rm --privileged --network none --name "pp-menu-gamescard-check-$id" --platform linux/arm64 \
	  -v "$PWD":/w -w /w "$MENU_IMG" make CC=cc gamescard-check
}

case ${1:-all} in
all) trixie_ready >/dev/null; sdk_image musl menu >/dev/null; build; menu; device; checks; gamescard ;;
build) trixie_ready >/dev/null; sdk_image musl menu >/dev/null; build ;;
menu) shift; menu "$@" ;;
device) device ;;
checks) checks ;;
gamescard) gamescard ;;
*) sed -n '2,13p' "$0"; exit 2 ;;
esac
