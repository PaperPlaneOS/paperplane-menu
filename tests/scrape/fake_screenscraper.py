#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""A stand-in ScreenScraper API v2 for pp-scrape's host tests (tests/test_scrape.py). Standard library only.

HTTPS on 127.0.0.1 with a certificate from a test CA made for the run (make_ca: the openssl command line; other-ca.pem
is a second CA that signed nothing). It answers
ssuserInfos.php, jeuInfos.php, jeuRecherche.php, mediaJeu.php and mediaVideoJeu.php from a world the test writes as
JSON (world.json in the server's folder, read again at every request, so a test can change it while a run goes on):

  {"dev": ["devid", "devpassword"], "users": {"name": "password"},
   "quota": {"maxthreads": 1, "maxrequestspermin": 0, "maxrequestsperday": 20000, "requeststoday": 0, ...},
   "games": [{"id": 3, "system": 1, "crc": "ABCD1234", "romnom": "Sonic.md", "size": 524288,
              "noms": {"wor": "Sonic The Hedgehog"}, "synopsis": {"en": "...", "es": "..."}, "note": 16,
              "dates": {"us": "1991-06-23"}, "developer": "Sonic Team", "publisher": "Sega", "players": "1",
              "genre": {"en": "Platform"},
              "media": [["box-2D", "us"], ["ss", "wor"], ["support-texture", "us", {"support": "1"}], ["video-normalized", ""]],
              "media_size": {"video-normalized": 123}, "media_tail": {"box-2D": " as it is"}}],
   "forced": {"jeuInfos.php": [{"status": 429, "retry_after": 1, "body": "..."}], ...},
   "media_forced": {"3": {"drop": true}}, "lookup_forced": {"Sonic.md": {"status": 500}}, "then": null,
   "slow_ms": 0, "media_status": null, "hold": null}

A game is found by systemeid and crc (any case), else by systemeid, romnom and romtaille (when sent), else by gameid; jeuRecherche
lists every game of the system whose name holds the search's first word. "forced" answers are taken first, one per
request, in order, for their endpoint ("*" for any); null answers as usual, {"drop": true} closes the connection
without a word, {"hang": true} never answers, "sleep" waits so many seconds first, "unlink" removes a
file first and "location" redirects. "then" is the answer to every request once the "*" list of "forced" is used up. "media_forced" has the answer to every media request of a game ("3") or to one
kind's ("3/box-2D"), "lookup_forced" to every jeuInfos.php request with a romnom. "media_tail" is put at the end of a
media's address without encoding it; a media's third item, when there, has more fields of its entry. A game's "roms" is
how many ROMs its reply lists, about 400 bytes and 39 tokens each, "hacks" how many hacks, and "rom" the file's own entry. "hold" names a file in the server's folder: every answer waits
until the test makes it, so a run stays under way for as long as the test needs. Each request is appended to
requests.jsonl ({"path", "query", "raw": the query as it came}), and the day's request count goes up as ScreenScraper's does.

  python3 -I fake_screenscraper.py FOLDER     serves until killed; writes FOLDER/port when it listens
"""
import http.server
import json
import os
import socketserver
import ssl
import subprocess
import sys
import threading
import time
import urllib.parse

LOCK = threading.Lock()
HOLD_HANG_GUARD = 60  # s: far past any test's hold


def make_ca(folder):
    """A CA and a server certificate for 127.0.0.1 in folder: ca.pem, server.pem, server.key."""
    cfg = os.path.join(folder, "server.cnf")
    with open(cfg, "w") as fh:
        fh.write("[req]\ndistinguished_name=dn\n[dn]\n[ext]\nsubjectAltName=IP:127.0.0.1,DNS:localhost\n"
                 "basicConstraints=CA:FALSE\nkeyUsage=digitalSignature,keyEncipherment\nextendedKeyUsage=serverAuth\n"
                 "[ca]\nbasicConstraints=critical,CA:TRUE\nkeyUsage=critical,keyCertSign,cRLSign\n"
                 "subjectKeyIdentifier=hash\n")
    run = lambda *a: subprocess.run(a, cwd=folder, check=True, capture_output=True)  # noqa: E731
    run("openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", "ca.key", "-out", "ca.pem", "-days", "2",
        "-subj", "/CN=pp-scrape test CA", "-config", cfg, "-extensions", "ca")
    run("openssl", "req", "-newkey", "rsa:2048", "-nodes", "-keyout", "server.key", "-out", "server.csr", "-subj",
        "/CN=127.0.0.1", "-config", cfg)
    run("openssl", "x509", "-req", "-in", "server.csr", "-CA", "ca.pem", "-CAkey", "ca.key", "-CAcreateserial", "-out",
        "server.pem", "-days", "2", "-extfile", cfg, "-extensions", "ext")
    # another CA, which did not sign the server's certificate: the tests' wrong bundle
    run("openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", "other-ca.key", "-out", "other-ca.pem", "-days",
        "2", "-subj", "/CN=pp-scrape other CA", "-config", cfg, "-extensions", "ca")


def tiny(kind, fmt):
    """Bytes a media check takes: a PNG or JPEG signature, or an MP4 ftyp box, then filler."""
    if kind.startswith("video"):
        return b"\x00\x00\x00\x18ftypisom" + b"\x00" * 200
    if fmt == "jpg":
        return b"\xff\xd8\xff\xe0" + b"JFIF" + b"\x00" * 200
    return b"\x89PNG\r\n\x1a\n" + b"\x00" * 200


def known_rom(i):
    """One entry of a game's "roms", with the real reply's fields."""
    rom = {"id": str(i), "romnumsupport": "1", "romtotalsupport": "1", "romfilename": f"Game {i:06} (USA) (Hack).sfc",
           "romsize": "524288", "romcrc": f"{i:08X}", "rommd5": f"{i:032X}", "romsha1": f"{i:040X}", "romcloneof": "0"}
    rom.update({k: "0" for k in ("beta", "demo", "proto", "trad", "hack", "unl", "alt", "best", "netplay", "nbscrap")})
    return rom


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass

    def world(self):
        with open(os.path.join(self.server.folder, "world.json")) as fh:
            return json.load(fh)

    def save_world(self, w):
        tmp = os.path.join(self.server.folder, "world.json.tmp")
        with open(tmp, "w") as fh:
            json.dump(w, fh)
        os.replace(tmp, os.path.join(self.server.folder, "world.json"))

    def send(self, status, body, ctype="application/json", headers=()):
        if isinstance(body, str):
            body = body.encode()
        self.send_response(status)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        for k, v in headers:
            self.send_header(k, v)
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        u = urllib.parse.urlsplit(self.path)
        q = dict(urllib.parse.parse_qsl(u.query, keep_blank_values=True))
        endpoint = u.path.rsplit("/", 1)[-1]
        with LOCK:
            w = self.world()
            with open(os.path.join(self.server.folder, "requests.jsonl"), "a") as fh:
                fh.write(json.dumps({"path": u.path, "query": q, "raw": u.query, "t": time.time()}) + "\n")
            forced, taken = None, False
            for key in (endpoint, "*"):
                lst = w.get("forced", {}).get(key) or []
                if lst:
                    forced, taken = lst.pop(0), True
                    self.save_world(w)
                    break
            forced = forced or (None if taken else w.get("then"))
            if endpoint in ("mediaJeu.php", "mediaVideoJeu.php"):
                each, kind = w.get("media_forced", {}), q.get("media", "").split("(")[0]
                forced = forced or each.get(q.get("jeuid")) or each.get(f"{q.get('jeuid')}/{kind}")
            if endpoint == "jeuInfos.php":
                forced = forced or w.get("lookup_forced", {}).get(q.get("romnom"))
            if endpoint not in ("mediaJeu.php", "mediaVideoJeu.php"):
                w.setdefault("quota", {})["requeststoday"] = int(w["quota"].get("requeststoday", 0)) + 1
                self.save_world(w)
        if w.get("hold"):
            gate = os.path.join(self.server.folder, w["hold"])
            deadline = time.monotonic() + HOLD_HANG_GUARD
            while not os.path.exists(gate) and time.monotonic() < deadline:
                time.sleep(0.02)
        if w.get("slow_ms"):
            time.sleep(w["slow_ms"] / 1000)
        if forced:
            time.sleep(forced.get("sleep", 0))
        if forced and forced.get("unlink"):
            os.unlink(forced["unlink"])
        if forced and forced.get("hang"):
            self.connection.recv(1)  # until the client gives up
        if forced and (forced.get("drop") or forced.get("hang")):
            self.close_connection = True
            return None
        if forced and forced.get("status"):
            headers = [("Retry-After", str(forced["retry_after"]))] if forced.get("retry_after") else []
            headers += [("Location", forced["location"])] if forced.get("location") else []
            return self.send(forced["status"], forced.get("body", "error"), "text/html", headers)
        if [q.get("devid"), q.get("devpassword")] != w["dev"]:
            return self.send(403, "Erreur de login : Vérifier vos identifiants développeur !", "text/html")
        users = w.get("users", {})
        if endpoint != "mediaJeu.php" and endpoint != "mediaVideoJeu.php" and users.get(q.get("ssid")) != q.get("sspassword"):
            return self.send(403, "Erreur de login : Vérifier vos identifiants !", "text/html")
        port = self.server.server_address[1]
        if endpoint == "ssuserInfos.php":
            return self.send(200, json.dumps(self.reply(w, q, {})))
        if endpoint == "jeuInfos.php":
            g = self.find(w, q)
            if not g:
                return self.send(404, "Erreur : Rom/Iso/Dossier non trouvée !", "text/html")
            return self.send(200, json.dumps(self.reply(w, q, {"jeu": self.jeu(g, q, port)})))
        if endpoint == "jeuRecherche.php":
            word = (q.get("recherche") or "").split(" ")[0].lower()
            found = [self.jeu(g, q, port) for g in w.get("games", []) if str(g["system"]) == q.get("systemeid") and word and
                     any(word in n.lower() for n in g.get("noms", {}).values())]
            return self.send(200, json.dumps(self.reply(w, q, {"jeux": found or [{}]})))
        if endpoint in ("mediaJeu.php", "mediaVideoJeu.php"):
            if w.get("media_status"):
                return self.send(w["media_status"], "error", "text/html")
            media = q.get("media", "")
            kind = media.split("(")[0]
            if w.get("nomedia") and kind in w["nomedia"]:
                return self.send(200, "NOMEDIA", "text/plain")
            fmt = q.get("outputformat") or "png"
            ctype = "video/mp4" if kind.startswith("video") else "image/" + ("jpeg" if fmt == "jpg" else "png")
            return self.send(200, tiny(kind, fmt), ctype)
        return self.send(400, "problème avec l'url", "text/html")

    def reply(self, w, q, response):
        user = {"id": q.get("ssid", ""), "niveau": "1"}
        user.update({k: str(v) for k, v in w.get("quota", {}).items()})
        r = {"serveurs": {"serveurcpu1": "10"}, "ssuser": user}
        r.update(response)
        return {"header": {"APIversion": "2.0", "success": "true"}, "response": r}

    def find(self, w, q):
        games = [g for g in w.get("games", []) if str(g["system"]) == q.get("systemeid")]
        if q.get("gameid"):
            return next((g for g in games if str(g["id"]) == q["gameid"]), None)
        crc = (q.get("crc") or "").upper()
        if crc:
            g = next((g for g in games if g.get("crc", "").upper() == crc), None)
            if g:
                return g
        size = q.get("romtaille")
        return next((g for g in games if g.get("romnom") == q.get("romnom") and size in (None, str(g.get("size")))), None)

    def jeu(self, g, q, port):
        base = f"https://127.0.0.1:{port}/api2/"
        creds = urllib.parse.urlencode({k: q.get(k, "") for k in ("devid", "devpassword", "softname", "ssid", "sspassword")})
        medias = []
        for kind, region, *more in g.get("media", []):
            page = "mediaVideoJeu.php" if kind.startswith("video") else "mediaJeu.php"
            media = f"{kind}({region})" if region else kind
            url = f"{base}{page}?{creds}&systemeid={g['system']}&jeuid={g['id']}&media={urllib.parse.quote(media)}"
            url += g.get("media_tail", {}).get(kind, "")
            item = {"type": kind, "parent": "jeu", "url": url, "format": "mp4" if kind.startswith("video") else "png",
                    "size": str(g.get("media_size", {}).get(kind, 1000))}
            if region:
                item["region"] = region
            item.update(*more)
            medias.append(item)
        jeu = {"id": str(g["id"]), "noms": [{"region": r, "text": t} for r, t in g.get("noms", {}).items()],
               "synopsis": [{"langue": k, "text": t} for k, t in g.get("synopsis", {}).items()],
               "dates": [{"region": r, "text": t} for r, t in g.get("dates", {}).items()], "medias": medias}
        for key in ("roms", "hacks"):  # the CRCs count up from 0: none is a test file's
            if key in g:
                jeu[key] = [known_rom(i) for i in range(g[key])]
        if "rom" in g:
            jeu["rom"] = g["rom"]
        if "note" in g:
            jeu["note"] = {"text": str(g["note"])}
        for key, src in (("developpeur", "developer"), ("editeur", "publisher"), ("joueurs", "players")):
            if src in g:
                jeu[key] = {"id": "1", "text": g[src]}
        if "genre" in g:
            jeu["genres"] = [{"id": "1", "noms": [{"langue": k, "text": t} for k, t in g["genre"].items()]}]
        return jeu


class Server(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True


def main(folder):
    make_ca(folder)
    srv = Server(("127.0.0.1", 0), Handler)
    srv.folder = folder
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(os.path.join(folder, "server.pem"), os.path.join(folder, "server.key"))
    srv.socket = ctx.wrap_socket(srv.socket, server_side=True)
    with open(os.path.join(folder, "port.tmp"), "w") as fh:
        fh.write(str(srv.server_address[1]))
    os.replace(os.path.join(folder, "port.tmp"), os.path.join(folder, "port"))
    srv.serve_forever()


if __name__ == "__main__":
    main(sys.argv[1])
