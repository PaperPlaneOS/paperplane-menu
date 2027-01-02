#!/usr/bin/env python3
"""Assembles a chip's frontend folder for PaperPlane's image builder. Run with:
python3 -I scripts/make_frontend.py [--platform rk3326|h700] [--device NAME]

The builder takes a release zip and an overlay. The zip, with fixed dates so that the same binaries give the same zip:
the menu, the media helper, the theme converter (bin/ppthemec) , the scraper (bin/pp-scrape) and RetroAchievements' helper (bin/pp-raproxy), the RomM downloader (bin/pp-romm; all static), RetroArch and its retroarch-defaults.cfg, the cores of the chip's systems
(src/core/systems.h) and their files for the image's system folder (under system/), the systems' standalone
emulators (PPSSPP's, under ppsspp-standalone/), RetroArch's assets, the built-in themes' files and the converter's
strings (themes/strings.txt), the games' shader files (frontend/shared/shaders, under shaders/) and each packed core's
shader preset (SHADER_PRESET). The overlay: the files rendered from frontend/templates with the chip's values
(scripts/render_frontend.py), the chip's own files (frontend/h700/overlay: the H700's controller profiles) and those
every chip takes from frontend/shared/overlay (SHARED). Beside them games-readme.txt and frontend.json. No libraries,
Mesa or kernel modules: PaperPlane's builder stages those. RetroArch and the cores are PaperPlane's packages, staged into
out/ by scripts/stage_packages.py and checked here against PaperPlane's locks.

  --platform rk3326  the A10 Mini V4 and the R36S (one folder for both), out/frontend-rk3326. The default.
  --platform h700    the H700 handhelds, out/frontend-h700.
  --device rg34xx    with --platform h700: out/frontend-h700-rg34xx, the same files with GAMES's README rendered with
                     the RG34XX's values (frontend/chips/h700.json devices.rg34xx).
  --device rg40xxh   with --platform h700: out/frontend-h700-rg40xxh, with the RG40XXH's values (devices.rg40xxh:
                     GAMES's README, and retroarch.cfg's buttons and sticks for its gamepad).
  --device NAME      the other H700 models the same way (rg35xx-plus, rg35xx-sp, rg40xxv, rgcubexx, rg35xx-h,
                     rg35xx-pro, rg34xx-sp, rg28xx):
                     out/frontend-h700-NAME with devices.NAME's values.
Before packing, the programs and generated files it takes from out/ (the menu and converter, the media helper, RetroArch's assets and
defaults file, the previews) are checked against their stamps (scripts/buildstamp.py): one that is stale, or programs
whose embedded versions are not the tree's, are refused with the command that builds them (scripts/frontend.sh builds
them first). The zip then gets its own stamp, <zip>.stamp: what it was packed from (scripts/frontend.sh verify).
Options for builds other than the shipping one:
  --unchecked        packs out/ as it is, without those checks and without the zip's stamp (the host tests, which pack
                     whatever out/ holds); PaperPlane's tools/make_image.sh refuses such a folder
  --no-assets        without RetroArch's assets
  --no-art-book-next without the Art Book Next theme (non-commercial): Settings > Theme then skips it, and a saved
                     Art Book Next shows Hangar - List
  --no-pixel         without the Pixel theme (Pixel theme's console icons: from Pixel Perfect, permission requested),
                     the same way
  --no-noncommercial without any non-commercial part (both themes and NONCOMMERCIAL_CORES) and without
                     NONCOMMERCIAL.txt"""
import argparse
import hashlib
import json
import os
import shutil
import struct
import sys
import tarfile
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from systems_list import chip_systems, system_folders  # noqa: E402  the chips' lists (src/core/systems.h)
import render_frontend  # noqa: E402  the chip's files from frontend/templates
import buildstamp  # noqa: E402  the stamps of what is packed
import stage_packages  # noqa: E402  RetroArch and the cores: PaperPlane's packages
import build_previews  # noqa: E402  the theme picker's previews
import lang_mo  # noqa: E402  the menu's catalogues

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# The cores' order in a zip, fixed so that the same cores give the same zip (stage_packages.CORES); which cores go in
# is the chip's list of systems (src/core/systems.h, cores_of).
CORE_ORDER = stage_packages.CORE_ORDER


def cores_of(chip):
    """The core files of the chip's systems, in CORE_ORDER."""
    try:
        return stage_packages.cores_of(chip)
    except stage_packages.StageError as exc:
        sys.exit(f"make_frontend: {exc}")


# PaperPlane/retroarch-files: where RetroArch's online updater puts what it downloads (retroarch.cfg).
OTHER_DIRS = ["Bios", "Bios/amiga", "Saves", "States", "Screenshots", "PaperPlane", "PaperPlane/logs", "PaperPlane/retroarch-files"]


def game_dirs(chip):
    """The GAMES skeleton: Roms and the chip's system folders (the menu makes any that are missing at its start too)."""
    folders = system_folders()
    return ["Roms"] + ["Roms/" + folders[s] for s in chip_systems(chip)] + OTHER_DIRS


ROOT_PATH = "/frontend/paperplane"  # where the zip's files go on the root (frontend.json root_path)


def case_clashes(paths):
    """The files and folders of paths (on the root) whose names differ only in case: PaperPlane's builder stages the
    root on the build host, where they would be one, before it makes the case-sensitive ext4 image."""
    seen, clash = {}, set()
    for path in paths:
        parts = path.replace(os.sep, "/").split("/")
        for i in range(1, len(parts) + 1):
            name = "/".join(parts[:i])
            first = seen.setdefault(name.lower(), name)
            if first != name:
                clash.add(f"{first} and {name}")
    return sorted(clash)


# The games' shader files, every chip's: frontend/shared/shaders, packed under shaders/ (/frontend/paperplane/shaders).
# Each packed core gets its preset in the folder RetroArch looks in for it, <name>/<name>.glslp beside retroarch.cfg
# (its library_name: stage_packages.CORE_LIBRARY_NAME), pointing to the one preset that names the shader. A core left
# out of the folder (--no-noncommercial) has none.
SHADER_DIR = os.path.join("frontend", "shared", "shaders")
SHADER_PRESET = b'#reference "../shaders/paperplane-default.glslp"\n'


def shader_files():
    """{zip name: source path} of SHADER_DIR's files, in name order."""
    files = {}
    for d, _, names in sorted(os.walk(os.path.join(ROOT, SHADER_DIR))):
        for n in sorted(names):
            if n in buildstamp.SKIP:  # the host's own files
                continue
            rel = os.path.relpath(os.path.join(d, n), os.path.join(ROOT, SHADER_DIR))
            files["shaders/" + rel.replace(os.sep, "/")] = os.path.join(SHADER_DIR, rel)
    return files


def core_presets(cores):
    """{zip name: text} of each core's shader preset (SHADER_PRESET), in the cores' order."""
    missing = [c for c in cores if c not in stage_packages.CORE_LIBRARY_NAME]
    if missing:
        sys.exit(f"make_frontend: {', '.join(missing)}: no name in scripts/stage_packages.py CORE_LIBRARY_NAME")
    names = [stage_packages.CORE_LIBRARY_NAME[c] for c in cores]
    return {f"{n}/{n}.glslp": SHADER_PRESET for n in names}


# The overlay files every chip's folder has, kept in frontend/shared/overlay (PaperPlane's
# tools/build_busybox_h700.sh reads that folder whole for its start-up test): start.sh (one for every chip:
# PaperPlane's frontend slot, no library path; the RK3326's /bin/busybox-boot is the builder's link to the full
# BusyBox), the Ports' RetroArch wrapper at /usr/bin/retroarch and its settings, the PortMaster installer, the ports'
# ln (first on a port's PATH: src/features/ports.c PORTS_PATH), the launcher of standalone PPSSPP
# (src/features/psp_sa.h) and the PICO-8 installer (src/features/pico8.h).
SHARED_DIR = os.path.join("frontend", "shared", "overlay")
SHARED = ["frontend/paperplane/start.sh", "frontend/paperplane/pm-install.py", "frontend/paperplane/retroarch-ports.cfg",
          "usr/bin/retroarch", "frontend/paperplane/ports-bin/ln", "frontend/paperplane/run-ppsspp.sh",
          "frontend/paperplane/pico8-install.py"]

CHIPS = {
    "rk3326": {
        "out": "out/frontend-rk3326", "zip": "paperplane-menu-rk3326.zip",
        "binary": "out/device/pp-menu", "media": "out/device/pp-media", "themec": "out/device/ppthemec",
        "scrape": "out/device/pp-scrape",
        "raproxy": "out/device/pp-raproxy",
        "romm": "out/device/pp-romm",
        "retroarch": "out/retroarch", "cores": "out/cores",
        "overlay": None,
        "headers": ["src/chip/rk3326/kernel_rk3326_mainline.h", "src/chip/mainline/kernel_mainline.h"],
        "build": {"menu": "sh scripts/build_menu.sh", "media": "sh scripts/build_media.sh",
                  "packages": "python3 -I scripts/stage_packages.py --platform rk3326"},
        "status": "Host-checked only: this exact build has not been booted. A10 Mini V4 and R36S on Linux 7.2: the menu, "
                  "RetroArch and {cores} cores; needs a PaperPlane image with its library set, Mesa and the 7.2 modules. "
                  "Some cores are non-commercial (NONCOMMERCIAL.txt).",
        "devices": {},
    },
    "h700": {
        "out": "out/frontend-h700", "zip": "paperplane-menu-h700.zip",
        "binary": "out/device-h700/pp-menu", "media": "out/device-h700/pp-media", "themec": "out/device-h700/ppthemec",
        "scrape": "out/device-h700/pp-scrape",
        "raproxy": "out/device-h700/pp-raproxy",
        "romm": "out/device-h700/pp-romm",
        "retroarch": "out/h700-retroarch", "cores": "out/h700-cores",
        "overlay": "frontend/h700/overlay",
        "headers": ["src/chip/h700/kernel_h700_mainline.h", "src/chip/mainline/kernel_mainline.h"],
        "build": {"menu": "PLATFORM=h700 sh scripts/build_menu.sh", "media": "PLATFORM=h700 sh scripts/build_media.sh",
                  "packages": "python3 -I scripts/stage_packages.py --platform h700"},
        "status": "Host-checked only: this exact build has not been booted. {model}: the menu, RetroArch and {cores} "
                  "cores; needs a PaperPlane image with its library set, Mesa and the GPU modules. Some cores are "
                  "non-commercial (NONCOMMERCIAL.txt).",
        "model": "RG SP",
        # --device: an H700 model other than the RG SP: its folder and its GAMES README (the menu binary is the same: the
        # device's capabilities come from PaperPlane's device facts at run time).
        "devices": {"rg34xx": {"out": "out/frontend-h700-rg34xx",
                               "model": "RG34XX"},
                    "rg40xxh": {"out": "out/frontend-h700-rg40xxh",
                                "model": "RG40XXH"},
                    "rg35xx-plus": {"out": "out/frontend-h700-rg35xx-plus",
                                    "model": "RG35XX Plus"},
                    "rg35xx-sp": {"out": "out/frontend-h700-rg35xx-sp",
                                  "model": "RG35XX SP"},
                    "rg40xxv": {"out": "out/frontend-h700-rg40xxv",
                                "model": "RG40XX V"},
                    "rgcubexx": {"out": "out/frontend-h700-rgcubexx",
                                 "model": "RG CubeXX"},
                    "rg35xx-h": {"out": "out/frontend-h700-rg35xx-h",
                                 "model": "RG35XX H"},
                    "rg35xx-pro": {"out": "out/frontend-h700-rg35xx-pro",
                                   "model": "RG35XX Pro"},
                    "rg34xx-sp": {"out": "out/frontend-h700-rg34xx-sp",
                                  "model": "RG34XX SP"},
                    "rg28xx": {"out": "out/frontend-h700-rg28xx",
                               "model": "RG28XX"}},
    },
}
# bin/ppthemec: the theme converter (tools/themec), for community themes (/frontend/paperplane/bin/ppthemec).
# bin/pp-scrape: the scraper (src/scrape/pp_scrape.c), Settings > Apps > Scraper (/frontend/paperplane/bin/pp-scrape).
# bin/pp-raproxy: RetroAchievements' helper (src/raproxy/pp_raproxy.c), Settings > Apps > RetroAchievements.
# bin/pp-romm: the RomM downloader (src/romm/pp_romm.c), Settings > Apps > RomM.
EXECUTABLE = ("pp-menu", "pp-media", "retroarch", "bin/ppthemec", "bin/pp-scrape", "bin/pp-raproxy", "bin/pp-romm")


def aarch64_elf_bytes(head):
    """aarch64_elf for a file's first bytes."""
    if len(head) < 64 or head[:4] != b"\x7fELF" or head[4] != 2 or head[5] != 1:
        return None
    e_type, e_machine = struct.unpack_from("<HH", head, 16)
    if e_machine != 183:
        return None
    return "exec" if e_type == 2 else "dyn" if e_type == 3 else None


# The carousel themes: each one's folder, beside the menu and apart from it (its own licences, README.txt in it). Made
# by scripts/build_theme.py into out/theme/<name>; only files whose SHA-256 is pinned in themes/<name>.json go in.
THEME_ARC = "themes/"
# The theme picker's previews (src/features/theme_picker.h PP_PREVIEW_DIR).
PREVIEW_ARC = "theme-previews/"
# The menu's catalogues (src/core/lang.h PP_LANG_DIR), from lang/*.po (scripts/lang_mo.py).
LANG_ARC = "lang/"
# The Chinese glyphs (src/core/cjk.h PP_CJK_FONT), made by scripts/build_cjk.py, beside the menu and apart from it with
# their licence (SIL OFL 1.1); only the output pinned in fonts/cjk-sc.json goes in. The cell fonts' glyph files (src/core/cellfont.h),
# made by scripts/build_fonts.py, beside them, each with its licence; only the outputs pinned in fonts/cellfonts.json go
# in.
FONT_ARC = "fonts/"


def cjk_files():
    """{zip name: source path} of the Chinese glyph file, checked against its pin, and its licence."""
    from build_cjk import OUT as CJK_OUT, PINS as CJK_PINS
    with open(CJK_PINS) as fh:
        want = json.load(fh)["output"]
    if not os.path.isfile(CJK_OUT):
        sys.exit(f"make_frontend: missing {CJK_OUT}: python3 -I scripts/build_cjk.py")
    with open(CJK_OUT, "rb") as fh:
        if hashlib.sha256(fh.read()).hexdigest() != want:
            sys.exit(f"make_frontend: {CJK_OUT} is not as pinned in fonts/cjk-sc.json")
    return {FONT_ARC + "cjk-sc.bin": os.path.relpath(CJK_OUT, ROOT), FONT_ARC + "OFL-NotoSansSC.txt": "fonts/OFL-NotoSansSC.txt"}


def cell_font_files():
    """{zip name: source path} of the cell fonts' glyph files (src/core/cellfont.h PP_FONT_DIR), each checked against
    its pin, each followed by its licence."""
    from build_fonts import FONTS, OUT_DIR as FONTS_OUT, PINS as FONTS_PINS
    with open(FONTS_PINS) as fh:
        pins = json.load(fh)["fonts"]
    files = {}
    for name, f in FONTS.items():
        path = os.path.join(FONTS_OUT, f["file"])
        if not os.path.isfile(path):
            sys.exit(f"make_frontend: missing {path}: python3 -I scripts/build_fonts.py")
        with open(path, "rb") as fh:
            if hashlib.sha256(fh.read()).hexdigest() != pins[name]["output"]:
                sys.exit(f"make_frontend: {path} is not as pinned in fonts/cellfonts.json")
        files[FONT_ARC + f["file"]] = os.path.relpath(path, ROOT)
        for lic in f["licence"]:
            files[FONT_ARC + os.path.basename(lic)] = lic
    return files


def theme_files(platform, name):
    """{zip name: source path} of the platform's files of the carousel theme name, each checked against its pin."""
    from build_theme import THEMES
    theme = THEMES[name]
    with open(theme.pins) as fh:
        pins = json.load(fh)["outputs"]
    files = {}
    for rel in theme.files_for(platform):
        path = os.path.join(theme.out, rel)
        if not os.path.isfile(path):
            sys.exit(f"make_frontend: missing {path}: python3 -I scripts/build_theme.py")
        with open(path, "rb") as fh:
            if hashlib.sha256(fh.read()).hexdigest() != pins.get(rel):
                sys.exit(f"make_frontend: {path} is not as pinned in themes/{name}.json")
        files[f"{THEME_ARC}{name}/{rel}"] = os.path.relpath(path, ROOT)
    return files


# The non-commercial parts go in the default images, with a clear note, and one switch
# leaves them all out (--no-noncommercial; scripts/frontend.sh PP_NONCOMMERCIAL=0). Each with the reason
# (THIRD_PARTY.md). Without one of these cores its systems show "No core for this system" at a launch.
NONCOMMERCIAL_CORES = {
    "snes9x_libretro.so": "the Snes9x core: its licence allows non-commercial use only",
    "picodrive_libretro.so": "the PicoDrive core: its licence forbids sale and commercial use",
    "fbneo_libretro.so": "the FinalBurn Neo core: its licence allows non-commercial use only, and no asking for "
                         "donations for a project that uses it",
    "parallel_n64_libretro.so": "the ParaLLEl N64 core: its Angrylion RDP has no licence, so it is treated as "
                                "non-commercial",
    "puae2021_libretro.so": "the PUAE 2021 core: it holds WHDLoad, whose licence allows non-commercial use only, and "
                            "Amiga system files with no licence of their own",
}
NONCOMMERCIAL_THEMES = {
    "art-book-next": "the Art Book Next theme (themes/art-book-next/, and its preview in theme-previews/): its art is "
                     "CC BY-NC-SA 2.0",
    "pixel": "Pixel theme's console icons: from Pixel Perfect, permission requested.",
}
# The note, in the zip beside the menu (/frontend/paperplane/NONCOMMERCIAL.txt on the image) when anything above is packed.
NONCOMMERCIAL_NOTE = "NONCOMMERCIAL.txt"


def noncommercial_note(parts):
    """The note's text for the parts packed (their reasons, in order)."""
    return ("Non-commercial parts\n\n"
            "These parts of this image may be used and shared, but not sold or used commercially:\n"
            + "".join(f"- {p}\n" for p in parts)
            + "\nAn image without them is built with PP_NONCOMMERCIAL=0 (paperplane-menu, scripts/frontend.sh).\n")


def aarch64_elf(path):
    """'exec' for an AArch64 executable (ET_EXEC), 'dyn' for a PIE or a shared object (ET_DYN),
    None for anything that is not a 64-bit little-endian AArch64 ELF."""
    with open(path, "rb") as fh:
        return aarch64_elf_bytes(fh.read(64))


def sha_file(path):
    with open(path, "rb") as fh:
        return hashlib.sha256(fh.read()).hexdigest()


def pack(chip, args, cfg=None, pins=None):
    """The chip's folder from args (argparse's names); cfg: CHIPS[chip], or a copy with other paths (tests); pins:
    {"retroarch": sha256, "cores/<file>": sha256} in place of PaperPlane's locks (tests). With the chip's own paths and
    without args.unchecked, what it takes from out/ is checked against the stamps first and the zip is stamped."""
    checked = cfg is None and not getattr(args, "unchecked", False)
    c = dict(cfg or CHIPS[chip])
    model = c.get("model", "")
    if args.device:
        c.update(c["devices"][args.device])
        model = c["model"]
    out = os.path.join(ROOT, c["out"])

    def fail(msg):
        sys.stderr.write(f"make_frontend: {msg}\n")
        sys.exit(1)

    def check_elf(path):
        """A static AArch64 executable: ELF64, little-endian, EM_AARCH64, no PT_INTERP."""
        with open(path, "rb") as fh:
            data = fh.read()
        if data[:4] != b"\x7fELF" or data[4] != 2 or data[5] != 1:
            fail(f"{path}: not a 64-bit little-endian ELF")
        e_type, e_machine = struct.unpack_from("<HH", data, 16)
        if e_type != 2 or e_machine != 183:
            fail(f"{path}: not an AArch64 executable (type {e_type}, machine {e_machine})")
        phoff, = struct.unpack_from("<Q", data, 32)
        phentsize, phnum = struct.unpack_from("<HH", data, 54)
        for i in range(phnum):
            if struct.unpack_from("<I", data, phoff + i * phentsize)[0] == 3:
                fail(f"{path}: dynamically linked (has PT_INTERP)")
    for h in c["headers"]:
        with open(os.path.join(ROOT, h)) as fh:
            if "UNVERIFIED" in fh.read():
                fail(f"{h} has facts marked UNVERIFIED: not packed until they are read on the device")
    for key in ("binary", "media", "themec", "scrape", "romm"):
        path = os.path.join(ROOT, c[key])
        if not os.path.isfile(path):
            fail(f"missing {path}: {c['build']['media' if key == 'media' else 'menu']}")
        check_elf(path)  # static: no library on the root
    no_nc = getattr(args, "no_noncommercial", False)
    without = buildstamp.themes_without({"no_noncommercial": no_nc, "no_art_book_next": getattr(args, "no_art_book_next", False),
                                         "no_pixel": getattr(args, "no_pixel", False)})
    if checked:
        bad = buildstamp.problems(buildstamp.frontend_outputs(chip, args.no_assets), without)
        bad += buildstamp.skew_files([("pp-menu", c["binary"]), ("pp-media", c["media"]), ("bin/ppthemec", c["themec"]),
                                      ("bin/pp-scrape", c["scrape"]),
                                      ("bin/pp-raproxy", c["raproxy"]), ("bin/pp-romm", c["romm"])])
        if bad:
            fail("not packed:\n  " + "\n  ".join(bad) + "\n(scripts/frontend.sh build none builds every stale part "
                 "first)")
    cores = cores_of(chip)
    if no_nc:
        cores = [n for n in cores if n not in NONCOMMERCIAL_CORES]
    ra_dir = c["retroarch"]
    files = {"pp-menu": c["binary"], "pp-media": c["media"], "retroarch": os.path.join(ra_dir, "retroarch"),
             "retroarch-defaults.cfg": os.path.join(ra_dir, "retroarch-defaults.cfg"), "bin/ppthemec": c["themec"],
             "bin/pp-scrape": c["scrape"], "bin/pp-raproxy": c["raproxy"], "bin/pp-romm": c["romm"]}
    files.update({"cores/" + n: os.path.join(c["cores"], n) for n in cores})
    files.update(shader_files())
    if not args.no_assets:
        top = os.path.join(ROOT, "out", "assets")
        if not os.path.isdir(top):
            fail(f"missing {top}: python3 -I scripts/stage_assets.py (or --no-assets)")
        for d, _, names in sorted(os.walk(top)):
            for n in sorted(names):
                if n in buildstamp.SKIP:  # the host's own files: not in the folder's stamp, not packed
                    continue
                rel = os.path.relpath(os.path.join(d, n), top)
                files["assets/" + rel] = os.path.join("out", "assets", rel)
    files.update(cjk_files())
    files.update(cell_font_files())
    themes = [t for t in build_previews.CAROUSEL if t not in without]
    for t in themes:
        files.update(theme_files(chip, t))
    nc_parts = [NONCOMMERCIAL_CORES[n] for n in cores if n in NONCOMMERCIAL_CORES] + [NONCOMMERCIAL_THEMES[t] for t in themes
                                                                                        if t in NONCOMMERCIAL_THEMES]
    made = core_presets(cores)  # written into the zip here
    if nc_parts:
        made[NONCOMMERCIAL_NOTE] = noncommercial_note(nc_parts).encode()
    # The layout check's strings for the converter on the device (ppthemec --strings): every system's name and the
    # systems page's texts in every language, from the catalogues (build_theme.strings_text).
    import build_theme
    made[build_theme.STRINGS_ARC] = build_theme.strings_text().encode()
    executable = set(EXECUTABLE)  # and the standalone emulators' programs (below)
    # The first start's theme picker's previews (scripts/build_previews.py): one pack per screen size of the frontend's
    # devices, with a carousel theme's when the theme is packed.
    for size in build_previews.SCREENS[chip][args.device]:
        made[f"{PREVIEW_ARC}{size}.pack"] = build_previews.pack_bytes(chip, size, [t for t in build_previews.THEMES if t not in without])
    # The menu's catalogues (src/core/lang.h PP_LANG_DIR): lang/<code>.po, checked against the template, as MO files.
    for code in lang_mo.LANGS:
        try:
            made[f"{LANG_ARC}{code}.mo"] = lang_mo.catalogue(code)
        except (OSError, lang_mo.PoError) as exc:
            fail(f"lang/{code}.po: {exc}")
    # RetroArch and the cores as their locks say, so that a stale RetroArch (an older build, through a link to another
    # checkout) never ships unnoticed: it would lose the resume states. A core without a lock is refused.
    if pins is None:
        try:
            pins = stage_packages.pins(chip)
        except stage_packages.StageError as exc:
            fail(str(exc))
    for arc, src in files.items():
        path = os.path.join(ROOT, src)
        if not os.path.isfile(path):
            hint = f": {c['build']['packages']}" if arc == "retroarch" or arc.startswith("cores/") else ""
            fail(f"missing {path}{hint}")
        if (arc == "retroarch" or arc.startswith("cores/")) and aarch64_elf(path) != "dyn":
            fail(f"{path}: not a dynamic AArch64 ELF (RetroArch and the cores use PaperPlane's libraries)")
        if arc.startswith("cores/") and arc not in pins:
            fail(f"{path} has no lock (PaperPlane's locks/packages/libretro/pins.json)")
        want = pins.get(arc) if arc.startswith("cores/") or arc == "retroarch" else None
        if want and sha_file(path) != want:
            fail(f"{path} is not as its lock says (PaperPlane's locks/packages/"
                 f"{'retroarch' if arc == 'retroarch' else 'libretro'}/pins.json): stage it again "
                 f"({c['build']['packages']})")
    # A core's files for the image's system folder (stage_packages.SYSTEM_FILES), from its archive as its lock says,
    # under system/ (/frontend/paperplane/system). Plain files only.
    for rel, core in stage_packages.system_archives(chip):
        if core not in cores:
            continue
        path, key = os.path.join(ROOT, rel), "system-files/" + os.path.basename(rel)
        if not os.path.isfile(path):
            fail(f"missing {path}: {c['build']['packages']}")
        if key not in pins:
            fail(f"{path} has no lock (PaperPlane's locks/packages/libretro/pins.json)")
        if sha_file(path) != pins[key]:
            fail(f"{path} is not as its lock says (PaperPlane's locks/packages/libretro/pins.json): stage it again "
                 f"({c['build']['packages']})")
        with tarfile.open(path) as t:
            for m in t.getmembers():
                if m.isdir():
                    continue
                if not m.isfile() or m.name.startswith("/") or ".." in m.name.split("/"):
                    fail(f"{path}: {m.name}: not a plain file in a folder of its own")
                made["system/" + m.name] = t.extractfile(m).read()
    # A system's standalone emulator (stage_packages.STANDALONE: PPSSPP's), from its archive as its lock says, under its
    # folder (ppsspp-standalone/: /frontend/paperplane/ppsspp-standalone, the menu's psp_sa.h). Plain files only; its
    # program executable.
    for rel, folder, program in stage_packages.standalone_archives(chip):
        path, key = os.path.join(ROOT, rel), "standalone/" + os.path.basename(rel)
        if not os.path.isfile(path):
            fail(f"missing {path}: {c['build']['packages']}")
        if key not in pins:
            fail(f"{path} has no lock (PaperPlane's locks/packages/ppsspp-standalone/pins.json)")
        if sha_file(path) != pins[key]:
            fail(f"{path} is not as its lock says (PaperPlane's locks/packages/ppsspp-standalone/pins.json): stage it "
                 f"again ({c['build']['packages']})")
        with tarfile.open(path) as t:
            for m in t.getmembers():
                if m.isdir():
                    continue
                if not m.isfile() or m.name.startswith("/") or ".." in m.name.split("/"):
                    fail(f"{path}: {m.name}: not a plain file in a folder of its own")
                made[folder + m.name] = t.extractfile(m).read()
        if program not in made or aarch64_elf_bytes(made[program]) != "dyn":
            fail(f"{path}: no dynamic AArch64 program {program[len(folder):]}")
        executable.add(program)
    # The chip's rendered files (frontend/templates, frontend/chips/<chip>.json): none may also be a chip or shared file.
    try:
        rendered = render_frontend.render(chip, args.device)
    except (render_frontend.RenderError, OSError, ValueError, KeyError) as exc:
        fail(f"frontend/templates: {exc}")
    overlay_src = os.path.join(ROOT, c["overlay"]) if c["overlay"] else None
    for rel in SHARED + [r[len("overlay/"):] for r in rendered if r.startswith("overlay/")]:
        if overlay_src and os.path.exists(os.path.join(overlay_src, rel)):
            fail(f"{c['overlay']}/{rel}: a shared or rendered overlay file has a copy of its own")
    own = []
    if overlay_src:
        for d, _, names in os.walk(overlay_src):
            own += [os.path.relpath(os.path.join(d, n), overlay_src) for n in names if n not in buildstamp.SKIP]
    clash = case_clashes([ROOT_PATH.lstrip("/") + "/" + n for n in list(files) + list(made)] + SHARED + own +
                         [r[len("overlay/"):] for r in rendered if r.startswith("overlay/")])
    if clash:
        fail(f"names that differ only in case, one name to a case-insensitive build host: {'; '.join(clash)}")
    if os.path.exists(out):
        shutil.rmtree(out)
    os.makedirs(os.path.join(out, "release"))
    if overlay_src:
        shutil.copytree(overlay_src, os.path.join(out, "overlay"), ignore=shutil.ignore_patterns(".DS_Store"))
    for rel in SHARED:
        dst = os.path.join(out, "overlay", rel)
        if not os.path.exists(dst):
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            shutil.copy(os.path.join(ROOT, SHARED_DIR, rel), dst)
    for rel, text in rendered.items():
        dst = os.path.join(out, rel)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        with open(dst, "w", encoding="utf-8") as fh:
            fh.write(text)
        os.chmod(dst, 0o644)
    zip_path = os.path.join(out, "release", c["zip"])
    with zipfile.ZipFile(zip_path, "w", zipfile.ZIP_STORED) as z:
        for arc, src in list(files.items()) + list(made.items()):
            info = zipfile.ZipInfo(arc, date_time=(2026, 11, 7, 0, 0, 0))
            binary = arc in executable
            info.external_attr = (0o755 if binary else 0o644) << 16
            if arc in made:
                z.writestr(info, made[arc])
                continue
            with open(os.path.join(ROOT, src), "rb") as fh:
                z.writestr(info, fh.read())
    digest = sha_file(zip_path)
    if checked:
        options = {"platform": chip, "device": args.device, "no_assets": bool(args.no_assets),
                   "no_art_book_next": bool(getattr(args, "no_art_book_next", False)),
                   "no_pixel": bool(getattr(args, "no_pixel", False)), "no_noncommercial": no_nc}
        try:
            base_pins = {"pins": pins, "sources": stage_packages.sources(chip)}
        except (stage_packages.StageError, OSError, KeyError, ValueError) as exc:
            fail(f"RetroArch's and the cores' sources (PaperPlane's packages/): {exc}")
        buildstamp.write_zip_stamp(zip_path, buildstamp.zip_doc(options, base_pins))
    menu_pins = json.load(open(os.path.join(ROOT, "third_party", "pins.json")))["sources"]
    try:
        package_sources = stage_packages.sources(chip)
    except (stage_packages.StageError, OSError, KeyError, ValueError) as exc:
        fail(f"RetroArch's and the cores' sources (PaperPlane's packages/): {exc}")
    spec = {
        "format": 1,
        "comment": f"Generated by scripts/make_frontend.py --platform {chip} from the paperplane-menu repository.",
        "name": "paperplane",
        "build_prefix": "pp",
        "overlay": "overlay",
        "release": {"asset": c["zip"], "cache_path": "release/" + c["zip"], "sha256": digest},
        "zip_prefix": "",
        "root_path": ROOT_PATH,
        "files": list(files) + list(made),
        "game_partition_dirs": game_dirs(chip),
        # Every suspend calls PaperPlane's ppwifi suspend first and resume after (src/core/main.c suspend_cycle), so
        # PaperPlane may turn Wi-Fi on in this image.
        "wifi_sleep_hook": True,
        # Ports (src/features/ports.h): PaperPlane stages PortMaster's userland (bash, Python, SDL2, the loop and squashfs
        # modules); PortMaster itself goes on GAMES (Settings > Install PortMaster, overlay pm-install.py).
        "ports": True,
        # No U-Boot logo: the menu's first frame is the first picture. Off is also PaperPlane's default; said here so
        # the image does not depend on it.
        "logo": "off",
        "image_status": c["status"].format(model=model, cores=len(cores)),
        "licence": "Menu and pp-media: GPL-3.0-or-later; the menu has Project Nayuki's QR Code generator (MIT); "
                   "pp-media links ffmpeg (LGPL-2.1-or-later), zlib and tinyalsa (BSD-3-Clause). RetroArch: GPL-3.0-or-later. "
                   "Cores: various, some non-commercial. See THIRD_PARTY.md. The libraries, Mesa and the "
                   "kernel modules are PaperPlane's (its THIRD_PARTY.md).",
        # What of the image is non-commercial (NONCOMMERCIAL_CORES, the theme), also in NONCOMMERCIAL.txt on it; empty
        # in a build with PP_NONCOMMERCIAL=0.
        "noncommercial": nc_parts,
        # The menu's own sources (third_party/pins.json), then RetroArch's and the cores' (PaperPlane's packages).
        "source": {**{name: {"repo": p["repo"], "commit": p["commit"], "licence": p["licence"]}
                      for name, p in menu_pins.items()}, **package_sources},
    }
    with open(os.path.join(out, "frontend.json"), "w") as fh:
        json.dump(spec, fh, indent=2)
        fh.write("\n")
    print("frontend at", out, "zip sha256", digest)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--unchecked", action="store_true")
    ap.add_argument("--no-assets", action="store_true")
    ap.add_argument("--no-art-book-next", action="store_true")
    ap.add_argument("--no-pixel", action="store_true")
    ap.add_argument("--no-noncommercial", action="store_true")
    ap.add_argument("--platform", choices=sorted(CHIPS), default="rk3326")  # Makefile PLATFORM
    ap.add_argument("--device", choices=sorted(CHIPS["h700"]["devices"]))  # an H700 model other than the RG SP
    args = ap.parse_args()
    if args.device and args.device not in CHIPS[args.platform]["devices"]:
        ap.error(f"--device {args.device} goes with --platform h700")
    pack(args.platform, args)


if __name__ == "__main__":
    main()
