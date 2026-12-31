#!/usr/bin/env python3
"""The layout reference: every screen and state the host build can reach, per platform, as raw
frames, with a manifest of their SHA-256s that every later layout change is checked against.

The host build (src/platform/host/display_fake.c, input_fake.c) is driven through the screens, one menu process a scene;
each `snap` is kept as <scene>.<snap>.fb (scanout memory, XRGB8888) and, with --png, as a PNG of what the panel shows.

  python3 -I tests/layout_tour.py --check rk3326        # re-render, compare with tests/layout_ref/
  python3 -I tests/layout_tour.py --check all
  python3 -I tests/layout_tour.py --update rk3326       # write tests/layout_ref/rk3326.sha256
  python3 -I tests/layout_tour.py --record              # every reference at once (all, sizes, fonts): after an agreed
                                                        # change
  python3 -I tests/layout_tour.py --check all --ref-rev HEAD   # a change: PNG diffs against the committed screens
  python3 -I tests/layout_tour.py --tour h700 --out DIR --png [--sheet]
  python3 -I tests/layout_tour.py --twice h700          # two runs, every frame byte-identical
  python3 -I tests/layout_tour.py --tour h700 --size 640x480 --only grid --png   # another panel size
  python3 -I tests/layout_tour.py --tour h700 --size 960x720 --text large --png   # in the Large text size
  python3 -I tests/layout_tour.py --check sizes         # h700 build: the other sizes, Normal and Large
  python3 -I tests/layout_tour.py --update sizes        # write tests/layout_ref/h700-<WxH>-<text>.sha256
  python3 -I tests/layout_tour.py --untranslated all    # every scene in a stand-in language: no text past the catalogue
  python3 -I tests/layout_tour.py --tour r36s --font rounded --only systems --png   # in a cell font
  python3 -I tests/layout_tour.py --check fonts         # h700 build, each cell font: FONT_SCENES at every size, Normal
                                                        # and Large, every scene at FONT_ALL_AT (h700-font-<font>.sha256)
  python3 -I tests/layout_tour.py --check fonts --part 2/4   # the second of four shares of the fonts' combinations
  python3 -I tests/layout_tour.py --check cross --part 1/4   # the full tier's part of the fonts, beside sizes: every
                                                        # scene in every font at FONT_ALL_AT, FONT_SCENES at every size
                                                        # in Ubuntu, less what --check sizes draws the same
  python3 -I tests/layout_tour.py --check turned        # h700 build on a 480x640 panel turned 270 and 90 (the RG28XX):
                                                        # each frame turned back is the 640x480 Normal reference's

Platforms: rk3326 (the V4, 720x540 rotated 180), h700 (the RG SP, 720x480) and r36s (the rk3326 build at 640x480,
unrotated, with PP_CAP_WIFI 0 to cover a device without Wi-Fi; R36S_FACTS, R36S_SCENES). Each is built into
out/layout/<platform>/ with PP_VERSION=layout-ref, so Settings' "Menu" line does not change with the commit.
Text size: Normal is the device's base step (PP_TEXT_SIZE: 1 below 960 wide, 2 from 960 wide), Large one step more.
--check sizes and --update sizes run the h700 build at the five sizes no device has in Normal and all seven in Large,
hashing and deleting each frame; --update sizes also saves its build as out/layout/ref-bin/h700/, the default --ref-bin
of --check sizes.

On a mismatch --check writes <frame>.new.png, .ref.png and .diff.png (changed pixels in magenta) into --diff-dir
(default out/layout/diff/<platform>/). The reference frames come from --ref-dir (<platform>/<frame>.fb.gz, as
--save-ref writes; default out/layout/ref) or --ref-bin (a reference build's pp-menu-host and pp-media-host).

Everything else is pinned: the clock, the battery, the Wi-Fi and file transfer stand-ins, the free space, file dates,
clips (one colour) and slowed copies; About's Memory reads a stand-in /proc/meminfo. The card, the host build, the
scenes' running and the frames are tests/tourlib.py's, shared with tools/theme_preview.py. Run with python3 -I."""
import argparse
import array
import concurrent.futures
import fcntl
import gzip
import hashlib
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import time
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
REF = os.path.join(HERE, "layout_ref")
THEME_LOCK = os.path.join(ROOT, "out", "stamps", "theme.lock")  # tests/run_build_theme.py's
_theme_lock = None
CELL_FONTS = ["rounded", "recursive", "ubuntu", "departure"]  # Settings > Appearance > Font, Classic aside (cellfont.h)

# The scenes the r36s tour runs: its own two (Settings on an image with Wi-Fi, the fact 0), and the shared ones
# that do not open a Wi-Fi or File transfer screen.
R36S_SCENES = {"boot", "no-card", "games-card-no-games", "games-card-question", "systems", "systems-all", "grid", "games", "launch", "resume", "resume-picture",
               "power-off", "settings-rows",
               "about", "settings-values", "settings-extremes", "settings-locked", "settings-lists", "emulators", "settings-themes",
               "settings-themes-names", "settings-no-controls", "screensaver", "test-mark-wifi", "files-wifi-row",
               "settings-no-wifi", "settings-no-wifi-large", "artbook", "artbook-n64-dc", "artbook-psp", "artbook-move",
               "artbook-settings", "first-boot", "first-boot-two", "focus-mode",
               "artbook-few", "artbook-test-mark", "artbook-refused", "pixel", "pixel-move", "pixel-settings", "pixel-few",
               "pixel-test-mark", "input-test", "switcher", "switcher-4x3", "switcher-long",
               "switcher-empty", "switcher-themes", "switcher-resume", "switcher-off", "switcher-game-list",
               "switcher-slide", "switcher-zoom", "switcher-fade", "switcher-box", "switcher-game", "search", "search-button", "hotkeys", "save-copy-full"}

sys.path.insert(0, os.path.join(ROOT, "scripts"))
from stage_packages import CORE_LIBRARY_NAME  # noqa: E402
import build_previews  # noqa: E402  the theme picker's previews
from systems_list import system_cores, folder_of  # noqa: E402  the cores of the systems (src/core/systems.c)
sys.path.insert(0, HERE)
import tourlib as tl  # noqa: E402  the card, the scenes' running and the frames (tests/tourlib.py)
from tourlib import (FAKE_TIME, FILE_TIME, HOLD_POWER, HOTKEY_ROWS, LONG_SSID, ON_REQUEST, OPEN, PLATFORMS, SCAN,
                     SCENES, SIZES, SYSTEMS, THEMEC, THEME_OPEN, UPDATE_AVAILABLE, UPDATE_FOUND, all_systems,
                     base_env, base_step, build, cover_png, diff_image, few_systems, html_index, hx, label_png,
                     load_fb, png_bytes, run_menu, run_scene, save_pngs, scene, screen_wh, script_file, set_size,
                     sha, sheet, to_panel, write, write_png)  # noqa: E402


# ---- the scenes ----

@scene("boot")
def _boot(c):
    c.auto.append("first")
    return "wait\nwaitbattery\nsnap no-games\npress START\nsnap settings\nquit\n"


@scene("no-card")
def _no_card(c):
    c.env["PP_FAKE_MOUNT_FAIL"] = "1"  # platform_host.c: GAMES cannot be mounted
    return ("wait\nwaitbattery\nsnap systems\npress START\nsnap settings\n" + c.to_row("files") +
            "press A\nsnap files-not-ready\nquit\n")


def second_card(c, *folders):
    """A card with these folders in the second slot."""
    first = bytearray(512)
    first[3:11], first[100:104], first[510:] = b"EXFAT   ", b"\x01\x02\x03\x04", b"\x55\xaa"
    dev, card = os.path.join(c.tmp, "mmcblk1"), os.path.join(c.tmp, "card")
    with open(dev, "wb") as fh:
        fh.write(bytes(first))
    for f in ("",) + folders:
        os.makedirs(os.path.join(card, f), exist_ok=True)
    c.env.update(PP_GAMESCARD_DEV=dev, PP_GAMESCARD_DIR=card, PP_GAMESCARD_WAIT_MS="0")
    c.card_on = True


@scene("games-card-question")
def _games_card_question(c):
    """An empty card in the second slot: the question over the home screen, No; then its row in Settings, Off and On."""
    few_systems(c)
    second_card(c)
    return (OPEN + "waitlog games_card_ask\nsnap ask\npress B\nwaitlog games_card_change\nwaitall\n" + c.settings_row("card") +
            "snap row-off\npress RIGHT\nwaitlog games_card_change\nwaitall\nwait\nsnap row-on\nquit\n")


def card_question(c, theme):
    if theme == "cart":
        cart_card(c)
    else:
        artbook_card(c, theme)
    second_card(c)
    return THEME_OPEN + "waitlog games_card_ask\nwaittheme\nsnap ask\nquit\n"


@scene("games-card-question-artbook")
def _games_card_question_artbook(c):
    return card_question(c, "art-book-next")


@scene("games-card-question-pixel")
def _games_card_question_pixel(c):
    return card_question(c, "pixel")


@scene("games-card-question-cart")
def _games_card_question_cart(c):
    return card_question(c, "cart")


@scene("games-card-no-games")
def _games_card_no_games(c):
    """A card without a game in the second slot; then one system's list on it, the only one shown."""
    second_card(c, "Roms/gba")
    return (OPEN + "snap home\npress START\n" + c.to_row("focus") + "press RIGHT\npress B\nwait\nsnap one-system\nquit\n")


@scene("systems")
def _systems(c):
    c.power_ask = True
    few_systems(c)
    return (OPEN + "snap list\npress DOWN\nsnap second\npress UP\npress UP\nsnap settings-row\n"
            "press DOWN\npress VOLUP\nsnap volume-osd\ndown F\npress VOLUP\nup F\nsnap light-osd\n"
            "sleep 1700\nsnap osd-gone\n" + HOLD_POWER + "snap power\npress B\nsnap power-closed\nquit\n")


@scene("systems-all")
def _systems_all(c):
    all_systems(c)
    return (OPEN + "snap list\npress R1\nsnap page2\npress R1\nsnap page3\npress L1\nsnap page-back\n"
            "press UP\npress UP\npress UP\npress UP\npress UP\npress UP\npress UP\npress UP\npress UP\npress UP\npress UP\n"
            "press UP\npress UP\npress UP\npress UP\npress UP\npress UP\npress UP\npress UP\npress UP\npress UP\npress UP\n"
            "snap wrapped\npress R2\nsnap letter\nquit\n")


@scene("grid")
def _grid(c):
    c.power_ask = True
    all_systems(c)
    c.settings("theme=hangar-grid\n")
    return (OPEN + "snap page1\npress RIGHT\nsnap right\npress DOWN\nsnap down\npress R1\nsnap page2\n"
            "press R1\nsnap last-page\npress L1\npress L1\npress LEFT\nsnap wrap-left\n" + HOLD_POWER + "snap power\n"
            "press B\npress VOLDOWN\nsnap volume-osd\nquit\n")


@scene("grid-no-icon")
def _grid_no_icon(c):
    all_systems(c)
    c.settings("theme=hangar-grid\n")
    c.env["PP_TEST_NO_ICON"] = "GBA"  # the host build's hook (src/features/icons.c): as if GBA had no icon
    return OPEN + "snap fallback\npress RIGHT\nsnap fallback-unselected\nquit\n"


@scene("version-line")
def _version_line(c):
    few_systems(c)
    c.env["PAPERPLANE_BUILD_ID"] = "pp-0123abcd-a-rather-long-image-name-2026-11-17"
    c.env["pp_dev"] = "1"  # platform_host.c reads the kernel's words from the environment
    return OPEN + c.handover() + "press START\nsnap settings\n" + c.to_row("about") + "press A\nsnap about\nquit\n"


@scene("grid-few")
def _grid_few(c):
    # FBNEO: a folder no system of the menu has, so it is left off.
    for s in ("GBA", "GB", "FBNEO", "SG1000", "NGPC", "PICO8", "SEGACD"):
        c.games_in(s, "G." + SYSTEMS.get(s, "sfc"))
    c.settings("theme=hangar-grid\naccent=teal\n")
    return OPEN + "snap grid\npress RIGHT\npress RIGHT\nsnap long-label\npress UP\nsnap settings-cell\nquit\n"


def artbook_card(c, theme="art-book-next"):
    """Every system with a game, Game Boy Advance with three and Super Nintendo with one (the counts under
    the logo), in a carousel theme (Art Book Next by default). One of Game Boy Advance's games is in a folder, beside
    an empty one: the count is the games, not the folders."""
    all_systems(c)
    c.games_in("GBA", "Game2.gba", "Hacks/Game3.gba")
    os.makedirs(os.path.join(c.games, "Roms", "gba", "Empty"), exist_ok=True)
    c.settings(f"theme={theme}\n")



_previews_lock = threading.Lock()
_previews = {}
_previews_top = []


def _previews_dir():
    """This run's own folder for the previews (runs side by side do not share one); removed at the end."""
    if not _previews_top:
        import atexit
        _previews_top.append(tempfile.mkdtemp(prefix="pp-layout-previews-"))
        atexit.register(shutil.rmtree, _previews_top[0], True)
    return _previews_top[0]


def previews(c, carousel=True):
    """The theme picker's previews for the card's platform at the tour's size (scripts/build_previews.py, drawn by
    this tour's own build), packed into a folder of their own for PP_THEME_PREVIEWS: with the carousel themes' or
    without. Made once a run for each platform and size (_previews_dir)."""
    _, w, h, _ = PLATFORMS[c.plat]
    size, chip = f"{w}x{h}", "h700" if c.h700 else "rk3326"
    key = (c.plat, size, carousel)
    with _previews_lock:
        if key not in _previews:
            top = os.path.join(_previews_dir(), c.plat)
            if not any(k[:2] == key[:2] for k in _previews):
                build_previews.make(chip, (), [size], top, os.path.join(c.bindir, "pp-menu-host"), quiet=True)
            d = os.path.join(top, "packs-" + ("all" if carousel else "hangar"))
            themes = [t for t in build_previews.THEMES if carousel or t not in build_previews.CAROUSEL]
            write(os.path.join(d, size + ".pack"), build_previews.pack_bytes(chip, size, themes, top))
            _previews[key] = d
    c.env["PP_THEME_PREVIEWS"] = _previews[key]


@scene("first-boot")
def _first_boot(c):
    """The first start (a settings file with no language or theme line, Ask first for the power dialog): the language list, English selected, then Down to Español and Up again; A:
    the theme picker with Hangar - Grid selected; Right to Hangar - List, Left twice to Pixel, once more to Art Book
    Next; the power dialog over it; A: Single system mode in Art Book Next, Off selected, Down to Game Boy Advance, Up to the
    last system and Down again to Off; A: Art Book Next's home screen."""
    c.power_ask = True
    all_systems(c)
    previews(c)
    c.env["PP_LANG_DIR"] = tl.LANG_DIR
    c.first_start = True
    return (OPEN + "snap languages\npress DOWN\nsnap languages-es\npress DOWN\nsnap languages-pt\npress UP\npress UP\n"
            "snap languages-again\npress A\nsnap picker\npress RIGHT\nsnap list\npress LEFT\npress LEFT\nwaittheme\nsnap pixel\n"
            "press LEFT\nwaittheme\nsnap artbook\n" + HOLD_POWER +
            "snap power\npress B\npress A\nwaittheme\nsnap focus\npress DOWN\nsnap focus-gba\npress UP\npress UP\nsnap focus-last\n"
            "press DOWN\npress A\nwaittheme\nsnap home\nquit\n")


@scene("focus-mode")
def _focus_mode(c):
    """Settings > Single system mode on Game Boy Advance: its list at the start, B there does nothing, its folder and B back;
    Recent games; the row, Right to Game Boy Color and B: its list."""
    few_systems(c)
    c.games_in("GBA", "Hacks/Hack.gba")
    c.settings("focus=GBA\n")
    return (OPEN + "snap list\npress B\nsnap b\npress A\nwait\nsnap folder\npress B\npress F\nwaitswitcher\nsnap recent\n"
            "press B\npress START\n" + c.to_row("focus") + "snap row\npress RIGHT\nsnap row-gbc\npress B\nwait\n"
            "snap gbc\nquit\n")


@scene("focus-mode-themed")
def _focus_mode_themed(c):
    """Single system mode on the NES in Cart (its Shelf at the start), then on PS1 with no games: the home screen's lines under
    its name."""
    few_systems(c)
    c.settings("theme=cart\nfocus=NES\n")
    return (THEME_OPEN + "wait\nwaitshelf\nwaittheme\nsnap cart\npress START\n" + c.to_row("focus") + "press RIGHT\n" * 10 +
            "snap row-ps\npress B\nwait\nwaittheme\nsnap empty\nquit\n")


@scene("focus-mode-pixel")
def _focus_mode_pixel(c):
    few_systems(c)
    c.settings("theme=pixel\nfocus=NES\n")
    return THEME_OPEN + "wait\nwaitshelf\nwaittheme\nsnap pixel\nquit\n"


@scene("first-boot-two")
def _first_boot_two(c):
    """An image without the carousel themes: the two Hangar themes; A on Hangar - Grid, then A on Single system mode's Off,
    gives its home screen."""
    all_systems(c)
    previews(c, carousel=False)
    c.env["PP_THEMES_DIR"] = os.path.join(c.tmp, "no-theme")  # the folders missing (settings.h pp_theme_absent)
    return OPEN + "snap picker\npress A\nsnap focus\npress A\nsnap home\nquit\n"


@scene("artbook")
def _artbook(c):
    c.power_ask = True
    artbook_card(c)
    n = len(c.systems)
    return (THEME_OPEN + "snap rest\npress RIGHT\nwaittheme\nsnap right\npress LEFT\npress LEFT\nwaittheme\nsnap wrap-left\n"
            "press LEFT\nwaittheme\nsnap before-settings\npress RIGHT\npress RIGHT\nwaittheme\nsnap first-again\n"
            "press UP\npress DOWN\npress L2\npress R2\nwaittheme\nsnap still\n" + "press R1\nwaittheme\n" * (n // 2) +
            "snap middle\npress A\nwait\nsnap games\npress B\nwaittheme\nsnap back\n" + HOLD_POWER + "snap power\n"
            "press B\npress VOLUP\nsnap volume-osd\nquit\n")


@scene("artbook-n64-dc")
def _artbook_n64_dc(c):
    """Nintendo 64 and Dreamcast, on every chip: their own art and logos."""
    artbook_card(c)
    keys = list(c.systems)
    n64, dc = keys.index("N64"), keys.index("DC")
    return (THEME_OPEN + "press RIGHT\nwaittheme\n" * n64 + "snap n64\n" + "press RIGHT\nwaittheme\n" * (dc - n64) +
            "snap dc\nquit\n")


@scene("artbook-psp")
def _artbook_psp(c):
    """PSP, on every chip: its own art and logo."""
    artbook_card(c)
    return THEME_OPEN + "press RIGHT\nwaittheme\n" * list(c.systems).index("PSP") + "snap psp\nquit\n"


@scene("artbook-move")
def _artbook_move(c):
    artbook_card(c)
    c.env["PP_ABN_FREEZE"] = "0.5"  # src/core/ui.c ab_t: every move held half way (eased)
    return THEME_OPEN + "press RIGHT\nsnap half-right\nquit\n"


@scene("artbook-settings")
def _artbook_settings(c):
    artbook_card(c)
    # Right three times: past Pixel and Cart to Hangar - List; Left three times back.
    return (THEME_OPEN + "press LEFT\nwaittheme\nsnap settings-entry\npress A\nsnap settings\n" + c.to_row("theme") +
            "snap theme-row\n" + "press RIGHT\n" * 3 + "snap hangar-list\npress B\nsnap list\npress START\n" + c.to_row("theme") +
            "press LEFT\n" * 3 + "press B\nwaittheme\nsnap again\nquit\n")


@scene("artbook-few")
def _artbook_few(c):
    c.games_in("SNES", "Game.sfc")
    c.settings("theme=art-book-next\n")
    return THEME_OPEN + "snap one\npress RIGHT\nwaittheme\nsnap settings-entry\nquit\n"


@scene("artbook-test-mark")
def _artbook_test_mark(c):
    artbook_card(c)
    c.connected()
    c.battery(100, "Charging", plugged=1)
    c.env["pp_testlog"] = "1"  # platform_host.c reads the kernel's words from the environment
    c.env["PP_FAKE_TIME"] = str(int(FAKE_TIME) + 3600 * 12 + 59 * 60)
    c.settings("theme=art-book-next\nclock=12\n")
    return THEME_OPEN + "snap mark\nquit\n"


@scene("artbook-scraper")
def _artbook_scraper(c):
    """Art Book Next's status with a scraper run in the background: its count before the percentage, its icon first."""
    artbook_card(c)
    c.connected()
    c.scraper()
    c.settings("theme=art-book-next\n")
    return (THEME_OPEN + "press LEFT\nwaittheme\npress A\n" + c.to_row("scraper") + "press A\nwaitlog scraper_screen open\n"
            f"press UP\npress A\nwaitlines 1 {c.srun}/done\nwaitlog run=2\npress B\npress B\nwaittheme\nsnap status\nquit\n")


@scene("artbook-refused")
def _artbook_refused(c):
    artbook_card(c)
    c.env["PP_THEMES_DIR"] = os.path.join(c.tmp, "no-theme")  # no pack: refused, Hangar - List's screen
    return THEME_OPEN + "snap list\nquit\n"


# A stand-in ppthemec, as tests/test_menu.py's: waits for the frame $FAKE_THEMEC_HOLD to be snapped (if set; at most
# 10 s), then runs the converter ($FAKE_THEMEC_REAL, make themec) with its arguments.
FAKE_THEMEC = r"""#!/bin/sh
if [ -n "$FAKE_THEMEC_HOLD" ]; then
  i=0; while [ ! -e "$PP_FRAMES/$FAKE_THEMEC_HOLD.fb" ] && [ $i -lt 500 ]; do sleep 0.02; i=$((i+1)); done
fi
exec "$FAKE_THEMEC_REAL" "$@"
"""
THEMEC_SOURCES = os.path.join(HERE, "themec", "sources")  # tests/test_themec.py's theme sources


@scene("theme-community")
def _theme_community(c):
    """Settings > Theme on community themes (src/features/themes_dir.h), from Hangar - List: Left to "newer" (format 3,
    which the converter refuses), its build under way (the hint "Preparing...", Hangar - List's look kept), then refused
    (the hint "Can't open theme (Update PaperPlane)"); Left to Mint (DESIGN's smallest theme), built and drawn in its colours."""
    few_systems(c)
    for src, tid in (("mint", "mint"), ("format3", "newer")):
        shutil.copytree(os.path.join(THEMEC_SOURCES, src), os.path.join(c.games, "PaperPlane", "themes", tid))
    script_file(os.path.join(c.tmp, "ppthemec"), FAKE_THEMEC)
    c.env.update(PP_THEMEC=os.path.join(c.tmp, "ppthemec"), FAKE_THEMEC_REAL=THEMEC, FAKE_THEMEC_HOLD="preparing",
                 PP_THEME_STRINGS=os.path.join(c.tmp, "no-strings.txt"))
    c.settings("theme=hangar-list\n")
    return (OPEN + c.settings_row("theme") + "press LEFT\nwaitlog theme_hint_host hint=preparing\nsnap preparing\n"
            "waitlog theme_hint_host hint=refused\nsnap refused\npress LEFT\nwaittheme\nsnap built\nquit\n")


# A stand-in converter for the refused hints: the theme r6-damaged ends on a signal, as a converter that met a picture it
# could not decode safely; the rest run the converter.
FAKE_THEMEC_SIGNAL = r"""#!/bin/sh
for a in "$@"; do case $a in */r6-damaged) kill -s SEGV $$ ;; esac; done
exec "$FAKE_THEMEC_REAL" "$@"
"""


@scene("theme-refused")
def _theme_refused(c):
    """The Theme row's hint for each reason the converter refuses a community theme (src/features/themes_dir.h enum
    pp_tdir_reason): a newer format, low contrast, no layout at this size, theme.txt over 64 KB, theme.txt not read (a
    symbolic link), the converter ended on a signal, and anything else (an older format: no reason)."""
    few_systems(c)
    themes = {"r1-format": "format = 3\n", "r2-contrast": "format = 2\ncolour.background = 404040\ncolour.text = 606060\n",
              "r3-layout": "format = 2\nview.home = row@1\nhome.name.pos = 0.08 0.37\nhome.name.size = 0.01\n", "r4-size": "format = 2\n" + "# padding\n" * 7000,
              "r6-damaged": "format = 2\n", "r7-other": "format = 1\n"}
    root = os.path.join(c.games, "PaperPlane", "themes")
    for tid, text in themes.items():
        os.makedirs(os.path.join(root, tid))
        with open(os.path.join(root, tid, "theme.txt"), "w") as fh:
            fh.write(text)
    os.makedirs(os.path.join(root, "r5-read"))
    with open(os.path.join(root, "r5-read", "real.txt"), "w") as fh:
        fh.write("format = 2\n")
    os.symlink("real.txt", os.path.join(root, "r5-read", "theme.txt"))  # listed, but the converter reads no link
    script_file(os.path.join(c.tmp, "ppthemec"), FAKE_THEMEC_SIGNAL)
    c.env.update(PP_THEMEC=os.path.join(c.tmp, "ppthemec"), FAKE_THEMEC_REAL=THEMEC,
                 PP_THEME_STRINGS=os.path.join(c.tmp, "no-strings.txt"))
    c.settings("theme=hangar-list\n")
    keys = OPEN + c.settings_row("theme")
    for tid in ("r7-other", "r6-damaged", "r5-read", "r4-size", "r3-layout", "r2-contrast", "r1-format"):  # Left from the last
        keys += f"press LEFT\nwaitlog theme_hint_host hint=refused id={tid}\nsnap {tid[3:]}\n"
    return keys + "quit\n"


# A stand-in ppthemec for "Preparing theme": says 50 % on its progress descriptor (3, ppthemec --progress-fd), waits
# for the frame $FAKE_THEMEC_HALF to be snapped (at most 10 s), then runs the converter.
FAKE_THEMEC_HALF = r"""#!/bin/sh
echo 50 >&3
i=0; while [ ! -e "$PP_FRAMES/$FAKE_THEMEC_HALF.fb" ] && [ $i -lt 500 ]; do sleep 0.02; i=$((i+1)); done
exec "$FAKE_THEMEC_REAL" "$@"
"""


@scene("theme-preparing")
def _theme_preparing(c):
    """Settings > Theme, Left from Hangar - List to Mint, a community theme to build: "Preparing theme" over Settings,
    its bar and percentage at the converter's 50 %, the Theme row's hint "Preparing..." under it."""
    few_systems(c)
    shutil.copytree(os.path.join(THEMEC_SOURCES, "mint"), os.path.join(c.games, "PaperPlane", "themes", "mint"))
    script_file(os.path.join(c.tmp, "ppthemec"), FAKE_THEMEC_HALF)
    c.env.update(PP_THEMEC=os.path.join(c.tmp, "ppthemec"), FAKE_THEMEC_REAL=THEMEC, FAKE_THEMEC_HALF="half",
                 PP_THEME_STRINGS=os.path.join(c.tmp, "no-strings.txt"))
    c.settings("theme=hangar-list\n")
    return OPEN + c.settings_row("theme") + "press LEFT\nwaitlog theme_prep_host pct=50\nsnap half\nquit\n"


@scene("theme-uses")
def _theme_uses(c):
    """The artwork message of a theme chosen in Settings (theme.uses): Left from Hangar - List to a community theme
    that declares labels (Mint with theme.uses = labels), its message once it is built and its values read; then Left to
    one that declares box art, and on to Cart (labels, and Arcade's screenshots)."""
    few_systems(c)
    for tid in ("boxart", "labels"):
        dst = os.path.join(c.games, "PaperPlane", "themes", tid)
        shutil.copytree(os.path.join(THEMEC_SOURCES, "mint"), dst)
        with open(os.path.join(dst, "theme.txt"), "a") as fh:
            fh.write(f"theme.uses = {tid}\n")
    c.env.update(PP_THEMEC=THEMEC, PP_THEME_STRINGS=os.path.join(c.tmp, "no-strings.txt"))
    c.settings("theme=hangar-list\n")
    return (OPEN + c.settings_row("theme") + "press LEFT\nwaittheme\nsnap labels\npress LEFT\nwaittheme\nsnap boxart\n"
            "press LEFT\nwaittheme\nsnap arcade\n"
            "quit\n")


# ---- the Shelf (src/features/shelf.h) in the test theme tests/themes/shelf-test (assembled into out/ by its
# assemble.py: drawn carts, slot and frames), with covers from the cover cache (src/features/covers.h) ----

_shelf_lock = threading.Lock()


def shelf_src():
    """The test theme's source folder (assemble.py --stand-ins), in a folder named by the hash of assemble.py and
    theme.txt: drawn once for each content of them. Runs side by side (the suites' parts) share it: one draws it into
    a folder of its own under a lock file, then renames that into place whole, so no run reads it part-drawn or
    while it is drawn again; the folders of other contents are removed then."""
    inputs = [os.path.join(HERE, "themes", "shelf-test", n) for n in ("assemble.py", "theme.txt")]
    key = hashlib.sha256()
    for path in inputs:
        with open(path, "rb") as fh:
            key.update(hashlib.sha256(fh.read()).digest())
    top = os.path.join(ROOT, "out", "layout", "shelf-stand-ins")
    here = os.path.join(top, key.hexdigest()[:16])
    src = os.path.join(here, "shelf-test")
    with _shelf_lock:
        if os.path.isdir(here):
            return src
        os.makedirs(top, exist_ok=True)
        with open(top + ".lock", "w") as lock:
            fcntl.flock(lock, fcntl.LOCK_EX)
            if not os.path.isdir(here):
                tmp = tempfile.mkdtemp(prefix=".new-", dir=top)
                subprocess.run([sys.executable, "-I", inputs[0], "--stand-ins", os.path.join(tmp, "shelf-test")],
                               check=True, capture_output=True)
                os.rename(tmp, here)
                for old in os.listdir(top):
                    if old != os.path.basename(here):
                        shutil.rmtree(os.path.join(top, old), ignore_errors=True)
    return src



SHELF_GAMES = {
    # system: (games, covers: (index, w, h) of the games that have box art)
    "GBA": (["Advance Wars.gba", "Golden Sun.gba", "Metroid Fusion.gba", "Mother 3.gba", "Pokemon Emerald.gba",
             "Zelda - The Minish Cap.gba"], [(0, 240, 240), (1, 260, 240), (2, 240, 250), (4, 240, 240)]),
    "GB": (["Kirby's Dream Land.gb", "Link's Awakening.gb", "Tetris.gb"], [(1, 220, 220)]),
    "SNES": (["Chrono Trigger.sfc", "Super Metroid.sfc", "Yoshi's Island.sfc"], [(0, 320, 230)]),
    "NES": (["Castlevania.nes", "Kirby's Adventure.nes", "Mega Man 2.nes", "Super Mario Bros 3.nes"],
            [(0, 180, 250), (1, 360, 200), (2, 200, 280)]),
    "PS": (["Final Fantasy VII.chd", "Vagrant Story.chd"], [(0, 300, 300)]),
    "MD": (["Gunstar Heroes.md", "Sonic 2.md"], [(1, 210, 300)]),
    "PSP": (["Lumines.iso", "Patapon.iso"], [(0, 280, 280)]),
}


def shelf_card(c, theme="shelf-test", covers=True, extra=""):
    """The Shelf's test theme as a community theme (extra: theme.txt lines added to it), built for this screen as the
    menu would have built it, saved as the theme; its systems' games, some with box art (covers made by the media
    helper unless held)."""
    src = shelf_src()
    dst = os.path.join(c.games, "PaperPlane", "themes", theme)
    shutil.copytree(src, dst)
    if extra:
        with open(os.path.join(dst, "theme.txt"), "a") as fh:
            fh.write("\n[theme]\n" + extra)
    w, h = screen_wh(c)
    out = os.path.join(c.games, "PaperPlane", "Cache", "Themes", theme)
    subprocess.run([THEMEC, "--size", f"{w}x{h}", "--stamp", "--copy-texts", dst, out], check=True, capture_output=True)
    for system, (games, art) in SHELF_GAMES.items():
        c.games_in(system, *games)
        for i, aw, ah in art:
            write(os.path.join(c.games, "Roms", folder_of(system), "boxart", os.path.splitext(games[i])[0] + ".png"),
                  cover_png(aw, ah, i + len(system)))
    c.games_in("GBA", "Hacks/Fire Red Omega.gba")
    if not covers:
        c.env["PP_COVERS_HOLD"] = "1"
    if os.environ.get("PP_TOUR_LOGS"):
        c.env["pp_testlog"] = "1"
    c.settings(f"theme={theme}\n")


def shelf_open(c, system):
    """From the systems list (Hangar - List's: the test theme's home view) into a system's Shelf."""
    keys = [s for s in c.systems if s in SHELF_GAMES]
    return OPEN + "press DOWN\n" * keys.index(system) + "press A\nwait\nwaitshelf\n"


@scene("shelf")
def _shelf(c):
    """The Shelf at rest in each kind of system: GBA (a grey cart tinted gold, fill anchored at the top, covers from
    the cache), a folder card, GB (a grey cart), SNES (a placeholder cart, covers fitted whole, its default label),
    NES (bare natural covers of three shapes with a border), PS (a 1:1 window), MD (7:10) and PSP (a round window
    under the frame's overlay); Right moves one game."""
    shelf_card(c)
    order = [s for s in c.systems if s in SHELF_GAMES]
    script = shelf_open(c, "GBA") + "snap gba\npress RIGHT\nwaitshelf\nsnap gba-right\npress LEFT\npress LEFT\nwaitshelf\nsnap folder\npress B\n"
    at = order.index("GBA")
    for sysname in sorted(("GB", "SNES", "NES", "PS", "MD", "PSP"), key=order.index):
        i = order.index(sysname)
        script += ("press DOWN\n" * (i - at)) + "press A\nwait\nwaitshelf\nsnap " + sysname.lower() + "\npress B\n"
        at = i
    return script + "quit\n"


@scene("shelf-filling")
def _shelf_filling(c):
    """The cover cache filling (jobs held): every cart shows its default label with the game's name."""
    shelf_card(c, covers=False)
    return (shelf_open(c, "GBA") + "snap gba\npress B\npress DOWN\npress DOWN\npress A\nwait\nwaitshelf\nsnap nes\npress B\n"
            "press DOWN\npress A\nwait\nwaitshelf\nsnap snes\nquit\n")


@scene("shelf-move")
def _shelf_move(c):
    """A move held half way (eased): the row between two games, the old selected cart shrinking as the new grows."""
    shelf_card(c)
    c.env["PP_ABN_FREEZE"] = "0.5"
    return shelf_open(c, "GBA") + "press RIGHT\nsnap half-right\nquit\n"


def shelf_motion_scene(theme, system, ms):
    def run(c):
        shelf_card(c, theme)
        c.env["PP_MOTION_FREEZE_MS"] = str(ms)  # src/features/switcher.c: the launch's motion held at that time
        c.env["FAKE_RA_SLEEP"] = "0.3"
        c.auto += ["fade"]
        first = "press RIGHT\nwaitshelf\n" if system == "GBA" else ""  # past the Hacks folder
        return shelf_open(c, system) + first + "press A\nwaitlog menu_back\nquit\n"
    run.__doc__ = f"A launch from the Shelf ({theme}, {system}), its motion held at {ms} ms."
    return run


for _ms in (0, 100, 200, 300):
    scene(f"shelf-insert-{_ms}")(shelf_motion_scene("shelf-test", "GBA", _ms))
    scene(f"shelf-zoom-{_ms}")(shelf_motion_scene("shelf-test", "PS", _ms))


# Text items moved by a theme (themev2.h thm_item): the place at the Shelf's bottom right on the footer's top at
# either text size, right-aligned, in text_dim; the name under the carts in capitals.
TEXT_ITEMS = ("games.place.pos = 0.97 1\ngames.place.origin = 1 1\ngames.place.area = content\ngames.place.align = right\n"
              "games.place.colour = text_dim\ngames.name.case = upper\n")


@scene("text-items-shelf")
def _text_items_shelf(c):
    """The Shelf with the place moved to its bottom right (TEXT_ITEMS): the carts and the name centred on what is left;
    GBA, Right one game, the Hacks folder."""
    shelf_card(c, extra=TEXT_ITEMS)
    return (shelf_open(c, "GBA") + "snap gba\npress RIGHT\nwaitshelf\nsnap gba-right\npress LEFT\npress LEFT\nwaitshelf\n"
            "snap folder\nquit\n")


@scene("text-items-flip")
def _text_items_flip(c):
    """Flip with the place moved to its bottom right (TEXT_ITEMS): the carts centred above the name; GBA, Right."""
    shelf_card(c, extra=TEXT_ITEMS + "shelf.flip = on\nframe._default.flip.depth = 0.08\nframe.GBA.flip.depth = 0.06\n")
    c.settings("theme=shelf-test\ngame_list=flip\n")
    return shelf_open(c, "GBA") + "snap gba\npress RIGHT\nwaitshelf\nsnap gba-right\nquit\n"


@scene("text-items-list")
def _text_items_list(c):
    """List + preview with the clock and the status hidden on the game lists, the place shown in the title bar's right
    end instead, and the clock hidden on the systems list (the title keeps its room); the place follows the
    selection."""
    shelf_card(c, extra="view.games = list-preview@1\ngames.clock.visible = off\ngames.status.visible = off\n"
                        "games.place.visible = on\ngames.place.pos = 0.98 4px\ngames.place.origin = 1 0\nhome.clock.visible = off\n")
    keys = [s for s in c.systems if s in SHELF_GAMES]
    return (THEME_OPEN + "snap systems\n" + "press DOWN\n" * keys.index("GBA") + "press A\nwait\nwaittheme\nsnap gba\n"
            "press DOWN\npress DOWN\nwaitart\nsnap gba-down\nquit\n")


@scene("shelf-eject")
def _shelf_eject(c):
    """Back from a game: the cart held part way out of the slot (PP_EJECT_FREEZE), then at rest after a key."""
    shelf_card(c)
    c.env["PP_EJECT_FREEZE"] = "0.4"
    c.env["FAKE_RA_SLEEP"] = "0.2"
    c.auto += ["back"]
    return (shelf_open(c, "GBA") + "press RIGHT\nwaitshelf\npress A\nwaitlog menu_back\nsnap eject\npress SELECT\nwaitshelf\n"
            "snap rest-after-key\nquit\n")


# ---- Cart (themes/cart): the built-in theme with the Shelf, its home screen a row of the systems' carts ----

# Label scans in Cart's card (cart_card): (system, game index in SHELF_GAMES, w, h, ring). Golden Sun has box art too
# (the label comes first); Mother 3, Super Mario Bros 3 and Patapon have a label only; Final Fantasy VII's disc scan
# (round, clear outside and in its hole) comes before its box art; the rest of those systems' games their box art.
CART_LABELS = [("GBA", 1, 600, 310, False), ("GBA", 3, 600, 310, False), ("NES", 3, 600, 310, False), ("PSP", 1, 400, 400, True),
               ("PS", 0, 400, 400, True)]


def cart_card(c, covers=True):
    """Cart at Game list Shelf with every system's game (the home row), the Shelf's systems' games, box art
    (SHELF_GAMES) and label scans (CART_LABELS), covers made by the media helper unless held, and Game Boy Advance's
    Hacks folder."""
    all_systems(c)
    c.games_in("GBA", "Hacks/Fire Red Omega.gba")
    c.settings("theme=cart\ngame_list=shelf\n")
    for system, (games, art) in SHELF_GAMES.items():
        c.games_in(system, *games)
        for i, aw, ah in art:
            write(os.path.join(c.games, "Roms", folder_of(system), "boxart", os.path.splitext(games[i])[0] + ".png"),
                  cover_png(aw, ah, i + len(system)))
    for system, i, lw, lh, ring in CART_LABELS:
        game = SHELF_GAMES[system][0][i]
        write(os.path.join(c.games, "Roms", folder_of(system), "labels", os.path.splitext(game)[0] + ".png"), label_png(lw, lh, i + 3, ring))
    # N64's one game: a label scan of the usual N64 shape (165x190), cut to the label's arched shape by the frame's mask.
    write(os.path.join(c.games, "Roms", "n64", "labels", "Game.png"), label_png(165, 190, 5))
    if not covers:
        c.env["PP_COVERS_HOLD"] = "1"
    if os.environ.get("PP_TOUR_LOGS"):
        c.env["pp_testlog"] = "1"


def cart_open(c, system, at=None):
    """From the home row (at: the system selected now, default the first) into a system's Shelf."""
    keys = list(c.systems)
    return "press RIGHT\nwaittheme\n" * (keys.index(system) - keys.index(at or keys[0])) + "press A\nwait\nwaitshelf\n"


@scene("cart")
def _cart(c):
    """Cart's home screen: the systems' carts in a row, at rest, Right, round the start to Settings, PICO-8
    (the menu's own icon: it has no cart), a move held half way."""
    cart_card(c)
    keys = list(c.systems)
    return (THEME_OPEN + "snap rest\npress RIGHT\nwaittheme\nsnap right\npress LEFT\npress LEFT\nwaittheme\nsnap settings-entry\n"
            "press RIGHT\n" + "press RIGHT\nwaittheme\n" * keys.index("PICO8") + "snap pico8\nquit\n")


@scene("cart-shelf")
def _cart_shelf(c):
    """Cart's Shelf at rest: GBA (covers in, Right one game, Right to Golden Sun: its label scan fitted into the label
    window over its box art, the Hacks folder's box), GB, NES, SNES (wide and tall carts in one box: about as large), N64
    (a label scan cut by the frame's mask: the label's arched shape), MD, PS (bare discs: a disc scan with its clear
    corners and hole, the console top showing through), PSP (a ring label scan in the UMD's round window under its
    rim, beside box art); the cover windows' fit, the side carts."""
    cart_card(c)
    script = (THEME_OPEN + cart_open(c, "GBA") + "snap gba\npress RIGHT\nwaitshelf\nsnap gba-right\npress RIGHT\npress RIGHT\nwaitshelf\n"
              "snap gba-label\n" + "press LEFT\n" * 4 + "waitshelf\nsnap folder\npress B\nwaittheme\n")
    at = "GBA"
    for sysname in ("GB", "NES", "SNES", "N64", "MD", "PS", "PSP"):
        script += cart_open(c, sysname, at) + "snap " + sysname.lower() + "\n"
        if sysname == "PSP":  # Patapon: its ring label scan, box art beside it
            script += "press RIGHT\npress RIGHT\nwaitshelf\nsnap psp-label\n"
        script += "press B\nwaittheme\n"
        at = sysname
    return script + "quit\n"


def flip_card(c, covers=True):
    """Cart's card with Settings > Game list at Flip, and more games in N64 and PS (default labels) for their stacks."""
    cart_card(c, covers)
    c.games_in("N64", *[f"{g}.z64" for g in ("Hydro", "Kart", "Mystic", "Rally")])
    c.games_in("PS", *[f"{g}.chd" for g in ("Alundra", "Brigandine", "Xenogears")])
    c.settings("theme=cart\ngame_list=flip\n")


@scene("cart-flip")
def _cart_flip(c):
    """Flip (Settings > Game list): GBA's games, the selected cart facing front in the middle, the others in two turned
    stacks (the Hacks folder a deep box); Right one game; N64 (its banded side, the mirrored left strip, the recess);
    PS (bare discs); Settings > Appearance with Game list at Flip."""
    flip_card(c)
    return (THEME_OPEN + cart_open(c, "GBA") + "snap gba\npress RIGHT\nwaitshelf\nsnap gba-right\npress B\nwaittheme\n" +
            cart_open(c, "N64", "GBA") + "press RIGHT\npress RIGHT\nwaitshelf\nsnap n64\npress B\nwaittheme\n" +
            cart_open(c, "PS", "N64") + "press RIGHT\npress RIGHT\nwaitshelf\nsnap ps\npress B\nwaittheme\n"
            "press START\npress R1\npress DOWN\nsnap settings\nquit\n")


@scene("cart-flip-move")
def _cart_flip_move(c):
    """A move in Flip held half way (eased): the selected cart turning into the left stack as the next turns out of the
    right one."""
    flip_card(c)
    c.env["PP_ABN_FREEZE"] = "0.5"
    return THEME_OPEN + cart_open(c, "GBA") + "press RIGHT\nwaitshelf\nsnap half-right\nquit\n"


@scene("cart-flip-eject", on_request=True)
def _cart_flip_eject(c):
    """Back from a game in Flip: the middle cart held part way out of the slot, then at rest after a key."""
    flip_card(c)
    c.env["PP_EJECT_FREEZE"] = "0.4"
    c.env["FAKE_RA_SLEEP"] = "0.2"
    c.auto += ["back"]
    return (THEME_OPEN + cart_open(c, "GBA") + "press RIGHT\nwaitshelf\npress A\nwaitlog menu_back\nsnap eject\npress SELECT\nwaitshelf\n"
            "snap rest-after-key\nquit\n")


def flip_motion_scene(system, ms):
    def run(c):
        flip_card(c)
        c.env["PP_MOTION_FREEZE_MS"] = str(ms)
        c.env["FAKE_RA_SLEEP"] = "0.3"
        c.auto += ["fade"]
        first = "press RIGHT\nwaitshelf\n" if system == "GBA" else ""  # past the Hacks folder
        return THEME_OPEN + cart_open(c, system) + first + "press A\nwaitlog menu_back\nquit\n"
    run.__doc__ = f"A launch from Flip ({system}), its motion held at {ms} ms."
    return run


for _ms in (100,):
    scene(f"cart-flip-insert-{_ms}")(flip_motion_scene("GBA", _ms))
    scene(f"cart-flip-zoom-{_ms}")(flip_motion_scene("PS", _ms))


def flip_open_scene(system, ms):
    def run(c):
        flip_card(c)
        c.env["PP_OPEN_FREEZE_MS"] = str(ms)
        at = "" if system == list(c.systems)[0] else "press RIGHT\nwaittheme\n" * list(c.systems).index(system)
        return THEME_OPEN + at + "press A\nwait\nwaitshelf\nsnap open\nquit\n"
    run.__doc__ = f"Cart's home into {system}'s games in Flip: the opening zoom held at {ms} ms (340: its end frame)."
    return run


for _ms in (120, 250, 340):
    scene(f"cart-flip-open-{_ms}")(flip_open_scene("GBA", _ms))


# Flip's contact sheets (on request, no reference frames): every system's carts in the middle and in the
# stacks, ten games each (every other with box art), and a system of folders.
FLIP_SHEET_GAMES = ["Astro Drift", "Brick Garden", "Castle Run", "Dune Racer", "Echo Valley", "Frost Peak", "Gear Knights",
                    "Harbor Lights", "Iron Comet", "Jungle Relay"]


def flip_sheet_card(c):
    all_systems(c)
    c.settings("theme=cart\ngame_list=flip\n")
    for k, system in enumerate(c.systems):
        if system == "PORTS":
            continue
        for i, g in enumerate(FLIP_SHEET_GAMES):
            c.games_in(system, f"{g}.{c.systems[system]}")
            if i % 2:
                write(os.path.join(c.games, "Roms", folder_of(system), "boxart", g + ".png"), cover_png(240, 240, i + k))
    for g in FLIP_SHEET_GAMES[:7]:
        c.games_in("SNES", f"Folders/{g}/Game.sfc")


@scene("cart-flip-sheet", on_request=True)
def _cart_flip_sheet(c):
    """Every system in Flip, the fifth game selected; SNES's folder of folders."""
    flip_sheet_card(c)
    keys = list(c.systems)
    script, at = THEME_OPEN, keys[0]
    for system in keys:
        if system == "PORTS":
            continue
        script += cart_open(c, system, at) + "press RIGHT\n" * 4 + "waitshelf\nsnap " + system.lower() + "\n"
        if system == "SNES":
            script += ("press LEFT\n" * 4 + "waitshelf\npress A\nwait\nwaitshelf\npress RIGHT\npress RIGHT\nwaitshelf\nsnap folders\n"
                       "press B\nwait\nwaitshelf\n")
        script += "press B\nwaittheme\n"
        at = system
    return script + "quit\n"


def flip_turn_scene(system, freeze):
    def run(c):
        c.settings("theme=cart\ngame_list=flip\n")
        for i, g in enumerate(FLIP_SHEET_GAMES):
            c.games_in(system, f"{g}.{c.systems[system]}")
            if i % 2:
                write(os.path.join(c.games, "Roms", folder_of(system), "boxart", g + ".png"), cover_png(240, 240, i))
        c.env["PP_ABN_FREEZE"] = freeze
        # Four games on, back to the home and in again (the list opens there at rest), then one move.
        return (THEME_OPEN + "press A\nwait\nwaitshelf\n" + "press RIGHT\n" * 4 + "waitshelf\npress B\nwaittheme\n"
                "press A\nwait\nwaitshelf\npress RIGHT\nwaitshelf\nsnap turn\nquit\n")
    run.__doc__ = f"A move in {system}'s Flip held at {freeze} of its time (the carts turning), the only system on the card."
    return run


for _s in ("GBA", "N64", "GG", "NES"):
    scene(f"cart-flip-turn-{_s.lower()}", on_request=True)(flip_turn_scene(_s, "0.12"))


def cabinet_card(c, game_list, alone=False):
    """Cart with arcade games (alone: no other system): screenshots (4:3, one upright), one game with box art alone and
    one without a picture."""
    if not alone:
        all_systems(c)
    games = FLIP_SHEET_GAMES[1:9]
    c.games_in("ARCADE", *[f"{g}.zip" for g in games])
    for i, g in enumerate(games):
        w, h = (240, 320) if i == 4 else (320, 240)
        if i != 3:
            write(os.path.join(c.games, "Roms", "arcade", "boxart" if i == 2 else "screenshots", g + ".png"), cover_png(w, h, i))
    c.settings(f"theme=cart\ngame_list={game_list}\n")
    if os.environ.get("PP_TOUR_LOGS"):
        c.env["pp_testlog"] = "1"


@scene("cart-cabinet")
def _cart_cabinet(c):
    """The arcade cabinet, its sides in the colour each game's name picks: on the home screen, then in Flip on three
    games."""
    cabinet_card(c, "flip")
    at = "press RIGHT\nwaittheme\n" * list(c.systems).index("ARCADE")
    return (THEME_OPEN + at + "snap home\npress A\nwait\nwaitshelf\n" + "press RIGHT\n" * 2 + "waitshelf\nsnap flip-boxart\n"
            "press RIGHT\nwaitshelf\nsnap flip-no-picture\npress RIGHT\nwaitshelf\nsnap flip\nquit\n")


@scene("cart-cabinet-shelf")
def _cart_cabinet_shelf(c):
    """The cabinet in the Shelf, and the home screen's one after its list opened on a game without a picture."""
    cabinet_card(c, "shelf")
    return (THEME_OPEN + cart_open(c, "ARCADE") + "press RIGHT\n" * 2 + "waitshelf\nsnap shelf\npress RIGHT\nwaitshelf\nsnap no-picture\n"
            "press B\nwaittheme\nsnap home-no-picture\nquit\n")


# The opening zoom can land with the next move's pictures not made, and that move is then drawn more coarsely: a key that
# does nothing has the list drawn at rest, which makes them.
MOVE_READY = "press SELECT\nsleep 1\nwaitshelf\n"


def cabinet_turn_scene(freeze):
    def run(c):
        cabinet_card(c, "flip", alone=True)
        c.env["PP_ABN_FREEZE"] = freeze
        return (THEME_OPEN + "press A\nwait\nwaitshelf\n" + "press RIGHT\n" * 2 + "waitshelf\npress B\nwaittheme\n"
                "press A\nwait\nwaitshelf\n" + MOVE_READY + "press RIGHT\nwaitshelf\nsnap turn\nquit\n")
    run.__doc__ = f"A move between two cabinets in Flip held at {freeze} of its time, Arcade the only system on the card."
    return run


for _f in ("0.05", "0.2"):
    scene(f"cart-cabinet-turn-{_f[2:]}")(cabinet_turn_scene(_f))


@scene("cart-new-carts")
def _cart_new_carts(c):
    """Amiga, Nintendo DS, Neo Geo, Atari 2600 and Atari Lynx in Flip: their covers, their sides."""
    flip_sheet_card(c)
    script, at = THEME_OPEN, None
    for system in ("AMIGA", "NDS", "NEOGEO", "A2600", "LYNX"):
        script += cart_open(c, system, at) + "press RIGHT\n" * 4 + "waitshelf\nsnap " + system.lower() + "\npress B\nwaittheme\n"
        at = system
    return script + "quit\n"


@scene("cart-filling")
def _cart_filling(c):
    """The cover cache filling (jobs held): every cart shows its default label with the game's name."""
    cart_card(c, covers=False)
    return THEME_OPEN + cart_open(c, "GBA") + "snap gba\npress B\nwaittheme\n" + cart_open(c, "NES", "GBA") + "snap nes\nquit\n"


@scene("cart-move")
def _cart_move(c):
    """A move held half way (eased) in GBA's Shelf: the old selected cart shrinking as the new grows."""
    cart_card(c)
    c.env["PP_ABN_FREEZE"] = "0.5"
    # waitshelf: the newly selected cart's cover read in first (a busy host snapped its default label).
    return THEME_OPEN + cart_open(c, "GBA") + "press RIGHT\nwaitshelf\nsnap half-right\nquit\n"


@scene("cart-home-move")
def _cart_home_move(c):
    """A move of the home row held half way (eased)."""
    cart_card(c)
    c.env["PP_ABN_FREEZE"] = "0.5"
    return THEME_OPEN + "press RIGHT\nsnap half-right\nquit\n"


def cart_motion_scene(system, ms):
    def run(c):
        cart_card(c)
        c.env["PP_MOTION_FREEZE_MS"] = str(ms)  # src/features/switcher.c: the launch's motion held at that time
        c.env["FAKE_RA_SLEEP"] = "0.3"
        c.auto += ["fade"]
        first = "press RIGHT\nwaitshelf\n" if system == "GBA" else ""  # past the Hacks folder
        return THEME_OPEN + cart_open(c, system) + first + "press A\nwaitlog menu_back\nquit\n"
    run.__doc__ = f"A launch from Cart's Shelf ({system}), its motion held at {ms} ms."
    return run


for _ms in (0, 100, 200, 300):
    scene(f"cart-insert-{_ms}")(cart_motion_scene("GBA", _ms))
    scene(f"cart-zoom-{_ms}")(cart_motion_scene("PS", _ms))


def cart_open_scene(system, ms):
    def run(c):
        cart_card(c)
        c.env["PP_OPEN_FREEZE_MS"] = str(ms)  # src/core/ui.c: the opening zoom held at that time (its covers in)
        at = "" if system == list(c.systems)[0] else "press RIGHT\nwaittheme\n" * list(c.systems).index(system)
        return THEME_OPEN + at + "press A\nwait\nwaitshelf\nsnap open\nquit\n"
    run.__doc__ = (f"Cart's home into {system}'s Shelf: the opening zoom held at {ms} ms (the side carts fade in from 190 ms; "
                   "340: its end frame, the Shelf's first).")
    return run


def cart_close_scene(system, ms):
    def run(c):
        cart_card(c)
        c.env["PP_CLOSE_FREEZE_MS"] = str(ms)  # src/core/ui.c: the exit to the home held at that time
        at = "" if system == list(c.systems)[0] else "press RIGHT\nwaittheme\n" * list(c.systems).index(system)
        return THEME_OPEN + at + "press A\nwait\nwaitshelf\npress RIGHT\nwaitshelf\npress B\nwaittheme\nsnap close\nquit\n"
    run.__doc__ = (f"From {system}'s Shelf, one game on, back to Cart's home: the exit held at {ms} ms (200: its end frame, the "
                   "home with the cart showing that game).")
    return run


@scene("cart-home-labels")
def _cart_home_labels(c):
    """Cart's home after a visit to GBA's Shelf (left on its second item, a game) and N64's (their covers made): those
    carts show the label of the game each list opens on (home.cart.label = game); the others their plain carts."""
    cart_card(c)
    keys = list(c.systems)
    return (THEME_OPEN + cart_open(c, "GBA") + "press RIGHT\nwaitshelf\npress B\nwaittheme\n" + cart_open(c, "N64", "GBA") +
            "press B\nwaittheme\nsnap n64\n" + "press LEFT\nwaittheme\n" * (keys.index("N64") - keys.index("GBA")) +
            "snap gba\nquit\n")


for _ms in (0, 60, 120, 200, 250, 340):
    scene(f"cart-open-{_ms}")(cart_open_scene("GBA", _ms))
scene("cart-open-ps-120")(cart_open_scene("PS", 120))
for _ms in (60, 200):
    scene(f"cart-close-{_ms}")(cart_close_scene("GBA", _ms))


@scene("cart-eject")
def _cart_eject(c):
    """Back from a game: the cart held part way out of the slot (PP_EJECT_FREEZE), then at rest after a key."""
    cart_card(c)
    c.env["PP_EJECT_FREEZE"] = "0.4"
    c.env["FAKE_RA_SLEEP"] = "0.2"
    c.auto += ["back"]
    return (THEME_OPEN + cart_open(c, "GBA") + "press RIGHT\nwaitshelf\npress A\nwaitlog menu_back\nsnap eject\npress SELECT\nwaitshelf\n"
            "snap rest-after-key\nquit\n")


# ---- per-system backgrounds (src/features/themebg.h): the test themes of tests/themes/bgsys (assembled by its
# assemble.py --light: six systems with a picture, the rest the theme's own background) ----

_bgsys_lock = threading.Lock()


def bgsys_src(theme):
    """A test theme's source folder (bgsys-row or bgsys-art), drawn once for each content of its inputs and shared by
    runs side by side, as shelf_src's."""
    inputs = [os.path.join(HERE, "themes", "bgsys", n) for n in ("assemble.py", "row.txt", "art.txt")]
    inputs += [os.path.join(HERE, "themes", "shelf-test", n) for n in ("assemble.py", "theme.txt")]
    inputs.append(os.path.join(ROOT, "art", "icons", "icons.py"))
    key = hashlib.sha256()
    for path in inputs:
        with open(path, "rb") as fh:
            key.update(hashlib.sha256(fh.read()).digest())
    top = os.path.join(ROOT, "out", "layout", "bgsys")
    here = os.path.join(top, key.hexdigest()[:16])
    with _bgsys_lock:
        if not os.path.isdir(here):
            os.makedirs(top, exist_ok=True)
            with open(top + ".lock", "w") as lock:
                fcntl.flock(lock, fcntl.LOCK_EX)
                if not os.path.isdir(here):
                    tmp = tempfile.mkdtemp(prefix=".new-", dir=top)
                    subprocess.run([sys.executable, "-I", inputs[0], "--light", "--out", tmp], check=True, capture_output=True)
                    os.rename(tmp, here)
                    for old in os.listdir(top):
                        if old != os.path.basename(here):
                            shutil.rmtree(os.path.join(top, old), ignore_errors=True)
    return os.path.join(here, theme)


def bgsys_card(c, theme="bgsys-row", tid=None, home=None, more=""):
    """A per-system background test theme as a community theme (tid: its folder; home: another view.home; more: lines
    added to [theme]), built for this screen as the menu would have built it, saved as the theme; every system with a
    game, the Shelf's systems' games and box art."""
    dst = os.path.join(c.games, "PaperPlane", "themes", tid or theme)
    shutil.copytree(bgsys_src(theme), dst)
    if home or more:
        path = os.path.join(dst, "theme.txt")
        with open(path) as fh:
            text = fh.read()
        if home:
            text = re.sub(r"^view\.home = .*$", "view.home = " + home, text, count=1, flags=re.M)
        first = text.find("\n[size ")
        text = (text[:first] + "\n" + more + text[first:]) if first >= 0 else text + more
        with open(path, "w") as fh:
            fh.write(text)
    w, h = screen_wh(c)
    out = os.path.join(c.games, "PaperPlane", "Cache", "Themes", tid or theme)
    subprocess.run([THEMEC, "--size", f"{w}x{h}", "--stamp", "--copy-texts", dst, out], check=True, capture_output=True)
    all_systems(c)
    for system, (games, art) in SHELF_GAMES.items():
        c.games_in(system, *games)
        for i, aw, ah in art:
            write(os.path.join(c.games, "Roms", folder_of(system), "boxart", os.path.splitext(games[i])[0] + ".png"),
                  cover_png(aw, ah, i + len(system)))
    if os.environ.get("PP_TOUR_LOGS"):
        c.env["pp_testlog"] = "1"
    c.settings(f"theme={tid or theme}\n")


def bgsys_to(c, system, at=None):
    """From the home's selection (at, default the first system) Right to system, each move's pictures in."""
    keys = list(c.systems)
    return "press RIGHT\nwaittheme\n" * (keys.index(system) - keys.index(at or keys[0]))


@scene("bg-system-row")
def _bg_system_row(c):
    """The row home view with per-system backgrounds: Game Boy Advance's picture, Game Boy Color's none (the theme's
    own), Super Nintendo's home picture (its game lists have another), Settings' own; Game Boy Advance's Shelf and
    PSP's (no picture: the theme's own)."""
    bgsys_card(c)
    back = "press LEFT\nwaittheme\n" * (list(c.systems).index("SNES") + 1)  # from SNES round to Settings
    return (THEME_OPEN + "snap gba\npress RIGHT\nwaittheme\nsnap gbc\n" + bgsys_to(c, "SNES", "GBC") + "snap snes\n"
            "press A\nwait\nwaitshelf\nwaittheme\nsnap snes-shelf\npress B\nwaittheme\n" + back + "snap settings-entry\n"
            "press RIGHT\nwaittheme\npress A\nwait\nwaitshelf\nwaittheme\nsnap gba-shelf\npress B\nwaittheme\n" +
            bgsys_to(c, "PSP") + "press A\nwait\nwaitshelf\nwaittheme\nsnap psp-shelf\nquit\n")


@scene("bg-system-row-move")
def _bg_system_row_move(c):
    """A move of the row held half way (eased): Game Boy Advance's picture cross-fading into the theme's own (Game Boy
    Color has none)."""
    bgsys_card(c)
    c.env["PP_ABN_FREEZE"] = "0.5"
    return THEME_OPEN + "press RIGHT\nsnap half-right\nquit\n"


@scene("bg-system-flip")
def _bg_system_flip(c):
    """Flip (Settings > Game list) on Game Boy Advance's own picture."""
    bgsys_card(c)
    c.settings("theme=bgsys-row\ngame_list=flip\n")
    return THEME_OPEN + "press A\nwait\nwaitshelf\nwaittheme\nsnap gba\nquit\n"


def bgsys_open_scene(system, ms):
    def run(c):
        bgsys_card(c)
        c.env["PP_OPEN_FREEZE_MS"] = str(ms)  # src/core/ui.c: the opening zoom held at that time (its covers in)
        return THEME_OPEN + bgsys_to(c, system) + "press A\nwait\nwaitshelf\nsnap open\nquit\n"
    run.__doc__ = (f"The row home into {system}'s Shelf, the opening zoom held at {ms} ms: "
                   + ("one picture on both (only the carts move)" if system == "GBA" else
                      "the home's own picture cross-fading into its game lists' (the whole screen)"))
    return run


scene("bg-system-open-120")(bgsys_open_scene("GBA", 120))
scene("bg-system-open-snes-120")(bgsys_open_scene("SNES", 120))


@scene("bg-system-art")
def _bg_system_art(c):
    """The artwork home view with per-system backgrounds under its stripes (ES-DE's names), Game Boy Color with none;
    Game Boy Advance's game list (List + preview) on its picture, and Game Boy Color's on the theme's own."""
    bgsys_card(c, "bgsys-art")
    return (THEME_OPEN + "snap gba\npress RIGHT\nwaittheme\nsnap gbc\npress A\nwait\nwaittheme\nsnap gbc-games\npress B\n"
            "waittheme\npress LEFT\nwaittheme\npress A\nwait\nwaittheme\nwaitart\nsnap gba-games\nquit\n")


@scene("bg-system-art-move")
def _bg_system_art_move(c):
    """A move of the artwork home held half way: the background fading with it (background.change = fade)."""
    bgsys_card(c, "bgsys-art")
    c.env["PP_ABN_FREEZE"] = "0.5"
    return THEME_OPEN + "press RIGHT\nsnap half-right\nquit\n"


@scene("bg-system-grid")
def _bg_system_grid(c):
    """The grid home view (Hangar - Grid's) on the selected system's own picture, a cut on each move: Game Boy Advance,
    Game Boy Color (none: the theme's own), Game Boy; Settings > Background at a palette drops every picture (home and
    game list)."""
    bgsys_card(c, tid="bgsys-grid", home="grid@1")
    return (THEME_OPEN + "snap gba\npress RIGHT\nwaittheme\nsnap gbc\npress RIGHT\nwaittheme\nsnap gb\npress A\nwait\nwaitshelf\n"
            "waittheme\nsnap gb-shelf\nquit\n")


@scene("bg-system-plain")
def _bg_system_plain(c):
    """Settings > Background at a palette: no picture on the row home or a game list, the per-system ones included."""
    bgsys_card(c)
    c.settings("theme=bgsys-row\nbackground=charcoal\n")
    return THEME_OPEN + "snap home\npress A\nwait\nwaitshelf\nwaittheme\nsnap gba-shelf\nquit\n"


# ---- the theme kit's themes (kit/starter, kit/examples/full) as community themes, so a change that breaks them shows ----

def kit_card(c, folder, tid):
    """A theme of the kit (folder under kit/) as the community theme tid, built for this screen as the menu would have
    built it, saved as the theme; every system with a game, the Shelf's systems' games and box art."""
    dst = os.path.join(c.games, "PaperPlane", "themes", tid)
    shutil.copytree(os.path.join(ROOT, "kit", folder), dst, ignore=shutil.ignore_patterns("*.py", "*.md"))
    w, h = screen_wh(c)
    out = os.path.join(c.games, "PaperPlane", "Cache", "Themes", tid)
    subprocess.run([THEMEC, "--size", f"{w}x{h}", "--stamp", "--copy-texts", dst, out], check=True, capture_output=True)
    all_systems(c)
    for system, (games, art) in SHELF_GAMES.items():
        c.games_in(system, *games)
        for i, aw, ah in art:
            write(os.path.join(c.games, "Roms", folder_of(system), "boxart", os.path.splitext(games[i])[0] + ".png"),
                  cover_png(aw, ah, i + len(system)))
    if os.environ.get("PP_TOUR_LOGS"):
        c.env["pp_testlog"] = "1"
    c.settings(f"theme={tid}\n")


@scene("kit-starter")
def _kit_starter(c):
    """The kit's starter theme: the row home on Game Boy Advance (its own icon and picture, the moved name, count and
    help), Game Boy Color (the _default icon, the plain picture), Game Boy Advance's game list (List + preview, the
    first game's stars in the accent and its synopsis in the dimmer text)."""
    kit_card(c, "starter", "starter")
    write(os.path.join(c.games, "Roms", "gba", "gamelist.xml"),
          "<gameList><game><path>./Advance Wars.gba</path><rating>0.7</rating><desc>%s</desc></game></gameList>\n"
          % SHORT_SYNOPSIS)
    return (THEME_OPEN + "snap gba\npress RIGHT\nwaittheme\nsnap gbc\npress LEFT\nwaittheme\npress A\nwait\nwaittheme\n"
            "waitinfo\nwaitart\nsnap gba-games\nquit\n")


@scene("kit-full")
def _kit_full(c):
    """The kit's fuller example: the row home in its face on Game Boy Advance's picture, its Shelf in the _default
    cartridge frame with the place at the bottom right."""
    kit_card(c, os.path.join("examples", "full"), "example")
    return THEME_OPEN + "snap gba\npress A\nwait\nwaitshelf\nwaittheme\nsnap gba-shelf\nquit\n"


@scene("pixel")
def _pixel(c):
    """Pixel (the row layout): at rest, Right, round the start to Settings (the theme's own icon), SG-1000 (the menu's
    own icon in the theme's colour: the theme has none), a system's games and back, the power dialog over it, the
    volume in the clock's place."""
    c.power_ask = True
    artbook_card(c, "pixel")
    keys = list(c.systems)
    return (THEME_OPEN + "snap rest\npress RIGHT\nwaittheme\nsnap right\npress LEFT\npress LEFT\nwaittheme\nsnap settings-entry\n"
            "press RIGHT\n" + "press RIGHT\nwaittheme\n" * keys.index("SG1000") + "snap sg1000\n" +
            "press A\nwait\nwaitshelf\nsnap games\npress B\nwaittheme\nsnap back\n" + HOLD_POWER + "snap power\n"
            "press B\npress VOLUP\nsnap volume-osd\nquit\n")


@scene("pixel-move")
def _pixel_move(c):
    """A move held a quarter and half way (eased): the row a step on, the old selected icon shrinking as the new one
    grows, the name and count cross-fading."""
    artbook_card(c, "pixel")
    c.env["PP_ABN_FREEZE"] = "0.5"  # src/core/ui.c ab_t: every move held half way (eased)
    return THEME_OPEN + "press RIGHT\nsnap half-right\npress LEFT\npress LEFT\nsnap half-left\nquit\n"


@scene("pixel-settings")
def _pixel_settings(c):
    """Settings from Pixel, the Theme row's values round to Art Book Next (Settings in its look once its values are
    read) and back: each theme's folder opened in turn."""
    artbook_card(c, "pixel")
    return (THEME_OPEN + "press START\n" + c.to_row("theme") + "snap theme-row\npress LEFT\nwaittheme\nsnap artbook-value\npress B\n"
            "waittheme\nsnap artbook\npress START\n" + c.to_row("theme") + "press RIGHT\npress B\nwaittheme\nsnap again\nquit\n")


@scene("pixel-few")
def _pixel_few(c):
    """One system: it and Settings, each once."""
    c.games_in("SNES", "Game.sfc")
    c.settings("theme=pixel\n")
    return THEME_OPEN + "snap one\npress RIGHT\nwaittheme\nsnap settings-entry\nquit\n"


@scene("pixel-test-mark")
def _pixel_test_mark(c):
    """A test boot charging at 100 % on Wi-Fi with the 12-hour clock: the status in the theme's colours."""
    artbook_card(c, "pixel")
    c.connected()
    c.battery(100, "Charging", plugged=1)
    c.env["pp_testlog"] = "1"  # platform_host.c reads the kernel's words from the environment
    c.env["PP_FAKE_TIME"] = str(int(FAKE_TIME) + 3600 * 12 + 59 * 60)
    c.settings("theme=pixel\nclock=12\n")
    return THEME_OPEN + "snap mark\nquit\n"


# Pixel's Shelf: box art of every shape in one square box, bare, on the theme's colours. (system: games, box art as
# (index, w, h)); the games without art show their default label.
PIXEL_SHELF = {
    "NES": (["Castlevania.nes", "Duck Tales.nes", "Kirby's Adventure.nes", "Mega Man 2.nes", "Metroid.nes",
             "The Legend of Zelda.nes"], [(0, 180, 252), (1, 176, 250), (2, 240, 240), (4, 252, 180), (5, 180, 256)]),
    "SNES": (["Chrono Trigger.sfc", "EarthBound.sfc", "Super Metroid.sfc", "Yoshi's Island.sfc"],
             [(0, 256, 180), (1, 180, 256), (3, 256, 184)]),
    "PS": (["Final Fantasy VII.chd", "Vagrant Story.chd", "Xenogears.chd"], [(0, 300, 300), (2, 300, 296)]),
    "MD": (["Gunstar Heroes.md", "Sonic 2.md", "Streets of Rage 2.md"], []),
}


def pixel_shelf_card(c, covers=True):
    """Pixel with every system's game, PIXEL_SHELF's games and box art, Game Boy Advance's Hacks folder and an empty
    folder beside it."""
    all_systems(c)
    for system, (games, art) in PIXEL_SHELF.items():
        c.games_in(system, *games)
        for i, aw, ah in art:
            write(os.path.join(c.games, "Roms", folder_of(system), "boxart", os.path.splitext(games[i])[0] + ".png"),
                  cover_png(aw, ah, i + len(system)))
    c.games_in("GBA", "Hacks/Fire Red Omega.gba")
    os.makedirs(os.path.join(c.games, "Roms", "gba", "Empty"), exist_ok=True)
    if not covers:
        c.env["PP_COVERS_HOLD"] = "1"
    if os.environ.get("PP_TOUR_LOGS"):
        c.env["pp_testlog"] = "1"
    c.settings("theme=pixel\n")


def pixel_open(c, system, at=None):
    """From Pixel's home row (at: the system selected now, default the first) into a system's Shelf."""
    keys = list(c.systems)
    return "press RIGHT\nwaittheme\n" * (keys.index(system) - keys.index(at or keys[0])) + "press A\nwait\nwaitshelf\n"


@scene("pixel-shelf")
def _pixel_shelf(c):
    """Pixel's Shelf of box art: NES (tall, square and wide boxes in one square box, standing on the shelf; Mega Man 2
    without box art: its default label in NES's 5:7), Right one game; SNES (wide boxes, a tall one); PS (square
    cases, a game without box art); MD (no box art at all: default labels); GBA (its folders first: Empty and
    Hacks), the empty folder opened."""
    pixel_shelf_card(c)
    keys = list(c.systems)
    order = sorted(("NES", "SNES", "PS", "MD", "GBA"), key=keys.index)
    script, at = THEME_OPEN, keys[0]
    for system in order:
        script += pixel_open(c, system, at) + "snap " + system.lower() + "\n"
        if system == "NES":
            script += "press RIGHT\nwaitshelf\nsnap nes-right\npress RIGHT\nwaitshelf\nsnap nes-no-art\n"
        if system == "GBA":
            script += "press A\nwait\nwaittheme\nsnap empty-folder\npress B\nwait\nwaitshelf\n"
        script += "press B\nwaittheme\n"
        at = system
    return script + "quit\n"


@scene("pixel-shelf-filling")
def _pixel_shelf_filling(c):
    """Pixel's Shelf while the cover cache fills (jobs held): every game its default label, each in its system's
    shape (NES 5:7, SNES 7:5, PS square)."""
    pixel_shelf_card(c, covers=False)
    keys = list(c.systems)
    order = sorted(("NES", "SNES", "PS"), key=keys.index)
    script, at = THEME_OPEN, keys[0]
    for system in order:
        script += pixel_open(c, system, at) + "snap " + system.lower() + "\npress B\nwaittheme\n"
        at = system
    return script + "quit\n"


@scene("pixel-shelf-move")
def _pixel_shelf_move(c):
    """A move on Pixel's Shelf held half way (eased): the row between a tall box and the next tall one, in the first
    system (the home row held still: every move is frozen), NES's games and box art."""
    first = list(c.systems)[0]
    all_systems(c)
    games, art = PIXEL_SHELF["NES"]
    games = [os.path.splitext(g)[0] + "." + c.systems[first] for g in games]
    c.games_in(first, *games)
    for i, aw, ah in art:
        write(os.path.join(c.games, "Roms", folder_of(first), "boxart", os.path.splitext(games[i])[0] + ".png"), cover_png(aw, ah, i + 3))
    c.settings("theme=pixel\n")
    c.env["PP_ABN_FREEZE"] = "0.5"
    return THEME_OPEN + "press A\nwait\nwaitshelf\npress RIGHT\nwaitshelf\nsnap half-right\nquit\n"


@scene("accents")
def _accents(c):
    """Settings > Accent colour from Green round the values: Amber, Rose, Violet, Theme (the theme's: Hangar's green),
    Blue, Teal; the home screen, a game list and the power dialog in Teal."""
    c.power_ask = True
    few_systems(c)
    c.settings("accent=green\n")
    snaps = "".join(f"press RIGHT\nsnap accent{i}\n" for i in range(1, 7))
    return (OPEN + c.settings_row("accent") + "snap accent0\n" + snaps + "press B\nsnap list-violet\n"
            "press A\nwait\nsnap games-violet\npress B\n" + HOLD_POWER + "snap power-violet\nquit\n")


def background_scene(key):
    """Settings > Background (src/features/theme.h pp_palettes): home, a game list, the power dialog, Settings' General
    and Appearance tabs, the Wi-Fi list and its keyboard, in that background."""
    def run(c):
        few_systems(c)
        c.wifi(wifi="on", link="SCANNING", scan="done", scan_count="9", scan_results=SCAN)
        c.settings(f"background={key}\n")
        c.power_ask = True
        return (OPEN + "snap home\npress A\nwait\nsnap games\npress B\n" + HOLD_POWER + "snap power\npress B\n"
                "press START\nsnap settings\npress R1\nsnap appearance\npress L1\n" + c.to_row("wifi") + "press A\n" +
                c.ppwifi(1, gen=2) + "snap wifi\npress DOWN\npress DOWN\npress DOWN\npress A\nsnap keyboard\nquit\n")
    return run


# One dark and one light background in every tour; the others' on request (--only background-black, ...).
for _key in ("charcoal", "black", "slate", "white", "beige", "sand"):
    scene("background-" + _key, on_request=_key not in ("slate", "white"))(background_scene(_key))


@scene("background-white-grid")
def _background_white_grid(c):
    all_systems(c)
    c.settings("theme=hangar-grid\nbackground=white\naccent=amber\n")
    return OPEN + "snap grid\npress START\nsnap settings\nquit\n"


@scene("accent-rose-grid")
def _accent_rose(c):
    all_systems(c)
    c.settings("theme=hangar-grid\naccent=rose\n")
    return OPEN + "snap grid\npress START\nsnap settings\nquit\n"


@scene("clock-12")
def _clock12(c):
    few_systems(c)
    c.settings("clock=12\ntime_zone=Asia/Kolkata\n")
    return OPEN + "snap list\npress START\n" + c.to_row("clock") + "snap clock-row\n" + "press DOWN\nsnap zone-row\nquit\n"


@scene("clock-off")
def _clock_off(c):
    few_systems(c)
    c.settings("clock=off\n")
    return OPEN + "snap list\npress VOLUP\nsnap volume-osd\nquit\n"


for _name, _bat in (("battery-low", (9, "Discharging", 0)), ("battery-charging", (54, "Charging", 1)),
                    ("battery-full", (100, "Full", 1)), ("battery-plugged", (95, "Not charging", 1)),
                    ("battery-none", (None, "", 0)), ("battery-charging-low", (5, "Charging", 1)), ("battery-empty", (0, "Discharging", 0))):
    def _make(bat):
        def fn(c):
            few_systems(c)
            c.battery(*bat)
            return OPEN + "snap list\npress START\nsnap settings\nquit\n"
        return fn
    scene(_name)(_make(_bat))


@scene("test-mark")
def _test_mark(c):
    few_systems(c)
    c.env["pp_testlog"] = "1"
    c.games_in("GBA", "Legend of Zelda, The - The Minish Cap (USA, Europe) (Virtual Console).gba")
    return OPEN + "snap list\npress VOLUP\nsnap volume-osd\npress A\nwait\nsnap games\npress START\nsnap settings\nquit\n"


@scene("test-mark-wifi")
def _test_mark_wifi(c):
    few_systems(c)
    c.env["pp_testlog"] = "1"
    c.settings("clock=off\n")
    c.connected()
    return OPEN + "snap list\nquit\n"


LONG_GAMES = [
    "Advance Wars (USA).gba", "Golden Sun.gba",
    "Legend of Zelda, The - The Minish Cap (USA, Europe) (Virtual Console) [Rev 1] Translated.gba",
    "Mario & Luigi - Superstar Saga + Mario Bros. Classic (Europe) (En,Fr,De,Es,It).gba",
    "Café ☕ Edition (Japan).gba", "pokemon emerald.gba", "Zone of the Enders - The Fist of Mars (USA).gba",
    "Final Fantasy VI Advance (Europe) (En,Fr,De,Es,It).gba",
]


@scene("games")
def _games(c):
    few_systems(c)
    c.games_in("GBA", *LONG_GAMES)
    c.games_in("GBA", "Hacks/Pokemon Gaia (Hack).gba", "Hacks/Fire Red Omega.gba",
               "Hacks/Deep/A Folder Name Far Too Long For The Title Bar To Hold (Translations, 2026)/"
               "A Rather Long File Name For A Nested Game Title (Rev 2).gba")
    os.makedirs(os.path.join(c.games, "Roms", "gba", "Empty Folder"))
    # Rows: Empty Folder/, Hacks/, Advance Wars, Cafe, Final Fantasy, Game, Golden Sun, Legend of Zelda,
    # Mario & Luigi, Metroid 1-6, pokemon emerald, Zone of the Enders: 17, more than a page on both.
    c.games_in("GBA", *[f"Metroid {i}.gba" for i in range(1, 7)])
    return (OPEN + "press A\nwait\nsnap list\npress A\nwait\nsnap empty\npress B\n"
            "press DOWN\nsnap folder\npress A\nwait\nsnap in-folder\npress A\nwait\nsnap deep-parent\n"
            "press A\nwait\nsnap deep\npress B\npress B\npress B\nsnap back-at-folder\n"
            "press DOWN\npress DOWN\nsnap utf8\npress DOWN\nsnap final-fantasy\npress DOWN\npress DOWN\npress DOWN\n"
            "snap long-name\npress DOWN\nsnap long-name2\npress R1\nsnap page\npress R1\nsnap page-end\n"
            "press L1\nsnap page-up\npress R2\nsnap letter\npress L2\nsnap letter-back\npress UP\npress UP\npress UP\n"
            "press UP\npress UP\npress UP\npress UP\npress UP\npress UP\npress UP\npress UP\nsnap top\n"
            "press UP\nsnap wrapped\npress B\nsnap systems-after\nquit\n")


@scene("games-many")
def _games_many(c):
    few_systems(c)
    names = [f"{w} {i}.nes" for w in ("Alpha", "Bravo", "Charlie", "Delta", "Echo", "Foxtrot", "Golf", "Hotel")
             for i in range(1, 16)]
    c.games_in("NES", *names)
    return (OPEN + "press DOWN\npress A\nwait\nsnap top\npress R1\nsnap page2\npress R2\nsnap letter\n"
            "press R2\npress R2\nsnap letter3\npress L2\nsnap letter-back\npress L1\nsnap page-up\n"
            "press UP\npress UP\nsnap wrapped\npress DOWN\nsnap top-again\nquit\n")


@scene("games-unreadable")
def _games_unreadable(c):
    few_systems(c)
    c.games_in("GBA", "Locked/Game.gba")
    c.unreadable = os.path.join(c.games, "Roms", "gba", "Locked")
    return OPEN + "press A\nwait\npress A\nwait\nsnap cannot-open\nquit\n"


@scene("launch")
def _launch(c):
    few_systems(c)
    c.games_in("GBA", *LONG_GAMES[:3])
    c.auto += ["launching", "back"]
    c.env["FAKE_RA_SLEEP"] = "1.4"  # the stand-in RetroArch's load: past the second, the Starting screen whole
    return OPEN + "press A\nwait\npress DOWN\npress DOWN\npress A\nwaitlog menu_back\nsnap after\nquit\n"


def resume_card(c, system, rom, picture=None):
    """A card left by a Power hold in a game: the game, its state, the marker, and the screen file
    (picture: (w, h, pixels RGB565), shown size not known) when given. The core is the stand-in file."""
    c.games_in(system, rom)
    folder = os.path.join(c.games, "PaperPlane", "resume")
    write(os.path.join(folder, "game.state"), "a resume state")
    core = os.path.join(c.cores, system_cores()[system])
    marker = {"version": 1, "system": system, "rom": os.path.join(c.games, "Roms", folder_of(system), rom), "rom_size": 0,
              "rom_mtime": FILE_TIME, "core": core, "core_size": 0, "core_id": f"mtime:{int(os.stat(core).st_mtime)}",
              "state": "game.state", "state_size": 14, "why": "hold", "saved_at": FILE_TIME}
    write(os.path.join(folder, "resume.txt"), "".join(f"{k}={v}\n" for k, v in marker.items()))
    c.auto += ["launching"]
    if picture:
        # PP_FAKE_SCREEN_WAIT: the launch's draw holds for the picture's read (host only), whatever the host's load.
        c.env["PP_FAKE_SCREEN_WAIT"] = "1"
        w, h, px = picture
        with open(os.path.join(folder, "screen"), "wb") as fh:
            fh.write(b"PPSC" + struct.pack("<HHHHIHHHH", 2, 1, w, h, w * h * 2, 0, 0, 0, 0) + struct.pack(f"<{w * h}H", *px))
    return "ingame sleep 300\nwaitlog systems_ready\nquit\n"


def pixel_art(w, h):
    """A bright game-like picture, RGB565: sky, sun, hills, a white bar at the top (the text's worst case)."""
    def c565(r, g, b):
        return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
    px = []
    for y in range(h):
        for x in range(w):
            if y < h // 12:
                px.append(c565(248, 248, 248) if (x // 8) % 6 else c565(40, 40, 200))
            elif (x - w * 3 // 4) ** 2 + (y - h // 4) ** 2 < (h // 10) ** 2:
                px.append(c565(255, 220, 40))
            elif y > h * 2 // 3 + (h // 16) * ((x // 20) % 2):
                px.append(c565(40, 170, 60) if (x // 4 + y // 4) % 5 else c565(120, 80, 40))
            else:
                px.append(c565(90 + y // 2, 160 + y // 3, 250))
    return px


@scene("resume")
def _resume(c):
    """The resume boot's screen with no picture: "Resuming", a long name, the system."""
    few_systems(c)
    return resume_card(c, "GBA", LONG_GAMES[2])


@scene("resume-picture")
def _resume_picture(c):
    """The resume boot's screen over the game's last frame (no shown size: the largest whole multiple)."""
    few_systems(c)
    return resume_card(c, "GBA", LONG_GAMES[0], (160, 120, pixel_art(160, 120)))


def frame_file(path, w, h, px, shown=(0, 0), screen=(0, 0)):
    """A frame file as RetroArch's resume and switcher patches write it (src/features/resume.h: PPSC, version 2)."""
    with open(path, "wb") as fh:
        fh.write(b"PPSC" + struct.pack("<HHHHIHHHH", 2, 1, w, h, w * h * 2, shown[0], shown[1], screen[0], screen[1]) +
                 struct.pack(f"<{w * h}H", *px))


def tinted(px, r, g, b):
    """pixel_art's picture with each channel scaled (r, g, b out of 8): another game's frame."""
    out = []
    for v in px:
        out.append(((((v >> 11) & 31) * r // 8) << 11) | ((((v >> 5) & 63) * g // 8) << 5) | ((v & 31) * b // 8))
    return out


def recent_card(c, games):
    """Recent games (src/features/recent.h): games as (system, rom, frame) newest first, frame (w, h, pixels, shown) or
    None; each game's rom, its auto state in States and its frame under PaperPlane/recent."""
    folder = os.path.join(c.games, "PaperPlane", "recent")
    os.makedirs(folder, exist_ok=True)
    text = "version=1\n"
    for i, (system, rom, frame) in enumerate(games):
        c.games_in(system, rom)
        path = os.path.join(c.games, "Roms", folder_of(system), rom)
        stem = os.path.splitext(rom)[0]
        state = os.path.join(c.games, "States", folder_of(system), CORE_LIBRARY_NAME[system_cores()[system]], stem + ".state.auto")
        write(state, "a state")
        name = "none"
        if frame:
            name = "%016x.screen" % fnv1a(path)
            w, h, px, shown = frame
            frame_file(os.path.join(folder, name), w, h, px, shown)
        text += f"game={path}\nsystem={system}\nstate={state}\nframe={name}\nplayed_at={FILE_TIME - i}\n"
    write(os.path.join(folder, "recent.txt"), text)


def fnv1a(text):
    h = 0xcbf29ce484222325
    for b in text.encode():
        h = ((h ^ b) * 0x100000001b3) & 0xFFFFFFFFFFFFFFFF
    return h


SW_OPEN = "press F\nwaitswitcher\n"  # Fn/Menu let go: Recent games, every picture in


@scene("switcher")
def _switcher(c):
    """Recent games (src/features/switcher.h): Fn/Menu alone opens it on the newest game; Right and Left move (a
    neighbour each side in the middle); X takes a game off; B closes; Fn/Menu again closes. F held with a volume key
    (the light) opens nothing."""
    few_systems(c)
    art = pixel_art(240, 160)
    recent_card(c, [("GBA", "Golden Sun.gba", (240, 160, art, (0, 0))),
                    ("SNES", "Chrono Trigger (USA).sfc", (256, 224, tinted(pixel_art(256, 224), 8, 5, 3), (640, 480))),
                    ("MD", "Sonic the Hedgehog (USA, Europe).md", (320, 224, tinted(pixel_art(320, 224), 3, 6, 8), (0, 0))),
                    ("NES", "Kirby's Adventure (USA).nes", (256, 240, tinted(pixel_art(256, 240), 8, 8, 2), (0, 0)))])
    return (OPEN + "down F\npress VOLUP\nup F\nsnap f-with-volume\nsleep 1700\n" + SW_OPEN + "snap first\npress RIGHT\n"
            "waitswitcher\nsnap second\npress RIGHT\nwaitswitcher\nsnap third\npress RIGHT\npress RIGHT\nwaitswitcher\nsnap last\n"
            "press LEFT\npress X\nwaitlog switcher_remove\nwaitswitcher\nsnap removed\npress B\nsnap closed\n" + SW_OPEN +
            "snap again\npress F\nsnap f-closed\nquit\n")


# The search's keyboard opens on q: "m" is two rows down and six keys right.
SEARCH_M = "press DOWN\n" * 2 + "press RIGHT\n" * 6 + "press A\n"


@scene("search")
def _search(c):
    """The game search (src/features/search_screen.h) from the systems page: nothing typed; "m": games of three systems;
    Start: the games alone, a game without a picture, then one with everything beside it; X: the keyboard again; "mm":
    nothing found; closed."""
    preview_card(c)
    c.games_in("GB", "Mole Mania.gb", "Gauntlet II.gb")
    c.games_in("NES", "Galaga.nes", "Super Mario Bros. 3.nes", "Metal Gear.nes")
    return (OPEN + "press X\nwait\nsleep 300\nsnap empty\n" + SEARCH_M + "snap one-letter\npress START\nwaitinfo\nsnap games\n"
            "press DOWN\nwaitart\nwaitinfo\nsnap games-next\npress X\npress A\nsnap none\npress SELECT\nsnap closed\nquit\n")


@scene("search-button")
def _search_button(c):
    """Settings > Hotkeys > Search games at Select: its name in the footers; at Off: the footers without the search."""
    few_systems(c)
    row = c.settings_row("search_button")
    return (OPEN + row + "press RIGHT\nsnap select\npress B\nsnap systems-select\npress A\nwait\nsnap list-select\npress B\n" + row +
            "press RIGHT\nsnap off\npress B\nsnap systems-off\nquit\n")


def _search_themed(theme):
    def fn(c):
        """The search in a built-in theme, from a game list: "m", and the games with a preview."""
        preview_card(c)
        c.settings(f"theme={theme}\n")
        return (THEME_OPEN + "press A\nwait\nwaittheme\npress X\nwait\nsleep 300\n" + SEARCH_M + "snap one-letter\npress START\nwaitart\n"
                "waitinfo\nsnap games\nquit\n")
    return fn


for _t in ("art-book-next", "cart", "pixel"):
    scene("search-" + _t.split("-")[0])(_search_themed(_t))


@scene("switcher-4x3")
def _switcher_4x3(c):
    """A game shown at 4:3 from a frame of another shape (its shown size decides), and one shown smaller than the
    box (never larger than it was)."""
    few_systems(c)
    recent_card(c, [("SNES", "Super Metroid (Japan, USA).sfc", (256, 224, pixel_art(256, 224), (640, 480))),
                    ("GBA", "Small.gba", (240, 160, tinted(pixel_art(240, 160), 4, 8, 8), (240, 160)))])
    return OPEN + SW_OPEN + "snap wide\npress RIGHT\nwaitswitcher\nsnap small\nquit\n"


@scene("switcher-long")
def _switcher_long(c):
    """A long name, cut with "..." to the picture's width; a game with no frame (a box of the bar's colour)."""
    few_systems(c)
    recent_card(c, [("GBA", LONG_GAMES[2], (240, 160, pixel_art(240, 160), (0, 0))), ("GBA", LONG_GAMES[3], None)])
    return OPEN + SW_OPEN + "snap long\npress RIGHT\nwaitswitcher\nsnap no-frame\nquit\n"


@scene("switcher-empty")
def _switcher_empty(c):
    """No recent games yet."""
    few_systems(c)
    return OPEN + SW_OPEN + "snap empty\npress B\nquit\n"


@scene("switcher-themes")
def _switcher_themes(c):
    """Opened from the other home screens: Hangar - Grid, then Art Book Next."""
    artbook_card(c)
    c.settings("theme=hangar-grid\n")
    recent_card(c, [("GBA", "Game2.gba", (240, 160, pixel_art(240, 160), (0, 0)))])
    return (OPEN + SW_OPEN + "snap grid\npress B\npress START\n" + c.to_row("theme") + "press RIGHT\npress B\n"
            "waittheme\n" + SW_OPEN + "snap artbook\npress B\nwaittheme\nsnap artbook-back\nquit\n")


@scene("switcher-resume")
def _switcher_resume(c):
    """A on Recent games: the zoom ends on the game's last frame alone, at the size it was shown (resuming); a load
    past a second brings the Resuming box over it, the frame still at full brightness (resuming-box). Y: the fade,
    then Starting."""
    few_systems(c)
    recent_card(c, [("GBA", LONG_GAMES[0], (240, 160, pixel_art(240, 160), (720, 480)))])
    c.env["FAKE_RA_SLEEP"] = "1.4"  # the stand-in RetroArch's load: past the box's second and its fade
    c.auto += ["resuming", "resuming-box", "starting"]
    return (OPEN + SW_OPEN + "press A\nwaitlog switcher_label\nwaitlog menu_back\n" + SW_OPEN +
            "press Y\nwaitlog menu_back\nquit\n")


@scene("switcher-box")
def _switcher_box(c):
    """A slow resume, the Resuming box's fade held part way (PP_BOX_FREEZE) over the game's last frame."""
    few_systems(c)
    recent_card(c, [("GBA", LONG_GAMES[0], (240, 160, pixel_art(240, 160), (720, 480)))])
    c.env["PP_BOX_FREEZE"] = "0.2"  # src/features/switcher.c pp_sw_box_draw (eased: 0.49 of it)
    c.env["FAKE_RA_SLEEP"] = "1.4"
    c.auto += ["box-fade"]
    return OPEN + SW_OPEN + "press A\nwaitlog switcher_label\nwaitlog menu_back\nquit\n"


@scene("switcher-off")
def _switcher_off(c):
    """Recent games Off: Fn/Menu opens nothing."""
    few_systems(c)
    c.settings("game_switcher=off\n")
    recent_card(c, [("GBA", "Golden Sun.gba", (240, 160, pixel_art(240, 160), (0, 0)))])
    return OPEN + "press F\nsleep 200\nsnap off\nquit\n"


SW_GAMES = [("GBA", "Golden Sun.gba", (240, 160, pixel_art(240, 160), (0, 0))),
            ("SNES", "Chrono Trigger (USA).sfc", (256, 224, tinted(pixel_art(256, 224), 8, 5, 3), (640, 480))),
            ("MD", "Sonic the Hedgehog (USA, Europe).md", (320, 224, tinted(pixel_art(320, 224), 3, 6, 8), (0, 0)))]


@scene("switcher-game-list")
def _switcher_game_list(c):
    """Opened from a system's game list, scrolled with the cursor part way down: B closes it on the same list, cursor
    and scroll; a game started from it comes back to that list. F held with a volume key (the light) opens nothing
    there."""
    few_systems(c)
    c.games_in("GBA", *LONG_GAMES)
    c.games_in("GBA", *[f"Metroid {i}.gba" for i in range(1, 7)])
    recent_card(c, SW_GAMES)
    return (OPEN + "press A\nwait\n" + "press DOWN\n" * 14 + "snap list\ndown F\npress VOLUP\nup F\nsleep 1700\n" +
            SW_OPEN + "snap open\npress B\nsnap closed\n" + SW_OPEN + "press A\nwaitlog menu_back\nsnap back\nquit\n")


@scene("switcher-slide")
def _switcher_slide(c):
    """Right from the newest game, the slide held past half way (PP_ABN_FREEZE): the incoming picture grown
    part way from a neighbour's size, the outgoing one shrunk, each border part faded, the new name (it changes at
    the midpoint)."""
    few_systems(c)
    recent_card(c, SW_GAMES)
    c.env["PP_ABN_FREEZE"] = "0.25"  # src/features/switcher.c slide_off: every slide held there (eased: 0.58 of it)
    return OPEN + SW_OPEN + "press RIGHT\nwaitswitcher\nsnap half-right\nquit\n"


@scene("switcher-zoom")
def _switcher_zoom(c):
    """A on Recent games, the zoom held half way (PP_ABN_FREEZE): the picture between its place and the Resuming
    screen's, its border, the bars, the name lines and the neighbour part faded."""
    few_systems(c)
    recent_card(c, SW_GAMES)
    c.env["PP_ABN_FREEZE"] = "0.2"  # src/features/switcher.c exit_t (eased: 0.49 of it)
    c.env["FAKE_RA_SLEEP"] = "0.3"
    c.auto += ["zoom"]
    return OPEN + SW_OPEN + "press A\nwaitlog menu_back\nquit\n"


@scene("switcher-fade")
def _switcher_fade(c):
    """Y on Recent games, the fade to black held half way (PP_ABN_FREEZE)."""
    few_systems(c)
    recent_card(c, SW_GAMES)
    c.env["PP_ABN_FREEZE"] = "0.2"
    c.env["FAKE_RA_SLEEP"] = "0.3"
    c.auto += ["fade"]
    return OPEN + SW_OPEN + "press Y\nwaitlog menu_back\nquit\n"


@scene("switcher-game")
def _switcher_game(c):
    """Recent games in a game (Menu+Select, main.c quick_*), over a stand-in frame of the game (display_fake.c): the
    paused game first (game); another game (game-next); A there, the game's core being one that cannot save a state:
    the question (game-ask)."""
    few_systems(c)
    recent_card(c, SW_GAMES)
    path = os.path.join(c.games, "PaperPlane", "recent", "recent.txt")
    with open(path) as fh:
        text = fh.read()
    write(path, text.replace("played_at", "states=no\nplayed_at", 1))
    c.env["PP_FAKE_GAME_SHOWN_MS"] = "50"
    c.env["FAKE_RA_UNTIL"] = os.path.join(c.tmp, "game-end")
    c.auto += ["game", "game-next", "game-ask"]
    return (OPEN + SW_OPEN + "press Y\ningame sleep 700\ningame down F\ningame down SELECT\ningame up SELECT\ningame up F\n"
            "ingame waitswitcher\ningame snap game\ningame down RIGHT\ningame up RIGHT\ningame waitswitcher\n"
            "ingame snap game-next\ningame down A\ningame up A\ningame sleep 100\ningame snap game-ask\ningame down B\ningame up B\n"
            f"ingame down B\ningame up B\ningame waitlog quick_close\ningame run touch {c.env['FAKE_RA_UNTIL']}\n"
            "waitlog menu_back\nquit\n")


@scene("launch-fail")
def _launch_fail(c):
    few_systems(c)
    c.env["FAKE_RA_MODE"] = "fail"
    c.auto += ["back"]
    return OPEN + "press A\nwait\npress A\nwaitlog menu_back\nsnap error-banner\npress DOWN\nsnap banner-cleared\nquit\n"


def other_save(c, system, game):
    """Another system's save beside the game, and a card without room for a copy."""
    write(os.path.join(c.games, "Roms", folder_of(system), os.path.splitext(game)[0] + ".srm"), bytes(range(256)) * 32)
    c.env["PP_FETCH_FULL"] = "1"


@scene("save-copy-full")
def _save_copy_full(c):
    """Another system's save that can't be copied (src/features/save_fetch.h): the message in a list, on Recent games and
    on Recent games over a paused game; the game doesn't start."""
    few_systems(c)
    recent_card(c, SW_GAMES)
    shutil.rmtree(os.path.join(c.games, "States"))
    c.games_in("GBA", "Apotris.gba")
    other_save(c, "GBA", "Apotris.gba")
    other_save(c, "GBA", "Golden Sun.gba")
    other_save(c, "SNES", "Chrono Trigger (USA).sfc")
    write(os.path.join(c.games, "Saves", "megadrive", "Sonic the Hedgehog (USA, Europe).srm"), b"ours")
    c.env["PP_FAKE_GAME_SHOWN_MS"] = "50"
    c.env["FAKE_RA_UNTIL"] = os.path.join(c.tmp, "game-end")
    c.auto += ["over-game"]
    return (OPEN + "press A\nwait\npress A\nwaitlog save_look\nsnap list\npress B\n" + SW_OPEN + "press A\nwaitcount 2 save_look\nsnap recent\n"
            "press RIGHT\npress RIGHT\nwaitswitcher\npress A\ningame sleep 700\ningame down F\ningame down SELECT\ningame up SELECT\n"
            "ingame up F\ningame waitswitcher\ningame down RIGHT\ningame up RIGHT\ningame waitswitcher\ningame down A\ningame up A\n"
            "ingame sleep 300\ningame snap over-game\ningame down B\ningame up B\n"
            f"ingame waitlog quick_close\ningame run touch {c.env['FAKE_RA_UNTIL']}\nwaitlog menu_back\nquit\n")


@scene("save-copy-failed")
def _save_copy_failed(c):
    """The same for any other reason: a file where the system's folder in Saves should be."""
    few_systems(c)
    other_save(c, "GBA", "Game.gba")
    del c.env["PP_FETCH_FULL"]
    write(os.path.join(c.games, "Saves", "gba"), b"a file")
    return OPEN + "press A\nwait\npress A\nwaitlog save_look\nsnap list\nquit\n"


def save_copy_theme(settings, wait):
    def run(c):
        all_systems(c)
        c.settings(settings)
        other_save(c, "GBA", "Game.gba")
        return THEME_OPEN + "press A\nwait\n" + wait + "\npress A\nwaitlog save_look\nsnap list\nquit\n"
    return run


scene("save-copy-artbook")(save_copy_theme("theme=art-book-next\n", "waittheme"))
scene("save-copy-pixel")(save_copy_theme("theme=pixel\n", "waitshelf"))
scene("save-copy-cart")(save_copy_theme("theme=cart\ngame_list=shelf\n", "waitshelf"))
scene("save-copy-flip")(save_copy_theme("theme=cart\ngame_list=flip\n", "waitshelf"))


@scene("launch-no-core")
def _launch_no_core(c):
    few_systems(c)
    for core in ("gpsp", "mgba", "arq_gba"):
        os.remove(os.path.join(c.cores, core + "_libretro.so"))
    return OPEN + "press A\nwait\npress A\nsnap no-core\nquit\n"


@scene("retroarch")
def _retroarch(c):
    few_systems(c)
    c.auto += ["launching"]
    c.env["FAKE_RA_SLEEP"] = "1.4"  # RetroArch's menu up after the second: the Starting screen whole
    # Opening RetroArch and the reset both run in the key's handling: the script reads on once they are done. The
    # worker's writes after RetroArch (its log's copy, the flush, the sync) are waited for before the reset, which waits
    # at most 3 s for the worker: on a loaded host those writes can take longer.
    return (OPEN + c.settings_row("ra_menu") + "snap ra-row\npress A\nwaitworker\nsnap ra-back\n"
            "press DOWN\nsnap reset-row\npress A\nsnap reset-ask\npress B\nsnap reset-no\npress A\npress A\n"
            "snap reset-done\nquit\n")


@scene("power-over-screens")
def _power_over(c):
    c.power_ask = True
    files_card(c, wifi=True)
    return (OPEN + "press START\n" + HOLD_POWER + "snap settings\npress B\n" + c.to_row("wifi") + "press A\n" + c.ppwifi(1, gen=2) +
            HOLD_POWER + "snap wifi\npress B\npress B\n" + c.to_row("files", "network") + "press A\nwaitfiles\n" + HOLD_POWER + "snap files\n"
            "press B\npress Y\npress DOWN\npress DOWN\npress DOWN\npress DOWN\npress DOWN\npress A\n" + HOLD_POWER +
            "snap keyboard\npress B\nquit\n")


@scene("power-off")
def _power_off(c):
    c.power_ask = True
    few_systems(c)
    c.auto += ["poweroff"]
    return OPEN + HOLD_POWER + "press A\nsleep 3000\nquit\n"


@scene("restart")
def _restart(c):
    c.power_ask = True
    few_systems(c)
    c.auto += ["restart"]
    return OPEN + HOLD_POWER + "press X\nsleep 3000\nquit\n"


def tab_snaps(c):
    """Every tab's rows from Settings just opened, one frame each (<tab>-NN), the tab's last row down to its first
    again (<tab>-wrapped), then R1 to the next tab."""
    s = ""
    for name, rows in c.tabs():
        s += f"snap {name}-00\n" + "".join(f"press DOWN\nsnap {name}-{i:02d}\n" for i in range(1, len(rows)))
        s += f"press DOWN\nsnap {name}-wrapped\npress R1\n"
    return s


@scene("settings-rows")
def _settings_rows(c):
    few_systems(c)
    return OPEN + "press START\n" + tab_snaps(c) + "snap general-again\npress L1\nsnap apps-by-l1\npress B\nsnap closed\nquit\n"


@scene("settings-submenus")
def _settings_submenus(c):
    """General's submenus: the row, every row of the page, its last down to its first, L1 and R1 doing nothing there; B,
    then Start, back on the row in General."""
    few_systems(c)
    c.connected()
    s = OPEN + "press START\n"
    for page, rows in c.pages().items():
        s += c.to_row(page) + f"snap {page}-row\npress A\nsnap {page}-00\n"
        s += "".join(f"press DOWN\nsnap {page}-{i:02d}\n" for i in range(1, len(rows)))
        s += (f"press DOWN\npress L1\npress R1\nsnap {page}-wrapped\npress B\nsnap {page}-b\npress A\npress START\nsnap {page}-start\n"
              "press B\npress START\n")
    return s + "quit\n"


@scene("about")
def _about(c):
    few_systems(c)
    c.battery(64, "Charging", plugged=1)
    return (OPEN + c.handover() + c.settings_row("about") + "snap about-row\npress A\nsnap about\npress DOWN\npress A\nsnap about-keys\n"
            "press B\nsnap back\npress B\nsnap closed\nquit\n")


@scene("input-test")
def _input_test(c):
    """Settings > Input test (src/features/input_test.h): the row, the screen, buttons held (the shoulders, the d-pad, the face
    buttons, the bottom rows), the volume keys and F with a volume key only lighting, a short B only lighting, then B
    held: back to Settings on the row. On the R36S (r36s) both sticks, from PP_FAKE_STICKS: each at its centre, the
    left one moved to its top right corner in four reports and the right one to its bottom left, with L3 and R3 held;
    the trail frozen (PP_ITEST_FREEZE: a report's time is its number times 20 ms)."""
    few_systems(c)
    c.env["PP_ITEST_FREEZE"] = "1"
    sticks = ""
    if c.plat == "r36s":  # its joypad's range : -1800 to 1800 on both sticks
        c.env["PP_FAKE_STICKS"] = "-1800,1800,-1800,1800,-1800,1800,-1800,1800"
        sticks = ("stick L 450 -300\nstick L 900 -800\nstick L 1400 -1300\nstick L 1800 -1800\n"
                  "stick R -600 500\nstick R -1800 1800\ndown L3\ndown R3\nsnap sticks\nup L3\nup R3\n")
    return (OPEN + c.settings_row("input_test") + "snap row\npress A\nsnap open\n"
            "down L2\ndown R1\ndown UP\ndown RIGHT\ndown X\ndown B\nsnap held\nup L2\nup R1\nup UP\nup RIGHT\nup X\nup B\n"
            "down SELECT\ndown START\ndown VOLUP\nsnap bottom\nup SELECT\nup START\nup VOLUP\n"
            "down F\ndown VOLDOWN\nsnap f-volume\nup VOLDOWN\nup F\n" + sticks +
            "press B\nsnap b-short\ndown B\nsleep 1300\nsnap b-held\nup B\npress DOWN\nsnap after\nquit\n")


@scene("settings-values")
def _settings_values(c):
    few_systems(c)
    s = OPEN + "press START\n"  # Volume, the first row
    one = "press RIGHT\nsnap {0}-right\npress LEFT\npress LEFT\nsnap {0}-left\npress RIGHT\npress DOWN\n"
    general, pages = c.tabs()[0][1], c.pages()
    for row in general[:general.index("focus") + 1]:  # Volume to Single system mode, the submenus' rows with choices in place
        if row in pages:
            s += "press A\n" + "".join(one.format(kind) for kind in pages[row] if kind not in ("time_auto", "language")) + "press B\npress DOWN\n"
        else:
            s += one.format(row)
    # Appearance: Theme, Background, Accent colour, Font. Left twice on Theme reaches Cart: its look once its values are
    # read, and its artwork message (Right closes it and goes on).
    s += "press R1\n" + one.format("theme").replace("snap theme-left", "waittheme\nsnap theme-left") + "press DOWN\n" * 2 + one.format("font")
    s += "press DOWN\n"  # past Text size: Game picture
    for kind in ("game_picture", "game_video", "game_video_audio", "video_delay"):
        s += one.format(kind)
    return s + "quit\n"


@scene("settings-extremes")
def _settings_extremes(c):
    few_systems(c)
    c.settings("volume=0\nbrightness=10\nscreen_off_s=0\nsleep_after_s=900\nsleep_poweroff_s=28800\npower_button=off\n"
               "clock=12\ntime_zone=Pacific/Kiritimati\ngame_video=off\ngame_video_audio=on\ntheme=hangar-grid\n"
               "accent=amber\nresume_game=off\nbutton_sounds=off\n")
    general = c.tabs()[0][1]
    return (OPEN + "press START\nsnap top\n" + "press DOWN\n" * (len(general) - 1) + "snap lower\n" + "press R1\nsnap appearance\n"
            "press L1\npress DOWN\n" + c.to_row("time") + "press A\nsnap time\npress B\n" +
            "press DOWN\n" * (general.index("power") - general.index("time")) + "press A\nsnap power\nquit\n")


@scene("settings-locked")
def _settings_locked(c):
    """Rows that cannot act (src/core/settings.h pp_setting_locked): Screensaver delay at Off dims Screensaver sound (a
    dimmed Off, its hint what it needs), Right on it changes nothing, and a time on the delay brings its value back;
    Screen off delay at Never dims Sleep delay (a dimmed Never, no arrows, its hint what it needs, B Back alone);
    Power off delay is not dimmed; a time on Screen off delay brings Sleep delay's value back, with its own hint. Then
    Show preview video at Off dims Play preview audio (A on it opens and changes nothing), and at On it is back."""
    few_systems(c)
    c.settings("screen_off_s=0\nsleep_after_s=300\nsleep_poweroff_s=3600\nscreensaver_s=0\nscreensaver_sound=2\n")
    general = c.tabs()[0][1]
    return (OPEN + c.settings_row("screensaver_sound") + "snap sound-locked\npress RIGHT\npress UP\npress RIGHT\n"
            "snap sound-back\npress DOWN\nsnap sound-2\n" +
            "press UP\n" * (general.index("screensaver_sound") - general.index("power")) + "press A\npress DOWN\n"
            "snap sleep-locked\npress RIGHT\nsnap sleep-right\npress DOWN\n"
            "snap poweroff\npress UP\npress UP\npress LEFT\nsnap screen-off-5m\npress DOWN\nsnap sleep-back\n" +
            "press B\npress R1\n" + "press DOWN\n" * c.tabs()[1][1].index("game_video") + "press RIGHT\nsnap video-off\npress DOWN\npress A\n"
            "snap audio-locked\npress UP\npress RIGHT\nsnap video-on\npress DOWN\nsnap audio-back\nquit\n")


# The settings A opens as a list of their choices (src/core/settings.h pp_setting_choices), as tourlib Card.tabs names them.
LISTS = {"screensaver", "screen_off", "sleep_after", "auto_off", "power_button", "focus", "clock", "time_zone", "language",
         "background", "accent", "font", "text_size", "game_picture", "video_delay"}


@scene("settings-lists")
def _settings_lists(c):
    """A on each Settings row with named choices: all of them, on the one in force, and B back on the row; Time zone's a
    page on and at its last; then an accent colour and the other text size taken, each in force at once."""
    few_systems(c)
    s = OPEN + "press START\n"

    def lists(rows):
        out = ""
        for row in rows:
            if row in LISTS:
                out += f"press A\nsnap {row}\n"
                out += "press R1\nsnap time_zone-page\n" + "press R1\n" * 6 + "snap time_zone-last\n" if row == "time_zone" else ""
                out += "press DOWN\npress A\nsnap accent-taken\n" if row == "accent" else "press B\n"
            elif row in c.pages():
                out += "press A\n" + lists(c.pages()[row]) + "press B\n"
            out += "press DOWN\n"  # the last row's: round to the first
        return out
    for _, rows in c.tabs()[:2]:
        s += lists(rows) + "press R1\n"
    return s + "press L1\n" + "press DOWN\n" * rows.index("text_size") + "press A\npress DOWN\npress A\nsnap text_size-taken\nquit\n"


@scene("emulators")
def _emulators(c):
    """Settings > General > Emulators: the row, the page with every system that has a choice, a system's list, and the
    longest name on the page and in its list."""
    few_systems(c)
    c.env["PP_PSP_DIR"] = os.path.join(c.tmp, "psp")
    write(os.path.join(c.tmp, "psp", "PPSSPPSDL"), "")
    os.chmod(os.path.join(c.tmp, "psp", "PPSSPPSDL"), 0o755)
    return (OPEN + c.settings_row("emulators") + "snap row\npress A\nsnap page\npress A\nsnap gba\npress DOWN\npress A\nsnap gba-taken\n"
            "press DOWN\npress A\nsnap snes\npress B\npress DOWN\npress A\nsnap n64\npress B\npress DOWN\npress RIGHT\nsnap psp-right\n"
            "press A\nsnap psp\npress B\npress DOWN\npress DOWN\npress A\nsnap nds\npress B\npress B\nsnap closed\nquit\n")


@scene("settings-themes")
def _settings_themes(c):
    """A on Theme: the first start's pictures, on the theme in force; a community theme (Mint) on the next page, a name
    under an empty box; B back on the row, nothing changed; then Cart taken, its message closed."""
    few_systems(c)
    previews(c)
    shutil.copytree(os.path.join(THEMEC_SOURCES, "mint"), os.path.join(c.games, "PaperPlane", "themes", "mint"))
    c.env.update(PP_THEMEC=THEMEC, PP_THEME_STRINGS=os.path.join(c.tmp, "no-strings.txt"))
    c.settings("theme=hangar-list\n")
    return (OPEN + c.settings_row("theme") + "snap row\npress A\nsnap themes\npress LEFT\nsnap grid\npress R1\nsnap community\n"
            "press L1\nsnap first-page\npress B\nsnap closed\npress A\npress LEFT\npress LEFT\npress LEFT\npress LEFT\nsnap cart\n"
            "press A\nwaittheme\nsnap taken\npress A\nsnap cart-row\nquit\n")


@scene("settings-themes-names")
def _settings_themes_names(c):
    """A on Theme on an image without previews for the screen: the themes' names."""
    few_systems(c)
    c.env["PP_THEME_PREVIEWS"] = os.path.join(c.tmp, "none")
    return OPEN + c.settings_row("theme") + "press A\nsnap names\npress B\nsnap closed\nquit\n"


@scene("settings-no-controls")
def _settings_no_controls(c):
    """Show menu controls turned Off: no footer there, on Hangar's home screen, in its game list and in a list of choices;
    On again. (tests/layout_compare.py --controls: every other scene with Off.)"""
    few_systems(c)
    row = c.settings_row("menu_controls")
    return (OPEN + row + "snap row\npress RIGHT\nsnap off\npress B\nsnap home\npress A\nwait\nsnap games\npress B\n" +
            c.settings_row("clock") + "press A\nsnap list\npress B\npress B\npress B\n" + row + "press A\nsnap on\nquit\n")


@scene("hotkeys")
def _hotkeys(c):
    """Settings > Hotkeys (src/features/hotkeys.h): the tab, a capture cancelled, R1 for Save state (Fast forward
    (hold)'s: asked, swapped), the hotkey button refused for an action, a clear, then Reset to defaults asked and done."""
    few_systems(c)
    return (OPEN + c.settings_row("hk_save") + "snap row\npress A\nsnap capture\npress B\nsnap cancelled\n"
            "press A\npress R1\nsnap conflict\npress A\nsnap swapped\npress A\npress F\nsnap refused\n"
            "press X\nsnap cleared\n" + "press DOWN\n" * (len(HOTKEY_ROWS) - 1 - HOTKEY_ROWS.index("hk_save")) +
            "snap reset-row\npress A\nsnap reset-ask\npress A\nsnap reset-done\nquit\n")


@scene("hotkeys-other")
def _hotkeys_other(c):
    """Values the tab can't show (a stick, a number the device has not) and one retroarch-append.cfg sets: shown,
    and refused."""
    few_systems(c)
    write(os.path.join(c.games, "PaperPlane", "retroarch.cfg"),
          'input_state_slot_decrease_axis = "+3"\ninput_fps_toggle_btn = "40"\ninput_screenshot_btn = "nul"\n')
    write(os.path.join(c.games, "PaperPlane", "retroarch-append.cfg"), 'input_load_state_btn = "nul"\n')
    return (OPEN + c.settings_row("hk_slot_minus") + "snap other\n" + "press UP\nsnap locked-row\npress A\nsnap locked\nquit\n")


@scene("settings-wifi")
def _settings_wifi(c):
    few_systems(c)
    c.connected()
    return (OPEN + "snap list\npress START\n" + c.to_row("wifi") + "snap wifi-row\npress L1\npress L1\n" + c.to_row("time_auto") +
            "snap time-auto\npress RIGHT\nsnap time-auto-off\npress B\npress L1\n" + c.to_row("files", "network") + "snap files-row\n"
            "press DOWN\nsnap xfer-row\npress DOWN\nsnap ra-row\npress DOWN\nsnap reset-row\nquit\n")


def no_wifi_rows(c, large):
    """A device without Wi-Fi (the R36S build with PP_CAP_WIFI 0) on an image with Wi-Fi, time and file transfer, connected: the systems page and
    every row of Settings, in Normal or Large."""
    few_systems(c)
    c.connected()
    write(os.path.join(c.games, "PaperPlane", "settings.txt"), ("text_size=large\n" if large else "text_size=normal\n") +
          (f"language={tl.LANG}\n" if tl.LANG else ""))
    c.wifi_on = c.time_on = c.xfer_on = False  # the rows the device shows: none of Wi-Fi's
    return OPEN + "snap list\npress START\n" + tab_snaps(c) + "quit\n"


@scene("settings-no-wifi", only=("r36s",))
def _settings_no_wifi(c):
    return no_wifi_rows(c, False)


@scene("settings-no-wifi-large", only=("r36s",))
def _settings_no_wifi_large(c):
    return no_wifi_rows(c, True)


@scene("wifi-off")
def _wifi_off(c):
    few_systems(c)
    c.wifi(wifi="off")
    return (OPEN + "snap list\npress START\nsnap settings\n" + c.to_row("wifi") + "press A\nwaitlog wifi_screen open\nsnap screen\npress X\nsnap x-off\n"
            "press DOWN\nsnap down\npress A\n" + c.ppwifi(1) + "snap turning-on\nquit\n")


@scene("wifi-no-ppwifi")
def _wifi_no_ppwifi(c):
    few_systems(c)
    c.wifi(wifi="off")
    os.remove(os.path.join(c.env["PAPERPLANE_LIB"], "ppwifi"))
    return OPEN + "press START\n" + c.to_row("wifi") + "press A\nwaitlog wifi_screen open\npress A\nsnap cannot-start\nquit\n"


# The Wi-Fi screen's give-up on the host build (src/features/wifi_screen.c PP_WIFI_PEND_MS; 10 s on the device).
WIFI_PEND_MS = "1500"

# pend: what was asked (wifi_screen.c enum pend: 1 on, 2 off, 3 scan, 4 connect), as its gave_up line says.
for _name, _setup, _keys, _pend in (
        ("wifi-on-timeout", dict(wifi="off"), "press A\n", 1),
        ("wifi-off-timeout", dict(wifi="on", link="SCANNING", scan="done", scan_count="9", scan_results=SCAN),
         "waitlines 1 {done}\nwaitlog gen=2 wifi=\npress A\n", 2),
        ("wifi-scan-timeout", dict(wifi="on", link="SCANNING", scan="done", scan_count="9", scan_results=SCAN, env="none"),
         "press X\n", 3),
        ("wifi-connect-timeout", dict(wifi="on", link="SCANNING", scan="done", scan_count="9", scan_results=SCAN),
         "waitlines 1 {done}\nwaitlog gen=2 wifi=\npress DOWN\npress DOWN\npress A\n", 4)):
    def _make(setup, keys, pend):
        def fn(c):
            few_systems(c)
            st = dict(setup)
            scan_env = st.pop("env", None)
            c.wifi(**st)
            if scan_env:
                c.env["FAKE_SCAN"] = scan_env
            # What was asked never shows in ppwifi's files: the screen gives up (after WIFI_PEND_MS here).
            c.env["PP_WIFI_PEND_MS"] = WIFI_PEND_MS
            keys_now = keys.format(done=os.path.join(c.wrun, "done"))
            return (OPEN + "press START\n" + c.to_row("wifi") + "press A\nwaitlog wifi_screen open\n" + keys_now +
                    f"waitlog wifi_screen_host gave_up pend={pend} \nsnap gave-up\nquit\n")
        return fn
    scene(_name)(_make(_setup, _keys, _pend))


@scene("wifi-starting")
def _wifi_starting(c):
    few_systems(c)
    c.wifi(wifi="starting")
    return OPEN + "snap list\npress START\nsnap settings\n" + c.to_row("wifi") + "press A\nwaitlog wifi_screen open\nsnap screen\nquit\n"


@scene("wifi-stopping")
def _wifi_stopping(c):
    few_systems(c)
    c.wifi(wifi="stopping")
    return OPEN + "press START\nsnap settings\n" + c.to_row("wifi") + "press A\nwaitlog wifi_screen open\nsnap screen\nquit\n"


@scene("wifi-stuck")
def _wifi_stuck(c):
    few_systems(c)
    c.wifi(wifi="stuck")
    return (OPEN + "snap list\npress START\nsnap settings\n" + c.to_row("wifi") + "snap row\npress A\nwaitlog wifi_screen open\n"
            "snap screen\npress A\nsnap toggle\nquit\n")


@scene("wifi-scanning")
def _wifi_scanning(c):
    few_systems(c)
    c.wifi(wifi="on", link="SCANNING", scan="running")
    c.env["FAKE_SCAN"] = "none"
    return OPEN + "snap list\npress START\nsnap settings\n" + c.to_row("wifi") + "press A\nwaitlog wifi_screen open\nsnap screen\nquit\n"


@scene("wifi-none-found")
def _wifi_none(c):
    few_systems(c)
    c.wifi(wifi="on", link="SCANNING", scan="done", scan_results="")
    c.env["FAKE_SCAN_FILE"] = os.path.join(c.tmp, "empty-scan.txt")
    write(c.env["FAKE_SCAN_FILE"], "")
    return OPEN + "press START\n" + c.to_row("wifi") + "press A\n" + c.ppwifi(1, gen=2) + "snap screen\npress X\n" + c.ppwifi(2, gen=3) + "snap rescanned\nquit\n"


@scene("wifi-list")
def _wifi_list(c):
    few_systems(c)
    c.wifi(wifi="on", link="SCANNING", scan="done", scan_count="9", scan_results=SCAN)
    return (OPEN + "snap list\npress START\n" + c.to_row("wifi") + "press A\n" + c.ppwifi(1, gen=2) + "snap screen\npress DOWN\nsnap home\npress DOWN\nsnap cafe\n"
            "press R1\nsnap page\npress R1\nsnap end\npress UP\nsnap utf8\npress UP\nsnap wep\npress A\nsnap wep-note\n"
            "press UP\nsnap eap\npress A\nsnap eap-note\npress UP\nsnap wpa3\npress A\nsnap wpa3-note\n"
            "press L1\nsnap page-up\npress L1\nsnap top\npress UP\nsnap wrapped\n"
            "press DOWN\npress DOWN\nsnap home-again\npress Y\nsnap forget-ask\npress B\nsnap forget-no\npress Y\npress A\n" +
            c.ppwifi(2) + "snap forgetting\npress UP\npress A\n" + c.ppwifi(3) + "snap turning-off\nquit\n")


@scene("wifi-connected")
def _wifi_connected(c):
    few_systems(c)
    c.connected()
    return (OPEN + "snap list\npress START\nsnap settings\n" + c.to_row("wifi") + "press A\n" + c.ppwifi(1, gen=2) + "snap screen\npress DOWN\nsnap home\n"
            "press A\nsnap already\npress B\nsnap settings-after\npress B\npress A\nwait\nsnap games\nquit\n")


@scene("wifi-connected-long")
def _wifi_connected_long(c):
    few_systems(c)
    c.wifi(wifi="on", link="COMPLETED", ssid_hex=hx(LONG_SSID), ip="", connected="0", scan="done", scan_count="9",
           scan_results=SCAN, saved=["Home", LONG_SSID])
    return OPEN + "press START\nsnap settings\n" + c.to_row("wifi") + "press A\n" + c.ppwifi(1, gen=2) + "snap screen\nquit\n"


for _name, _outcome in (("wifi-connecting", "running"), ("wifi-associated", "associated"), ("wifi-joined", "ok"),
                        ("wifi-timeout", "failed:timeout"), ("wifi-no-address", "failed:no_address"),
                        ("wifi-not-found", "failed:not_found"), ("wifi-refused", "failed:refused"),
                        ("wifi-reason-off", "failed:wifi_off"), ("wifi-bad-password", "failed:bad_password"),
                        ("wifi-bad-ssid", "failed:bad_ssid"), ("wifi-cancelled", "failed:cancelled"),
                        ("wifi-other-failure", "failed:other")):
    def _make(outcome):
        def fn(c):
            few_systems(c)
            c.wifi(wifi="on", link="SCANNING", scan="done", scan_count="9", scan_results=SCAN)
            c.env["FAKE_CONNECT"] = outcome
            # Cafe Free: open, so A connects at once.
            return (OPEN + "press START\n" + c.to_row("wifi") + "press A\n" + c.ppwifi(1, gen=2) + "press DOWN\npress DOWN\npress A\n" + c.ppwifi(2, gen=3) +
                    "snap screen\nquit\n")
        return fn
    scene(_name)(_make(_outcome))


@scene("wifi-wrong-password")
def _wifi_wrong(c):
    few_systems(c)
    c.wifi(wifi="on", link="SCANNING", scan="done", scan_count="9", scan_results=SCAN)
    c.env["FAKE_CONNECT"] = "failed:wrong_password"
    # Home: saved, so A connects without asking; wrong password; A again asks for one.
    return (OPEN + "press START\n" + c.to_row("wifi") + "press A\n" + c.ppwifi(1, gen=2) + "press DOWN\npress A\n" + c.ppwifi(2, gen=3) + "snap screen\npress DOWN\npress UP\n"
            "press A\nsnap keyboard\nquit\n")


@scene("keyboard")
def _keyboard(c):
    few_systems(c)
    c.wifi(wifi="on", link="SCANNING", scan="done", scan_count="9", scan_results=SCAN)
    # Neighbour: PSK, not saved: the keyboard.
    return (OPEN + "press START\n" + c.to_row("wifi") + "press A\n" + c.ppwifi(1, gen=2) + "press DOWN\npress DOWN\npress DOWN\npress A\nsnap open\n"
            "press A\npress RIGHT\npress A\nsnap typed\npress X\nsnap shift\npress A\nsnap shift-typed\n"
            "press DOWN\npress DOWN\npress DOWN\npress DOWN\nsnap bottom-row\npress RIGHT\nsnap symbols-key\npress A\n"
            "snap symbols\npress UP\npress A\nsnap symbol-typed\npress L1\npress L1\nsnap cursor-moved\npress Y\n"
            "snap hidden\npress Y\npress START\nsnap too-short\npress B\nsnap deleted\n"
            "press RIGHT\npress RIGHT\npress RIGHT\nsnap right-keys\npress SELECT\nsnap cancelled\nquit\n")


@scene("keyboard-long")
def _keyboard_long(c):
    few_systems(c)
    c.wifi(wifi="on", link="SCANNING", scan="done", scan_count="9", scan_results=SCAN)
    # 63 characters, then one more: refused; the field scrolls.
    return (OPEN + "press START\n" + c.to_row("wifi") + "press A\n" + c.ppwifi(1, gen=2) + "press DOWN\npress DOWN\npress DOWN\npress A\n" + "press A\n" * 63 +
            "snap full\npress A\nsnap at-most\npress L1\npress L1\npress L1\nsnap scrolled\nquit\n")


@scene("update")
def _update(c):
    """Settings > Update (src/features/update_screen.h): the row, the screen while the check runs (nothing yet), then
    No update file; B back on the row."""
    few_systems(c)
    c.update()
    c.env["FAKE_UPDATE_CHECK_HOLD"] = "checking"
    return (OPEN + c.handover() + c.settings_row("update") + "snap row\npress A\nwaitlog update_cmd word=check\nsnap checking\n"
            "waitlog update_check result=\nsnap none\npress B\nwaitlog update_screen close\nsnap back\nquit\n")


def update_scene(c, check, keys=""):
    few_systems(c)
    c.update(check)
    return OPEN + c.handover() + c.settings_row("update") + "press A\nwaitlog update_check result=\n" + keys


@scene("update-found")
def _update_found(c):
    return update_scene(c, UPDATE_FOUND, "snap screen\nquit\n")


@scene("update-invalid")
def _update_invalid(c):
    return update_scene(c, "invalid", "snap screen\nquit\n")


@scene("update-device")
def _update_device(c):
    return update_scene(c, "device", "snap screen\nquit\n")


@scene("update-battery")
def _update_battery(c):
    """A on the file found, below 30 % and not on the charger: the battery line under it."""
    c.battery(29, "Discharging")
    return update_scene(c, UPDATE_FOUND, "press A\nwaitlog update_install refused\nsnap screen\nquit\n")


@scene("update-install")
def _update_install(c):
    """A on the file found: Installing... 60% while ppupdate runs, then Restarting... (main.c's last frame, restart)."""
    c.env["FAKE_UPDATE_HOLD"] = "installing"
    c.auto.append("restart")
    return update_scene(c, UPDATE_FOUND, "press A\nwaitlog update_progress_host percent=60\nsnap installing\n"
                        "waitlog restart reason=update\n")


@scene("update-failed")
def _update_failed(c):
    c.env["FAKE_UPDATE_RESULT"] = "error failed"
    return update_scene(c, UPDATE_FOUND, "press A\nwaitlog update_install result=\nsnap screen\nquit\n")


@scene("update-current")
def _update_current(c):
    """The check: a file for this device, none newer."""
    return update_scene(c, "current", "snap screen\nquit\n")


def online_scene(c, check="none", keys="", wifi=None, **env):
    """The Update screen on an image with Wi-Fi (connected unless wifi says otherwise) and curl: the check's answer,
    then keys."""
    few_systems(c)
    c.wifi(**(wifi or {"wifi": "on", "link": "COMPLETED", "ssid_hex": hx("Home"), "ip": "192.0.2.20/24", "connected": "1"}))
    c.update(check, curl=True)
    c.env.update(env)
    return OPEN + c.handover() + c.settings_row("update") + "press A\nwaitlog update_check result=\n" + keys


@scene("update-online")
def _update_online(c):
    """Check for updates on X (the footer), Checking... while ppupdate online runs (B Cancel), then Update available
    with Download; the file found with Install and X."""
    return online_scene(c, keys="snap none\npress X\nwaitlog update_cmd word=online\nsnap checking\n"
                        "waitlog update_online result=\nsnap available\nquit\n", FAKE_ONLINE=UPDATE_AVAILABLE,
                        FAKE_ONLINE_HOLD="checking")


@scene("update-online-found")
def _update_online_found(c):
    return online_scene(c, UPDATE_FOUND, "snap screen\nquit\n")


@scene("update-online-current")
def _update_online_current(c):
    return online_scene(c, keys="press X\nwaitlog update_online result=\nsnap screen\nquit\n")


@scene("update-online-connect")
def _update_online_connect(c):
    """ppupdate online could not reach the server: Failed to connect."""
    return online_scene(c, keys="press X\nwaitlog update_online result=\nsnap screen\nquit\n", FAKE_ONLINE="error connect")


@scene("update-wifi-off")
def _update_wifi_off(c):
    """X with Wi-Fi off: nothing runs."""
    return online_scene(c, keys="press X\nwaitlog update_online refused\nsnap screen\nquit\n", wifi={"wifi": "off"})


@scene("update-download")
def _update_download(c):
    """A on Update available: Downloading... 45% with the bar (B Cancel), then Not enough space on GAMES."""
    return online_scene(c, keys="press X\nwaitlog update_online result=\npress A\nwaitlog update_progress_host percent=45\n"
                        "snap downloading\nwaitlog update_download result=\nsnap nospace\nquit\n", FAKE_ONLINE=UPDATE_AVAILABLE,
                        FAKE_DL_HOLD="downloading", FAKE_DL_RESULT="error nospace")


@scene("update-beta")
def _update_beta(c):
    """Settings > Update channel at Beta, right above Update, on an image with Wi-Fi and curl; then the Update screen,
    its title "Update · Beta"."""
    few_systems(c)
    c.wifi(wifi="on", link="COMPLETED", ssid_hex=hx("Home"), ip="192.0.2.20/24", connected="1")
    c.update(curl=True)
    c.settings("update_channel=beta\n")
    return (OPEN + c.handover() + c.settings_row("update_channel") + "snap row\npress DOWN\npress A\n"
            "waitlog update_check result=\nsnap screen\nquit\n")


@scene("update-notice")
def _update_notice(c):
    """The start after an update (the kernel word pp_bc=trial, boot.sh's result file): Updated to VERSION in the footer
    until a key."""
    few_systems(c)
    c.update()
    c.env["pp_bc"] = "trial"
    write(os.path.join(c.run, "bootctl"), "result=ok action=good valid=1 copy=9 good=4 trial=0 tries=0 last=passed seq=5\nexit 0\n")
    # The notice is put up in the main loop's first pass, before the rk3326 build's hand-over at its end.
    return OPEN + "waitlog update_notice kind=\n" + c.handover() + "snap notice\npress DOWN\nsnap gone\nquit\n"


@scene("update-notice-fallback")
def _update_notice_fallback(c):
    """The start after a failed trial (pp_bc=fallback): Update not installed, in the warning colour."""
    few_systems(c)
    c.update()
    c.env["pp_bc"] = "fallback"
    write(os.path.join(c.run, "bootctl"), "result=ok action=failed valid=1 copy=8 good=2 trial=0 tries=0 last=failed seq=6\nexit 0\n")
    return OPEN + "waitlog update_notice kind=\n" + c.handover() + "snap notice\nquit\n"


@scene("about-version")
def _about_version(c):
    """About on an image with PaperPlane's release file: Version after Device."""
    few_systems(c)
    c.update()
    return OPEN + c.handover() + c.settings_row("about") + "press A\nsnap about\nquit\n"


@scene("xfer-no-wifi")
def _xfer_no_wifi(c):
    few_systems(c)
    c.wifi(wifi="off")
    return OPEN + c.settings_row("xfer") + "snap row\npress A\nwaitlog xfer_screen open\nsnap screen\nquit\n"


@scene("xfer-starting")
def _xfer_starting(c):
    few_systems(c)
    c.connected()
    c.env["FAKE_XFER"] = "none"
    return OPEN + c.settings_row("xfer") + "press A\n" + c.ppxfer(1) + "snap screen\nquit\n"


@scene("xfer-on")
def _xfer_on(c):
    few_systems(c)
    c.connected()
    c.env["FAKE_XFER_CLIENTS"] = "1"
    c.env["FAKE_XFER_STOP_S"] = "3"
    return OPEN + c.settings_row("xfer") + "press A\n" + c.ppxfer(1, on=True) + "snap screen\npress B\nwaitlog xfer_cmd word=stop\nsnap stopping\nquit\n"


def xfer_keep(c):
    """The summary the scene writes stays as it is; the password and the login token are there from
    the start (else the screen may read them before the stand-in has written them, and not again: a
    race)."""
    c.env["FAKE_XFER"] = "keep"
    write(os.path.join(c.xrun, "pass"), "k7m2p-x9q4t\n")
    write(os.path.join(c.xrun, "token"), "7m2pq9x4tk3hv8wd\n")


@scene("xfer-upload")
def _xfer_upload(c):
    few_systems(c)
    c.connected()
    xfer_keep(c)
    write(os.path.join(c.xrun, "summary"), "state=on\nurl=http://192.0.2.20/\nuser=paperplane\nclients=2\nuploading=1\n"
          f"upload_name_hex={hx('Pokemon Emerald (Europe).gba')}\nupload_done=6291456\nupload_total=16777216\nuploads=3\n")
    return OPEN + c.settings_row("xfer") + "press A\n" + c.ppxfer(1, on=True) + "snap screen\nquit\n"


@scene("xfer-upload-unknown-size")
def _xfer_upload2(c):
    few_systems(c)
    c.connected()
    xfer_keep(c)
    name = "A Very Long File Name That Is Being Uploaded Right Now Over Wi-Fi (Europe) (En,Fr,De).zip"
    write(os.path.join(c.xrun, "summary"), "state=on\nurl=http://192.0.2.200:8080/\nuser=paperplane\nclients=12\n"
          f"uploading=1\nupload_name_hex={hx(name)}\nupload_done=123456789\nupload_total=0\nuploads=0\n")
    return OPEN + c.settings_row("xfer") + "press A\n" + c.ppxfer(1, on=True) + "snap screen\nquit\n"


for _name, _err in (("xfer-card-not-ready", "error:no_games"), ("xfer-failed", "error:bind")):
    def _make(err):
        def fn(c):
            few_systems(c)
            c.connected()
            c.env["FAKE_XFER"] = err
            return OPEN + c.settings_row("xfer") + "press A\n" + c.ppxfer(1, failed=True) + "snap screen\nquit\n"
        return fn
    scene(_name)(_make(_err))


# ---- RomM's downloads (src/features/romm_screen.h) ----

@scene("romm")
def _romm(c):
    """Settings > Apps > RomM signed in: its row, the server, the systems, a system's games in every state a row has."""
    few_systems(c)
    c.connected()
    c.romm()
    return (OPEN + c.settings_row("romm") + "snap row\npress A\nwaitlog romm_screen open\nsnap main\npress DOWN\nsnap games-row\n"
            "press A\nwaitlog list=ok rows=2\nsnap systems\npress A\nwaitlog list=ok rows=5\nsnap games\n" +
            "press DOWN\n" * 4 + "snap long-name\npress X\nwaitlog page=4\nsnap search\nquit\n")


@scene("romm-signin")
def _romm_signin(c):
    """Signed out: the form with the server's address and the pairing code."""
    few_systems(c)
    c.connected()
    c.romm(signed_in=False)
    return (OPEN + c.settings_row("romm") + "press A\nwaitlog romm_screen open\nsnap form\npress A\nsnap keys\nquit\n")


@scene("romm-downloads")
def _romm_downloads(c):
    """The BIOS files, one queued and the run it starts, then Downloads: the count, the bar, the failed one; the Stop
    question."""
    few_systems(c)
    c.connected()
    c.romm()
    return (OPEN + c.settings_row("romm") + "press A\nwaitlog romm_screen open\npress DOWN\npress DOWN\npress A\n"
            f"waitlog list=ok rows=2\nsnap bios\npress DOWN\npress A\nwaitlines 1 {c.mrun}/done\nwaitlog run=1 reason= done=3\nsnap queued\n"
            "press B\npress DOWN\nsnap row\npress A\nwaitlog page=6\nsnap progress\npress X\nwaitlog ask=1\nsnap ask\nquit\n")


# ---- the scraper (src/features/scraper_screen.h) ----

SCR_LAST = {"state": "done", "done": "5678", "total": "5678", "found": "5500", "today": "1500", "max": "20000"}


@scene("scraper")
def _scraper(c):
    """Settings > Apps > Scraper signed in: its row, the Account row with the requests today, Video's hint, Region
    changed (its arrows), Start."""
    few_systems(c)
    c.connected()
    c.scraper(last=SCR_LAST)
    return (OPEN + c.settings_row("scraper") + "snap row\npress A\nwaitlog scraper_screen open\nsnap account\n" +
            "press DOWN\n" * 8 + "snap video\n" + "press DOWN\n" * 4 + "press RIGHT\nsnap region\npress DOWN\nsnap start\nquit\n")


@scene("scraper-signed-out")
def _scraper_signed_out(c):
    """X on Account signs out, back on Settings' row; then the Scraper is its sign-in form."""
    few_systems(c)
    c.connected()
    c.scraper()
    return (OPEN + c.settings_row("scraper") + "press A\nwaitlog scraper_screen open\npress X\nwaitlog scraper_screen close\nsnap out\n"
            "press A\nwaitlog page=2 sel=0 form=0 signed_in=0\nsnap form\nquit\n")


@scene("scraper-systems")
def _scraper_systems(c):
    """The Systems list: every system with games, one left out, then the count on the Scraper screen."""
    few_systems(c)
    c.connected()
    c.scraper()
    return (OPEN + c.settings_row("scraper") + "press A\nwaitlog scraper_screen open\npress DOWN\npress A\nwaitlog page=1\n"
            "snap all\npress DOWN\npress A\nsnap one-off\npress B\nsnap count\nquit\n")


@scene("scraper-region")
def _scraper_region(c):
    """A on Region: every region, on the one in force; Japan taken."""
    few_systems(c)
    c.connected()
    c.scraper()
    return (OPEN + c.settings_row("scraper") + "press A\nwaitlog scraper_screen open\n" + "press DOWN\n" * 12 + "press A\nsnap regions\n"
            "press DOWN\npress DOWN\npress DOWN\npress A\nsnap japan\nquit\n")


@scene("scraper-signin")
def _scraper_signin(c):
    """Sign in: the empty fields, the keyboard's two pages, Checking... while pp-scrape asks, the wrong password with what
    was typed kept."""
    few_systems(c)
    c.connected()
    c.scraper(signed_in=False)
    c.env.update(FAKE_SCR_HOLD="1", FAKE_SCR_SIGNIN="wrong")
    return (OPEN + c.settings_row("scraper") + "press A\nwaitlog scraper_screen open\nsnap empty\npress A\nsnap user\n"
            "press A\npress START\npress A\npress A\nsnap password\npress START\nsnap filled\npress A\nwaitlog form=3\nsnap checking\nrun touch " + os.path.join(c.srun, "go") +
            "\nwaitlog msg=Wrong username or password\nsnap wrong\nquit\n")


def scraper_ended(state):
    """Until the run's process has ended and the page shows its last state, whichever the menu sees first."""
    return f"waitlog scraper end {state}\nwaitcount 1 job=0 {state}\n"


@scene("scraper-progress")
def _scraper_progress(c):
    """A run: its system, count and bar, the game under way, the counts; the Stop question; then its end, Done."""
    few_systems(c)
    c.connected()
    c.scraper(state={"system": "SUPA"})
    return (OPEN + c.settings_row("scraper") + "press A\nwaitlog scraper_screen open\npress UP\npress A\n"
            f"waitlines 1 {c.srun}/done\nwaitlog run=2 reason= done=1234\nsnap running\npress X\nwaitlog ask=1\nsnap ask\n"
            "press B\nrun touch " + os.path.join(c.srun, "end") + "\n" + scraper_ended("run=4") + "snap done\nquit\n")


for _name, _reason in (("scraper-waiting", "down"), ("scraper-busy", "busy"), ("scraper-wifi", "wifi")):
    def _make(reason):
        def fn(c):
            few_systems(c)
            c.connected()
            c.scraper(state={"state": "waiting", "reason": reason})
            return (OPEN + c.settings_row("scraper") + "press A\nwaitlog scraper_screen open\npress UP\npress A\n"
                    f"waitlines 1 {c.srun}/done\nwaitlog reason={reason}\nsnap screen\nquit\n")
        return fn
    scene(_name)(_make(_reason))


@scene("scraper-long-name")
def _scraper_long_name(c):
    """The longest name a file can have, cut, while the run waits: Latin, then with wide characters."""
    few_systems(c)
    c.connected()
    c.scraper(state={"state": "waiting", "reason": "noconn", "name": "The Quite Long Name of a Game, " * 8})
    wide = os.path.join(c.tmp, "wide")
    write(wide + ".state", "state=waiting\nreason=down\nsystem=PS\nname=" + "勇者のくせに é? " * 11 +
          "\ndone=99999\ntotal=99999\nfound=99999\nnotfound=99999\nfailed=99999\n")
    script_file(wide, f"#!/bin/sh\nmv {wide}.state {c.srun}/state\n")
    return (OPEN + c.settings_row("scraper") + "press A\nwaitlog scraper_screen open\npress UP\npress A\n"
            f"waitlines 1 {c.srun}/done\nwaitlog reason=noconn\nsnap latin\nrun {wide}\n"
            "waitlog reason=down\nsnap wide\nquit\n")


@scene("scraper-error")
def _scraper_error(c):
    """A run that stopped for good (the account's password changed since): why, and B Back."""
    few_systems(c)
    c.connected()
    c.scraper(state={"state": "failed", "reason": "login", "name": "", "done": "12", "found": "10"})
    c.env["FAKE_SCR_EXIT"] = "1"
    return (OPEN + c.settings_row("scraper") + "press A\nwaitlog scraper_screen open\npress UP\npress A\n"
            f"waitlines 1 {c.srun}/done\n" + scraper_ended("run=6 reason=login") + "snap screen\nquit\n")


@scene("scraper-stopped")
def _scraper_stopped(c):
    """A run that stopped in the background: why, until the first key, and Resume."""
    few_systems(c)
    c.connected()
    c.scraper(job=True, last=dict(SCR_LAST, state="failed", reason="daily", done="1234"))
    return (OPEN + c.settings_row("scraper") + "press A\nwaitlog msg=Daily limit reached\nsnap why\npress UP\nsnap resume\nquit\n")


@scene("scraper-resume")
def _scraper_resume(c):
    """A run cut off before (a power-off): Start says Resume."""
    few_systems(c)
    c.connected()
    c.scraper(job=True)
    return OPEN + c.settings_row("scraper") + "press A\nwaitlog job=1\npress UP\nsnap resume\nquit\n"


@scene("scraper-background")
def _scraper_background(c):
    """A run left going: its icon and count in the title bar, on the systems page and in Settings; then the notice at its
    end."""
    few_systems(c)
    c.connected()
    c.scraper()
    return (OPEN + c.settings_row("scraper") + "press A\nwaitlog scraper_screen open\npress UP\npress A\n"
            f"waitlines 1 {c.srun}/done\nwaitlog run=2\npress B\nwaitlog scraper_screen close\nsnap settings\npress B\nwait\n"
            "snap home\nrun touch " + os.path.join(c.srun, "end") + "\nwaitlog scraper notice done\nsnap notice\nquit\n")


# ---- RetroAchievements (src/features/cheevos_screen.h) ----

@scene("cheevos-login")
def _cheevos_login(c):
    """Signed out: the row, the empty fields, the keyboard's two pages, Checking..., the wrong password."""
    few_systems(c)
    c.connected()
    c.cheevos()
    return (OPEN + c.settings_row("retroachievements") + "snap row\npress A\nwaitlog cheevos_screen open\nsnap empty\n"
            "press A\nsnap user\npress A\npress START\npress A\npress A\nsnap password\npress START\nsnap filled\n"
            "press A\nsnap checking\nrun touch " + os.path.join(c.rrun, "go") +
            "\nwaitlog msg=Wrong username or password\nsnap wrong\nquit\n")


@scene("cheevos")
def _cheevos(c):
    """Signed in: each switch, Hardcore mode's question, Sign out."""
    few_systems(c)
    c.connected()
    c.cheevos("offline")
    return (OPEN + c.settings_row("retroachievements") + "press A\nwaitlog cheevos_screen open\nsnap on\npress DOWN\n"
            "press DOWN\npress RIGHT\nsnap ask\npress A\nsnap hardcore\npress DOWN\nsnap logout\nquit\n")


@scene("cheevos-offline")
def _cheevos_offline(c):
    """Signed in with Hardcore mode: Offline achievements' question."""
    few_systems(c)
    c.connected()
    c.cheevos("hardcore")
    return (OPEN + c.settings_row("retroachievements") + "press A\nwaitlog cheevos_screen open\npress DOWN\n"
            "press RIGHT\nsnap ask\nquit\n")


# ---- Tailscale and Syncthing ----

NET_LOGIN = "https://login.tailscale.com/a/1a2b3c4d5e6f"
NET_MAC = "MACBOOK-AAAAAAA-BBBBBBB-CCCCCCC-DDDDDDD-EEEEEEE-FFFFFFF-GGGGGGG"
NET_ME = "ABCDEFG-HIJKLMN-OPQRSTU-VWXYZ23-4567ABC-DEFGHIJ-KLMNOPQ-RSTUVWX"


def net_screen(status="uptodate", folders=(), offers=(), devices=(), asking=()):
    """ppsync's screen file (PaperPlane's system/lib/paperplane/ppsync cmd_screen) of the stand-in Syncthing (pid 4243),
    the web page's password still the default."""
    lines = ["pid=4243", f"me={NET_ME}", "name=paperplane-rg-sp", "user=paperplane", "default_password=1", f"status={status}"]
    for kind, items in (("folder", folders), ("offer", offers), ("device", devices), ("asking", asking)):
        lines += [kind + "\t" + "\t".join(i) for i in items]
    return "\n".join(lines) + "\n"


NET_FOLDERS = [("paperplane-saves", "1", "Saves", "Saves"), ("roms", "0", "Roms (all of them, from the computer)", "Roms")]
NET_OFFERS = [("gba", NET_MAC, "Roms-GBA", "MacBook"), ("shots", NET_MAC, "A Very Long Folder Name Offered By The Computer", "MacBook")]
NET_DEVICES = [(NET_MAC, "1", "MacBook"), ("RG34XXA-AAAAAAA-BBBBBBB-CCCCCCC-DDDDDDD-EEEEEEE-FFFFFFF-GGGGGGG", "0", "RG34XX")]
NET_ASKING = [("PIXEL88-AAAAAAA-BBBBBBB-CCCCCCC-DDDDDDD-EEEEEEE-FFFFFFF-GGGGGGG", "Pixel 8")]


def net_shows(page, line, rows):
    """Until the screen has read what the scene wrote (netapps_screen.c's host line: its page, status and rows)."""
    return f"waitlog netapp_screen_host page={page} on=1 pend=-1 line={line} rows={rows}\n"


# The stand-in ppbt's devices (bt.h): a connected pad, a paired pad, an LE advert with no class, a phone (not listed).
BT_DEVICES = (("d1", "pad", True, True, "Pro Controller"), ("d4", "pad", True, False, "Busy Pad"),
              ("d3", "unknown", False, False, "IINE GAMEPAD"), ("d2", "other", False, False, "Neighbour Phone"))


def bt_row(c, **summary):
    few_systems(c)
    c.connected()
    c.bluetooth(**summary)
    return OPEN + c.settings_row("bt") + "snap row\nquit\n"


@scene("bluetooth-row-off", only=("h700",))
def _bluetooth_row_off(c):
    """Settings > Network's Bluetooth row, Bluetooth off."""
    return bt_row(c)


@scene("bluetooth-row-starting", only=("h700",))
def _bluetooth_row_starting(c):
    return bt_row(c, bt="starting")


@scene("bluetooth-row-on", only=("h700",))
def _bluetooth_row_on(c):
    return bt_row(c, bt="on")


@scene("bluetooth-row-stuck", only=("h700",))
def _bluetooth_row_stuck(c):
    """Off until a restart (ppbt's bt=stuck)."""
    return bt_row(c, bt="stuck")


@scene("bluetooth-row-connected", only=("h700",))
def _bluetooth_row_connected(c):
    """Two controllers connected: the first's name and +1."""
    return bt_row(c, bt="on", devices=BT_DEVICES[:1], input="2", connected_name_hex=hx("Pro Controller"))


@scene("bluetooth", only=("h700",))
def _bluetooth(c):
    """The Bluetooth screen, on and scanning: the switch, the connected pad, the paired one, the advert; Y on the
    paired pad: Forget's question."""
    few_systems(c)
    c.connected()
    c.bluetooth(bt="on", scan="running", devices=BT_DEVICES, input="1", connected_name_hex=hx("Pro Controller"))
    return (OPEN + c.settings_row("bt") + "press A\nsnap list\npress DOWN\npress DOWN\npress Y\nsnap forget\npress B\n"
            "quit\n")


# Headphones (kind=audio): connected (their stream), and a speaker found by the scan, not paired.
BT_AUDIO_DEVICES = (("d1", "pad", True, True, "Pro Controller"), ("d5", "audio", True, True, "Jabra Elite"),
                    ("d6", "audio", False, False, "Soundcore Speaker"), ("d3", "unknown", False, False, "IINE GAMEPAD"))


@scene("bluetooth-audio", only=("h700",))
def _bluetooth_audio(c):
    """The Bluetooth screen with audio devices: after the controllers, connected headphones and a speaker not paired,
    then the advert; the Settings row with the pad and the headphones ("Pro Controller +1")."""
    few_systems(c)
    c.connected()
    c.bluetooth(bt="on", scan="done", devices=BT_AUDIO_DEVICES, input="1", audio="1", audio_card="2",
                connected_name_hex=hx("Pro Controller"))
    return OPEN + c.settings_row("bt") + "snap row\npress A\nsnap list\npress DOWN\npress DOWN\nsnap headphones\nquit\n"


@scene("bluetooth-row-headphones", only=("h700",))
def _bluetooth_row_headphones(c):
    """Headphones connected alone: their name."""
    return bt_row(c, bt="on", devices=BT_AUDIO_DEVICES[1:2], audio="1", audio_card="2", connected_name_hex=hx("Jabra Elite"))


@scene("bluetooth-empty", only=("h700",))
def _bluetooth_empty(c):
    """The Bluetooth screen on, the scan done, nothing found: the empty list's line."""
    few_systems(c)
    c.connected()
    c.bluetooth(bt="on", scan="done")
    return OPEN + c.settings_row("bt") + "press A\nsnap empty\nquit\n"


@scene("bluetooth-off", only=("h700",))
def _bluetooth_off(c):
    """The Bluetooth screen with Bluetooth off."""
    few_systems(c)
    c.connected()
    c.bluetooth()
    return OPEN + c.settings_row("bt") + "press A\nsnap off\nquit\n"


@scene("netapps-rows")
def _netapps_rows(c):
    """Settings > Network with both: Tailscale signed in (its name and address in the hint), Syncthing syncing; then
    Tailscale waiting for a sign-in."""
    few_systems(c)
    c.connected()
    c.netapps(ts={"backend": "Running", "name": "paperplane-rg-sp", "address": "100.101.102.103"},
              sync=net_screen("syncing", devices=NET_DEVICES))
    return (OPEN + "press START\n" + c.to_row("tailscale") + "waitlog netapp_rows_host tailscale=On syncthing=Syncing... hint=1\n"
            "snap tailscale\npress DOWN\nsnap syncthing\nquit\n")


@scene("netapps-rows-ssh")
def _netapps_rows_ssh(c):
    """Settings > Network with SSH on and Tailscale connected: the hint is the SSH login at the tailnet address, or the
    address alone where that does not fit."""
    few_systems(c)
    c.connected()
    c.netapps(ts={"backend": "Running", "name": "paperplane-rg-sp", "address": "100.101.102.103"}, ssh=True)
    return OPEN + "press START\n" + c.to_row("tailscale") + "waitlog tailscale_hint_host form=ssh\nsnap tailscale\nquit\n"


@scene("tailscale-sign-in")
def _tailscale_sign_in(c):
    few_systems(c)
    c.connected()
    c.netapps(ts={"backend": "NeedsLogin", "name": "paperplane-rg-sp", "url": NET_LOGIN})
    return (OPEN + "press START\n" + c.to_row("tailscale") + "waitlog netapp_rows_host tailscale=Sign in\nsnap row\npress A\n" +
            net_shows(0, "Not signed in", 1) + "snap screen\nquit\n")


@scene("tailscale-connected")
def _tailscale_connected(c):
    few_systems(c)
    c.connected()
    c.netapps(ts={"backend": "Running", "name": "paperplane-rg-sp", "address": "100.101.102.103"})
    return (OPEN + "press START\n" + c.to_row("tailscale") + "press A\n" + net_shows(0, "Connected", 1) + "snap screen\npress X\n"
            "snap sign-out\nquit\n")


@scene("tailscale-states")
def _tailscale_states(c):
    """Off, then on with Wi-Fi off (a stand-in ppts that changes nothing: the switch shows what was asked)."""
    few_systems(c)
    c.wifi(wifi="on", link="SCANNING")
    c.netapps()
    return (OPEN + "press START\n" + c.to_row("tailscale") + "snap row\npress A\nwaitlog netapp_screen open\nsnap off\npress RIGHT\n"
            "waitlog line=Wi-Fi not connected\nsnap no-wifi\nquit\n")


@scene("tailscale-waiting")
def _tailscale_waiting(c):
    few_systems(c)
    c.connected()
    c.netapps(ts={"backend": "NeedsMachineAuth", "name": "paperplane-rg-sp"})
    return OPEN + "press START\n" + c.to_row("tailscale") + "press A\n" + net_shows(0, "Waiting for approval", 1) + "snap screen\nquit\n"


@scene("syncthing")
def _syncthing(c):
    """The Syncthing screen, then Folders (the usual ones, a folder of the computer's, offers), Accept's question."""
    few_systems(c)
    c.connected()
    c.netapps(sync=net_screen(folders=NET_FOLDERS, offers=NET_OFFERS, devices=NET_DEVICES, asking=NET_ASKING))
    return (OPEN + "press START\n" + c.to_row("syncthing") + "press A\n" + net_shows(1, "Up to date", 5) + "snap main\npress DOWN\n"
            "snap sync-now\npress DOWN\npress A\n" + net_shows(2, "Up to date", 6) + "snap folders\npress UP\nsnap offer\npress A\n"
            "snap accept\npress B\npress B\npress DOWN\npress A\n" + net_shows(3, "Up to date", 3) + "snap devices\npress UP\n"
            "snap asking\npress A\nsnap pair\npress B\npress DOWN\npress Y\nsnap forget\npress B\npress X\n" +
            net_shows(4, "Up to date", 1) + "snap device-id\npress B\npress B\npress DOWN\npress A\n" + net_shows(5, "Up to date", 1) +
            "snap web\nquit\n")


@scene("syncthing-states")
def _syncthing_states(c):
    """Off; no devices with Devices' empty list."""
    few_systems(c)
    c.connected()
    c.netapps(sync=net_screen("nodevices"))
    write(os.path.join(c.games, "PaperPlane", "sync", "enabled"), "0\n")
    return (OPEN + "press START\n" + c.to_row("syncthing") + "snap row\npress A\nwaitlog netapp_screen open\nsnap off\nquit\n")


@scene("syncthing-no-devices")
def _syncthing_no_devices(c):
    few_systems(c)
    c.connected()
    c.netapps(sync=net_screen("nodevices"))
    return (OPEN + "press START\n" + c.to_row("syncthing") + "press A\n" + net_shows(1, "No devices", 5) + "snap main\npress DOWN\n"
            "press DOWN\npress DOWN\npress A\n" + net_shows(3, "No devices", 0) + "snap devices\nquit\n")


# ---- Files ----

def files_card(c, wifi=False):
    few_systems(c)
    c.games_in("GBA", "Zelda.gba", data=b"z" * 3000)
    os.makedirs(os.path.join(c.games, "Inbox"), exist_ok=True)
    if wifi:
        c.connected()


def files_open(c):
    return OPEN + c.settings_row("files") + "press A\nwaitfiles\n"


TO_INBOX = "press DOWN\npress A\nwaitfiles\n"        # from the top, Bios selected
INBOX_TO_GBA = ("press B\nwaitfiles\npress DOWN\npress DOWN\npress A\nwaitfiles\n"  # the top, Inbox; Roms
                "press DOWN\npress DOWN\npress A\nwaitfiles\n")                       # 32X, GB, GBA
BIG = 4500000


def inbox(c, rel, data=b""):
    write(os.path.join(c.games, "Inbox", rel), data)


@scene("files-browse")
def _files_browse(c):
    files_card(c)
    inbox(c, "Metroid Fusion (USA).gba", b"m" * 1536)
    inbox(c, "Docs/readme.txt", b"r")
    inbox(c, "Tiny.txt", b"t" * 5)
    with open(os.path.join(c.games, "Inbox", "Huge.iso"), "wb") as fh:
        fh.truncate(99 * 1024 * 1024 + 900 * 1024)  # sparse: "99.9 MB"
    inbox(c, "A Rather Long File Name For The Files Screen To Cut Short (USA, Europe) (Rev 1).gba", b"x" * 2048)
    os.symlink("Tiny.txt", os.path.join(c.games, "Inbox", "Link to Tiny"))
    write(os.path.join(c.games, "PaperPlane", "readme.txt"), "PaperPlane\n")
    # GAMES: Bios, Inbox, PaperPlane, Roms, Saves, States. Inbox: Docs/, A Rather Long..., Huge.iso,
    # Link to Tiny, Metroid Fusion (USA).gba, Tiny.txt.
    return (OPEN + c.settings_row("files") + "snap row\npress A\nwaitfiles\nsnap root\n" + TO_INBOX + "snap inbox\n"
            "press DOWN\nsnap long-name\npress DOWN\nsnap sparse\npress DOWN\nsnap link\npress Y\npress DOWN\npress DOWN\n"
            "press DOWN\npress DOWN\npress A\nwaitfiles\nsnap link-info\npress B\npress B\nwaitfiles\n"
            "snap root-back\npress DOWN\npress A\nwaitfiles\nsnap paperplane\npress B\nwaitfiles\n"
            "press DOWN\npress A\nwaitfiles\nsnap roms\npress R1\nsnap roms-page\npress R1\nsnap roms-end\n"
            "press L1\npress L1\npress DOWN\npress DOWN\npress A\nwaitfiles\nsnap gba\npress B\nwaitfiles\npress B\n"
            "waitfiles\npress DOWN\npress A\nwaitfiles\nsnap saves-empty\npress B\nwaitfiles\npress B\nsnap settings\n"
            "press B\nsnap systems\nquit\n")


@scene("files-wifi-row")
def _files_wifi_row(c):
    files_card(c, wifi=True)
    return OPEN + c.settings_row("files") + "snap row\npress A\nwaitfiles\nsnap root\nquit\n"


@scene("files-deep")
def _files_deep(c):
    files_card(c)
    rel = "/".join(["A Folder With A Long Name %d" % i for i in range(1, 6)])
    inbox(c, rel + "/game.gba", b"g")
    walk = "press A\nwaitfiles\n" * 6
    return files_open(c) + TO_INBOX + walk + "snap deep-path\npress UP\npress Y\npress DOWN\npress DOWN\npress DOWN\n" \
        "press DOWN\npress A\nwaitfiles\nsnap deep-info\nquit\n"


@scene("files-unreadable")
def _files_unreadable(c):
    files_card(c)
    inbox(c, "Locked/x.gba", b"x")
    c.unreadable = os.path.join(c.games, "Inbox", "Locked")
    return (files_open(c) + TO_INBOX + "press Y\n" + "press DOWN\n" * 4 + "press A\nwaitfiles\nsnap info\npress B\n"
            "press A\nwaitfiles\nsnap cannot-open\nquit\n")


@scene("files-actions")
def _files_actions(c):
    files_card(c)
    inbox(c, "a.gba", b"a" * 100)
    s = files_open(c) + TO_INBOX + "press DOWN\npress Y\nsnap a0\n"
    for i in range(1, 9):
        s += f"press DOWN\nsnap a{i}\n"
    s += "press B\npress B\nwaitfiles\npress DOWN\npress DOWN\npress Y\nsnap roms-actions\npress DOWN\npress DOWN\n" \
         "press DOWN\npress A\nsnap protected\npress UP\npress UP\npress UP\npress UP\npress Y\nsnap pp-actions\n" \
         "press B\nquit\n"
    return s


@scene("files-folder-ops")
def _files_folder_ops(c):
    files_card(c)
    script = (files_open(c) + TO_INBOX +
              "press Y\n" + "press DOWN\n" * 5 + "press A\nsnap kb\n"
              "press A\npress START\nwaitfiles\nsnap made\n"
              "press Y\npress DOWN\npress DOWN\npress A\nsnap kb-rename\n"
              "press B\npress X\npress A\npress START\nwaitfiles\nsnap renamed\n"
              "press Y\npress DOWN\npress DOWN\npress A\n"
              "press DOWN\npress LEFT\npress LEFT\npress A\npress START\nsnap bad\npress SELECT\n"
              "press Y\n" + "press DOWN\n" * 5 + "press A\npress A\npress START\nwaitfiles\n"
              "snap clash\npress Y\n" + "press DOWN\n" * 5 + "press A\npress START\nsnap empty-name\nquit\n")
    return script


@scene("files-rename-cursor")
def _files_rename_cursor(c):
    files_card(c)
    inbox(c, "Café ☕.gba", b"c")
    inbox(c, "x" * 251 + ".gba", b"x")  # 255 bytes: the most a name holds
    inbox(c, "Zelda - A Very Long Name To Make The Field Of The Keyboard Scroll Along (USA, Europe) (Rev 1).gba", b"z")
    rename = "press Y\npress DOWN\npress DOWN\npress A\n"
    # Inbox: Café ☕.gba, xxx...x.gba, Zelda - A Very Long Name...
    return (files_open(c) + TO_INBOX + rename + "snap utf8-end\n" + "press L1\n" * 4 + "snap utf8-moved\n"
            "press SELECT\npress DOWN\n" + rename + "snap at-most\npress A\nsnap name-too-long\npress SELECT\n"
            "press DOWN\n" + rename + "snap long-end\n" + "press L1\n" * 40 + "snap long-moved\n" +
            "press L1\n" * 60 + "snap long-start\npress X\nsnap shift-layer\nquit\n")


# Files' slowed copies (PP_FAKE_COPY_DELAY_US): 2 s after each 1 MiB, so a snap of the progress falls within that pause.
COPY_DELAY_US = "2000000"


@scene("files-copy")
def _files_copy(c):
    files_card(c)
    inbox(c, "Metroid.gba", bytes(range(256)) * (BIG // 256))
    # The snap at the middle of the pause after the first 1 MiB (no line marks that chunk's end): 1 s of margin on
    # each side.
    c.env["PP_FAKE_COPY_DELAY_US"] = COPY_DELAY_US
    return (files_open(c) + TO_INBOX + "press Y\npress A\nsnap chosen\npress Y\nsnap paste-actions\npress B\n" +
            INBOX_TO_GBA + "snap paste-here\npress START\nsleep 1000\nsnap copying\npress B\nsnap cancelling\n"
            "waitfiles\nsnap cancelled\nquit\n")


@scene("files-copied")
def _files_copied(c):
    files_card(c)
    inbox(c, "Metroid.gba", b"m" * 2000)
    inbox(c, "Small.gba", b"s" * 5000)
    with open(os.path.join(c.games, "Inbox", "Big.iso"), "wb") as fh:
        fh.truncate(4 * 1024 ** 3 + 1)
    return (files_open(c) + TO_INBOX + "press DOWN\npress Y\npress A\n" + INBOX_TO_GBA + "press START\nwaitfiles\n"
            "snap copied\npress B\nwaitfiles\npress B\nwaitfiles\npress DOWN\npress A\nwaitfiles\npress Y\npress A\n"
            "press START\nwaitfiles\nsnap too-big\npress DOWN\npress DOWN\npress Y\npress DOWN\npress DOWN\npress DOWN\n"
            "press A\npress START\nwaitfiles\nsnap copied-as\npress Y\npress DOWN\npress DOWN\npress DOWN\npress DOWN\n"
            "press DOWN\npress DOWN\npress DOWN\npress DOWN\npress A\nsnap selection-cleared\nquit\n")


@scene("files-no-space")
def _files_no_space(c):
    files_card(c)
    inbox(c, "Small.gba", b"s" * 5000)
    c.env["PP_FAKE_FREE_BYTES"] = "1000"
    return files_open(c) + TO_INBOX + "press Y\npress A\npress START\nwaitfiles\nsnap no-space\nquit\n"


@scene("files-move-delete")
def _files_move_delete(c):
    files_card(c)
    inbox(c, "Old.gba", b"o" * 10)
    for rel in ("Dir/x.gba", "Dir/sub/y.gba"):
        inbox(c, rel, b"x")
    return (files_open(c) + TO_INBOX + "press DOWN\npress Y\npress DOWN\npress A\nsnap move-chosen\n" + INBOX_TO_GBA +
            "press START\nwaitfiles\nsnap moved\n"
            "press Y\npress DOWN\npress DOWN\npress DOWN\npress A\nsnap ask\npress B\nsnap no\n"
            "press Y\npress DOWN\npress DOWN\npress DOWN\npress A\npress A\nwaitfiles\nsnap deleted\n"
            "press B\nwaitfiles\npress B\nwaitfiles\npress UP\npress UP\npress A\nwaitfiles\n"
            "press Y\npress DOWN\npress DOWN\npress DOWN\npress A\nsnap ask-dir\npress A\nwaitfiles\nsnap dir-gone\n"
            "press B\nwaitfiles\npress B\nsnap settings\npress B\nsnap systems\nquit\n")


@scene("files-protected")
def _files_protected(c):
    files_card(c)
    inbox(c, "x.gba", b"x")
    return (files_open(c) + "press DOWN\npress DOWN\npress DOWN\npress Y\npress DOWN\npress DOWN\npress DOWN\npress A\n"
            "snap refused\npress UP\npress UP\npress A\nwaitfiles\nsnap paperplane\npress Y\n" + "press DOWN\n" * 5 +
            "press A\nsnap pp-refused\npress B\nwaitfiles\npress UP\npress A\nwaitfiles\npress Y\npress A\npress B\n"
            "waitfiles\npress DOWN\npress A\nwaitfiles\npress START\nwaitfiles\nsnap pp-paste\nquit\n")


@scene("files-marks")
def _files_marks(c):
    files_card(c)
    for name, size in (("a.gba", 100), ("b.gba", 200), ("c.gba", 300), ("Dir/x.gba", 10)):
        inbox(c, name, b"i" * size)
    c.games_in("GBA", "b.gba", data=b"g" * 5)
    return (files_open(c) + TO_INBOX + "press SELECT\npress DOWN\npress SELECT\npress DOWN\npress SELECT\n"
            "snap marked\npress Y\nsnap marked-actions\npress A\nsnap chosen\n" + INBOX_TO_GBA +
            "press Y\nsnap paste-actions\npress B\npress SELECT\nsnap marked-with-clip\npress SELECT\npress START\n"
            "waitfiles\nsnap copied\nquit\n")


@scene("files-select-all")
def _files_select_all(c):
    files_card(c)
    for name in ("a.gba", "b.gba", "c.gba"):
        inbox(c, name, b"i" * 10)
    for d in ("Junk1/in", "Junk2"):
        os.makedirs(os.path.join(c.games, d))
    delete = "press Y\npress DOWN\npress DOWN\npress DOWN\npress A\n"
    return (files_open(c) + TO_INBOX + "press Y\n" + "press DOWN\n" * 7 + "press A\nsnap all\n"
            "press Y\n" + "press DOWN\n" * 8 + "press A\nsnap cleared\npress B\nwaitfiles\n"
            "press UP\npress SELECT\npress DOWN\npress DOWN\npress SELECT\npress DOWN\npress SELECT\n" + delete +
            "snap ask-skipped\npress B\npress Y\npress DOWN\npress A\nsnap move-kept\npress UP\npress UP\npress UP\n"
            "press SELECT\npress Y\npress DOWN\npress DOWN\npress DOWN\npress A\nsnap ask-several\npress A\nwaitfiles\n"
            "snap deleted-several\nquit\n")


@scene("files-batch")
def _files_batch(c):
    files_card(c)
    inbox(c, "1.gba", b"1" * 100)
    inbox(c, "2.gba", b"2" * BIG)
    inbox(c, "3.gba", b"3" * 100)
    c.env["PP_FAKE_COPY_DELAY_US"] = COPY_DELAY_US
    # 1.gba: one chunk then 2 s, its files_copy line; 2.gba starts then, its first chunk then 2 s: the snap 0.7 s in.
    return (files_open(c) + TO_INBOX + "press Y\n" + "press DOWN\n" * 7 + "press A\npress Y\npress A\n" + INBOX_TO_GBA +
            "press START\nwaitlog files_copy path=Inbox/1.gba \nsleep 700\nsnap progress\npress B\nsnap cancelling\n"
            "waitfiles\nsnap cancelled\nquit\n")


@scene("files-info")
def _files_info(c):
    files_card(c)
    c.settings("time_zone=Europe/Paris\nclock=24\n")
    inbox(c, "Zelda - The Minish Cap.gba", b"z" * 16 * 1024 * 1024)
    for i in range(30):
        inbox(c, "Big/sub%d/f%02d.bin" % (i % 3, i), b"b" * (1000 + i))
    inbox(c, "Notes (read-only).txt", b"n" * 700)
    os.chmod(os.path.join(c.games, "Inbox", "Notes (read-only).txt"), 0o444)
    inbox(c, "Small.txt", b"s" * 10)
    write(os.path.join(c.games, "PaperPlane", "readme.txt"), "PaperPlane\n")
    info = "press Y\n" + "press DOWN\n" * 4 + "press A\nwaitfiles\n"
    # Inbox: Big/, Notes (read-only).txt, Small.txt, Zelda. PaperPlane: logs/, names-done, readme.txt, settings.txt.
    return (files_open(c) + TO_INBOX + info + "snap folder\npress B\npress DOWN\n" + info + "snap read-only-file\n"
            "press B\npress DOWN\n" + info + "snap small\npress B\npress DOWN\n" + info + "snap file\npress B\n"
            "press B\nwaitfiles\npress DOWN\npress A\nwaitfiles\npress DOWN\npress DOWN\n" + info + "snap paperplane-file\n"
            "press B\npress B\nwaitfiles\npress DOWN\n" + info + "snap protected\nquit\n")


@scene("files-info-counting")
def _files_info_counting(c):
    files_card(c)
    c.settings("clock=12\n")
    for i in range(3):
        inbox(c, "Big/f%d.bin" % i, b"b")
    c.env["PP_FAKE_COPY_DELAY_US"] = "25000000"  # 2.5 s an entry
    info = "press Y\n" + "press DOWN\n" * 4 + "press A\n"
    return files_open(c) + TO_INBOX + info + "sleep 800\nsnap counting\npress B\nsnap closed\nquit\n"


@scene("files-messages")
def _files_messages(c):
    files_card(c)
    inbox(c, "Docs/readme.txt", b"r")
    inbox(c, "a.gba", b"a")
    actions = lambda n: "press Y\n" + "press DOWN\n" * n + "press A\n"
    into = "press A\nwaitfiles\npress START\nwaitfiles\n"
    return (files_open(c) + TO_INBOX + actions(6) + "snap nothing-to-paste\n" + actions(8) + "snap nothing-selected\n" +
            "press Y\npress A\n" + into + "snap into-itself\npress B\nwaitfiles\npress DOWN\npress SELECT\n"
            "snap one-selected\npress Y\nsnap one-selected-actions\npress B\nquit\n")


@scene("files-empty-dir")
def _files_empty_dir(c):
    files_card(c)
    return files_open(c) + TO_INBOX + "snap empty\npress Y\nsnap empty-actions\npress DOWN\npress DOWN\npress DOWN\n" \
        "press DOWN\npress DOWN\npress DOWN\npress DOWN\npress A\nsnap select-all-refused\nquit\n"


# ---- box art and clips ----

def media_card(c):
    few_systems(c, gba=False)
    gba = os.path.join(c.games, "Roms", "gba")
    names = ["Advance Wars", "Golden Sun", "Kirby", "Metroid", "Pokemon Emerald", "Wario Land",
             "Zelda - The Minish Cap (USA, Europe) (Virtual Console) (Rev 1)"]
    for n in names:
        write(os.path.join(gba, n + ".gba"), b"")
    write(os.path.join(gba, "boxart", "Advance Wars.png"), png_bytes(200, 300, (0xE0, 0x30, 0x20, 0xFF)))
    shutil.copy(c.media("art-blue.jpg"), os.path.join(gba, "boxart", "Golden Sun.jpg"))
    shutil.copy(c.media("art-noisy-500x700.png"), os.path.join(gba, "boxart", "Kirby.png"))
    # Metroid: none. Pokemon Emerald: alpha over the area's colour. Wario Land: wider than tall.
    shutil.copy(c.media("art-alpha.png"), os.path.join(gba, "boxart", "Pokemon Emerald.png"))
    shutil.copy(c.media("art-1500x2000.jpg"), os.path.join(gba, "boxart", "Wario Land.jpg"))
    write(os.path.join(gba, "boxart", "Zelda - The Minish Cap (USA, Europe) (Virtual Console) (Rev 1).png"),
          png_bytes(400, 220, (0x20, 0xA0, 0x60, 0xFF)))
    return gba


@scene("media-art")
def _media_art(c):
    c.power_ask = True
    media_card(c)
    return (OPEN + "press A\nwait\nwaitart\nsnap png\npress DOWN\nwaitart\nsnap jpg\npress DOWN\nwaitart\nsnap big\n"
            "press DOWN\nsnap none\npress DOWN\nwaitart\nsnap alpha\npress DOWN\nwaitart\nsnap wide-jpg\npress DOWN\nwaitart\nsnap long-name\n"
            "press START\nsnap settings\npress B\nwaitart\nsnap back\n" + HOLD_POWER + "snap power\nquit\n")


@scene("media-clip")
def _media_clip(c):
    gba = media_card(c)
    os.makedirs(os.path.join(gba, "video"))
    shutil.copy(c.media("clip-green.mp4"), os.path.join(gba, "video", "Metroid.mp4"))
    return OPEN + "press A\nwait\npress DOWN\npress DOWN\npress DOWN\nwaitclip\nsnap clip\nquit\n"


# ---- List + preview's rating and synopsis (src/features/preview.h, gameinfo.h) ----

LONG_SYNOPSIS = ("Metroid Fusion follows Samus Aran to a research station orbiting the planet SR388, where a parasite "
                 "called X has taken over the crew and the creatures kept on board. Infected and saved by a vaccine "
                 "made from a Metroid, Samus can now absorb the X herself. A copy of her old power suit, the SA-X, "
                 "hunts her through the station's sectors while the ship's computer gives her orders she is not sure "
                 "she should follow.\n\nThe game keeps the series' open map, its hidden upgrades and its bosses.")
SHORT_SYNOPSIS = "Turn-based battles on small maps: move each unit, attack, capture cities and build more units."
CJK_SYNOPSIS = ("《塞尔达传说：缩小帽》是任天堂与卡普空合作开发的动作冒险游戏。林克在旅途中遇到了会说话的帽子埃泽洛，"
                "它能让林克缩小到小人族的大小，进入平时去不了的地方。玩家需要在海拉尔王国收集四种元素，"
                "打败邪恶的巫师瓦提，拯救被变成石像的塞尔达公主。")


def preview_card(c):
    """A system with a gamelist (Roms/gba/gamelist.xml): a game with box art, a year, five stars' half steps and a long
    synopsis; one with a rating only; one with a year only; one with a short synopsis, a year and half a star; one
    with nothing at all; one with a year and a synopsis, in Chinese; a folder."""
    few_systems(c, gba=False)
    gba = os.path.join(c.games, "Roms", "gba")
    for n in ("Advance Wars", "Golden Sun", "Kirby", "Metroid Fusion", "No Data", "Zelda - The Minish Cap"):
        write(os.path.join(gba, n + ".gba"), b"")
    write(os.path.join(gba, "Hacks", "Fire Red Omega.gba"), b"")
    write(os.path.join(gba, "boxart", "Metroid Fusion.png"), cover_png(240, 340, 3))
    write(os.path.join(gba, "boxart", "No Data.png"), cover_png(240, 240, 5))
    xml = ['<?xml version="1.0"?>', "<gameList>"]
    for path, rating, date, desc in (("./Metroid Fusion.gba", "0.9", "20021117T000000", LONG_SYNOPSIS),
                                     ("./Kirby.gba", "0.12", "20021025T000000", "A pink hero."),
                                     ("./Advance Wars.gba", "0.5", "", ""), ("./Golden Sun.gba", "", "20010801T000000", ""),
                                     ("./Zelda - The Minish Cap.gba", "", "20041104T000000", CJK_SYNOPSIS),
                                     ("./Hacks/Fire Red Omega.gba", "1", "not-a-date-time", "A hack.")):
        xml.append("<game><path>%s</path>%s%s%s</game>" % (
            path, "<rating>%s</rating>" % rating if rating else "",
            "<releasedate>%s</releasedate>" % date if date else "",
            "<desc>%s</desc>" % desc.replace("&", "&amp;").replace("<", "&lt;") if desc else ""))
    xml.append("</gameList>")
    write(os.path.join(gba, "gamelist.xml"), "\n".join(xml) + "\n")
    return gba


@scene("preview")
def _preview(c):
    """List + preview after Art Book Next: the box art in the top half, the year and the rating's stars on a row under
    it, then the synopsis, on the screen's background. The synopsis 3 s into its scroll (after its 2 s wait)."""
    preview_card(c)
    c.env["PP_FAKE_SYNOPSIS_MS"] = "5000"
    # Rows: Hacks/, Advance Wars, Golden Sun, Kirby, Metroid Fusion, No Data, Zelda - The Minish Cap.
    return (OPEN + "press A\nwait\nwaitinfo\nsnap folder\npress DOWN\nwaitinfo\nsnap rating-only\npress DOWN\nwaitinfo\n"
            "snap year-only\npress DOWN\nwaitinfo\nsnap half-star\npress DOWN\nwaitart\nwaitinfo\nsnap full\npress DOWN\n"
            "waitart\nwaitinfo\nsnap no-data\npress DOWN\nwaitinfo\nsnap cjk\n" + "press UP\n" * 6 + "press A\nwait\n"
            "waitinfo\nsnap in-folder\nquit\n")


@scene("preview-rest")
def _preview_rest(c):
    """The same at rest: the synopsis before it scrolls, from its first line."""
    preview_card(c)
    return (OPEN + "press A\nwait\n" + "press DOWN\n" * 4 + "waitart\nwaitinfo\nsnap full\nquit\n")


def _preview_themed(theme):
    def fn(c):
        """A built-in theme's game list with the preview's parts: the game with everything, at rest; the one with
        nothing."""
        preview_card(c)
        c.settings(f"theme={theme}\n")
        return (THEME_OPEN + "press A\nwait\nwaittheme\n" + "press DOWN\n" * 4 + "waitart\nwaitinfo\nsnap full\n"
                "press DOWN\nwaitart\nwaitinfo\nsnap no-data\nquit\n")
    return fn


scene("preview-artbook")(_preview_themed("art-book-next"))


@scene("screensaver")
def _screensaver(c):
    """The screensaver (src/features/screensaver.h): a game's clip (one colour) full screen, its name and system over
    the bottom, after Screensaver delay (5 s, at 100 ms a second); a key other than A closes it, back on the screen
    it covered as it was."""
    few_systems(c, gba=False)
    gba = os.path.join(c.games, "Roms", "gba")
    write(os.path.join(gba, "Golden Sun.gba"), b"")
    os.makedirs(os.path.join(gba, "video"))
    shutil.copy(c.media("clip-green.mp4"), os.path.join(gba, "video", "Golden Sun.mp4"))
    c.settings("screensaver_s=5\nscreen_off_s=0\n")
    c.env["PP_IDLE_MS_PER_S"] = "100"
    # B does nothing on the systems page: the delay counts from it, after the start's own timing.
    return OPEN + "press B\nsnap home\nwaitlog screensaver_start\nwaitclip\nsnap clip\npress DOWN\nsnap closed\nquit\n"


@scene("media-video-only")
def _media_video_only(c):
    few_systems(c, gba=False)
    gba = os.path.join(c.games, "Roms", "gba")
    for n in ("Advance Wars", "Golden Sun"):
        write(os.path.join(gba, n + ".gba"), b"")
    os.makedirs(os.path.join(gba, "video"))
    shutil.copy(c.media("clip-green.mp4"), os.path.join(gba, "video", "Golden Sun.mp4"))
    return (OPEN + "press A\nwait\nsleep 1200\nsnap no-clip\npress DOWN\nwaitclip\nsnap clip\npress B\n" +
            c.settings_row("game_video") + "press LEFT\npress B\npress A\nwait\nsleep 300\nsnap video-off\nquit\n")


@scene("media-ports")
def _media_ports(c):
    """Ports: each script's picture from its port's folder (src/features/port_art.h), the user's box art first."""
    ports = os.path.join(c.games, "Roms", "ports")
    for n in ("Cover Port", "Mine", "No Picture", "Shot Port"):
        write(os.path.join(ports, n + ".sh"), "#!/bin/bash\n")

    def port(folder, script, image):
        write(os.path.join(ports, folder, "port.json"),
              '{"version": 4, "items": ["%s", "%s/"], "attr": {"image": %s}}' % (script, folder, image))
    port("coverport", "Cover Port.sh", '{"screenshot": "screenshot.png", "covers": ["cover.png"]}')
    write(os.path.join(ports, "coverport", "cover.png"), png_bytes(200, 300, (0x40, 0xB0, 0x50, 0xFF)))
    write(os.path.join(ports, "coverport", "screenshot.png"), png_bytes(320, 240, (0xE0, 0x30, 0x20, 0xFF)))
    port("mine", "Mine.sh", '{"screenshot": "screenshot.png", "covers": []}')
    write(os.path.join(ports, "mine", "screenshot.png"), png_bytes(320, 240, (0xE0, 0x30, 0x20, 0xFF)))
    write(os.path.join(ports, "boxart", "Mine.png"), png_bytes(180, 260, (0xE0, 0xC0, 0x20, 0xFF)))
    port("shotport", "Shot Port.sh", '{"screenshot": "screenshot.jpg", "cover": null}')
    shutil.copy(c.media("art-blue.jpg"), os.path.join(ports, "shotport", "screenshot.jpg"))
    return (OPEN + "press A\nwait\nwaitart\nsnap cover\npress DOWN\nwaitart\nsnap boxart\npress DOWN\nsnap none\n"
            "press DOWN\nwaitart\nsnap screenshot\nquit\n")


# ---- the theme packs' chrome on the other screens ----

def theme_screens_card(c, theme):
    """A carousel theme with box art in Game Boy Advance, Recent games, Wi-Fi with networks found and Ask first for the
    power dialog: the screens the theme's chrome styles (src/core/chrome.h)."""
    c.power_ask = True
    media_card(c)
    recent_card(c, [("GBA", "Golden Sun.gba", (240, 160, pixel_art(240, 160), (0, 0))),
                    ("SNES", "Game.sfc", (256, 224, tinted(pixel_art(256, 224), 8, 5, 3), (640, 480)))])
    c.wifi(wifi="on", link="SCANNING", scan="done", scan_count="9", scan_results=SCAN)
    c.settings(f"theme={theme}\n")


def _theme_screens(theme):
    def fn(c):
        """A system's games (List + preview: the art pane, the selected row, the scroll bar; the Shelf: its covers), the
        power dialog over them, Recent games from them; Settings' General and Appearance tabs; Files."""
        theme_screens_card(c, theme)
        games = "waitshelf" if theme == "pixel" else "waitart"
        return (THEME_OPEN + "press A\nwait\n" + games + "\nsnap list\n" + HOLD_POWER + "snap power\npress B\n" + SW_OPEN +
                "snap recent\npress B\npress B\nwaittheme\npress START\nsnap general\npress R1\nsnap appearance\npress L1\n" +
                c.to_row("files") + "press A\nwaitfiles\nsnap files\nquit\n")
    return fn


def _theme_wifi(theme):
    def fn(c):
        """The Wi-Fi screen with networks found, and the keyboard for a network's password."""
        theme_screens_card(c, theme)
        return (THEME_OPEN + "press START\n" + c.to_row("wifi") + "press A\n" + c.ppwifi(1, gen=2) + "snap wifi\n"
                "press DOWN\npress DOWN\npress DOWN\npress A\nsnap keyboard\nquit\n")
    return fn


for _theme, _short in (("pixel", "pixel"), ("art-book-next", "artbook")):
    scene(_short + "-screens")(_theme_screens(_theme))
    scene(_short + "-wifi")(_theme_wifi(_theme))


def theme_net_card(c, theme):
    """A theme on an image with every Settings row: Wi-Fi connected, an update file found, Tailscale signed in,
    Syncthing with folders, offers and devices, and on the H700 Bluetooth on with a connected pad."""
    few_systems(c)
    c.connected()
    c.update(UPDATE_FOUND)
    c.netapps(ts={"backend": "Running", "name": "paperplane-rg-sp", "address": "100.101.102.103"},
              sync=net_screen(folders=NET_FOLDERS, offers=NET_OFFERS, devices=NET_DEVICES, asking=NET_ASKING))
    c.bluetooth(bt="on", scan="running", devices=BT_DEVICES, input="1", connected_name_hex=hx("Pro Controller"))
    c.settings(f"theme={theme}\n")


CLOSE_SETTINGS = "press B\nwaittheme\n"  # Settings closed from a row: back to the theme's home screen, settled


def _theme_tabs(theme):
    def fn(c):
        """Settings just opened, each tab's first row (Appearance: the Theme row and its hint), About, Input test."""
        theme_net_card(c, theme)
        s = THEME_OPEN + c.handover() + "press START\n" + "".join(f"snap {name}\npress R1\n" for name, _ in c.tabs())
        return (s + CLOSE_SETTINGS + c.settings_row("about") + "press A\nsnap about\npress B\n" + CLOSE_SETTINGS +
                c.settings_row("input_test") + "press A\nsnap input-test\nquit\n")
    return fn


def _theme_files(theme):
    def fn(c):
        """Files: GAMES, Inbox, a file's actions, Delete's question, the keyboard for a new folder's name."""
        files_card(c)
        inbox(c, "Old.gba", b"o" * 10)
        c.settings(f"theme={theme}\n")
        return (THEME_OPEN + c.settings_row("files") + "press A\nwaitfiles\nsnap root\n" + TO_INBOX + "snap inbox\n"
                "press Y\nsnap actions\npress DOWN\npress DOWN\npress DOWN\npress A\nsnap delete-ask\npress B\n"
                "press Y\n" + "press DOWN\n" * 5 + "press A\nsnap keyboard\nquit\n")
    return fn


def _theme_net(theme):
    def fn(c):
        """Update with an update file found, Tailscale signed in, Syncthing's main page, on the H700 Bluetooth, then
        File transfer on."""
        theme_net_card(c, theme)
        s = (THEME_OPEN + c.settings_row("update") + "press A\nwaitlog update_check result=\nsnap update\npress B\n"
             "waitlog update_screen close\n" + CLOSE_SETTINGS +
             c.settings_row("tailscale") + "press A\n" + net_shows(0, "Connected", 1) + "snap tailscale\npress B\n" +
             CLOSE_SETTINGS + c.settings_row("syncthing") + "press A\n" + net_shows(1, "Up to date", 5) +
             "snap syncthing\npress B\n" + CLOSE_SETTINGS)
        if c.bt_on:
            s += c.settings_row("bt") + "press A\nsnap bluetooth\npress B\n" + CLOSE_SETTINGS
        return s + c.settings_row("xfer") + "press A\n" + c.ppxfer(1, on=True) + "snap xfer\nquit\n"
    return fn


# Every screen in each built-in theme: Hangar - List and Hangar - Grid also get the scenes above (the screens, Wi-Fi),
# and all four Settings' tabs, Files and the network apps' screens. Their home screens are the systems, grid, artbook,
# pixel and cart scenes; the first start's picker shows each in first-boot.
for _theme, _short in (("hangar-list", "hangar-list"), ("hangar-grid", "hangar-grid")):
    scene(_short + "-screens")(_theme_screens(_theme))
    scene(_short + "-wifi")(_theme_wifi(_theme))
for _theme, _short in (("hangar-list", "hangar-list"), ("hangar-grid", "hangar-grid"), ("pixel", "pixel"),
                       ("art-book-next", "artbook"), ("cart", "cart")):
    scene(_short + "-tabs")(_theme_tabs(_theme))
    scene(_short + "-files")(_theme_files(_theme))
    scene(_short + "-net")(_theme_net(_theme))
    R36S_SCENES.update({_short + "-screens", _short + "-tabs", _short + "-files"})


# ---- running ----

# Scenes that wait long (seconds, about): started first.
SLOW = {"power-over-screens": 5, "files-batch": 4, "systems": 3, "no-card": 3, "wifi-off-timeout": 2.3,
        "wifi-connect-timeout": 2.3, "media-video-only": 2.4, "xfer-on": 2.2, "files-copy": 2, "wifi-list": 2,
        "files-info-counting": 1.9, "wifi-on-timeout": 1.5, "wifi-scan-timeout": 1.5, "media-art": 1.2, "grid": 1.1,
        "accents": 1.1, "media-clip": 0.9}




def scenes_for(plat, only=None):
    def runs(n, plats):
        if plat == "r36s":
            return n in R36S_SCENES
        return plats is None or plat in plats
    return [(n, fn) for n, fn, plats, _ in SCENES if runs(n, plats) and (n in only if only else n not in ON_REQUEST)]


def tour(plat, outdir, bindir, jobs, only=None):
    """Every scene of the platform; the frames into outdir. Returns ({frame: path}, {scene: s}, errors)."""
    os.makedirs(outdir, exist_ok=True)
    frames, times, errors = {}, {}, []
    todo = scenes_for(plat, only)
    # The slowest first (their scripts' waits), so that they do not start last.
    todo.sort(key=lambda t: -SLOW.get(t[0], 0))
    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as ex:
        futs = [ex.submit(run_scene, plat, n, fn, bindir, outdir) for n, fn in todo]
        for f in concurrent.futures.as_completed(futs):
            name, got, secs, err = f.result()
            frames.update(got)
            times[name] = secs
            if err:
                errors.append(f"{name}: {err}")
    return frames, times, errors


# Words drawn as they are in every language (DESIGN.md: names stay untranslated): product and service names, the
# systems' and the stand-ins' names (games, files, networks, devices), button names.
KEEP_ENGLISH = {"PaperPlane", "RomM", "Wi-Fi", "Bluetooth", "Tailscale", "Syncthing", "SSH", "RetroArch", "PortMaster", "PPSSPP",
                "Start", "Select", "Menu", "Power", "Home", "Volume"}


# Scenes in English by design: no card (no settings to read the language from) and the first start (English taken).
UNTRANSLATED_SCENES = {"no-card", "first-boot"}
# The start's text while the settings are not read yet (src/core/ui.c start_black: black for START_BLACK_MS at most,
# then Hangar's start), in English by design: left out until a text in the scene's language has been drawn. On a busy
# host the settings can come after START_BLACK_MS.
START_TEXTS = {"Reading the card..."}


def pseudo(text):
    """text with the case of each ASCII letter swapped outside its printf conversions: as wide as the English, the
    same conversions (src/core/lang.c accepts it), and never the English itself."""
    sys.path.insert(0, os.path.join(ROOT, "scripts"))
    import lang_mo  # noqa: E402
    sys.path.pop(0)
    out, at = [], 0
    for m in lang_mo.CONV.finditer(text):
        out.append(text[at:m.start()].swapcase())
        out.append(m.group(0))
        at = m.end()
    out.append(text[at:].swapcase())
    return "".join(out)


def english_patterns(same=()):
    """[(regex, English)] for every text of lang/menu.pot that has letters: the whole drawn line, its conversions
    matching anything. same: the (context, text) keys whose translation is the English itself, left out."""
    sys.path.insert(0, os.path.join(ROOT, "scripts"))
    import lang_mo  # noqa: E402
    sys.path.pop(0)
    pats = []
    for e in lang_mo.parse(lang_mo.POT):
        if (e["msgctxt"], e["msgid"]) in same:
            continue
        for text in (e["msgid"], e["msgid_plural"]):
            letters = len(re.findall(r"[A-Za-z]", lang_mo.CONV.sub("", text or "")))
            # A text that is mostly a name filled in ("%s of %s") would match the names themselves: left out.
            if not text or letters < 2 or ("%" in text and letters < 4):
                continue
            parts, at = [], 0
            for m in lang_mo.CONV.finditer(text):
                parts.append(re.escape(text[at:m.start()]))
                kind = m.group(6)
                parts.append("%" if kind == "%" else r"-?[0-9]+" if kind in "diu" else r"[0-9a-fA-F]+" if kind in "xX"
                             else r"-?[0-9.]+" if kind in "fFeEgG" else "." if kind == "c" else ".*")
                at = m.end()
            parts.append(re.escape(text[at:]))
            pats.append((re.compile("".join(parts) + r"\Z", re.S), text))
    return pats


def cmd_untranslated(plat, args):
    """Every scene of the platform in a stand-in Spanish whose every text is its English with each letter's case
    swapped (pseudo): a drawn line that is still a text of the template, as in English, came past the catalogue.
    Lines that are names (KEEP_ENGLISH, the systems', the stand-ins') are left out. 1 if any is found.
    With --lang: in that language's own catalogue instead (out/lang), its texts that are the English itself left out."""
    sys.path.insert(0, os.path.join(ROOT, "scripts"))
    import lang_mo  # noqa: E402
    sys.path.pop(0)
    work = tempfile.mkdtemp(prefix=f"pp-untranslated-{plat}-")
    same = set()
    try:
        os.makedirs(os.path.join(work, "text"))
        if args.lang:
            entries = lang_mo.parse(os.path.join(lang_mo.LANG_DIR, args.lang + ".po"))
            same = {(e["msgctxt"], e["msgid"]) for e in entries if e["msgstr"] and e["msgstr"][0] == e["msgid"]}
            tl.LANG, tl.TEXT_TRACE = args.lang, os.path.join(work, "text")
        else:
            entries = lang_mo.parse(os.path.join(lang_mo.LANG_DIR, "es.po"))
            for e in entries:
                if e["msgid"] == "" and e["msgctxt"] is None:
                    continue
                e["msgstr"] = [pseudo(e["msgid"])] + ([pseudo(e["msgid_plural"])] if e["msgid_plural"] else [])
            os.makedirs(os.path.join(work, "lang"))
            with open(os.path.join(work, "lang", "es.mo"), "wb") as fh:
                fh.write(lang_mo.mo_bytes(entries))
            tl.LANG, tl.LANG_DIR, tl.TEXT_TRACE = "es", os.path.join(work, "lang"), os.path.join(work, "text")
        bindir = bin_dir(plat)
        build(plat, bindir)
        t0 = time.monotonic()
        frames, _times, errors = tour(plat, os.path.join(work, "frames"), bindir, args.jobs, args.only)
        pats = english_patterns(same)
        found = {}
        for f in sorted(os.listdir(tl.TEXT_TRACE)):
            if f[:-4] in UNTRANSLATED_SCENES:
                continue
            in_language = False  # a text not in English drawn yet (the trace keeps the order of first draws)
            with open(os.path.join(tl.TEXT_TRACE, f), encoding="utf-8", errors="replace") as fh:
                for line in fh.read().split("\n"):
                    t = line.strip()
                    if not t or t in KEEP_ENGLISH:
                        continue
                    english = next((e for rx, e in pats if rx.match(t)), None)
                    if english is None:
                        in_language = in_language or len(re.findall(r"[^\W\d_]", t)) >= 2
                    elif in_language or t not in START_TEXTS:
                        found.setdefault(t, set()).add(f"{f[:-4]} <{english}>")
        for t, scenes in sorted(found.items()):
            say(f"  English on screen: {t!r} ({', '.join(sorted(scenes))})")
        for e in sorted(errors):
            say("  ERROR", e)
        say(f"{plat}: {len(frames)} frames, {len(found)} texts drawn past the catalogue; {time.monotonic() - t0:.1f} s")
        return 1 if found or errors else 0
    finally:
        shutil.rmtree(work, ignore_errors=True)



MANIFEST = {}  # --manifest: another file than tests/layout_ref/<platform>.sha256


def manifest_path(plat):
    return MANIFEST.get(plat) or os.path.join(REF, plat + ".sha256")


def read_manifest(plat):
    out = {}
    with open(manifest_path(plat)) as fh:
        for line in fh:
            if line.strip() and not line.startswith("#"):
                h, name = line.split()
                out[name] = h
    return out


def write_manifest(plat, frames, hashes=None):
    os.makedirs(REF, exist_ok=True)
    _, w, h, rot = PLATFORMS[plat]
    hashes = hashes or {n: sha(p) for n, p in frames.items()}
    text = (f", base text size step {base_step()}" if base_step() != 1 else "") + \
        ("" if tl.TEXT_SIZE == "normal" else ", text size Large (settings.txt text_size=large)")
    with open(manifest_path(plat), "w") as fh:
        build = f"PLATFORM={plat}" if plat != "r36s" else \
            "PLATFORM=rk3326 as the R36S (pp_screen=640x480 pp_rotate=0, PP_CAP_WIFI 0: R36S_FACTS)"
        fh.write(f"# tests/layout_tour.py: SHA-256 of each frame's scanout memory ({w}x{h} XRGB8888"
                 f"{', rotated 180' if rot else ''}), host build {build}, PP_VERSION=layout-ref{text}.\n")
        for name in sorted(hashes):
            fh.write(f"{hashes[name]}  {name}\n")



# ---- commands ----

_tl = threading.local()


def say(*parts):
    """A line of the report: printed, or kept for the platform's turn when platforms run together."""
    line = " ".join(str(p) for p in parts)
    buf = getattr(_tl, "buf", None)
    if buf is None:
        print(line, flush=True)
    else:
        buf.append(line)


def bin_dir(plat):
    return os.path.join(ROOT, "out", "layout", plat)


def cmd_tour(plat, args):
    bindir = bin_dir(plat)
    t0 = time.monotonic()
    build(plat, bindir)
    t_build = time.monotonic() - t0
    out = os.path.join(args.out, plat) if args.out else os.path.join(ROOT, "out", "layout", "tour", plat)
    shutil.rmtree(out, ignore_errors=True)
    t1 = time.monotonic()
    frames, times, errors = tour(plat, out, bindir, args.jobs, args.only)
    t_run = time.monotonic() - t1
    say(f"{plat}: {len(frames)} frames from {len(times)} scenes in {t_run:.1f} s (build {t_build:.1f} s) -> {out}")
    if args.png:
        save_pngs(plat, frames, os.path.join(out, "png"))
        html_index(plat, sorted(frames), os.path.join(out, "png"))
    if args.sheet:
        sheet(plat, frames, os.path.join(out, "sheet.png"))
    if args.save_ref:
        ref = os.path.join(args.save_ref, plat)
        shutil.rmtree(ref, ignore_errors=True)
        os.makedirs(ref)
        for name, path in frames.items():
            with open(path, "rb") as fi, gzip.open(os.path.join(ref, name + ".fb.gz"), "wb", 9) as fo:
                fo.write(fi.read())
    for e in sorted(errors):
        say("  ERROR", e)
    if args.times:
        for n, s in sorted(times.items(), key=lambda t: -t[1]):
            say(f"  {s:5.1f} s  {n}")
    return frames, errors


def cmd_update(plat, args):
    frames, errors = cmd_tour(plat, args)
    if errors:
        say(f"{plat}: not written: errors above")
        return 1
    write_manifest(plat, frames)
    say(f"{plat}: wrote {manifest_path(plat)} ({len(frames)} frames)")
    return 0


def layout_rules(plat, bindir):
    """The layout's rules at both sizes (src/core/ui.c pp_ui_layout_check: what were _Static_asserts while
    the size was built in). Says each size's line; True if every rule holds."""
    r = run_menu([os.path.join(bindir, "pp-menu-host")], 60, env=dict(base_env(), PP_LAYOUT_CHECK="1", PP_LANG_DIR=tl.LANG_DIR))
    lines = [ln for ln in r.stdout.splitlines() if ln.startswith("layout_check ")]
    for ln in lines:
        say(f"{plat}: {ln}")
    if r.returncode or len(lines) < 2:
        say(f"{plat}: layout rules FAILED (exit {r.returncode}){chr(10) + r.stderr if r.stderr else ''}")
        return False
    return True


def cmd_check(plat, args):
    want = read_manifest(plat)
    bindir = bin_dir(plat)
    t0 = time.monotonic()
    build(plat, bindir)
    rules_ok = layout_rules(plat, bindir)
    out = os.path.join(ROOT, "out", "layout", "check", plat)
    shutil.rmtree(out, ignore_errors=True)
    frames, times, errors = tour(plat, out, bindir, args.jobs, args.only)
    got = {n: sha(p) for n, p in frames.items()}
    only = set(args.only or [])
    if only:
        want = {n: h for n, h in want.items() if n.split(".", 1)[0] in only}
    changed = sorted(n for n in want if n in got and got[n] != want[n])
    missing = sorted(n for n in want if n not in got)
    extra = sorted(n for n in got if n not in want)
    secs = time.monotonic() - t0
    ok = rules_ok and not (changed or missing or extra or errors)
    say(f"{plat}: {len(got)} frames, {len(want) - len(changed) - len(missing)} as the reference, "
          f"{len(changed)} changed, {len(missing)} missing, {len(extra)} new; {secs:.1f} s")
    for e in sorted(errors):
        say("  ERROR", e)
    for n in missing:
        say("  missing", n)
    for n in extra:
        say("  new", n)
    if changed:
        report_changes(plat, changed, frames, args)
    return 0 if ok else 1


def ref_bin_of_rev(rev, plat):
    """--ref-rev: the host build of git revision REV for PLAT (its tree from git archive, read only; built once into
    out/layout/ref-rev/<rev>/), as a --ref-bin."""
    import re as _re
    top = os.path.join(ROOT, "out", "layout", "ref-rev", _re.sub(r"[^A-Za-z0-9._-]", "_", rev))
    src = os.path.join(top, "src")
    if not os.path.exists(os.path.join(src, ".unpacked")):
        shutil.rmtree(src, ignore_errors=True)
        os.makedirs(src)
        arc = subprocess.run(["git", "-C", ROOT, "archive", "--format=tar", rev], capture_output=True)
        if arc.returncode:
            raise SystemExit(f"--ref-rev {rev}: {arc.stderr.decode(errors='replace')}")
        subprocess.run(["tar", "-x", "-C", src], input=arc.stdout, check=True)
        open(os.path.join(src, ".unpacked"), "w").close()
    out = os.path.join(top, plat)
    build(plat, os.path.abspath(out), src=src)
    return out


def report_changes(plat, changed, frames, args):
    _, w, h, rot = PLATFORMS[plat]
    ddir = args.diff_dir or os.path.join(ROOT, "out", "layout", "diff", plat)
    shutil.rmtree(ddir, ignore_errors=True)
    os.makedirs(ddir)
    refs = {}
    ref_dir = os.path.join(args.ref_dir, plat) if args.ref_dir else os.path.join(ROOT, "out", "layout", "ref", plat)
    if args.ref_dir and not os.path.isdir(ref_dir):
        ref_dir = args.ref_dir
    if getattr(args, "ref_rev", None) and not args.ref_bin:
        args.ref_bin = ref_bin_of_rev(args.ref_rev, plat)
    if args.ref_bin:
        rdir = os.path.join(ddir, "ref-frames")
        scenes = sorted({n.split(".", 1)[0] for n in changed})
        rbin = os.path.join(args.ref_bin, plat) if os.path.isdir(os.path.join(args.ref_bin, plat)) else args.ref_bin
        got, _, errs = tour(plat, rdir, os.path.abspath(rbin), args.jobs, scenes)
        refs.update(got)
        for e in errs:
            say("  reference ERROR", e)
    elif os.path.isdir(ref_dir):
        for n in changed:
            for ext in (".fb", ".fb.gz"):
                if os.path.exists(os.path.join(ref_dir, n + ext)):
                    refs[n] = os.path.join(ref_dir, n + ext)
    for n in changed:
        new = load_fb(frames[n])
        write_png(os.path.join(ddir, n + ".new.png"), to_panel(new, rot), w, h)
        if n not in refs:
            say(f"  changed {n}: no reference frame (give --ref-rev HEAD, --ref-dir or --ref-bin)")
            continue
        ref = load_fb(refs[n])
        write_png(os.path.join(ddir, n + ".ref.png"), to_panel(ref, rot), w, h)
        img, count, box = diff_image(to_panel(new, rot), to_panel(ref, rot), w, h)
        write_png(os.path.join(ddir, n + ".diff.png"), img, w, h, rgb=True)
        if count:
            say(f"  changed {n}: {count} pixels in x {box[0]}-{box[2]}, y {box[1]}-{box[3]} (panel)")
        else:
            say(f"  changed {n}: no pixel differs from the reference frame given (its unused fourth bytes, or "
                "a reference that is not the manifest's)")
    say(f"  pictures in {ddir}")


REF_BIN = os.path.join(ROOT, "out", "layout", "ref-bin")


def part_of(items, part):
    """--part K/N: every Nth of items from the Kth (1-based), so N runs with K = 1..N cover items once between them;
    None: all of them."""
    if not part:
        return list(items)
    k, n = part
    return list(items)[k - 1::n]


def part_note(args):
    return f" (part {args.part[0]}/{args.part[1]})" if args.part else ""


# --check sizes' combinations: the five sizes no device has yet in Normal, all seven in Large.
SIZE_COMBOS = [(z, "normal") for z in SIZES[2:]] + [(z, "large") for z in SIZES]


def size_combos(args):
    """The other sizes' references (SIZE_COMBOS); --size and --text pick some, --part shares them out."""
    return part_of([(z, t) for z, t in SIZE_COMBOS if (not args.size or z == args.size) and (not args.text or t == args.text)],
                   args.part)



def cmd_sizes(args, update):
    """--check sizes, --update sizes: the h700 build at the other sizes (size_combos), one manifest each
    (tests/layout_ref/h700-<WxH>-<text>.sha256); frames hashed and deleted one size at a time."""
    plat = "h700"
    bindir = bin_dir(plat)
    t0 = time.monotonic()
    build(plat, bindir)
    say(f"sizes: build {time.monotonic() - t0:.1f} s")
    rules_ok = layout_rules(plat, bindir)
    rc = 0 if rules_ok else 1
    ref_bin = args.ref_bin or (REF_BIN if os.path.isdir(os.path.join(REF_BIN, plat)) else None)
    for size, text in size_combos(args):
        set_size(plat, size, text)
        MANIFEST[plat] = os.path.join(REF, f"{plat}-{size}-{text}.sha256")
        out = os.path.join(ROOT, "out", "layout", "sizes", f"{size}-{text}")
        shutil.rmtree(out, ignore_errors=True)
        t1 = time.monotonic()
        try:
            frames, times, errors = tour(plat, out, bindir, args.jobs, args.only)
            got = {n: sha(p) for n, p in frames.items()}
            secs = time.monotonic() - t1
            if update:
                if errors:
                    for e in sorted(errors):
                        say("  ERROR", e)
                    say(f"{plat} {size} {text}: not written: errors above")
                    rc = 1
                    continue
                write_manifest(plat, frames, got)
                say(f"{plat} {size} {text}: wrote {manifest_path(plat)} ({len(got)} frames); {secs:.1f} s")
                continue
            want = read_manifest(plat)
            if args.only:
                want = {n: h for n, h in want.items() if n.split(".", 1)[0] in set(args.only)}
            changed = sorted(n for n in want if n in got and got[n] != want[n])
            missing = sorted(n for n in want if n not in got)
            extra = sorted(n for n in got if n not in want)
            say(f"{plat} {size} {text}: {len(got)} frames, {len(want) - len(changed) - len(missing)} as the reference, "
                f"{len(changed)} changed, {len(missing)} missing, {len(extra)} new; {secs:.1f} s")
            for e in sorted(errors):
                say("  ERROR", e)
            for n in missing:
                say("  missing", n)
            for n in extra:
                say("  new", n)
            if changed:
                sub = argparse.Namespace(**vars(args))
                sub.ref_bin = ref_bin
                sub.ref_dir = None
                sub.diff_dir = os.path.join(args.diff_dir or os.path.join(ROOT, "out", "layout", "diff", "sizes"), f"{size}-{text}")
                report_changes(plat, changed, frames, sub)
            if changed or missing or extra or errors:
                rc = 1
        finally:
            shutil.rmtree(out, ignore_errors=True)  # no frames kept (disk)
            rdir = os.path.join(args.diff_dir or os.path.join(ROOT, "out", "layout", "diff", "sizes"), f"{size}-{text}", "ref-frames")
            shutil.rmtree(rdir, ignore_errors=True)
    if update and rc == 0 and not args.only:
        dst = os.path.join(REF_BIN, plat)
        shutil.rmtree(dst, ignore_errors=True)
        os.makedirs(dst)
        for name in ("pp-menu-host", "pp-media-host"):
            shutil.copy2(os.path.join(bindir, name), os.path.join(dst, name))
        say(f"sizes: the reference build saved in {dst}")
    say(f"sizes{part_note(args)}: {time.monotonic() - t0:.1f} s")
    return rc


# --check turned: every scene on a fake 480x640 panel turned 270 and 90, each frame turned back must equal the
# 640x480 Normal reference. No manifest of its own.
TURNS = (("Left Side Up", 270), ("Right Side Up", 90))


def unturn(data, w, h, turn):
    """The w x h landscape frame from a turned panel's h x w memory (XRGB8888)."""
    src = array.array("I")
    src.frombytes(data)
    out = array.array("I", bytes(4 * w * h))
    for ym in range(w):
        row = src[ym * h:(ym + 1) * h]
        if turn == 270:
            x = w - 1 - ym
            for xm in range(h):
                out[xm * w + x] = row[xm]
        else:
            for xm in range(h):
                out[(h - 1 - xm) * w + ym] = row[xm]
    return out.tobytes()


def cmd_turned(args):
    plat = "h700"
    bindir = bin_dir(plat)
    t0 = time.monotonic()
    build(plat, bindir)
    set_size(plat, "640x480", "normal")
    MANIFEST[plat] = os.path.join(REF, f"{plat}-640x480-normal.sha256")
    want = read_manifest(plat)
    if args.only:
        want = {n: h for n, h in want.items() if n.split(".", 1)[0] in set(args.only)}
    rc = 0
    for name, turn in part_of(TURNS, args.part):
        tl.FAKE_SIZE, tl.FAKE_ORIENTATION = "480x640", name
        out = os.path.join(ROOT, "out", "layout", "turned", str(turn))
        shutil.rmtree(out, ignore_errors=True)
        t1 = time.monotonic()
        try:
            frames, _, errors = tour(plat, out, bindir, args.jobs, args.only)
            got = {}
            for n, path in frames.items():
                with open(path, "rb") as fh:
                    got[n] = hashlib.sha256(unturn(fh.read(), 640, 480, turn)).hexdigest()
            changed = sorted(n for n in want if n in got and got[n] != want[n])
            missing = sorted(n for n in want if n not in got)
            extra = sorted(n for n in got if n not in want)
            say(f"{plat} 480x640 turned {turn}: {len(got)} frames, {len(want) - len(changed) - len(missing)} as the "
                f"640x480 reference, {len(changed)} changed, {len(missing)} missing, {len(extra)} new; "
                f"{time.monotonic() - t1:.1f} s")
            for e in sorted(errors):
                say("  ERROR", e)
            for n in changed:
                say("  changed", n)
            for n in missing:
                say("  missing", n)
            for n in extra:
                say("  new", n)
            if changed or missing or extra or errors:
                rc = 1
        finally:
            shutil.rmtree(out, ignore_errors=True)
            tl.FAKE_SIZE, tl.FAKE_ORIENTATION = None, None
    say(f"turned{part_note(args)}: {time.monotonic() - t0:.1f} s")
    return rc


# --check fonts: each cell font's scenes (the main screens, Settings' tabs and values, dialogs, the keyboard, Files) at
# every size and both text sizes, so every text step (1 to 3) draws in it, and at FONT_ALL_AT every scene. The layout
# rules are the Classic font's: every font has the same cells.
FONT_SIZES = SIZES + ["1280x720"]
FONT_SCENES = ["systems", "grid", "games", "games-many", "settings-rows", "settings-values", "about", "power-off",
               "switcher", "launch", "keyboard", "files-browse", "media-art"]
# Every scene in every font at this size and text size: text step 3, whose cells (24x48 and 32x64) no platform of
# --check all draws, on the tightest grid of that step (40 x 15 cells, as 640x480 has in Large).
FONT_ALL_AT = ("960x720", "large")
# --check cross, the full tier's part of the fonts matrix beside --check sizes: every scene in every font at FONT_ALL_AT,
# and FONT_SCENES at every other size and text size in CROSS_FONT, Hangar's font, the one every device starts in. Where
# --check sizes draws a scene at that size in the same font with exactly the same frames (by the two manifests), cross
# leaves it to sizes (sizes_duplicates).
CROSS_FONT = "ubuntu"


def sizes_duplicates(want, size, text, scenes):
    """The scenes (of scenes) whose frames in a font manifest's size/text (want) are exactly --check sizes' at that
    size/text: the same frame names with the same SHA-256s. None outside SIZE_COMBOS."""
    if (size, text) not in SIZE_COMBOS:
        return set()
    sized = read_manifest_file(os.path.join(REF, f"h700-{size}-{text}.sha256"))
    by_scene, sizes_by_scene = {}, {}
    for n, h in want.items():
        combo, frame = n.split("/", 1)
        if combo == f"{size}-{text}":
            by_scene.setdefault(frame.split(".", 1)[0], {})[frame] = h
    for frame, h in sized.items():
        sizes_by_scene.setdefault(frame.split(".", 1)[0], {})[frame] = h
    return {sc for sc in scenes if by_scene.get(sc) and by_scene[sc] == sizes_by_scene.get(sc)}


def font_combos(fonts, cross):
    """The (font, size, text) combinations of --check fonts, or with cross of --check cross: FONT_ALL_AT's first."""
    every = [(f, z, t) for f in fonts for z in FONT_SIZES for t in ("normal", "large")]
    if not cross:
        return every
    return ([c for c in every if c[1:] == FONT_ALL_AT] +
            [c for c in every if c[0] == CROSS_FONT and c[1:] != FONT_ALL_AT])


def read_manifest_file(path):
    """{frame: SHA-256} of a manifest; {} when it is missing."""
    return read_font_manifest(path) if os.path.exists(path) else {}


def read_font_manifest(path):
    want = {}
    with open(path) as fh:
        for line in fh:
            if line.strip() and not line.startswith("#"):
                h, name = line.split()
                want[name] = h
    return want


def cmd_fonts(args, update, cross=False):
    """--check fonts, --update fonts: the h700 build with settings.txt font=<font>, at FONT_SIZES in Normal and Large,
    FONT_SCENES (every scene at FONT_ALL_AT), one manifest a font (tests/layout_ref/h700-font-<font>.sha256, frames named
    <WxH>-<text>/<frame>); frames hashed and deleted one size at a time. cross: --check cross's combinations (font_combos)
    only. --font, --size, --text: those only; --part: a share of the (font, size, text) combinations, each font's missing
    frames looked for among its combinations in the share. --update with a part of the combinations or scenes keeps the
    manifest's other frames."""
    what = "cross" if cross else "fonts"
    plat = "h700"
    bindir = bin_dir(plat)
    t0 = time.monotonic()
    build(plat, bindir)
    rc = 0
    fonts = [args.font] if args.font else CELL_FONTS
    every = [(f, z, t) for f, z, t in font_combos(fonts, cross)
             if not (args.size and z != args.size) and not (args.text and t != args.text)]
    combos = part_of(every, args.part)
    for font in fonts:
        mine = [(z, t) for f, z, t in combos if f == font]
        if not mine:
            continue
        # The manifest's frames this run answers for: its combinations', and those of no combination (a size no
        # longer in FONT_SIZES) in the share that holds the font's first combination.
        ours = {f"{z}-{t}" for z, t in mine}
        known = {f"{z}-{t}" for f, z, t in font_combos([font], False)}
        strays = next(f"{z}-{t}" for f, z, t in every if f == font) in ours
        tl.FONT = font
        path = os.path.join(REF, f"{plat}-font-{font}.sha256")
        want = {} if update else read_font_manifest(path)
        got = {}
        left = set()  # frames --check sizes checks (sizes_duplicates)
        bad_font = False
        for size, text in mine:
            set_size(plat, size, text)
            scenes = args.only or (None if (size, text) == FONT_ALL_AT else FONT_SCENES)
            if cross and not update and font == CROSS_FONT:
                every_scene = scenes or [n for n, _ in scenes_for(plat)]
                dup = sizes_duplicates(want, size, text, every_scene)
                if dup:
                    left |= {n for n in want if n.startswith(f"{size}-{text}/") and n.split("/", 1)[1].split(".", 1)[0] in dup}
                    scenes = [sc for sc in every_scene if sc not in dup]
                    say(f"  {font} {size}-{text}: {len(dup)} scenes left to --check sizes (the same frames)")
                    if not scenes:
                        continue
            out = os.path.join(ROOT, "out", "layout", "fonts", f"{font}-{size}-{text}")
            shutil.rmtree(out, ignore_errors=True)
            try:
                frames, _, errors = tour(plat, out, bindir, args.jobs, scenes)
                for e in sorted(errors):
                    say("  ERROR", e)
                if errors:
                    bad_font = True
                combo = {f"{size}-{text}/{n}": sha(fp) for n, fp in frames.items()}
                got.update(combo)
                if update:
                    continue
                _, w, h, rot = PLATFORMS[plat]
                for n in sorted(combo):
                    if want.get(n) != combo[n]:
                        bad_font = True
                        say("  changed" if n in want else "  new", f"{font} {n}")
                        ddir = os.path.join(args.diff_dir or os.path.join(ROOT, "out", "layout", "diff", "fonts"), font)
                        os.makedirs(os.path.join(ddir, f"{size}-{text}"), exist_ok=True)
                        write_png(os.path.join(ddir, n + ".new.png"), to_panel(load_fb(frames[n.split("/", 1)[1]]), rot), w, h)
            finally:
                shutil.rmtree(out, ignore_errors=True)  # no frames kept (disk)
        if update:
            if bad_font:
                say(f"{plat} font {font}: not written: errors above")
                rc = 1
                continue
            # The frames of the font's other combinations, and of the scenes --only left out, stay as they were.
            kept = {}
            if os.path.exists(path):
                for n, h in read_font_manifest(path).items():
                    combo, frame = n.split("/", 1)
                    if combo in known and (combo not in ours or (args.only and frame.split(".", 1)[0] not in args.only)):
                        kept[n] = h
            kept.update(got)
            with open(path, "w") as fh:
                fh.write(f"# {plat}, settings.txt font={font}: FONT_SCENES at FONT_SIZES, Normal and Large, every scene at "
                         f"{FONT_ALL_AT[0]} {FONT_ALL_AT[1].capitalize()} (tests/layout_tour.py --update fonts)\n")
                for n in sorted(kept):
                    fh.write(f"{kept[n]}  {n}\n")
            say(f"{plat} font {font}: wrote {path} ({len(got)} frames of {len(kept)})")
            continue
        if not (args.only or args.size or args.text):
            for n in sorted(n for n in set(want) - set(got) - left
                            if n.split("/", 1)[0] in ours or (strays and n.split("/", 1)[0] not in known)):
                bad_font = True
                say("  missing", f"{font} {n}")
        say(f"{plat} font {font}{part_note(args)}: {len(got)} frames" + (f" (and {len(left)} that --check sizes checks)"
            if left else "") + f", {'differs' if bad_font else 'as the reference'}")
        rc |= 1 if bad_font else 0
    tl.FONT = None
    say(f"{what}{part_note(args)}: {time.monotonic() - t0:.1f} s")
    return rc


def cmd_timing(plat, args):
    """Host timing of the tour, as a later comparison point: the build without sanitizers (SAN=), one
    scene at a time; per scene the menu's CPU time (with its children: the media helper, stand-ins),
    its log's first frame, key_to_screen and the grid's first draw."""
    import re
    import resource
    bindir = os.path.join(ROOT, "out", "layout", "timing", plat)
    build(plat, bindir, ["SAN="])
    out = os.path.join(ROOT, "out", "layout", "timing", plat, "frames")
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)
    rows, t_all = [], time.monotonic()
    for name, fn in scenes_for(plat, args.only):
        logs = {}
        r0 = resource.getrusage(resource.RUSAGE_CHILDREN)
        _, got, secs, err = run_scene(plat, name, fn, bindir, out, logs)
        r1 = resource.getrusage(resource.RUSAGE_CHILDREN)
        cpu = (r1.ru_utime - r0.ru_utime + r1.ru_stime - r0.ru_stime) * 1000
        log = logs.get(name, "")
        ff = re.search(r"first_frame ms_since_start=(\d+)", log)
        k2s = re.findall(r"key_to_screen max_ms=(\d+) keys=(\d+) at=(\S+)", log)
        grid = re.search(r"grid_first_draw items=\d+ icons_decoded=\d+ decode_us=(\d+) draw_us=(\d+)", log)
        rows.append((name, len(got), secs, cpu, int(ff.group(1)) if ff else -1,
                     max((int(m) for m, _, _ in k2s), default=-1), sum(int(k) for _, k, _ in k2s),
                     f"{grid.group(1)}/{grid.group(2)}" if grid else "-", err))
    lines = [f"# tests/layout_tour.py --timing {plat}: host build without sanitizers, one scene at a time",
             f"# {len(rows)} scenes, {sum(r[1] for r in rows)} frames, {time.monotonic() - t_all:.1f} s",
             "scene                          frames  wall_s  cpu_ms  first_frame_ms  key_to_screen_max_ms  keys  "
             "grid_decode/draw_us"]
    for n, f, w, c, ff, k, keys, g, err in rows:
        lines.append(f"{n:30s} {f:6d} {w:7.2f} {c:7.0f} {ff:15d} {k:21d} {keys:5d}  {g}" + (f"  ERROR {err}" if err else ""))
    cpu = [r[3] for r in rows]
    lines.append(f"total cpu_ms {sum(cpu):.0f}, median per scene {sorted(cpu)[len(cpu) // 2]:.0f}; "
                 f"key_to_screen max over scenes {max(r[5] for r in rows)} ms")
    text = "\n".join(lines) + "\n"
    if args.timing_out:
        write(args.timing_out if len(args.timing_out) and not os.path.isdir(args.timing_out)
              else os.path.join(args.timing_out, f"timing-{plat}.txt"), text)
    for line in lines[:2] + lines[-1:]:
        say(line)
    return 1 if any(r[-1] for r in rows) else 0


def cmd_twice(plat, args):
    bindir = bin_dir(plat)
    build(plat, bindir)
    runs = []
    for k in range(args.runs):
        out = os.path.join(ROOT, "out", "layout", f"twice-{k}", plat)
        shutil.rmtree(out, ignore_errors=True)
        t0 = time.monotonic()
        frames, times, errors = tour(plat, out, bindir, args.jobs, args.only)
        say(f"{plat} run {k + 1}: {len(frames)} frames, {time.monotonic() - t0:.1f} s, {len(errors)} errors")
        for e in errors:
            say("  ERROR", e)
        runs.append({n: sha(p) for n, p in frames.items()})
    bad = sorted({n for r in runs[1:] for n in set(r) | set(runs[0]) if r.get(n) != runs[0].get(n)})
    for n in bad:
        say("  differs between runs:", n)
    say(f"{plat}: {len(bad)} frames differ between {args.runs} runs")
    return 1 if bad else 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    g = ap.add_mutually_exclusive_group(required=True)
    g.add_argument("--check", metavar="PLATFORM", help="rk3326, h700, r36s, all (the three), sizes (the others), "
                                                       "fonts (the cell fonts) or cross (a part of fonts)")
    g.add_argument("--update", metavar="PLATFORM", help="as --check")
    g.add_argument("--tour", metavar="PLATFORM")
    g.add_argument("--twice", metavar="PLATFORM", help="run the tour --runs times and compare")
    g.add_argument("--untranslated", metavar="PLATFORM", help="every scene in a stand-in language: fails on a text "
                   "drawn past the catalogue (rk3326, h700, r36s or all)")
    g.add_argument("--timing", metavar="PLATFORM", help="host timing of the tour, without sanitizers, one scene at a time")
    g.add_argument("--record", action="store_true", help="every reference in one command: --update all, then --update "
                                                          "sizes and fonts, the frames kept as out/layout/ref for --check's "
                                                          "pictures")
    ap.add_argument("--out", help="--tour, --update: the frames go to OUT/<platform> (default out/layout/tour/<platform>)")
    ap.add_argument("--png", action="store_true", help="--tour: also a panel-view PNG of each frame, and index.html")
    ap.add_argument("--sheet", action="store_true", help="--tour: also sheet.png, every frame at a third")
    ap.add_argument("--save-ref", metavar="DIR", help="--tour, --update: also each frame as DIR/<platform>/<frame>.fb.gz "
                                                      "(--check's --ref-dir default is out/layout/ref/<platform>)")
    ap.add_argument("--ref-dir", help="--check: reference frames, REF_DIR/<platform>/<frame>.fb or .fb.gz (or REF_DIR/<frame>...)")
    ap.add_argument("--ref-rev", metavar="REV", help="--check: on a change, the pictures against git revision REV's "
                                                     "build (git archive; HEAD for what is committed)")
    ap.add_argument("--ref-bin", help="--check: a reference build's directory, REF_BIN/<platform>/ or REF_BIN/ "
                                      "(pp-menu-host, pp-media-host)")
    ap.add_argument("--diff-dir", help="--check: where the pictures of changed frames go")
    ap.add_argument("--manifest", help="--check, --update: this file instead of tests/layout_ref/<platform>.sha256 "
                                       "(one platform)")
    ap.add_argument("--only", type=lambda s: s.split(","), help="scenes, comma-separated")
    ap.add_argument("--part", metavar="K/N", help="--check sizes, fonts, cross or turned: the Kth of N shares of the "
                    "combinations (size, text size; font; turn): N runs, K = 1 to N, check each once")
    ap.add_argument("--jobs", type=int, default=max(4, min(16, os.cpu_count() or 4)))
    ap.add_argument("--runs", type=int, default=2)
    ap.add_argument("--times", action="store_true", help="each scene's run time")
    ap.add_argument("--timing-out", metavar="DIR", help="--timing: write DIR/timing-<platform>.txt")
    ap.add_argument("--size", metavar="WxH", help="--tour: the panel's size instead of the platform's (default out dir "
                                                 "out/layout/tour-WxH/); --check and --update sizes, fonts, cross: that size only")
    ap.add_argument("--lang", choices=("es", "pt", "zh"), help="--tour: the menu in this language (settings.txt language=, the "
                    "catalogues from out/lang: make lang); a scene with no settings file gets one with theme=hangar-list")
    ap.add_argument("--font", choices=CELL_FONTS, help="--tour, --untranslated: Settings > Appearance > Font (settings.txt "
                    "font=); a scene with no settings file gets one with theme=hangar-list. --check and --update fonts, "
                    "cross: that font only")
    ap.add_argument("--text", choices=("normal", "large"), help="--tour: Settings > Text size (Normal: the base step); "
                                                                 "--check and --update sizes, fonts, cross: that one only")
    args = ap.parse_args()
    # The theme folders, fonts and previews held for the run: never while the suites' build-theme step of another run
    # rebuilds them (tests/run_build_theme.py takes the lock exclusive).
    os.makedirs(os.path.dirname(THEME_LOCK), exist_ok=True)
    global _theme_lock
    _theme_lock = open(THEME_LOCK, "a")
    fcntl.flock(_theme_lock, fcntl.LOCK_SH)
    if args.record:
        # The one command after an agreed change of the screens: every manifest written again, then read as a diff.
        args.update, args.save_ref = "all", args.save_ref or os.path.join(ROOT, "out", "layout", "ref")
        rc = 0
        for p in PLATFORMS:
            rc |= cmd_update(p, args)
        args.update = "sizes"
        rc |= cmd_sizes(args, True)
        args.update = "fonts"
        rc |= cmd_fonts(args, True)
        return rc
    plat_arg = args.check or args.update or args.tour or args.twice or args.timing or args.untranslated
    if args.part:
        m = re.fullmatch(r"([0-9]+)/([0-9]+)", args.part)
        if not m or not 1 <= int(m.group(1)) <= int(m.group(2)):
            ap.error("--part: K/N, 1 <= K <= N")
        if args.check not in ("sizes", "fonts", "cross", "turned"):
            ap.error("--part: with --check sizes, fonts, cross or turned")
        args.part = (int(m.group(1)), int(m.group(2)))
    if plat_arg == "turned":
        if not args.check:
            ap.error("turned: with --check (its reference is the 640x480 Normal one)")
        return cmd_turned(args)
    if plat_arg == "sizes":
        if not (args.check or args.update):
            ap.error("sizes: with --check or --update")
        if args.size and args.size not in SIZES:
            ap.error(f"--size: one of {', '.join(SIZES)}")
        return cmd_sizes(args, bool(args.update))
    if plat_arg in ("fonts", "cross"):
        if not (args.check or args.update):
            ap.error(f"{plat_arg}: with --check or --update")
        if args.size and args.size not in FONT_SIZES:
            ap.error(f"--size: one of {', '.join(FONT_SIZES)}")
        return cmd_fonts(args, bool(args.update), cross=plat_arg == "cross")
    if args.font:
        if not (args.tour or args.untranslated):
            ap.error("--font: with --tour or --untranslated")
        tl.FONT = args.font
    if args.text:
        if not args.tour:
            ap.error("--text: with --tour or sizes")
        tl.TEXT_SIZE = args.text
    if args.lang:
        if not (args.tour or args.untranslated):
            ap.error("--lang: with --tour or --untranslated")
        tl.LANG = args.lang
    plats = list(PLATFORMS) if plat_arg == "all" else [plat_arg]
    for p in plats:
        if p not in PLATFORMS:
            ap.error(f"unknown platform {p}: rk3326, h700, r36s or all")
    if args.size:
        try:
            sw, sh = (int(v) for v in args.size.lower().split("x"))
        except ValueError:
            ap.error("--size: WxH, as 640x480")
        if not args.tour:
            ap.error("--size: with --tour or sizes (the references are at the platforms' own sizes)")
        tl.FAKE_SIZE = f"{sw}x{sh}"
        for p in plats:
            mk, _, _, rot = PLATFORMS[p]
            PLATFORMS[p] = (mk, sw, sh, rot)
        if not args.out:
            args.out = os.path.join(ROOT, "out", "layout", f"tour-{tl.FAKE_SIZE}" + ("" if tl.TEXT_SIZE == "normal" else f"-{tl.TEXT_SIZE}"))
    if args.manifest:
        if len(plats) != 1:
            ap.error("--manifest: one platform")
        MANIFEST[plats[0]] = os.path.abspath(args.manifest)
    def one(p):
        if args.check:
            return cmd_check(p, args)
        if args.update:
            return cmd_update(p, args)
        if args.twice:
            return cmd_twice(p, args)
        if args.timing:
            return cmd_timing(p, args)
        if args.untranslated:
            return cmd_untranslated(p, args)
        _, errors = cmd_tour(p, args)
        return 1 if errors else 0

    def buffered(p):
        _tl.buf = []
        try:
            return one(p), _tl.buf
        finally:
            _tl.buf = None

    t0 = time.monotonic()
    if len(plats) == 1 or args.untranslated:  # --untranslated: one stand-in catalogue at a time (LANG_DIR)
        return max(one(p) for p in plats)
    rc = 0
    with concurrent.futures.ThreadPoolExecutor(max_workers=len(plats)) as ex:  # the platforms side by side
        for r, lines in ex.map(buffered, plats):
            rc |= r
            for line in lines:
                print(line)
    print(f"all: {time.monotonic() - t0:.1f} s")
    return rc

if __name__ == "__main__":
    sys.exit(main())
