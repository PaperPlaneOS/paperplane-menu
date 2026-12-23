#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""PLATFORM=rk3326 (the A10 Mini V4 and the R36S on Linux 7.2; src/chip/rk3326/kernel_rk3326_mainline.h) on its host build: the
kernel's module sets loaded with BusyBox's modprobe (a stand-in program here), the GPU's and the DDR's governors, the
shader cache's random pool, the early KMS hand-over, and the test-boot lines and files ("test boots only").
make host, then python3 -I tests/test_rk3326.py. Uses test_menu.py's stand-ins (fake display, scripted buttons,
stand-in RetroArch). With pp_testlog=1 each launch logs gpu_state at=launch, at=handover and at=exit, mixer at launch
and exit, ra_page_cache at the hand-over, RetroArch's wanted lines as ra_log, and keeps each game's RetroArch log as
retroarch-<boot>-<game>.txt; without it, none of these."""
import os
import sys
import unittest
import unittest.mock

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
sys.dont_write_bytecode = True
import test_menu as tm  # noqa: E402

BIN = tm.BIN  # out/host/pp-menu-host, or $PP_MENU_BIN
SKIP = "no rk3326 host build (make host)"


def stand_in_modprobe(path, log, fail=None):
    """A stand-in for BusyBox (PP_GPU_MODPROBE): each run's arguments one line in log; with fail, a run naming it
    prints BusyBox's message and exits 1."""
    body = 'echo "$*" >> "%s"\n' % log
    if fail:
        body += 'case " $* " in *" %s "*) echo "modprobe: can\'t load module %s: No such device" >&2; exit 1 ;; esac\n' % (fail, fail)
    with open(path, "w") as fh:
        fh.write("#!/bin/sh\n" + body + "exit 0\n")
    os.chmod(path, 0o755)


@unittest.skipUnless(os.path.exists(BIN), SKIP)
class TestTestBootLogs(tm.Base):
    SCRIPT = "waitall\npress A\nwait\npress A\nwaitlog menu_back\npress A\nwaitlog menu_back\nquit\n"

    def setUp(self):
        super().setUp()
        tm.touch(os.path.join(self.games, "Roms", "GBA", "G.gba"))
        self.logs = os.path.join(self.games, "PaperPlane", "logs")

    def test_not_on_a_normal_boot(self):
        r = self.menu.go(self.SCRIPT, env={"FAKE_RA_MODE": "errlog"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(r.stdout.count(" game_exit "), 2, r.stdout)
        for key in (" gpu_state ", " ra_log ", " mixer ", " devfreq ", " ra_page_cache ", " module_set ", " random_pool "):
            self.assertNotIn(key, r.stdout)
        self.assertEqual([n for n in os.listdir(self.logs) if n.startswith("retroarch-0")], [])

    def test_on_a_test_boot(self):
        r = self.menu.go(self.SCRIPT, env={"FAKE_RA_MODE": "errlog", "pp_testlog": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        # Per launch: launch, handover, exit, in that order, between game_launch and menu_back.
        for at in ("launch", "handover", "exit"):
            self.assertEqual(out.count(f" gpu_state at={at} "), 2, out)
        first = out[out.index(" game_launch "):out.index(" menu_back ")]
        self.assertLess(first.index("gpu_state at=launch"), first.index("gpu_state at=handover"))
        self.assertLess(first.index("gpu_state at=handover"), first.index(" game_exit "))
        self.assertLess(first.index(" game_exit "), first.index("gpu_state at=exit"))
        # The host has no GPU: every value says so.
        self.assertRegex(out, r"gpu_state at=exit runtime=- pd=- job_irqs=-1 pd_errors=-1 gpu_errors=-1 gpu_freq=- "
                              r"gpu_gov=- gpu_trans=-1 ddr_freq=- ddr_gov=- ddr_trans=-1 clk_gpu=- npll=- ms=\d+\n")
        # The mixer at launch and exit (no sound card on the host), never at the hand-over.
        self.assertEqual(out.count(" mixer at=launch -\n"), 2, out)
        self.assertEqual(out.count(" mixer at=exit -\n"), 2, out)
        self.assertNotIn("mixer at=handover", out)
        # The page cache of RetroArch and its libraries at each hand-over (no cachestat on the host: "-").
        self.assertEqual(out.count(" ra_page_cache cached_kib=0 size_kib=0 ra=- gles=- egl=- gbm=- glvnd=- egl_mesa=- "
                                   "gallium=- dri_gbm=- ld=- c=- stdcxx=- m=- asound=- drm=- z=- ms="), 2, out)
        self.assertLess(first.index("gpu_state at=handover"), first.index(" ra_page_cache "))
        self.assertIn("ra_log line='[ERROR] stand-in error line'", out)
        # Every game's log, by the boot's number, beside retroarch-last.txt.
        with open(os.path.join(self.logs, "boot_count.txt")) as fh:
            boot = int(fh.read())
        kept = sorted(n for n in os.listdir(self.logs) if n.startswith("retroarch-0"))
        self.assertEqual(kept, [f"retroarch-{boot:05d}-1.txt", f"retroarch-{boot:05d}-2.txt"])
        with open(os.path.join(self.logs, kept[-1])) as a, open(os.path.join(self.logs, "retroarch-last.txt")) as b:
            self.assertEqual(a.read(), b.read())

    def test_a_resume_at_power_on_keeps_its_own_boots_number(self):
        """A resume at power-on starts the game before the menu log's first flush: its RetroArch log carries this
        boot's number (the menu log's), not the previous boot's over that boot's log (otherwise boot 4's resume
        would be written as retroarch-00003-1.txt)."""
        rom = "Metroid (USA).gba"
        tm.touch(os.path.join(self.games, "Roms", "GBA", rom), b"rom bytes")
        hold = "waitall\npress A\nwait\npress A\ningame down POWER\nsleep 2000\nquit\n"
        r = self.menu.go(hold, env={"FAKE_RA_MODE": "wait", "pp_testlog": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("game_stop_poweroff reason=hold resume=1", r.stdout)
        with open(os.path.join(self.logs, "retroarch-00001-1.txt")) as fh:
            first = fh.read()
        # The next boot: a new tmpfs, so no log number yet.
        os.remove(os.path.join(self.run_dir, "log_no"))
        r = self.menu.go("ingame sleep 300\nwaitlog menu_back\nquit\n", env={"pp_testlog": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("resume_launch", r.stdout)
        names = sorted(n for n in os.listdir(self.logs) if n.startswith(("retroarch-0", "boot-0")))
        self.assertEqual(names, ["boot-00001.txt", "boot-00002.txt", "retroarch-00001-1.txt", "retroarch-00002-1.txt"])
        with open(os.path.join(self.logs, "retroarch-00001-1.txt")) as fh:
            self.assertEqual(fh.read(), first)  # the first boot's log as it was

    def test_the_gpus_state_from_sysfs(self):
        """The fields as a device gives them: runtime_status, genpd's state, Panfrost's job interrupts."""
        dev = os.path.join(self.sysfs, "bus", "platform", "devices", "ff400000.gpu", "power")
        os.makedirs(dev)
        with open(os.path.join(dev, "runtime_status"), "w") as fh:
            fh.write("error\n")
        pd = os.path.join(self.sysfs, "kernel", "debug", "pm_genpd", "gpu")
        os.makedirs(pd)
        with open(os.path.join(pd, "current_state"), "w") as fh:
            fh.write("on\n")
        proc = os.path.join(self.tmp, "proc")
        os.makedirs(proc)
        with open(os.path.join(proc, "interrupts"), "w") as fh:
            fh.write("           CPU0       CPU1       CPU2       CPU3\n"
                     " 60:          0          0          0          0  GICv2  77 Level     panfrost-gpu\n"
                     " 62:        123          4          0          5  GICv2  79 Level     panfrost-job\n")
        r = self.menu.go("waitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n",
                         env={"pp_testlog": "1", "PP_PROC": proc})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertRegex(r.stdout, r"gpu_state at=launch runtime=error pd=on job_irqs=132 pd_errors=-1 gpu_errors=-1 "
                                   r"gpu_freq=- gpu_gov=- gpu_trans=-1 ddr_freq=- ddr_gov=- ddr_trans=-1 clk_gpu=- npll=- ms=\d+\n")

    def devfreq(self, name, gov, cur, trans):
        d = os.path.join(self.sysfs, "class", "devfreq", name)
        os.makedirs(d)
        for f, v in (("governor", gov), ("cur_freq", cur)):
            with open(os.path.join(d, f), "w") as fh:
                fh.write(v + "\n")
        with open(os.path.join(d, "trans_stat"), "w") as fh:
            fh.write("     From  :   To\n           :  200000000  480000000   time(ms)\n"
                     f"Total transition : {trans}\n")
        return os.path.join(d, "governor")

    def test_the_clocks(self):
        """The GPU thread sets both governors (GPU first), devfreq, and gpu_state's clock fields."""
        gpu = self.devfreq("ff400000.gpu", "simple_ondemand", "520000000", 3)
        dmc = self.devfreq("dmc", "simple_ondemand", "666000000", 1)
        for clk, rate in (("clk_gpu", "520000000"), ("npll", "1040000000")):
            tm.touch(os.path.join(self.sysfs, "kernel", "debug", "clk", clk, "clk_rate"), (rate + "\n").encode())
        r = self.menu.go("waitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n", env={"pp_testlog": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertRegex(out, r" module_set set=dmc rc=0 ms=\d+\n")  # the host runs no program without PP_GPU_MODPROBE
        self.assertRegex(out, r" devfreq gpu=performance,520000000 ddr=performance,666000000 ms=\d+\n")
        self.assertLess(out.index(" module_set set=gpu "), out.index(" module_set set=dmc "))
        for path in (gpu, dmc):
            with open(path) as fh:
                self.assertEqual(fh.read().split("\n")[0], "performance")
        self.assertRegex(out, r"gpu_state at=launch runtime=- pd=- job_irqs=-1 pd_errors=-1 gpu_errors=-1 "
                              r"gpu_freq=520000000 gpu_gov=performance gpu_trans=3 ddr_freq=666000000 "
                              r"ddr_gov=performance ddr_trans=1 clk_gpu=520000000 npll=1040000000 ms=\d+\n")

    def test_no_dmc_devfreq(self):
        """No DDR devfreq device (its driver did not probe): nothing written for it and the DDR's fields say so."""
        gpu = self.devfreq("ff400000.gpu", "simple_ondemand", "480000000", 0)
        r = self.menu.go("waitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n", env={"pp_testlog": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertRegex(r.stdout, r" devfreq gpu=performance,480000000 ddr=- ms=\d+\n")
        with open(gpu) as fh:
            self.assertEqual(fh.read().split("\n")[0], "performance")


@unittest.skipUnless(os.path.exists(BIN), SKIP)
class TestModules(tm.Base):
    """The kernel's module sets with BusyBox's modprobe (kernel_mainline.h pp_module_load, pp_modules_load): sound at
    the first sound set-up, then the GPU's thread: panfrost, a launch let go, then the DDR rate driver; one modprobe
    per set (-a for more than one name), one module_set line each on a test boot, or when the set failed. Ports:
    test_rk3326_ports.py."""
    SCRIPT = "waitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n"

    def setUp(self):
        super().setUp()
        tm.touch(os.path.join(self.games, "Roms", "GBA", "G.gba"))
        self.prog = os.path.join(self.tmp, "fake-modprobe")
        self.args = os.path.join(self.tmp, "modprobe-args")

    def test_the_sets_in_order(self):
        stand_in_modprobe(self.prog, self.args)
        r = self.menu.go(self.SCRIPT, env={"PP_GPU_MODPROBE": self.prog, "pp_testlog": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        with open(self.args) as fh:
            self.assertEqual(fh.read(), "modprobe -a snd_soc_rockchip_i2s snd_soc_rk817 snd_soc_simple_card\n"
                                        "modprobe panfrost\nmodprobe -a rockchip_dfi px30_dmc\n")
        out = r.stdout
        for s in ("sound", "gpu", "dmc"):
            self.assertRegex(out, r" module_set set=%s rc=0 ms=\d+\n" % s)
            self.assertEqual(out.count(" module_set set=%s " % s), 1, out)
        self.assertLess(out.index(" first_frame "), out.index(" module_set set=sound "))
        self.assertLess(out.index(" module_set set=sound "), out.index(" module_set set=gpu "))
        self.assertRegex(out, r" game_prepare gpu=ready gpu_rc=0 gpu_wait_ms=\d+ ")
        self.assertNotIn("ml_wifi_conf", out)  # Wi-Fi's device file is the builder's (no bind mount)

    def test_a_failure_is_logged_and_the_game_starts(self):
        stand_in_modprobe(self.prog, self.args, fail="panfrost")
        r = self.menu.go(self.SCRIPT, env={"PP_GPU_MODPROBE": self.prog})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertRegex(r.stdout, r" module_set set=gpu rc=1 ms=\d+ out='modprobe: can\?t load module panfrost: "
                                   r"No such device'\n")
        self.assertRegex(r.stdout, r" game_prepare gpu=failed gpu_rc=1 ")
        self.assertIn(" game_exit ", r.stdout)
        self.assertIn("modprobe -a rockchip_dfi px30_dmc\n", open(self.args).read())  # tried all the same
        self.assertNotIn(" module_set set=dmc ", r.stdout)  # a normal boot: only the failure's line
        self.assertNotIn(" module_set set=sound ", r.stdout)

    def test_no_program_on_the_host(self):
        r = self.menu.go(self.SCRIPT, env={"pp_testlog": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertRegex(r.stdout, r" module_set set=sound rc=0 ms=\d+\n")
        self.assertFalse(os.path.exists(self.args))

    def test_no_line_on_a_normal_boot(self):
        """Test instrumentation stays test-only: a set that loads logs nothing on a normal boot."""
        stand_in_modprobe(self.prog, self.args)
        r = self.menu.go(self.SCRIPT, env={"PP_GPU_MODPROBE": self.prog})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("modprobe panfrost\n", open(self.args).read())
        self.assertNotIn(" module_set ", r.stdout)


@unittest.skipUnless(os.path.exists(BIN), SKIP)
class TestShaderCache(tm.Base):
    """The shader cache (kernel_mainline.h): as the H700's, on for a game once the random pool is ready; the GPU
    thread's pool wait (random_pool, kernel_rk3326_mainline.h)."""
    SCRIPT = "waitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n"
    MESA_OFF = {"MESA_SHADER_CACHE_DISABLE": "true", "MESA_DISK_CACHE_MULTI_FILE": "false"}

    def setUp(self):
        super().setUp()
        tm.touch(os.path.join(self.games, "Roms", "GBA", "G.gba"))

    def env(self):
        with open(os.path.join(self.run_dir, "ra-env")) as fh:
            return fh.read().splitlines()

    def test_on_once_the_pool_is_ready(self):
        r = self.menu.go(self.SCRIPT, env=dict(self.MESA_OFF, pp_testlog="1"))
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        env = self.env()
        self.assertIn("MESA_SHADER_CACHE_DIR=%s/PaperPlane/shader-cache" % self.games, env)
        self.assertFalse([l for l in env if l.startswith(("MESA_SHADER_CACHE_DISABLE=", "MESA_DISK_CACHE_MULTI_FILE="))])
        self.assertIn(" shader_cache on=1\n", r.stdout)
        self.assertRegex(r.stdout, r" random_pool ready=1 ms=\d+\n")
        self.assertLess(r.stdout.index(" module_set set=gpu "), r.stdout.index(" random_pool "))

    def test_off_before_the_pool_is_ready(self):
        r = self.menu.go(self.SCRIPT, env=dict(self.MESA_OFF, pp_testlog="1", PP_FAKE_RANDOM_POOL="wait"))
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        env = self.env()
        self.assertIn("MESA_SHADER_CACHE_DISABLE=true", env)
        self.assertIn("MESA_DISK_CACHE_MULTI_FILE=false", env)
        self.assertFalse([l for l in env if l.startswith("MESA_SHADER_CACHE_DIR=")])
        self.assertIn(" shader_cache on=0\n", r.stdout)
        self.assertRegex(r.stdout, r" random_pool ready=0 ms=\d+\n")

    def test_on_a_normal_boot_with_no_lines(self):
        r = self.menu.go(self.SCRIPT, env=self.MESA_OFF)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("MESA_SHADER_CACHE_DIR=%s/PaperPlane/shader-cache" % self.games, self.env())
        for key in (" shader_cache ", " random_pool ", " ml_shader_cache "):
            self.assertNotIn(key, r.stdout)

    def test_no_cache_count_line(self):
        """No test-only file count: no ml_shader_cache line, even on a test boot."""
        tm.touch(os.path.join(self.games, "PaperPlane", "shader-cache", "mesa_shader_cache", "ab", "0123"))
        r = self.menu.go(self.SCRIPT, env={"pp_testlog": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn(" gpu_state at=exit ", r.stdout)
        self.assertNotIn("ml_shader_cache", r.stdout)



@unittest.skipUnless(os.path.exists(BIN), SKIP)
class TestEarlyHandover(tm.Base):
    """PP_KMS_EARLY (kernel_rk3326_mainline.h): on 7.2 fb0 is a shadow copied to the screen every 50 ms, so the menu
    takes its own KMS buffer once the first systems screen is up, not at the first game; the first frame stays on fb0,
    and a game later finds the hand-over done (one line a boot)."""

    def test_on_kms_before_any_game(self):
        tm.touch(os.path.join(self.games, "Roms", "GBA", "G.gba"))
        r = self.menu.go("waitall\nwaitlog display_handover to=kms\npress A\nwait\npress A\nwaitlog menu_back\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertIn("first_frame ms_since_start=", out)
        self.assertIn(" display=fake ", out[out.index("first_frame"):].splitlines()[0] + " ")  # the host's fb0
        self.assertEqual(out.count(" display_handover to=kms "), 1, out)
        self.assertLess(out.index(" systems_ready "), out.index(" display_handover to=kms "))
        self.assertLess(out.index(" display_handover to=kms "), out.index(" game_launch "))
        self.assertRegex(out, r" menu_back .* display=fake-kms\n")  # the host's KMS

    def test_the_hand_over_leaves_fb0_black(self):
        """fb0 comes back when the menu exits, and the text console draws on it only at its first text: no old picture."""
        r = self.menu.go("waitlog display_handover to=kms\nsnap menu\nquit\n", env={"PP_FAKE_KMS_OWN_MEMORY": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        frames = {}
        for name in ("fb0_left", "menu"):
            with open(os.path.join(self.frames, name + ".fb"), "rb") as fh:
                frames[name] = set(fh.read())
        self.assertEqual(frames["fb0_left"], {0})
        self.assertNotEqual(frames["menu"], {0})


class TestCorePins(unittest.TestCase):
    """The packer checks the RK3326's cores against their pins, as the H700's: a changed core, or one without a pin, is
    refused and nothing is written. The pins are PaperPlane's locks (its locks/packages/libretro/pins.json, the cores'
    :rk3326 builds; scripts/stage_packages.py pins)."""

    def setUp(self):
        if not os.path.isdir(os.path.join(ROOT, "out", "cores")) or not os.path.isdir(os.path.join(ROOT, "out", "retroarch")):
            self.skipTest("no RK3326 cores or RetroArch (out/cores, out/retroarch: scripts/stage_packages.py)")

    def test_every_packed_core_is_pinned_and_as_pinned(self):
        import contextlib
        import io
        import shutil
        import tempfile
        sys.path.insert(0, os.path.join(ROOT, "scripts"))
        import make_frontend as mf
        import stage_packages as sp
        try:
            pins = sp.pins("rk3326")
        except sp.StageError as exc:
            self.skipTest(f"no PaperPlane checkout with the locks: {exc}")
        self.assertEqual(sorted(k for k in pins if k.startswith("cores/")), sorted("cores/" + c for c in sp.cores_of("rk3326")))
        tmp = tempfile.mkdtemp(prefix="pp-rk3326-pins-")
        try:
            cores = os.path.join(tmp, "cores")
            shutil.copytree(os.path.join(ROOT, "out", "cores"), cores)
            cfg = dict(mf.CHIPS["rk3326"], cores=cores, out=os.path.join(tmp, "out"))
            args = type("A", (), {"device": None, "no_assets": True})()
            core = "gpsp_libretro.so"
            with open(os.path.join(cores, core), "ab") as fh:
                fh.write(b"x")
            with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()) as err:
                mf.pack("rk3326", args, cfg)
            self.assertIn("%s is not as its lock says (PaperPlane's locks/packages/libretro/pins.json)" % core,
                          err.getvalue())
            self.assertFalse(os.path.exists(cfg["out"]))
            cfg = dict(mf.CHIPS["rk3326"], cores=os.path.join(ROOT, "out", "cores"), out=os.path.join(tmp, "out"))
            no_core = {k: v for k, v in pins.items() if k != "cores/" + core}
            with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()) as err:
                mf.pack("rk3326", args, cfg, pins=no_core)
            self.assertIn("%s has no lock (PaperPlane's locks/packages/libretro/pins.json)" % core, err.getvalue())
            self.assertFalse(os.path.exists(cfg["out"]))
        finally:
            shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    unittest.main()
