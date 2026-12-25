#!/usr/bin/python3 -I
# SPDX-License-Identifier: GPL-3.0-or-later
# PaperPlane menu: Settings > Install PortMaster (src/features/ports.c).
#
# Puts PortMaster's latest release into Roms/ports on GAMES, as PortMaster's own install page says
# for a custom firmware without it: the release's PortMaster.zip unpacked there, so that the folder
# Roms/ports/PortMaster holds PortMaster and Roms/ports/PortMaster.sh starts it. Nothing of
# PortMaster is in the image; this only downloads the official release over HTTPS.
#
#   pm-install.py PORTS_FOLDER
#
# The release is found through GitHub's API (PortsMaster/PortMaster-GUI, latest release, its asset
# PortMaster.zip) and checked against the SHA-256 the API gives for that asset, or, when the API gives
# none, against the release's PortMaster.zip.md5. A failed install leaves an existing PortMaster folder
# as it was. Exit codes, for the menu's message: 0 installed, 2 no connection, 3 download or check
# failed, 4 not enough room on GAMES, 1 anything else.
import errno
import hashlib
import json
import os
import shutil
import socket
import ssl
import sys
import urllib.error
import urllib.request
import zipfile

API = "https://api.github.com/repos/PortsMaster/PortMaster-GUI/releases/latest"
ASSET = "PortMaster.zip"
CA_FILE = "/etc/ssl/certs/ca-certificates.crt"
TIMEOUT_S = 30
CHUNK = 256 * 1024
EXIT_OK, EXIT_OTHER, EXIT_NETWORK, EXIT_DOWNLOAD, EXIT_SPACE = 0, 1, 2, 3, 4


class Failed(Exception):
    def __init__(self, code, why):
        super().__init__(why)
        self.code = code


def context():
    if os.path.exists(CA_FILE):
        return ssl.create_default_context(cafile=CA_FILE)
    return ssl.create_default_context()


def opener(url):
    req = urllib.request.Request(url, headers={"User-Agent": "PaperPlane", "Accept": "*/*"})
    try:
        return urllib.request.urlopen(req, timeout=TIMEOUT_S, context=context())
    except urllib.error.HTTPError as exc:
        raise Failed(EXIT_DOWNLOAD, f"{url}: HTTP {exc.code}")
    except urllib.error.URLError as exc:
        # A certificate refused (a wrong clock, for one) is the download's failure, not the connection's.
        code = EXIT_DOWNLOAD if isinstance(exc.reason, ssl.SSLError) else EXIT_NETWORK
        raise Failed(code, f"{url}: {exc.reason}")
    except (ssl.SSLError, socket.timeout, ConnectionError) as exc:
        raise Failed(EXIT_NETWORK, f"{url}: {getattr(exc, 'reason', exc)}")


def release():
    with opener(API) as resp:
        data = json.loads(resp.read(1 << 20).decode("utf-8"))
    assets = {a.get("name"): a for a in data.get("assets") or []}
    if ASSET not in assets:
        raise Failed(EXIT_DOWNLOAD, f"release {data.get('tag_name')}: no {ASSET}")
    a = assets[ASSET]
    want = None
    digest = a.get("digest") or ""
    if digest.startswith("sha256:"):
        want = ("sha256", digest[7:].lower())
    elif ASSET + ".md5" in assets:
        with opener(assets[ASSET + ".md5"]["browser_download_url"]) as resp:
            want = ("md5", resp.read(4096).decode("ascii", "replace").split()[0].lower())
    else:
        raise Failed(EXIT_DOWNLOAD, f"release {data.get('tag_name')}: no checksum for {ASSET}")
    return data.get("tag_name"), a["browser_download_url"], int(a.get("size") or 0), want


def download(url, size, want, dest):
    h = hashlib.new(want[0])
    got = 0
    with opener(url) as resp, open(dest, "wb") as out:
        while True:
            try:
                block = resp.read(CHUNK)
            except (socket.timeout, ConnectionError, OSError) as exc:
                raise Failed(EXIT_NETWORK, f"download: {exc}")
            if not block:
                break
            out.write(block)
            h.update(block)
            got += len(block)
        out.flush()
        os.fsync(out.fileno())
    if size and got != size:
        raise Failed(EXIT_DOWNLOAD, f"download: {got} bytes, the release says {size}")
    if h.hexdigest() != want[1]:
        raise Failed(EXIT_DOWNLOAD, f"download: {want[0]} {h.hexdigest()}, the release says {want[1]}")
    print(f"downloaded {got} bytes, {want[0]} ok", flush=True)


def unpack(zip_path, into):
    """The zip's PortMaster/ folder into `into`, names checked (no absolute path, no '..'); links are
    skipped (GAMES is FAT)."""
    with zipfile.ZipFile(zip_path) as z:
        for info in z.infolist():
            name = info.filename
            parts = [p for p in name.split("/") if p]
            if not parts or name.startswith("/") or ".." in parts or parts[0] != "PortMaster":
                raise Failed(EXIT_DOWNLOAD, f"zip: unexpected name {name!r}")
            if (info.external_attr >> 16) & 0o170000 == 0o120000:
                print(f"skipped link {name}", flush=True)
                continue
            target = os.path.join(into, *parts)
            if info.is_dir():
                os.makedirs(target, exist_ok=True)
                continue
            os.makedirs(os.path.dirname(target), exist_ok=True)
            with z.open(info) as src, open(target, "wb") as dst:
                shutil.copyfileobj(src, dst, CHUNK)


def install(ports):
    os.makedirs(ports, exist_ok=True)
    tag, url, size, want = release()
    print(f"release {tag}: {url} ({size} bytes)", flush=True)
    free = shutil.disk_usage(ports).free
    if size and free < size * 3:
        raise Failed(EXIT_SPACE, f"{free} bytes free on GAMES, about {size * 3} needed")
    zip_path = os.path.join(ports, ".PortMaster.zip.part")
    new = os.path.join(ports, ".PortMaster-new")
    old = os.path.join(ports, ".PortMaster-old")
    for path in (new, old):
        shutil.rmtree(path, ignore_errors=True)
    try:
        download(url, size, want, zip_path)
        unpack(zip_path, new)
        script = os.path.join(new, "PortMaster", "PortMaster.sh")
        if not os.path.isfile(script):
            raise Failed(EXIT_DOWNLOAD, "zip: no PortMaster/PortMaster.sh")
        final = os.path.join(ports, "PortMaster")
        if os.path.exists(final):
            os.rename(final, old)
        os.rename(os.path.join(new, "PortMaster"), final)
        # The entry in the Ports list, written last: its presence means the install finished.
        tmp = os.path.join(ports, ".PortMaster.sh.part")
        shutil.copyfile(os.path.join(final, "PortMaster.sh"), tmp)
        os.replace(tmp, os.path.join(ports, "PortMaster.sh"))
    finally:
        for path in (new, old):
            shutil.rmtree(path, ignore_errors=True)
        if os.path.exists(zip_path):
            os.unlink(zip_path)
    os.sync()
    print(f"installed PortMaster {tag}", flush=True)


def main(argv):
    if len(argv) != 2:
        print("usage: pm-install.py PORTS_FOLDER", file=sys.stderr)
        return EXIT_OTHER
    try:
        install(argv[1])
    except Failed as exc:
        print(f"failed: {exc}", file=sys.stderr, flush=True)
        return exc.code
    except OSError as exc:
        print(f"failed: {exc}", file=sys.stderr, flush=True)
        return EXIT_SPACE if exc.errno == errno.ENOSPC else EXIT_OTHER
    return EXIT_OK


if __name__ == "__main__":
    sys.exit(main(sys.argv))
