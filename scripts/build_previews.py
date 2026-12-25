#!/usr/bin/env python3
"""Makes the first start's theme picker's previews (src/features/theme_picker.h): the home screen in each built-in
theme, drawn by the menu itself (its host build, src/platform/host) at each screen size the platform's frontends ship,
with made-up content (every system of the chip with a stand-in game, Game Boy Advance with 24; no box art), then fitted
to the picker's size for that screen (the menu's own sum: PP_PICKER_SIZE) and written as the menu's picture file
(PPIMGZ1, by the theme converter: ppthemec --picture, tools/themec). Build tool only: it runs on the Mac with the host's
compiler. Run with python3 -I.

  python3 -I scripts/build_previews.py --platform rk3326|h700 [--no-art-book-next] [--no-pixel]

Writes out/previews/<platform>/<W>x<H>/<theme>.ppz (and <theme>.png, the screen as drawn, to look at). A carousel
theme's needs its folder (out/theme/<theme>, scripts/build_theme.py); --no-<theme> leaves it out.
scripts/make_frontend.py packs a frontend's sizes (SCREENS) into theme-previews/<W>x<H>.pack (pack_bytes). The platform's
folder gets its stamp (scripts/buildstamp.py): what it was drawn from, checked before it is packed."""
import argparse
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
from systems_list import chip_systems, chip_cores, system_ext, system_folders  # noqa: E402
import buildstamp  # noqa: E402  the platform's folder's stamp

OUT = os.path.join(ROOT, "out", "previews")
THEMES_DIR = os.path.join(ROOT, "out", "theme")  # the carousel themes' folders (scripts/build_theme.py)
PPTHEMEC = os.path.join(ROOT, "out", "themec", "ppthemec")  # the theme converter (Makefile: make themec)
# The screen sizes each frontend ships previews for (scripts/make_frontend.py --platform, --device): its devices' panels
# (PaperPlane's devices/<name>/device.json display; the RG28XX's 480x640 panel, mounted turned, shows a 640x480 screen).
# The RK3326's one frontend serves every RK3326 device.
SCREENS = {
    "rk3326": {None: ["720x540", "640x480", "1024x768"]},
    "h700": {None: ["720x480"], "rg34xx": ["720x480"], "rg40xxh": ["640x480"], "rg35xx-plus": ["640x480"],
             "rg35xx-sp": ["640x480"], "rg40xxv": ["640x480"], "rgcubexx": ["720x720"], "rg35xx-h": ["640x480"],
             "rg35xx-pro": ["640x480"], "rg34xx-sp": ["720x480"], "rg28xx": ["640x480"]},
}
# The themes, by their word in settings.txt (src/core/settings.c): the picker's items, in its order; CAROUSEL those
# drawn from a folder of their own (scripts/build_theme.py), OPTIONAL those of them a build may leave out (each with
# its --no-<word>; buildstamp.CAROUSEL).
THEMES = ["cart", "art-book-next", "pixel", "hangar-grid", "hangar-list"]
CAROUSEL = ["cart", "art-book-next", "pixel"]
OPTIONAL = ["art-book-next", "pixel"]
FAKE_TIME = "1794571200"  # 2026-11-13 12:00 UTC: the clock shows 12:00
PACK_MAGIC, PACK_NAME = b"PPPACK2\0", 56  # src/features/themepack.h


def fail(msg):
    sys.exit(f"build_previews: {msg}")


def write(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb" if isinstance(data, bytes) else "w") as fh:
        fh.write(data)


def sizes_of(platform):
    return sorted({s for v in SCREENS[platform].values() for s in v})


def png(path, xrgb, w, h):
    """XRGB8888 (B, G, R, X bytes) as an RGB PNG."""
    rows = bytearray()
    for y in range(h):
        row = xrgb[y * w * 4:(y + 1) * w * 4]
        px = bytearray(w * 3)
        px[0::3], px[1::3], px[2::3] = row[2::4], row[1::4], row[0::4]
        rows += b"\0" + px

    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)
    write(path, b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) +
          chunk(b"IDAT", zlib.compress(bytes(rows), 9)) + chunk(b"IEND", b""))


def build_host(platform):
    """The menu's host build for the platform, without the sanitizers (a build step, not a test)."""
    bindir = os.path.join(OUT, platform, "bin")
    r = subprocess.run(["make", "-s", "-C", ROOT, f"PLATFORM={platform}", f"HOSTOUT={bindir}", "PP_VERSION=previews",
                        "SAN=", "host"], capture_output=True, text=True)
    if r.returncode:
        fail(f"make host PLATFORM={platform} failed:\n{r.stdout}{r.stderr}")
    return os.path.join(bindir, "pp-menu-host")


def preview_size(menu, size):
    r = subprocess.run([menu], env={"PP_PICKER_SIZE": size, "PATH": os.environ.get("PATH", "")}, capture_output=True,
                       text=True, timeout=30)
    words = r.stdout.split()
    if r.returncode or len(words) != 3 or words[0] != "picker_preview" or words[1] != size:
        fail(f"PP_PICKER_SIZE={size}: {r.stdout}{r.stderr}")
    return tuple(int(v) for v in words[2].split("x"))


def render(menu, platform, size, theme):
    """The home screen in the theme at the size: the frame's XRGB8888 bytes, unrotated (pp_rotate=0)."""
    w, h = (int(v) for v in size.split("x"))
    tmp = tempfile.mkdtemp(prefix="pp-previews-")
    try:
        games, run, frames, cores, sysfs = (os.path.join(tmp, d) for d in ("games", "run", "frames", "cores", "sys"))
        for d in (run, frames, cores):
            os.makedirs(d)
        ext, folders = system_ext(), system_folders()
        for s in chip_systems(platform):
            write(os.path.join(games, "Roms", folders[s], "Game." + ext[s]), b"")
        for i in range(2, 25):
            write(os.path.join(games, "Roms", folders["GBA"], "Game%02d.%s" % (i, ext["GBA"])), b"")
        write(os.path.join(games, "PaperPlane", "settings.txt"), f"theme={theme}\n")
        for c in chip_cores(platform):
            write(os.path.join(cores, c), b"")
        bat = os.path.join(sysfs, "class", "power_supply")
        for rel, v in (("battery/type", "Battery"), ("battery/capacity", 87), ("battery/status", "Discharging"),
                       ("battery/voltage_now", 3987000)):
            write(os.path.join(bat, rel), f"{v}\n")
        write(os.path.join(bat, "usb", "type"), "USB\n")
        write(os.path.join(bat, "usb", "online"), "0\n")
        write(os.path.join(bat, "ac", "online"), "0\n")
        if platform == "h700":
            bl = os.path.join(sysfs, "class", "backlight", "backlight")
            for name, value in (("max_brightness", 2499), ("brightness", 1249), ("bl_power", 0)):
                write(os.path.join(bl, name), f"{value}\n")
            write(os.path.join(tmp, "lid"), "0\n")
        wait = "waitall\nwaitbattery\n" + ("waittheme\n" if theme in CAROUSEL else "")
        write(os.path.join(run, "script.txt"), wait + "snap home\nquit\n")
        env = {"PATH": os.environ.get("PATH", ""), "HOME": tmp, "LANG": "C", "LC_ALL": "C", "TZ": "UTC",
               "ASAN_OPTIONS": "detect_leaks=0",  # a tests' build (tests/layout_tour.py) has the sanitizers
               "PAPERPLANE_GAMES": games, "PAPERPLANE_RUN": run, "PAPERPLANE_REQUEST": os.path.join(run, "request"),
               "PP_FRAMES": frames, "PP_SCRIPT": os.path.join(run, "script.txt"), "PP_FAKE_SIZE": size,
               "PP_FAKE_TIME": FAKE_TIME, "PP_CORES": cores, "PP_SYSFS": sysfs,
               "PP_DEVICE_TREE": os.path.join(run, "no-device-tree"), "PP_THEMES_DIR": THEMES_DIR,
               "PP_RETROARCH": "/nonexistent", "pp_rotate": "0", "pp_screen": size}
        if platform == "h700":
            env["PP_FAKE_LID"] = os.path.join(tmp, "lid")
        r = subprocess.run([menu], env=env, cwd=run, capture_output=True, text=True, timeout=60)
        frame = os.path.join(frames, "home.fb")
        if r.returncode or not os.path.exists(frame) or "gave up after" in r.stderr:
            fail(f"{platform} {size} {theme}: no frame (exit {r.returncode})\n{r.stdout[-2000:]}{r.stderr[-2000:]}")
        with open(frame, "rb") as fh:
            data = fh.read()
        if len(data) != w * h * 4:
            fail(f"{platform} {size} {theme}: a frame of {len(data)} bytes")
        return data
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def make(platform, without=(), sizes=None, out=None, menu=None, quiet=False):
    """The previews of the sizes (default: the platform's frontends') into out/<W>x<H>/ (default
    out/previews/<platform>/screens), drawn by menu (default: a host build made here), without the carousel themes in
    without. The default build of every size into the default folder is stamped."""
    stamped = sizes is None and out is None and menu is None
    if stamped:
        buildstamp.start(f"previews-{platform}", without)
    import build_theme
    build_theme.converter()
    themes = [t for t in THEMES if t not in without]
    for t in themes:
        if t in CAROUSEL and not os.path.isdir(os.path.join(THEMES_DIR, t)):
            fail(f"no {os.path.join(THEMES_DIR, t)}: python3 -I scripts/build_theme.py" + (f" (or --no-{t})" if t in OPTIONAL else ""))
    menu = menu or build_host(platform)
    out = out or os.path.join(OUT, platform, "screens")
    if sizes is None:
        shutil.rmtree(out, ignore_errors=True)
    for size in sizes or sizes_of(platform):
        w, h = (int(v) for v in size.split("x"))
        pw, ph = preview_size(menu, size)
        d = os.path.join(out, size)
        shutil.rmtree(d, ignore_errors=True)
        for t in themes:
            shot = os.path.join(d, t + ".png")
            png(shot, render(menu, platform, size, t), w, h)
            r = subprocess.run([PPTHEMEC, "--picture", shot, os.path.join(d, t + ".ppz"), str(pw), str(ph), "255"],
                               capture_output=True, text=True, env=dict(os.environ, ASAN_OPTIONS="detect_leaks=0"))
            if r.returncode:
                fail(f"ppthemec --picture {shot}: {r.stderr}")
        if not quiet:
            print(f"build_previews: {platform} {size}: {', '.join(themes)} at {pw}x{ph}")
    if stamped:
        buildstamp.done(f"previews-{platform}")


def pack_bytes(platform, size, themes, top=None):
    """The w x h pack (src/features/themepack.h) of the themes' previews, in the order given, from top/<W>x<H>/
    (default out/previews/<platform>/screens)."""
    blobs = []
    for t in themes:
        path = os.path.join(top or os.path.join(OUT, platform, "screens"), size, t + ".ppz")
        if not os.path.isfile(path):
            fail(f"missing {path}: python3 -I scripts/build_previews.py --platform {platform}")
        with open(path, "rb") as fh:
            blobs.append((t, fh.read()))
    at = 16 + 64 * len(blobs)
    index = b""
    for t, b in blobs:
        index += t.encode().ljust(PACK_NAME, b"\0") + struct.pack("<II", at, len(b))
        at += len(b)
    return PACK_MAGIC + struct.pack("<II", len(blobs), at) + index + b"".join(b for _, b in blobs)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--platform", choices=sorted(SCREENS), required=True)
    for t in OPTIONAL:
        ap.add_argument(f"--no-{t}", action="append_const", const=t, dest="without", help=f"no {t} preview (a build without it)")
    args = ap.parse_args()
    make(args.platform, tuple(args.without or ()))


if __name__ == "__main__":
    main()
