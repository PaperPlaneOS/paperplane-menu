#!/bin/busybox-boot sh
# PaperPlane menu in PaperPlane's frontend slot, on every chip (scripts/make_frontend.py packs this one file for all).
# The shell is /bin/busybox-boot (PaperPlane's small BusyBox on the H700, a link to the full one on the RK3326). Before
# the menu this runs only read, case, [, export and, with pp_dev=1, mount, which both have; anything else (the crash
# path's tail and sync) comes from the full BusyBox through PATH.
#
# The environment RetroArch inherits; the menu is static and ignores it. No LD_LIBRARY_PATH: the libraries and Mesa
# are at Debian's paths. MALLOC_ARENA_MAX=1: gpSP's JIT cache allocation otherwise can crash on launch
# on the V4. The two Mesa words: no shader cache object at all. Making one, even a
# disabled one, reads /dev/urandom, which on Linux 7.2 waits for the kernel's random pool (late after boot, so a game
# started before then would start slower). Once the pool is ready the menu
# leaves both out of a game's environment, with the cache in a folder on GAMES (src/chip/mainline/kernel_mainline.h,
# "the shader cache"). export is a builtin, so nothing new runs before the first frame.
export MALLOC_ARENA_MAX=1
export MESA_SHADER_CACHE_DISABLE=true MESA_DISK_CACHE_MULTI_FILE=false
# Mesa's PowerVR driver (the A133P) starts only when asked to; no other chip's driver reads this.
export PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1

menu=$PAPERPLANE_FRONTEND_FOLDER/pp-menu

# Testing a new menu without a reflash: add pp_dev=1 to the kernel's command line,
# and put the files in GAMES/PaperPlane/dev/. Without the word this costs one read of
# /proc/cmdline, which is in memory. A broken test binary ends at PaperPlane's text menu after
# three crashes; removing the word goes back to the menu on the root. Cores in dev/cores and
# libraries in dev/lib are found by the menu itself.
cmdline=
read -r cmdline <"${PP_CMDLINE:-/proc/cmdline}"
case " $cmdline " in
    *" pp_dev=1 "*)
        . "$PAPERPLANE_LIB/common.sh"
        if mount_games; then
            dev=$PAPERPLANE_GAMES/PaperPlane/dev
            [ -f "$dev/pp-menu" ] && menu=$dev/pp-menu && note "pp_dev: menu from $dev"
            [ -f "$dev/retroarch" ] && export PP_RETROARCH="$dev/retroarch"
            [ -f "$dev/retroarch.cfg" ] && export PP_RETROARCH_CFG="$dev/retroarch.cfg"
            [ -f "$dev/retroarch-protected.cfg" ] && export PP_RETROARCH_PROTECTED="$dev/retroarch-protected.cfg"
            [ -f "$dev/retroarch-defaults.cfg" ] && export PP_RETROARCH_DEFAULTS="$dev/retroarch-defaults.cfg"
        fi
        ;;
esac

"$menu"
rc=$?

# 0 is a normal exit, and 78 is "cannot run here, do not retry": PaperPlane handles both.
case $rc in
    0|78) exit "$rc" ;;
esac

# A crash. PaperPlane restarts the menu, and after 3 in a row shows its text menu, so the screen does
# not stay black. This only leaves evidence on GAMES; PaperPlane copies dmesg and the menu's stdout into
# the boot record on BOOT.
. "$PAPERPLANE_LIB/common.sh"
note "paperplane menu exited rc=$rc"
if mount_games; then
    uptime_now
    logs=$PAPERPLANE_GAMES/PaperPlane/logs
    mkdir -p "$logs"
    printf 'uptime=%s rc=%s build=%s\n' "$UPTIME_NOW" "$rc" "$PAPERPLANE_BUILD_ID" >>"$logs/menu-crashes.txt"
    tail -n 5 "$PAPERPLANE_RUN/frontend.log" >>"$logs/menu-crashes.txt"
    sync
fi
exit "$rc"
