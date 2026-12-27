#!/usr/bin/env python3
"""PLATFORM=h700's frontend folder (scripts/make_frontend.py --platform h700), its start.sh and its RetroArch settings:
what the folder holds, that the same inputs pack the same, that PaperPlane's own loader and staging helpers take it
unchanged and that its ELFs link against PaperPlane's library set and Mesa (with PAPERPLANE_BASE, GAMES_LIBS,
MESA_INSTALL and GLVND_DIR set; skipped otherwise), what start.sh does (with a stand-in for PaperPlane's common.sh),
and that retroarch.cfg's button numbers are joydev's order of the keys in src/chip/h700/kernel_h700_mainline.h.

  PLATFORM=h700 sh scripts/build_menu.sh                 # out/device-h700/pp-menu
  python3 -I scripts/stage_packages.py --platform h700   # out/h700-retroarch, out/h700-cores (PaperPlane's)
  CHIP=h700 sh scripts/make_ra_defaults.sh               # out/h700-retroarch/retroarch-defaults.cfg
  python3 -I scripts/stage_assets.py                     # out/assets
  PAPERPLANE_BASE=/path/to/paperplane python3 -I tests/test_h700_package.py"""
import contextlib
import io
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FOLDER = os.path.join(ROOT, "out", "frontend-h700")
BINARY = os.path.join(ROOT, "out", "device-h700", "pp-menu")
MEDIA_BIN = os.path.join(ROOT, "out", "device-h700", "pp-media")  # PLATFORM=h700 sh scripts/build_media.sh
OVERLAY = os.path.join(ROOT, "frontend", "h700", "overlay")  # the H700's own files: its controller profiles
SHARED_OVERLAY = os.path.join(ROOT, "frontend", "shared", "overlay")  # every chip's (make_frontend.py SHARED)
START = os.path.join(SHARED_OVERLAY, "frontend", "paperplane", "start.sh")
BASE = os.environ.get("PAPERPLANE_BASE")
LIB_TREES = [os.environ.get(k) for k in ("GAMES_LIBS", "MESA_INSTALL", "GLVND_DIR")]
NO_TREES = "set GAMES_LIBS, MESA_INSTALL and GLVND_DIR to PaperPlane's library set, Mesa and glvnd trees"
INPUTS = [os.path.join(ROOT, p) for p in ("out/device-h700/pp-media", "out/h700-retroarch/retroarch", "out/h700-retroarch/retroarch-defaults.cfg",
                                          "out/h700-cores/gpsp_libretro.so", "out/assets")]
sys.dont_write_bytecode = True
sys.path.insert(0, os.path.join(ROOT, "scripts"))
from make_frontend import cores_of  # noqa: E402  the H700's list of systems (src/core/systems.h), in the zip's order
import render_frontend  # noqa: E402  the chips' files from frontend/templates
CORES = cores_of("h700")
# The chips' rendered files (out/frontend-files/<chip>/: retroarch.cfg, retroarch-protected.cfg, etc/asound.conf, the
# GAMES README), as the packer renders them.
FILES = os.path.join(render_frontend.write("h700"), "overlay")
RA_CFG = os.path.join(FILES, "frontend", "paperplane", "retroarch.cfg")
RA_PROTECTED = os.path.join(FILES, "frontend", "paperplane", "retroarch-protected.cfg")
V4_OVERLAY = os.path.join(render_frontend.write("rk3326"), "overlay")  # the RK3326's (the A10 Mini V4, the R36S)


def pack():
    """The folder from whatever out/ holds (--unchecked: these tests read what the packer makes of it; the stamps are
    tests/test_buildstamp.py's)."""
    r = subprocess.run([sys.executable, "-I", os.path.join(ROOT, "scripts", "make_frontend.py"), "--platform", "h700",
                        "--unchecked"], capture_output=True, text=True)
    if r.returncode:
        raise AssertionError(r.stdout + r.stderr)
    return r


def tree_hashes(top):
    out = {}
    for base, _dirs, files in os.walk(top):
        for name in files:
            path = os.path.join(base, name)
            with open(path, "rb") as fh:
                out[os.path.relpath(path, top)] = (hashlib.sha256(fh.read()).hexdigest(), os.stat(path).st_mode & 0o777)
    return out


def cfg(path):
    out = {}
    with open(path) as fh:
        lines = fh.read().split("\n")
    for line in lines:
        m = re.match(r'^([a-z0-9_]+) = "(.*)"$', line.rstrip("\n"))
        if m:
            out[m.group(1)] = m.group(2)
    return out


@unittest.skipUnless(os.path.isfile(BINARY) and all(os.path.exists(p) for p in INPUTS),
                     "build the binary, RetroArch, its defaults, the cores and the assets first")
class TestFolder(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        pack()
        with open(os.path.join(FOLDER, "frontend.json")) as fh:
            cls.spec = json.load(fh)

    def test_no_two_names_differ_only_in_case(self):
        """PaperPlane's builder stages the root on the build host, which may take two names that differ only in case as
        one: the packer refuses them (make_frontend.case_clashes), and the folder has none."""
        import make_frontend as mf
        self.assertEqual(mf.case_clashes(["frontend/paperplane/ppsspp/PPSSPPSDL", "frontend/paperplane/PPSSPP/a.glslp",
                                          "frontend/paperplane/cores/x.so"]),
                         ["frontend/paperplane/ppsspp and frontend/paperplane/PPSSPP"])
        self.assertEqual(mf.case_clashes([mf.ROOT_PATH.lstrip("/") + "/" + f for f in self.spec["files"]]), [])

    def test_what_it_holds(self):
        s = self.spec
        self.assertEqual(s["name"], "paperplane")
        self.assertEqual(s["logo"], "off")
        # The theme converter beside the menu (community themes are built on the device), the scraper and RetroAchievements' helper.
        self.assertEqual(s["files"][:7], ["pp-menu", "pp-media", "retroarch", "retroarch-defaults.cfg", "bin/ppthemec",
                                          "bin/pp-scrape", "bin/pp-raproxy"])
        self.assertEqual(s["files"][7:7 + len(CORES)], ["cores/" + c for c in CORES])
        rest = s["files"][7 + len(CORES):]
        # RetroArch's assets, then the built-in themes' folders with their packs and licences, the converter's layout strings
        # (themes/strings.txt, for themes built on the device) after the note naming the
        # non-commercial parts, then FinalBurn Neo's and PPSSPP's files for the system folder (PaperPlane's packages), then
        # standalone PPSSPP (PaperPlane's ppsspp-standalone.tar, src/features/psp_sa.h).
        shaders = [f for f in rest if f.startswith("shaders/")]
        presets = [f for f in rest if f.endswith(".glslp") and not f.startswith("shaders/")]
        assets = [f for f in rest if f.startswith("assets/")]
        themes = [f for f in rest if f.startswith(("themes/cart/", "themes/art-book-next/", "themes/pixel/"))]
        self.assertEqual(themes, [f for t in ("cart", "art-book-next", "pixel") for f in themes if f.startswith(f"themes/{t}/")])
        system = [f for f in rest if f.startswith("system/PPSSPP/")]
        arcade = ["system/fbneo/hiscore.dat", "system/fbneo/names.txt"]
        standalone = [f for f in rest if f.startswith("ppsspp-standalone/")]
        # The Chinese glyphs and their licence (src/core/cjk.h), then each cell font and its licence (src/core/cellfont.h),
        # after the assets. The theme picker's previews at the RG
        # SP's 720x480 (scripts/build_previews.py SCREENS), after the note, then the menu's catalogues (src/core/lang.h
        # PP_LANG_DIR).
        fonts = ["fonts/cjk-sc.bin", "fonts/OFL-NotoSansSC.txt", "fonts/rounded.bin", "fonts/LICENSE-RoundedMplus.txt",
                 "fonts/recursive.bin", "fonts/OFL-Recursive.txt", "fonts/ubuntu-mono-derivative-paperplane.bin",
                 "fonts/LICENCE-UbuntuFont.txt", "fonts/departure.bin", "fonts/OFL-DepartureMono.txt"]
        # The games' shader files after the cores, and each core's shader preset (TestShaderPresets) first of the files
        # written by the packer.
        self.assertTrue(shaders and presets and assets and themes and system and standalone and
                        rest == shaders + assets + fonts + themes + presets +
                        ["NONCOMMERCIAL.txt", "themes/strings.txt", "theme-previews/720x480.pack", "lang/es.mo",
                         "lang/pt.mo", "lang/zh.mo"] + arcade + system + standalone,
                        rest[:3])
        for f in ("PPSSPPSDL", "LICENSE.TXT", "LICENSE-SDL3.txt", "LICENSE-nanosvg.txt", "assets/font_atlas.zim",
                  "assets/ui_images/images.svg", "assets/shaders/fxaa.fsh"):
            self.assertIn("ppsspp-standalone/" + f, standalone)
        # What the libretro core's system files have is read from there (its patch 0002), never packed twice; no web
        # debugger or upload page, no VR list, no controller database of its own.
        for f in standalone:
            self.assertFalse(re.match(r"ppsspp-standalone/assets/(compat\.ini|knownfuncs\.ini|langregion\.ini|ppge_atlas\.|redump\.csv|"
                                      r"infra-dns\.json|adhoc-servers\.json|lang/|flash0/|debugger/|upload/|compatvr\.ini|"
                                      r"gamecontrollerdb\.txt)", f), f)
        for f in ("compat.ini", "ppge_atlas.zim", "flash0/font/ltn0.pgf", "lang/en_US.ini", "LICENSE.TXT"):
            self.assertIn("system/PPSSPP/" + f, system)
        self.assertFalse([f for f in system if f.startswith("system/PPSSPP/vfpu/")])  # no VFPU table files: the core computes them
        for f in ("theme.txt", "README.txt", "OFL-Mulish.txt", "OFL-ChangaOne.txt", "OFL-NotoSansSC.txt"):
            self.assertIn("themes/art-book-next/" + f, themes)
        for f in ("theme.txt", "README.txt", "OFL-Jersey10.txt", "OFL-VT323.txt", "OFL-NotoSansSC.txt", "720x480.pack",
                  "1024x768.pack"):
            self.assertIn("themes/pixel/" + f, themes)
        for f in ("theme.txt", "README.txt", "OFL-ChangaOne.txt", "OFL-NotoSansSC.txt", "720x480.pack", "1024x768.pack"):
            self.assertIn("themes/cart/" + f, themes)
        self.assertFalse([f for f in themes if f.endswith("/854x480.pack")])  # built and checked, not shipped (no device)
        self.assertIs(s["wifi_sleep_hook"], True)  # Wi-Fi compiled in: ppwifi suspend/resume around every sleep
        self.assertEqual(s["root_path"], "/frontend/paperplane")
        self.assertIn("PaperPlane/retroarch-files", s["game_partition_dirs"])
        self.assertIn("retroarch", s["source"])
        # The media helper's sources, pinned: ffmpeg and tinyalsa (third_party/pins.json).
        self.assertEqual({k: s["source"][k]["licence"][:3] for k in ("ffmpeg", "tinyalsa")}, {"ffmpeg": "LGP", "tinyalsa": "BSD"})
        # Nintendo 64, Dreamcast and PSP: their pins, and their folders after Super Nintendo, 32X and PS.
        self.assertEqual({k: s["source"][k]["commit"][:7] for k in ("parallel_n64", "flycastvl", "ppsspp")},
                         {"parallel_n64": "7c5fcd0", "flycastvl": "4a913e0", "ppsspp": "ad7d299"})
        dirs = s["game_partition_dirs"]
        self.assertEqual(dirs[dirs.index("Roms/snes") + 1], "Roms/n64")
        self.assertEqual(dirs[dirs.index("Roms/sega32x") + 1], "Roms/dreamcast")
        self.assertEqual(dirs[dirs.index("Roms/psx") + 1], "Roms/psp")
        self.assertIn("pp-media", s["licence"])
        self.assertEqual(sorted(tree_hashes(os.path.join(FOLDER, "overlay"))),
                         ["etc/asound.conf"] + sorted("frontend/paperplane/autoconfig/" + p for p in AUTOCONFIG) +
                         ["frontend/paperplane/pm-install.py", "frontend/paperplane/ports-bin/ln",
                          "frontend/paperplane/retroarch-ports.cfg",
                          "frontend/paperplane/retroarch-protected.cfg",
                          "frontend/paperplane/retroarch.cfg", "frontend/paperplane/run-ppsspp.sh",
                          "frontend/paperplane/start.sh", "usr/bin/retroarch"])
        overlay = tree_hashes(os.path.join(FOLDER, "overlay"))
        self.assertEqual(overlay["frontend/paperplane/run-ppsspp.sh"][1], 0o755)  # the launcher (psp_sa.h)
        self.assertEqual(overlay["frontend/paperplane/ports-bin/ln"][1], 0o755)  # first on a port's PATH (ports.c)
        # Ports (src/features/ports.h): PaperPlane stages PortMaster's userland; the Ports folder is on GAMES, last of Roms.
        self.assertIs(s["ports"], True)
        self.assertEqual(dirs[dirs.index("Roms/pico8") + 1], "Roms/ports")
        self.assertEqual(sorted(os.listdir(FOLDER)), ["frontend.json", "games-readme.txt", "overlay", "release"])
        zpath = os.path.join(FOLDER, s["release"]["cache_path"])
        with open(zpath, "rb") as fh:
            self.assertEqual(hashlib.sha256(fh.read()).hexdigest(), s["release"]["sha256"])
        with zipfile.ZipFile(zpath) as z, open(BINARY, "rb") as fh:
            self.assertEqual(z.namelist(), s["files"])
            self.assertEqual(z.read("pp-menu"), fh.read())
            with open(MEDIA_BIN, "rb") as m:  # at /frontend/paperplane/pp-media: PP_MEDIA_HELPER's default
                self.assertEqual(z.read("pp-media"), m.read())
            with open(os.path.join(ROOT, "out", "h700-retroarch", "retroarch"), "rb") as ra:
                self.assertEqual(z.read("retroarch"), ra.read())
            for name in s["files"]:
                mode = 0o755 if name in ("pp-menu", "pp-media", "bin/ppthemec", "bin/pp-scrape", "bin/pp-raproxy", "retroarch", "ppsspp-standalone/PPSSPPSDL") else 0o644
                self.assertEqual((z.getinfo(name).external_attr >> 16) & 0o777, mode, name)

    def test_its_elfs_link_against_paperplanes_libraries_and_mesa(self):
        if not BASE:
            self.skipTest("set PAPERPLANE_BASE to a PaperPlane checkout")
        if not all(LIB_TREES):
            self.skipTest(NO_TREES)
        r = subprocess.run([sys.executable, "-I", os.path.join(ROOT, "tests", "check_frontend.py"), "--package", FOLDER],
                           capture_output=True, text=True, env=dict(os.environ, PAPERPLANE_BASE=BASE))
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        # pp-menu, pp-media, bin/ppthemec, bin/pp-scrape and bin/pp-raproxy static; RetroArch, the cores, standalone PPSSPP's program
        # dynamic.
        dynamic = len(CORES) + 2  # RetroArch and standalone PPSSPP, plus every selected core.
        self.assertIn(f"{dynamic + 5} ELF ({dynamic} dynamic)", r.stdout)

    def test_the_theme_pickers_previews(self):
        """theme-previews/720x480.pack: the five themes' pictures, each a PPIMGZ1 at the picker's size there
        (PP_PICKER_SIZE: 201x134)."""
        import zipfile
        from build_theme import read_pack
        with zipfile.ZipFile(os.path.join(FOLDER, "release", "paperplane-menu-h700.zip")) as z:
            data = z.read("theme-previews/720x480.pack")
        tmp = tempfile.mkdtemp(prefix="pp-h700-previews-")
        try:
            path = os.path.join(tmp, "p.pack")
            with open(path, "wb") as fh:
                fh.write(data)
            items = read_pack(path)
        finally:
            shutil.rmtree(tmp, ignore_errors=True)
        self.assertEqual(list(items), ["cart", "art-book-next", "pixel", "hangar-grid", "hangar-list"])
        for name, b in items.items():
            self.assertEqual(b[:8], b"PPIMGZ1\0", name)
            self.assertEqual(struct.unpack_from("<II", b, 8), (201, 134), name)

    def test_the_same_binary_packs_the_same(self):
        before = tree_hashes(FOLDER)
        pack()
        self.assertEqual(tree_hashes(FOLDER), before)

    def test_retroarch_and_the_cores_as_pinned(self):
        """The packer refuses a RetroArch or a core that is not as PaperPlane's locks say (scripts/stage_packages.py),
        such as a stale RetroArch reached through a link to another checkout."""
        import make_frontend as mf
        tmp = tempfile.mkdtemp(prefix="pp-h700-pins-")
        try:
            cores, ra = os.path.join(tmp, "cores"), os.path.join(tmp, "ra")
            shutil.copytree(os.path.join(ROOT, "out", "h700-cores"), cores)
            shutil.copytree(os.path.join(ROOT, "out", "h700-retroarch"), ra, ignore=shutil.ignore_patterns("rebuild"))
            cfg = dict(mf.CHIPS["h700"], cores=cores, retroarch=ra, out=os.path.join(tmp, "out"))
            args = type("A", (), {"device": None, "no_assets": True})()
            with open(os.path.join(ra, "retroarch"), "ab") as fh:
                fh.write(b"x")
            with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()) as err:
                mf.pack("h700", args, cfg)
            self.assertIn("retroarch is not as its lock says (PaperPlane's locks/packages/retroarch/pins.json)",
                          err.getvalue())
            self.assertFalse(os.path.exists(cfg["out"]))
            shutil.copy(os.path.join(ROOT, "out", "h700-retroarch", "retroarch"), os.path.join(ra, "retroarch"))
            with open(os.path.join(cores, CORES[0]), "ab") as fh:
                fh.write(b"x")
            with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()) as err:
                mf.pack("h700", args, cfg)
            self.assertIn("%s is not as its lock says (PaperPlane's locks/packages/libretro/pins.json)" % CORES[0],
                          err.getvalue())
        finally:
            shutil.rmtree(tmp, ignore_errors=True)

    def test_without_art_book_next(self):
        """--no-art-book-next (frontend.sh PP_ART_BOOK_NEXT=0) and --no-pixel (PP_PIXEL=0): the same folder without that
        theme's files, so the non-commercial art or Pixel's borrowed icons are easy to leave out; the default packs them.
        The note names only the themes packed."""
        import make_frontend as mf
        tmp = tempfile.mkdtemp(prefix="pp-h700-noabn-")
        try:
            listed, notes = {}, {}
            for name, abn, pixel in (("with", False, False), ("no-abn", True, False), ("no-pixel", False, True)):
                cfg = dict(mf.CHIPS["h700"], out=os.path.join(tmp, name))
                args = type("A", (), {"device": None, "no_assets": True, "no_art_book_next": abn, "no_pixel": pixel})()
                with contextlib.redirect_stdout(io.StringIO()):
                    mf.pack("h700", args, cfg)
                with open(os.path.join(tmp, name, "frontend.json")) as fh:
                    listed[name] = json.load(fh)["files"]
                with zipfile.ZipFile(os.path.join(tmp, name, "release", cfg["zip"])) as z:
                    notes[name] = z.read("NONCOMMERCIAL.txt").decode()
            themes = [f for f in listed["with"] if f.startswith("themes/")]
            self.assertIn("themes/art-book-next/theme.txt", themes)
            self.assertIn("themes/pixel/theme.txt", themes)
            for name, word in (("no-abn", "art-book-next"), ("no-pixel", "pixel")):
                self.assertEqual(listed[name], [f for f in listed["with"] if not f.startswith(f"themes/{word}/")])
            self.assertIn("Pixel theme's console icons: from Pixel Perfect, permission requested.", notes["with"])
            self.assertNotIn("Pixel theme", notes["no-pixel"])
            self.assertNotIn("Art Book Next", notes["no-abn"])
        finally:
            shutil.rmtree(tmp, ignore_errors=True)

    def test_without_the_noncommercial_parts(self):
        """The default packs the non-commercial parts with NONCOMMERCIAL.txt naming each;
        --no-noncommercial (frontend.sh PP_NONCOMMERCIAL=0) leaves out Art Book Next and Pixel, those cores and the
        note, and nothing else: Cart (PaperPlane's own art) stays."""
        import make_frontend as mf
        tmp = tempfile.mkdtemp(prefix="pp-h700-nonc-")
        try:
            spec, notes = {}, {}
            for name, off in (("with", False), ("without", True)):
                cfg = dict(mf.CHIPS["h700"], out=os.path.join(tmp, name))
                args = type("A", (), {"device": None, "no_assets": True, "no_art_book_next": False,
                                      "no_noncommercial": off})()
                with contextlib.redirect_stdout(io.StringIO()):
                    mf.pack("h700", args, cfg)
                with open(os.path.join(tmp, name, "frontend.json")) as fh:
                    spec[name] = json.load(fh)
                with zipfile.ZipFile(os.path.join(tmp, name, "release", cfg["zip"])) as z:
                    notes[name] = z.read("NONCOMMERCIAL.txt").decode() if "NONCOMMERCIAL.txt" in z.namelist() else None
            gone = {"cores/" + n for n in mf.NONCOMMERCIAL_CORES} | {"NONCOMMERCIAL.txt"} | set(
                mf.core_presets(mf.NONCOMMERCIAL_CORES)) | {"system/fbneo/hiscore.dat", "system/fbneo/names.txt"}
            self.assertTrue(gone <= set(spec["with"]["files"]))
            self.assertEqual(spec["without"]["files"],
                             [f for f in spec["with"]["files"] if f not in gone and
                              (not f.startswith("themes/") or f == "themes/strings.txt" or f.startswith("themes/cart/"))])
            self.assertEqual(spec["with"]["noncommercial"], list(mf.NONCOMMERCIAL_CORES.values()) + list(mf.NONCOMMERCIAL_THEMES.values()))
            self.assertEqual(spec["without"]["noncommercial"], [])
            self.assertIsNone(notes["without"])
            for part in spec["with"]["noncommercial"]:
                self.assertIn("- " + part + "\n", notes["with"])
            self.assertIn("PP_NONCOMMERCIAL=0", notes["with"])
        finally:
            shutil.rmtree(tmp, ignore_errors=True)

    @unittest.skipUnless(BASE, "set PAPERPLANE_BASE to a PaperPlane checkout")
    @unittest.skipUnless(all(LIB_TREES), NO_TREES)
    def test_paperplanes_loader_takes_it(self):
        sys.path.insert(0, BASE)  # PaperPlane's image builder: image/common.py, image/boot/
        from image import common as c
        spec, folder = c.load_frontend(FOLDER)
        self.assertEqual(os.path.realpath(folder), os.path.realpath(FOLDER))
        self.assertEqual(spec["logo"], "off")
        self.assertEqual(c.check_game_dirs(spec["game_partition_dirs"]), spec["game_partition_dirs"])
        stage = tempfile.mkdtemp(prefix="pp-h700-stage-")
        try:
            c.copy_overlay(stage, os.path.join(folder, spec["overlay"]))
            hashes = c.stage_frontend_release(stage, spec, folder)
            menu = os.path.join(stage, "frontend", "paperplane", "pp-menu")
            with open(menu, "rb") as fh, open(BINARY, "rb") as orig:
                self.assertEqual(fh.read(), orig.read())
            self.assertEqual(os.stat(menu).st_mode & 0o777, 0o755)
            self.assertEqual(set(hashes), set(spec["files"]))
            self.assertEqual(os.stat(os.path.join(stage, "frontend", "paperplane", "start.sh")).st_mode & 0o777, 0o755)
            # The ports' RetroArch (PortMaster's raloc=/usr/bin): a script, executable; its settings file, data.
            self.assertEqual(os.stat(os.path.join(stage, "usr", "bin", "retroarch")).st_mode & 0o777, 0o755)
            self.assertEqual(os.stat(os.path.join(stage, "frontend", "paperplane", "retroarch-ports.cfg")).st_mode & 0o777, 0o644)
            # The folder's ELF files, read as PaperPlane reads them (its tools/elf_deps.py): all AArch64, none a
            # library.
            import elf_deps
            home = os.path.join(stage, spec["root_path"].lstrip("/"))
            elfs = {rel: elf_deps.parse_file(os.path.join(home, rel)) for rel in spec["files"]}
            elfs = {rel: info for rel, info in elfs.items() if info is not None}
            self.assertEqual(set(elfs), {"pp-menu", "pp-media", "bin/ppthemec", "bin/pp-scrape", "bin/pp-raproxy", "retroarch", "ppsspp-standalone/PPSSPPSDL"} |
                             {"cores/" + c for c in CORES})
            self.assertEqual(os.stat(os.path.join(home, "ppsspp-standalone", "PPSSPPSDL")).st_mode & 0o777, 0o755)
            # RetroArch's preset folder for its PPSSPP core and standalone PPSSPP's: two folders, as named, on any host.
            self.assertTrue({"PPSSPP", "ppsspp-standalone"} <= set(os.listdir(home)))
            self.assertEqual(os.listdir(os.path.join(home, "PPSSPP")), ["PPSSPP.glslp"])
            self.assertEqual({info.get("machine") for info in elfs.values()}, {"AArch64"})
            self.assertEqual([rel for rel in spec["files"] if "/lib/" in rel], [])
            # The builder's library set and Mesa, as its --libs stages them, with glvnd's set when PaperPlane has it
            # (Mesa built with glvnd: RetroArch's libEGL.so.1 and libGLESv2.so.2 are glvnd's).
            refs = [LIB_TREES[0], LIB_TREES[1], os.path.join(LIB_TREES[2], "root")]
            for ref in refs:
                shutil.copytree(ref, stage, symlinks=True, dirs_exist_ok=True)
            image = os.path.join(stage, "..", os.path.basename(stage) + ".img")  # a stand-in: only its presence is read
            with open(image, "wb") as fh:
                fh.write(b"\0" * 512)
            check = [sys.executable, "-I", os.path.join(ROOT, "tests", "check_frontend.py"), "--folder", FOLDER, image, stage]
            r = subprocess.run(check, capture_output=True, text=True)  # no /bin/busybox-boot in this stand-in root
            self.assertEqual(r.returncode, 1, r.stdout + r.stderr)
            self.assertIn("its interpreter /bin/busybox-boot is not on the root", r.stdout)
            os.makedirs(os.path.join(stage, "bin"))
            with open(os.path.join(stage, "bin", "busybox-boot"), "wb") as fh:  # PaperPlane's, a stand-in
                fh.write(b"\x7fELF")
            r = subprocess.run(check, capture_output=True, text=True)
            os.remove(image)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        finally:
            shutil.rmtree(stage, ignore_errors=True)


@unittest.skipUnless(os.path.isfile(BINARY) and all(os.path.exists(p) for p in INPUTS),
                     "build the binary, RetroArch, its defaults, the cores and the assets first")
class TestShaderPresets(unittest.TestCase):
    """The games' picture: sharp-bilinear-simple through RetroArch's own preset search, for every packed core and only
    those. RetroArch looks for <folder of retroarch.cfg>/<core name>/<core name>.glslp (after GAMES' config folder) and
    reads its #reference lines, each relative to the file it is in (RetroArch 1.22.2 gfx/video_shader_parse.c)."""

    @classmethod
    def setUpClass(cls):
        pack()
        with open(os.path.join(FOLDER, "frontend.json")) as fh:
            spec = json.load(fh)
        with zipfile.ZipFile(os.path.join(FOLDER, "release", spec["release"]["asset"])) as z:
            cls.zip = {n: z.read(n) for n in z.namelist() if n.endswith((".glslp", ".glsl"))}

    def resolve(self, name):
        """The preset a chain of #reference lines from name ends at (one with shader0), and its text."""
        seen = []
        while True:
            self.assertIn(name, self.zip, seen)
            seen.append(name)
            self.assertLess(len(seen), 16, seen)  # RetroArch's SHADER_MAX_REFERENCE_DEPTH
            text = self.zip[name].decode()
            ref = re.search(r'^#reference "([^"]+)"$', text, re.M)
            if not ref:
                return name, text
            name = os.path.normpath(os.path.join(os.path.dirname(name), ref.group(1))).replace(os.sep, "/")

    def test_every_packed_core_has_its_preset_and_no_other(self):
        sys.path.insert(0, os.path.join(ROOT, "scripts"))
        import stage_packages
        names = [stage_packages.CORE_LIBRARY_NAME[c] for c in CORES]
        presets = sorted(n for n in self.zip if not n.startswith("shaders/") and n.endswith(".glslp"))
        self.assertEqual(presets, sorted(f"{n}/{n}.glslp" for n in names))
        for n in presets:
            # One line, the shared preset: changing the shader is a change to that one file.
            self.assertEqual(self.zip[n], b'#reference "../shaders/paperplane-default.glslp"\n', n)
            end, text = self.resolve(n)
            self.assertEqual(end, "shaders/interpolation/sharp-bilinear-simple.glslp", n)
            values = dict(re.findall(r'^(\w+) = (\S+)$', text, re.M))
            self.assertEqual(values, {"shaders": "1", "shader0": "shaders/sharp-bilinear-simple.glsl",
                                      "filter_linear0": "true"})
            shader = "shaders/interpolation/shaders/sharp-bilinear-simple.glsl"
            self.assertIn(shader, self.zip)
            self.assertIn(b"Author: rsn8887 (based on TheMaister)", self.zip[shader])

    def test_retroarch_settings(self):
        """Every chip: the shader on (retroarch.cfg), the hardware filter, integer scaling and the core's aspect as
        before; Ports without it (retroarch-ports.cfg, read after retroarch.cfg by their RetroArch); RetroAchievements'
        challenge indicators off."""
        for overlay in (FILES, V4_OVERLAY):
            c = cfg(os.path.join(overlay, "frontend", "paperplane", "retroarch.cfg"))
            self.assertEqual((c["video_shader_enable"], c["auto_shaders_enable"], c["video_smooth"],
                              c["video_scale_integer"], c["video_aspect_ratio_auto"], c["video_driver"]),
                             ("true", "true", "false", "false", "true", "gl"), overlay)
            self.assertEqual(c["cheevos_challenge_indicators"], "false", overlay)
        ports = cfg(os.path.join(SHARED_OVERLAY, "frontend", "paperplane", "retroarch-ports.cfg"))
        self.assertEqual(ports["video_shader_enable"], "false")


class TestStart(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="pp-h700-start-")
        self.dir = os.path.join(self.tmp, "fe")
        self.lib = os.path.join(self.tmp, "lib")
        self.games = os.path.join(self.tmp, "games")
        self.run_dir = os.path.join(self.tmp, "run")
        for d in (self.dir, self.lib, self.games, self.run_dir):
            os.makedirs(d)
        with open(os.path.join(self.lib, "common.sh"), "w") as fh:
            fh.write('note() { printf "%s\\n" "$*" >>"$PAPERPLANE_RUN/notes"; }\n'
                     'mount_games() { return 0; }\n'
                     'uptime_now() { UPTIME_NOW=12.34; }\n')
        with open(os.path.join(self.run_dir, "frontend.log"), "w") as fh:
            fh.write("100 first_frame\n")
        self.cmdline = os.path.join(self.tmp, "cmdline")
        with open(self.cmdline, "w") as fh:
            fh.write("root=/dev/mmcblk0p2 ro frontend=paperplane\n")

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def menu(self, path, body):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w") as fh:
            fh.write("#!/bin/sh\n" + body + "\n")
        os.chmod(path, 0o755)

    def run_start(self):
        env = dict(os.environ, PAPERPLANE_FRONTEND_FOLDER=self.dir, PAPERPLANE_LIB=self.lib, PAPERPLANE_GAMES=self.games,
                   PAPERPLANE_RUN=self.run_dir, PAPERPLANE_BUILD_ID="pp-test", PP_CMDLINE=self.cmdline)
        env.pop("LD_LIBRARY_PATH", None)
        return subprocess.run(["sh", START], env=env, capture_output=True, text=True)

    def test_the_environment_for_games(self):
        """What RetroArch inherits: gpSP's MALLOC_ARENA_MAX as on the V4, no shader cache, no disk
        cache object at all (its seed would wait for the kernel's random pool: start.sh), and no
        LD_LIBRARY_PATH (PaperPlane's libraries are at Debian's paths)."""
        self.menu(os.path.join(self.dir, "pp-menu"),
                  'printf "[%s][%s][%s][%s]" "$LD_LIBRARY_PATH" "$MALLOC_ARENA_MAX" "$MESA_SHADER_CACHE_DISABLE" '
                  '"$MESA_DISK_CACHE_MULTI_FILE"')
        r = self.run_start()
        self.assertEqual((r.returncode, r.stdout), (0, "[][1][true][false]"))
        self.assertFalse(os.path.exists(os.path.join(self.games, "PaperPlane")))

    def test_cannot_start_passes_78(self):
        self.menu(os.path.join(self.dir, "pp-menu"), "exit 78")
        self.assertEqual(self.run_start().returncode, 78)

    def test_a_crash_is_logged_on_games(self):
        self.menu(os.path.join(self.dir, "pp-menu"), "exit 139")
        r = self.run_start()
        self.assertEqual(r.returncode, 139)
        with open(os.path.join(self.games, "PaperPlane", "logs", "menu-crashes.txt")) as fh:
            self.assertEqual(fh.read(), "uptime=12.34 rc=139 build=pp-test\n100 first_frame\n")

    def test_the_small_busybox_runs_it(self):
        """PaperPlane's /bin/busybox-boot (sh, mount, mkdir, stty, mkfifo, sleep, rm, setsid and
        ash's builtins). Before the menu, start.sh runs only builtins and functions of PaperPlane's
        common.sh whose commands are in that list; anything after the menu may go through PATH."""
        with open(START) as fh:
            lines = fh.read().split("\n")
        self.assertEqual(lines[0], "#!/bin/busybox-boot sh")
        before = lines[1:lines.index('"$menu"')]
        words = set()
        for line in before:
            line = line.split("#")[0].strip()
            if not line or line in ("esac", ";;", "fi"):
                continue
            if line.endswith(")"):  # a case pattern
                continue
            first = line.split()[0]
            if "=" in first:  # an assignment, perhaps with a redirection
                continue
            if first in ("if", "then"):
                first = line.split()[1]
            words.add(first.rstrip(";"))
        builtins = {"read", "case", ".", "[", "test", "printf", "exit", "local", "return", "export"}
        common_sh = {"mount_games", "note"}  # their commands: read, [, printf, mount (common.sh:93-160)
        self.assertEqual(words - builtins - common_sh, set(), words)

    def test_pp_dev_takes_the_menu_from_games(self):
        self.menu(os.path.join(self.dir, "pp-menu"), "echo root")
        self.menu(os.path.join(self.games, "PaperPlane", "dev", "pp-menu"), "echo dev")
        self.assertEqual(self.run_start().stdout, "root\n")
        with open(self.cmdline, "w") as fh:
            fh.write("root=/dev/mmcblk0p2 frontend=paperplane pp_dev=1\n")
        self.assertEqual(self.run_start().stdout, "dev\n")

    def test_pp_dev_takes_retroarch_and_its_settings_from_games(self):
        dev = os.path.join(self.games, "PaperPlane", "dev")
        self.menu(os.path.join(self.dir, "pp-menu"), 'printf "%s|%s|%s|%s" "$PP_RETROARCH" "$PP_RETROARCH_CFG" '
                  '"$PP_RETROARCH_PROTECTED" "$PP_RETROARCH_DEFAULTS"')
        for n in ("retroarch", "retroarch.cfg", "retroarch-protected.cfg", "retroarch-defaults.cfg"):
            self.menu(os.path.join(dev, n), "")
        self.assertEqual(self.run_start().stdout, "|||")
        with open(self.cmdline, "w") as fh:
            fh.write("root=/dev/mmcblk0p2 frontend=paperplane pp_dev=1\n")
        self.assertEqual(self.run_start().stdout, "|".join(os.path.join(dev, n) for n in (
            "retroarch", "retroarch.cfg", "retroarch-protected.cfg", "retroarch-defaults.cfg")))


# RetroArch's joypad profiles (Bluetooth controllers): upstream's linuxraw ones, byte for byte as
# libretro/retroarch-joypad-autoconfig 0a675f2e98bd43d2eff088a2dd580797d3a8e89f has them (MIT, its COPYING beside
# them; the names without spaces: upstream's are in UPSTREAM_NAMES), and PaperPlane's for the device's gamepad. The four
# with a Home button carry PaperPlane's hotkey lines after upstream's bytes (HOTKEY_BLOCK: with the pad as player 1
# its Home is RetroArch's hotkey); the pins are of upstream's bytes.
AUTOCONFIG = {
    "COPYING-retroarch-joypad-autoconfig.txt": "e8cfedf0e79a1ca2420757de52aa6c545be6eb1539e8c2880f5d17574fac2527",
    "linuxraw/8BitDo_Pro_3.cfg": "8df3ad2dd373566c6518805abd81f83f355e5472588441f53035c137e040a8fb",
    "linuxraw/Nintendo_Switch_Pro_Controller.cfg": "fa363b21bad29fb90f4f39b53c257a0cbbdd73d17bb32628a0234de315b3cb7d",
    "linuxraw/Sony_DualShock_4_Controller.cfg": "59420d9e851ea8b554d31e8b4b2b0287ed9e4f1cf8ee023dba160ef1f4ed0eef",
    "linuxraw/Sony_DualSense_Wireless_Controller.cfg": "b7b21b0a37ad8d5e52a25781743413cfd81972b70cb86744415b7d8ed7895545",
    "linuxraw/Xbox_Wireless_Controller.cfg": "cc6fe6444637d6ef7a83d1585f54df1d871d6ab7f43f159b8657df4abca7bb0d",
    "linuxraw/gpio-keys-gamepad.cfg": None,  # PaperPlane's
    "linuxraw/H700_Gamepad.cfg": None,  # PaperPlane's (the RG40XXH's gamepad)
}
UPSTREAM_NAMES = {"linuxraw/8BitDo_Pro_3.cfg": "linuxraw/8BitDo 8BitDo Pro 3.cfg",
                  "linuxraw/Nintendo_Switch_Pro_Controller.cfg": "linuxraw/Nintendo Switch Pro Controller.cfg",
                  "linuxraw/Sony_DualShock_4_Controller.cfg": "linuxraw/Sony DualShock 4 Controller.cfg",
                  "linuxraw/Sony_DualSense_Wireless_Controller.cfg":
                      "linuxraw/Sony Interactive Entertainment DualSense Wireless Controller.cfg",
                  "linuxraw/Xbox_Wireless_Controller.cfg": "linuxraw/Xbox Wireless Controller.cfg",
                  "COPYING-retroarch-joypad-autoconfig.txt": "COPYING"}
AUTOCONFIG_DIR = os.path.join(OVERLAY, "frontend", "paperplane", "autoconfig")
HOTKEY_MARK = "# PaperPlane (not upstream's)"
HOTKEY_PADS = {"linuxraw/8BitDo_Pro_3.cfg", "linuxraw/Nintendo_Switch_Pro_Controller.cfg",
               "linuxraw/Sony_DualSense_Wireless_Controller.cfg", "linuxraw/Sony_DualShock_4_Controller.cfg"}


def upstream_part(text):
    """A profile's upstream bytes and PaperPlane's block after them ("" when it has none)."""
    i = text.find(HOTKEY_MARK)
    return (text, "") if i < 0 else (text[:i], text[i:])


def joydev_numbers(codes):
    """joydev's numbering of a node's key codes (Linux 7.2 drivers/input/joydev.c joydev_connect): from BTN_JOYSTICK
    (0x120) up to KEY_MAX ascending, then BTN_MISC (0x100) up to BTN_JOYSTICK."""
    order = sorted(c for c in codes if c >= 0x120) + sorted(c for c in codes if 0x100 <= c < 0x120)
    return {c: i for i, c in enumerate(order)}


class TestAutoconfig(unittest.TestCase):
    """The profiles RetroArch's autodetect reads (retroarch.cfg joypad_autoconfig_dir)."""

    def test_the_files_and_their_pins(self):
        found = sorted(os.path.relpath(os.path.join(b, n), AUTOCONFIG_DIR) for b, _d, ns in os.walk(AUTOCONFIG_DIR) for n in ns)
        self.assertEqual(found, sorted(AUTOCONFIG))
        for rel, want in AUTOCONFIG.items():
            if want:
                with open(os.path.join(AUTOCONFIG_DIR, rel), encoding="utf-8") as fh:
                    up, ours = upstream_part(fh.read())
                self.assertEqual(hashlib.sha256(up.encode("utf-8")).hexdigest(), want, rel)
                self.assertEqual(bool(ours), rel in HOTKEY_PADS, rel)
        self.assertEqual(set(UPSTREAM_NAMES), {k for k, v in AUTOCONFIG.items() if v})
        with open(os.path.join(ROOT, "THIRD_PARTY.md")) as fh:
            self.assertIn("libretro/retroarch-joypad-autoconfig", fh.read())

    def test_ours_is_retroarch_cfgs_player_1(self):
        ours = cfg(os.path.join(AUTOCONFIG_DIR, "linuxraw", "gpio-keys-gamepad.cfg"))
        h7 = cfg(RA_CFG)
        self.assertEqual((ours.pop("input_driver"), ours.pop("input_device")), ("linuxraw", "gpio-keys-gamepad"))
        # Player 1's buttons as retroarch.cfg has them, and no hotkeys: the device's gamepad is always user 1 (js0),
        # whose hotkeys are retroarch.cfg's (a bind there wins over a profile's), also with a controller sharing
        # player 1 (bt.h PP_BT_PORT_MAP).
        self.assertEqual(ours, {k.replace("input_player1_", "input_"): v for k, v in h7.items()
                                if k.startswith("input_player1_") and k.endswith(("_btn", "_axis"))})

    def test_the_rg40xxh_profile_is_its_retroarch_cfgs_player_1(self):
        """The RG40XXH's gamepad ("H700 Gamepad", ROCKNIX's joypad driver): its profile has player 1's buttons and the
        sticks' axes as the RG40XXH's retroarch.cfg has them, and no hotkeys."""
        ours = cfg(os.path.join(AUTOCONFIG_DIR, "linuxraw", "H700_Gamepad.cfg"))
        h7 = cfg(os.path.join(render_frontend.write("h700", "rg40xxh"), "overlay", "frontend", "paperplane",
                              "retroarch.cfg"))
        self.assertEqual((ours.pop("input_driver"), ours.pop("input_device")), ("linuxraw", "H700 Gamepad"))
        self.assertEqual(ours, {k.replace("input_player1_", "input_"): v for k, v in h7.items()
                                if k.startswith("input_player1_") and (k.endswith("_btn") or k.endswith("_axis"))})

    def test_the_rg40xxh_buttons_are_joydevs_order_of_its_codes(self):
        """The RG40XXH's gamepad sends the RG SP's codes (the menu's table, src/chip/h700/kernel_h700_mainline.h: the
        printed X 308, Y 307) plus L3 317 and R3 318 (its key list: 304 305 307 308 310-318
        544-547; axes ABS_X, ABS_Y, ABS_RX, ABS_RY). retroarch.cfg binds joydev's numbers of them, the D-pad after L3
        and R3; Menu 316 stays the hotkey; the axes are the four in ABS_ code order. The RG SP's file is unchanged."""
        codes = [304, 305, 307, 308, 310, 311, 312, 313, 314, 315, 316, 317, 318, 544, 545, 546, 547]
        n = joydev_numbers(codes)
        label = {"b": 304, "a": 305, "y": 307, "x": 308, "l": 310, "r": 311, "l2": 312, "r2": 313, "select": 314,
                 "start": 315, "l3": 317, "r3": 318, "up": 544, "down": 545, "left": 546, "right": 547}
        device = "rg40xxh"
        h7 = cfg(os.path.join(render_frontend.write("h700", device), "overlay", "frontend", "paperplane",
                              "retroarch.cfg"))
        self.assertEqual({k: v for k, v in h7.items() if k.startswith("input_player1_") and k.endswith("_btn")},
                         {f"input_player1_{name}_btn": str(n[code]) for name, code in label.items()})
        self.assertEqual(h7["input_enable_hotkey_btn"], str(n[316]))
        self.assertEqual((h7["input_menu_toggle_btn"], h7["input_exit_emulator_btn"]), (str(n[308]), str(n[315])))
        self.assertEqual({k: v for k, v in h7.items() if k.endswith("_axis")},
                         {f"input_player1_{s}_{d}_axis": f"{'+' if d == 'plus' else '-'}{i}"
                          for i, s in enumerate(("l_x", "l_y", "r_x", "r_y")) for d in ("plus", "minus")})
        # Everything else as the RG SP's: only the D-pad's numbers differ, L3, R3 and the right stick are added.
        sp = cfg(RA_CFG)
        axes = {k for k in h7 if k.startswith("input_player1_r_") and k.endswith("_axis")}
        self.assertEqual({k for k in set(h7) | set(sp) if h7.get(k) != sp.get(k)},
                         {f"input_player1_{d}_btn" for d in ("up", "down", "left", "right", "l3", "r3")} | axes |
                         {"input_state_slot_decrease_btn", "input_state_slot_increase_btn"})  # Menu+Left/Right: its D-pad
        self.assertEqual(cfg(os.path.join(render_frontend.write("h700", device), "overlay", "frontend",
                                          "paperplane", "retroarch-protected.cfg")), cfg(RA_PROTECTED))

    def test_the_other_stick_models_retroarch_cfg(self):
        """The RG CubeXX's, RG35XX H's, RG35XX Pro's and RG34XX SP's retroarch.cfg are the RG40XXH's (the same
        gamepad, two sticks). The RG40XX V's is the RG40XXH's with the left stick's axes only (one stick; the node's
        RX and RY are bound nowhere here). The RG35XX Plus's and RG35XX SP's are the RG SP's (gpio-keys, no sticks)."""
        def ra(device):
            return cfg(os.path.join(render_frontend.write("h700", device), "overlay", "frontend", "paperplane",
                                    "retroarch.cfg"))
        h = ra("rg40xxh")
        self.assertEqual(ra("rgcubexx"), h)
        self.assertEqual(ra("rg35xx-h"), h)
        self.assertEqual(ra("rg35xx-pro"), h)
        self.assertEqual(ra("rg34xx-sp"), h)
        v = ra("rg40xxv")
        self.assertEqual({k: v[k] for k in v if k.endswith("_axis")},
                         {f"input_player1_{s}_{d}_axis": f"{'+' if d == 'plus' else '-'}{i}"
                          for i, s in enumerate(("l_x", "l_y")) for d in ("plus", "minus")})
        self.assertEqual({k: x for k, x in v.items() if not k.endswith("_axis")},
                         {k: x for k, x in h.items() if not k.endswith("_axis")})
        for device in ("rg35xx-plus", "rg35xx-sp"):
            self.assertEqual(ra(device), cfg(RA_CFG), device)

    def test_a_like_names_a_device_without_one(self):
        import unittest.mock as um
        real = json.load
        def fake(fh):
            doc = real(fh)
            if "devices" in doc and "rgcubexx" in doc["devices"]:
                doc["devices"]["rg40xxh"]["like"] = "rg34xx"
            return doc
        with um.patch.object(render_frontend.json, "load", fake):
            with self.assertRaisesRegex(render_frontend.RenderError, "rgcubexx: like names 'rg40xxh'"):
                render_frontend.values("h700", "rgcubexx")

    def test_the_pro_controller_profile_is_joydevs_order_of_hid_nintendo(self):
        """A Bluetooth pad in PC mode is a "Pro Controller" (its keys 304, 305, 307-318,
        axes X, Y, RX, RY, HAT0X, HAT0Y); hid-nintendo's procon table (Linux 7.2 drivers/hid/hid-nintendo.c) puts A on
        BTN_EAST, B on BTN_SOUTH, X on BTN_NORTH, Y on BTN_WEST. Upstream's profile has joydev's numbers of them."""
        pro = cfg(os.path.join(AUTOCONFIG_DIR, "linuxraw", "Nintendo_Switch_Pro_Controller.cfg"))
        self.assertEqual(pro["input_device_alt2"], "Pro Controller")
        n = joydev_numbers([304, 305, 307, 308, 309, 310, 311, 312, 313, 314, 315, 316, 317, 318])
        want = {"input_b_btn": 304, "input_a_btn": 305, "input_x_btn": 307, "input_y_btn": 308, "input_screenshot_btn": 309,
                "input_l_btn": 310, "input_r_btn": 311, "input_l2_btn": 312, "input_r2_btn": 313, "input_select_btn": 314,
                "input_start_btn": 315, "input_menu_toggle_btn": 316, "input_l3_btn": 317, "input_r3_btn": 318}
        for key, code in want.items():
            self.assertEqual(pro[key], str(n[code]), key)
        # joydev's axes: the node's absolute axes in order (X 0, Y 1, RX 3, RY 4, HAT0X 16, HAT0Y 17 -> 0..5).
        self.assertEqual((pro["input_left_axis"], pro["input_up_axis"], pro["input_l_x_plus_axis"], pro["input_r_y_plus_axis"]),
                         ("-4", "-5", "+0", "+3"))

    def test_home_is_the_hotkey_on_the_pads_that_have_one(self):
        """With a controller sharing player 1 (the menu's bt.h PP_BT_PORT_MAP) RetroArch takes the hotkeys from it while
        it holds its hotkey button (0007-pad-hotkey.patch), from its profile (user 2 has no binds of its own in
        retroarch.cfg). Home (upstream's menu toggle) is also the hotkey and Start the exit: Home alone opens
        RetroArch's menu on its release, Home+Start goes back to the menu (a hotkey pressed meanwhile cancels the
        menu: MENU_PRESS_CANCEL), as Menu and Menu+Start on the device. Nothing else is added."""
        for rel in sorted(HOTKEY_PADS):
            with open(os.path.join(AUTOCONFIG_DIR, rel), encoding="utf-8") as fh:
                up, ours = upstream_part(fh.read())
            u = dict(re.findall(r'^(\w+) = "([^"]*)"$', up, re.M))
            o = dict(re.findall(r'^(\w+) = "([^"]*)"$', ours, re.M))
            self.assertEqual(o, {"input_enable_hotkey_btn": u["input_menu_toggle_btn"],
                                 "input_exit_emulator_btn": u["input_start_btn"]}, rel)
            self.assertNotIn("input_enable_hotkey_btn", u)
            self.assertIn(u["input_menu_toggle_btn_label"], ("Home", "PS"))
        # Xbox's upstream profile names no Home button: left as upstream's, no hotkey (reported, not invented).
        xbox = cfg(os.path.join(AUTOCONFIG_DIR, "linuxraw", "Xbox_Wireless_Controller.cfg"))
        self.assertNotIn("input_menu_toggle_btn", xbox)

    def test_retroarch_reads_them(self):
        h7, h7p = cfg(RA_CFG), cfg(RA_PROTECTED)
        for c in (h7, h7p):
            self.assertEqual((c["input_autodetect_enable"], c["input_max_users"], c["joypad_autoconfig_dir"]),
                             ("true", "4", "/frontend/paperplane/autoconfig"))
            self.assertEqual(c["input_player1_joypad_index"], "0")  # the device's own gamepad: player 1
        self.assertEqual(h7["notification_show_autoconfig"], "false")
        self.assertNotIn("input_hotkey_device_merge", h7)  # upstream's default (off): the user's choice to make


class TestRetroArchSettings(unittest.TestCase):
    """The H700's retroarch.cfg, retroarch-protected.cfg and asound.conf (rendered from frontend/templates), against the
    V4's and against the keys the menu's own table names (src/chip/h700/kernel_h700_mainline.h)."""

    def test_the_protected_values_are_retroarch_cfgs(self):
        full, protected = cfg(RA_CFG), cfg(RA_PROTECTED)
        self.assertGreater(len(protected), 30)
        for key, value in protected.items():
            self.assertEqual(full.get(key), value, key)

    def test_the_same_keys_as_the_v4_and_these_values_differ(self):
        v4 = cfg(os.path.join(V4_OVERLAY, "frontend", "paperplane", "retroarch.cfg"))
        h7 = cfg(RA_CFG)
        # No L3, R3 and no right stick here: the RG SP and RG34XX have no sticks, only their D-pad as the left one (the
        # rk3326 file binds the R36S's two).
        axes = {"input_player1_%s_%s_axis" % (s, d) for s in ("r_x", "r_y") for d in ("plus", "minus")}
        self.assertEqual(set(v4) - set(h7), {"input_player1_l3_btn", "input_player1_r3_btn"} | axes)
        # The Bluetooth controllers' profiles (TestAutoconfig).
        self.assertEqual(set(h7) - set(v4), {"joypad_autoconfig_dir", "notification_show_autoconfig"})
        differ = {k for k in h7 if k in v4 and h7[k] != v4[k]}
        self.assertEqual(differ, {"video_refresh_rate", "video_rotation", "input_autodetect_enable", "input_max_users",
                                  "input_enable_hotkey_btn", "input_fps_toggle_btn", "input_state_slot_decrease_btn",
                                  "input_state_slot_increase_btn",
                                  "input_exit_emulator_btn", "input_menu_toggle_btn", "input_switch_game_btn", "input_player1_x_btn",
                                  "input_player1_y_btn", "input_player1_up_btn", "input_player1_down_btn",
                                  "input_player1_left_btn", "input_player1_right_btn", "input_player1_select_btn",
                                  "input_player1_start_btn"})
        self.assertEqual((h7["video_rotation"], h7["video_refresh_rate"]), ("0", "60"))
        v4p = cfg(os.path.join(V4_OVERLAY, "frontend", "paperplane", "retroarch-protected.cfg"))
        h7p = cfg(RA_PROTECTED)
        self.assertEqual(set(h7p) - set(v4p), {"joypad_autoconfig_dir"})
        self.assertEqual(set(v4p) - set(h7p), set())
        self.assertEqual({k for k in h7p if k in v4p and h7p[k] != v4p[k]},
                         {"video_refresh_rate", "video_rotation", "input_autodetect_enable", "input_max_users"})

    def test_the_buttons_are_joydevs_order_of_the_keys(self):
        """joydev numbers the keys a device has from BTN_JOYSTICK (0x120) up to KEY_MAX, ascending,
        then BTN_MISC (0x100) up to BTN_JOYSTICK (Linux 7.2 drivers/input/joydev.c:953-965)."""
        with open(os.path.join(ROOT, "src", "chip", "h700", "kernel_h700_mainline.h")) as fh:
            header = fh.read()
        table = header[header.index("#define PP_KEY_MAP"):header.index("#define PP_KEY_A")]
        pairs = [(int(c), b) for c, b in re.findall(r"\{ (\d+), (B_\w+) \}", table)]
        # The RG SP's gamepad's: volume and Power are keys below BTN_MISC; it has no L3 or R3 (the RG40XXH's: below).
        pad = [(c, b) for c, b in pairs if c >= 0x100 and b not in ("B_L3", "B_R3")]
        codes = sorted(c for c, _ in pad if c >= 0x120) + sorted(c for c, _ in pad if c < 0x120)
        number = {b: codes.index(c) for c, b in pad}
        self.assertEqual(len(codes), 15)
        h7 = cfg(RA_CFG)
        want = {"input_player1_b_btn": "B_B", "input_player1_a_btn": "B_A", "input_player1_x_btn": "B_X",
                "input_player1_y_btn": "B_Y", "input_player1_l_btn": "B_L1", "input_player1_r_btn": "B_R1",
                "input_player1_l2_btn": "B_L2", "input_player1_r2_btn": "B_R2",
                "input_player1_select_btn": "B_SELECT", "input_player1_start_btn": "B_START",
                "input_player1_up_btn": "B_UP", "input_player1_down_btn": "B_DOWN",
                "input_player1_left_btn": "B_LEFT", "input_player1_right_btn": "B_RIGHT",
                "input_enable_hotkey_btn": "B_F", "input_exit_emulator_btn": "B_START",
                "input_menu_toggle_btn": "B_X", "input_save_state_btn": "B_L2", "input_load_state_btn": "B_R2",
                "input_hold_fast_forward_btn": "B_R1", "input_toggle_fast_forward_btn": "B_L1",
                "input_state_slot_decrease_btn": "B_LEFT", "input_state_slot_increase_btn": "B_RIGHT",
                "input_fps_toggle_btn": "B_Y", "input_switch_game_btn": "B_SELECT", "input_dpad_stick_btn": "B_A"}
        for key, btn in want.items():
            self.assertEqual(h7[key], str(number[btn]), key)
        # The printed X sends 308 and Y 307: X is button 3, Y button 2.
        self.assertEqual((h7["input_player1_x_btn"], h7["input_player1_y_btn"]), ("3", "2"))

    def test_asound_conf_is_the_v4s_device(self):
        """The V4's devices, and on the H700 two more, pp_hdmi (the TV's card by its id) and pp_bt (the loopback card a
        Bluetooth audio device plays from, by its id), and pp_rate's slave named by PP_ALSA_PCM when the environment has
        it (a port while the TV or a Bluetooth audio device plays: src/features/ports.h), else pp_mix as on the V4:
        nothing else differs. default converts to S16_LE at the program's rate, pp_rate changes the rate:
        two plugs (tests/run_alsa_open.sh)."""
        def body(path):
            with open(path) as fh:
                return [l for l in fh.read().split("\n") if l and not l.startswith("#")]
        h7 = body(os.path.join(FILES, "etc", "asound.conf"))
        v4 = body(os.path.join(V4_OVERLAY, "etc", "asound.conf"))
        default = ["pcm.!default {", "\ttype plug", "\tslave {", '\t\tpcm "pp_rate"', "\t\tformat S16_LE",
                   '\t\trate "unchanged"', "\t}", "}"]
        v4_rate = ["pcm.pp_rate {", "\ttype plug", '\tslave.pcm "pp_mix"', "}"]
        h7_rate = ["pcm.pp_rate {", "\ttype plug", "\tslave.pcm {", "\t\t@func getenv", "\t\tvars [ PP_ALSA_PCM ]",
                   '\t\tdefault "pp_mix"', "\t}", "}"]
        self.assertEqual(v4[:len(default) + len(v4_rate)], default + v4_rate)
        self.assertEqual(h7[:len(default) + len(h7_rate)], default + h7_rate)
        h7 = default + v4_rate + h7[len(default) + len(h7_rate):]
        start, end = h7.index("pcm.pp_hdmi {"), h7.index("ctl.!default {")
        self.assertEqual(h7[:start] + h7[end:], v4)
        self.assertEqual(h7[start:end], ["pcm.pp_hdmi {", "\ttype plug", '\tslave.pcm "pp_hdmi_mix"', "}",
                                         "pcm.pp_hdmi_mix {", "\ttype dmix", "\tipc_key 7282", "\tslave {",
                                         '\t\tpcm "hw:CARD=HDMI,DEV=0"', "\t\tformat S16_LE", "\t\trate 44100",
                                         "\t\tperiod_size 512", "\t\tbuffer_size 4096", "\t}", "}",
                                         "pcm.pp_bt {", "\ttype plug", '\tslave.pcm "pp_bt_mix"', "}",
                                         "pcm.pp_bt_mix {", "\ttype dmix", "\tipc_key 7283", "\tslave {",
                                         '\t\tpcm "hw:CARD=Loopback,DEV=0"', "\t\tformat S16_LE", "\t\trate 44100",
                                         "\t\tperiod_size 512", "\t\tbuffer_size 8192", "\t}", "}"])


class TestSoundBuffer(unittest.TestCase):
    """RetroArch's sound buffer on each device's mixers. Its ALSA driver waits while less than one period is free, and
    its rate control holds the buffer half full: with a buffer of 2 periods both are the same level, and the game waits
    at almost every frame."""

    @staticmethod
    def mixers(asound):
        """{name: (rate, period_size, buffer_size)} of an asound.conf's dmix PCMs."""
        out = {}
        for name, body in re.findall(r"^pcm\.(\S+) \{\n(.*?)^\}", asound, re.M | re.S):
            if re.search(r"^\ttype dmix$", body, re.M):
                out[name] = tuple(int(re.search(r"^\t\t%s (\d+)$" % k, body, re.M).group(1))
                                  for k in ("rate", "period_size", "buffer_size"))
        return out

    @staticmethod
    def periods(latency_ms, rate, period, buffer):
        """The periods in RetroArch's buffer as alsa-lib 1.2.14 gives them (audio/common/alsa.c: a buffer time near
        audio_latency; a dmix client has the mixer's period, and from 2 of them to the mixer's whole buffer)."""
        return min(max(round(latency_ms * rate / 1000 / period), 2), buffer // period)

    def test_the_rule_gives_alsa_libs_sizes(self):
        for latency, period, buffer, want in ((48, 1024, 8192, 2048), (64, 1024, 8192, 3072), (96, 1024, 8192, 4096),
                                              (128, 1024, 8192, 6144), (64, 512, 8192, 3072), (128, 512, 8192, 5632),
                                              (64, 512, 4096, 3072), (128, 512, 4096, 4096)):
            self.assertEqual(self.periods(latency, 44100, period, buffer) * period, want, (latency, period, buffer))

    def test_no_plug_converts_from_float_and_changes_the_rate_on_any_device(self):
        """alsa-lib 1.2.14 finds no configuration for SDL2 at 48000 Hz in float (an OpenAL on SDL2: a GameMaker port's)
        when one plug does both on a mixer of 512-frame periods (tests/run_alsa_open.sh): default only converts the
        format and pp_rate only changes the rate, on every device."""
        for chip in ("rk3326", "h700"):
            with open(os.path.join(ROOT, "frontend", "chips", chip + ".json")) as fh:
                devices = [None] + sorted(json.load(fh).get("devices", {}))
            for device in devices:
                with open(os.path.join(render_frontend.write(chip, device), "overlay", "etc", "asound.conf")) as fh:
                    pcms = dict(re.findall(r"^pcm\.(\S+) \{\n(.*?)^\}", fh.read(), re.M | re.S))
                self.assertEqual(pcms["!default"], '\ttype plug\n\tslave {\n\t\tpcm "pp_rate"\n\t\tformat S16_LE\n'
                                 '\t\trate "unchanged"\n\t}\n', (chip, device))
                self.assertRegex(pcms["pp_rate"], r'^\ttype plug\n\tslave\.pcm (\{\n(.*\n)*\t\tdefault )?"pp_mix"\n',
                                 (chip, device))

    def test_more_than_two_mixer_periods_on_every_device(self):
        with open(os.path.join(ROOT, "src", "core", "systems.c")) as fh:
            systems = [int(n) for n in re.findall(r'audio_latency = \\"(\d+)\\"', fh.read())]
        self.assertTrue(systems)  # the PSP's
        for chip, tv in (("rk3326", False), ("h700", True)):
            with open(os.path.join(ROOT, "frontend", "chips", chip + ".json")) as fh:
                devices = [None] + sorted(json.load(fh).get("devices", {}))
            for device in devices:
                out = os.path.join(render_frontend.write(chip, device), "overlay")
                latency = int(cfg(os.path.join(out, "frontend", "paperplane", "retroarch.cfg"))["audio_latency"])
                with open(os.path.join(out, "etc", "asound.conf")) as fh:
                    mixers = self.mixers(fh.read())
                self.assertEqual(sorted(mixers), ["pp_bt_mix", "pp_hdmi_mix", "pp_mix"] if tv else ["pp_mix"])
                for name, (rate, period, buffer) in mixers.items():
                    self.assertEqual(buffer % period, 0, (chip, device, name))
                    for ms in [latency] + systems:
                        self.assertGreater(self.periods(ms, rate, period, buffer), 2, (chip, device, name, ms))


class TestOneMenu(unittest.TestCase):
    """One pp-menu for every chip. The binary has one list of systems, so the chips' lists are the same;
    scripts/build_menu.sh builds it once and puts the same file in both chips' folders; no build flag names a chip
    (src/core/chip.h finds it at run time)."""

    def test_the_chips_lists_are_one(self):
        import systems_list
        self.assertEqual(systems_list.chip_systems("rk3326"), systems_list.chip_systems("h700"))

    def test_one_build_for_both_folders(self):
        with open(os.path.join(ROOT, "scripts", "build_menu.sh")) as fh:
            text = fh.read()
        self.assertIn("make device ", text)
        self.assertIn("cp out/device/pp-menu out/device-h700/pp-menu", text)
        with open(os.path.join(ROOT, "Makefile")) as fh:
            mk = fh.read()
        self.assertNotIn("PLAT_DEF", mk)
        self.assertNotRegex(mk, r"-DPP_KERNEL_(H700|RK3326)_MAINLINE")
        a, b = (os.path.join(ROOT, "out", d, "pp-menu") for d in ("device", "device-h700"))
        if os.path.isfile(a) and os.path.isfile(b):
            with open(a, "rb") as fa, open(b, "rb") as fb:
                self.assertEqual(fa.read(), fb.read())


class TestTemplates(unittest.TestCase):
    """retroarch.cfg, retroarch-protected.cfg, asound.conf and the GAMES README from frontend/templates with each
    chip's values (scripts/render_frontend.py); no copy kept by hand per chip or device."""

    def test_every_chip_and_device_renders_every_file(self):
        for chip, device in (("rk3326", None), ("h700", None), ("h700", "rg34xx"), ("h700", "rg40xxh"),
                             ("h700", "rg35xx-plus"), ("h700", "rg35xx-sp"), ("h700", "rg40xxv"), ("h700", "rgcubexx"),
                             ("h700", "rg35xx-h"), ("h700", "rg35xx-pro"), ("h700", "rg34xx-sp"), ("h700", "rg28xx")):
            out = render_frontend.render(chip, device)
            self.assertEqual(sorted(out), sorted(render_frontend.TEMPLATES.values()))
            for rel, text in out.items():
                self.assertNotRegex(text, r"@[a-z0-9_]+@", (chip, device, rel))
                self.assertTrue(text.endswith("\n"), (chip, rel))

    def test_no_copy_per_chip(self):
        for rel in ("rk3326", "h700/games-readme.txt", "h700/games-readme-rg34xx.txt", "h700/overlay/etc",
                    "h700/overlay/frontend/paperplane/retroarch.cfg",
                    "h700/overlay/frontend/paperplane/retroarch-protected.cfg"):
            self.assertFalse(os.path.exists(os.path.join(ROOT, "frontend", rel)), rel)

    def test_a_missing_or_unused_value_is_refused(self):
        v = render_frontend.values("h700")
        with self.assertRaisesRegex(render_frontend.RenderError, "no value nothing"):
            render_frontend.render_text("@nothing@", v, set(), "t")
        with self.assertRaisesRegex(render_frontend.RenderError, "no text value buttons"):
            render_frontend.render_text("x @buttons@", v, set(), "t")
        import unittest.mock as um
        real = render_frontend.values
        with um.patch.object(render_frontend, "values", lambda c, d=None: dict(real(c, d), extra="x")):
            with self.assertRaisesRegex(render_frontend.RenderError, "values no template uses: extra"):
                render_frontend.render("h700")

    def test_the_rk3326_readme_has_the_ports_lines(self):
        """The RK3326's README has the H700's Ports lines (Ports on every device)."""
        text = render_frontend.render("rk3326")["games-readme.txt"]
        self.assertIn("Roms/ports/            Ports (PortMaster)                 .sh\n", text)
        self.assertIn("Ports: Settings > Install PortMaster, or copy the PortMaster folder from PortMaster.zip\n", text)


class TestRetroArchFromPaperPlane(unittest.TestCase):
    """RetroArch, its patches and the cores are PaperPlane's packages (its packages/retroarch, packages/libretro-*;
    its tests/test_pkg.py FrontendPackages checks the recipes): this repository builds neither and keeps no copy of
    their patches or pins; scripts/stage_packages.py takes each chip's from PaperPlane's build cache, checked against
    its locks, and the packer checks them again."""

    def test_retroarch_is_not_a_menu_pin(self):
        with open(os.path.join(ROOT, "third_party", "pins.json")) as fh:
            self.assertNotIn("retroarch", json.load(fh)["sources"])

    def test_optional_supafaust(self):
        import stage_packages as sp
        from unittest.mock import patch
        core = "mednafen_supafaust_libretro.so"
        for chip in ("rk3326", "h700"):
            with patch.dict(os.environ, PP_SUPAFAUST="0"):
                default = sp.cores_of(chip)
                self.assertNotIn(core, default)
            with patch.dict(os.environ, PP_SUPAFAUST="1"):
                selected = sp.cores_of(chip)
                self.assertIn("snes9x_libretro.so", selected)
                self.assertEqual([c for c in selected if c != core], default)
                self.assertEqual([(t, o) for _, t, o in sp.wanted(chip) if o == core],
                                 [(f"libretro-supafaust:{chip}", core)])
                self.assertEqual(sp.CORE_LIBRARY_NAME[core], "Beetle Supafaust")

    def test_every_core_of_every_chip_is_a_package_with_a_lock(self):
        import stage_packages as sp
        if not BASE:
            self.skipTest("set PAPERPLANE_BASE to a PaperPlane checkout")
        for chip in ("rk3326", "h700"):
            want = sp.wanted(chip)
            # RetroArch, the cores, then the files for the system folder from the same packages, then standalone PPSSPP
            # (its own package).
            self.assertEqual([w[2] for w in want], ["retroarch"] + sp.cores_of(chip) +
                             ["fbneo-system.tar", "ppsspp-system.tar", "ppsspp-standalone.tar"])
            self.assertEqual(want[-3][1], f"libretro-fbneo:{chip}")
            self.assertEqual(want[-2][1], f"libretro-ppsspp:{chip}")
            self.assertEqual(want[-1][1], f"ppsspp-standalone:{chip}")
            for _rel, target, output in want:
                name = target.split(":")[0]
                with open(os.path.join(BASE, "packages", name, "package.json")) as fh:
                    recipe = json.load(fh)
                both = {"libretro-ppsspp": ["ppsspp_libretro.so", "ppsspp-system.tar"],
                        "libretro-fbneo": ["fbneo_libretro.so", "fbneo-system.tar"]}
                self.assertEqual(recipe["build"]["outputs"], both.get(name, [output]), target)
                self.assertEqual(sorted(recipe["build"]["chips"]), ["h700", "rk3326"], target)
            pins = sp.pins(chip)
            self.assertEqual(sorted(pins), sorted(["retroarch"] + ["cores/" + c for c in sp.cores_of(chip)]
                                                  + ["system-files/fbneo-system.tar", "system-files/ppsspp-system.tar",
                                                     "standalone/ppsspp-standalone.tar"]))
            self.assertTrue(set(sp.sources(chip)) >= {"retroarch", "gpsp", "picodrive_libchdr", "sdl3", "ppsspp_nanosvg"})


if __name__ == "__main__":
    unittest.main(verbosity=1)
