#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The host menu driven through scripted scenes on a stand-in card, shared by tests/layout_tour.py (the layout
reference) and tools/theme_preview.py (a theme's screenshots): the card and its stand-ins (Card), the scene registry,
the host build and one menu process per scene (run_scene), and the frames as PNGs.

A scene is a function that fills a Card and returns the menu's script (src/platform/host/input_fake.c). The settings
below the build (FAKE_SIZE, TEXT_SIZE, LANG, FONT, MENU_CONTROLS, TEXT_TRACE, LANG_DIR) are module state a caller sets before it runs
scenes: read them as tourlib.NAME, never through a copy made by `from tourlib import`. Run its users with python3 -I."""
import array
import fcntl
import gzip
import hashlib
import os
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import threading
import time
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
MEDIA = os.environ.get("PP_TEST_MEDIA", os.path.join(ROOT, "out", "testmedia"))  # tests/make_test_media.sh
THEMES_DIR = os.path.join(ROOT, "out", "theme")  # the carousel themes' folders: python3 -I scripts/build_theme.py
CJK_FONT = os.path.join(ROOT, "out", "fonts", "cjk-sc.bin")  # scripts/build_cjk.py
FONT_DIR = os.path.join(ROOT, "out", "fonts")  # the cell fonts' glyph files (scripts/build_fonts.py)
LANG_DIR = os.path.join(ROOT, "out", "lang")  # the catalogues (make lang): the layout rules run in every language
FAKE_TIME = "1794571200"  # 2026-11-13 12:00:00 UTC
FILE_TIME = 1794571200 - 86400 * 3 - 3600 * 5 - 60 * 17  # every file's date: 2026-11-10 06:43 UTC

PLATFORMS = {
    # name: make arguments, frame size, the panel's mounting (tests/frames_to_png.py PLATFORMS)
    "rk3326": (["PLATFORM=rk3326"], 720, 540, True),
    "h700": (["PLATFORM=h700"], 720, 480, False),
    # The R36S V30: the V4's build at 640x480, unrotated, from its kernel words (pp_screen=640x480, pp_rotate=0)
    # and its name, as PaperPlane's devices/r36s gives them, with PP_CAP_WIFI 0 so the tour also covers a device
    # without Wi-Fi (devices/r36s itself says 1); the scenes in R36S_SCENES.
    "r36s": (["PLATFORM=rk3326"], 640, 480, False),
}
# The R36S's /etc/paperplane-device, the part the menu reads (src/core/device_facts.h), with PP_CAP_WIFI 0: a device
# without Wi-Fi at 640x480 (the real R36S file says 1).
R36S_FACTS = "PP_DEVICE='r36s'\nPP_CAP_WIFI='0'\nPP_DEVICE_NAME='R36S'\n"

sys.path.insert(0, os.path.join(ROOT, "scripts"))
from systems_list import chip_cores, chip_systems, folder_of  # noqa: E402  the chips' lists (src/core/systems.h)
# Stand-in core files: the cores of the chip's systems.
CORES = chip_cores("rk3326")
CORES_H700 = chip_cores("h700")
# A file extension each system accepts, for its stand-in games; the systems are the chip's list, in its order.
EXT = {"GBA": "gba", "GBC": "gbc", "GB": "gb", "SGB": "gb", "NES": "nes", "SNES": "sfc", "N64": "z64", "MD": "md",
       "SMS": "sms", "GG": "gg", "SG1000": "sg", "SEGACD": "cue", "32X": "32x", "DC": "chd", "PS": "chd", "PSP": "iso",
       "PCE": "pce", "AMIGA": "adf", "NDS": "nds", "ARCADE": "zip", "NEOGEO": "zip", "NGP": "ngp", "NGPC": "ngc", "WSC": "wsc", "WS": "ws", "SUPA": "sv",
       "A2600": "a26", "LYNX": "lnx", "PKM": "min", "PICO8": "p8", "PORTS": "sh"}
SYSTEMS = {s: EXT[s] for s in chip_systems("rk3326")}
SYSTEMS_H700 = {s: EXT[s] for s in chip_systems("h700")}

FAKE_RA = """#!/bin/sh
# Stand-in RetroArch: FAKE_RA_MODE=fail exits 1, anything else exits 0, after FAKE_RA_SLEEP seconds or once the
# file FAKE_RA_UNTIL is there, if set.
printf '%s\\n' "$@" > "$PAPERPLANE_RUN/ra-args"
echo "PP_TIMING ra_main 1000"
echo "PP_TIMING ra_first_frame 1234"
case "$FAKE_RA_MODE" in fail) exit 1 ;; esac
[ -z "$FAKE_RA_SLEEP" ] || sleep "$FAKE_RA_SLEEP"
i=0; while [ -n "$FAKE_RA_UNTIL" ] && [ ! -e "$FAKE_RA_UNTIL" ] && [ $i -lt 3000 ]; do sleep 0.02; i=$((i+1)); done
exit 0
"""

# A stand-in for PaperPlane's ppupdate (src/features/update.h), as tests/test_menu.py's: check waits for the frame
# $FAKE_UPDATE_CHECK_HOLD to be snapped (if set), then says $FAKE_UPDATE_CHECK; install gives progress 0, 30 and 60, waits
# for the frame $FAKE_UPDATE_HOLD (if set), then says $FAKE_UPDATE_RESULT (default ready). online waits for the frame
# $FAKE_ONLINE_HOLD (if set), then says $FAKE_ONLINE (default current); download gives progress 0 and 45, waits for the
# frame $FAKE_DL_HOLD (if set), then says $FAKE_DL_RESULT (default error failed).
FAKE_PPUPDATE = r"""#!/bin/sh
case $1 in online|download) [ "$2" = --channel ] && { [ "$3" = stable ] || [ "$3" = beta ]; } || exit 1 ;; esac
hold() { [ -n "$1" ] || return 0; i=0; while [ ! -e "$PP_FRAMES/$1.fb" ] && [ $i -lt 500 ]; do sleep 0.02; i=$((i+1)); done; }
case $1 in
check) hold "$FAKE_UPDATE_CHECK_HOLD"; echo "${FAKE_UPDATE_CHECK:-none}"; exit 0 ;;
install) for w in 0 30 60; do echo "progress $w"; done; hold "$FAKE_UPDATE_HOLD"; echo "${FAKE_UPDATE_RESULT:-ready}"
    case ${FAKE_UPDATE_RESULT:-ready} in ready) exit 0 ;; *) exit 3 ;; esac ;;
online) hold "$FAKE_ONLINE_HOLD"; echo "${FAKE_ONLINE:-current}"; exit 0 ;;
download) for w in 0 45; do echo "progress $w"; done; hold "$FAKE_DL_HOLD"; echo "${FAKE_DL_RESULT:-error failed}"; exit 2 ;;
esac
exit 1
"""
UPDATE_RELEASE = "VERSION=1.0.1\nSEQUENCE=1000001\nDEVICE=rg35xx-sp\nCHIP=h700\nLAYOUT=1\nLOADER=ppslot\n"
UPDATE_FOUND = "found 1.0.2 /mnt/games/Update/paperplane-rg35xx-sp-1.0.2.update"
UPDATE_AVAILABLE = "available 1.0.3 187654321"

# A stand-in ppwifi that changes nothing unless the scene asks: a command asked for stays asked
# for ("Turning on...", "Forgetting...") until the screen's own 10 s bound. FAKE_SCAN=done: a scan
# ends at once with $FAKE_SCAN_FILE's networks. FAKE_CONNECT: what a connection reaches at once:
# running, associated, ok or failed:<reason>.
FAKE_PPWIFI = r"""#!/bin/sh
R=$PP_PPWIFI_RUN
echo "$*" >>"$R/calls"
set_f() { printf '%s' "$2" >"$R/f_$1"; }
get_f() { cat "$R/f_$1" 2>/dev/null; }
sm() {
    n=$(cat "$R/gen" 2>/dev/null || echo 1); n=$((n + 1)); echo "$n" >"$R/gen"
    { echo "gen=$n"
      for k in wifi link ssid_hex ip connected scan scan_count connect connect_ssid_hex connect_reason; do
          echo "$k=$(get_f $k)"; done; } >"$R/summary.t" && mv "$R/summary.t" "$R/summary"
}
case $1 in
    scan) if [ "$FAKE_SCAN" = done ]; then cp "$FAKE_SCAN_FILE" "$R/scan_results"; set_f scan done; set_f scan_count 9; sm; fi ;;
    connect_hex)
        set_f connect_ssid_hex "$2"; set_f connect_reason ""
        case "$FAKE_CONNECT" in
            running) set_f connect running; sm ;;
            associated) set_f connect associated; set_f link COMPLETED; set_f ssid_hex "$2"; sm ;;
            ok) set_f connect ok; set_f link COMPLETED; set_f ssid_hex "$2"; set_f ip 192.0.2.20/24; set_f connected 1; sm ;;
            failed:*) set_f connect failed; set_f connect_reason "${FAKE_CONNECT#failed:}"; sm ;;
        esac ;;
esac
echo "$1" >>"$R/done"
exit 0
"""
FAKE_PPTIME = r"""#!/bin/sh
if [ "$1" = auto ]; then
    mkdir -p "$PAPERPLANE_GAMES/PaperPlane/time"
    case $2 in on) echo 1 ;; off) echo 0 ;; esac >"$PAPERPLANE_GAMES/PaperPlane/time/auto"
fi
exit 0
"""
# A stand-in ppxfer. start: FAKE_XFER=none does nothing (the screen says Starting... for 8 s),
# keep leaves the summary, the password and the token the scene wrote (xfer_keep: the summary already says on, so the
# screen may read them at once; rewriting them here could be read half done), error:<word> refuses, anything else is
# on, with the password and the QR code's login token. stop: after FAKE_XFER_STOP_S seconds. The summary is replaced whole
# (written beside it, then renamed), as ppxferd writes it: the screen never reads half of it.
FAKE_PPXFER = r"""#!/bin/sh
R=$PP_PPXFER_RUN
echo "$1" >>"$R/calls"
case "$1" in
  start)
    case "$FAKE_XFER" in
      none) ;;
      keep) ;;
      error:*) printf 'state=off\nerror=%s\n' "${FAKE_XFER#error:}" >"$R/summary.t"; mv "$R/summary.t" "$R/summary" ;;
      *) printf 'k7m2p-x9q4t\n' >"$R/pass"; printf '7m2pq9x4tk3hv8wd\n' >"$R/token"
         printf 'state=on\npid=1\nurl=http://192.0.2.20/\nip=192.0.2.20\nport=80\nuser=paperplane\nclients=%s\nuploading=0\nuploads=0\n' \
           "${FAKE_XFER_CLIENTS:-0}" >"$R/summary.t"; mv "$R/summary.t" "$R/summary" ;;
    esac ;;
  stop)
    sleep "${FAKE_XFER_STOP_S:-0}"
    rm -f "$R/pass" "$R/token"; printf 'state=off\n' >"$R/summary.t"; mv "$R/summary.t" "$R/summary" ;;
esac
echo "$1" >>"$R/done"
exit 0
"""


# A stand-in ppts and ppsync: "on" and "off" save the switch on GAMES, as PaperPlane's do; nothing else changes.
FAKE_NETAPP = r"""#!/bin/sh
case ${0##*/}:$1 in
    ppts:on|ppts:off) d=tailscale ;;
    ppsync:on|ppsync:off) d=sync ;;
    *) exit 0 ;;
esac
mkdir -p "$PAPERPLANE_GAMES/PaperPlane/$d"
case $1 in on) echo 1 ;; off) echo 0 ;; esac >"$PAPERPLANE_GAMES/PaperPlane/$d/enabled"
"""


_ROOT_CFG = {}
_ROOT_CFG_LOCK = threading.Lock()


def root_cfg(plat):
    """The platform's root retroarch.cfg, rendered once a run (scripts/render_frontend.py): Settings > Hotkeys' values and
    buttons."""
    import render_frontend  # the chips' retroarch.cfg: Settings > Hotkeys reads it
    chip = "h700" if plat == "h700" else "rk3326"
    with _ROOT_CFG_LOCK:
        if chip not in _ROOT_CFG:
            _ROOT_CFG[chip] = os.path.join(render_frontend.write(chip), "overlay", "frontend", "paperplane", "retroarch.cfg")
        return _ROOT_CFG[chip]


def hx(text):
    return text.encode().hex()


def scan_line(i, sig, flags, name):
    return f"02:00:00:00:00:{i:02x}\t2412\t{sig}\t{flags}\t{name}\n"


# Strongest first on screen: saved, open, new, more to scroll, SAE only, a name with a tab and
# non-ASCII bytes, the longest name; a hidden one is left out.
LONG_SSID = "The Quite Long Network Name 1234"  # 32 bytes, the most a name has
SCAN = "".join(scan_line(i, *n) for i, n in enumerate([
    (-40, "[WPA2-PSK-CCMP][ESS]", "Home"), (-50, "[ESS]", "Cafe Free"), (-60, "[WPA2-PSK-CCMP][ESS]", "Neighbour"),
    (-62, "[WPA2-PSK-CCMP][ESS]", "Four"), (-64, "[WPA2-PSK-CCMP][ESS]", "Five"), (-66, "[ESS]", "Six"),
    (-68, "[ESS]", "Seven"), (-70, "[WPA2-SAE-CCMP][SAE-H2E][ESS]", "New WPA3"),
    (-72, "[WPA2-EAP-CCMP][ESS]", "Office"), (-74, "[WEP][ESS]", "Old Router"),
    (-75, "[ESS]", "Caf\\xc3\\xa9\\tnet \\\"\\xe2\\x98\\x95\\\""),
    (-85, "[WPA2-PSK-CCMP][ESS]", LONG_SSID), (-30, "[WPA2-PSK-CCMP][ESS]", ""),
]))


def write(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb" if isinstance(data, bytes) else "w") as fh:
        fh.write(data)


def script_file(path, text):
    write(path, text)
    os.chmod(path, 0o755)


# A stand-in pp-raproxy (src/raproxy/pp_raproxy.c): login says the password is wrong, once $PP_RAPROXY_RUN/go exists.
FAKE_RAPROXY = r"""#!/bin/sh
[ "$1" = login ] || exit 0
IFS= read -r user; IFS= read -r pass
while [ ! -e "$PP_RAPROXY_RUN/go" ]; do sleep 0.02; done
printf 'result=wrong\n' >"$PP_RAPROXY_RUN/login"
exit 1
"""

# A stand-in pp-scrape (src/scrape/pp_scrape.c): it has a key; signin answers FAKE_SCR_SIGNIN (ok by default), after
# $PP_SCRAPE_RUN/go exists when FAKE_SCR_HOLD is set (the screen's Checking... meanwhile); start writes the state file
# FAKE_SCR_STATE names and runs until $PP_SCRAPE_RUN/end exists (then FAKE_SCR_END's state), ends at once with
# FAKE_SCR_EXIT, and stops at SIGTERM or SIGUSR1.
FAKE_SCRAPE = r"""#!/bin/sh
R=$PP_SCRAPE_RUN
mkdir -p "$R"
case "$1" in
  --has-key) exit 0 ;;
  signin)
    IFS= read -r user; IFS= read -r pass
    if [ -n "$FAKE_SCR_HOLD" ]; then while [ ! -e "$R/go" ]; do sleep 0.02; done; fi
    r=${FAKE_SCR_SIGNIN:-ok}
    if [ "$r" = ok ]; then
      mkdir -p "$PAPERPLANE_GAMES/PaperPlane/accounts"
      printf 'user=%s\npassword=%s\n' "$user" "$pass" >"$PAPERPLANE_GAMES/PaperPlane/accounts/screenscraper.txt"
    fi
    printf 'result=%s\ntoday=120\nmax=20000\n' "$r" >"$R/signin"
    exit 0 ;;
  start)
    trap 'printf "state=stopped\n" >"$R/state"; exit 0' TERM USR1
    cp "$FAKE_SCR_STATE" "$R/state.t" && mv "$R/state.t" "$R/state"
    echo started >>"$R/done"
    [ -n "$FAKE_SCR_EXIT" ] && exit 1
    while [ ! -e "$R/end" ]; do sleep 0.02; done
    cp "$FAKE_SCR_END" "$R/state.t" && mv "$R/state.t" "$R/state"
    exit 0 ;;
esac
exit 64
"""


# pp-romm (src/romm/pp_romm.c) as the RomM screen sees it: "list WHAT" from the files the scene wrote, "start" with a state.
FAKE_ROMM = r"""#!/bin/sh
R=$PP_ROMM_RUN
mkdir -p "$R"
case "$1" in
  list)
    cp "$FAKE_ROMM_DIR/$2" "$R/list.tsv"
    n=$(wc -l <"$R/list.tsv")
    printf 'rows=%d\ntotal=%d\nresult=ok\n' "$n" "$n" >"$R/list.t" && mv "$R/list.t" "$R/list"
    exit 0 ;;
  start)
    trap 'printf "state=stopped\n" >"$R/state"; exit 0' TERM USR1
    cp "$FAKE_ROMM_DIR/state" "$R/state.t" && mv "$R/state.t" "$R/state"
    echo started >>"$R/done"
    while :; do sleep 0.02; done ;;
esac
exit 64
"""


def png_bytes(w, h, rgba):
    """A one-colour RGBA PNG."""
    raw = b"".join(b"\0" + bytes(rgba) * w for _ in range(h))

    def chunk(tag, body):
        return struct.pack(">I", len(body)) + tag + body + struct.pack(">I", zlib.crc32(tag + body))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


# ---- a card, its stand-ins and its environment, for one scene ----

class Card:
    def __init__(self, plat, tmp, bindir):
        self.plat, self.tmp, self.bindir = plat, tmp, bindir
        self.h700 = plat == "h700"
        self.systems = SYSTEMS_H700 if self.h700 else SYSTEMS
        self.games = os.path.join(tmp, "games")
        self.run = os.path.join(tmp, "run")
        self.frames = os.path.join(tmp, "frames")
        self.sysfs = os.path.join(tmp, "sys")
        self.cores = os.path.join(tmp, "cores")
        for d in (self.games, self.run, self.frames, self.cores):
            os.makedirs(d, exist_ok=True)
        # The folders the menu makes on a new card, made here so that their dates are known.
        for d in ("Bios", "PaperPlane", "Roms", "Saves", "Screenshots", "States"):
            os.makedirs(os.path.join(self.games, d), exist_ok=True)
        for s in self.systems:
            os.makedirs(os.path.join(self.games, "Roms", folder_of(s)), exist_ok=True)
        write(os.path.join(self.games, "PaperPlane", "names-done"), "")
        for c in CORES_H700 if self.h700 else CORES:
            write(os.path.join(self.cores, c), "")
        script_file(os.path.join(self.run, "fake-ra"), FAKE_RA)
        self.env = {
            "PAPERPLANE_GAMES": self.games, "PAPERPLANE_RUN": self.run,
            "PAPERPLANE_REQUEST": os.path.join(self.run, "request"), "PP_FRAMES": self.frames,
            "PP_RETROARCH": os.path.join(self.run, "fake-ra"), "PP_RETROARCH_CFG": self.ra_cfg(),
            "PP_CORES": self.cores, "PP_SYSFS": self.sysfs, "PP_DEVICE_TREE": os.path.join(self.run, "no-device-tree"),
            "PP_FAKE_TIME": FAKE_TIME, "PP_FAKE_FREE_BYTES": str(12 * 1024 ** 3),
            "PP_MEDIA_HELPER": os.path.join(bindir, "pp-media-host"),
        }
        if base_step() != 1:  # the device's base step (src/core/device_facts.h PP_TEXT_SIZE): the host's override
            write(os.path.join(tmp, "device-facts"), f"PP_TEXT_SIZE='{base_step()}'\n")
            self.env["PP_DEVICE_FACTS"] = os.path.join(tmp, "device-facts")
        if plat == "r36s":  # the kernel's words (the host's: the environment) and the device's facts
            self.env.update(pp_screen="640x480", pp_rotate="0")
            write(os.path.join(tmp, "device-facts"), R36S_FACTS)
            self.env["PP_DEVICE_FACTS"] = os.path.join(tmp, "device-facts")
        write(os.path.join(tmp, "meminfo"), MEMINFO)
        self.env["PP_PROC_MEMINFO"] = os.path.join(tmp, "meminfo")
        if self.h700:
            write(os.path.join(tmp, "lid"), "0\n")
            self.env["PP_FAKE_LID"] = os.path.join(tmp, "lid")
            bl = os.path.join(self.sysfs, "class", "backlight", "backlight")
            for name, value in (("max_brightness", 2499), ("brightness", 1249), ("bl_power", 0)):
                write(os.path.join(bl, name), f"{value}\n")
            # rtc1, as on the device: the Power off delay row (src/chip/h700/sleep_h700.h)
            write(os.path.join(self.sysfs, "class", "rtc", "rtc1", "since_epoch"), "5000\n")
            write(os.path.join(self.sysfs, "class", "rtc", "rtc1", "wakealarm"), "\n")
            # PaperPlane's pphold, as on every H700 image: the Tap to power row (src/features/power_hold.h)
            script_file(os.path.join(tmp, "pphold"), "#!/bin/sh\nexit 0\n")
            self.env["PP_PPHOLD"] = os.path.join(tmp, "pphold")
        self.battery(87, "Discharging")
        self.auto = []      # frames main.c writes itself: launching, back, poweroff, restart, first
        self.first_start = False  # a scene of the first start: no settings file (--lang writes none)
        self.power_ask = False    # Power button (hold) Ask first: the power dialog (finish adds it to settings.txt)
        if LANG:
            self.env["PP_LANG_DIR"] = LANG_DIR
        self.wifi_on = self.time_on = self.xfer_on = self.net_on = self.ssh_on = self.update_on = self.bt_on = False
        self.update_curl = False
        self.scraper_on = False
        self.romm_on = False
        self.cheevos_on = False
        self.card_on = False  # a card in the second slot that can hold games

    def ra_cfg(self):
        """The retroarch.cfg the menu reads (Settings > Hotkeys): the platform's root one."""
        return root_cfg(self.plat)

    def battery(self, pct, status, plugged=0):
        """Stand-in power supplies; pct None: no battery at all."""
        base = os.path.join(self.sysfs, "class", "power_supply")
        shutil.rmtree(base, ignore_errors=True)
        if self.h700:
            if pct is not None:
                for rel, v in (("battery/type", "Battery"), ("battery/capacity", pct), ("battery/status", status),
                               ("battery/voltage_now", 3987000)):
                    write(os.path.join(base, rel), f"{v}\n")
            write(os.path.join(base, "test-usb", "type"), "USB\n")
            write(os.path.join(base, "test-usb", "online"), f"{plugged}\n")
        else:
            if pct is not None:
                for rel, v in (("battery/capacity", pct), ("battery/status", status), ("battery/voltage_now", 3987000)):
                    write(os.path.join(base, rel), f"{v}\n")
            write(os.path.join(base, "ac", "online"), f"{plugged}\n")
            write(os.path.join(base, "usb", "online"), "0\n")

    def games_in(self, system, *names, data=b""):
        for n in names:
            write(os.path.join(self.games, "Roms", folder_of(system), n), data)

    def settings(self, text):
        """settings.txt; in the Large text size with text_size=large (Settings > Text size)."""
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), text + ("text_size=large\n" if TEXT_SIZE == "large" else "") +
              (f"language={LANG}\n" if LANG else "") + (f"font={FONT}\n" if FONT else ""))

    def media(self, name):
        path = os.path.join(MEDIA, name)
        if not os.path.exists(path):
            raise SystemExit(f"{path} missing: run tests/make_test_media.sh")
        return path

    def wifi(self, time_auto=True, xfer=True, **fields):
        """PaperPlane's Wi-Fi (and time, file transfer) on the image, its summary as fields."""
        self.wifi_on, self.time_on, self.xfer_on = True, time_auto, xfer
        self.wrun = os.path.join(self.tmp, "ppwifi-run")
        self.xrun = os.path.join(self.tmp, "ppxfer-run")
        lib = os.path.join(self.tmp, "lib")
        for d in (self.wrun, self.xrun, lib):
            os.makedirs(d, exist_ok=True)
        write(os.path.join(self.tmp, "device.conf"), "PPWIFI_IFACE=wlan0\n")
        script_file(os.path.join(lib, "ppwifi"), FAKE_PPWIFI)
        if time_auto:
            script_file(os.path.join(lib, "pptime"), FAKE_PPTIME)
            script_file(os.path.join(self.tmp, "ppsntp"), "#!/bin/sh\nexit 0\n")
            write(os.path.join(self.games, "PaperPlane", "time", "auto"), "1\n")
        if xfer:
            script_file(os.path.join(lib, "ppxfer"), FAKE_PPXFER)
            script_file(os.path.join(self.tmp, "ppxferd"), "#!/bin/sh\nexit 0\n")
        write(os.path.join(self.tmp, "scan.txt"), SCAN)
        self.env.update(PP_PPWIFI_CONF=os.path.join(self.tmp, "device.conf"), PP_PPWIFI_RUN=self.wrun,
                        PAPERPLANE_LIB=lib, FAKE_SCAN_FILE=os.path.join(self.tmp, "scan.txt"), FAKE_SCAN="done",
                        PP_SNTP=os.path.join(self.tmp, "ppsntp"), PP_PPXFER_RUN=self.xrun,
                        PP_XFERD=os.path.join(self.tmp, "ppxferd"))
        self.wstate(**fields)
        if self.plat == "r36s":  # PP_CAP_WIFI 0: none of it shows, whatever the image holds
            self.wifi_on = self.time_on = self.xfer_on = False

    def bluetooth(self, bt="off", scan="idle", devices=(), **fields):
        """PaperPlane's Bluetooth on the image (after wifi(): Settings > Network): /etc/ppbt/device.conf, ppbt's run
        folder with its summary (bt, scan and fields such as input, connected_name_hex) and its devices file (devices:
        (id, kind, paired, connected, name) each: connected is a pad's input, an audio device's stream), and a stand-in
        ppbt that does nothing (src/features/bt.h)."""
        self.bt_on = True
        run = os.path.join(self.tmp, "ppbt-run")
        os.makedirs(run, exist_ok=True)
        write(os.path.join(self.tmp, "ppbt-device.conf"), "PPBT_RADIO_MODULE=hci_uart\n")
        script_file(os.path.join(self.env["PAPERPLANE_LIB"], "ppbt"), "#!/bin/sh\nexit 0\n")
        summary = {"gen": "7", "bt": bt, "scan": scan, "found": str(len(devices)), "op": "none", "op_id": "",
                   "op_state": "idle", "op_reason": "", "paired": str(sum(1 for d in devices if d[2])),
                   "connected": str(sum(1 for d in devices if d[3])), "input": "0", "connected_name_hex": ""}
        summary.update(fields)
        write(os.path.join(run, "summary"), "".join(f"{k}={v}\n" for k, v in summary.items()))
        write(os.path.join(run, "devices"), "".join(
            f"id={i} kind={k} paired={int(p)} connected={int(n)} input={int(n and k != 'audio')} "
            f"audio={int(n and k == 'audio')} bearer=classic name_hex={hx(name)}\n" for i, k, p, n, name in devices))
        self.env.update(PP_PPBT_CONF=os.path.join(self.tmp, "ppbt-device.conf"), PP_PPBT_RUN=run)
        if self.plat != "h700":  # a chip without PaperPlane's Bluetooth: none of it shows
            self.bt_on = False

    def update(self, check="none", release=True, curl=False):
        """PaperPlane's ppupdate on the image (a stand-in, FAKE_PPUPDATE) whose check answers check, and its release file
        (About's Version) unless release is False. curl: PaperPlane's download program too (a stand-in), so that with
        Wi-Fi the Update screen offers the check over the network."""
        self.update_on = True
        script_file(os.path.join(self.tmp, "ppupdate"), FAKE_PPUPDATE)
        self.env.update(PP_PPUPDATE=os.path.join(self.tmp, "ppupdate"), FAKE_UPDATE_CHECK=check)
        if curl:
            self.update_curl = True
            script_file(os.path.join(self.tmp, "curl"), "#!/bin/sh\nexit 0\n")
            self.env["PP_CURL"] = os.path.join(self.tmp, "curl")
        if release:
            write(os.path.join(self.tmp, "paperplane-release"), UPDATE_RELEASE)
            self.env["PP_PAPERPLANE_RELEASE"] = os.path.join(self.tmp, "paperplane-release")

    def netapps(self, ts=None, sync=None, ssh=False):
        """PaperPlane's Tailscale and Syncthing on the image (after wifi()): stand-in ppts and ppsync that only save
        their switches (FAKE_NETAPP), their programs, and their run folders. ts: tailscaled's summary (backend, name, address) and with
        "url" its sign-in link, as a running Tailscale leaves them; sync: ppsync's screen file, as a running Syncthing
        leaves it (pid 4243). Each switch on GAMES on when its service is given. /proc is a stand-in: the pid files
        name processes that are not there. ssh: PaperPlane's SSH server on the image too, switched on (its row after
        Wi-Fi's)."""
        self.net_on = self.wifi_on
        lib = self.env["PAPERPLANE_LIB"]
        if ssh and self.wifi_on:
            self.ssh_on = True
            script_file(os.path.join(lib, "ppssh"), "#!/bin/sh\nexit 0\n")
            script_file(os.path.join(self.tmp, "dropbear"), "#!/bin/sh\nexit 0\n")
            self.env["PP_DROPBEAR"] = os.path.join(self.tmp, "dropbear")
            write(os.path.join(self.games, "PaperPlane", "ssh", "enabled"), "1\n")
        proc = os.path.join(self.tmp, "proc")
        for n in ("ppts", "ppsync", "ppnet"):
            script_file(os.path.join(lib, n), FAKE_NETAPP)
        for n in ("tailscaled", "syncthing"):
            script_file(os.path.join(self.tmp, n), "#!/bin/sh\nexit 0\n")
        runs = {d: os.path.join(self.tmp, "run-" + d) for d in ("ppnet", "ppts", "ppsync")}
        for d in runs.values():
            os.makedirs(d, exist_ok=True)
        self.env.update(PP_TAILSCALED=os.path.join(self.tmp, "tailscaled"), PP_SYNCTHING=os.path.join(self.tmp, "syncthing"),
                        PP_PROC=proc, PP_PPNET_RUN=runs["ppnet"], PP_PPTS_RUN=runs["ppts"], PP_PPSYNC_RUN=runs["ppsync"])
        for key, pid, comm, games in (("ppts", 4242, "tailscaled", "tailscale"), ("ppsync", 4243, "syncthing", "sync")):
            item = ts if key == "ppts" else sync
            if item is None:
                continue
            write(os.path.join(proc, str(pid), "stat"), f"{pid} ({comm}) S 1 {pid} {pid} 0 -1\n")
            write(os.path.join(runs[key], "pid"), f"{pid}\n")
            write(os.path.join(runs[key], "state"), "on\n")
            write(os.path.join(self.games, "PaperPlane", games, "enabled"), "1\n")
            if key == "ppts":
                write(os.path.join(runs[key], "summary"), "".join(f"{k}={item.get(k, '')}\n" for k in ("backend", "name", "address")))
                if item.get("url"):
                    write(os.path.join(runs[key], "login_url"), item["url"] + "\n")
            else:
                write(os.path.join(runs[key], "screen"), item)

    def scraper(self, signed_in=True, state=None, end=None, last=None, job=False, settings=None):
        """The scraper on the image (after wifi(): Settings > Apps > Scraper): a stand-in pp-scrape (FAKE_SCRAPE) and its
        run folder; signed in as "tester" unless signed_in is False; state: the state file a run started here writes
        (fields over a running run's), end: the one it ends with when the scene makes its end file; last: a state file
        there from the start (a run of this boot that has ended: the account's requests today); job: a job left from
        a run cut off (Resume); settings: the screen's choices (settings.txt lines)."""
        self.scraper_on = self.wifi_on
        self.srun = os.path.join(self.tmp, "ppscrape-run")
        os.makedirs(self.srun, exist_ok=True)
        script_file(os.path.join(self.tmp, "pp-scrape"), FAKE_SCRAPE)
        run = {"state": "running", "reason": "", "system": "GBA", "name": "Metroid Fusion (USA)", "done": "1234",
               "total": "5678", "found": "1100", "notfound": "120", "failed": "14", "today": "1500", "max": "20000",
               "gen": "3", "changed": "GBA"}
        run.update(state or {})
        fin = dict(run, state="done", name="", done=run["total"])
        fin.update(end or {})
        write(os.path.join(self.tmp, "scr-state"), "".join(f"{k}={v}\n" for k, v in run.items()))
        write(os.path.join(self.tmp, "scr-end"), "".join(f"{k}={v}\n" for k, v in fin.items()))
        if last:
            write(os.path.join(self.srun, "state"), "".join(f"{k}={v}\n" for k, v in last.items()))
        if signed_in:
            write(os.path.join(self.games, "PaperPlane", "accounts", "screenscraper.txt"), "user=tester\npassword=pw\n")
        if job:
            write(os.path.join(self.games, "PaperPlane", "scraper", "run", "job.txt"), "pp-scrape-job 1\n")
        if settings:
            write(os.path.join(self.games, "PaperPlane", "scraper", "settings.txt"), settings)
        self.env.update(PP_SCRAPE=os.path.join(self.tmp, "pp-scrape"), PP_SCRAPE_RUN=self.srun,
                        FAKE_SCR_STATE=os.path.join(self.tmp, "scr-state"), FAKE_SCR_END=os.path.join(self.tmp, "scr-end"))

    def romm(self, signed_in=True):
        """RomM's downloads on the image (after wifi(): Settings > Apps > RomM): a stand-in pp-romm (FAKE_ROMM) with two
        systems, a system's games in every state a row has, two BIOS files and a run under way."""
        self.romm_on = self.wifi_on
        self.mrun = os.path.join(self.tmp, "ppromm-run")
        d = os.path.join(self.tmp, "romm-lists")
        os.makedirs(self.mrun, exist_ok=True)
        script_file(os.path.join(self.tmp, "pp-romm"), FAKE_ROMM)
        # id, have (romm.h enum pp_romm_have), size, system, file, check, title
        lists = {"systems": [(1, 0, 5, "GBA", "", "", "Game Boy Advance"), (2, 0, 1, "PS", "", "", "PlayStation")],
                 "games": [(1, 1, 8 << 20, "GBA", "Golden Sun (USA).gba", "", "Golden Sun"),
                           (2, 0, 8 << 20, "GBA", "Metroid Fusion (USA).gba", "", "Metroid Fusion"),
                           (3, 2, 4 << 20, "GBA", "Odd.7z", "", "Odd"), (4, 4, 4 << 20, "GBA", "Same Name.gba", "", "Same Name"),
                           (5, 0, 16 << 20, "GBA", "Long.gba", "", "The Quite Long Name of a Game, " * 4)],
                 "bios": [(5, 1, 16384, "GBA", "gba_bios.bin", "", "gba_bios.bin"), (6, 0, 256, "GB", "gb_bios.bin", "", "gb_bios.bin")]}
        for name, rows in lists.items():
            write(os.path.join(d, name), "".join("\t".join(map(str, r)) + "\n" for r in rows))
        write(os.path.join(d, "state"), "state=running\nsystem=GBA\nname=Metroid Fusion (USA).gba\ndone=3\ntotal=12\nfailed=1\n"
              "size=8388608\nbytes=3145728\n")
        if signed_in:
            write(os.path.join(self.games, "PaperPlane", "accounts", "romm.txt"), "url=http://romm.local:8080\ntoken=t\n")
        self.env.update(PP_ROMM=os.path.join(self.tmp, "pp-romm"), PP_ROMM_RUN=self.mrun, FAKE_ROMM_DIR=d)

    def cheevos(self, mode=None):
        """RetroAchievements on the image (after wifi(): Settings > Apps > RetroAchievements): a stand-in pp-raproxy
        (FAKE_RAPROXY); mode: logged in as "Tester" with it (offline, hardcore or plain)."""
        self.cheevos_on = self.wifi_on
        self.rrun = os.path.join(self.tmp, "ppraproxy-run")
        os.makedirs(self.rrun, exist_ok=True)
        script_file(os.path.join(self.tmp, "pp-raproxy"), FAKE_RAPROXY)
        if mode:
            write(os.path.join(self.games, "PaperPlane", "accounts", "retroachievements.txt"),
                  f"user=Tester\ntoken=tok\nenabled=on\nmode={mode}\n")
        self.env.update(PP_RAPROXY=os.path.join(self.tmp, "pp-raproxy"), PP_RAPROXY_RUN=self.rrun)

    def wstate(self, scan_results=None, saved=None, **fields):
        base = {"wifi": "off", "link": "DOWN", "ssid_hex": "", "ip": "", "connected": "0", "scan": "idle",
                "scan_count": "0", "connect": "idle", "connect_ssid_hex": "", "connect_reason": ""}
        base.update(fields)
        for k, v in base.items():
            write(os.path.join(self.wrun, f"f_{k}"), v)
        write(os.path.join(self.wrun, "gen"), "1\n")
        write(os.path.join(self.wrun, "summary"), "gen=1\n" + "".join(f"{k}={v}\n" for k, v in base.items()))
        if scan_results is not None:
            write(os.path.join(self.wrun, "scan_results"), scan_results)
        write(os.path.join(self.wrun, "saved"), "".join(hx(s) + "\n" for s in (saved if saved is not None else ["Home"])))

    def ppwifi(self, n, gen=None):
        """Until the stand-in ppwifi has finished n commands. gen: the summary generation the last one wrote (the
        scene's files start at 1, each change the stand-in writes adds one): then until the Wi-Fi screen has read it
        (its host line wifi_screen_host, once per change). A command the stand-in answers with no change (on, off,
        forget here) leaves the screen as the key left it: nothing more to wait for."""
        return f"waitlines {n} {self.wrun}/done\n" + (f"waitlog gen={gen} wifi=\n" if gen else "")

    def ppxfer(self, n, on=False, failed=False):
        """Until the stand-in ppxfer has finished n commands, then until the screen has read what it wrote: on, the
        screen's own line that it is on with its password and token read; failed, its line that the start failed.
        Otherwise the stand-in wrote nothing the screen reads (FAKE_XFER=none): it shows "Starting..." from the key on,
        for XSC_START_MS (8 s), so nothing more to wait for."""
        done = f"waitlines {n} {self.xrun}/done\n"
        if on:
            return done + "waitlog xfer_screen on url=\n"
        if failed:
            return done + "waitlog xfer_screen failed error=\n"
        return done

    def handover(self):
        """The rk3326 build's own KMS buffer once the first systems screen is up (main.c pp_chip->kms_early, its
        display_handover line), with About's refresh rate; nothing on the H700's build."""
        return "waitlog display_handover to=kms\n" if PLATFORMS[self.plat][0] == ["PLATFORM=rk3326"] else ""

    def connected(self, **kw):
        self.wifi(wifi="on", link="COMPLETED", ssid_hex=hx("Home"), ip="192.0.2.20/24", connected="1",
                  scan="done", scan_count="9", scan_results=SCAN, **kw)

    def tabs(self):
        """Settings' tabs shown and their rows, in order (src/core/ui.c g_tab_rows, row_shown)."""
        general = ["volume", "brightness", "time", "power", "button_sounds", "screensaver", "screensaver_sound", "resume_game",
                   "game_switcher", "focus", "emulators"] + (["card"] if self.card_on else []) + ["diag_logs"] + \
                  (["update_channel"] if self.update_on and self.wifi_on and self.curl_found() else []) + \
                  (["update"] if self.update_on else []) + ["about"]
        t = [("general", general), ("appearance", ["theme", "background", "accent", "font", "text_size", "game_picture", "game_video", "game_video_audio", "video_delay", "menu_controls"])]
        if self.wifi_on:
            t.append(("network", ["wifi"] + (["bt"] if self.bt_on else []) + (["ssh"] if self.ssh_on else []) + (["tailscale", "syncthing"] if self.net_on else [])))
        t.append(("hotkeys", HOTKEY_ROWS))
        t.append(("apps", ["files"] + (["xfer"] if self.xfer_on else []) + (["scraper"] if self.scraper_on else []) +
                          (["romm"] if self.romm_on else []) +
                         (["retroachievements"] if self.cheevos_on else []) +
                  ["ra_menu", "ra_reset", "input_test"]))
        return t

    def pages(self):
        """General's submenus and their rows, in order: {the row that opens it: its rows}."""
        return {"power": ["screen_off", "sleep_after", "auto_off", "power_button"] + (["tap_to_power"] if self.h700 else []),
                "time": ["clock", "time_zone"] + (["time_auto"] if self.time_on else []) + ["language"],
                "emulators": ["emulator_gba", "emulator_snes"]}

    def curl_found(self):
        """The menu finds curl (update_screen.c online_possible): the scene's stand-in, else the host's own
        /usr/bin/curl (the host build's default path)."""
        return self.update_curl or ("PP_CURL" not in self.env and os.access("/usr/bin/curl", os.X_OK))

    def rows(self):
        """Every row of every tab, in order, a submenu's after the row that opens it."""
        return [r for _, rows in self.tabs() for row in rows for r in [row] + self.pages().get(row, [])]

    def to_row(self, kind, tab="general"):
        """From the first row of a tab (General: Settings just opened) to that row: R1 to its tab, then down; for a
        submenu's row, A on the row that opens it, then down."""
        for page, rows in self.pages().items():
            if kind in rows:
                return self.to_row(page, tab) + "press A\n" + "press DOWN\n" * rows.index(kind)
        names = [n for n, _ in self.tabs()]
        for i, (name, rows) in enumerate(self.tabs()):
            if kind in rows:
                return "press R1\n" * ((i - names.index(tab)) % len(names)) + "press DOWN\n" * rows.index(kind)
        raise KeyError(kind)

    def settings_row(self, kind):
        """From the systems page (waitall done): Settings open on that row."""
        return "press START\n" + self.to_row(kind)

    def finish(self):
        """In the Large text size, settings.txt with it where the scene wrote none. Every file and folder
        made so far dated FILE_TIME (Files' Info shows dates)."""
        path = os.path.join(self.games, "PaperPlane", "settings.txt")
        if (TEXT_SIZE == "large" or ((LANG or FONT) and not self.first_start)) and not os.path.exists(path):
            self.settings("theme=hangar-list\n" if LANG or FONT else "")
        if self.power_ask:
            old = ""
            if os.path.exists(path):
                with open(path) as fh:
                    old = fh.read()
            write(path, old + "power_button=ask\n")
        if not MENU_CONTROLS:
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "a") as fh:
                fh.write("menu_controls=off\n")
        for d, dirs, files in os.walk(self.games):
            for n in dirs + files:
                p = os.path.join(d, n)
                if not os.path.islink(p):
                    os.utime(p, (FILE_TIME, FILE_TIME))
        os.utime(self.games, (FILE_TIME, FILE_TIME))


# ---- the scenes: their registry and the scripts' common parts ----

SCENES = []
# Scenes that run only when --only names them (no reference frames): the other backgrounds' pictures.
ON_REQUEST = set()


def scene(name, only=None, timeout=60, on_request=False):
    def reg(fn):
        SCENES.append((name, fn, only, timeout))
        if on_request:
            ON_REQUEST.add(name)
        return fn
    return reg


def few_systems(c, gba=True):
    for s in ("GBA", "NES", "SNES", "MD") if gba else ("NES", "SNES", "MD"):
        c.games_in(s, "Game.%s" % SYSTEMS[s])


def all_systems(c):
    for s, ext in c.systems.items():
        c.games_in(s, "Game." + ext)


HOLD_POWER = "down POWER\nsleep 1100\nup POWER\n"
# Settings > Hotkeys' rows: the search's button (src/features/search_screen.h), then RetroArch's hotkeys
# (src/features/hotkeys.h) and Reset to defaults.
HOTKEY_ROWS = ["search_button", "hk_hotkey", "hk_ff_hold", "hk_ff_toggle", "hk_save", "hk_load", "hk_slot_minus", "hk_slot_plus", "hk_fps",
               "hk_screenshot", "hk_menu", "hk_quit", "hk_switch", "hk_dpad_stick", "hk_reset"]
# The systems read, and the status thread's first readings in (waitbattery: the title bar's battery and Wi-Fi icon,
# the Wi-Fi row, and About's refresh rate, which otherwise come and go with the host's timing).
OPEN = "waitall\nwaitbattery\n"
THEME_OPEN = OPEN + "waittheme\n"
THEMEC = os.path.join(ROOT, "out", "themec", "ppthemec")  # the host converter: make themec


def screen_wh(c):
    """The screen's size in this run (a turned panel's sides swapped)."""
    if FAKE_SIZE:
        w, h = (int(v) for v in FAKE_SIZE.split("x"))
        return (h, w) if FAKE_ORIENTATION else (w, h)
    if c.plat == "r36s":
        return 640, 480
    return (720, 480) if c.h700 else (720, 540)


def cover_png(w, h, seed):
    """A box-art stand-in: bands of colour from the seed, so each game's cover is told apart."""
    rows = []
    for y in range(h):
        band = (y * 6 // h + seed) % 6
        r, g, b = [(seed * 53 + band * 40) % 256, (seed * 97 + band * 25) % 256, (seed * 31 + 120 + band * 30) % 256]
        rows.append(b"\0" + bytes((r, g, b, 255)) * (w // 2) + bytes((255 - r, 255 - g, 255 - b, 255)) * (w - w // 2))

    def chunk(tag, body):
        return struct.pack(">I", len(body)) + tag + body + struct.pack(">I", zlib.crc32(tag + body))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(b"".join(rows))) + chunk(b"IEND", b""))


def label_png(w, h, seed, ring=False):
    """A label scan stand-in: a cream label with a coloured title band and stripes (ring: a disc face, transparent
    outside its circle and in its hole), told apart from cover_png's bands."""
    rows, cx, cy, r_out, r_in = [], w / 2, h / 2, min(w, h) / 2, min(w, h) * 0.12
    for y in range(h):
        row = bytearray()
        for x in range(w):
            band = y < h // 4
            stripe = (x // max(1, w // 12)) % 2
            r, g, b = (((seed * 71) % 200, 40 + (seed * 37) % 160, 90) if band else
                       (238, 226, 196) if stripe else (214, 196, 160))
            a = 255
            if ring:
                d = ((x - cx) ** 2 + (y - cy) ** 2) ** 0.5
                a = 255 if r_in < d <= r_out else 0
            row += bytes((r, g, b, a))
        rows.append(b"\0" + bytes(row))

    def chunk(tag, body):
        return struct.pack(">I", len(body)) + tag + body + struct.pack(">I", zlib.crc32(tag + body))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(b"".join(rows))) + chunk(b"IEND", b""))


# ---- running ----

def build(plat, outdir, extra=(), src=None):
    """The host build into outdir. Runs at the same time (the suites' parts) build one outdir in turn, under a lock
    file beside it: the first builds, the others find nothing to do."""
    args, *_ = PLATFORMS[plat]
    common = ["make", "-s", "-C", src or ROOT] + args + [f"HOSTOUT={outdir}", "PP_VERSION=layout-ref"] + list(extra)
    os.makedirs(os.path.dirname(os.path.abspath(outdir)), exist_ok=True)
    with open(os.path.abspath(outdir) + ".lock", "w") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        for target in ("host", "media-host"):
            r = subprocess.run(common + [target], capture_output=True, text=True)
            if r.returncode:
                raise SystemExit(f"make {target} {' '.join(args)} failed:\n{r.stdout}{r.stderr}")


FAKE_SIZE = None  # --size: the fake display's size (src/platform/host/display_fake.c PP_FAKE_SIZE) instead of the platform's
FAKE_ORIENTATION = None  # --check turned: the fake panel's "panel orientation" (display_fake.c PP_FAKE_PANEL_ORIENTATION)
TEXT_SIZE = "normal"  # --text: Settings > Text size, Normal (PaperPlane step) or Large (one more)
LANG = None  # --lang: the menu's language (settings.txt language=; src/core/lang.h), the catalogues from LANG_DIR
FONT = None  # --font: Settings > Appearance > Font (settings.txt font=; src/core/cellfont.h), its file in FONT_DIR
MENU_CONTROLS = True  # tests/layout_compare.py --controls: Settings > Appearance > Show menu controls
TEXT_TRACE = None  # --untranslated: each scene's drawn texts into TEXT_TRACE/<scene>.txt (src/core/draw.h pp_text_trace)
# A stand-in /proc/meminfo for About's Memory: 212 MB used of 984 MB.
MEMINFO = "MemTotal:        1007616 kB\nMemFree:          600000 kB\nMemAvailable:     790528 kB\n"


def base_step():
    """The base text size step for the fake display's size (src/core/ui.c pp_ui_host_base_step): 2 from 960
    wide (a host override for the references and screenshots), else 1."""
    w = int(FAKE_SIZE.split("x")[0]) if FAKE_SIZE else 720
    return 2 if w >= 960 else 1


def run_menu(argv, timeout, **kw):
    """subprocess.run(argv, capture_output=True, text=True, timeout=timeout) in a session of its own, as
    tests/test_menu.py run_menu: a stand-in RetroArch left by a timed-out scene is killed with the group."""
    p = subprocess.Popen(argv, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, errors="replace",
                         start_new_session=True, **kw)  # replace: a log line may be cut inside a character

    def end_group():
        try:
            os.killpg(p.pid, signal.SIGKILL)
        except (ProcessLookupError, PermissionError):
            pass
    try:
        try:
            out, err = p.communicate(timeout=timeout)
        except subprocess.TimeoutExpired:
            end_group()
            out, err = p.communicate()
            raise subprocess.TimeoutExpired(argv, timeout, out, err)
    finally:
        end_group()
    return subprocess.CompletedProcess(argv, p.returncode, out, err)


def base_env():
    e = {k: os.environ[k] for k in ("PATH", "HOME", "TMPDIR", "USER") if k in os.environ}
    e.update(ASAN_OPTIONS="detect_leaks=0:abort_on_error=0", MALLOC_ARENA_MAX="1", LANG="C", LC_ALL="C")
    if FAKE_SIZE:
        e["PP_FAKE_SIZE"] = FAKE_SIZE
    if FAKE_ORIENTATION:
        e["PP_FAKE_PANEL_ORIENTATION"] = FAKE_ORIENTATION
    e["PP_THEMES_DIR"] = THEMES_DIR  # the built-in themes' folders of packs (scripts/build_theme.py)
    e["PP_CJK_FONT"] = CJK_FONT  # the Chinese glyphs (scripts/build_cjk.py)
    e["PP_FONT_DIR"] = FONT_DIR  # the cell fonts (scripts/build_fonts.py)
    return e


def snaps_of(script):
    return [line.split()[1] for line in script.splitlines() if line.startswith("snap ")]


def run_scene(plat, name, fn, bindir, outdir, logs=None, card=None, timeout=None):
    """One menu process. Returns (name, {frame: path}, seconds, error or None). logs: its output goes in
    logs[name]. card: the card's class (default Card); timeout: seconds (default the registered scene's)."""
    tmp = tempfile.mkdtemp(prefix=f"pp-layout-{plat}-{name}-")
    t0 = time.monotonic()
    try:
        c = (card or Card)(plat, tmp, bindir)
        c.unreadable = None
        script = fn(c)
        c.finish()
        if c.unreadable:
            os.chmod(c.unreadable, 0)
        path = os.path.join(c.run, "script.txt")
        write(path, script)
        env = base_env()
        env.update(c.env)
        env["PP_SCRIPT"] = path
        if TEXT_TRACE:
            env["PP_TEXT_TRACE"] = os.path.join(TEXT_TRACE, name + ".txt")
        timeout = timeout or dict((n, t) for n, _, _, t in SCENES)[name]
        err = None
        try:
            r = run_menu([os.path.join(bindir, "pp-menu-host")], timeout, env=env, cwd=c.run)
            log_text = r.stdout + "\n--- stderr ---\n" + r.stderr
            if r.returncode:
                err = f"exit {r.returncode}"
            elif "gave up after" in r.stderr or "not there after" in r.stderr:
                err = "a script wait gave up: " + next(ln for ln in r.stderr.splitlines() if " after" in ln)
        except subprocess.TimeoutExpired as e:
            log_text = e.stdout.decode(errors="replace") if isinstance(e.stdout, bytes) else (e.stdout or "")
            err = "timed out"
        want = snaps_of(script) + c.auto
        got, missing = {}, []
        for s in want:
            src = os.path.join(c.frames, s + ".fb")
            if not os.path.exists(src):
                missing.append(s)
                continue
            dst = os.path.join(outdir, f"{name}.{s}.fb")
            shutil.move(src, dst)
            _, w, h, _ = PLATFORMS[plat]
            if os.path.getsize(dst) != w * h * 4:
                missing.append(s + " (wrong size)")
                continue
            got[f"{name}.{s}"] = dst
        if logs is not None:
            logs[name] = log_text
        if missing:
            err = (err + "; " if err else "") + "no frame " + ", ".join(missing)
        if err or os.environ.get("PP_TOUR_LOGS"):  # PP_TOUR_LOGS=1: every scene's log kept beside its frames
            log = os.path.join(outdir, f"{name}.log")
            write(log, log_text)
            if err:
                err += f" (log: {log})"
        return name, got, time.monotonic() - t0, err
    finally:
        for d, dirs, _ in os.walk(tmp):
            for n in dirs:
                try:
                    os.chmod(os.path.join(d, n), 0o755)
                except OSError:
                    pass
        shutil.rmtree(tmp, ignore_errors=True)


def sha(path):
    with open(path, "rb") as fh:
        return hashlib.sha256(fh.read()).hexdigest()


# ---- pictures ----

def load_fb(path):
    if path.endswith(".gz"):
        with gzip.open(path, "rb") as fh:
            return fh.read()
    with open(path, "rb") as fh:
        return fh.read()


def to_panel(data, rot):
    """What the panel shows: on the V4, memory row 0 is the panel's bottom and column 0 its right."""
    if not rot:
        return data
    a = array.array("I", data)
    a.reverse()
    return a.tobytes()


def write_png(path, data, w, h, rgb=False):
    """XRGB8888 scanout memory (B, G, R, X bytes) or, rgb=True, RGB bytes, as an RGB PNG."""
    rows = bytearray()
    for y in range(h):
        rows.append(0)
        if rgb:
            rows += data[y * w * 3:(y + 1) * w * 3]
            continue
        row = data[y * w * 4:(y + 1) * w * 4]
        px = bytearray(w * 3)
        px[0::3] = row[2::4]
        px[1::3] = row[1::4]
        px[2::3] = row[0::4]
        rows += px

    def chunk(tag, body):
        return struct.pack(">I", len(body)) + tag + body + struct.pack(">I", zlib.crc32(tag + body))
    with open(path, "wb") as fh:
        fh.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) +
                 chunk(b"IDAT", zlib.compress(bytes(rows), 6)) + chunk(b"IEND", b""))


def diff_image(new, ref, w, h):
    """RGB: the reference dimmed to a third, every changed pixel magenta. Also the count and box."""
    a = array.array("I", new)
    b = array.array("I", ref)
    out = bytearray(w * h * 3)
    n, box = 0, [w, h, -1, -1]
    for i in range(w * h):
        p = b[i]
        if (a[i] ^ p) & 0xFFFFFF:
            out[i * 3:i * 3 + 3] = b"\xff\x00\xff"
            n += 1
            x, y = i % w, i // w
            box = [min(box[0], x), min(box[1], y), max(box[2], x), max(box[3], y)]
        else:
            out[i * 3] = ((p >> 16) & 0xFF) // 3
            out[i * 3 + 1] = ((p >> 8) & 0xFF) // 3
            out[i * 3 + 2] = (p & 0xFF) // 3
    return bytes(out), n, box


def sheet(plat, frames, path, cols=6, scale=3):
    """A contact sheet: every frame at a third of its size, in name order, 4 px apart."""
    _, w, h, rot = PLATFORMS[plat]
    names = sorted(frames)
    tw, th = w // scale, h // scale
    rows = (len(names) + cols - 1) // cols
    W, H = cols * (tw + 4) + 4, rows * (th + 4) + 4
    img = bytearray(b"\x40" * (W * H * 3))
    for k, name in enumerate(names):
        p = to_panel(load_fb(frames[name]), rot)
        ox, oy = 4 + (k % cols) * (tw + 4), 4 + (k // cols) * (th + 4)
        for y in range(th):
            src = p[(y * scale) * w * 4:(y * scale + 1) * w * 4]
            line = bytearray(tw * 3)
            line[0::3] = src[2::4 * scale][:tw]
            line[1::3] = src[1::4 * scale][:tw]
            line[2::3] = src[0::4 * scale][:tw]
            at = ((oy + y) * W + ox) * 3
            img[at:at + tw * 3] = line
    write_png(path, bytes(img), W, H, rgb=True)
    return names


def save_pngs(plat, frames, pngdir):
    _, w, h, rot = PLATFORMS[plat]
    os.makedirs(pngdir, exist_ok=True)
    for name, path in frames.items():
        write_png(os.path.join(pngdir, name + ".png"), to_panel(load_fb(path), rot), w, h)


def html_index(plat, names, pngdir):
    items = "\n".join(f'<figure><img src="{n}.png" loading="lazy" alt="{n}"><figcaption>{n}</figcaption></figure>'
                      for n in names)
    write(os.path.join(pngdir, "index.html"),
          f"<!doctype html><meta charset=utf-8><title>Layout reference {plat}</title>"
          "<style>body{background:#222;color:#ddd;font:13px sans-serif;margin:16px}"
          "figure{display:inline-block;margin:6px}img{width:360px;display:block}</style>"
          f"<h1>Layout reference: {plat}, {len(names)} frames</h1>\n{items}\n")


# ---- screen sizes ----

SIZES = ["720x540", "720x480", "640x480", "720x720", "854x480", "960x720", "1024x768"]


def set_size(plat, size, text):
    global FAKE_SIZE, TEXT_SIZE
    sw, sh = (int(v) for v in size.split("x"))
    mk, _, _, rot = PLATFORMS[plat]
    PLATFORMS[plat] = (mk, sw, sh, rot)
    FAKE_SIZE, TEXT_SIZE = size, text
