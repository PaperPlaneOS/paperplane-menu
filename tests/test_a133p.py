#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The A133P's frontend files, from the sources alone: the slang shaders, which RetroArch's Vulkan driver
takes, and the controller profiles. Run with python3 -I."""
import os
import re
import sys
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
sys.dont_write_bytecode = True
import make_frontend  # noqa: E402
import render_frontend  # noqa: E402

SHADERS = os.path.join(ROOT, make_frontend.SHADER_DIR)
PROFILES = os.path.join(ROOT, "frontend", "a133p", "overlay", "frontend", "paperplane", "autoconfig", "linuxraw")


def read(path):
    with open(path, encoding="utf-8") as fh:
        return fh.read()


class TestSlangPresets(unittest.TestCase):
    def test_the_cores_preset_is_there(self):
        target = re.fullmatch(rb'#reference "\.\./(shaders/[^"]+)"\n', make_frontend.SLANG_PRESET)[1].decode()
        self.assertIn(target, make_frontend.shader_files())

    def test_every_file_a_preset_names_is_there(self):
        for f in sorted(os.listdir(SHADERS)):
            if not f.endswith(".slangp"):
                continue
            text = read(os.path.join(SHADERS, f))
            count = int(re.search(r'^shaders = "?(\d+)"?', text, re.M)[1])
            files = re.findall(r'= "?([^"\s]+\.(?:slang|png))"?$', text, re.M)
            self.assertEqual(sum(n.endswith(".slang") for n in files), count, f)
            for n in files:
                self.assertTrue(os.path.isfile(os.path.join(SHADERS, n)), f"{f}: {n}")


class TestControllers(unittest.TestCase):
    def test_the_brick_s_own_profile_is_retroarch_cfg_s(self):
        cfg = render_frontend.render("a133p")["overlay/frontend/paperplane/retroarch.cfg"]
        own = dict(re.findall(r'^input_(\w+)_btn = "(\d+)"$', read(os.path.join(PROFILES, "TrimUI_Brick_Gamepad.cfg")), re.M))
        self.assertEqual(own, dict(re.findall(r'^input_player1_(\w+)_btn = "(\d+)"$', cfg, re.M)))

    def test_the_other_profiles_are_the_h700_s(self):
        h700 = PROFILES.replace(os.path.join("frontend", "a133p"), os.path.join("frontend", "h700"), 1)
        for f in os.listdir(PROFILES):
            if f != "TrimUI_Brick_Gamepad.cfg":
                self.assertEqual(read(os.path.join(PROFILES, f)), read(os.path.join(h700, f)), f)


if __name__ == "__main__":
    unittest.main()
