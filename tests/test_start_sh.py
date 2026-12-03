#!/usr/bin/env python3
"""start.sh, one for every chip (frontend/shared/overlay/frontend/paperplane/start.sh, packed into the RK3326's folder
too: scripts/make_frontend.py SHARED): what it passes on, and what it does on a crash. Uses the host's sh and a
stand-in for PaperPlane's common.sh. PaperPlane's real common.sh is read by a check at the end, so that a rename there
is noticed. The H700's own checks (the small BusyBox runs it) are tests/test_h700_package.py's.
Run with: python3 -I tests/test_start_sh.py"""
import os
import shutil
import subprocess
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
START = os.path.join(ROOT, "frontend", "shared", "overlay", "frontend", "paperplane", "start.sh")
BASE = os.environ.get("PAPERPLANE_BASE", os.path.join(os.path.dirname(ROOT), "paperplane"))  # beside this one


class TestStart(unittest.TestCase):
    START = START

    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="pp-start-")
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

    def run_with(self, body):
        menu = os.path.join(self.dir, "pp-menu")
        with open(menu, "w") as fh:
            fh.write("#!/bin/sh\n" + body + "\n")
        os.chmod(menu, 0o755)
        return self.run_with_menu_written()

    def run_with_menu_written(self):
        env = dict(os.environ, PAPERPLANE_FRONTEND_FOLDER=self.dir, PAPERPLANE_LIB=self.lib, PAPERPLANE_GAMES=self.games,
                   PAPERPLANE_RUN=self.run_dir, PAPERPLANE_BUILD_ID="pp-test", PP_CMDLINE=self.cmdline)
        for name in ("MALLOC_ARENA_MAX", "LD_LIBRARY_PATH", "MESA_SHADER_CACHE_DISABLE", "MESA_DISK_CACHE_MULTI_FILE", "GBM_BACKENDS_PATH",
                     "MESA_SHADER_CACHE_SHOW_STATS", "__EGL_VENDOR_LIBRARY_FILENAMES"):
            env.pop(name, None)
        return subprocess.run(["sh", self.START], env=env, capture_output=True, text=True)

    def test_environment_for_the_game(self):
        """MALLOC_ARENA_MAX=1 and Mesa's two cache variables; no library path and no GBM or EGL vendor path: the
        libraries and Mesa are at Debian's paths on every chip's root."""
        r = self.run_with('printf "[%s]" "$MALLOC_ARENA_MAX" "${LD_LIBRARY_PATH-unset}" "$MESA_SHADER_CACHE_DISABLE" '
                          '"$MESA_DISK_CACHE_MULTI_FILE" "${GBM_BACKENDS_PATH-unset}" '
                          '"${__EGL_VENDOR_LIBRARY_FILENAMES-unset}"')
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout, "[1][unset][true][false][unset][unset]")

    def test_clean_exit_leaves_no_crash_log(self):
        r = self.run_with("exit 0")
        self.assertEqual(r.returncode, 0)
        self.assertFalse(os.path.exists(os.path.join(self.games, "PaperPlane")))

    def test_cannot_start_passes_78(self):
        r = self.run_with("exit 78")
        self.assertEqual(r.returncode, 78)
        self.assertFalse(os.path.exists(os.path.join(self.games, "PaperPlane")))

    def test_crash_is_logged_and_passed_on(self):
        r = self.run_with("kill -SEGV $$")
        self.assertEqual(r.returncode, 139, r.stderr)
        with open(os.path.join(self.games, "PaperPlane", "logs", "menu-crashes.txt")) as fh:
            text = fh.read()
        self.assertIn("rc=139", text)
        self.assertIn("uptime=12.34", text)
        self.assertIn("first_frame", text)
        with open(os.path.join(self.run_dir, "notes")) as fh:
            self.assertIn("rc=139", fh.read())

    def test_dev_menu_only_with_the_word(self):
        dev = os.path.join(self.games, "PaperPlane", "dev")
        os.makedirs(dev)
        with open(os.path.join(dev, "pp-menu"), "w") as fh:
            fh.write('#!/bin/sh\necho dev-menu "$PP_RETROARCH"\n')
        os.chmod(os.path.join(dev, "pp-menu"), 0o755)
        open(os.path.join(dev, "retroarch"), "w").close()
        r = self.run_with("echo root-menu")
        self.assertEqual(r.stdout.strip(), "root-menu")
        with open(self.cmdline, "w") as fh:
            fh.write("root=/dev/mmcblk0p2 ro frontend=paperplane pp_dev=1\n")
        r = self.run_with("echo root-menu")
        self.assertEqual(r.stdout.strip(), "dev-menu " + os.path.join(dev, "retroarch"))

    def test_dev_retroarch_settings_files(self):
        dev = os.path.join(self.games, "PaperPlane", "dev")
        os.makedirs(dev)
        for name in ("retroarch.cfg", "retroarch-protected.cfg", "retroarch-defaults.cfg"):
            open(os.path.join(dev, name), "w").close()
        body = 'printf "%s\\n" "${PP_RETROARCH_CFG:-none}" "${PP_RETROARCH_PROTECTED:-none}" "${PP_RETROARCH_DEFAULTS:-none}"'
        r = self.run_with(body)
        self.assertEqual(r.stdout.split(), ["none", "none", "none"])  # not without pp_dev=1
        with open(self.cmdline, "w") as fh:
            fh.write("root=/dev/mmcblk0p2 ro frontend=paperplane pp_dev=1\n")
        r = self.run_with(body)
        self.assertEqual(r.stdout.split(), [os.path.join(dev, "retroarch.cfg"), os.path.join(dev, "retroarch-protected.cfg"),
                                            os.path.join(dev, "retroarch-defaults.cfg")])

    def test_base_still_has_what_start_sh_uses(self):
        with open(os.path.join(BASE, "system", "lib", "paperplane", "common.sh")) as fh:
            common = fh.read()
        for name in ("note()", "mount_games()", "uptime_now()"):
            self.assertIn(name, common)


if __name__ == "__main__":
    unittest.main(verbosity=1)
