#!/usr/bin/env python3
"""The checks of a chip's frontend folder (scripts/make_frontend.py; one shape for every chip). Everything is read as
data: nothing here runs a target binary.

  python3 -I tests/check_frontend.py [--folder FOLDER] IMAGE ROOTFS
      An image and the builder's staged root (scripts/frontend.sh check): the root's frontend is the packed one
      (FOLDER, default out/frontend-rk3326), start.sh's interpreter is there, and every ELF links against the root's
      own libraries.
  python3 -I tests/check_frontend.py --package [FOLDER] [--ref ROOT]...
      The folder alone against reference roots holding PaperPlane's library set and Mesa at their image paths; by
      default GAMES_LIBS, MESA_INSTALL and GLVND_DIR's root/ (REFS; with none of them and no --ref, it stops).

The ELF rules are those of PaperPlane's builder for a frontend with games: every ELF is 64-bit AArch64; pp-menu,
pp-media, the theme converter bin/ppthemec, the scraper bin/pp-scrape, bin/pp-raproxy and bin/pp-romm are static; a dynamic one names /lib/ld-linux-aarch64.so.1 if it names an interpreter, has no RUNPATH or
RPATH (empty entries: a warning), and finds every DT_NEEDED, transitively, on the root's glibc default path, not in the
frontend's folder; every symbol version it needs is defined by the library that resolves it, and every undefined
symbol that is not weak is defined in its load scope (a core's includes RetroArch's). The folder holds no libraries,
Mesa or kernel modules. Exits 0 when every check passes, 1 with the reasons otherwise."""
import hashlib
import io
import json
import os
import struct
import sys
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FOLDER = os.path.join(ROOT, "out", "frontend-rk3326")
# One library set and Mesa for every chip's root (packages/debian-sets/games-*.json and packages/mesa/pins.json in
# PaperPlane). PaperPlane's Mesa is built with glvnd: RetroArch's and the cores' libEGL.so.1 and libGLESv2.so.2 are
# glvnd's, a set of their own in PaperPlane (packages/debian-sets/games-glvnd.json).
REFS = [p for p in (os.environ.get("GAMES_LIBS"), os.environ.get("MESA_INSTALL"),
                    os.environ.get("GLVND_DIR") and os.path.join(os.environ["GLVND_DIR"], "root")) if p]
LIB_DIRS = ("lib/aarch64-linux-gnu", "usr/lib/aarch64-linux-gnu", "lib", "usr/lib")
INTERP = "/lib/ld-linux-aarch64.so.1"
EXECUTABLE = ("pp-menu", "pp-media", "bin/ppthemec", "bin/pp-scrape", "bin/pp-raproxy", "bin/pp-romm", "retroarch", "ppsspp-standalone/PPSSPPSDL")  # and standalone PPSSPP (make_frontend.py)

PT_LOAD, PT_DYNAMIC, PT_INTERP = 1, 2, 3
DT_NEEDED, DT_STRTAB, DT_SONAME, DT_RPATH, DT_RUNPATH = 1, 5, 14, 15, 29
DT_VERDEF, DT_VERDEFNUM, DT_VERNEED, DT_VERNEEDNUM = 0x6ffffffc, 0x6ffffffd, 0x6ffffffe, 0x6fffffff


def sha(data):
    return hashlib.sha256(data).hexdigest()


class Elf:
    """The fields the rules need: from the program headers and the dynamic segment, and the
    dynamic symbols from .dynsym's section header."""

    def __init__(self, blob):
        self.ok = len(blob) >= 64 and blob[:4] == b"\x7fELF" and blob[4] == 2 and blob[5] == 1
        self.machine = struct.unpack_from("<H", blob, 18)[0] if self.ok else None
        self.interp, self.needed, self.paths, self.soname = None, [], [], None
        self.verneed, self.verdef = {}, set()
        self.defined, self.undefined = set(), {}
        if not self.ok:
            return
        phoff, = struct.unpack_from("<Q", blob, 32)
        phentsize, phnum = struct.unpack_from("<HH", blob, 54)
        dynamic, loads = None, []
        for i in range(phnum):
            p_type, = struct.unpack_from("<I", blob, phoff + i * phentsize)
            off, vaddr, _pa, filesz = struct.unpack_from("<QQQQ", blob, phoff + i * phentsize + 8)
            if p_type == PT_INTERP:
                self.interp = blob[off:off + filesz].rstrip(b"\0").decode()
            elif p_type == PT_DYNAMIC:
                dynamic = (off, filesz)
            elif p_type == PT_LOAD:
                loads.append((vaddr, off, filesz))
        if dynamic:
            def at(addr):
                for vaddr, off, size in loads:
                    if vaddr <= addr < vaddr + size:
                        return addr - vaddr + off
                raise ValueError(hex(addr))
            tags, entries = {}, []
            for pos in range(dynamic[0], dynamic[0] + dynamic[1], 16):
                tag, val = struct.unpack_from("<qQ", blob, pos)
                if tag == 0:
                    break
                tags.setdefault(tag, val)
                entries.append((tag, val))
            strtab = at(tags[DT_STRTAB])

            def s(o):
                return blob[strtab + o:blob.index(b"\0", strtab + o)].decode()
            self.needed = [s(v) for t, v in entries if t == DT_NEEDED]
            self.paths = [s(v) for t, v in entries if t in (DT_RPATH, DT_RUNPATH)]
            self.soname = s(tags[DT_SONAME]) if DT_SONAME in tags else None
            if DT_VERNEED in tags:
                pos = at(tags[DT_VERNEED])
                for _ in range(tags.get(DT_VERNEEDNUM, 0)):
                    _v, cnt, file_off, aux, nxt = struct.unpack_from("<HHIII", blob, pos)
                    a = pos + aux
                    for _ in range(cnt):
                        _h, _f, _o, name, anext = struct.unpack_from("<IHHII", blob, a)
                        self.verneed.setdefault(s(file_off), set()).add(s(name))
                        a += anext
                    if not nxt:
                        break
                    pos += nxt
            if DT_VERDEF in tags:
                pos = at(tags[DT_VERDEF])
                for _ in range(tags.get(DT_VERDEFNUM, 0)):
                    _v, _f, _ndx, _cnt, _h, aux, nxt = struct.unpack_from("<HHHHIII", blob, pos)
                    name, = struct.unpack_from("<I", blob, pos + aux)
                    self.verdef.add(s(name))
                    if not nxt:
                        break
                    pos += nxt
        shoff, = struct.unpack_from("<Q", blob, 40)
        shentsize, shnum = struct.unpack_from("<HH", blob, 58)
        for i in range(shnum if shoff else 0):
            sh = struct.unpack_from("<IIQQQQIIQQ", blob, shoff + i * shentsize)
            if sh[1] != 11:  # SHT_DYNSYM
                continue
            off, size, link = sh[4], sh[5], sh[6]
            stroff = struct.unpack_from("<IIQQQQIIQQ", blob, shoff + link * shentsize)[4]
            for pos in range(off + 24, off + size, 24):
                name_off, info, _other, shndx = struct.unpack_from("<IBBH", blob, pos)
                name = blob[stroff + name_off:blob.index(b"\0", stroff + name_off)].decode("utf-8", "replace")
                if not name:
                    continue
                if shndx == 0:
                    self.undefined[name] = info >> 4  # 2: weak
                else:
                    self.defined.add(name)


class Libraries:
    """Libraries by soname in the roots, at glibc's default path. A link is followed inside its
    root (an absolute target is read from the same root)."""

    def __init__(self, roots):
        self.roots, self.cache = roots, {}

    @staticmethod
    def resolve(root, rel):
        for _ in range(16):
            path = os.path.join(root, rel)
            if not os.path.islink(path):
                return path if os.path.isfile(path) else None
            target = os.readlink(path)
            rel = target.lstrip("/") if target.startswith("/") else os.path.normpath(os.path.join(os.path.dirname(rel), target))
        return None

    def find(self, soname):
        if soname not in self.cache:
            self.cache[soname] = None
            for root in self.roots:
                for d in LIB_DIRS:
                    path = self.resolve(root, os.path.join(d, soname))
                    if path:
                        with open(path, "rb") as fh:
                            self.cache[soname] = (path, Elf(fh.read()))
                        break
                if self.cache[soname]:
                    break
        return self.cache[soname]

    def exists(self, abspath):
        return any(self.resolve(root, abspath.lstrip("/")) for root in self.roots)


def closure(elf, libs, problems, who):
    """{soname: Elf or None} of everything elf needs, transitively; what is missing goes to problems."""
    out, pending = {}, [(who, elf)]
    while pending:
        owner, e = pending.pop(0)
        for lib in e.needed:
            if lib in out:
                continue
            found = libs.find(lib)
            if not found:
                problems.append(f"{who}: {lib} (needed by {owner}) is in no library folder of the roots")
                out[lib] = None
                continue
            path, parsed = found
            if not parsed.ok or parsed.machine != 183:
                problems.append(f"{who}: {lib} at {path} is not AArch64")
                out[lib] = None
                continue
            out[lib] = parsed
            pending.append((lib, parsed))
    return out


def check_elfs(blobs, libs, problems, warnings):
    """blobs: {name in the frontend folder: bytes}. Every rule above, for every ELF among them."""
    elfs = {}
    for name, data in sorted(blobs.items()):
        if data[:4] != b"\x7fELF":
            continue
        e = Elf(data)
        if not e.ok or e.machine != 183:
            problems.append(f"{name}: not a 64-bit AArch64 ELF")
            continue
        elfs[name] = e
    for static in ("pp-menu", "pp-media", "bin/ppthemec", "bin/pp-scrape", "bin/pp-raproxy", "bin/pp-romm"):
        if static in elfs and (elfs[static].interp or elfs[static].needed):
            problems.append(f"{static}: not static")
    scopes = {}
    for name, e in elfs.items():
        if not e.needed and not e.interp:
            continue
        if e.interp and e.interp != INTERP:
            problems.append(f"{name}: interpreter {e.interp}, not {INTERP}")
        if e.interp and not libs.exists(e.interp):
            problems.append(f"{name}: its interpreter {e.interp} is in no root")
        for p in e.paths:
            if any(p.split(":")):
                problems.append(f"{name}: RUNPATH/RPATH {p}")
            else:
                warnings.append(f"{name}: RUNPATH/RPATH of empty entries only ({p!r}): glibc reads them as the current folder")
        scopes[name] = closure(e, libs, problems, name)
    for name, scope in scopes.items():
        e = elfs[name]
        own = [(name, e)] + [(k, v) for k, v in scope.items() if v]
        for obj_name, obj in own:
            for lib, versions in obj.verneed.items():
                target = scope.get(lib)
                if target is None:
                    continue
                missing = versions - target.verdef
                if missing:
                    problems.append(f"{name}: {obj_name} needs {', '.join(sorted(missing))} from {lib}, which does not define it")
        # The load scope: the object, its libraries and, for a core, RetroArch and RetroArch's.
        objs = [o for _, o in own]
        if name.startswith("cores/") and "retroarch" in elfs:
            objs += [elfs["retroarch"]] + [v for v in scopes.get("retroarch", {}).values() if v]
        defined = set().union(*(o.defined for o in objs))
        undef = sorted(sym for sym, bind in e.undefined.items() if bind != 2 and sym not in defined)
        if undef:
            problems.append(f"{name}: {len(undef)} undefined symbol(s) in no library of its scope: {', '.join(undef[:8])}")
    return elfs


def package(folder, refs):
    problems, warnings = [], []
    with open(os.path.join(folder, "frontend.json")) as fh:
        spec = json.load(fh)
    with open(os.path.join(folder, spec["release"]["cache_path"]), "rb") as fh:
        zdata = fh.read()
    if sha(zdata) != spec["release"]["sha256"]:
        problems.append("the zip is not the one frontend.json names")
    blobs = {}
    with zipfile.ZipFile(io.BytesIO(zdata)) as z:
        if z.namelist() != [spec["zip_prefix"] + f for f in spec["files"]]:
            problems.append("the zip's files are not frontend.json's list")
        for rel in spec["files"]:
            info = z.getinfo(spec["zip_prefix"] + rel)
            mode = (info.external_attr >> 16) & 0o777
            if mode != (0o755 if rel in EXECUTABLE else 0o644):
                problems.append(f"{rel}: mode {oct(mode)} in the zip")
            blobs[rel] = z.read(info)
    overlay = os.path.join(folder, spec["overlay"])
    for base, _dirs, files in os.walk(overlay):
        for n in files:
            with open(os.path.join(base, n), "rb") as fh:
                blobs["overlay/" + os.path.relpath(os.path.join(base, n), overlay)] = fh.read()
    for rel in ("pp-menu", "pp-media", "retroarch", "retroarch-defaults.cfg"):
        if rel not in spec["files"]:
            problems.append(f"{rel}: not in the package")
    if not any(f.startswith("cores/") for f in spec["files"]):
        problems.append("no cores in the package")
    for rel in list(spec["files"]) + [k[len("overlay/"):] for k in blobs if k.startswith("overlay/")]:
        base = os.path.basename(rel)
        if rel.startswith(("ml/", "lib/", "mesa/")) or ".so" in base and not rel.startswith("cores/") or base.endswith(".ko"):
            problems.append(f"{rel}: a library, Mesa or a kernel module in the frontend (PaperPlane's)")
    if spec.get("ports") is not True:
        problems.append('frontend.json: "ports" is not true')
    for r in refs:
        if not os.path.isdir(r):
            problems.append(f"{r}: no such reference root")
    elfs = check_elfs(blobs, Libraries(refs), problems, warnings)
    return problems, warnings, spec, elfs


def image(image_path, rootfs, folder=FOLDER):
    problems, warnings = [], []
    if not os.path.isfile(image_path) or os.path.getsize(image_path) == 0:
        problems.append(f"{image_path}: no image")
    with open(os.path.join(folder, "frontend.json")) as fh:
        spec = json.load(fh)
    home = os.path.join(rootfs, spec["root_path"].lstrip("/"))
    blobs = {}
    with zipfile.ZipFile(os.path.join(folder, spec["release"]["cache_path"])) as z:
        for rel in spec["files"]:
            path = os.path.join(home, rel)
            if not os.path.isfile(path):
                problems.append(f"{rel}: not on the root")
                continue
            with open(path, "rb") as fh:
                data = fh.read()
            if sha(data) != sha(z.read(spec["zip_prefix"] + rel)):
                problems.append(f"{rel}: not the packed file")
            if rel in EXECUTABLE and not os.access(path, os.X_OK):
                problems.append(f"{rel}: not executable")
            blobs[rel] = data
    overlay = os.path.join(folder, spec["overlay"])
    for base, _dirs, files in os.walk(overlay):
        for name in files:
            rel = os.path.relpath(os.path.join(base, name), overlay)
            path = os.path.join(rootfs, rel)
            if not os.path.isfile(path):
                problems.append(f"/{rel}: not on the root")
                continue
            with open(path, "rb") as a, open(os.path.join(base, name), "rb") as b:
                if a.read() != b.read():
                    problems.append(f"/{rel}: not the overlay's")
    start = os.path.join(home, "start.sh")
    if os.path.isfile(start) and not os.access(start, os.X_OK):
        problems.append("start.sh: not executable")
    # Its interpreter must be on the root: /bin/busybox-boot (the H700's small BusyBox, the RK3326's link to the full one).
    if os.path.isfile(start):
        with open(start, "rb") as fh:
            first = fh.readline().decode("utf-8", "replace").strip()
        interp = first[2:].split()[0] if first.startswith("#!") and len(first) > 2 else ""
        if not interp:
            problems.append("start.sh: no #! line")
        elif not os.path.isfile(os.path.join(rootfs, interp.lstrip("/"))):
            problems.append(f"start.sh: its interpreter {interp} is not on the root")
    # The frontend's dynamic ELFs against the root's own libraries.
    if any(b[:4] == b"\x7fELF" and Elf(b).needed for b in blobs.values()):
        check_elfs(blobs, Libraries([rootfs]), problems, warnings)
    return problems, warnings


def main(argv):
    if len(argv) >= 2 and argv[1] == "--package":
        args, refs, folder = argv[2:], [], FOLDER
        while args:
            if args[0] == "--ref" and len(args) > 1:
                refs.append(args[1])
                args = args[2:]
            elif not args[0].startswith("-"):
                folder = args[0]
                args = args[1:]
            else:
                sys.stderr.write("usage: check_frontend.py --package [FOLDER] [--ref ROOT]...\n")
                return 2
        if not (refs or len(REFS) == 3):
            sys.stderr.write("check_frontend.py --package: set GAMES_LIBS, MESA_INSTALL and GLVND_DIR, or give --ref "
                             "(README.md, \"Build\")\n")
            return 2
        problems, warnings, spec, elfs = package(folder, refs or REFS)
        dynamic = [n for n, e in elfs.items() if e.needed]
        print(f"check_frontend: {len(spec['files'])} packed files, {len(elfs)} ELF ({len(dynamic)} dynamic), "
              f"references {', '.join(refs or REFS)}")
    elif len(argv) == 5 and argv[1] == "--folder":
        problems, warnings = image(argv[3], argv[4], argv[2])
    elif len(argv) == 3:
        problems, warnings = image(argv[1], argv[2])
    else:
        sys.stderr.write("usage: check_frontend.py [--folder FOLDER] IMAGE ROOTFS | --package [FOLDER] [--ref ROOT]...\n")
        return 2
    for w in warnings:
        print("check_frontend: warning:", w)
    for p in problems:
        print("check_frontend:", p)
    print("check_frontend:", "ok" if not problems else f"{len(problems)} problem(s)")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
