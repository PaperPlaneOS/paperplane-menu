#!/bin/sh
# The menu as a PaperPlane frontend: builds it and packs the folder PaperPlane's image builder reads. PaperPlane's
# tools/make_image.sh calls this; other frontends have a script with the same commands.
#
#   frontend.sh build quick|full|none
#       quick  the menu, then RetroArch and the cores from PaperPlane's build cache (built there when the cache
#              lacks them), RetroArch's defaults file and the theme picker's previews (scripts/build_previews.py)
#       full   everything from pinned source: sources, menu, media helper, RetroArch and the cores, the defaults
#              file, assets, the carousel themes' files (scripts/build_theme.py) and the theme picker's previews
#       none   nothing built but what is stale: packs what is in out/, printing the menu's and RetroArch's dates (the
#              packer refuses a RetroArch or core its lock does not name)
#     Every mode then builds again each program and generated file the folder takes whose stamp no longer matches the
#     tree (scripts/buildstamp.py ensure: the menu, the media helper, RetroArch's assets and defaults file, the
#     previews), and packs (make_frontend.py), which refuses any that is still stale and programs whose versions are
#     not the tree's. Those builds run directly, without taking the Docker lock (the caller holds it: a second lockf on
#     the same file would wait forever). The last line of output is FRONTEND_DIR=<the folder for the builder's
#     --frontend-dir>.
#
#   frontend.sh verify FOLDER
#       Checks that a folder this script packed is current: its zip the one stamped, packed from what the tree gives now,
#       its programs' versions the tree's (scripts/buildstamp.py verify). Exit status 1 names each stale part and the
#       command that packs the folder again.
#
#   frontend.sh check IMAGE ROOTFS
#       Checks a built image and the builder's staged root (its --work-dir + /rootfs) as data
#       (tests/check_frontend.py).
#
# Environment: PAPERPLANE_BASE, the PaperPlane checkout (default ../paperplane beside this one).
# PLATFORM (Makefile): rk3326 (the default; the A10 Mini V4 and the R36S, out/frontend-rk3326) or h700
# (out/frontend-h700; with DEVICE=rg34xx out/frontend-h700-rg34xx, the same files with the RG34XX's GAMES README;
# DEVICE=rg40xxh: the RG40XXH's GAMES README and retroarch.cfg buttons and sticks; the other models, rg35xx-plus,
# rg35xx-sp, rg40xxv, rgcubexx, rg35xx-h, rg35xx-pro, rg34xx-sp and rg28xx, the same way with their values in
# frontend/chips/h700.json).
# PP_ART_BOOK_NEXT=0 leaves the Art Book Next theme out (CC BY-NC-SA 2.0, non-commercial). PP_PIXEL=0 leaves the Pixel
# theme out (Pixel theme's console icons: from Pixel Perfect, permission requested). PP_NONCOMMERCIAL=0 leaves every
# non-commercial part out: both themes and the Snes9x, PicoDrive, FinalBurn Neo and ParaLLEl N64 cores. By default all
# are packed, with NONCOMMERCIAL.txt beside the menu naming them.
# Docker images are paperplane-menu-*, containers pp-menu-*. Nothing is pruned.
set -eu
cd "$(dirname "$0")/.."

usage() {
	sed -n '2,/^set -eu$/p' "$0" | sed -e '$d' -e 's/^# \{0,1\}//'
	exit 2
}

[ $# -ge 1 ] || usage
CHIP=${PLATFORM:-rk3326}
case $CHIP in
rk3326)
	dev=out/device ra=out/retroarch cores=out/cores
	[ -z "${DEVICE:-}" ] || { echo "frontend.sh: DEVICE goes with PLATFORM=h700" >&2; exit 2; }
	folder=out/frontend-rk3326
	;;
h700)
	dev=out/device-h700 ra=out/h700-retroarch cores=out/h700-cores
	folder=out/frontend-h700${DEVICE:+-$DEVICE}
	;;
*)
	echo "frontend.sh: PLATFORM must be rk3326 (the A10 Mini V4 and the R36S) or h700" >&2
	exit 2
	;;
esac
case $1 in
build)
	[ $# -eq 2 ] || usage
	case ${PP_ART_BOOK_NEXT:-1} in
	0) abn=--no-art-book-next ;;
	1) abn= ;;
	*) echo "frontend.sh: PP_ART_BOOK_NEXT must be 0 or 1" >&2; exit 2 ;;
	esac
	case ${PP_PIXEL:-1} in
	0) pix=--no-pixel ;;
	1) pix= ;;
	*) echo "frontend.sh: PP_PIXEL must be 0 or 1" >&2; exit 2 ;;
	esac
	case ${PP_NONCOMMERCIAL:-1} in
	0) nc=--no-noncommercial ;;
	1) nc= ;;
	*) echo "frontend.sh: PP_NONCOMMERCIAL must be 0 or 1" >&2; exit 2 ;;
	esac
	# The previews without a theme's when the theme is left out.
	pv="$abn $pix"
	[ -n "$nc" ] && pv="--no-art-book-next --no-pixel"
	case $2 in
	full)
		sh scripts/fetch_sources.sh
		PLATFORM=$CHIP sh scripts/build_menu.sh
		PLATFORM=$CHIP sh scripts/build_media.sh
		python3 -I scripts/stage_packages.py --platform "$CHIP"
		CHIP=$CHIP sh scripts/make_ra_defaults.sh
		python3 -I scripts/stage_assets.py
		python3 -I scripts/build_cjk.py
		python3 -I scripts/build_fonts.py
		# Cart always; Art Book Next and Pixel unless left out.
		themes="--theme cart"
		case " $pv " in *" --no-art-book-next "*) ;; *) themes="$themes --theme art-book-next" ;; esac
		case " $pv " in *" --no-pixel "*) ;; *) themes="$themes --theme pixel" ;; esac
		python3 -I scripts/build_theme.py $themes
		python3 -I scripts/build_previews.py --platform "$CHIP" $pv
		;;
	quick)
		PLATFORM=$CHIP sh scripts/build_menu.sh
		python3 -I scripts/build_cjk.py
		python3 -I scripts/build_fonts.py
		python3 -I scripts/stage_packages.py --platform "$CHIP"
		CHIP=$CHIP sh scripts/make_ra_defaults.sh
		python3 -I scripts/build_previews.py --platform "$CHIP" $pv
		;;
	none) ;;
	*) usage ;;
	esac
	python3 -I scripts/buildstamp.py ensure --platform "$CHIP" $pv
	if [ "$2" = none ]; then
		printf 'In %s/out:\n' "$PWD"
		ls -l "$dev/pp-menu" "$ra/retroarch" "$ra/retroarch-defaults.cfg"
		ls "$cores"/*.so | wc -l
	fi
	python3 -I scripts/make_frontend.py --platform "$CHIP" ${DEVICE:+--device "$DEVICE"} $abn $pix $nc
	printf 'FRONTEND_DIR=%s\n' "$PWD/$folder"
	;;
verify)
	[ $# -eq 2 ] || usage
	python3 -I scripts/buildstamp.py verify "$2"
	;;
check)
	[ $# -eq 3 ] || usage
	python3 -I tests/check_frontend.py --folder "$folder" "$2" "$3"
	;;
*) usage ;;
esac
