#!/usr/bin/env python3
"""The real device code paths of PLATFORM=rk3326 (Linux 7.2): fb0, the KMS card by its driver's name, evdev structs,
ALSA control ioctls (the 7.2 rk817 codec's controls), sysfs, mount, the crash and display-failure exits. Runs inside
the shared build environment on arm64 Linux, see tests/run_tests_linux.sh. The kernel's side is a stand-in
(tests/device_shim.c)."""
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.dont_write_bytecode = True
import frames_to_png  # noqa: E402

BIN = os.environ["PP_SHIM_BIN"]
FRAMES = os.environ.get("PP_TEST_FRAMES", "/tmp/frames")
FAKE_RA = """#!/bin/sh
printf '%s\\n' "$@" > "$PAPERPLANE_RUN/ra-args"
env > "$PAPERPLANE_RUN/ra-env"
# The menu's open files while the game runs (the menu forks and execs RetroArch: it is the parent).
ls -l /proc/$PPID/fd > "$PAPERPLANE_RUN/ra-menu-fds" 2>/dev/null
echo "PP_TIMING ra_first_frame 2222"
# What the hardware showed: the game's framebuffer left on the CRTC.
[ -n "$PP_SHIM_DIR" ] && echo 99 > "$PP_SHIM_DIR/crtc_fb_override"
sleep 0.4
exit 0
"""
KEY_POWER, KEY_VOLDOWN, KEY_VOLUP = 116, 114, 115


def raw(level):
    """The volume's register value for a level, kernel_rk3326_mainline.h PP_VOLUME_RAW."""
    u = 0 if level == 0 else 255 - (20 - level) * 8
    return 255 - (192 - u * 174 // 255)
BTN_B, BTN_A = 304, 305
DPAD_DOWN = 545
BTN_F = 708


class Device(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="pp-dev-")
        self.shim = os.path.join(self.tmp, "shim")
        self.run_dir = os.path.join(self.tmp, "run")
        self.games = os.path.join(self.tmp, "games")
        for d in (self.shim, self.run_dir, self.games, FRAMES):
            os.makedirs(d, exist_ok=True)
        with open(os.path.join(self.shim, "fb0"), "wb") as fh:
            fh.truncate(1556480)
        with open(os.path.join(self.shim, "card0"), "wb") as fh:
            fh.truncate(720 * 540 * 4)
        sysdir = os.path.join(self.shim, "sys")
        for rel, value in (("class/backlight/backlight/max_brightness", "160\n"),
                           ("class/backlight/backlight/brightness", "80\n"),
                           ("class/backlight/backlight/bl_power", "0\n"),
                           ("class/power_supply/battery/capacity", "42\n"),
                           ("class/power_supply/battery/status", "Discharging\n"),
                           ("class/power_supply/battery/voltage_avg", "3712000\n"),
                           ("class/power_supply/rk817-charger/online", "0\n"),
                           ("devices/system/cpu/cpufreq/policy0/cpuinfo_max_freq", "1296000\n"),
                           ("devices/system/cpu/cpufreq/policy0/scaling_governor", "x\n"),
                           ("devices/system/cpu/cpufreq/policy0/scaling_max_freq", "x\n")):
            path = os.path.join(sysdir, rel)
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "w") as fh:
                fh.write(value)
        with open(os.path.join(self.shim, "cmdline"), "w") as fh:
            fh.write("root=/dev/mmcblk0p2 rootwait ro frontend=paperplane pp_screen=720x540\n")
        with open(os.path.join(self.run_dir, "t3"), "w") as fh:
            fh.write("1.29\n")
        ra = os.path.join(self.run_dir, "fake-ra")
        with open(ra, "w") as fh:
            fh.write(FAKE_RA)
        os.chmod(ra, 0o755)
        # Event nodes as FIFOs. This process keeps the write ends.
        shutil.rmtree("/dev/input", ignore_errors=True)
        os.makedirs("/dev/input")
        self.nodes = {}
        for i in range(4):
            path = f"/dev/input/event{i}"
            os.mkfifo(path)
            self.nodes[i] = os.open(path, os.O_RDWR)
        self.cores = os.path.join(self.tmp, "cores")
        os.makedirs(self.cores)
        open(os.path.join(self.cores, "gpsp_libretro.so"), "w").close()
        # The clock in the title bar would make frames differ across a minute boundary.
        os.makedirs(os.path.join(self.games, "PaperPlane"))
        with open(os.path.join(self.games, "PaperPlane", "settings.txt"), "w") as fh:
            fh.write("clock=off\n")
        d = os.path.join(self.games, "Roms", "gba")
        os.makedirs(d)
        for n in ("Advance Wars.gba", "Metroid.gba"):
            open(os.path.join(d, n), "w").close()
        self.out = os.path.join(self.tmp, "stdout")
        self.proc = None

    def tearDown(self):
        if self.proc and self.proc.poll() is None:
            self.proc.kill()
        for fd in self.nodes.values():
            os.close(fd)
        shutil.rmtree("/dev/input", ignore_errors=True)
        shutil.rmtree(self.tmp, ignore_errors=True)

    def start(self, **env):
        e = dict(os.environ, PP_SHIM_DIR=self.shim, PAPERPLANE_RUN=self.run_dir, PAPERPLANE_GAMES=self.games,
                 PAPERPLANE_REQUEST=os.path.join(self.run_dir, "request"),
                 PP_RETROARCH=os.path.join(self.run_dir, "fake-ra"), PP_CORES=self.cores, MALLOC_ARENA_MAX="1")
        e.update(env)
        self.proc = subprocess.Popen([BIN], env=e, stdout=open(self.out, "wb"), stderr=subprocess.STDOUT)

    def log(self):
        with open(self.out) as fh:
            return fh.read()

    def calls(self):
        try:
            with open(os.path.join(self.shim, "calls.log")) as fh:
                return fh.read()
        except FileNotFoundError:
            return ""

    def wait_for(self, text, timeout=8, source=None):
        end = time.time() + timeout
        while time.time() < end:
            if text in (source or self.log)():
                return
            time.sleep(0.01)
        self.fail(f"never saw {text!r}\n{self.log()}\n{self.calls()}")

    def wait_count(self, text, count, timeout=60):
        """Until the menu's log has TEXT COUNT times."""
        end = time.time() + timeout
        while time.time() < end:
            if self.log().count(text) >= count:
                return
            time.sleep(0.01)
        self.fail(f"saw {text!r} {self.log().count(text)} times, not {count}\n{self.log()}")

    def wait_frame(self, test, timeout=10):
        """Until what is on the panel passes TEST, read twice the same (a copy to it is not half done): that frame.
        At the limit the last frame read, for the caller's assertion to report."""
        end = time.time() + timeout
        last = None
        while time.time() < end:
            frame = self.scanout()
            if frame == last and test(frame):
                return frame
            last = frame
            time.sleep(0.01)
        return last

    def open_files(self):
        """The menu's open files, by their paths."""
        d = f"/proc/{self.proc.pid}/fd"
        links = []
        for f in os.listdir(d):
            try:
                links.append(os.readlink(os.path.join(d, f)))
            except FileNotFoundError:  # closed while listed
                pass
        return links

    def key(self, node, code, value):
        t = time.time()
        os.write(self.nodes[node], struct.pack("<qqHHi", int(t), 0, 1, code, value))
        os.write(self.nodes[node], struct.pack("<qqHHi", int(t), 0, 0, 0, 0))  # EV_SYN

    def press(self, node, code):
        self.key(node, code, 1)
        time.sleep(0.03)  # window: the key held about as long as a finger holds it
        self.key(node, code, 0)
        time.sleep(0.03)  # window: and let go as long before the next

    def hold(self, node, code, test):
        """Power held until the panel shows what test wants (the power dialog: the menu times the hold on its own
        clock as it reads the keys, so a fixed 1.1 s let go before a busy menu had read the press, and it took a tap);
        then let go. A tap sleeps. The frame seen."""
        self.key(node, code, 1)
        frame = self.wait_frame(test)
        self.key(node, code, 0)
        time.sleep(0.03)  # window: let go as long before the next key
        return frame

    def panel(self):
        return frames_to_png.to_panel(self.scanout())

    def scanout(self):
        """What is on the panel: fb0 until the hand-over to KMS, then the dumb buffer."""
        name = "card0" if "display_handover to=kms" in self.log() else "fb0"
        with open(os.path.join(self.shim, name), "rb") as fh:
            return fh.read(720 * 540 * 4)

    def save(self, name):
        frames_to_png.write_png(os.path.join(FRAMES, name + ".png"), self.panel())

    def test_whole_path(self):
        with open(os.path.join(self.games, "PaperPlane", "settings.txt"), "a") as fh:
            fh.write("power_button=ask\n")  # the power dialog below
        self.start()
        self.wait_for("first_frame")
        self.wait_for("input_ready devices=3")  # the headphone node has no buttons
        self.wait_for("display=fb0")
        self.wait_for("rot180=1")
        self.wait_for("systems_ready count=1")
        self.wait_for("folder_read items=2")
        # Mixer: the mux on HP and the menu's volume mapping at the default level 14.
        self.wait_for("mixer path HP", source=self.calls)
        self.wait_for(f"mixer volume {raw(14)} {raw(14)}", source=self.calls)
        self.wait_for(f"mount /dev/mmcblk0p3 {self.games} vfat flags=1024 data=utf8,iocharset=ascii",
                      source=self.calls)  # MS_NOATIME
        self.assertIn("rot180=1", self.log())
        self.wait_for("display_handover to=kms")  # logged once the systems screen is drawn and on the KMS buffer
        self.save("40-device-path-systems")
        # Governor and ceiling.
        with open(os.path.join(self.shim, "sys/devices/system/cpu/cpufreq/policy0/scaling_governor")) as fh:
            self.assertEqual(fh.read(), "performance\n")
        with open(os.path.join(self.shim, "sys/devices/system/cpu/cpufreq/policy0/scaling_max_freq")) as fh:
            self.assertEqual(fh.read(), "1296000\n")
        # Base markers.
        self.assertTrue(os.path.exists(os.path.join(self.run_dir, "menu_first_draw")))
        self.assertIn("t3=1.29", self.log())
        # Into the system. Then down, and play: a real 24-byte input_event each time.
        before = self.scanout()
        self.press(2, BTN_A)
        opened = self.wait_frame(lambda f: f != before)
        self.assertNotEqual(opened, before)
        self.press(2, DPAD_DOWN)
        self.assertNotEqual(self.wait_frame(lambda f: f != opened), opened)
        self.save("41-device-path-list")
        list_frame = self.scanout()
        self.assertTrue(os.path.exists(os.path.join(self.run_dir, "first_input")))
        # Holding F: brightness, not volume.
        with open(os.path.join(self.shim, "held"), "w") as fh:
            fh.write(str(BTN_F))
        self.press(3, KEY_VOLUP)
        os.unlink(os.path.join(self.shim, "held"))
        with open(os.path.join(self.shim, "sys/class/backlight/backlight/brightness")) as fh:
            self.assertEqual(fh.read(), "128\n")  # level 8 of 10 (the default 7, one up) of 160
        self.press(3, KEY_VOLUP)
        self.wait_for(f"mixer volume {raw(15)} {raw(15)}", source=self.calls)
        # Until the volume message has gone (1.5 s after the key): the list as it was (the light is not in the frame).
        self.assertEqual(self.wait_frame(lambda f: f == list_frame), list_frame)
        # Play. The hand-over from fb0 to the menu's KMS buffer was made once the systems screen was up (PP_KMS_EARLY);
        # then DRM master is dropped but the fd stays open, so the kernel's lastclose never runs.
        self.press(2, BTN_A)
        self.wait_for("game_launch")
        self.wait_for("display_handover to=kms")
        self.wait_for("drm drop_master", source=self.calls)
        end = time.time() + 10
        while [p for p in self.open_files() if p.endswith("/fb0")] and time.time() < end:
            time.sleep(0.01)
        links = self.open_files()
        self.assertFalse([p for p in links if p.endswith("/fb0")], links)
        self.assertNotIn("menu_back", self.log())  # seen while the game runs
        self.assertTrue([p for p in links if p.endswith("/card0")], links)
        # The volume keys still work during the game.
        self.press(3, KEY_VOLUP)
        self.wait_for(f"mixer volume {raw(16)} {raw(16)}", source=self.calls)
        self.wait_for("menu_back", timeout=5)
        log = self.log()
        self.assertIn("display_check path=kms master=ok found_fb=99", log)
        self.assertIn("crtc_fb=77 ours=77 mode=720x540@61.708 ok=1", log)
        self.assertIn("display=kms", log)
        self.assertIn("ra_first_frame ms=2222", log)
        self.assertIn("game_exit rc=0", log)
        self.save("43-device-path-back-kms")  # menu_back is logged after the redraw
        self.assertEqual(self.scanout(), list_frame)  # same screen, same place
        with open(os.path.join(self.run_dir, "ra-args")) as fh:
            args = fh.read()
        self.assertIn("Metroid.gba", args)
        runtime = os.path.join(self.run_dir, "retroarch-runtime.cfg")
        self.assertIn(runtime + "|" + self.games + "/PaperPlane/retroarch-append.cfg", args)
        with open(runtime) as fh:
            self.assertEqual(fh.read(), f'video_refresh_rate = "61.708"\nsystem_directory = "{self.games}/Bios"\n'
                                        f'savefile_directory = "{self.games}/Saves/gba"\n'
                                        f'savestate_directory = "{self.games}/States/gba"\n')
        # Battery from the real sysfs paths, after the first frame.
        self.assertIn("battery_first pct=42 status=discharging ac=-1 usb=0 mv=3712", log)  # 7.2: no AC supply
        self.assertLess(log.index("first_frame"), log.index("battery_first"))
        self.assertTrue(os.path.exists(os.path.join(self.run_dir, "paperplane-kms")))
        # A second game: no second hand-over, the same buffer.
        self.press(2, BTN_A)
        self.wait_count("game_exit rc=0 ", 2)
        self.wait_count("menu_back", 2)
        self.assertEqual(self.log().count("display_handover"), 1)
        self.assertEqual(self.log().count("display_check path=kms"), 2)
        self.assertEqual(self.scanout(), list_frame)
        # Power held: asks first. Then yes.
        self.assertNotEqual(self.hold(0, KEY_POWER, lambda f: f != list_frame), list_frame)  # the dialog
        self.save("42-device-path-power")
        self.press(2, BTN_B)
        self.assertEqual(self.wait_frame(lambda f: f == list_frame), list_frame)
        self.assertNotEqual(self.hold(0, KEY_POWER, lambda f: f != list_frame), list_frame)
        self.press(2, BTN_A)
        self.assertEqual(self.proc.wait(timeout=5), 0)
        with open(os.path.join(self.run_dir, "request")) as fh:
            self.assertEqual(fh.read(), "poweroff\n")
        logs = os.path.join(self.games, "PaperPlane", "logs")
        with open(os.path.join(logs, "boot-00001.txt")) as fh:
            text = fh.read()
        for word in ("frontend_start", "first_frame", "input_ready", "game_launch", "game_exit",
                     "ra_first_frame", "menu_back", "menu_exit"):
            self.assertIn(word, text)

    def test_screen_off_and_wake_through_bl_power(self):
        with open(os.path.join(self.games, "PaperPlane", "settings.txt"), "w") as fh:
            fh.write("screen_off_s=5\nsleep_after_s=900\nclock=off\n")  # the clock would change the frame
        bl = os.path.join(self.shim, "sys/class/backlight/backlight/bl_power")
        self.start()
        self.wait_for("folder_read items=2")
        self.wait_for("display_handover to=kms")  # logged once the systems screen is drawn and on the KMS buffer
        before = self.scanout()
        def bl_power():
            with open(bl) as fh:
                return fh.read()
        # The backlight's file itself: the menu logs screen_off before it writes bl_power.
        self.wait_for("screen_off after_s=5", timeout=9)
        self.wait_for("4\n", source=bl_power)
        self.press(2, BTN_A)  # wakes only
        self.wait_for("screen_on reason=key")
        self.wait_for("0\n", source=bl_power)
        # window: the redraw after the wake (screen_on is logged before it); a waking A that opened something would
        # show in this time.
        time.sleep(0.05)
        self.assertEqual(self.scanout(), before)
        self.press(2, BTN_A)  # now it opens the system
        self.assertNotEqual(self.wait_frame(lambda f: f != before), before)

    def test_power_tap_sleeps_with_the_power_off_alarm(self):
        # Sleep is on by default: no setting needed.
        state = os.path.join(self.shim, "sys/power/state")
        os.makedirs(os.path.dirname(state))
        open(state, "w").close()
        rtc = os.path.join(self.shim, "sys/class/rtc/rtc0")
        os.makedirs(rtc)
        with open(os.path.join(rtc, "since_epoch"), "w") as fh:
            fh.write("1794096000\n")
        with open(os.path.join(rtc, "wakealarm"), "w") as fh:
            fh.write("")
        with open(os.path.join(self.games, "PaperPlane", "settings.txt"), "a") as fh:
            fh.write("sleep_poweroff_s=14400\n")  # Power off delay: 4 h
        self.start(PP_SHIM_WAKE_POWER="1")
        self.wait_for("folder_read items=2")
        self.wait_for("kdsetmode 1", source=self.calls)  # KD_GRAPHICS on tty1
        time.sleep(2.1)  # window: a tap right after the start does not sleep (NO_TAP_SLEEP_AFTER_START_MS)
        self.press(0, KEY_POWER)  # a tap
        self.wait_for("sleep_wake")
        with open(state) as fh:
            self.assertEqual(fh.read(), "mem\n")
        with open(os.path.join(self.shim, "sys/class/backlight/backlight/bl_power")) as fh:
            self.assertEqual(fh.read(), "0\n")
        self.wait_for("mixer path HP", source=self.calls)
        log = self.log()
        self.assertIn("sleep_enter reason=button poweroff_after_s=14400 alarm_rtc=1794110400 rtc=1794096000", log)
        self.assertIn("wake power queued", self.calls())
        # The stand-in RTC did not move, so not the alarm; the queued KEY_POWER makes it power.
        self.assertIn("sleep_woke by=power", log)
        self.assertLess(log.index("sleep_enter reason=button"), log.index("screen_on reason=wake"))
        # Cleared, set, cleared again after the wake: three writes, each opened afresh.
        self.assertEqual(self.calls().count("open /sys/class/rtc/rtc0/wakealarm flags=1"), 3)
        with open(os.path.join(rtc, "wakealarm")) as fh:
            self.assertEqual(fh.read(), "0\n")
        self.proc.terminate()
        self.proc.wait(timeout=8)
        self.assertIn("kdsetmode 0", self.calls())  # KD_TEXT again on the way out

    def test_charger_shows_on_screen(self):
        with open(os.path.join(self.shim, "sys/class/power_supply/battery/status"), "w") as fh:
            fh.write("Charging\n")
        with open(os.path.join(self.shim, "sys/class/power_supply/rk817-charger/online"), "w") as fh:
            fh.write("1\n")
        self.start()
        self.wait_for("battery_first pct=42 status=charging ac=-1 usb=1")
        self.wait_for("systems_ready")
        self.wait_for("display_handover to=kms")  # logged once the systems screen is drawn and on the KMS buffer
        self.save("44-device-path-charging")

    def test_restart_after_handover_starts_on_kms(self):
        open(os.path.join(self.run_dir, "paperplane-kms"), "w").close()
        self.start()
        self.wait_for("first_frame")
        self.assertIn("display=kms", self.log())
        self.wait_for("drm setcrtc crtc=31 fb=77 mode=720x540 clock=30000", source=self.calls)

    def test_the_hand_over_leaves_fb0_black(self):
        """fb0 is on screen again when the menu exits: no old picture."""
        self.start()
        self.wait_for("display_handover to=kms")
        with open(os.path.join(self.shim, "fb0"), "rb") as fh:
            self.assertEqual(set(fh.read()), {0})
        self.assertNotEqual(set(self.scanout()), {0})

    def test_the_start_leaves_the_light_to_the_panel_driver(self):
        """The panel may still be waking when the menu starts: only the level is set, the light stays off."""
        light = os.path.join(self.shim, "sys/class/backlight/backlight")
        with open(os.path.join(light, "bl_power"), "w") as fh:
            fh.write("4\n")
        self.start()
        self.wait_for("display_handover to=kms")
        with open(os.path.join(light, "brightness")) as fh:
            self.assertEqual(fh.read(), "112\n")
        with open(os.path.join(light, "bl_power")) as fh:
            self.assertEqual(fh.read(), "4\n")

    def test_handover_failure_keeps_fb0(self):
        self.start(PP_SHIM_NO_DRM="1")
        self.wait_for("systems_ready")
        self.press(2, BTN_A)
        self.wait_for("folder_read")  # the second A plays once the folder is read; before, it finds no game
        self.press(2, BTN_A)
        self.wait_for("display_handover failed")
        self.wait_for("menu_back", timeout=5)
        self.assertIn("display_check path=fb0", self.log())
        self.wait_for("fbioblank 0", source=self.calls)

    def test_no_display_means_cannot_start(self):
        self.start(PP_SHIM_NO_FB="1", PP_SHIM_NO_DRM="1")
        rc = self.proc.wait(timeout=5)
        self.assertEqual(rc, 78, self.log())
        with open(os.path.join(self.run_dir, "frontend_reason")) as fh:
            reason = fh.read()
        self.assertIn("/dev/fb0", reason)
        self.assertIn("no rockchip card", reason)

    def test_rotate_word(self):
        with open(os.path.join(self.shim, "cmdline"), "w") as fh:
            fh.write("root=/dev/mmcblk0p2 pp_rotate=0 pp_screen=720x540\n")
        self.start()
        self.wait_for("rot180=0")
        self.wait_for("systems_ready")
        self.wait_for("display_handover to=kms")  # logged once the systems screen is drawn and on the KMS buffer
        # Title bar at the top of memory now.
        scan = self.scanout()
        self.assertEqual(scan[10 * 2880 + 12:10 * 2880 + 15], bytes((0x2C, 0x23, 0x1C)))

    # ---- pp_screen=WxH (src/core/pp.h pp_panel): the R36S's 640x480 panel on the same rk3326 build ----

    def r36s_panel(self, words):
        """The shim's panel at 640x480 (fb0 and the KMS mode), and this kernel command line."""
        with open(os.path.join(self.shim, "fb0"), "wb") as fh:
            fh.truncate((640 * 480 * 4 + 4095) & ~4095)
        with open(os.path.join(self.shim, "card0"), "wb") as fh:
            fh.truncate(640 * 480 * 4)
        with open(os.path.join(self.shim, "cmdline"), "w") as fh:
            fh.write("root=/dev/mmcblk0p2 rootwait ro frontend=paperplane " + words + "\n")

    def test_without_the_word_it_does_not_start(self):
        """No pp_screen (required device data): no size is guessed, the menu does not start and says why."""
        self.r36s_panel("pp_rotate=0")
        self.start(PP_SHIM_PANEL="640x480")
        self.assertEqual(self.proc.wait(timeout=5), 78, self.log())
        with open(os.path.join(self.run_dir, "frontend_reason")) as fh:
            self.assertIn("no pp_screen word on the kernel command line", fh.read())
        self.assertIn("screen_word pp_screen=none used=0", self.log())

    def upright_640x480(self, scan):
        self.assertEqual(scan[10 * 2560 + 12:10 * 2560 + 15], bytes((0x2C, 0x23, 0x1C)))  # the title bar at the top
        self.assertEqual(scan[470 * 2560 + 12:470 * 2560 + 15], bytes((0x2C, 0x23, 0x1C)))  # the footer at the bottom

    def test_640x480_panel_on_fb0(self):
        """Without KMS the systems screen stays on fb0, unrotated there too."""
        self.r36s_panel("pp_rotate=0 pp_screen=640x480")
        self.start(PP_SHIM_PANEL="640x480", PP_SHIM_NO_DRM="1")
        self.wait_for("display_handover failed")
        self.upright_640x480(self.scanout())

    def test_640x480_panel_with_the_word(self):
        """pp_screen=640x480 and pp_rotate=0: fb0 taken at 640x480 unrotated, the hand-over finds the
        640x480 mode, and RetroArch gets video_rotation 0 in the runtime file."""
        self.r36s_panel("pp_rotate=0 pp_screen=640x480")
        self.start(PP_SHIM_PANEL="640x480")
        self.wait_for("first_frame")
        self.wait_for("systems_ready")
        log = self.log()
        self.assertIn("display=fb0 rot180=0", log)
        self.assertIn("screen_word pp_screen=640x480 used=1 panel=640x480", log)
        self.assertLess(log.index("first_frame"), log.index("screen_word"))
        self.wait_for("display_handover to=kms")  # the systems screen drawn on fb0, then on the KMS buffer
        self.upright_640x480(self.scanout())
        self.press(2, BTN_A)
        self.wait_for("folder_read")  # the second A plays once the folder is read; before, it finds no game
        self.press(2, BTN_A)
        self.wait_for("display_handover to=kms")
        self.wait_for("menu_back", timeout=5)
        self.assertIn("mode=640x480@", self.log())
        self.wait_for("drm setcrtc crtc=31 fb=77 mode=640x480", source=self.calls)
        with open(os.path.join(self.run_dir, "retroarch-runtime.cfg")) as fh:
            runtime = fh.read()
        self.assertIn('video_rotation = "0"\n', runtime)
        self.assertTrue(runtime.startswith('video_refresh_rate = "'), runtime)  # the 640x480 mode's rate

    # ---- a panel mounted a quarter turn: 480x640 in memory, 640x480 on screen ----

    TITLE_BAR = bytes((0x2C, 0x23, 0x1C))

    def start_turned(self, words, orientation):
        with open(os.path.join(self.shim, "fb0"), "wb") as fh:
            fh.truncate((480 * 640 * 4 + 4095) & ~4095)
        with open(os.path.join(self.shim, "card0"), "wb") as fh:
            fh.truncate(480 * 640 * 4)
        with open(os.path.join(self.shim, "cmdline"), "w") as fh:
            fh.write(f"root=/dev/mmcblk0p2 frontend=paperplane pp_screen=480x640 {words}\n")
        self.start(PP_SHIM_PANEL="480x640", PP_SHIM_ORIENTATION=orientation)

    def turned_title_bar(self, turn):
        """Column 3, row 10 of the screen, in the turned scanout memory."""
        x, y = (10, 639 - 3) if turn == 270 else (479 - 10, 3)
        at = y * 1920 + x * 4
        return self.scanout()[at:at + 3]

    def test_the_list_comes_before_the_panels_first_mode_set_ends(self):
        busy = os.path.join(self.shim, "mode_set")
        open(busy, "w").close()
        self.start_turned("pp_rotate=270", "Left Side Up")
        self.wait_for("drm open waits", source=self.calls)  # the hand-over's open: the list is on fb0
        log = self.log()
        self.assertIn("systems_ready count=1", log)
        self.assertIn("panel_turn angle=270 screen=640x480 from=pp_rotate", log)
        self.assertNotIn("display_handover", log)
        self.assertEqual(self.turned_title_bar(270), self.TITLE_BAR)
        os.remove(busy)
        self.wait_for("display_handover to=kms")
        self.assertIn('panel_turn check=ok pp_rotate=270 connector="Left Side Up" angle=270', self.log())
        self.assertEqual(self.turned_title_bar(270), self.TITLE_BAR)

    def test_the_connector_corrects_a_wrong_rotate_word(self):
        self.start_turned("pp_rotate=270", "Right Side Up")
        self.wait_for("display_handover to=kms")
        self.assertIn('panel_turn check=differs pp_rotate=270 connector="Right Side Up" angle=90', self.log())
        self.assertEqual(self.turned_title_bar(90), self.TITLE_BAR)

    def test_a_turned_panel_without_the_rotate_word(self):
        self.start_turned("", "Left Side Up")
        self.wait_for("display_handover to=kms")
        self.assertIn("panel_turn angle=270 screen=640x480 from=connector", self.log())
        self.assertNotIn("panel_turn check=", self.log())
        self.assertEqual(self.turned_title_bar(270), self.TITLE_BAR)

    def test_screen_word_is_checked_against_the_panel(self):
        """pp_screen=640x480 on a 720x540 panel: neither fb0 nor KMS is taken (the size check stays)."""
        with open(os.path.join(self.shim, "cmdline"), "w") as fh:
            fh.write("root=/dev/mmcblk0p2 pp_screen=640x480\n")
        self.start()
        self.assertEqual(self.proc.wait(timeout=5), 78, self.log())
        with open(os.path.join(self.run_dir, "frontend_reason")) as fh:
            reason = fh.read()
        self.assertIn("fb0 is 720x540, not 640x480", reason)
        self.assertIn("no connected 640x480 connector", reason)
        self.assertIn("screen_word pp_screen=640x480 used=1 panel=640x480", self.log())

    def test_a_malformed_screen_word_does_not_start(self):
        """A word pp_panel_parse refuses is no size: the menu does not start, as without the word."""
        with open(os.path.join(self.shim, "cmdline"), "w") as fh:
            fh.write("root=/dev/mmcblk0p2 pp_screen=640x48O\n")
        self.start()
        self.assertEqual(self.proc.wait(timeout=5), 78, self.log())
        with open(os.path.join(self.run_dir, "frontend_reason")) as fh:
            self.assertIn("pp_screen=640x48O is not a panel size", fh.read())
        self.assertIn("screen_word pp_screen=640x48O used=0", self.log())

    def test_button_sounds_through_the_pcm(self):
        """Button sounds (src/features/uisound.c) on the codec's PCM, as the stand-in kernel answers: opened non-blocking,
        set up as tinyalsa sets up the media helper's PCM, prepared, written, started, and stopped after each sound's
        zero tail; what played starts and ends at zero; the device is closed when the game starts; a key while
        another program holds the device opens nothing and the menu goes on."""
        self.start()
        self.wait_for("input_ready devices=3")
        self.wait_for("systems_ready count=1")
        self.wait_for("display_handover to=kms")
        self.press(2, BTN_A)  # into GBA: A's sound
        self.wait_for("pcm drop", source=self.calls)
        self.press(2, DPAD_DOWN)  # a move's tick
        end = time.time() + 5
        while self.calls().count("pcm drop") < 2 and time.time() < end:
            time.sleep(0.01)
        calls = self.calls()
        order = [calls.index(w) for w in ("pcm open nonblock=1", "pcm hw_params period=1024 buffer=4096",
                                          "pcm sw_params start=4096 stop=4096 silence=4096 avail_min=1024",
                                          "pcm prepare", "pcm start queued=", "pcm drop")]
        self.assertEqual(order, sorted(order), calls)
        self.assertEqual(calls.count("pcm open"), 1, calls)  # kept open between the two sounds
        self.assertNotIn("pcm hw_params refused", calls)
        self.assertNotIn("uisound_error", self.log())
        with open(os.path.join(self.shim, "pcm"), "rb") as fh:
            played = fh.read()
        left = struct.unpack("<%dh" % (len(played) // 2), played)[0::2]
        self.assertGreater(len(left), 2000)
        self.assertEqual(left[0], 0)
        self.assertEqual(set(left[-100:]), {0})
        self.assertGreater(max(abs(v) for v in left), 1000)
        # A game: the menu's PCM is closed before it starts (the menu's files as the game saw them: back in the menu
        # after the game, the device is opened again).
        self.press(2, BTN_A)
        self.wait_for("ra_first_frame")
        with open(os.path.join(self.run_dir, "ra-menu-fds")) as fh:
            fds = fh.read()
        self.assertIn(" -> ", fds)  # the listing was read
        self.assertNotIn("/shim/pcm", fds)
        self.wait_for("menu_back", timeout=5)
        # Another program has the device: the key's sound is dropped after its wait, nothing else changes.
        self.proc.terminate()
        self.assertEqual(self.proc.wait(timeout=5), 0)
        os.unlink(os.path.join(self.shim, "calls.log"))
        self.start(PP_SHIM_PCM_BUSY="1")
        self.wait_for("systems_ready count=1")
        self.press(2, BTN_A)
        self.wait_for("folder_read items=2")
        time.sleep(0.4)  # window: the key's sound would open the device in this time
        self.assertNotIn("pcm open", self.calls())
        self.assertNotIn("uisound_error", self.log())
        self.proc.terminate()
        self.assertEqual(self.proc.wait(timeout=5), 0)

    def test_english_opens_no_language_or_font_file(self):
        """English in the Classic font: up to the systems screen and a game list, no open under the frontend's lang/ or
        fonts/ (every open is traced, device_shim.c); with the default font (Ubuntu) its glyph file only. Chinese, the
        same start: its catalogue is opened there."""
        for settings, fonts in (("clock=off\nfont=classic\n", []),
                                ("clock=off\n", ["open /frontend/paperplane/fonts/ubuntu-mono-derivative-paperplane.bin"])):
            with open(os.path.join(self.games, "PaperPlane", "settings.txt"), "w") as fh:
                fh.write(settings)
            if os.path.exists(os.path.join(self.shim, "calls.log")):
                os.remove(os.path.join(self.shim, "calls.log"))
            self.start()
            self.wait_for("systems_ready")  # the second start draws on the shim's card as the first left it: no hand-over line
            time.sleep(0.3)
            self.press(2, BTN_A)
            self.wait_for("folder_read items=2")
            time.sleep(0.3)
            opened = [l for l in self.calls().splitlines() if l.startswith("open /frontend/")]
            self.assertEqual([l for l in opened if "/lang/" in l or "/fonts/" in l], fonts, opened)
            self.proc.terminate()
            self.proc.wait(timeout=5)
        with open(os.path.join(self.games, "PaperPlane", "settings.txt"), "w") as fh:
            fh.write("clock=off\nlanguage=zh\n")
        os.remove(os.path.join(self.shim, "calls.log"))
        self.start()
        self.wait_for("language lang=zh")
        self.assertIn("open /frontend/paperplane/lang/zh.mo\n", self.calls())

    def test_sigterm_flushes_and_exits(self):
        self.start()
        self.wait_for("systems_ready")
        self.proc.terminate()
        self.assertEqual(self.proc.wait(timeout=5), 0)
        self.assertIn("menu_exit", self.log())
        self.assertFalse(os.path.exists(os.path.join(self.run_dir, "request")))


if __name__ == "__main__":
    unittest.main(verbosity=1)
