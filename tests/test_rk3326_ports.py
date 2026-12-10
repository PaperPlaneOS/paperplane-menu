#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Ports (src/features/ports.h) on PLATFORM=rk3326's host build (the RK3326 on Linux 7.2): what differs from the H700's
(kernel_rk3326_mainline.h "Ports"): this device's controller line and ids, and the panel's 180-degree turn for SDL
unless pp_rotate=0. loop and squashfs by BusyBox's modprobe as on the H700 (the modules on the root). The rest is
test_ports.py's (the same code).

  make host
  python3 -I tests/test_rk3326_ports.py
"""
import os
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
ML_BIN = os.environ.get("PP_MENU_BIN_RK3326", os.path.join(ROOT, "out", "host", "pp-menu-host"))
os.environ["PP_MENU_BIN"] = ML_BIN  # test_h700 (test_ports' base) reads it when imported
sys.path.insert(0, HERE)
sys.dont_write_bytecode = True
import test_ports as tp  # noqa: E402
from test_h700 import read, write  # noqa: E402

PAD = ("1900bb3e4b4800000011000000010000,GO-Super Gamepad,crc:3ebb,a:b1,b:b0,back:b12,dpdown:b9,dpleft:b10,"
       "dpright:b11,dpup:b8,guide:b16,leftshoulder:b4,leftstick:b14,lefttrigger:b6,leftx:a0,lefty:a1,rightshoulder:b5,"
       "rightstick:b15,righttrigger:b7,rightx:a2,righty:a3,start:b13,x:b2,y:b3,platform:Linux,\n")
GO = "wait\nwaitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n"


@unittest.skipUnless(os.path.exists(ML_BIN), "no rk3326 host build (make host)")
class TestRk3326Ports(tp.Ports):
    GAMEPAD = PAD
    fake_pad = tp.TestPortLogsAndControls.fake_pad

    def env_of_port(self):
        return read(os.path.join(self.run_dir, "port", "env")).splitlines()

    def test_no_sdl_frame_log_on_a_test_boot(self):
        """SDL's frame log (SDL_KMSDRM_STATS) is the H700's test-boot record (the menu reads it back there only,
        main.c); a port here never gets it, test boot or not."""
        self.port("Game.sh", "exit 0\n")
        for word in ("1", None):
            r = self.go(GO, env={"pp_testlog": word})
            self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
            self.assertFalse([e for e in self.env_of_port() if e.startswith("SDL_KMSDRM_STATS=")], word)

    def test_loop_and_squashfs_by_modprobe(self):
        self.port("Game.sh", "exit 0\n")
        r = self.go(GO)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(read(os.path.join(self.run_dir, "busybox-args")), "modprobe loop\nmodprobe squashfs\n")
        self.assertNotIn("module_set set=ports", r.stdout)
        self.assertNotIn("ports_userland", r.stdout)
        self.assertFalse([e for e in self.env_of_port() if e.startswith("LIBGL_")])
        self.assertIn("ports_prepare links=0 loop_rc=0 squashfs_rc=0 home=0 ms=", r.stdout)
        self.assertIn("port_exit rc=0", r.stdout)

    def test_the_panel_turn_unless_pp_rotate_0(self):
        self.port("Game.sh", "exit 0\n")
        r = self.go(GO)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("SDL_KMSDRM_ROTATION=180", self.env_of_port())
        r = self.go(GO, env={"pp_rotate": "0"})  # the host build's command line is its environment
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertFalse([e for e in self.env_of_port() if e.startswith("SDL_KMSDRM_ROTATION=")])

    def test_retroarchs_rotation_for_ports_only_on_an_upright_panel(self):
        """RetroArch's ports (usr/bin/retroarch) read retroarch.cfg's video_rotation 2 (the V4's mounting): with
        pp_rotate=0 (the R36S) the menu writes video_rotation 0 for them, once a boot; on the V4 nothing."""
        cfg = os.path.join(self.run_dir, "retroarch-ports-runtime.cfg")
        self.port("Game.sh", "exit 0\n")
        r = self.go(GO)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertFalse(os.path.exists(cfg))
        self.assertNotIn("ports_ra_rotation", r.stdout)
        r = self.go(GO, env={"pp_rotate": "0"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual([l for l in read(cfg).splitlines() if not l.startswith("#")], ['video_rotation = "0"'])
        self.assertEqual(r.stdout.count(" ports_ra_rotation video_rotation=0 rc=0"), 1, r.stdout)

    def test_portmasters_database_is_this_devices_line(self):
        db = os.path.join(self.ports, "PortMaster", "gamecontrollerdb.txt")
        write(db, "x" * 470000)
        self.port("Game.sh", "exit 0\n")
        r = self.go(GO)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(read(db), PAD)

    def test_an_external_controller_hides_this_devices_pad(self):
        sysin = os.path.join(self.tmp, "sysinput")
        self.fake_pad(sysin, "event2", "GO-Super Gamepad", 0x19, 0x484b, 0x1100, 0x100, [0x130, 0x131])
        self.fake_pad(sysin, "event5", "Nintendo Switch Pro Controller", 5, 0x057e, 0x2009, 0x8001, [0x130, 0x13c])
        self.port("Game.sh", "exit 0\n")
        r = self.go(GO, env={"PP_PORTS_SYSINPUT": sysin})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("port_players pads=1 builtin_hidden=1 same_ids=0", r.stdout)
        self.assertIn("SDL_GAMECONTROLLER_IGNORE_DEVICES=0x484b/0x1100", self.env_of_port())



@unittest.skipUnless(os.path.exists(ML_BIN), "no rk3326 host build (make host)")
class TestRk3326SettingsRows(tp.TestSettingsRows):
    """The H700's order and rows (src/core/ui.c, one list), with this platform's differences: Power off delay always
    (rtc0's alarm), no Bluetooth. "Install PortMaster" after File transfer, as on the H700."""

    def test_no_auto_power_off_without_rtc1(self):
        self.games_in("GBA", "Game.gba")
        self.assertEqual(self.rows(rtc1=False), self.expected())

    def test_ssh_and_bluetooth_after_wifi(self):
        self.games_in("GBA", "Game.gba")
        for path in (os.path.join(self.wlib, "ppssh"), os.path.join(self.tmp, "dropbear")):
            write(path, "#!/bin/sh\nexit 0\n")
            os.chmod(path, 0o755)
        write(os.path.join(self.tmp, "ppbt-device.conf"), "")
        rows = self.rows({"PP_DROPBEAR": os.path.join(self.tmp, "dropbear"),
                          "PP_PPBT_CONF": os.path.join(self.tmp, "ppbt-device.conf")})
        want = self.expected()
        want.insert(want.index("wifi") + 1, "ssh")  # no Bluetooth on this platform
        self.assertEqual(rows, want)

if __name__ == "__main__":
    unittest.main()
