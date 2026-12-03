#!/usr/bin/env python3
"""Time zones (src/core/tz.c) against the computer's own tzdata, through Python's zoneinfo.

    python3 -I tests/test_tz.py

Builds src/core/tz.c with tests/tz_check.c, then for every zone in the list asks it the offset
hourly from 7 November 2026 to 2031 and one second either side of every change in that time, and
compares with zoneinfo for the zone's IANA name. A difference means the evaluator or the
copied rule is wrong. Also checks each rule against the computer's TZif footer when the
computer's tzdata has the zone. Skips without a C compiler or without tzdata.
"""
import datetime
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
import zoneinfo

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# From PaperPlane's earliest believable time (its ppsntp MIN_UNIX_TIME, 2026-11-07): the menu only
# shows the time from now on, and the list keeps only the rules from then.
START = int(datetime.datetime(2026, 11, 7, tzinfo=datetime.timezone.utc).timestamp())
END = int(datetime.datetime(2031, 1, 1, tzinfo=datetime.timezone.utc).timestamp())


def tz_available():
    try:
        zoneinfo.ZoneInfo("Europe/Paris")
        return True
    except Exception:
        return False


class Checker(unittest.TestCase):
    """Builds tests/tz_check.c with src/core/tz.c; no tests of its own."""

    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp(prefix="pp-tz-")
        cls.exe = os.path.join(cls.dir, "tz_check")
        subprocess.run(["cc", "-std=gnu11", "-O1", "-Wall", "-Wextra", "-Werror", "-o", cls.exe,
                        os.path.join(ROOT, "tests", "tz_check.c"), os.path.join(ROOT, "src", "core", "tz.c")], check=True)
        out = subprocess.run([cls.exe, "list"], capture_output=True, text=True, check=True).stdout
        cls.zones = [line.split("\t") for line in out.splitlines()]
        out = subprocess.run([cls.exe, "befores"], capture_output=True, text=True, check=True).stdout
        cls.befores = {}
        for line in out.splitlines():
            zid, until, before = line.split("\t")
            cls.befores[zid] = (int(until), before)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.dir, ignore_errors=True)

    def ask(self, queries):
        text = "".join(f"{z} {t}\n" for z, t in queries)
        out = subprocess.run([self.exe], input=text, capture_output=True, text=True, check=True).stdout.split("\n")
        return [int(line.split()[1]) for line in out if line]

    def rule_at(self, z, t):
        zid, posix, label = self.zones[z]
        if zid in self.befores and t < self.befores[zid][0]:
            return self.befores[zid][1]
        return posix


@unittest.skipUnless(shutil.which("cc") and tz_available(), "needs a C compiler and tzdata")
class Zones(Checker):

    def test_every_zone_matches_tzdata_from_now_to_2030(self):
        bad = []
        for i, (zid, posix, label) in enumerate(self.zones):
            zi = zoneinfo.ZoneInfo(zid)
            times = list(range(START, END, 3600))
            # Every change in the period, and a second either side.
            prev = None
            for t in range(START, END, 3600):
                off = datetime.datetime.fromtimestamp(t, zi).utcoffset()
                if prev is not None and off != prev:
                    lo, hi = t - 3600, t
                    while hi - lo > 1:
                        mid = (lo + hi) // 2
                        if datetime.datetime.fromtimestamp(mid, zi).utcoffset() == prev:
                            lo = mid
                        else:
                            hi = mid
                    times += [hi - 1, hi, hi + 1]
                prev = off
            got = self.ask([(i, t) for t in times])
            for t, g in zip(times, got):
                want = int(datetime.datetime.fromtimestamp(t, zi).utcoffset().total_seconds())
                if g != want:
                    bad.append((zid, t, g, want))
                    break
        self.assertEqual(bad, [])

    def test_rules_are_the_tzdata_footers(self):
        checked = 0
        for zid, posix, label in self.zones:
            for base in ("/usr/share/zoneinfo", "/usr/lib/zoneinfo"):
                path = os.path.join(base, zid)
                if os.path.exists(path):
                    with open(path, "rb") as fh:
                        foot = fh.read().rstrip(b"\n").rsplit(b"\n", 1)[1].decode()
                    self.assertEqual(posix, foot, zid)
                    checked += 1
                    break
        if not checked:
            self.skipTest("no TZif files here")

    def test_list_is_west_to_east_with_short_ascii_labels(self):
        ids = [z[0] for z in self.zones]
        self.assertEqual(len(ids), len(set(ids)))
        # The standard offset of each rule, as tz.c reads it with no daylight time: "-1 T RULE"
        # for a rule with only its standard part.
        std_only = [z[1].split(",")[0] for z in self.zones]
        out = subprocess.run([self.exe], input="".join(f"-1 0 {p}\n" for p in std_only),
                             capture_output=True, text=True).stdout.split()
        stds = [int(x) for x in out[1::2]]
        self.assertEqual(len(stds), len(ids))
        self.assertEqual(stds, sorted(stds))
        for zid, posix, label in self.zones:
            self.assertLessEqual(len(label), 18, zid)
            self.assertTrue(label.isascii(), zid)

    def test_rule_forms(self):
        cases = [
            ("UTC0", 0, 0), ("<+0545>-5:45", 0, 20700), ("NST3:30NDT,M3.2.0,M11.1.0", 0, -12600),
            # J and plain day numbers: J60 is always 1 March; 60, counted from 0 with 29 February, is
            # 1 March in a leap year.
            ("AAA0BBB,J60/0,J300/0", int(datetime.datetime(2028, 3, 1, 0, 0, 1, tzinfo=datetime.timezone.utc).timestamp()), 3600),
            ("AAA0BBB,60/0,300/0", int(datetime.datetime(2028, 2, 29, 23, 59, 59, tzinfo=datetime.timezone.utc).timestamp()), 0),
            ("AAA0BBB,60/0,300/0", int(datetime.datetime(2028, 3, 1, 0, 0, 1, tzinfo=datetime.timezone.utc).timestamp()), 3600),
            ("AAA0BBB,J60/0,J300/0", int(datetime.datetime(2028, 2, 29, 23, 59, 59, tzinfo=datetime.timezone.utc).timestamp()), 0),
            # A DST name with no rule: the US one.
            ("EST5EDT", int(datetime.datetime(2026, 7, 1, tzinfo=datetime.timezone.utc).timestamp()), -14400),
        ]
        out = subprocess.run([self.exe], input="".join(f"-1 {t} {p}\n" for p, t, _ in cases),
                             capture_output=True, text=True).stdout.split("\n")
        for (p, t, want), line in zip(cases, out):
            rc, off = line.split()
            self.assertEqual((rc, int(off)), ("0", want), p)
        bad = ["", "U0", "UTC", "UTC+", "<+05", "UTC0X", "EST5EDT,M3.2.0", "EST5EDT,M13.1.0,M11.1.0",
               "EST5EDT,M3.6.0,M11.1.0", "EST5EDT,M3.2.7,M11.1.0", "EST5EDT,M3.2.0/x,M11.1.0", "EST999"]
        out = subprocess.run([self.exe], input="".join(f"-1 0 {p or 'X'}\n" for p in bad),
                             capture_output=True, text=True).stdout.split("\n")
        for p, line in zip(bad, out):
            self.assertEqual(line, "-1 0", p)


# The shared build environment (PaperPlane's glibc SDK, set retroarch; scripts/trixie_env.sh): glibc 2.41, the roots'
# own. Its name comes from PaperPlane's tools/sdk.py; without that checkout there is none and the tests skip.
def _trixie_image():
    base = os.environ.get("PAPERPLANE_BASE") or os.path.join(os.path.dirname(ROOT), "paperplane")
    r = subprocess.run([sys.executable, "-I", os.path.join(base, "tools", "sdk.py"), "tag", "glibc", "retroarch"],
                       capture_output=True, text=True)
    return r.stdout.strip() if r.returncode == 0 else "no-paperplane-checkout"


GLIBC_IMAGE = _trixie_image()


def glibc_ok():
    if not shutil.which("docker"):
        return False
    return subprocess.run(["docker", "image", "inspect", GLIBC_IMAGE], capture_output=True).returncode == 0


@unittest.skipUnless(shutil.which("cc") and tz_available() and glibc_ok(), f"needs a C compiler, tzdata, Docker and {GLIBC_IMAGE}")
class Glibc(Checker):
    """RetroArch gets the rule as TZ and reads it with glibc (2.41 on the image;
    this is the same Debian trixie glibc, the shared build environment's): it must give the same
    offsets as src/core/tz.c."""

    def test_glibc_reads_every_rule_the_same(self):
        # Monthly from 2026-11 to 2028-12, and a second either side of each change in 2027.
        times = [int(datetime.datetime(2026 + (m + 10) // 12, (m + 10) % 12 + 1, 15, 12, tzinfo=datetime.timezone.utc)
                     .timestamp()) for m in range(26)]
        lines, queries = [], []
        for i, (zid, posix, label) in enumerate(self.zones):
            zi = zoneinfo.ZoneInfo(zid)
            ts = list(times)
            prev = None
            for t in range(int(datetime.datetime(2027, 1, 1, tzinfo=datetime.timezone.utc).timestamp()),
                           int(datetime.datetime(2028, 1, 1, tzinfo=datetime.timezone.utc).timestamp()), 3600):
                off = datetime.datetime.fromtimestamp(t, zi).utcoffset()
                if prev is not None and off != prev:
                    ts += [t - 3600, t]
                prev = off
            for t in ts:
                queries.append((i, t))
        ours = self.ask(queries)
        script = "".join(f"TZ='{self.rule_at(z, t)}' date -d @{t} +%z\n" for z, t in queries)
        p = subprocess.run(["docker", "run", "--rm", "-i", "--pull=never", "--network", "none", "--platform",
                            "linux/arm64", GLIBC_IMAGE, "sh"], input=script, capture_output=True, text=True,
                           timeout=600)
        got = p.stdout.split()
        self.assertEqual(len(got), len(queries), p.stderr[-500:])
        bad = []
        for (z, t), mine, g in zip(queries, ours, got):
            sign = -1 if g[0] == "-" else 1
            secs = sign * (int(g[1:3]) * 3600 + int(g[3:5]) * 60)
            if secs != mine:
                bad.append((self.zones[z][0], t, mine, secs))
        self.assertEqual(bad[:5], [])


if __name__ == "__main__":
    unittest.main()
