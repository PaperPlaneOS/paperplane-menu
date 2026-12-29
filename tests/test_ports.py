#!/usr/bin/env python3
"""Ports (src/features/ports.h) on the H700 host build: the list of scripts, a port's launch (bash in its own
process group, HOME and PATH, the links and modules before the first port, its output on GAMES in its own
log, PortMaster's controller database made the pad's line, its libgl_PaperPlane.txt written), a Power hold stopping the
whole group, nothing left running after it, and Settings > Install PortMaster.

  PP_MENU_BIN=out/host-h700/pp-menu-host python3 -I tests/test_ports.py
"""
import errno
import os
import re
import signal
import subprocess
import sys
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.dont_write_bytecode = True
from test_h700 import BIN, Base, WifiBase, read, write  # noqa: E402
import test_h700  # noqa: E402  (TestHdmi.sound_rig, by the module: its tests are not run here)
import exec_cache  # noqa: E402  stand-ins written once and linked (macOS's first-exec check)

# A stand-in for /bin/bash: runs the script with /bin/sh after writing what it got.
FAKE_BASH = """#!/bin/sh
out="$PAPERPLANE_RUN/port"
mkdir -p "$out"
printf '%s\\n' "$@" > "$out/args"
pwd > "$out/cwd"
env > "$out/env"
ps -o pgid= -p $$ | tr -d ' ' > "$out/pgid"
echo $$ > "$out/pid"
exec /bin/sh "$@"
"""
# A stand-in BusyBox: records modprobe's arguments.
FAKE_BUSYBOX = """#!/bin/sh
echo "$*" >> "$PAPERPLANE_RUN/busybox-args"
"""


# The device's gamepad line in PaperPlane's gamecontrollerdb.txt (PaperPlane's image/ports.py gamepad_line; the RG SP's
# and the RG34XX's): what SDL_GAMECONTROLLERCONFIG_FILE names on the device.
H700_PAD = ("19007b94010000000100000000010000,gpio-keys-gamepad,crc:947b,a:b1,b:b0,back:b8,dpdown:b12,dpleft:b13,"
            "dpright:b14,dpup:b11,guide:b10,leftshoulder:b4,lefttrigger:b6,rightshoulder:b5,righttrigger:b7,start:b9,"
            "x:b3,y:b2,platform:Linux,\n")


def gone(test, pid, limit_s=2.0):
    """Fails unless process PID is gone within LIMIT_S: killed with the port's group, it is reaped by its new parent
    a moment later (until then it is still there to os.kill)."""
    end = time.monotonic() + limit_s
    while True:
        try:
            os.kill(pid, 0)
        except ProcessLookupError:
            return
        if time.monotonic() >= end:
            test.fail("process %d still there after %.0f s" % (pid, limit_s))
        time.sleep(0.02)


class Ports(Base):
    GAMEPAD = H700_PAD  # PaperPlane's line for this chip's devices

    def setUp(self):
        super().setUp()
        self.gamepad_db = os.path.join(self.tmp, "gamecontrollerdb.txt")
        write(self.gamepad_db, "# PaperPlane: this device's gamepad\n" + self.GAMEPAD)
        self.dev = os.path.join(self.tmp, "dev")
        os.makedirs(self.dev)
        self.bash = os.path.join(self.tmp, "fake-bash")
        exec_cache.install(self.bash, FAKE_BASH)
        self.busybox = os.path.join(self.tmp, "fake-busybox")
        exec_cache.install(self.busybox, FAKE_BUSYBOX)
        self.ports = os.path.join(self.games, "Roms", "ports")

    def env(self, extra=None):
        e = {"PP_PORTS_DEV": self.dev, "PP_PORTS_BASH": self.bash, "PP_PORTS_BUSYBOX": self.busybox,
             "PP_PORTS_SYSINPUT": os.path.join(self.tmp, "no-sysinput"), "SDL_GAMECONTROLLERCONFIG_FILE": self.gamepad_db}
        e.update(extra or {})
        return super().env(e)

    def port(self, name, body):
        write(os.path.join(self.ports, name), "#!/bin/bash\n" + body)


class TestPortsOnBluetooth(Ports):
    def test_a_ports_sound_goes_to_the_headphones(self):
        """While Bluetooth headphones play (main.c sound_route), a port's ALSA default is pp_bt_mix (ports.h
        pp_ports_sound)."""
        env = test_h700.bt_stand_in(self.tmp)
        test_h700.bt_headphones_playing(self, env)
        self.port("Game.sh", "true\n")
        r = self.go("wait\nwaitall\nwaitlog bt_sound to=bluetooth\npress A\nwait\npress A\nwaitlog menu_back\nquit\n", env=env)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("port_exit rc=0", r.stdout)
        self.assertIn("PP_ALSA_PCM=pp_bt_mix", read(os.path.join(self.run_dir, "port", "env")).splitlines())


class TestPortsList(Ports):
    def test_only_the_scripts_at_the_top_show_and_ports_is_last(self):
        """Ports lists the .sh files of Roms/ports, never its folders (PortMaster's, the ports' own) or
        other files; it is the last system; the first entry by name runs."""
        self.games_in("GBA", "Game.gba")
        self.port("Zeta.sh", "echo zeta > \"$PAPERPLANE_RUN/ran\"\n")
        self.port("Alpha Game.sh", "echo alpha > \"$PAPERPLANE_RUN/ran\"\n")
        write(os.path.join(self.ports, "PortMaster", "PortMaster.sh"), "#!/bin/bash\n")
        write(os.path.join(self.ports, "alphagame", "data.txt"), "x")
        write(os.path.join(self.ports, "notes.txt"), "x")
        r = self.go("wait\nwaitall\npress DOWN\npress A\nwait\npress A\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("systems_ready count=2", r.stdout)
        self.assertEqual(read(os.path.join(self.run_dir, "ran")), "alpha\n")
        self.assertIn("port_launch script=%s/Alpha Game.sh" % self.ports, r.stdout)
        self.assertNotIn("game_launch", r.stdout)
        self.assertRegex(r.stdout, r"roms_read folders=\d+ systems=1[0-9a-f]{7} there=")

    def test_y_on_a_port_does_nothing(self):
        """A port has no state to start without: Y in the Ports list starts nothing (its footer has no Y)."""
        self.port("Alpha.sh", "echo alpha > \"$PAPERPLANE_RUN/ran\"\n")
        r = self.go("wait\nwaitall\npress A\nwait\npress Y\nsleep 300\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotIn("port_launch", r.stdout)
        self.assertFalse(os.path.exists(os.path.join(self.run_dir, "ran")))

    def test_a_folder_alone_does_not_show_ports(self):
        write(os.path.join(self.ports, "PortMaster", "PortMaster.sh"), "#!/bin/bash\n")
        r = self.go("wait\nwaitall\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("systems_ready count=0", r.stdout)
        self.assertRegex(r.stdout, r"roms_read folders=\d+ systems=[0-9a-f]{1,7} there=1[0-9a-f]{7} ")


class TestPortsArtBook(Ports):
    THEMES = os.environ.get("PP_THEMES_DIR", os.path.join(os.path.dirname(HERE), "out", "theme"))

    @unittest.skipUnless(os.path.isdir(os.path.join(THEMES, "art-book-next")), "no Art Book Next build (python3 -I scripts/build_theme.py)")
    def test_ports_with_the_fallback_art(self):
        """Ports has no art of its own in the packs: the carousel shows it with the fallback entry's art and its name."""
        self.games_in("GBA", "Game.gba")
        self.port("Game.sh", "exit 0\n")
        write(os.path.join(self.games, "PaperPlane", "settings.txt"), "theme=art-book-next\n")
        r = self.go("wait\nwaitall\nwaittheme\npress RIGHT\nwaittheme\nsnap ports\nquit\n", env={"PP_THEMES_DIR": self.THEMES})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("theme=art-book-next", r.stdout)
        self.assertRegex(r.stdout, r"artbook_load after_ms=\d+ .* missing=\d+")
        self.keep("ports", "ports-02-artbook")


class TestPortLaunch(Ports):
    def test_bash_its_folder_home_path_group_links_and_modules(self):
        self.port("Game.sh", "echo hello from the port\nsleep 30 &\necho $! > \"$PAPERPLANE_RUN/child\"\n")
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n",
                    env={"MALLOC_ARENA_MAX": "1", "PATH": "/bin:/usr/bin", "HOME": "/run/user/0",
                         "PP_RA_PORT_MAP": "0,0,1,2"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        # As a game's launch: the port starts, then the list fades to black while it does.
        self.assertLess(r.stdout.index("port_launch "), r.stdout.index("game_spawn since_key_ms="))
        self.assertRegex(r.stdout, r"launch_fade kind=fade frames=\d+ label=\d why=\w+ ")
        out = os.path.join(self.run_dir, "port")
        script = os.path.join(self.ports, "Game.sh")
        self.assertEqual(read(os.path.join(out, "args")), script + "\n")
        self.assertEqual(os.path.realpath(read(os.path.join(out, "cwd")).strip()), os.path.realpath(self.ports))
        env = read(os.path.join(out, "env")).splitlines()
        self.assertIn("HOME=%s/Saves/ports" % self.games, env)
        self.assertIn("PATH=/frontend/paperplane/ports-bin:/usr/bin:/bin:/usr/sbin:/sbin", env)
        # PaperPlane's Ports-only libraries (libudev-zero) first; the menu's own environment has no library path.
        self.assertEqual([e for e in env if e.startswith("LD_LIBRARY_PATH=")],
                         ["LD_LIBRARY_PATH=/usr/lib/aarch64-linux-gnu/ports"])
        self.assertFalse([e for e in env if e.startswith("MALLOC_ARENA_MAX=")])
        self.assertFalse([e for e in env if e.startswith("LIBGL_")])  # gl4es is PortMaster's choice (libgl_PaperPlane.txt)
        self.assertFalse([e for e in env if e.startswith("PP_FADE_IN_MS=")])  # RetroArch's fade-in alone
        self.assertIn("TZ=UTC0", env)
        self.assertFalse([e for e in env if e.startswith("PP_RA_PORT_MAP=")])  # RetroArch's shared player 1: games only
        self.assertEqual(read(os.path.join(out, "pgid")).strip(), read(os.path.join(out, "pid")).strip())
        self.assertTrue(os.path.isdir(os.path.join(self.games, "Saves", "ports")))
        self.assertEqual(os.readlink(os.path.join(self.dev, "fd")), "/proc/self/fd")
        self.assertEqual(os.readlink(os.path.join(self.dev, "stderr")), "/proc/self/fd/2")
        self.assertEqual(read(os.path.join(self.run_dir, "busybox-args")), "modprobe loop\nmodprobe squashfs\n")
        self.assertIn("ports_prepare links=0 loop_rc=0 squashfs_rc=0 home=0 ms=", r.stdout)
        self.assertIn("hello from the port", read(os.path.join(self.games, "PaperPlane", "logs", "ports", "Game.txt")))
        self.assertNotIn("ports_controls", r.stdout)  # no PortMaster folder: nothing written
        self.assertNotIn("ports_libgl", r.stdout)
        self.assertIn("port_exit rc=0", r.stdout)
        self.assertNotIn("The game stopped with an error", r.stdout)
        self.assertFalse(os.path.exists(os.path.join(self.run_dir, "retroarch-runtime.cfg")))  # RetroArch's only
        child = int(read(os.path.join(self.run_dir, "child")))
        gone(self, child)  # what the port left running is gone with it

    def test_ports_library_folder_before_an_inherited_path(self):
        self.port("Game.sh", "exit 0\n")
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n",
                    env={"LD_LIBRARY_PATH": "/opt/x:/opt/y"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        env = read(os.path.join(self.run_dir, "port", "env")).splitlines()
        self.assertEqual([e for e in env if e.startswith("LD_LIBRARY_PATH=")],
                         ["LD_LIBRARY_PATH=/usr/lib/aarch64-linux-gnu/ports:/opt/x:/opt/y"])

    def test_the_d_pad_as_a_stick_in_a_port(self):
        """Menu+A (main.c dpad_*), which a port has though Switch game's keys do nothing in one; off when the port ends."""
        self.port("Game.sh", "[ -z \"$PP_FAKE_GAME_UP\" ] || echo up > \"$PP_FAKE_GAME_UP\"\nsleep 1\n")
        stick = os.path.join(self.tmp, "stick")
        write(stick, "0\n")
        keys = "".join(f"ingame down F\ningame down {b}\ningame up {b}\ningame up F\n" for b in ("A", "SELECT"))
        r = self.go("wait\nwaitall\npress A\nwait\npress A\n" + keys + "waitlog menu_back\nquit\n",
                    env={"PP_DPAD_STICK": stick, "pp_testlog": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(re.findall(r"dpad_stick (.*)", r.stdout),
                         ["on=0 code=0 why=launch ok=1", "on=1 code=316 why=hotkey ok=1", "on=0 code=0 why=game_ended ok=1"])
        self.assertEqual(read(stick), "0\n")
        self.assertNotIn("quick_open", r.stdout)

    def test_the_links_and_modules_once_a_boot(self):
        self.port("Game.sh", "exit 0\n")
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nwaitlog menu_back\nwait\npress A\nwaitlog menu_back\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(r.stdout.count("ports_prepare "), 1)
        self.assertEqual(r.stdout.count("port_exit rc=0"), 2)

    def test_games_synced_after_a_port(self):
        # One sync of GAMES after the port ends, with the menu drawn again (test boot: its log line).
        self.port("Game.sh", "exit 0\n")
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nwaitlog menu_back\nwaitlog games_sync\nquit\n",
                    env={"pp_testlog": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(r.stdout.count(" games_sync ms="), 1, r.stdout)
        self.assertLess(r.stdout.index(" menu_back "), r.stdout.index(" games_sync "))

    def test_a_script_status_is_no_error_but_bash_failing_is(self):
        self.port("Game.sh", "exit 3\n")
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n")
        self.assertIn("port_exit rc=3", r.stdout)
        self.assertNotIn("banner", r.stdout.split("port_exit")[1].split("menu_back")[0])
        write(self.bash, "#!/bin/sh\nexit 127\n")
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nwaitlog menu_back\nsnap failed\nquit\n")
        self.assertIn("port_exit rc=127", r.stdout)
        self.assertIn("host banner The game stopped with an error (127)", r.stdout)

    def test_a_quit_by_signal_is_no_error_but_a_crash_is(self):
        """gptokeyb's hotkey+Start runs pkill -f <name>, whose SIGTERM reaches the script's bash too (Yatka showed
        rc=143 and the error banner): a quit by SIGTERM, SIGKILL or SIGINT shows nothing; a crash still does."""
        for sig, rc in (("TERM", 143), ("KILL", 137), ("INT", 130)):
            self.port("Game.sh", "kill -%s $$\nsleep 5\n" % sig)
            r = self.go("wait\nwaitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n")
            self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
            self.assertIn("port_exit rc=%d" % rc, r.stdout)
            self.assertNotIn("host banner", r.stdout.split("port_exit")[1], sig)
        self.port("Game.sh", "kill -SEGV $$\nsleep 5\n")
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n")
        self.assertIn("port_exit rc=139", r.stdout)
        self.assertIn("host banner The game stopped with an error (139)", r.stdout)


class TestPortMounts(Ports):
    def test_what_a_port_mounts_is_gone_after_it_and_at_the_exit(self):
        """A Godot port's runtime (a loop-mounted squashfs on GAMES) and a bind
        (PortMaster's bind_directories): unmounted after the port, their loop freed, one port_mounts line; a mount from
        before the port stays until the menu's exit, which leaves nothing on GAMES (games_mounts_exit). The stand-in
        table and loops (PP_PORTS_MOUNTINFO, PP_PORTS_SYSBLOCK) are the host build's; the device's are the kernel's."""
        g = self.games
        mi = os.path.join(self.tmp, "mountinfo")
        sb = os.path.join(self.tmp, "block")
        backing = os.path.join(sb, "loop0", "loop", "backing_file")
        os.makedirs(os.path.dirname(backing))
        base = ("21 1 179:2 / / ro - ext4 /dev/root ro\n"
                "25 21 179:3 / %s rw - vfat /dev/mmcblk0p3 rw\n"
                "26 25 179:3 /keep %s/keep rw - vfat /dev/mmcblk0p3 rw\n" % (g, g))
        write(mi, base)
        self.port("Game.sh",
                  "printf '40 25 7:0 / %s/Saves/ports/godot ro - squashfs /dev/loop0 ro\\n' >> \"$PP_PORTS_MOUNTINFO\"\n"
                  "printf '41 25 179:3 /Roms/ports/x %s/Saves/ports/.local/share/X rw - vfat /dev/mmcblk0p3 rw\\n' "
                  ">> \"$PP_PORTS_MOUNTINFO\"\n"
                  "echo %s/Roms/ports/PortMaster/libs/frt_3.5.2.squashfs > \"%s\"\n" % (g, g, g, backing))
        ops = os.path.join(self.tmp, "ops")
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n",
                    env={"PP_PORTS_MOUNTINFO": mi, "PP_PORTS_SYSBLOCK": sb, "PP_PORTS_FAKE_OPS": ops})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("port_mounts left=2 unmounted=2 lazy=0 failed=0 loops=1 kept=0 ms=", r.stdout)
        self.assertFalse(os.path.exists(backing))
        self.assertIn("games_mounts_exit left=1 unmounted=1 lazy=0 failed=0 loops=0 ms=", r.stdout)
        after = read(mi)
        self.assertNotIn("godot", after)
        self.assertNotIn("/keep", after)
        self.assertIn(" %s rw" % g, after)  # GAMES itself: PaperPlane's to unmount
        lines = read(ops).splitlines()
        self.assertEqual(lines, ["umount %s/Saves/ports/.local/share/X lazy=0" % g,
                                 "umount %s/Saves/ports/godot lazy=0" % g, "loop_clear loop0",
                                 "umount %s/keep lazy=0" % g])


class TestPortLogsAndControls(Ports):
    PAD = H700_PAD

    def test_each_port_has_its_own_log(self):
        self.port("Alpha.sh", "echo alpha out\necho alpha err >&2\n")
        self.port("Beta Game.sh", "echo beta out\n")
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nwaitlog menu_back\nwait\npress DOWN\npress A\nwaitlog menu_back\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        logs = os.path.join(self.games, "PaperPlane", "logs", "ports")
        self.assertEqual(read(os.path.join(logs, "Alpha.txt")), "alpha out\nalpha err\n")
        self.assertEqual(read(os.path.join(logs, "Beta Game.txt")), "beta out\n")
        self.assertFalse(os.path.exists(os.path.join(self.games, "PaperPlane", "logs", "port-last.txt")))

    def test_a_port_s_earlier_runs_are_kept_on_a_test_boot_or_with_diagnostic_logs(self):
        self.port("Alpha.sh", 'echo "alpha run $(cat "$PAPERPLANE_RUN/n" 2>/dev/null)"; echo x >>"$PAPERPLANE_RUN/n"\n')
        two = ("wait\nwaitall\npress A\nwait\npress A\nwaitlog diag_port_log game=1\nwait\npress A\n"
               "waitlog diag_port_log game=2\nquit\n")
        logs = os.path.join(self.games, "PaperPlane", "logs", "ports")
        r = self.go(two.replace("diag_port_log game=1", "menu_back").replace("diag_port_log game=2", "menu_back"),
                    env={"pp_testlog": None})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(sorted(os.listdir(logs)), ["Alpha.txt"], "a plain boot keeps the last run only")
        os.remove(os.path.join(self.run_dir, "n"))
        r = self.go(two, env={"pp_testlog": "1"})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        # The menu started again in the same boot keeps its log number.
        self.assertEqual(sorted(os.listdir(logs)), ["Alpha-00001-1.txt", "Alpha-00001-2.txt", "Alpha.txt"])
        self.assertEqual(read(os.path.join(logs, "Alpha-00001-1.txt")), "alpha run \n")
        self.assertEqual(read(os.path.join(logs, "Alpha-00001-2.txt")), "alpha run x\n")
        self.assertRegex(r.stdout, r" diag_port_log game=2 rc=0 removed=0 ms=\d+\n")

    def test_portmasters_controller_database_is_this_devices_pad_before_each_port(self):
        """PortMaster's whole database (about 470 KB) would reach SDL_GAMECONTROLLERCONFIG through get_controls
        ("Argument list too long" on the device): before each port it is the pad's one line; a port can read it back."""
        db = os.path.join(self.ports, "PortMaster", "gamecontrollerdb.txt")
        write(db, "x" * 470000)
        self.port("Game.sh", 'cat PortMaster/gamecontrollerdb.txt > "$PAPERPLANE_RUN/db-seen"\n')
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nwaitlog menu_back\nwait\npress A\nwaitlog menu_back\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(read(db), self.PAD)
        self.assertEqual(read(os.path.join(self.run_dir, "db-seen")), self.PAD)
        self.assertEqual(r.stdout.count("ports_controls written=1 rc=0 was_bytes="), 1)  # the second port: already the pad's
        self.assertFalse(os.path.exists(db + ".pp-new"))
        write(db, "x" * 1000)  # PortMaster updated itself: written again
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n")
        self.assertIn("ports_controls written=1 rc=0 was_bytes=", r.stdout)
        self.assertEqual(read(db), self.PAD)

    def test_portmasters_database_stays_beside_it_on_a_card_that_goes_from_device_to_device(self):
        folder = os.path.join(self.ports, "PortMaster")
        db, keep = os.path.join(folder, "gamecontrollerdb.txt"), os.path.join(folder, "gamecontrollerdb.portmaster.txt")
        write(db, "PortMaster's own\n")
        self.port("Game.sh", "exit 0\n")
        play = "wait\nwaitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n"
        self.go(play)
        self.assertEqual((read(keep), read(db)), ("PortMaster's own\n", self.PAD))
        other = self.PAD.replace("a:b1,b:b0,", "a:b0,b:b1,")
        write(self.gamepad_db, other)  # another model, whose line differs
        self.go(play)
        self.assertEqual((read(keep), read(db)), ("PortMaster's own\n", other))

    def test_a_database_set_aside_on_games_goes_back_beside_portmaster(self):
        folder = os.path.join(self.ports, "PortMaster")
        old = os.path.join(self.games, "PaperPlane", "ports", "portmaster-gamecontrollerdb.txt")
        write(old, "PortMaster's own\n")
        write(os.path.join(folder, "gamecontrollerdb.txt"), self.PAD)
        self.port("Game.sh", "exit 0\n")
        self.go("wait\nwaitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n")
        self.assertEqual(read(os.path.join(folder, "gamecontrollerdb.portmaster.txt")), "PortMaster's own\n")
        self.assertFalse(os.path.exists(old))

    def test_the_devices_line_is_paperplanes_file(self):
        """The device's line is the first Linux line of PaperPlane's gamecontrollerdb.txt (SDL_GAMECONTROLLERCONFIG_FILE),
        not one built into the menu: another line there is the one PortMaster's database gets; without the file
        PortMaster's database is left as it is and the menu says so."""
        other = self.PAD.replace("a:b1,b:b0,", "a:b0,b:b1,")
        write(self.gamepad_db, "# a comment\nnot a line\n" + other + self.PAD)
        db = os.path.join(self.ports, "PortMaster", "gamecontrollerdb.txt")
        write(db, "PortMaster's own\n")
        self.port("Game.sh", 'echo "$SDL_GAMECONTROLLERCONFIG_FILE" > "$PAPERPLANE_RUN/sdl-file"\n')
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(read(db), other)
        self.assertEqual(read(os.path.join(self.run_dir, "sdl-file")), self.gamepad_db + "\n")  # the port's SDL has it
        os.unlink(self.gamepad_db)
        write(db, "PortMaster's own\n")
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(read(db), "PortMaster's own\n")
        self.assertIn("ports_pad line=0 bytes=-1 vendor=0000 product=0000", r.stdout)
        self.assertNotIn("ports_controls", r.stdout)

    def test_portmasters_libgl_file_before_each_port(self):
        """PortMaster ships no libgl_PaperPlane.txt, so its ports took libgl_default.txt (gl4es always): before each port
        the menu writes one that says desktop OpenGL (no gl4es, no glxinfo), once, and again when it is not that any more."""
        os.makedirs(os.path.join(self.ports, "PortMaster"))
        libgl = os.path.join(self.ports, "PortMaster", "libgl_PaperPlane.txt")
        self.port("Game.sh", 'cat PortMaster/libgl_PaperPlane.txt > "$PAPERPLANE_RUN/libgl-seen"\n')
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nwaitlog menu_back\nwait\npress A\nwaitlog menu_back\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        text = read(libgl)
        self.assertEqual(read(os.path.join(self.run_dir, "libgl-seen")), text)
        self.assertEqual(r.stdout.count("ports_libgl written=1 rc=0 was_bytes=-1"), 1)
        self.assertNotIn("glxinfo", text)
        self.assertNotIn("LIBGL_", text)
        write(libgl, "old\n")
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n")
        self.assertIn("ports_libgl written=1 rc=0 was_bytes=4", r.stdout)
        self.assertEqual(read(libgl), text)

    def test_the_libgl_file_sets_only_the_libs_folder(self):
        """Sourced by bash in a port's folder with gl4es/ and libs/: libs/ first on LD_LIBRARY_PATH, nothing of gl4es."""
        os.makedirs(os.path.join(self.ports, "PortMaster"))
        self.port("Game.sh", "exit 0\n")
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        libgl = os.path.join(self.ports, "PortMaster", "libgl_PaperPlane.txt")
        game = os.path.realpath(os.path.join(self.tmp, "game"))
        os.makedirs(os.path.join(game, "gl4es"))
        os.makedirs(os.path.join(game, "libs"))
        show = 'source "$1"; echo "ES=${LIBGL_ES-} FB=${LIBGL_FB-} LD=$LD_LIBRARY_PATH"'
        got = subprocess.run(["bash", "-c", show, "bash", libgl], cwd=game, capture_output=True, text=True,
                             env={"PATH": "/usr/bin:/bin", "LD_LIBRARY_PATH": "/x", "DEVICE_ARCH": "aarch64"})
        self.assertEqual(got.stdout.splitlines()[-1], "ES= FB= LD=%s/libs:/x" % game, got.stderr)

    def fake_pad(self, root, event, name, bus, vendor, product, version, key_bits):
        dev = os.path.join(root, event, "device")
        write(os.path.join(dev, "name"), name + "\n")
        for leaf, value in (("bustype", bus), ("vendor", vendor), ("product", product), ("version", version)):
            write(os.path.join(dev, "id", leaf), "%04x\n" % value)
        words = [0] * 12
        for bit in key_bits:
            words[bit // 64] |= 1 << (bit % 64)
        write(os.path.join(dev, "capabilities", "key"), " ".join("%x" % w for w in reversed(words)) + "\n")

    def test_a_connected_pad_gets_its_line_from_portmasters_database(self):
        """ROCKNIX and knulli give get_controls the connected pads' lines: here the built-in pad's line, then PortMaster's
        Linux line for each other connected game controller, matched by SDL's GUID (crc 0 in the database: matched
        without it); PortMaster's database is moved aside untouched and read from there, again after an update."""
        db = os.path.join(self.ports, "PortMaster", "gamecontrollerdb.txt")
        xbox = "050000005e040000130b000009050000,Xbox Wireless Controller,a:b0,b:b1,x:b3,y:b4,platform:Linux,\n"
        original = ("# Game Controller DB for SDL in 2.0.16 format\n"
                    "030000005e0400008e02000000007801,XInput Controller,a:b0,b:b1,platform:Windows,\n"
                    "050000005e040000130b000001050000,Xbox Wireless Controller old,a:b0,platform:Linux,\n" + xbox +
                    "03000000de2800000112000001000000,Steam Controller,a:b0,platform:Linux,\n" + "#" * 300000 + "\n")
        write(db, original)
        sysin = os.path.join(self.tmp, "sysinput")
        self.fake_pad(sysin, "event0", "gpio-keys-gamepad", 0x19, 1, 1, 0x100, [0x130, 0x131])   # the built-in pad
        self.fake_pad(sysin, "event1", "axp20x-pek", 0x19, 0, 0, 0, [116])                     # Power: no pad
        self.fake_pad(sysin, "event2", "Xbox Wireless Controller", 5, 0x045e, 0x0b13, 0x0509, [0x130, 0x13b])
        self.fake_pad(sysin, "event3", "USB Keyboard", 3, 0x1234, 0x5678, 0x110, [30, 31])     # a keyboard
        self.fake_pad(sysin, "event4", "Some Pad", 3, 0x2dc8, 0x3106, 0x111, [0x130])          # no line for it
        env = {"PP_PORTS_SYSINPUT": sysin}
        self.port("Game.sh", 'cat PortMaster/gamecontrollerdb.txt > "$PAPERPLANE_RUN/db-seen"\n')
        keep = os.path.join(self.ports, "PortMaster", "gamecontrollerdb.portmaster.txt")
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nwaitlog menu_back\nwait\npress A\nwaitlog menu_back\nquit\n", env=env)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(read(db), self.PAD + xbox)
        self.assertEqual(read(os.path.join(self.run_dir, "db-seen")), self.PAD + xbox)
        self.assertEqual(read(keep), original)
        self.assertIn("ports_controls written=1 rc=0 was_bytes=%d kept=1 pads=2 matched=1" % len(original), r.stdout)
        self.assertEqual(r.stdout.count("ports_controls written=1"), 1)  # the second port: already that
        # PortMaster updated itself: its new file is set aside in place of the old one, and read.
        updated = original.replace("Xbox Wireless Controller,a:b0", "Xbox Wireless Controller,a:b9")
        write(db, updated)
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n", env=env)
        self.assertEqual(read(keep), updated)
        self.assertEqual(read(db), self.PAD + xbox.replace("a:b0", "a:b9"))
        # The pad gone: the built-in pad's line alone.
        import shutil
        shutil.rmtree(os.path.join(sysin, "event2"))
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n", env=env)
        self.assertIn("ports_controls written=1 rc=0 was_bytes=%d kept=0 pads=1 matched=0" % len(self.PAD + xbox), r.stdout)
        self.assertEqual(read(db), self.PAD)
        self.assertEqual(read(keep), updated)

    def test_an_external_controller_hides_the_devices_buttons_from_the_port(self):
        """With an external controller connected at the launch, the port's SDL leaves out the device's own buttons
        (vendor 0x0001, product 0x0001), so the controller is player 1 for games that read only the first controller.
        Without one nothing changes; a controller with the same two IDs would be hidden too, so then nothing changes
        either. No PortMaster folder needed."""
        import shutil
        sysin = os.path.join(self.tmp, "sysinput")
        self.fake_pad(sysin, "event0", "gpio-keys-gamepad", 0x19, 1, 1, 0x100, [0x130, 0x131])   # the built-in pad
        self.fake_pad(sysin, "event1", "axp20x-pek", 0x19, 0, 0, 0, [116])                     # Power: no pad
        env = {"PP_PORTS_SYSINPUT": sysin, "SDL_GAMECONTROLLER_IGNORE_DEVICES": "0x1234/0x5678"}
        self.port("Game.sh", "exit 0\n")
        hint = "SDL_GAMECONTROLLER_IGNORE_DEVICES="
        seen = os.path.join(self.run_dir, "port", "env")

        r = self.go("wait\nwaitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n", env=env)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotIn("port_players", r.stdout)
        self.assertEqual([e for e in read(seen).splitlines() if e.startswith(hint)], [hint + "0x1234/0x5678"])  # as it was

        self.fake_pad(sysin, "event5", "Nintendo Switch Pro Controller", 5, 0x057e, 0x2009, 0x8001, [0x130, 0x13c])
        self.fake_pad(sysin, "event6", "Nintendo Switch Pro Controller IMU", 5, 0x057e, 0x2009, 0x8001, [])
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n", env=env)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("port_players pads=1 builtin_hidden=1 same_ids=0", r.stdout)
        self.assertEqual([e for e in read(seen).splitlines() if e.startswith(hint)], [hint + "0x0001/0x0001"])
        self.assertIn("port_exit rc=0", r.stdout)

        self.fake_pad(sysin, "event7", "Odd Pad", 3, 1, 1, 0x110, [0x130])
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n", env=env)
        self.assertIn("port_players pads=2 builtin_hidden=0 same_ids=1", r.stdout)
        self.assertEqual([e for e in read(seen).splitlines() if e.startswith(hint)], [hint + "0x1234/0x5678"])

        shutil.rmtree(os.path.join(sysin, "event5"))
        shutil.rmtree(os.path.join(sysin, "event6"))
        shutil.rmtree(os.path.join(sysin, "event7"))
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n", env=env)
        self.assertNotIn("port_players", r.stdout)
        self.assertEqual([e for e in read(seen).splitlines() if e.startswith(hint)], [hint + "0x1234/0x5678"])

    def test_a_port_leaves_its_log_only_on_a_test_boot_too(self):
        self.port("Game.sh", "echo hi\n")
        logs = os.path.join(self.games, "PaperPlane", "logs", "ports")
        for word in (None, "1"):
            r = self.go("wait\nwaitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n", env={"pp_testlog": word})
            self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
            self.assertIn("port_exit rc=0", r.stdout)
            self.assertNotIn("ports_cores", r.stdout)
            self.assertNotIn("ports_core ", r.stdout)
            self.assertEqual(sorted(os.listdir(logs)), ["Game.txt"] if word is None else ["Game-00001-1.txt", "Game.txt"])
            self.assertEqual(read(os.path.join(logs, "Game.txt")), "hi\n")


class TestPortStop(Ports):
    def test_power_hold_stops_the_whole_group(self):
        # Up (PP_FAKE_GAME_UP) once its child runs: the Power hold's SIGTERM comes after that.
        self.port("Game.sh", "sleep 30 &\necho $! > \"$PAPERPLANE_RUN/child\"\n: > \"$PP_FAKE_GAME_UP\"\nwait\n")
        r = self.go("wait\nwaitall\npress A\nwait\npress A\ningame down POWER\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("asking the game to stop: Power held", r.stdout)
        self.assertRegex(r.stdout, r"port_exit rc=(143|0)")
        child = int(read(os.path.join(self.run_dir, "child")))
        gone(self, child)


class TestInstall(Ports, WifiBase):
    FAKE_PY = """#!/bin/sh
printf '%s\\n' "$@" > "$PAPERPLANE_RUN/py-args"
mkdir -p "$3/PortMaster"
echo '#!/bin/bash' > "$3/PortMaster/PortMaster.sh"
cp "$3/PortMaster/PortMaster.sh" "$3/PortMaster.sh"
exit ${FAKE_PY_RC:-0}
"""

    def python(self):
        path = os.path.join(self.tmp, "fake-python")
        write(path, self.FAKE_PY)
        os.chmod(path, 0o755)
        self.installer = os.path.join(self.tmp, "pm-install.py")
        write(self.installer, "# stand-in\n")
        e = dict(self.wenv, PP_PORTS_PYTHON=path, PP_PORTS_INSTALLER=self.installer)
        return e

    # Settings from the top, round to the bottom: About, Input test, Reset RetroArch, Open RetroArch, Install PortMaster.
    TO_ROW = "press START\npress L1\npress UP\npress UP\npress UP\npress UP\n"

    def test_the_row_installs_and_ports_shows(self):
        self.games_in("GBA", "Game.gba")
        r = self.go("wait\nwaitall\n" + self.TO_ROW + "snap row\npress A\nwaitlog files_lists renewed=\nsnap done\npress B\nquit\n",
                    env=self.python())
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(read(os.path.join(self.run_dir, "py-args")), "-I\n%s\n%s\n" % (self.installer, self.ports))
        self.assertIn("portmaster_install start", r.stdout)
        self.assertRegex(r.stdout, r"portmaster_install rc=0 ms=\d+ stopped=0")
        self.assertRegex(r.stdout, r"files_lists renewed=\d+ systems=2 was=1")
        self.keep("row", "ports-01-install-row")

    def test_no_row_once_portmaster_is_there(self):
        self.games_in("GBA", "Game.gba")
        write(os.path.join(self.ports, "PortMaster.sh"), "#!/bin/bash\n")
        r = self.go("wait\nwaitall\n" + self.TO_ROW + "press A\nwaitlog xfer_screen open\nquit\n", env=self.python())
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertNotIn("portmaster_install", r.stdout)
        self.assertFalse(os.path.exists(os.path.join(self.run_dir, "py-args")))

    def test_the_words(self):
        with open(BIN, "rb") as fh:
            data = fh.read()
        for text in (b"Install PortMaster\0", b"Download over Wi-Fi\0", b"A Install    B Back\0",
                     b"Installing PortMaster...\0", b"PortMaster installed\0", b"Install failed (No Wi-Fi)\0",
                     b"Install failed (Download)\0", b"Install failed (No space)\0", b"Install failed\0",
                     b"Install stopped\0", b"Ports\0"):
            self.assertIn(text, data)


def settings_rows(stdout):
    """The Settings tabs and rows the host build logged at the last opening of Settings (src/core/ui.c g_tab_rows: each tab
    shown as "tab-<name>", then its rows), the Hotkeys tab left out (its own tests: test_menu.TestHotkeys)."""
    lines = [l for l in stdout.splitlines() if " host settings_rows " in l]
    if not lines:
        return None
    rows = lines[-1].split(" host settings_rows ", 1)[1].split(",")
    return [r for r in rows if r != "tab-hotkeys" and not r.startswith("hk-")]


class TestSettingsRows(Ports, WifiBase):
    """The Settings page's tabs and order on this platform (src/core/ui.c g_tab_rows, row_shown), on an image with Wi-Fi,
    the time, file transfer and the PortMaster installer: "Install PortMaster" after File transfer while PortMaster.sh is
    missing."""
    WITH_PM = ["tab-general", "volume", "brightness", "time", "power", "button-sounds", "screensaver", "screensaver-sound",
               "resume-game", "game-switcher", "focus", "diag-logs", "about",
               "tab-appearance", "theme", "background", "accent", "font", "text-size", "game-video", "game-video-audio", "menu-controls",
               "tab-network", "wifi",
               "tab-apps", "files", "xfer", "portmaster", "ra-menu", "ra-reset", "input-test",
               "page-power", "screen-off", "sleep-after", "auto-off", "power-button",
               "page-time", "clock", "time-zone", "time-auto", "language"]

    def rows(self, extra=None, rtc1=True):
        if rtc1:  # Power off delay's wake alarm (sleep_h700.c pp_autopoweroff_available)
            for name in ("wakealarm", "since_epoch"):
                write(os.path.join(self.sysfs, "class", "rtc", "rtc1", name), "")
        python = os.path.join(self.tmp, "fake-python")
        write(python, "#!/bin/sh\nexit 0\n")
        os.chmod(python, 0o755)
        installer = os.path.join(self.tmp, "pm-install.py")
        write(installer, "# stand-in\n")
        e = dict(self.wenv, PP_PORTS_PYTHON=python, PP_PORTS_INSTALLER=installer)
        e.update(extra or {})
        r = self.go("wait\nwaitall\npress START\nwaitlog host settings_rows\nquit\n", env=e)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        return settings_rows(r.stdout)

    def expected(self, portmaster=True):
        return [k for k in self.WITH_PM if portmaster or k != "portmaster"]

    def test_the_order(self):
        self.games_in("GBA", "Game.gba")
        self.assertEqual(self.rows(), self.expected())

    def test_no_install_row_once_portmaster_is_there(self):
        self.games_in("GBA", "Game.gba")
        write(os.path.join(self.ports, "PortMaster.sh"), "#!/bin/bash\n")
        self.assertEqual(self.rows(), self.expected(portmaster=False))

    def test_ssh_and_bluetooth_after_wifi(self):
        self.games_in("GBA", "Game.gba")
        for path, text in ((os.path.join(self.wlib, "ppssh"), "#!/bin/sh\nexit 0\n"),
                           (os.path.join(self.tmp, "dropbear"), "#!/bin/sh\nexit 0\n")):
            write(path, text)
            os.chmod(path, 0o755)
        write(os.path.join(self.tmp, "ppbt-device.conf"), "")
        rows = self.rows({"PP_DROPBEAR": os.path.join(self.tmp, "dropbear"),
                          "PP_PPBT_CONF": os.path.join(self.tmp, "ppbt-device.conf"),
                          "PP_PPBT_RUN": os.path.join(self.tmp, "ppbt-run")})
        want = self.expected()
        want[want.index("wifi") + 1:want.index("wifi") + 1] = ["bt", "ssh"]
        self.assertEqual(rows, want)

    def test_no_auto_power_off_without_rtc1(self):
        self.games_in("GBA", "Game.gba")
        self.assertEqual(self.rows(rtc1=False), [k for k in self.expected() if k != "auto-off"])

    def test_no_ports_of_a_card_with_its_systems_at_the_top(self):
        """Its ports are scripts for the system it comes from: not listed, and PortMaster is not installed beside them."""
        card, dev = os.path.join(self.tmp, "card"), os.path.join(self.tmp, "mmcblk1")
        for f in ("gba/Game.gba", "snes/Game.sfc", "nes/Game.nes", "ports/Quake.sh"):
            write(os.path.join(card, f), "x")
        first = bytearray(512)
        first[3:11], first[100:104], first[510:] = b"EXFAT   ", b"\x01\x02\x03\x04", b"\x55\xaa"
        with open(dev, "wb") as fh:
            fh.write(first)
        want = self.expected(portmaster=False)
        want.insert(want.index("diag-logs"), "sd-card-2")
        rows = self.rows({"PP_GAMESCARD_DEV": dev, "PP_GAMESCARD_DIR": card, "PP_GAMESCARD_WAIT_MS": "0"})
        self.assertEqual(rows, want)
        self.assertEqual(os.listdir(os.path.join(card, "ports")), ["Quake.sh"])

    def test_no_install_row_without_wifi(self):
        self.games_in("GBA", "Game.gba")
        rows = self.rows({"PP_PPWIFI_CONF": os.path.join(self.tmp, "no-such.conf")})
        self.assertEqual(rows, [k for k in self.expected(portmaster=False) if k not in ("tab-network", "wifi", "time-auto", "xfer")])


class TvPorts(Ports):
    """A port with the TV's connector beside the panel: the stand-in connector and a launch."""

    def setUp(self):
        super().setUp()
        self.conn = os.path.join(self.sysfs, "class", "drm", "card0-HDMI-A-1")
        self.ra_file = os.path.join(self.run_dir, "retroarch-ports-runtime.cfg")

    def cable(self, connected):
        write(os.path.join(self.conn, "status"), "connected\n" if connected else "disconnected\n")

    def launch(self, env=None, ready=""):
        """READY: a script line before the launch's key (a waitlog for an event the launch needs)."""
        self.port("Game.sh", "true\n")
        # With a connector: the HDMI watch's first probe, and the output it chose, before the launch.
        probe = "waitlog hdmi_probe first=\n" if os.path.isdir(self.conn) else ""
        r = self.go(f"wait\nwaitall\n{probe}{ready}press A\nwait\npress A\nwaitlog menu_back\nquit\n", env=env)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("port_exit rc=0", r.stdout)
        return r.stdout, read(os.path.join(self.run_dir, "port", "env")).splitlines()


class TestPortsOnTheTv(TvPorts):
    """A port while the menu is on the TV (ports.h pp_ports_output): its SDL takes the TV's connector and keeps the
    panel's size, scaled (PaperPlane's packages/sdl2/patches/0008); ALSA's default is the TV's while the TV plays the sound;
    RetroArch's libretro ports get the TV's connector in retroarch-ports-runtime.cfg. On the panel none of it. A test
    boot: SDL's frame log for every port."""

    def test_on_the_tv_its_connector_the_panels_size_and_its_sound(self):
        self.cable(True)
        # The TV's sound comes from a load in the background (main.c hdmi_sound_done): the launch waits for it, as
        # a person would see the sound on the TV first (beside other suites it can come after a fixed 0.7 s).
        out, env = self.launch(test_h700.TestHdmi.sound_rig(self), ready="waitlog hdmi_sound to=tv\n")
        self.assertIn("hdmi_switch to=tv", out)
        self.assertLess(out.index("hdmi_sound to=tv"), out.index("port_launch"))
        self.assertIn("SDL_KMSDRM_CONNECTOR=HDMI-A-1", env)
        self.assertIn("SDL_KMSDRM_SCALE_FROM=720x480", env)
        self.assertIn("PP_ALSA_PCM=pp_hdmi_mix", env)
        self.assertIn("SDL_KMSDRM_STATS=1", env)
        self.assertEqual(read(self.ra_file), "# PaperPlane's menu (src/features/ports.c): the picture on the TV\n"
                                             'video_monitor_index = "2"\n')
        self.assertIn("ports_ra_output tv=1 rc=0", out)

    def test_on_the_tv_without_its_sound_card_the_sound_stays(self):
        self.cable(True)
        out, env = self.launch(test_h700.TestHdmi.sound_rig(self, fail=True))
        self.assertIn("SDL_KMSDRM_CONNECTOR=HDMI-A-1", env)
        self.assertFalse([e for e in env if e.startswith("PP_ALSA_PCM=")])

    def test_on_the_panel_nothing_of_the_tv(self):
        self.cable(False)
        out, env = self.launch()
        self.assertFalse([e for e in env if e.startswith(("SDL_KMSDRM_CONNECTOR=", "SDL_KMSDRM_SCALE_FROM=", "PP_ALSA_PCM="))])
        self.assertIn("SDL_KMSDRM_STATS=1", env)  # a test boot: the frame log on the panel too, to compare
        self.assertFalse(os.path.exists(self.ra_file))
        self.assertNotIn("ports_ra_output tv=1", out)

    def test_a_test_boot_keeps_sdls_frame_lines_in_its_record(self):
        """SDL's frame log lines (SDL_KMSDRM_STATS) from the port's own log into the menu's, after its exit."""
        self.port("Game.sh", "echo 'PP_SDL scale from=720x480 to=1080x720 at=100,0 mode=1280x720@60 turned=0' >&2\n"
                             "echo other line\necho \"PP_SDL frames why=end n=5 it's\" >&2\n")
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertIn("port_sdl line='scale from=720x480 to=1080x720 at=100,0 mode=1280x720@60 turned=0'", r.stdout)
        self.assertIn("port_sdl line='frames why=end n=5 it?s'", r.stdout)
        self.assertNotIn("other line", r.stdout)
        self.assertLess(r.stdout.index("port_exit"), r.stdout.index("port_sdl"))

    def test_the_tv_file_goes_when_the_port_is_on_the_panel_again(self):
        self.cable(True)
        self.port("Game.sh", "true\n")
        r = self.go("wait\nwaitall\nwaitlog hdmi_probe first=\npress A\nwait\npress A\nwaitlog menu_back\nhdmi 0\nwaitlog hdmi_switch to=panel\nwait\npress A\nwaitlog menu_back\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertEqual(r.stdout.count("port_launch"), 2, r.stdout)
        self.assertIn("ports_ra_output tv=1 rc=0", r.stdout)
        self.assertIn("ports_ra_output tv=0 rc=0", r.stdout)
        self.assertFalse(os.path.exists(self.ra_file))

    # ---- The TV hidden from the port's /sys, PortMaster's size ----

    def test_on_the_tv_the_port_runs_with_the_tv_hidden(self):
        """On the TV the child hides the TV's connector before its execve (ports.h; the host's stand-in does no mount):
        the stand-in files, and a test boot's line; nothing of PortMaster's is read or run by the menu."""
        self.cable(True)
        write(os.path.join(self.conn, "modes"), "1280x720\n720x480\n")
        out, env = self.launch()
        self.assertRegex(out, r"port_tv_hidden ok=1 modes=1 ms=\d+\n")
        self.assertLess(out.index("port_launch"), out.index("port_tv_hidden"))
        self.assertLess(out.index("port_tv_hidden"), out.index("port_exit"))
        self.assertEqual(read(os.path.join(self.run_dir, "port-tv-status")), "disconnected\n")
        self.assertEqual(read(os.path.join(self.run_dir, "port-tv-modes")), "")
        self.assertNotIn("ports_pm_probe", out)
        self.assertFalse(os.path.exists(os.path.join(self.run_dir, "pm-probe-args")))

    def test_a_failed_step_starts_the_port_as_it_is_and_says_so(self):
        self.cable(True)
        out, env = self.launch({"PP_FAKE_TV_HIDE": "unshare"})
        self.assertIn("port_tv_hidden ok=0 step=unshare err=%d\n" % errno.EPERM, out)
        self.assertNotIn("port_tv_hidden ok=1", out)
        self.assertIn("SDL_KMSDRM_CONNECTOR=HDMI-A-1", env)  # the port as it is on the TV

    def test_on_the_panel_nothing_is_hidden(self):
        self.cable(False)
        out, env = self.launch()
        self.assertNotIn("port_tv_hidden", out)
        self.assertFalse(os.path.exists(os.path.join(self.run_dir, "port-tv-status")))

    def test_a_launch_after_an_unplug_with_no_event_is_on_the_panel(self):
        """The menu on the TV, the cable out with no event (main.c hdmi_check_output): the port starts on the panel,
        nothing of the TV in its environment, nothing hidden."""
        self.cable(True)
        self.port("Game.sh", "true\n")
        r = self.go("wait\nwaitall\nwaitlog hdmi_probe first=\nhdmi 0 quiet\npress A\nwait\npress A\nwaitlog menu_back\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertRegex(r.stdout, r"hdmi_switch to=panel rc=0 why=game_launch ")
        self.assertLess(r.stdout.index("hdmi_switch to=panel"), r.stdout.index("port_launch"))
        env = read(os.path.join(self.run_dir, "port", "env")).splitlines()
        self.assertFalse([e for e in env if e.startswith(("SDL_KMSDRM_CONNECTOR=", "SDL_KMSDRM_SCALE_FROM="))])
        self.assertNotIn("port_tv_hidden", r.stdout)

    def test_a_normal_boot_logs_only_a_failure(self):
        self.cable(True)
        out, env = self.launch({"pp_testlog": None})
        self.assertNotIn("port_tv_hidden", out)
        self.assertNotIn("port_pm_size", out)
        out, env = self.launch({"pp_testlog": None, "PP_FAKE_TV_HIDE": "status"})
        self.assertIn("port_tv_hidden ok=0 step=status err=%d\n" % errno.EPERM, out)


class TestPortGroupEnd(TvPorts):
    """A TV plug in Neverball on the panel, its script ended at the menu's SIGTERM while Neverball still held the card;
    the take-back failed and the menu fell back to fb0. So the port's whole group is gone before
    the display is taken back (ports.h pp_ports_group_end), at most 2 s, then SIGKILL."""

    def stop_by_plug(self, child):
        self.cable(False)
        # The child's trap set before the game counts as up: a stop before it would end the child at once.
        self.port("Game.sh", child + "while [ ! -f \"$PAPERPLANE_RUN/child-ready\" ]; do sleep 0.02; done\n"
                             "echo up > \"$PAPERPLANE_RUN/ra-up\"\nwait\n")
        r = self.go("wait\nwaitall\nwaitlog hdmi_probe first=\npress A\nwait\npress A\ningame hdmi 1\nwaitlog hdmi_switch to=tv\nquit\n",
                    env={"PP_FAKE_GAME_UP": os.path.join(self.run_dir, "ra-up")})
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        out = r.stdout
        self.assertIn("game_stop_switch to=tv", out)
        m = re.search(r"port_group_end left=(\d+) stopped=1 waited_ms=(\d+) killed=(\d+) still=0 ms=\d+\n", out)
        self.assertTrue(m, out)
        self.assertLess(out.index("port_group_end"), out.index("port_exit"))
        self.assertLess(out.index("port_exit"), out.index("display_check"))
        self.assertIn("hdmi_switch to=tv", out)
        return int(m.group(2)), int(m.group(3))

    def test_a_game_that_ends_after_the_stop_is_waited_for(self):
        waited, killed = self.stop_by_plug("sh -c 'trap \"sleep 0.4; exit 0\" TERM; : > \"$PAPERPLANE_RUN/child-ready\"; while :; do sleep 0.05; done' &\n")
        self.assertGreaterEqual(waited, 300)
        self.assertEqual(killed, 0)  # it ended by itself, before the 2 s kill

    def test_one_that_does_not_end_is_killed_after_2_s(self):
        waited, killed = self.stop_by_plug("sh -c 'trap \"\" TERM; : > \"$PAPERPLANE_RUN/child-ready\"; sleep 30' &\n")
        self.assertGreaterEqual(waited, 2000)
        self.assertEqual(killed, 1)

    def test_nothing_left_no_wait_and_no_line(self):
        out, env = self.launch()
        self.assertNotIn("port_group_end", out)

    def test_what_a_script_leaves_is_asked_to_end_first(self):
        self.port("Game.sh", "sleep 30 &\n")
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n")
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        self.assertRegex(r.stdout, r"port_group_end left=1 stopped=0 waited_ms=\d+ killed=0 still=0 ms=\d+\n")


# The port's group as <PP_PROC>/<pid>/stat and environ would show it: the script's own stand-in entries (the group's
# leader is the fake bash: its pid is the group's id), DISPLAY_WIDTH and DISPLAY_HEIGHT as PortMaster exports them.
PM_SIZE_PORT = """proc="$PP_PROC"; g=$(cat "$PAPERPLANE_RUN/port/pid")
mkdir -p "$proc/$g" "$proc/1"
echo "1 (init) S 0 1 1" > "$proc/1/stat"; printf 'DISPLAY_WIDTH=1\\0DISPLAY_HEIGHT=1\\0' > "$proc/1/environ"
echo "$g (tee (log)) S 1 $g $g" > "$proc/$g/stat"
printf 'HOME=/x\\0DISPLAY_WIDTH=720\\0DISPLAY_HEIGHT=480\\0' > "$proc/$g/environ"
sleep %s
"""


class TestPortMasterSize(Ports):
    """A test boot: the size PortMaster gave the port, from the environment of a process in its group (ports.h
    pp_ports_pm_size_log), once PP_PORTS_PM_SIZE_AT_MS after the launch, or at its end when that comes first."""

    def run_port(self, sleep_s, script_extra="", env=None):
        self.proc = os.path.join(self.tmp, "proc")
        os.makedirs(self.proc)
        self.port("Game.sh", PM_SIZE_PORT % sleep_s + script_extra)
        r = self.go("wait\nwaitall\npress A\nwait\npress A\nwaitlog menu_back\nquit\n",
                    env=dict({"PP_PROC": self.proc}, **(env or {})))
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        return r.stdout

    def test_during_the_port(self):
        out = self.run_port("4.6")
        self.assertIn("port_pm_size size=720x480 procs=1 why=run\n", out)
        self.assertEqual(out.count("port_pm_size"), 1)
        self.assertLess(out.index("port_pm_size"), out.index("port_exit"))

    def test_a_short_port_at_its_end(self):
        out = self.run_port("0.2")
        self.assertIn("port_pm_size size=720x480 procs=1 why=ended\n", out)  # before the group's kill
        self.assertNotIn("why=run", out)

    def test_no_size_in_the_group(self):
        out = self.run_port("0.2", script_extra='printf "HOME=/x\\0" > "$proc/$g/environ"\n')
        self.assertIn("port_pm_size size=- procs=1 why=ended\n", out)

    def test_not_on_a_normal_boot(self):
        out = self.run_port("0.2", env={"pp_testlog": None})
        self.assertNotIn("port_pm_size", out)




class TestPortsRetroArch(unittest.TestCase):
    """frontend/shared/overlay/usr/bin/retroarch, PortMaster's "$raloc/retroarch" (raloc=/usr/bin without sudo): the
    menu's RetroArch and settings, retroarch-ports.cfg last, the port's own arguments after; --verbose on a test boot.
    Run with sh, its two fixed paths moved into a folder of the test's."""

    def run_wrapper(self, cmdline, *args, runtime=False):
        import subprocess
        import tempfile
        tmp = tempfile.mkdtemp(prefix="pp-ra-wrapper-")
        try:
            src = read(os.path.join(os.path.dirname(HERE), "frontend", "shared", "overlay", "usr", "bin", "retroarch"))
            self.assertEqual(src.count("/frontend/paperplane"), 1)
            self.assertEqual(src.count("/proc/cmdline"), 1)
            self.assertEqual(src.count("/run/paperplane/"), 1)
            fdir = os.path.join(tmp, "frontend", "paperplane")
            rdir = os.path.join(tmp, "run")
            os.makedirs(fdir)
            os.makedirs(rdir)
            if runtime:  # the menu's file for this boot's ports (src/features/ports.c ports_ra_rotation)
                write(os.path.join(rdir, "retroarch-ports-runtime.cfg"), 'video_rotation = "0"\n')
            write(os.path.join(tmp, "cmdline"), cmdline + "\n")
            write(os.path.join(fdir, "retroarch"), "#!/bin/sh\nprintf '%s\\n' \"$@\"\n")
            os.chmod(os.path.join(fdir, "retroarch"), 0o755)
            script = os.path.join(tmp, "wrapper")
            write(script, src.replace("/frontend/paperplane", fdir).replace("/proc/cmdline", os.path.join(tmp, "cmdline"))
                  .replace("/run/paperplane/", rdir + "/"))
            r = subprocess.run(["/bin/sh", script] + list(args), capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stderr)
            return r.stdout.splitlines(), fdir if not runtime else (fdir, rdir)
        finally:
            import shutil
            shutil.rmtree(tmp, ignore_errors=True)

    def test_the_menus_retroarch_with_the_ports_settings(self):
        out, f = self.run_wrapper("root=/dev/mmcblk0p2 quiet", "-L", "/roms/ports/2048/2048_libretro.so.aarch64")
        self.assertEqual(out, ["--config", f + "/retroarch.cfg", "--appendconfig",
                               f + "/retroarch-protected.cfg|" + f + "/retroarch-ports.cfg",
                               "-L", "/roms/ports/2048/2048_libretro.so.aarch64"])
        out, f = self.run_wrapper("quiet pp_testlog=1 frontend=paperplane", "-L", "core.so")
        self.assertEqual(out[0], "--verbose")

    def test_the_menus_file_for_this_boots_ports_last(self):
        """Where the menu wrote one (src/features/ports.c: the R36S on 7.2, video_rotation 0), it comes after retroarch-ports.cfg."""
        out, (f, run) = self.run_wrapper("quiet pp_rotate=0", "-L", "core.so", runtime=True)
        self.assertEqual(out, ["--config", f + "/retroarch.cfg", "--appendconfig",
                               f + "/retroarch-protected.cfg|" + f + "/retroarch-ports.cfg|" + run +
                               "/retroarch-ports-runtime.cfg", "-L", "core.so"])

    def test_the_ports_settings_let_a_core_start_without_content(self):
        """A port's core starts without content, and with RetroArch's plain picture: no shader preset, which games
        have (retroarch.cfg)."""
        cfg = read(os.path.join(os.path.dirname(HERE), "frontend", "shared", "overlay", "frontend", "paperplane",
                                "retroarch-ports.cfg"))
        lines = [l for l in cfg.splitlines() if l and not l.startswith("#")]
        self.assertEqual(lines, ['core_set_supports_no_game_enable = "true"', 'video_shader_enable = "false"'])


# A stand-in BusyBox for the ports' ln: records each call in $LN_LOG; stat -f gives FAT's type for a folder below
# $LN_FAT and ext4's elsewhere; ln fails ($LN_RC, as on FAT), mount succeeds ($LN_MOUNT_RC); mkdir, rm and rmdir are
# the host's.
FAKE_LN_BUSYBOX = """#!/bin/sh
echo "$*" >> "$LN_LOG"
cmd=$1
shift
case $cmd in
stat)
    for p in "$@"; do :; done
    case "$(cd "$p" 2>/dev/null && pwd -P)/" in
    "$LN_FAT"/*) echo 4d44 ;;
    *) echo ef53 ;;
    esac ;;
ln) exit "${LN_RC:-1}" ;;
mount) exit "${LN_MOUNT_RC:-0}" ;;
mkdir | rm | rmdir) exec "$cmd" "$@" ;;
esac
"""


class TestPortsLn(unittest.TestCase):
    """frontend/shared/overlay/frontend/paperplane/ports-bin/ln, first on a port's PATH: a symbolic link on FAT
    (GAMES, where a port's HOME is) becomes a bind mount, as PortMaster's bind_directories does; anything else is
    BusyBox's ln with the same arguments. Run with sh, its BusyBox a stand-in (FAKE_LN_BUSYBOX). On the device the
    mount is a real bind, which the menu unmounts at the port's end (TestPortMounts)."""

    SRC = os.path.join(os.path.dirname(HERE), "frontend", "shared", "overlay", "frontend", "paperplane", "ports-bin", "ln")

    def setUp(self):
        import tempfile
        self.tmp = os.path.realpath(tempfile.mkdtemp(prefix="pp-ports-ln-"))
        self.games = os.path.join(self.tmp, "games")  # FAT
        self.home = os.path.join(self.games, "Saves", "ports")
        self.conf = os.path.join(self.games, "Roms", "ports", "smw", "conf", ".smw")
        os.makedirs(self.home)
        os.makedirs(self.conf)
        self.other = os.path.join(self.tmp, "ext4")
        os.makedirs(self.other)
        self.log = os.path.join(self.tmp, "calls")
        bb = os.path.join(self.tmp, "busybox")
        exec_cache.install(bb, FAKE_LN_BUSYBOX)
        src = read(self.SRC)
        self.assertEqual(src.count("/bin/busybox"), 1)
        self.script = os.path.join(self.tmp, "ln")
        write(self.script, src.replace("/bin/busybox", bb))

    def tearDown(self):
        import shutil
        shutil.rmtree(self.tmp, ignore_errors=True)

    def ln(self, *args, rc=0, cwd=None, **env):
        e = dict(os.environ, LN_LOG=self.log, LN_FAT=self.games, **env)
        if os.path.exists(self.log):
            os.remove(self.log)
        r = subprocess.run(["/bin/sh", self.script] + list(args), capture_output=True, text=True, env=e,
                           cwd=cwd or self.tmp)
        self.assertEqual(r.returncode, rc, r.stderr)
        calls = read(self.log).splitlines() if os.path.exists(self.log) else []
        return [c for c in calls if not c.startswith("stat ")], r

    def test_super_mario_wars_link_into_home_is_a_bind_mount(self):
        """Its script: rm -rf ~/.smw; ln -s $GAMEDIR/conf/.smw ~/ (fails with "Operation not permitted")."""
        link = os.path.join(self.home, ".smw")
        calls, r = self.ln("-s", self.conf, self.home + "/")
        self.assertEqual(calls, ["mkdir " + link, "mount -o bind %s %s" % (self.conf, link)])
        self.assertEqual(os.listdir(link), [".paperplane-ln"])  # hidden by the mount
        self.assertIn("is a bind mount of", r.stderr)

    def test_the_folder_left_behind_is_the_old_link(self):
        """The next launch, the mount gone (the menu's), the script without its rm: the same link again, never a
        link inside the old one."""
        link = os.path.join(self.home, ".smw")
        self.ln("-s", self.conf, self.home)
        calls, r = self.ln("-sfv", self.conf, link)
        self.assertEqual(calls, ["mount -o bind %s %s" % (self.conf, link)])
        self.assertEqual(r.stdout, "'%s' -> '%s'\n" % (link, self.conf))
        calls, _ = self.ln("-s", self.conf, self.home)
        self.assertEqual(calls, ["mount -o bind %s %s" % (self.conf, link)])

    def test_a_file_by_a_relative_target(self):
        write(os.path.join(self.games, "game.cfg"), "cfg\n")
        sub = os.path.join(self.games, "sub")
        os.makedirs(sub)
        calls, _ = self.ln("-s", "../game.cfg", "link.cfg", cwd=sub)
        self.assertEqual(calls, ["mount -o bind ./../game.cfg link.cfg"])
        self.assertEqual(read(os.path.join(sub, "link.cfg")), "")  # the mount point
        calls, _ = self.ln("-sf", "../game.cfg", "link.cfg", cwd=sub)  # an empty file there: mounted over
        self.assertEqual(calls, ["mount -o bind ./../game.cfg link.cfg"])

    def test_two_targets_into_a_folder(self):
        a, b, into = (os.path.join(self.games, n) for n in ("a", "b", "into"))
        for d in (a, b, into):
            os.makedirs(d)
        calls, _ = self.ln("-s", a, b, into)
        self.assertEqual([c for c in calls if c.startswith("mount")],
                         ["mount -o bind %s %s/a" % (a, into), "mount -o bind %s %s/b" % (b, into)])

    def test_busyboxs_ln_for_everything_else(self):
        os.makedirs(os.path.join(self.home, "full"))
        write(os.path.join(self.home, "full", "f"), "keep\n")
        write(os.path.join(self.other, "x"), "x\n")
        cases = [
            ("-s", os.path.join(self.other, "x"), os.path.join(self.other, "y")),  # not FAT
            (os.path.join(self.games, "Roms"), os.path.join(self.home, "hard")),  # a hard link
            ("-s", os.path.join(self.games, "none"), os.path.join(self.home, "none")),  # no target
            ("-sT", self.conf, os.path.join(self.home, "full")),  # a folder with files in it
            ("-s", "-S", ".bak", self.conf, os.path.join(self.home, "x")),  # an option it does not know
            ("--symbolic", "--backup", self.conf, os.path.join(self.home, "x")),
        ]
        for args in cases:
            calls, _ = self.ln(*args, rc=1)
            self.assertEqual(calls, ["ln " + " ".join(args)], args)
        calls, _ = self.ln("-s", os.path.join(self.other, "x"), os.path.join(self.other, "z"), LN_RC="0")
        self.assertEqual(calls, ["ln -s %s/x %s/z" % (self.other, self.other)])
        self.assertEqual(read(os.path.join(self.home, "full", "f")), "keep\n")

    def test_a_failed_mount_leaves_nothing(self):
        calls, _ = self.ln("-s", self.conf, self.home, rc=1, LN_MOUNT_RC="32")
        self.assertEqual(calls[-1], "rmdir " + os.path.join(self.home, ".smw"))
        self.assertFalse(os.path.exists(os.path.join(self.home, ".smw")))


class TestInstaller(unittest.TestCase):
    """frontend/shared/overlay/frontend/paperplane/pm-install.py with the network replaced: what it makes of a
    release zip, and its refusals. Nothing is downloaded."""

    def setUp(self):
        import importlib.util
        import tempfile
        path = os.path.join(os.path.dirname(HERE), "frontend", "shared", "overlay", "frontend", "paperplane", "pm-install.py")
        spec = importlib.util.spec_from_file_location("pm_install", path)
        self.pm = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(self.pm)
        self.tmp = tempfile.mkdtemp(prefix="pp-pminstall-")
        self.ports = os.path.join(self.tmp, "Roms", "ports")

    def tearDown(self):
        import shutil
        shutil.rmtree(self.tmp, ignore_errors=True)

    def zip_with(self, names):
        import hashlib
        import zipfile
        path = os.path.join(self.tmp, "PortMaster.zip")
        with zipfile.ZipFile(path, "w") as z:
            for n in names:
                z.writestr(n, "#!/bin/bash\n" if n.endswith(".sh") else "x")
        data = open(path, "rb").read()
        return path, ("sha256", hashlib.sha256(data).hexdigest()), len(data)

    def run_install(self, zpath, want, size):
        import shutil
        from unittest import mock

        def fake_download(url, size_, want_, dest):
            shutil.copyfile(zpath, dest)
            h = __import__("hashlib").new(want_[0])
            h.update(open(dest, "rb").read())
            if h.hexdigest() != want_[1]:
                raise self.pm.Failed(self.pm.EXIT_DOWNLOAD, "check")
        with mock.patch.object(self.pm, "release", return_value=("2026.11.17-0700", "https://x/PortMaster.zip", size, want)), \
                mock.patch.object(self.pm, "download", side_effect=fake_download):
            return self.pm.main(["pm-install.py", self.ports])

    def test_a_release_unpacks_into_ports_with_its_entry(self):
        zpath, want, size = self.zip_with(["PortMaster/", "PortMaster/PortMaster.sh", "PortMaster/control.txt"])
        self.assertEqual(self.run_install(zpath, want, size), 0)
        self.assertTrue(os.path.isfile(os.path.join(self.ports, "PortMaster", "control.txt")))
        self.assertEqual(read(os.path.join(self.ports, "PortMaster.sh")), "#!/bin/bash\n")
        self.assertEqual(sorted(os.listdir(self.ports)), ["PortMaster", "PortMaster.sh"])  # nothing left behind

    def test_a_wrong_checksum_or_a_strange_zip_is_refused_and_an_old_install_stays(self):
        write(os.path.join(self.ports, "PortMaster", "old.txt"), "old")
        zpath, want, size = self.zip_with(["PortMaster/PortMaster.sh"])
        self.assertEqual(self.run_install(zpath, ("sha256", "0" * 64), size), 3)
        zpath, want, size = self.zip_with(["PortMaster/PortMaster.sh", "../evil.sh"])
        self.assertEqual(self.run_install(zpath, want, size), 3)
        zpath, want, size = self.zip_with(["PortMaster/control.txt"])  # no PortMaster.sh
        self.assertEqual(self.run_install(zpath, want, size), 3)
        self.assertEqual(sorted(os.listdir(self.ports)), ["PortMaster"])
        self.assertEqual(read(os.path.join(self.ports, "PortMaster", "old.txt")), "old")

    def test_no_connection_is_its_own_code(self):
        import urllib.error
        from unittest import mock
        with mock.patch.object(self.pm.urllib.request, "urlopen", side_effect=urllib.error.URLError("no route")):
            self.assertEqual(self.pm.main(["pm-install.py", self.ports]), 2)


if __name__ == "__main__":
    unittest.main()
