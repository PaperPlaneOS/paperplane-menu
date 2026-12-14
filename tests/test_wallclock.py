#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The menu's tests compare no measured time with a limit and sleep no fixed time before a check, but where a comment
says why (# hang guard:, # bound:, # window:) or in a timing job (tests/suites.json "alone"): PaperPlane's
tools/wallclock_check.py (PAPERPLANE_BASE, default ../paperplane beside this checkout), which says what it finds.
Run with: python3 -I tests/test_wallclock.py"""
import os
import sys
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BASE = os.environ.get("PAPERPLANE_BASE") or os.path.join(os.path.dirname(ROOT), "paperplane")
sys.path.insert(0, os.path.join(BASE, "tools"))
sys.dont_write_bytecode = True
import wallclock_check  # noqa: E402


class ThisRepository(unittest.TestCase):
    def test_no_wall_clock_limit_or_fixed_sleep_without_its_reason(self):
        found = wallclock_check.check(ROOT)
        self.assertEqual(found, [], "\n" + "\n".join(f"{p}:{n}: {k}: {t}" for p, n, k, t in found) +
                         "\nWait for the event instead (a script's waitlog, waitcount, waitbattery, idle with "
                         "PP_FAKE_IDLE), or say why on the line (# hang guard:, # bound:, # window:); real-time "
                         "behaviour goes in test_menu_timing (tests/suites.json \"alone\").")


if __name__ == "__main__":
    unittest.main(verbosity=1)
