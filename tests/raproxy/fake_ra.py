#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""A stand-in RetroAchievements for pp-raproxy's host tests (tests/test_raproxy.py). Standard library only.

HTTPS on 127.0.0.1 with a certificate from a test CA (tests/scrape/fake_screenscraper.py make_ca). It answers
/dorequest.php and pictures from a world the test writes as JSON (world.json in the server's folder, read again at every
request):

  {"users": {"Name": {"password": "...", "token": "..."}},
   "sets": {"<hash>": {...an achievementsets reply...}},
   "unlocks": {"<game>": [ids]}, "hardcore": {"<game>": [ids]},
   "forced": {"<action>": [{"status": 503, "body": "..."}]}, "hold": null}

"forced" answers are taken first, one a request, for their action ("*" any). "hold" names a file in the server's folder:
every answer waits until the test makes it. Each request goes to requests.jsonl ({"method", "path", "form", "agent",
"conn"}: conn numbers the connections) before it is answered.

  python3 -I fake_ra.py FOLDER     serves until killed; writes FOLDER/port when it listens
"""
import http.server
import itertools
import json
import os
import re
import socketserver
import ssl
import sys
import threading
import time
import urllib.parse

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "scrape"))
from fake_screenscraper import make_ca  # noqa: E402

LOCK = threading.Lock()
CONNS = itertools.count(1)
HOLD_HANG_GUARD = 60  # s: far past any test's hold
PNG = b"\x89PNG\r\n\x1a\n" + b"\x00" * 40 + b"\x00\x00\x00\x00IEND\xae\x42\x60\x82"


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def setup(self):
        super().setup()
        self.conn = next(CONNS)

    def log_message(self, *a):
        pass

    def do_GET(self):
        self.answer("")

    def do_POST(self):
        self.answer(self.rfile.read(int(self.headers.get("Content-Length", 0))).decode())

    def reply(self, status, body, ctype="application/json"):
        data = body if isinstance(body, bytes) else (body if isinstance(body, str) else json.dumps(body)).encode()
        self.send_response(status)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def answer(self, body):
        folder = self.server.folder
        url = urllib.parse.urlsplit(self.path)
        test, path = re.fullmatch(r"(?:/test(\d+))?(/.*)", url.path).groups()
        url = url._replace(path=path)
        form = {k: v[-1] for k, v in urllib.parse.parse_qs(url.query + "&" + body, keep_blank_values=True).items()}
        action = form.get("r", "")
        with LOCK:
            with open(os.path.join(folder, "world.json")) as fh:
                w = json.load(fh)
            if test and int(test) != w["test"]:  # a request of the test before, still on its way when it ended
                return self.reply(503, "")
            with open(os.path.join(folder, "requests.jsonl"), "a") as fh:
                fh.write(json.dumps({"method": self.command, "path": url.path, "form": form, "conn": self.conn,
                                     "agent": self.headers.get("User-Agent", "")}) + "\n")
            forced = None
            for key in (action, "*"):
                if w.get("forced", {}).get(key):
                    forced = w["forced"][key].pop(0)
                    with open(os.path.join(folder, "world.json.new"), "w") as fh:
                        json.dump(w, fh)
                    os.replace(os.path.join(folder, "world.json.new"), os.path.join(folder, "world.json"))
                    break
        if w.get("hold"):
            deadline = time.monotonic() + HOLD_HANG_GUARD
            while not os.path.exists(os.path.join(folder, w["hold"])) and time.monotonic() < deadline:
                time.sleep(0.005)
        if forced:
            return self.reply(forced["status"], forced.get("body", ""))
        if url.path != "/dorequest.php":
            return self.reply(200, PNG, "image/png") if "missing" not in url.path else self.reply(404, "")
        self.act(w, action, form)

    def act(self, w, action, form):
        name = next((u for u in w["users"] if u.lower() == form.get("u", "").lower()), None)
        user = w["users"].get(name)
        by_password = action == "login2" and "p" in form
        if not user or (form["p"] != user["password"] if by_password else form.get("t") != user["token"]):
            return self.reply(401, {"Success": False, "Status": 401, "Code": "invalid_credentials",
                                    "Error": "Invalid user/%s combination." % ("password" if by_password else "token")})
        game = form.get("g", "")
        if action == "login2":
            return self.reply(200, {"Success": True, "User": name, "AvatarUrl": w["media"] + "/UserPic/%s.png" % name,
                                    "Token": user["token"], "Score": 120, "SoftcoreScore": 45, "Messages": 0, "Permissions": 1,
                                    "AccountType": "Registered"})
        if action == "achievementsets":
            found = w["sets"].get(form.get("m", ""))
            if not found:
                return self.reply(404, {"Success": False, "Status": 404, "Code": "not_found", "Error": "Unknown game"})
            return self.reply(200, found)
        if action == "startsession":
            entry = lambda ids: [{"ID": i, "When": 1700000000} for i in ids]  # noqa: E731
            return self.reply(200, {"Success": True, "Unlocks": entry(w["unlocks"].get(game, [])),
                                    "HardcoreUnlocks": entry(w["hardcore"].get(game, [])), "ServerNow": int(time.time())})
        if action == "gameid":
            return self.reply(200, {"Success": True, "GameID": w["sets"].get(form.get("m", ""), {}).get("GameId", 0)})
        if action == "awardachievement":
            return self.reply(200, {"Success": True, "Score": 125, "SoftcoreScore": 50, "AchievementID": int(form["a"]),
                                    "AchievementsRemaining": 1})
        return self.reply(200, {"Success": True, "Echo": action})


class Server(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True


def main(folder):
    make_ca(folder)
    srv = Server(("127.0.0.1", 0), Handler)
    srv.folder = folder
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(os.path.join(folder, "server.pem"), os.path.join(folder, "server.key"))
    srv.socket = ctx.wrap_socket(srv.socket, server_side=True, do_handshake_on_connect=False)
    with open(os.path.join(folder, "port.tmp"), "w") as fh:
        fh.write(str(srv.server_address[1]))
    os.replace(os.path.join(folder, "port.tmp"), os.path.join(folder, "port"))
    srv.serve_forever()


if __name__ == "__main__":
    main(sys.argv[1])
