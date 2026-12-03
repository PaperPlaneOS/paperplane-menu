#!/bin/sh
# The pinned source archives (third_party/pins.json) in out/src, each checked against its SHA-256, from the
# download cache PaperPlane's builders share: PP_DL (default ~/.cache/paperplane), one file per SHA-256 at
# PP_DL/sha256/<hash> (PaperPlane tools/fetch.py: its seed and check commands fill and list it). An archive
# already in out/src goes into the cache; one missing from both is downloaded into the cache, never with
# PP_OFFLINE=1. Copies are clones (cp -c on APFS), so they cost no space.
set -eu
cd "$(dirname "$0")/.."
mkdir -p out/src
python3 -I - <<'PY'
import hashlib, json, os, shutil, subprocess, sys, tempfile, urllib.request

CACHE = os.path.join(os.path.abspath(os.path.expanduser(os.environ.get("PP_DL") or "~/.cache/paperplane")), "sha256")
OFFLINE = os.environ.get("PP_OFFLINE", "") not in ("", "0")


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as fh:
        for block in iter(lambda: fh.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def clone(src, folder, name):
    """A copy of src beside folder/name, to be renamed in."""
    os.makedirs(folder, exist_ok=True)
    fd, tmp = tempfile.mkstemp(prefix=f".{name[:40]}.", suffix=".part", dir=folder)
    os.close(fd)
    os.unlink(tmp)
    if subprocess.run(["cp", "-c" if sys.platform == "darwin" else "--reflink=auto", src, tmp],
                      capture_output=True).returncode != 0:
        shutil.copyfile(src, tmp)
    return tmp


def into_cache(src, want):
    tmp = clone(src, CACHE, want)
    if sha256(tmp) != want:
        os.unlink(tmp)
        raise SystemExit(f"{src}: not the pinned file ({want})")
    os.chmod(tmp, 0o444)
    os.replace(tmp, os.path.join(CACHE, want))


pins = json.load(open("third_party/pins.json"))["sources"]
for name, p in pins.items():
    path, want = os.path.join("out/src", p["archive"]), p["sha256"]
    entry = os.path.join(CACHE, want)
    cached = os.path.isfile(entry) and sha256(entry) == want
    if os.path.exists(path):
        if sha256(path) != want:
            raise SystemExit(f"{path}: not the pinned file ({want})")
        if not cached:
            into_cache(path, want)
        print("ok", p["archive"])
        continue
    if not cached:
        if OFFLINE:
            raise SystemExit(f"{p['archive']}: not in the download cache ({CACHE}) and PP_OFFLINE is set: {p['url']}")
        print("downloading", p["url"])
        os.makedirs(CACHE, exist_ok=True)
        fd, tmp = tempfile.mkstemp(prefix=f".{want}.", suffix=".part", dir=CACHE)
        with os.fdopen(fd, "wb") as out, urllib.request.urlopen(p["url"], timeout=120) as resp:
            shutil.copyfileobj(resp, out, 1 << 20)
        into_cache(tmp, want)
        os.unlink(tmp)
    tmp = clone(entry, "out/src", p["archive"])
    os.chmod(tmp, 0o644)
    os.replace(tmp, path)
    print("ok", p["archive"])
PY
