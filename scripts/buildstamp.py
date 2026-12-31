#!/usr/bin/env python3
"""Build stamps: what each program and generated file in out/ was built from, so that nothing stale is packed. Host
only, standard library only. Run with python3 -I.

  python3 -I scripts/buildstamp.py start NAME     before a build of NAME: its stamps removed, its fingerprint kept
                                                  aside (a stale dependency, ffmpeg or tinyalsa, removed with it)
  python3 -I scripts/buildstamp.py done NAME      after the build: the stamps written
  python3 -I scripts/buildstamp.py check [--no-art-book-next] [--no-pixel] NAME...
                                                  exit 1 naming each stale output and the command that builds it
  python3 -I scripts/buildstamp.py ensure --platform CHIP [--no-art-book-next] [--no-pixel]
                                                  every output the chip's frontend packs: each stale one built again
  python3 -I scripts/buildstamp.py verify FOLDER  a frontend folder (scripts/make_frontend.py): its zip as stamped,
                                                  packed from what this tree gives now, its programs' versions this
                                                  tree's

An output (OUTPUTS) is a program (pp-menu, pp-media), a library pp-media links (ffmpeg, tinyalsa) or a generated file
or folder the packer takes (RetroArch's assets and defaults file, the theme picker's previews). Its stamp sits beside
it, <path>.stamp (JSON): the output's fingerprint, the SHA-256 of a key document naming everything its build reads
(each input file's SHA-256, a folder's files one by one; the SDK image's name, which is the hash of what the image is
made from; the build's settings; the pinned archives; the stamps of the libraries it links; the version it embeds),
that document, and the SHA-256 of the output as written. As PaperPlane's tools/pkg.py keys its build cache, an input
changed in any way, a comment included, is a new build. An output is stale when its stamp is missing, its fingerprint
is not the one the tree gives now, or the file is not the one stamped; a missing stamp is simply stale.

A stale output is built again where that is possible (ensure, which scripts/frontend.sh runs before every pack);
scripts/make_frontend.py and verify refuse one, naming the file and the command. ensure runs the build commands
directly and never takes the Docker lock: the caller holds it (lockf around tools/make_image.sh or the frontend's
build), and a second lockf on the same file from a child process would wait forever.

Versions: each program embeds the version it is built from (src/core/version.h: "pp-version=" then PP_VERSION). The
build's version is PP_VERSION when set, otherwise `git describe --always --dirty --exclude='*' --abbrev=12` of this
tree (the commit's hash and -dirty, never a tag name, so a release's tag changes no built byte), as the build scripts
pass it. Packing refuses a program whose embedded version is not the tree's, so every program packed together comes
from one tree. A tree with uncommitted changes gives "<commit>-dirty", which does not tell two dirty states apart: for
those the fingerprints decide (each names every input file's content), and the version check only keeps a dirty build
from passing as a clean one.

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
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BASE = os.path.abspath(os.environ.get("PAPERPLANE_BASE") or os.path.join(ROOT, "..", "paperplane"))
FORMAT = 1
# The way a fingerprint is made: changed by hand when that changes, so every stamp goes stale with it.
RUNNER = "stamp-1"
COMMENT = "What this output was built from (scripts/buildstamp.py): written by its build, checked before it is packed."
VERSION_PREFIX = b"pp-version="  # src/core/version.h PP_VERSION_PREFIX
# The host's own files (Finder's .DS_Store): never an input or an output, wherever the menu walks a folder it checks or
# packs (PaperPlane's tools/locks.py HOST_FILES, the same name).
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
        # pp-menu and the theme converter, ppthemec (tools/themec, with the vendored decoders in third_party/): one
        # build makes both.
        # The scraper, pp-scrape, too: its developer key's file (scripts/ss_key.py state: there or not, its size and
        # time, never its contents) is part of what it is built from, so a key added or changed is a new build.
        "menu": {"paths": ["out/device/pp-menu", "out/device-h700/pp-menu", "out/device/ppthemec", "out/device-h700/ppthemec",
                           "out/device/pp-scrape", "out/device-h700/pp-scrape",
                           "out/device/pp-raproxy", "out/device-h700/pp-raproxy",
                           "out/device/pp-romm", "out/device-h700/pp-romm"],
                 "inputs": SRC + ["tools/themec", "third_party", "scripts/build_menu.sh", "scripts/sdk_env.sh", "scripts/ss_key.py"],
                 "sdk": ("musl", "menu"), "version": True, "ss_key": True, "build": "sh scripts/build_menu.sh"},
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
            "inputs": SRC + ["third_party/lz4", "scripts/build_media.sh", "scripts/build_media_inner.sh", "scripts/sdk_env.sh"],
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


# The version's command: the commit's hash (12 digits) and -dirty; --exclude='*' matches every tag, so none is named.
# The build scripts and the Makefile run the same.
DESCRIBE = ("describe", "--always", "--dirty", "--exclude=*", "--abbrev=12")
_version = None


def version():
    """The version a build here embeds: PP_VERSION, otherwise the tree's DESCRIBE (the build scripts')."""
    global _version
    if os.environ.get("PP_VERSION"):
        return os.environ["PP_VERSION"]
    if _version is None:
        r = subprocess.run(["git", "-C", ROOT, *DESCRIBE], capture_output=True, text=True)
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


# The carousel themes a build may leave out (scripts/build_previews.py OPTIONAL), each with its --no-<word> option.
CAROUSEL = ("art-book-next", "pixel")


def key_doc(name, without=()):
    """What the output is built from, as a document; its SHA-256 (key_of) is the output's fingerprint. without: the
    carousel themes the previews leave out."""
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
        doc["themes_without"] = sorted(set(without))
    if spec.get("version"):
        doc["version"] = version()
    if spec.get("ss_key"):
        doc["ss_key"] = ss_key_state()
    return doc


def ss_key_state():
    """scripts/ss_key.py's state of the scraper's key file (whether it is there, its size and time; never its contents)."""
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import ss_key
    return ss_key.state()


def key_of(doc):
    return hashlib.sha256(json.dumps(doc, sort_keys=True, separators=(",", ":")).encode()).hexdigest()


def stamp_path(rel):
    return os.path.join(ROOT, rel + ".stamp")


def pending_path(name):
    return stamp_path(OUTPUTS[name]["paths"][0]) + ".pending"


def build_command(name, without=()):
    cmd = OUTPUTS[name]["build"]
    if OUTPUTS[name].get("previews"):
        cmd += "".join(f" --no-{t}" for t in CAROUSEL if t in without)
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
             "env": "the build's settings", "themes_without": "the themes left out", "runner": "the stamp's format",
             "ss_key": "the scraper's key file"}
    said += [f"{w} changed" for k, w in words.items() if old.get(k) != new.get(k)]
    return "; ".join(said) or "its fingerprint changed"


def stale(name, without=()):
    """[(path, why)] for each path of the output that is not as the tree gives now; empty when current."""
    try:
        doc = key_doc(name, without)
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


def problems(names, without=()):
    """One line for each stale output path: the path, why, and the command that builds it."""
    return [f"{rel}: stale ({why}): {build_command(n, without)}" for n in names
            for rel, why in stale(n, without)]


def _write(path, doc):
    tmp = path + ".tmp"
    with open(tmp, "w") as fh:
        json.dump(doc, fh, indent=1, sort_keys=True)
        fh.write("\n")
    os.replace(tmp, path)


def start(name, without=()):
    """Before a build: the output's stamps removed and its key document kept aside (the build's inputs as they are
    now). A dependency that is stale is removed, so that the build makes it again, and started too."""
    for dep in OUTPUTS[name].get("deps", []):
        if stale(dep):
            for rel in OUTPUTS[dep]["paths"]:
                shutil.rmtree(os.path.join(ROOT, rel), ignore_errors=True)
            start(dep)
    doc = key_doc(name, without)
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


def ensure(chip, without=(), run=subprocess.run):
    """Each stale output of the chip's frontend built again by its command (in the caller's environment, without the
    Docker lock: see above). Returns the problems left (empty when every output is current)."""
    for name in frontend_outputs(chip):
        why = stale(name, without)
        if not why:
            continue
        cmd = build_command(name, without)
        print(f"buildstamp: {why[0][0]}: stale ({why[0][1]}): {cmd}", flush=True)
        if run(["sh", "-c", cmd], cwd=ROOT).returncode != 0:
            return [f"{why[0][0]}: the build failed: {cmd}"]
    return problems(frontend_outputs(chip), without)


# ------------------------------------------------------------------------------------------------- versions ---

def embedded_versions(data):
    """The versions a built file embeds (src/core/version.h), in order of appearance, each once."""
    out = []
    at = data.find(VERSION_PREFIX)
    while at >= 0:
        start_at = at + len(VERSION_PREFIX)
        end = data.find(b"\0", start_at)
        value = data[start_at:end if end >= 0 else len(data)].decode("utf-8", "replace")
        if value not in out:
            out.append(value)
        at = data.find(VERSION_PREFIX, start_at)
    return out


def skew(programs, want=None):
    """programs: [(name, where, bytes)]. A line naming every program and its embedded version when any of them is not
    want (default the tree's version); empty when all are."""
    want = version() if want is None else want
    found = [(n, w, embedded_versions(b)) for n, w, b in programs]
    if all(v == [want] for _n, _w, v in found):
        return []
    return [f"programs built from another tree than this one ({want}): "
            + "; ".join(f"{n} ({w}) {'/'.join(v) if v else 'with no version'}" for n, w, v in found)]


def skew_files(programs, want=None):
    """skew() for [(name, repository path)]."""
    loaded = []
    for name, rel in programs:
        with open(os.path.join(ROOT, rel), "rb") as fh:
            loaded.append((name, rel, fh.read()))
    return skew(loaded, want)


# ------------------------------------------------------------------------------------------- frontend zips ---

# What the packer reads from the tree besides the outputs above: its scripts, the frontend's files, the catalogues, the
# fonts' and the theme's pins and the menu's pinned sources.
PACKER = ["scripts", "frontend", "lang", "fonts", "themes", "third_party"]
PROGRAMS = ("pp-menu", "pp-media", "bin/ppthemec")  # the zip's members built here, each embedding its version


def zip_doc(options, base_pins):
    """What a frontend zip is packed from: options (the packer's: platform, device, no_assets, no_art_book_next,
    no_pixel, no_noncommercial), the fingerprints of the outputs it takes, the packer's inputs, PaperPlane's locks and
    sources for RetroArch and the cores (base_pins: {"pins": ..., "sources": ...}), the version."""
    chip = options["platform"]
    outputs = {}
    for name in frontend_outputs(chip, options.get("no_assets")):
        try:
            outputs[name] = key_of(key_doc(name, themes_without(options)))
        except StampError as exc:
            outputs[name] = f"unknown: {exc}"
    return {"runner": RUNNER, "options": options, "outputs": outputs, "packer": tree(PACKER), "paperplane": base_pins,
            "version": version()}


def themes_without(options):
    """The carousel themes a frontend's options leave out: each one's own option (no_art_book_next, no_pixel), and both
    with no_noncommercial (their art is non-commercial or unresolved)."""
    return tuple(t for t in CAROUSEL if options.get("no_noncommercial") or options.get("no_" + t.replace("-", "_")))


def write_zip_stamp(zip_path, doc):
    rel = os.path.relpath(zip_path, ROOT)
    _write(zip_path + ".stamp", {"format": FORMAT, "of": rel, "comment": COMMENT, "key": key_of(doc),
                                 "sha256": sha256_file(zip_path), "inputs": doc})


def verify(folder, base_pins_of=None):
    """The problems of a frontend folder: its zip not the one stamped, packed from inputs the tree no longer gives, or
    holding programs whose versions are not the tree's."""
    spec_path = os.path.join(folder, "frontend.json")
    try:
        with open(spec_path) as fh:
            spec = json.load(fh)
        zip_path = os.path.join(folder, spec["release"]["cache_path"])
    except (OSError, ValueError, KeyError, TypeError):
        return [f"{spec_path}: missing or not a frontend's"]
    stamp = _read(zip_path + ".stamp")
    if stamp is None or not isinstance(stamp["inputs"].get("options"), dict):
        return [f"{zip_path}: no stamp (packed without the build check): {_rebuild(None)}"]
    options = stamp["inputs"]["options"]
    if not os.path.isfile(zip_path) or sha256_file(zip_path) != stamp.get("sha256"):
        return [f"{zip_path}: not the zip stamped: {_rebuild(options)}"]
    if base_pins_of is None:
        base_pins_of = _base_pins
    try:
        now = zip_doc(options, base_pins_of(options["platform"]))
    except Exception as exc:  # a tree that cannot say what it would pack is not current
        return [f"{zip_path}: cannot be checked: {exc}"]
    out = []
    if key_of(now) != stamp.get("key"):
        out.append(f"{zip_path}: stale ({_zip_changed(stamp['inputs'], now)}): {_rebuild(options)}")
    with zipfile.ZipFile(zip_path) as z:
        names = set(z.namelist())
        members = [(n, f"{os.path.basename(zip_path)}:{n}", z.read(n)) for n in PROGRAMS if n in names]
    out += [f"{line}: {_rebuild(options)}" for line in skew(members)]
    return out


def _zip_changed(old, new):
    said = [n for n in sorted(set(old.get("outputs", {})) | set(new["outputs"]))
            if old.get("outputs", {}).get(n) != new["outputs"].get(n)]
    parts = [f"{', '.join(said)} changed"] if said else []
    if old.get("packer") != new["packer"]:
        diff = sorted(k for k in set(old.get("packer", {})) | set(new["packer"])
                      if old.get("packer", {}).get(k) != new["packer"].get(k))
        parts.append(", ".join(diff[:3]) + (f" and {len(diff) - 3} more" if len(diff) > 3 else "") + " changed")
    if old.get("paperplane") != new["paperplane"]:
        parts.append("PaperPlane's locks or sources for RetroArch and the cores changed")
    if old.get("version") != new["version"]:
        parts.append(f"version {old.get('version')} -> {new['version']}")
    return "; ".join(parts) or "its fingerprint changed"


def _rebuild(options):
    if not options:
        return "pack it again: PLATFORM=<chip> [DEVICE=<model>] sh scripts/frontend.sh build none"
    env = f"PLATFORM={options['platform']}" + (f" DEVICE={options['device']}" if options.get("device") else "")
    return f"pack it again: {env} sh scripts/frontend.sh build none"


def _base_pins(chip):
    sys.path.insert(0, os.path.join(ROOT, "scripts"))
    import stage_packages
    try:
        return {"pins": stage_packages.pins(chip), "sources": stage_packages.sources(chip)}
    except stage_packages.StageError as exc:
        raise StampError(str(exc))


# ---------------------------------------------------------------------------------------------------- main ---

def main(argv=None):
    ap = argparse.ArgumentParser(prog="buildstamp.py", description=__doc__.split("\n\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    def no_theme(p):
        for t in CAROUSEL:
            p.add_argument(f"--no-{t}", action="append_const", const=t, dest="without")
    for cmd in ("start", "done"):
        p = sub.add_parser(cmd)
        p.add_argument("name", choices=sorted(OUTPUTS))
        no_theme(p)
    p = sub.add_parser("check")
    no_theme(p)
    p.add_argument("names", nargs="+", choices=sorted(OUTPUTS))
    p = sub.add_parser("ensure")
    p.add_argument("--platform", choices=CHIPS, required=True)
    no_theme(p)
    p = sub.add_parser("verify")
    p.add_argument("folder")
    args = ap.parse_args(argv)
    try:
        if args.cmd == "start":
            start(args.name, tuple(args.without or ()))
            return 0
        if args.cmd == "done":
            done(args.name)
            return 0
        if args.cmd == "check":
            bad = problems(args.names, tuple(args.without or ()))
        elif args.cmd == "ensure":
            bad = ensure(args.platform, tuple(args.without or ()))
        else:
            bad = verify(os.path.abspath(args.folder))
            if not bad:
                print(f"buildstamp: {args.folder}: current (version {version()})")
    except StampError as exc:
        bad = [str(exc)]
    for line in bad:
        print(f"buildstamp: {line}", file=sys.stderr)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
