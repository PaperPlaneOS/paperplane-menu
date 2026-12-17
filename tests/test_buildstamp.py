#!/usr/bin/env python3
"""The build stamps (scripts/buildstamp.py) in a scratch tree: a build writes its stamp; an output whose inputs are
unchanged is reused; a changed source byte, build script, SDK image, pin or version, a missing stamp or a file replaced
after its build makes it stale and the frontend's build builds it again; the version check refuses programs built from
another tree; a frontend folder's zip is checked against its stamp.

    python3 -I tests/test_buildstamp.py

No Docker, no PaperPlane checkout: the SDK image's name is a stand-in, the builds are stand-ins that write the files."""
import contextlib
import io
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.dont_write_bytecode = True
sys.path.insert(0, os.path.join(ROOT, "scripts"))
import buildstamp as bs  # noqa: E402

PINS = {"sources": {n: {"archive": f"{n}.tar", "sha256": "0" * 64} for n in ("ffmpeg", "tinyalsa", "retroarch_assets")}}
TREE = {"src/core/main.c": "int main(void) { return 0; }\n", "src/helper/pp_media.c": "/* helper */\n",
        "tools/themec/main.c": "/* converter */\n", "third_party/lz4/lz4.c": "/* lz4 */\n",
        "Makefile": "device:\n", "scripts/build_menu.sh": "# menu\n", "scripts/sdk_env.sh": "# sdk\n",
        "scripts/ss_key.py": "# key\n",
        "scripts/build_media.sh": "# media\n", "scripts/build_media_inner.sh": "# inner\n",
        "scripts/stage_assets.py": "# assets\n", "scripts/make_ra_defaults.sh": "# ra\n",
        "scripts/make_ra_defaults_inner.sh": "# ra inner\n", "scripts/trixie_env.sh": "# trixie\n",
        "scripts/render_frontend.py": "# render\n", "frontend/templates/retroarch.cfg.in": "x = \"1\"\n",
        "frontend/chips/h700.json": "{}\n", "themes/art-book-next.json": "{}\n", "fonts/cellfonts.json": "{}\n",
        "lang/es.po": "\n", "third_party/pins.json": json.dumps(PINS)}


# The outputs' paths in the scratch tree (as the table names them).
MENU = bs.OUTPUTS["menu"]["paths"]
MEDIA = bs.OUTPUTS["media-h700"]["paths"][0]
FFMPEG = bs.OUTPUTS["ffmpeg-h700"]["paths"][0]
TINYALSA = bs.OUTPUTS["tinyalsa-h700"]["paths"][0]
PREVIEWS = bs.OUTPUTS["previews-h700"]["paths"][0]
RETROARCH = bs.OUTPUTS["ra-defaults-h700"]["files"][0]


def program(version):
    """A stand-in program embedding a version as src/core/version.h does (None: an older build without one)."""
    body = b"\x7fELF" + b"\0" * 60 + b"R %s\0"
    return body + (b"\0pp-version=" + version.encode() + b"\0" if version else b"\0" + b"7a90b11\0") + b"\0" * 16


class Scratch(unittest.TestCase):
    """A scratch tree as the repository's root, a stand-in SDK name and version."""

    def setUp(self):
        self.root = tempfile.mkdtemp(prefix="pp-buildstamp-")
        for rel, text in TREE.items():
            self.put(rel, text)
        self.sdk = "1"
        self.saved = (bs.ROOT, bs.sdk_tag, os.environ.get("PP_VERSION"), os.environ.get("PP_SS_ENV"))
        os.environ["PP_SS_ENV"] = os.path.join(self.root, "key", "screenscraper.env")  # never the real one
        bs.ROOT = self.root
        bs.sdk_tag = lambda sdk, name: f"pp-sdk-{sdk}-{name}:{self.sdk}"
        os.environ["PP_VERSION"] = "788b483"
        self.built = []

    def tearDown(self):
        bs.ROOT, bs.sdk_tag, version, key = self.saved
        for name, value in (("PP_VERSION", version), ("PP_SS_ENV", key)):
            if value is None:
                os.environ.pop(name, None)
            else:
                os.environ[name] = value
        shutil.rmtree(self.root, ignore_errors=True)

    def put(self, rel, data):
        path = os.path.join(self.root, rel)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb" if isinstance(data, bytes) else "w") as fh:
            fh.write(data)

    def build(self, name):
        """A stand-in build of the output: start, its files written, done."""
        self.built.append(name)
        bs.start(name)
        for rel in bs.OUTPUTS[name]["paths"]:
            if name.startswith(("menu", "media")):
                self.put(rel, program(os.environ["PP_VERSION"]))
            else:
                self.put(os.path.join(rel, "lib.a") if not rel.endswith(".cfg") else rel, f"{name}\n")
        for dep in bs.OUTPUTS[name].get("deps", []):
            for rel in bs.OUTPUTS[dep]["paths"]:
                if not os.path.exists(os.path.join(self.root, rel)):
                    self.built.append(dep)
                    self.put(os.path.join(rel, "lib.a"), f"{dep}\n")
        bs.done(name)


class TestStamps(Scratch):
    def test_a_build_writes_its_stamp(self):
        self.build("menu")
        for rel in bs.OUTPUTS["menu"]["paths"]:
            with open(os.path.join(self.root, rel + ".stamp")) as fh:
                stamp = json.load(fh)
            self.assertEqual(stamp["of"], rel)
            self.assertEqual(stamp["key"], bs.key_of(bs.key_doc("menu")))
            self.assertEqual(stamp["inputs"]["version"], "788b483")
            self.assertIn("src/core/main.c", stamp["inputs"]["inputs"])
            self.assertIn("tools/themec/main.c", stamp["inputs"]["inputs"])
        self.assertEqual(bs.stale("menu"), [])
        self.assertFalse(os.path.exists(bs.pending_path("menu")))

    def test_a_missing_stamp_is_stale(self):
        for rel in MENU:
            self.put(rel, program("788b483"))
        self.assertEqual(bs.stale("menu"), [(rel, "no stamp") for rel in MENU])

    def test_a_started_build_leaves_no_stamp(self):
        self.build("menu")
        bs.start("menu")
        self.assertEqual([why for _rel, why in bs.stale("menu")], ["no stamp"] * len(MENU))

    def test_each_input_makes_it_stale(self):
        changes = [
            ("a source byte", lambda: self.put("src/core/main.c", "int main(void) { return 1; }\n"), "src/core/main.c changed"),
            ("a new source", lambda: self.put("src/features/new.h", "\n"), "src/features/new.h changed"),
            ("the build script", lambda: self.put("scripts/build_menu.sh", "# menu, changed\n"),
             "scripts/build_menu.sh changed"),
            ("the Makefile", lambda: self.put("Makefile", "device: x\n"), "Makefile changed"),
            ("the toolchain", lambda: setattr(self, "sdk", "2"), "the SDK image changed"),
            ("the version", lambda: os.environ.__setitem__("PP_VERSION", "788b483-dirty"),
             "version 788b483 -> 788b483-dirty"),
            # the scraper's key: added, or changed (its size or time; its contents are never read for the stamp)
            ("the key file", lambda: self.put("key/screenscraper.env", "PP_SS_DEVID=a\n"), "the scraper's key file changed"),
        ]
        for what, change, why in changes:
            with self.subTest(what):
                self.tearDown()  # a fresh scratch tree for each change
                self.setUp()
                self.build("menu")
                change()
                self.assertEqual(bs.stale("menu"), [(r, why) for r in bs.OUTPUTS["menu"]["paths"]])
                self.assertIn("sh scripts/build_menu.sh", bs.problems(["menu"])[0])

    def test_finder_files_are_not_inputs_or_outputs(self):
        """A .DS_Store (bs.SKIP: Finder's, and only that name) in an input folder, an output folder or a packed
        frontend folder leaves every output current; any other extra file still makes it stale."""
        self.build("menu")
        self.build("ffmpeg-h700")
        for rel in ("src/.DS_Store", "src/core/.DS_Store", "tools/themec/.DS_Store", f"{FFMPEG}/.DS_Store"):
            self.put(rel, b"Finder")
        self.assertEqual(bs.stale("menu"), [])
        self.assertEqual(bs.stale("ffmpeg-h700"), [])
        self.put("src/core/._main.c", b"AppleDouble")
        self.assertEqual(bs.stale("menu"), [(r, "src/core/._main.c changed") for r in MENU])
        self.put(f"{FFMPEG}/DS_Store", b"x")
        self.assertEqual(bs.stale("ffmpeg-h700"), [(FFMPEG, "not the file stamped (changed after its build)")])

    def test_a_file_replaced_after_its_build_is_stale(self):
        self.build("media-h700")
        self.put(MEDIA, program("7a90b11"))
        self.assertEqual(bs.stale("media-h700"), [(MEDIA, "not the file stamped (changed after its build)")])

    def test_a_changed_pin_rebuilds_the_library_and_the_helper(self):
        self.build("media-h700")
        self.assertEqual(self.built, ["media-h700", "ffmpeg-h700", "tinyalsa-h700"])
        self.assertEqual(bs.stale("ffmpeg-h700"), [])
        pins = json.loads(TREE["third_party/pins.json"])
        pins["sources"]["ffmpeg"]["sha256"] = "1" * 64
        self.put("third_party/pins.json", json.dumps(pins))
        self.assertEqual(bs.stale("ffmpeg-h700"), [(FFMPEG, "the pinned archives changed")])
        self.assertEqual(bs.stale("tinyalsa-h700"), [])
        why = bs.stale("media-h700")[0][1]
        self.assertIn("the pinned archives changed", why)
        self.assertIn("a library it links changed", why)
        # The helper's build removes the stale library (so the build makes it again) and keeps the current one.
        bs.start("media-h700")
        self.assertFalse(os.path.exists(os.path.join(self.root, FFMPEG)))
        self.assertTrue(os.path.exists(os.path.join(self.root, TINYALSA, "lib.a")))

    def test_the_previews_follow_the_themes_left_out(self):
        self.build("previews-h700")
        self.assertEqual(bs.stale("previews-h700"), [])
        self.assertEqual(bs.stale("previews-h700", without=("art-book-next",)),
                         [(PREVIEWS, "the themes left out changed")])
        self.assertTrue(bs.problems(["previews-h700"], ("art-book-next",))[0].endswith(
            "python3 -I scripts/build_previews.py --platform h700 --no-art-book-next"))
        self.assertTrue(bs.problems(["previews-h700"], ("pixel", "art-book-next"))[0].endswith(
            "python3 -I scripts/build_previews.py --platform h700 --no-art-book-next --no-pixel"))
        # Each theme's own option, and both with the non-commercial parts left out.
        self.assertEqual(bs.themes_without({"no_pixel": True}), ("pixel",))
        self.assertEqual(bs.themes_without({"no_art_book_next": True}), ("art-book-next",))
        self.assertEqual(bs.themes_without({"no_noncommercial": True}), ("art-book-next", "pixel"))
        self.assertEqual(bs.themes_without({}), ())

    def test_done_without_start_is_refused(self):
        with self.assertRaises(bs.StampError):
            bs.done("menu")


class TestEnsure(Scratch):
    def run_builds(self, argv, cwd):
        """ensure's runner: the stand-in build of the output whose command it is."""
        name = next(n for n in self.order if bs.build_command(n) == argv[2])
        self.build(name)
        return subprocess.CompletedProcess(argv, 0)

    def setUp(self):
        super().setUp()
        self.put(RETROARCH, b"\x7fELF ra")
        self.order = bs.frontend_outputs("h700")

    def ensure(self, run=None):
        with contextlib.redirect_stdout(io.StringIO()):
            return bs.ensure("h700", run=run or self.run_builds)

    def test_unchanged_outputs_are_reused(self):
        for name in self.order:
            self.build(name)
        self.built = []
        self.assertEqual(self.ensure(), [])
        self.assertEqual(self.built, [])

    def test_only_the_stale_ones_are_built_again(self):
        for name in self.order:
            self.build(name)
        self.built = []
        self.put("src/helper/pp_media.c", "/* helper, changed */\n")  # every program built from src/, and the previews
        self.put("scripts/stage_assets.py", "# assets, changed\n")
        self.assertEqual(self.ensure(), [])
        self.assertEqual(self.built, ["menu", "media-h700", "assets", "previews-h700"])

    def test_lz4_builds_both_programs_that_link_it_again(self):
        for name in self.order:
            self.build(name)
        self.built = []
        self.put("third_party/lz4/lz4.c", "/* lz4, changed */\n")  # the converter (with pp-menu) and pp-media
        self.assertEqual(self.ensure(), [])
        self.assertEqual(self.built, ["menu", "media-h700"])

    def test_missing_stamps_are_built(self):
        self.assertEqual(self.ensure(), [])
        self.assertEqual(self.built, ["menu", "media-h700", "ffmpeg-h700", "tinyalsa-h700", "assets",
                                      "ra-defaults-h700", "previews-h700"])

    def test_a_failed_build_stops_it(self):
        bad = self.ensure(lambda argv, cwd: subprocess.CompletedProcess(argv, 1))
        self.assertEqual(bad, [f"{MENU[0]}: the build failed: sh scripts/build_menu.sh"])


class TestVersions(unittest.TestCase):
    def test_it_reads_the_embedded_version(self):
        self.assertEqual(bs.embedded_versions(program("788b483-dirty")), ["788b483-dirty"])
        self.assertEqual(bs.embedded_versions(program(None)), [])

    def test_programs_from_this_tree_pass(self):
        self.assertEqual(bs.skew([("pp-menu", "a", program("788b483")), ("pp-media", "b", program("788b483"))],
                                 "788b483"), [])

    def test_a_helper_from_another_tree_is_refused(self):
        bad = bs.skew([("pp-menu", MENU[1], program("788b483")), ("pp-media", MEDIA, program("7a90b11"))], "788b483")
        self.assertEqual(bad, [f"programs built from another tree than this one (788b483): pp-menu ({MENU[1]}) "
                               f"788b483; pp-media ({MEDIA}) 7a90b11"])

    def test_two_programs_that_agree_with_each_other_but_not_the_tree_are_refused(self):
        self.assertEqual(len(bs.skew([("pp-menu", "a", program("7a90b11")), ("pp-media", "b", program("7a90b11"))],
                                     "788b483")), 1)

    def test_a_program_without_a_version_is_refused(self):
        bad = bs.skew([("pp-menu", "a", program("788b483")), ("pp-media", "b", program(None))], "788b483")
        self.assertIn("pp-media (b) with no version", bad[0])

    def test_a_dirty_build_does_not_pass_as_a_clean_one(self):
        self.assertTrue(bs.skew([("pp-menu", "a", program("788b483-dirty"))], "788b483"))

    def test_the_version_is_the_commit_and_never_a_tag(self):
        # a scratch repository: the version is the commit's 12-digit hash, the same with tags on it (a release's tag
        # changes no built byte), and -dirty with a tracked file changed
        tmp = tempfile.mkdtemp(prefix="pp-buildstamp-git-")
        saved = (bs.ROOT, bs._version, os.environ.pop("PP_VERSION", None))
        try:
            env = dict(os.environ, GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=os.devnull, GIT_AUTHOR_NAME="t",
                       GIT_AUTHOR_EMAIL="t@t", GIT_COMMITTER_NAME="t", GIT_COMMITTER_EMAIL="t@t")

            def git(*args):
                return subprocess.run(["git", "-C", tmp, *args], env=env, check=True, capture_output=True,
                                      text=True).stdout.strip()

            git("init", "-q")
            with open(os.path.join(tmp, "a.c"), "w") as fh:
                fh.write("int a;\n")
            git("add", "a.c")
            git("commit", "-q", "-m", "a")
            head = git("rev-parse", "HEAD")
            bs.ROOT = tmp
            seen = []
            for step in ("none", "annotated", "light"):
                if step == "annotated":
                    git("tag", "-a", "v1.0.0", "-m", "1.0.0")
                elif step == "light":
                    git("tag", "v1.0.1")
                bs._version = None
                seen.append(bs.version())
            self.assertEqual(seen, [head[:12]] * 3)
            with open(os.path.join(tmp, "a.c"), "a") as fh:
                fh.write("int b;\n")
            bs._version = None
            self.assertEqual(bs.version(), head[:12] + "-dirty")
        finally:
            bs.ROOT, bs._version, version = saved
            if version is not None:
                os.environ["PP_VERSION"] = version
            shutil.rmtree(tmp, ignore_errors=True)

    def test_every_describe_in_scripts_is_the_commit(self):
        # every git describe of scripts/ takes the commit as the version does (bs.DESCRIBE): --exclude=* and
        # --abbrev=12, so no tag reaches a build or the theme kit's name
        describe = re.compile(r"""describe["',\s]+--always""")
        found = []
        scripts = os.path.join(ROOT, "scripts")
        for name in sorted(os.listdir(scripts)):
            if name.endswith((".sh", ".py")) and os.path.isfile(os.path.join(scripts, name)):
                with open(os.path.join(scripts, name), encoding="utf-8") as fh:
                    found += [(f"scripts/{name}:{n}", line) for n, line in enumerate(fh, 1)
                              if describe.search(line) and not line.lstrip().startswith("#")]
        self.assertIn("scripts/make_theme_kit.py", {where.split(":")[0] for where, _ in found})
        for where, line in found:
            with self.subTest(where=where):
                self.assertRegex(line, r"""--exclude=['"]?\*""")
                self.assertIn("--abbrev=12", line)


class TestFrontendFolder(Scratch):
    OPTIONS = {"platform": "h700", "device": "rg40xxh", "no_assets": False, "no_art_book_next": False,
               "no_pixel": False, "no_noncommercial": False}
    BASE_PINS = {"pins": {"retroarch": "a" * 64}, "sources": {"retroarch": {"commit": "x"}}}

    def setUp(self):
        super().setUp()
        self.put(RETROARCH, b"\x7fELF ra")
        for name in bs.frontend_outputs("h700"):
            self.build(name)
        self.folder = os.path.join(self.root, "frontend-h700-rg40xxh")
        self.pack({"pp-menu": program("788b483"), "pp-media": program("788b483")})

    def pack(self, members, stamp=True):
        os.makedirs(os.path.join(self.folder, "release"), exist_ok=True)
        with open(os.path.join(self.folder, "frontend.json"), "w") as fh:
            json.dump({"release": {"cache_path": "release/x.zip"}}, fh)
        self.zip = os.path.join(self.folder, "release", "x.zip")
        with zipfile.ZipFile(self.zip, "w") as z:
            for name, data in members.items():
                z.writestr(name, data)
        if stamp:
            bs.write_zip_stamp(self.zip, bs.zip_doc(self.OPTIONS, self.BASE_PINS))
        elif os.path.exists(self.zip + ".stamp"):
            os.unlink(self.zip + ".stamp")

    def verify(self):
        return bs.verify(self.folder, base_pins_of=lambda chip: self.BASE_PINS)

    def test_a_current_folder_passes(self):
        self.assertEqual(self.verify(), [])

    def test_a_source_changed_after_packing(self):
        self.put("src/helper/pp_media.c", "/* helper, changed */\n")
        bad = self.verify()
        self.assertEqual(len(bad), 1)
        self.assertIn("x.zip: stale (media-h700, menu, previews-h700 changed)", bad[0])
        self.assertIn("pack it again: PLATFORM=h700 DEVICE=rg40xxh sh scripts/frontend.sh build none", bad[0])

    def test_finder_files_in_the_tree_keep_the_folder_current(self):
        for rel in ("scripts/.DS_Store", "lang/.DS_Store", "frontend/.DS_Store", ".DS_Store"):
            self.put(rel, b"Finder")
        self.assertEqual(self.verify(), [])
        self.put("lang/notes.txt", "x\n")
        self.assertIn("lang/notes.txt changed", self.verify()[0])

    def test_a_packer_input_changed_after_packing(self):
        self.put("lang/es.po", "msgid \"\"\n")
        self.assertIn("lang/es.po changed", self.verify()[0])

    def test_paperplanes_locks_changed_after_packing(self):
        self.BASE_PINS = {"pins": {"retroarch": "b" * 64}, "sources": self.BASE_PINS["sources"]}
        self.assertIn("PaperPlane's locks or sources", self.verify()[0])

    def test_a_zip_changed_after_its_stamp(self):
        with zipfile.ZipFile(self.zip, "a") as z:
            z.writestr("extra", b"x")
        self.assertIn("x.zip: not the zip stamped", self.verify()[0])

    def test_a_zip_without_a_stamp(self):
        self.pack({"pp-menu": program("788b483"), "pp-media": program("788b483")}, stamp=False)
        self.assertIn("x.zip: no stamp (packed without the build check)", self.verify()[0])

    def test_a_zip_with_a_helper_from_another_tree(self):
        self.pack({"pp-menu": program("788b483"), "pp-media": program("7a90b11")})
        bad = self.verify()
        self.assertEqual(len(bad), 1)
        self.assertIn("pp-media (x.zip:pp-media) 7a90b11", bad[0])


if __name__ == "__main__":
    unittest.main()
