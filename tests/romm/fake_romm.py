#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""A stand-in RomM server for tests/test_romm.py and the menu's tests: plain HTTP on this computer, and a stand-in
multicast DNS answer for fake-romm.local. Run with a folder: world.json there says what it has (read at each request),
port and mdns get its ports, requests.jsonl each request."""
import hashlib
import json
import os
import socket
import struct
import sys
import threading
import urllib.parse
import zlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

DIR = sys.argv[1]
LOCK = threading.Lock()
FAILS = {}


def world():
    with open(os.path.join(DIR, "world.json")) as fh:
        return json.load(fh)


def content(spec):
    """A file's bytes: hex, or size bytes that differ from place to place."""
    if "hex" in spec:
        return bytes.fromhex(spec["hex"])
    n = spec["size"]
    return (b"".join(hashlib.sha256(f"{spec['id']}:{i}".encode()).digest() for i in range(n // 32 + 1)))[:n]


def rom_json(r):
    files = [dict(id=f["id"], rom_id=r["id"], file_name=f["name"], file_path="roms/x", file_size_bytes=len(content(f)),
                  category=f.get("category"), crc_hash="") for f in r["files"]]
    multi = len(files) > 1
    out = dict(id=r["id"], platform_id=r["platform"], fs_name=r["fs_name"], fs_name_no_ext=os.path.splitext(r["fs_name"])[0],
               fs_extension=r["fs_name"].rsplit(".", 1)[-1], fs_size_bytes=sum(f["file_size_bytes"] for f in files), name=r.get("name"),
               has_simple_single_file=not multi, has_nested_single_file=False, has_multiple_files=multi, files=files,
               path_cover_large=r.get("cover", ""), path_cover_small=r.get("cover_small", ""), summary="A \"quoted\" text\n\u00e9",
               missing_from_fs=r.get("missing", False), metadatum={"genres": ["Platform"] * 20})
    out.update(r.get("extra", {}))
    return out


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass

    def reply(self, code, body, ctype="application/json"):
        if not isinstance(body, bytes):
            body = json.dumps(body).encode()
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def file(self, w, key, data):
        """With ranges; w["cut"][key]: that many bytes, then the connection closes, as often as it says."""
        start, rng = 0, self.headers.get("Range")
        if rng and not w.get("no_ranges"):
            start = int(rng.split("=")[1].split("-")[0])
            if start >= len(data):
                return self.reply(416, {})
        self.send_response(206 if start else 200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(len(data) - start))
        if start:
            self.send_header("Content-Range", f"bytes {start}-{len(data) - 1}/{len(data)}")
        self.end_headers()
        cut = w.get("cut", {}).get(key)
        with LOCK:
            n = FAILS.get(("cut", key), 0)
            FAILS[("cut", key)] = n + 1
        if cut and n < cut["times"]:
            self.wfile.write(data[start:start + cut["bytes"]])
            self.wfile.flush()
            self.close_connection = True
            self.connection.shutdown(socket.SHUT_RDWR)
            return None
        slow = w.get("slow", {}).get(key)
        if slow:
            for i in range(start, len(data), slow["bytes"]):
                self.wfile.write(data[i:i + slow["bytes"]])
                self.wfile.flush()
                threading.Event().wait(slow["s"])
            return None
        self.wfile.write(data[start:])
        return None

    def note(self, body=None):
        with LOCK, open(os.path.join(DIR, "requests.jsonl"), "a") as fh:
            fh.write(json.dumps({"method": self.command, "path": self.path, "auth": self.headers.get("Authorization"), "body": body,
                                 "range": self.headers.get("Range")}) + "\n")

    def do_POST(self):
        body = self.rfile.read(int(self.headers.get("Content-Length", 0))).decode()
        self.note(body)
        w = world()
        if self.path != "/api/client-tokens/exchange" or w.get("old"):
            return self.reply(404, {"detail": "Not Found"})
        if self.headers.get("Content-Type") != "application/json":
            return self.reply(422, {})
        if json.loads(body).get("code") != w["code"]:
            return self.reply(404, {"detail": "Invalid or expired code"})
        return self.reply(200, {"raw_token": w["token"], "name": "PaperPlane", "scopes": [], "expires_at": None})

    def do_GET(self):
        self.note()
        w = world()
        u = urllib.parse.urlsplit(self.path)
        q = urllib.parse.parse_qs(u.query)
        path = urllib.parse.unquote(u.path)
        if w.get("not_romm"):
            return self.reply(200, b"<html>A router</html>", "text/html")
        with LOCK:
            down = FAILS.get("down", 0)
            FAILS["down"] = down + 1
        if down < w.get("down", 0):
            return self.reply(502, {})
        if path == "/api/heartbeat":
            return self.reply(200, {"SYSTEM": {"VERSION": w.get("version", "4.9.2"), "SHOW_SETUP_WIZARD": False}})
        if path.startswith("/assets/romm/resources/"):
            c = w["covers"].get(path[len("/assets/romm/resources/"):])
            return self.reply(200, bytes.fromhex(c), "image/png") if c else self.reply(404, {})
        if self.headers.get("Authorization") != "Bearer " + w["token"]:
            return self.reply(401, {"detail": "Unauthorized"})
        if path == "/api/platforms":
            return self.reply(403, {}) if w.get("no_scope") else self.reply(200, w["platforms"])
        if path == "/api/firmware":
            pid = int(q["platform_id"][0])
            return self.reply(200, [dict(id=f["id"], file_name=f["name"], file_size_bytes=len(content(f)),
                                         crc_hash=f.get("crc", f"{zlib.crc32(content(f)):08x}"), missing_from_fs=False)
                                    for f in w["firmware"] if f["platform"] == pid])
        if path == "/api/roms":
            pid = int(q["platform_ids"][0])
            roms = sorted((r for r in w["roms"] if r["platform"] == pid), key=lambda r: r.get("name") or r["fs_name"])
            off, lim = int(q["offset"][0]), int(q["limit"][0])
            return self.reply(200, {"items": [rom_json(r) for r in roms[off:off + lim]], "total": len(roms), "limit": lim, "offset": off})
        part = path.strip("/").split("/")
        if part[:2] == ["api", "roms"] and len(part) == 3:
            r = [r for r in w["roms"] if r["id"] == int(part[2])]
            return self.reply(200, rom_json(r[0])) if r else self.reply(404, {})
        if part[:2] == ["api", "roms"] and part[3] == "content":
            fid = int(q["file_ids"][0])
            f = [f for r in w["roms"] if r["id"] == int(part[2]) for f in r["files"] if f["id"] == fid and f["name"] == part[4]]
            return self.file(w, f"f{fid}", content(f[0])) if f else self.reply(404, {})
        if part[:2] == ["api", "firmware"] and part[3] == "content":
            f = [f for f in w["firmware"] if f["id"] == int(part[2]) and f["name"] == part[4]]
            return self.file(w, f"b{part[2]}", content(f[0])) if f else self.reply(404, {})
        return self.reply(404, {})


def mdns(sock):
    while True:
        q, who = sock.recvfrom(1500)
        name = b"\x09fake-romm\x05local\x00"
        if name in q:
            sock.sendto(struct.pack(">HHHHHH", 0, 0x8400, 0, 1, 0, 0) + name + struct.pack(">HHIH", 1, 0x8001, 120, 4) + bytes([127, 0, 0, 1]), who)


def put(name, text):
    with open(os.path.join(DIR, name + ".tmp"), "w") as fh:
        fh.write(text)
    os.replace(os.path.join(DIR, name + ".tmp"), os.path.join(DIR, name))


def main():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("127.0.0.1", 0))
    threading.Thread(target=mdns, args=(s,), daemon=True).start()
    put("mdns", str(s.getsockname()[1]))
    srv = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    put("port", str(srv.server_port))
    srv.serve_forever()


main()
