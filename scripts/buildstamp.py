#!/usr/bin/env python3
"""Build stamps: what each program and generated file in out/ was built from, so that nothing stale is packed. Host
only, standard library only. Run with python3 -I.

  python3 -I scripts/buildstamp.py start NAME     before a build of NAME: its stamps removed, its fingerprint kept
                                                  aside (a stale dependency, ffmpeg or tinyalsa, removed with it)
  python3 -I scripts/buildstamp.py done NAME      after the build: the stamps written
  python3 -I scripts/buildstamp.py check [--no-art-book-next] NAME...
                                                  exit 1 naming each stale output and the command that builds it
  python3 -I scripts/buildstamp.py ensure --platform CHIP [--no-art-book-next]
                                                  every output the chip's frontend packs: each stale one built again

An output (OUTPUTS) is a program (pp-menu, pp-media), a library pp-media links (ffmpeg, tinyalsa) or a generated file
or folder the packer takes (RetroArch's assets and defaults file, the theme picker's previews). Its stamp sits beside
it, <path>.stamp (JSON): the output's fingerprint, the SHA-256 of a key document naming everything its build reads
(each input file's SHA-256, a folder's files one by one; the SDK image's name, which is the hash of what the image is
made from; the build's settings; the pinned archives; the stamps of the libraries it links; the version the build passes it),
that document, and the SHA-256 of the output as written. As PaperPlane's tools/pkg.py keys its build cache, an input
changed in any way, a comment included, is a new build. An output is stale when its stamp is missing, its fingerprint
is not the one the tree gives now, or the file is not the one stamped; a missing stamp is simply stale.

A stale output is built again by ensure, which names the file and the command. ensure runs the build commands
directly and never takes the Docker lock: the caller holds it (lockf around tools/make_image.sh or the frontend's
build), and a second lockf on the same file from a child process would wait forever.

Environment: PAPERPLANE_BASE (the PaperPlane checkout whose SDKs build the programs; default ../paperplane), PP_VERSION.
"""
import argparse
import hashlib
import importlib.util
import json
import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BASE = os.path.abspath(os.environ.get("PAPERPLANE_BASE") or os.path.join(ROOT, "..", "paperplane"))
FORMAT = 1
# The way a fingerprint is made: changed by hand when that changes, so every stamp goes stale with it.
RUNNER = "stamp-1"
COMMENT = "What this output was built from (scripts/buildstamp.py): written by its build, checked before it is packed."
VERSION_PREFIX = b"pp-version="  # src/core/version.h PP_VERSION_PREFIX
SKIP = (".DS_Store",)
SKIP_DIRS = ("__pycache__",)
CHIPS = ("rk3326", "h700")
# The menu's own sources: every program built from src/ takes all of it, with the Makefile.
SRC = ["src", "Makefile"]


def _outputs():
    """{name: spec}: paths (the output files or folders), inputs (repository files or folders), files (other built
    files read, by content), sdk ((SDK, set) of PaperPlane's tools/sdk.py), pins (third_party/pins.json sources), deps
    (other outputs it links), env (the build's settings), version (embeds the build's version), previews (takes the
    Art Book Next option), build (the command that builds it, from the repository's root)."""
    out = {
        "menu": {"paths": ["out/device/pp-menu", "out/device-h700/pp-menu"],
                 "inputs": SRC + ["scripts/build_menu.sh", "scripts/sdk_env.sh"], "sdk": ("musl", "menu"),
                 "version": True, "build": "sh scripts/build_menu.sh"},
        "assets": {"paths": ["out/assets"], "inputs": ["scripts/stage_assets.py"], "pins": ["retroarch_assets"],
                   "build": "sh scripts/fetch_sources.sh && python3 -I scripts/stage_assets.py"},
    }
    for chip, dev, a53, ra in (("rk3326", "out/device", "", "out/retroarch"),
                               ("h700", "out/device-h700", "-a53", "out/h700-retroarch")):
        media = f"sh scripts/fetch_sources.sh && PLATFORM={chip} sh scripts/build_media.sh"
        for lib in ("ffmpeg", "tinyalsa"):
            out[f"{lib}-{chip}"] = {"paths": [f"out/{lib}{a53}"], "inputs": ["scripts/build_media_inner.sh"],
                                    "sdk": ("musl", "media"), "pins": [lib], "env": {"PLATFORM": chip}, "build": media}
        out[f"media-{chip}"] = {
            "paths": [f"{dev}/pp-media"],
            "inputs": SRC + ["scripts/build_media.sh", "scripts/build_media_inner.sh", "scripts/sdk_env.sh"],
            "sdk": ("musl", "media"), "pins": ["ffmpeg", "tinyalsa"], "deps": [f"ffmpeg-{chip}", f"tinyalsa-{chip}"],
            "env": {"PLATFORM": chip}, "version": True, "build": media}
        # RetroArch saves its settings with null video and sound here, so PaperPlane's Mesa is not an input.
        out[f"ra-defaults-{chip}"] = {
            "paths": [f"{ra}/retroarch-defaults.cfg"],
            "inputs": ["scripts/make_ra_defaults.sh", "scripts/make_ra_defaults_inner.sh", "scripts/trixie_env.sh",
                       "scripts/render_frontend.py", "frontend/templates", "frontend/chips"],
            "files": [f"{ra}/retroarch"], "sdk": ("glibc", "retroarch"), "env": {"CHIP": chip},
            "build": f"CHIP={chip} sh scripts/make_ra_defaults.sh"}
        # Drawn by the menu's host build (with PP_VERSION=previews, so no version) and the theme's tools.
        out[f"previews-{chip}"] = {
            "paths": [f"out/previews/{chip}/screens"], "inputs": SRC + ["scripts", "themes", "fonts", "lang"],
            "env": {"PLATFORM": chip}, "previews": True,
            "build": f"python3 -I scripts/build_previews.py --platform {chip}"}
    return out


OUTPUTS = _outputs()


class StampError(Exception):
    pass


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as fh:
        for block in iter(lambda: fh.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def _files_under(root, rel):
    """The files of a repository path (a file, or a folder's files at any depth), as repository paths, sorted."""
    path = os.path.join(root, rel)
    if os.path.isfile(path):
        return [rel]
    if not os.path.isdir(path):
        raise StampError(f"{rel}: missing")
    found = []
    for dp, dn, fn in os.walk(path):
        dn[:] = sorted(d for d in dn if d not in SKIP_DIRS)
        found += [os.path.relpath(os.path.join(dp, n), root) for n in fn if n not in SKIP]
    return sorted(found)


def content_sha256(path):
    """A file's SHA-256, or a folder's: of its files' relative paths and SHA-256s, one line each, sorted."""
    if os.path.isfile(path):
        return sha256_file(path)
    lines = "".join(f"{rel}\t{sha256_file(os.path.join(path, rel))}\n" for rel in _files_under(path, "."))
    return hashlib.sha256(lines.encode()).hexdigest()


def tree(rels, root=None):
    """{repository path: SHA-256} of every file under rels."""
    root = root or ROOT
    out = {}
    for rel in rels:
        for f in _files_under(root, rel):
            out[f] = sha256_file(os.path.join(root, f))
    return out


_version = None


def version():
    """The version a build here embeds: PP_VERSION, otherwise `git describe --always --dirty` (the build scripts')."""
    global _version
    if os.environ.get("PP_VERSION"):
        return os.environ["PP_VERSION"]
    if _version is None:
        r = subprocess.run(["git", "-C", ROOT, "describe", "--always", "--dirty"], capture_output=True, text=True)
        _version = r.stdout.strip() if r.returncode == 0 and r.stdout.strip() else "unknown"
    return _version


_sdk = None


def sdk_tag(sdk, name):
    """The name of PaperPlane's SDK image (tools/sdk.py tag): the hash of what it is made from."""
    global _sdk
    if _sdk is None:
        path = os.path.join(BASE, "tools", "sdk.py")
        if not os.path.isfile(path):
            raise StampError(f"no PaperPlane checkout at {BASE} (PAPERPLANE_BASE): its tools/sdk.py names the SDKs")
        spec = importlib.util.spec_from_file_location("pp_sdk", path)
        _sdk = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(_sdk)
    try:
        return _sdk.tag(sdk, name)
    except _sdk.SdkError as exc:
        raise StampError(str(exc))


def _pins(names):
    with open(os.path.join(ROOT, "third_party", "pins.json")) as fh:
        sources = json.load(fh)["sources"]
    return {n: {"archive": sources[n]["archive"], "sha256": sources[n]["sha256"]} for n in names}


def key_doc(name, art_book_next=True):
    """What the output is built from, as a document; its SHA-256 (key_of) is the output's fingerprint."""
    spec = OUTPUTS[name]
    doc = {"runner": RUNNER, "output": name, "inputs": tree(spec["inputs"])}
    if spec.get("files"):
        doc["files"] = {}
        for rel in spec["files"]:
            if not os.path.isfile(os.path.join(ROOT, rel)):
                raise StampError(f"{rel}: missing")
            doc["files"][rel] = sha256_file(os.path.join(ROOT, rel))
    if spec.get("sdk"):
        doc["sdk"] = sdk_tag(*spec["sdk"])
    if spec.get("pins"):
        doc["pins"] = _pins(spec["pins"])
    if spec.get("deps"):
        doc["deps"] = {d: key_of(key_doc(d)) for d in spec["deps"]}
    if spec.get("env"):
        doc["env"] = dict(spec["env"])
    if spec.get("previews"):
        doc["art_book_next"] = bool(art_book_next)
    if spec.get("version"):
        doc["version"] = version()
    return doc


def key_of(doc):
    return hashlib.sha256(json.dumps(doc, sort_keys=True, separators=(",", ":")).encode()).hexdigest()


def stamp_path(rel):
    return os.path.join(ROOT, rel + ".stamp")


def pending_path(name):
    return stamp_path(OUTPUTS[name]["paths"][0]) + ".pending"


def build_command(name, art_book_next=True):
    cmd = OUTPUTS[name]["build"]
    if OUTPUTS[name].get("previews") and not art_book_next:
        cmd += " --no-art-book-next"
    return cmd


def _read(path):
    try:
        with open(path) as fh:
            doc = json.load(fh)
    except (OSError, ValueError):
        return None
    if not isinstance(doc, dict) or doc.get("format") != FORMAT or not isinstance(doc.get("inputs"), dict):
        return None
    return doc


def _changed(old, new):
    """What differs between two key documents, in a few words."""
    said = []
    for part in ("inputs", "files"):
        a, b = old.get(part) or {}, new.get(part) or {}
        diff = sorted(k for k in set(a) | set(b) if a.get(k) != b.get(k))
        if diff:
            said.append(", ".join(diff[:3]) + (f" and {len(diff) - 3} more" if len(diff) > 3 else "") + " changed")
    if old.get("version") != new.get("version"):
        said.append(f"version {old.get('version')} -> {new.get('version')}")
    words = {"sdk": "the SDK image", "pins": "the pinned archives", "deps": "a library it links",
             "env": "the build's settings", "art_book_next": "the Art Book Next option", "runner": "the stamp's format"}
    said += [f"{w} changed" for k, w in words.items() if old.get(k) != new.get(k)]
    return "; ".join(said) or "its fingerprint changed"


def stale(name, art_book_next=True):
    """[(path, why)] for each path of the output that is not as the tree gives now; empty when current."""
    try:
        doc = key_doc(name, art_book_next)
    except StampError as exc:
        return [(OUTPUTS[name]["paths"][0], f"cannot be checked: {exc}")]
    key = key_of(doc)
    out = []
    for rel in OUTPUTS[name]["paths"]:
        path = os.path.join(ROOT, rel)
        if not os.path.exists(path):
            out.append((rel, "missing"))
            continue
        stamp = _read(stamp_path(rel))
        if stamp is None:
            out.append((rel, "no stamp"))
        elif stamp.get("key") != key:
            out.append((rel, _changed(stamp["inputs"], doc)))
        elif stamp.get("sha256") != content_sha256(path):
            out.append((rel, "not the file stamped (changed after its build)"))
    return out


def problems(names, art_book_next=True):
    """One line for each stale output path: the path, why, and the command that builds it."""
    return [f"{rel}: stale ({why}): {build_command(n, art_book_next)}" for n in names
            for rel, why in stale(n, art_book_next)]


def _write(path, doc):
    tmp = path + ".tmp"
    with open(tmp, "w") as fh:
        json.dump(doc, fh, indent=1, sort_keys=True)
        fh.write("\n")
    os.replace(tmp, path)


def start(name, art_book_next=True):
    """Before a build: the output's stamps removed and its key document kept aside (the build's inputs as they are
    now). A dependency that is stale is removed, so that the build makes it again, and started too."""
    for dep in OUTPUTS[name].get("deps", []):
        if stale(dep):
            for rel in OUTPUTS[dep]["paths"]:
                shutil.rmtree(os.path.join(ROOT, rel), ignore_errors=True)
            start(dep)
    doc = key_doc(name, art_book_next)
    for rel in OUTPUTS[name]["paths"]:
        if os.path.exists(stamp_path(rel)):
            os.unlink(stamp_path(rel))
        os.makedirs(os.path.dirname(stamp_path(rel)), exist_ok=True)
    _write(pending_path(name), {"format": FORMAT, "inputs": doc})


def done(name):
    """After a build: each path's stamp, from the key document start kept and the output as written."""
    for dep in OUTPUTS[name].get("deps", []):
        if os.path.exists(pending_path(dep)):
            done(dep)
    pending = _read(pending_path(name))
    if pending is None:
        raise StampError(f"{name}: no build started (scripts/buildstamp.py start {name})")
    doc = pending["inputs"]
    for rel in OUTPUTS[name]["paths"]:
        path = os.path.join(ROOT, rel)
        if not os.path.exists(path):
            raise StampError(f"{rel}: not built")
        _write(stamp_path(rel), {"format": FORMAT, "of": rel, "comment": COMMENT, "key": key_of(doc),
                                 "sha256": content_sha256(path), "inputs": doc})
    os.unlink(pending_path(name))


def frontend_outputs(chip, no_assets=False):
    """The outputs a chip's frontend packs, in the order they are built."""
    return ["menu", f"media-{chip}"] + ([] if no_assets else ["assets"]) + [f"ra-defaults-{chip}", f"previews-{chip}"]


def ensure(chip, art_book_next=True, run=subprocess.run):
    """Each stale output of the chip's frontend built again by its command (in the caller's environment, without the
    Docker lock: see above). Returns the problems left (empty when every output is current)."""
    for name in frontend_outputs(chip):
        why = stale(name, art_book_next)
        if not why:
            continue
        cmd = build_command(name, art_book_next)
        print(f"buildstamp: {why[0][0]}: stale ({why[0][1]}): {cmd}", flush=True)
        if run(["sh", "-c", cmd], cwd=ROOT).returncode != 0:
            return [f"{why[0][0]}: the build failed: {cmd}"]
    return problems(frontend_outputs(chip), art_book_next)


# ---------------------------------------------------------------------------------------------------- main ---

def main(argv=None):
    ap = argparse.ArgumentParser(prog="buildstamp.py", description=__doc__.split("\n\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    for cmd in ("start", "done"):
        p = sub.add_parser(cmd)
        p.add_argument("name", choices=sorted(OUTPUTS))
        p.add_argument("--no-art-book-next", action="store_true")
    p = sub.add_parser("check")
    p.add_argument("--no-art-book-next", action="store_true")
    p.add_argument("names", nargs="+", choices=sorted(OUTPUTS))
    p = sub.add_parser("ensure")
    p.add_argument("--platform", choices=CHIPS, required=True)
    p.add_argument("--no-art-book-next", action="store_true")
    args = ap.parse_args(argv)
    try:
        if args.cmd == "start":
            start(args.name, not args.no_art_book_next)
            return 0
        if args.cmd == "done":
            done(args.name)
            return 0
        if args.cmd == "check":
            bad = problems(args.names, not args.no_art_book_next)
        else:
            bad = ensure(args.platform, not args.no_art_book_next)
    except StampError as exc:
        bad = [str(exc)]
    for line in bad:
        print(f"buildstamp: {line}", file=sys.stderr)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
