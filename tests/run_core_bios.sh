#!/bin/sh
# The cores find their BIOS files in the system folder itself, under the names in the games README, and Flycast VL in its dc/
# too, which comes first (PaperPlane's packages/libretro-flycastvl/patches/0002). Each loads a made-up game with made-up
# files there, through tests/core_bios.c, in the shared build environment (scripts/trixie_env.sh). Not here: mGBA as a
# Super Game Boy, which wants a real game, and FinalBurn Neo and Snes9x, which look only for a real set or cartridge.
set -eu
cd "$(dirname "$0")/.."
if [ "${1:-}" != inside ]; then
  . scripts/trixie_env.sh
  built out/cores/flycastvl_libretro.so out/h700-cores/flycastvl_libretro.so
  mesa_ready >/dev/null
  exec docker run --rm --name "pp-menu-core-bios-$$" --shm-size 256m --platform linux/arm64 --pull=never --network none \
    -v "$PWD":/repo:ro -v "$MESA_TARBALL":/mesa/mesa-install.tar.gz:ro $GLVND_MOUNTS "$TRIXIE_IMG" \
    sh /repo/tests/run_core_bios.sh inside
fi
tar -xzf /mesa/mesa-install.tar.gz -C / && cp -a /mesa/glvnd/usr/. /usr/ && ldconfig
gcc -O1 -Wall -Wextra -o /tmp/core_bios tests/core_bios.c -ldl
R=/tmp/roms S=/tmp/system bad=0
python3 -I tests/make_test_roms.py $R
python3 -I -c 'open("/tmp/roms/test.fds", "wb").write(b"FDS\x1a\x01" + bytes(11) + b"\x01*NINTENDO-HVC*" + bytes(65485))'
echo x > $R/test.cdi

# core GAME BYTES "FILES IN THE SYSTEM FOLDER" "FILES IT HAS TO OPEN" [OPTION=VALUE]
core() {
  lib=$1 rom=$2 bytes=$3 files=$4 want=$5; shift 5
  rm -rf $S; mkdir -p $S/dc
  for f in $files; do head -c "$bytes" /dev/zero > "$S/$f"; done
  timeout 60 /tmp/core_bios "$lib" $S "$R/$rom" "$@" > /tmp/out 2> /tmp/err || { tail -5 /tmp/err; echo "FAIL $lib $rom: ended with an error"; bad=1; }
  got=$(sed -n 's/^opened //p' /tmp/out | sort -u | tr '\n' ' ')
  for f in $want; do
    case " $got" in *" $f "*) ;; *) echo "FAIL $lib $rom: $f not opened ($got)"; bad=1 ;; esac
  done
  echo "$(basename "$lib") $rom: $got"
}
for d in cores h700-cores; do
  dc=out/$d/flycastvl_libretro.so
  core $dc test.cdi 2097152 "dc_boot.bin dc_flash.bin" "dc_boot.bin dc_flash.bin"
  # What it writes stays in dc/.
  [ "$(ls $S | tr '\n' ' ')" = "dc dc_boot.bin dc_flash.bin " ] && [ -s $S/dc/dc_nvmem.bin ] || { echo "FAIL $dc: $(ls $S $S/dc)"; bad=1; }
  core $dc test.cdi 2097152 "dc_boot.bin dc_flash.bin dc/dc_boot.bin dc/dc_nvmem.bin" "dc/dc_boot.bin dc/dc_nvmem.bin"
  case $got in *" dc_boot.bin "* | *" dc_flash.bin "*) echo "FAIL $dc: dc/ does not come first ($got)"; bad=1 ;; esac
done
C=out/cores
core $C/gpsp_libretro.so test.gba 16384 gba_bios.bin gba_bios.bin
core $C/mgba_libretro.so test.gba 16384 gba_bios.bin gba_bios.bin
core $C/gambatte_libretro.so test.gb 256 gb_bios.bin gb_bios.bin gambatte_gb_bootloader=enabled
core $C/fceumm_libretro.so test.fds 8192 disksys.rom disksys.rom
core $C/picodrive_libretro.so test.cue 131072 bios_CD_U.bin bios_CD_U.bin
core $C/pcsx_rearmed_libretro.so test.exe 524288 "scph5500.bin scph5501.bin scph5502.bin scph1001.bin" "scph5500.bin scph5501.bin scph5502.bin scph1001.bin"
core $C/mednafen_pce_fast_libretro.so test.cue 262144 syscard3.pce syscard3.pce
core $C/handy_libretro.so test.lnx 512 lynxboot.img lynxboot.img
core $C/pokemini_libretro.so test.min 4096 bios.min bios.min
[ $bad = 0 ] && echo CORE-BIOS-OK || echo CORE-BIOS-FAILED
exit $bad
