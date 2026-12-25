#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Host tests of pp-raproxy (src/raproxy/pp_raproxy.c) against a stand-in RetroAchievements (tests/raproxy/fake_ra.py:
HTTPS with a test CA, the host's curl). Never the real server. out/host/pp-raproxy-host: make raproxy-host.

Run with: python3 -I tests/test_raproxy.py"""
import hashlib
import http.client
import json
import os
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import urllib.parse

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
BIN = os.path.join(ROOT, "out", "host", "pp-raproxy-host")
FAKE = os.path.join(HERE, "raproxy", "fake_ra.py")
HANG_GUARD = 60  # s: far past any run here
USER, PASSWORD, TOKEN = "Tester", "s3cret \"pw\"&x", "tokTOKtok"
AGENT = "RetroArch/1.22.2 (Linux 7.2) gpsp_libretro/v0.91"
HASH, DISC2, NEW = "0123456789abcdef0123456789abcdef", "aa23456789abcdef0123456789abcdef", "bb23456789abcdef0123456789abcdef"
GAME = 515
T0 = 1797000000  # past the program's clock floor


def ach(i, flags=3):
    return {"ID": i, "Title": f"A [{i}] \"q\", {{x}}", "Flags": flags, "BadgeURL": f"@/Badge/{i}.png",
            "BadgeLockedURL": f"@/Badge/{i}_lock.png"}


class Server:
    def __init__(self):
        self.dir = tempfile.mkdtemp(prefix="pp-fake-ra-")
        self.proc = subprocess.Popen([sys.executable, "-I", FAKE, self.dir], stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        port, deadline = os.path.join(self.dir, "port"), time.monotonic() + HANG_GUARD
        while not os.path.exists(port):
            if self.proc.poll() is not None or time.monotonic() > deadline:
                raise RuntimeError("fake server did not start: " + self.proc.stderr.read().decode(errors="replace"))
            time.sleep(0.02)
        with open(port) as fh:
            self.url = f"https://127.0.0.1:{int(fh.read())}"
        self.test = 0  # in the address the program is given, so that no request reaches another test's world

    def world(self, **w):
        sets = {"Success": True, "GameId": GAME, "Title": "Game", "ConsoleId": 5, "ImageIconUrl": "@/Images/01.png",
                "Sets": [{"AchievementSetId": 1, "GameId": GAME, "Type": "core", "ImageIconUrl": "@/Images/01.png",
                          "Achievements": [ach(11), ach(12, flags=5), ach(13), ach(101000001)], "Leaderboards": []}]}
        base = {"test": self.test, "users": {USER: {"password": PASSWORD, "token": TOKEN}}, "sets": {HASH: sets}, "unlocks": {str(GAME): [11]},
                "hardcore": {str(GAME): []}, "media": self.url}
        base.update(w)
        # as PHP writes it: every '/' escaped
        text = json.dumps(base).replace("@/", self.url.replace("/", "\\/") + "\\/")
        with open(os.path.join(self.dir, "world.json.tmp"), "w") as fh:
            fh.write(text)
        os.replace(os.path.join(self.dir, "world.json.tmp"), os.path.join(self.dir, "world.json"))
        open(os.path.join(self.dir, "requests.jsonl"), "w").close()

    def requests(self, action=None):
        with open(os.path.join(self.dir, "requests.jsonl")) as fh:
            all_ = [json.loads(line) for line in fh if line.endswith("\n")]
        return [r for r in all_ if action is None or r["form"].get("r") == action]

    def stop(self):
        self.proc.kill()
        self.proc.wait()
        self.proc.stderr.close()
        shutil.rmtree(self.dir, ignore_errors=True)


SERVER = None


def setUpModule():
    global SERVER
    SERVER = Server()


def tearDownModule():
    SERVER.stop()


class Base(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="pp-raproxy-test-")
        self.games, self.run_dir, self.wifi = (os.path.join(self.tmp, d) for d in ("games", "run", "ppwifi"))
        for d in (self.games, self.run_dir, self.wifi):
            os.makedirs(d)
        self.achievements = os.path.join(self.games, "PaperPlane", "achievements")
        self.account = os.path.join(self.games, "PaperPlane", "accounts", "retroachievements.txt")
        self.server = SERVER
        self.server.test += 1
        self.server.world()
        self.net(True)
        self.proc = None

    def tearDown(self):
        if self.proc:
            self.proc.kill()
            self.proc.communicate()
        shutil.rmtree(self.tmp, ignore_errors=True)

    def net(self, up):
        lease = os.path.join(self.wifi, "lease")
        if up:
            open(lease, "w").close()
        elif os.path.exists(lease):
            os.unlink(lease)

    def env(self, now=T0, **extra):
        e = {"PATH": "/usr/bin:/bin", "PAPERPLANE_GAMES": self.games, "PP_RAPROXY_RUN": self.run_dir, "PP_PPWIFI_RUN": self.wifi,
             "PP_CURL": shutil.which("curl") or "/usr/bin/curl", "PP_RAP_API": f"{self.server.url}/test{self.server.test}", "PP_RAP_MEDIA": self.server.url,
             "PP_RAP_CACERT": os.path.join(self.server.dir, "ca.pem"), "PP_RAPROXY_TEST_SCALE": "1000",
             "PP_RAPROXY_TEST_NOW": str(now), "PP_PAPERPLANE_RELEASE": os.path.join(self.tmp, "release"),
             "ASAN_OPTIONS": "detect_leaks=0"}
        e.update(extra)
        return e

    def sign_in(self, user=USER, token=TOKEN):
        os.makedirs(os.path.dirname(self.account), exist_ok=True)
        with open(self.account, "w") as fh:
            fh.write(f"user={user}\ntoken={token}\n")

    def login(self, user, password, **env):
        r = subprocess.run([BIN, "login"], input=f"{user}\n{password}\n".encode(), env=self.env(**env), capture_output=True, timeout=HANG_GUARD)
        self.assertEqual(r.stderr, b"")
        with open(os.path.join(self.run_dir, "login")) as fh:
            return dict(line.rstrip("\n").split("=", 1) for line in fh)

    def flush(self, now=T0, **env):
        r = subprocess.run([BIN, "flush"], env=self.env(now, **env), capture_output=True, timeout=HANG_GUARD)
        self.assertEqual(r.stderr, b"")
        return r.returncode

    def serve(self, mode="offline", now=T0, **env):
        self.stop()
        s = socket.socket()
        s.bind(("127.0.0.1", 0))
        s.listen(16)
        self.port = s.getsockname()[1]
        self.proc = subprocess.Popen([BIN, "serve", mode, str(s.fileno())], env=self.env(now, **env), pass_fds=(s.fileno(),),
                                     stderr=subprocess.PIPE)
        s.close()

    def stop(self):
        """The game's end: SIGTERM. What the program said on its standard error (the sanitizers' reports) fails the test."""
        if not self.proc:
            return
        self.proc.send_signal(signal.SIGTERM)
        err = self.proc.communicate(timeout=HANG_GUARD)[1]
        rc, self.proc = self.proc.returncode, None
        self.assertEqual((rc, err), (0, b""))

    def http(self, method, path, body=None, agent=AGENT):
        c = http.client.HTTPConnection("127.0.0.1", self.port, timeout=HANG_GUARD)
        try:
            c.request(method, path, body, {"User-Agent": agent, "Content-Type": "application/x-www-form-urlencoded"})
            r = c.getresponse()
            return r.status, r.read()
        finally:
            c.close()

    def ask(self, **form):
        """One request as rcheevos makes it: (status, reply)."""
        form = {"u": USER, "t": TOKEN, **{k: str(v) for k, v in form.items()}}
        status, body = self.http("POST", "/dorequest.php", urllib.parse.urlencode({"r": form.pop("r"), **form}))
        return status, json.loads(body)

    def award(self, i, h=0):
        v = hashlib.md5(f"{i}{USER}{h}".encode()).hexdigest()
        return self.ask(r="awardachievement", a=i, h=h, m=HASH, v=v)

    def session(self, **kw):
        status, r = self.ask(r="startsession", g=GAME, h=0, m=HASH, l="12.1", **kw)
        self.assertEqual(status, 200)
        return sorted(u["ID"] for u in r["Unlocks"])

    def queue(self):
        d = os.path.join(self.achievements, "queue", USER.lower())
        return sorted(os.listdir(d)) if os.path.isdir(d) else []

    def wait(self, what):
        deadline = time.monotonic() + HANG_GUARD
        while not what():
            self.assertLess(time.monotonic(), deadline, "never happened")
            time.sleep(0.005)

    def texts(self):
        """Every file on GAMES and in the run folder, as one text."""
        out = ""
        for top in (self.games, self.run_dir):
            for d, _, names in os.walk(top):
                for n in names:
                    with open(os.path.join(d, n), errors="replace") as fh:
                        out += fh.read()
        return out


class TestLogin(Base):
    def test_right_password_keeps_the_token_never_the_password(self):
        self.assertEqual(self.login("tester", PASSWORD), {"result": "ok"})
        with open(self.account) as fh:
            self.assertEqual(fh.read(), f"user={USER}\ntoken={TOKEN}\n")
        (q,) = self.server.requests()
        self.assertEqual((q["method"], q["form"]), ("POST", {"r": "login2", "u": "tester", "p": PASSWORD}))
        self.assertIn(" RAOfflineProxy/PaperPlane/", q["agent"])
        self.assertNotIn("s3cret", self.texts())

    def test_wrong_password(self):
        self.assertEqual(self.login(USER, "nope")["result"], "wrong")
        self.assertFalse(os.path.exists(self.account))

    def test_unknown_user(self):
        self.assertEqual(self.login("nobody", PASSWORD)["result"], "wrong")

    def test_no_wifi_asks_nothing(self):
        self.net(False)
        self.assertEqual(self.login(USER, PASSWORD)["result"], "noconn")
        self.assertEqual(self.server.requests(), [])

    def test_no_server(self):
        self.assertEqual(self.login(USER, PASSWORD, PP_RAP_API="https://127.0.0.1:1")["result"], "noconn")

    def test_a_certificate_from_another_ca_is_refused(self):
        self.assertEqual(self.login(USER, PASSWORD, PP_RAP_CACERT=os.path.join(self.server.dir, "other-ca.pem"))["result"], "noconn")
        self.assertEqual(self.server.requests(), [])

    def test_clock_not_set(self):
        self.assertEqual(self.login(USER, PASSWORD, now=1000000)["result"], "clock")

    def test_stopped_while_it_asks_it_leaves_nothing(self):
        """SIGTERM (the menu's B) ends it at once, while the server has not answered: no account, no partial file."""
        self.server.world(hold="go")
        p = subprocess.Popen([BIN, "login"], env=self.env(), stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        p.stdin.write(f"{USER}\n{PASSWORD}\n".encode())
        p.stdin.close()
        self.wait(self.server.requests)
        p.terminate()
        self.assertEqual(p.wait(HANG_GUARD), -15)
        folder = os.path.dirname(self.account)
        self.assertEqual(os.listdir(folder) if os.path.isdir(folder) else [], [])

    def test_server_down_and_busy(self):
        self.server.world(forced={"login2": [{"status": 503, "body": "<html>"}, {"status": 429, "body": "{}"}]})
        self.assertEqual(self.login(USER, PASSWORD)["result"], "down")
        self.assertEqual(self.login(USER, PASSWORD)["result"], "busy")
        self.assertFalse(os.path.exists(self.account))


class TestOffline(Base):
    def setUp(self):
        super().setUp()
        self.sign_in()

    def play_online(self):
        """A game opened once with internet."""
        self.serve()
        self.ask(r="login2")
        self.ask(r="achievementsets", m=HASH)
        self.assertEqual(self.session(), [11])

    def test_a_set_comes_through_filtered_with_its_pictures_here(self):
        self.serve()
        status, r = self.ask(r="achievementsets", m=HASH)
        self.assertEqual(status, 200)
        kept = r["Sets"][0]["Achievements"]
        self.assertEqual([a["ID"] for a in kept], [11, 13])  # not the unofficial one, not the warning
        self.assertEqual(kept[0]["Title"], "A [11] \"q\", {x}")
        self.assertEqual(kept[0]["BadgeURL"], f"http://127.0.0.1:{self.port}/Badge/11.png")
        self.assertEqual(r["ImageIconUrl"], f"http://127.0.0.1:{self.port}/Images/01.png")
        (q,) = self.server.requests("achievementsets")
        self.assertTrue(q["agent"].startswith(AGENT + " RAOfflineProxy/PaperPlane/"), q["agent"])

    def test_a_game_opened_once_plays_offline(self):
        self.play_online()
        n = 3 + 5  # its calls, and the set's pictures, which come by themselves
        self.wait(lambda: len(self.server.requests()) == n)
        self.net(False)
        self.serve()
        status, r = self.ask(r="login2")
        self.assertEqual((status, r["Success"], r["User"], r["Token"], r["Score"]), (200, True, USER, TOKEN, 120))
        status, r = self.ask(r="achievementsets", m=HASH)
        self.assertEqual((status, r["GameId"], len(r["Sets"][0]["Achievements"])), (200, GAME, 2))
        self.assertEqual(self.session(), [11])
        self.assertEqual(self.ask(r="ping", g=GAME)[1], {"Success": True})
        self.assertEqual(len(self.server.requests()), n)
        self.assertNotIn(TOKEN, self.texts().replace(f"token={TOKEN}", ""))  # the account's file only

    def test_a_game_never_opened_says_so(self):
        self.net(False)
        self.serve()
        status, r = self.ask(r="achievementsets", m=NEW)
        self.assertEqual((status, r["Success"], r["Code"]), (503, False, "not_cached"))

    def test_a_game_without_achievements_is_unknown_offline_too(self):
        self.serve()
        self.assertEqual(self.ask(r="achievementsets", m=NEW)[0], 404)
        self.net(False)
        status, r = self.ask(r="achievementsets", m=NEW)
        self.assertEqual((status, r["Code"]), (404, "not_found"))

    def test_brackets_in_a_query_reach_the_server_as_they_came(self):
        self.serve()
        self.http("GET", "/dorequest.php?r=gameslist&q={a,b}[1]")
        self.assertEqual([q["form"] for q in self.server.requests()], [{"r": "gameslist", "q": "{a,b}[1]"}])

    def test_another_disc_finds_the_games_set(self):
        self.play_online()
        with open(os.path.join(self.server.dir, "world.json")) as fh:
            sets = json.load(fh)["sets"]
        self.server.world(sets={HASH: sets[HASH], DISC2: sets[HASH]})
        self.assertEqual(self.ask(r="gameid", m=DISC2)[1]["GameID"], GAME)
        self.net(False)
        self.assertEqual(self.ask(r="achievementsets", m=DISC2)[1]["GameId"], GAME)

    def test_offline_unlock_is_queued_shown_and_sent_with_its_time(self):
        self.play_online()
        self.net(False)
        self.serve()
        self.session()
        status, r = self.award(13)
        self.assertEqual((status, r["Success"], r["AchievementID"], r["Error"], r["Score"], r["SoftcoreScore"]),
                         (200, True, 13, "queued_offline", 120, 45))
        self.award(13)  # the same again: once in the queue
        self.assertEqual(self.queue(), ["0000000001.txt"])
        self.assertNotIn(TOKEN, self.texts().replace(f"token={TOKEN}", ""))
        self.assertEqual(self.session(), [11, 13])
        self.stop()
        self.serve()  # and in a later game
        self.assertEqual(self.session(), [11, 13])
        self.stop()
        self.net(True)
        self.assertEqual(self.flush(now=T0 + 3600), 0)
        (q,) = self.server.requests("awardachievement")
        f = q["form"]
        self.assertEqual((f["a"], f["u"], f["t"], f["h"], f["m"], f["o"]), ("13", USER, TOKEN, "0", HASH, "3600"))
        self.assertEqual(f["v"], hashlib.md5(f"13{USER}0133600".encode()).hexdigest())
        self.assertEqual(f["ra_chain_prev_hash"], "genesis")
        self.assertEqual((len(f["ra_chain_payload_hash"]), len(f["ra_chain_sig"]), len(f["ra_chain_pubkey"])), (64, 44, 88))
        self.assertTrue(q["agent"].startswith(AGENT + " RAOfflineProxy/PaperPlane/"))
        self.assertFalse(os.path.exists(os.path.join(self.achievements, "queue")))
        self.net(False)
        self.serve()
        self.assertEqual(self.session(), [11, 13])  # sent: still unlocked offline

    def test_a_late_unlock_is_sent_two_weeks_late_at_most(self):
        self.net(False)
        self.serve()
        self.award(13)
        self.stop()
        self.net(True)
        self.assertEqual(self.flush(now=T0 + 90 * 86400), 0)
        self.assertEqual(self.server.requests("awardachievement")[0]["form"]["o"], str(14 * 86400))

    def test_an_unlock_with_no_clock_set_goes_without_a_time(self):
        self.net(False)
        self.serve(now=5000)
        self.award(13)
        self.stop()
        self.net(True)
        self.assertEqual(self.flush(), 0)
        (q,) = self.server.requests("awardachievement")
        self.assertNotIn("o", q["form"])
        self.assertEqual(q["form"]["v"], hashlib.md5(f"13{USER}0".encode()).hexdigest())

    def test_the_queue_goes_in_order_each_linked_to_the_one_before(self):
        self.net(False)
        self.serve()
        for i in (13, 14, 15):
            self.award(i)
        self.stop()
        self.net(True)
        self.assertEqual(self.flush(), 0)
        f = [q["form"] for q in self.server.requests("awardachievement")]
        self.assertEqual([x["a"] for x in f], ["13", "14", "15"])
        self.assertEqual([x["ra_chain_prev_hash"] for x in f], ["genesis"] + [x["ra_chain_payload_hash"] for x in f[:2]])

    def test_wifi_back_in_the_game_sends_the_queue(self):
        self.net(False)
        self.serve()
        self.award(13)
        self.net(True)
        self.wait(lambda: self.server.requests("awardachievement") and not self.queue())

    def test_the_server_failing_mid_game_queues_the_unlock(self):
        self.play_online()
        self.server.world(forced={"awardachievement": [{"status": 503, "body": "down"}]})
        self.assertEqual(self.award(13)[1]["Error"], "queued_offline")
        self.wait(lambda: len(self.server.requests("awardachievement")) == 2 and not self.queue())

    def test_an_unlock_online_goes_straight_on(self):
        self.play_online()
        status, r = self.award(13)
        self.assertEqual((status, r["Score"]), (200, 125))
        self.assertEqual(self.queue(), [])
        self.net(False)
        self.assertEqual(self.session(), [11, 13])

    def test_the_games_end_in_the_middle_of_an_unlock_keeps_it(self):
        self.play_online()
        self.server.world(hold="go")
        body = urllib.parse.urlencode({"r": "awardachievement", "u": USER, "t": TOKEN, "a": 13, "h": 0, "m": HASH, "v": "x"})
        c = http.client.HTTPConnection("127.0.0.1", self.port, timeout=HANG_GUARD)
        c.request("POST", "/dorequest.php", body, {"User-Agent": AGENT})
        self.wait(lambda: self.server.requests("awardachievement"))
        self.stop()
        c.close()
        self.assertEqual(self.queue(), ["0000000001.txt"])

    def test_already_has_it_counts_as_sent(self):
        self.net(False)
        self.serve()
        self.award(13)
        self.stop()
        self.net(True)
        self.server.world(forced={"awardachievement": [{"status": 200, "body": json.dumps(
            {"Success": False, "Error": "User already has this achievement awarded."})}]})
        self.assertEqual(self.flush(), 0)
        self.assertEqual(self.queue(), [])

    def test_a_refused_login_keeps_the_queue_and_stops(self):
        self.net(False)
        self.serve()
        self.award(13)
        self.award(14)
        self.stop()
        self.net(True)
        self.sign_in(token="old")
        self.assertEqual(self.flush(), 2)
        self.assertEqual(len(self.server.requests("awardachievement")), 1)
        self.sign_in()  # signed in again
        self.assertEqual(self.flush(), 0)
        self.assertEqual(self.queue(), [])

    def queued(self, *ids):
        """ids earned offline, then internet back."""
        self.net(False)
        self.serve()
        for i in ids:
            self.assertEqual(self.award(i)[1]["Error"], "queued_offline")
        self.stop()
        self.net(True)

    def aside(self):
        return sorted(n for n in os.listdir(self.achievements) if n.endswith(".txt"))

    def test_an_unlock_the_server_always_refuses_is_set_aside_after_five_tries(self):
        no = {"status": 422, "body": json.dumps({"Success": False, "Error": "Unknown achievement"})}
        for i, kept in ((13, ["refused-0000000001.txt"]), (14, ["refused-0000000001-2.txt", "refused-0000000001.txt"])):
            self.queued(i)
            self.server.world(forced={"awardachievement": [no] * 5})
            self.assertEqual([self.flush() for _ in range(5)], [1, 1, 1, 1, 0])
            self.assertFalse(os.path.exists(os.path.join(self.achievements, "queue")))
            self.assertEqual(self.aside(), kept)  # the numbers start again: the earlier one is not written over
        for name, i in (("refused-0000000001.txt", 13), ("refused-0000000001-2.txt", 14)):
            with open(os.path.join(self.achievements, name)) as fh:
                self.assertIn(f"\nid={i}\n", "\n" + fh.read())

    def test_a_page_in_place_of_the_servers_json_refuses_nothing(self):
        """A maintenance page, whatever its status: the queue stays, uncounted, and the rest waits for the next try."""
        self.queued(13, 14)
        for status in (200, 401, 403, 404):
            self.server.world(forced={"awardachievement": [{"status": status, "body": "<html>Back soon"}] * 6})
            self.assertEqual([self.flush() for _ in range(6)], [1] * 6, status)
            self.assertEqual(len(self.server.requests("awardachievement")), 6)
        self.assertEqual(self.queue(), ["0000000001.txt", "0000000002.txt"])
        self.assertEqual(self.aside(), [])
        self.server.world()
        self.assertEqual(self.flush(), 0)

    def test_a_page_in_place_of_the_servers_json_queues_a_games_unlock(self):
        self.play_online()
        self.server.world(forced={"awardachievement": [{"status": 200, "body": "<html>Back soon"}]})
        self.assertEqual(self.award(13)[1]["Error"], "queued_offline")

    def test_a_403_is_about_one_unlock_not_the_login(self):
        """A blocked emulator version, say: the unlocks behind it still go."""
        self.queued(13, 14)
        self.server.world(forced={"awardachievement": [{"status": 403, "body": json.dumps(
            {"Success": False, "Status": 403, "Code": "unsupported_client", "Error": "This client is not supported."})}]})
        self.assertEqual(self.flush(), 1)
        self.assertEqual([q["form"]["a"] for q in self.server.requests("awardachievement")], ["13", "14"])
        self.assertEqual(self.queue(), ["0000000001.txt"])

    def test_an_expired_token_stops_the_queue_whatever_the_status(self):
        self.queued(13, 14)
        self.server.world(forced={"awardachievement": [{"status": 403, "body": json.dumps({"Success": False, "Code": "expired_token"})}]})
        self.assertEqual(self.flush(), 2)
        self.assertEqual(self.queue(), ["0000000001.txt", "0000000002.txt"])

    def test_two_programs_and_their_threads_share_the_queue(self):
        """One game's pp-raproxy still ending beside the next one's, each with several requests at once: every unlock said
        to be queued is there, under its own number."""
        self.net(False)
        self.serve()
        first, port = self.proc, self.port
        self.proc = None  # serve() would end it
        try:
            self.serve()
            answers, threads = [], []

            def play(at, ids):
                for i in ids:
                    for form in ({"r": "awardachievement", "a": i, "h": 0}, {"r": "startsession", "g": GAME, "h": 0}):
                        c = http.client.HTTPConnection("127.0.0.1", at, timeout=HANG_GUARD)
                        c.request("POST", "/dorequest.php", urllib.parse.urlencode({"u": USER, "t": TOKEN, **form}), {"User-Agent": AGENT})
                        answers.append(c.getresponse().status)
                        c.close()

            for k, at in enumerate((port, self.port) * 2):
                threads.append(threading.Thread(target=play, args=(at, range(100 * (k + 1), 100 * (k + 1) + 10))))
                threads[-1].start()
            for t in threads:
                t.join()
            self.assertEqual(answers, [200] * 80)
            self.assertEqual(self.queue(), [f"{i:010d}.txt" for i in range(1, 41)])
            self.assertEqual(self.session(), [100 * k + i for k in (1, 2, 3, 4) for i in range(10)])
        finally:
            first.send_signal(signal.SIGTERM)
            err = first.communicate(timeout=HANG_GUARD)[1]
        self.assertEqual((first.returncode, err), (0, b""))

    def test_another_accounts_unlocks_wait_for_it(self):
        self.net(False)
        self.serve()
        self.award(13)
        self.stop()
        self.net(True)
        self.sign_in("Other", "x")
        self.assertEqual(self.flush(), 0)
        self.assertEqual(self.server.requests(), [])
        self.assertEqual(self.queue(), ["0000000001.txt"])

    def test_a_changed_entry_is_never_sent(self):
        self.net(False)
        self.serve()
        self.award(13)
        self.award(14)
        self.stop()
        path = os.path.join(self.achievements, "queue", USER.lower(), "0000000001.txt")
        with open(path) as fh:
            text = fh.read()
        with open(path, "w") as fh:
            fh.write(text.replace("id=13", "id=99").replace("a=13", "a=99"))
        self.net(True)
        self.assertEqual(self.flush(), 0)
        self.assertEqual([q["form"]["a"] for q in self.server.requests("awardachievement")], ["14"])

    def test_hardcore_unlocks_are_refused(self):
        self.play_online()
        status, r = self.award(13, h=1)
        self.assertEqual((status, r["Code"]), (403, "hardcore_not_supported"))
        self.assertEqual(self.server.requests("awardachievement"), [])
        self.assertEqual(self.queue(), [])

    def test_a_refused_token_comes_through(self):
        self.serve()
        status, r = self.ask(r="login2", t="old")
        self.assertEqual((status, r["Code"]), (401, "invalid_credentials"))

    def test_pictures_come_over_one_connection_and_stay(self):
        self.serve()
        self.ask(r="achievementsets", m=HASH)
        status, body = self.http("GET", "/Badge/11.png")
        self.assertEqual((status, body[:4]), (200, b"\x89PNG"))
        names = [f"/Badge/{i}{x}.png" for i in (11, 13) for x in ("", "_lock")] + ["/Images/01.png"]
        self.wait(lambda: sorted(q["path"] for q in self.server.requests() if q["path"] != "/dorequest.php") == sorted(names))
        self.wait(lambda: sum(len(f) for _, _, f in os.walk(os.path.join(self.achievements, "images"))) == len(names))
        self.assertLessEqual(len({q["conn"] for q in self.server.requests() if q["path"] != "/dorequest.php"}), 2)
        self.net(False)
        self.assertEqual(self.http("GET", "/Badge/13_lock.png")[1], body)
        self.assertEqual(self.http("GET", "/Badge/99.png"), (204, b""))

    def test_a_picture_cut_short_is_fetched_again(self):
        self.serve()
        self.http("GET", "/Badge/11.png")
        path = os.path.join(self.achievements, "images", "Badge", "11_", "11.png")
        with open(path, "r+b") as fh:
            fh.truncate(40)
        self.net(False)
        self.assertEqual(self.http("GET", "/Badge/11.png")[0], 204)
        self.net(True)
        self.assertEqual(self.http("GET", "/Badge/11.png")[0], 200)

    def test_only_its_own_paths(self):
        self.serve()
        for path in ("/", "/Badge/../secret", "/Badge/", "/etc/passwd", "/Badge/a%2fb"):
            self.assertEqual(self.http("GET", path)[0], 404, path)
        self.assertEqual(self.http("PUT", "/dorequest.php")[0], 405)
        self.assertEqual(self.server.requests(), [])

    def test_a_garbled_reply_is_not_kept(self):
        self.serve()
        self.server.world(forced={"achievementsets": [{"status": 200, "body": "{\"Success\":true,\"GameId\":515,"}]})
        self.http("POST", "/dorequest.php", f"r=achievementsets&u={USER}&t={TOKEN}&m={HASH}")
        self.net(False)
        self.assertEqual(self.ask(r="achievementsets", m=HASH)[0], 503)


class TestPass(Base):
    """Standalone PPSSPP without Offline achievements, hardcore too."""

    def test_everything_goes_on_and_comes_back_as_it_was(self):
        self.sign_in()
        self.serve("pass")
        body = f"r=awardachievement&u={USER}&t={TOKEN}&a=13&h=1&m={HASH}&v=abc"
        status, r = self.http("POST", "/dorequest.php", body)
        self.assertEqual((status, json.loads(r)["Score"]), (200, 125))
        (q,) = self.server.requests()
        self.assertEqual(q["agent"], AGENT)
        self.assertEqual(q["form"], dict(urllib.parse.parse_qsl(body)))
        self.assertEqual(len(self.ask(r="achievementsets", m=HASH)[1]["Sets"][0]["Achievements"]), 4)
        self.assertFalse(os.path.exists(self.achievements))

    def test_no_wifi_is_an_error_the_emulator_tries_again(self):
        self.net(False)
        self.serve("pass")
        self.assertEqual(self.award(13, h=1)[0], 503)
        self.assertFalse(os.path.exists(self.achievements))


if __name__ == "__main__":
    unittest.main(verbosity=1)
