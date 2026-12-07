#!/bin/sh
# Runs inside the shared build environment (scripts/make_ra_defaults.sh, PaperPlane's glibc SDK), for one chip
# (CHIP). RetroArch at the device's path, with the device's HOME, the chip's retroarch.cfg (/in/retroarch.cfg) and,
# only for this run, null video and audio and config_save_on_exit (a save at SIGTERM: the same config_save_file as
# RGUI's "Save Current Configuration"). Those four lines are then set back to retroarch.cfg's values, so the file is
# what a save on the device writes when nothing was changed. Checked: the same bytes from --menu and from a
# game, and with another HOME. The folders retroarch.cfg names exist, as on the device: RetroArch replaces a missing
# cores, saves or states folder by its own default, and empties a missing screenshots folder, when it loads the
# settings, which would put those four in every saved file. PaperPlane's Mesa and glvnd's run-time libraries (libEGL.so.1, libGLESv2.so.2) at /, as on the roots.
set -eu
: "${CHIP:?}"
tar -xzf /mesa/mesa-install.tar.gz -C /
cp -a /mesa/glvnd/usr/. /usr/
ldconfig
W=/tmp/radef
rm -rf $W /frontend /run/user/0 /mnt/games
mkdir -p $W /frontend/paperplane/cores /run/user/0 /mnt/games/Bios /mnt/games/Saves /mnt/games/States /mnt/games/Screenshots /mnt/games/PaperPlane
cp /out/retroarch /frontend/paperplane/retroarch
cp /in/retroarch.cfg /frontend/paperplane/retroarch.cfg
printf 'video_driver = "null"\nvideo_context_driver = ""\naudio_driver = "null"\nconfig_save_on_exit = "true"\n' > $W/gen.cfg
cd /
env -i PATH=/usr/bin:/bin HOME=/run/user/0 XDG_RUNTIME_DIR=/run/user/0 MALLOC_ARENA_MAX=1 MESA_SHADER_CACHE_DISABLE=true \
  PP_RA_CONFIG_FROM=/frontend/paperplane/retroarch.cfg PP_RA_CONFIG_SAVE=$W/full.cfg \
  /frontend/paperplane/retroarch --verbose --config /frontend/paperplane/retroarch.cfg --appendconfig $W/gen.cfg --menu \
  > $W/run.log 2>&1 &
pid=$!
i=0
while [ $i -lt 100 ] && ! grep -q "PP_TIMING ra_first_frame" $W/run.log; do sleep 0.1; i=$((i + 1)); done
kill -TERM $pid
wait $pid || { echo "retroarch rc $?"; tail -20 $W/run.log; exit 1; }
grep -q "PP_CONFIG_SAVED $W/full.cfg" $W/run.log || { echo "no save"; tail -20 $W/run.log; exit 1; }
python3 -I - $W/full.cfg /frontend/paperplane/retroarch.cfg $W/gen.cfg /out/retroarch /out/retroarch-defaults.cfg "$CHIP" <<'PY'
import hashlib, re, sys
full, root, gen, binary, out, chip = sys.argv[1:7]
LINE = re.compile(r'^([A-Za-z0-9_]+) = "(.*)"$')
def read(path):
    d = {}
    for line in open(path, encoding="utf-8"):
        m = LINE.match(line.rstrip("\n"))
        if m:
            d[m.group(1)] = m.group(2)
    return d
dump, base, temp = read(full), read(root), read(gen)
for key in temp:
    if key not in base:
        sys.exit(f"{key} is set for the run but not in retroarch.cfg")
    dump[key] = base[key]
lines = [l.rstrip("\n") for l in open(full, encoding="utf-8")]
if len(lines) != len(dump) or len(dump) < 3000:
    sys.exit(f"unexpected save: {len(lines)} lines, {len(dump)} settings")
sha = lambda p: hashlib.sha256(open(p, "rb").read()).hexdigest()
with open(out, "w", encoding="utf-8") as fh:
    fh.write("# PaperPlane: RetroArch's settings as it saves them with retroarch.cfg alone, the base for\n"
             f"# trimming saved settings. Made by scripts/make_ra_defaults.sh for platform {chip}.\n"
             f"# retroarch {sha(binary)}\n# retroarch.cfg {sha(root)}\n")
    for key in sorted(dump):
        fh.write(f'{key} = "{dump[key]}"\n')
print(len(dump), "settings")
PY
