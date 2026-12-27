#!/usr/bin/python3 -I
# SPDX-License-Identifier: GPL-3.0-or-later
# PaperPlane menu: Settings > Install PICO-8 (src/features/pico8.c).
#
# Puts PICO-8's own program into Roms/pico8 on the card, from the Raspberry Pi zip its owner downloaded and copied
# there. PICO-8 is not free: nothing of it is in the image, and this downloads nothing.
#
#   pico8-install.py PICO8_FOLDER
#
# Every zip in the folder is tried, whatever its name, until one is the Raspberry Pi PICO-8's: the newest version first
# where their names say it. From it, whatever folder in it holds them: pico8_64 (the 64-bit program), pico8.dat and
# license.txt. Splore.p8, the list's entry that opens Splore, is made beside them when it is not there. All are written
# whole under other names, then renamed, the program last: a zip that turns out damaged changes nothing, and the menu
# takes PICO-8 as installed once pico8_64 and pico8.dat are there. The zips are left as they are.
#
# Exit codes, for the menu's message: 0 installed, 3 none of the zips is PICO-8's for the Raspberry Pi, or it is
# damaged, 4 not enough room on the card, 1 anything else.
import errno
import os
import re
import shutil
import sys
import zipfile

EXIT_OK, EXIT_OTHER, EXIT_ZIP, EXIT_SPACE = 0, 1, 3, 4
PROGRAM, DATA, LICENCE, SPLORE = "pico8_64", "pico8.dat", "license.txt", "Splore.p8"
PART = ".pico8-install."  # and the file's name
CHUNK = 256 * 1024
SPARE = 1 << 20
FILE_MAX = 256 << 20  # far above any of the three; a zip that says more is not PICO-8's
# What fake-08 shows if PICO-8 is taken off the card again: the menu opens Splore only with PICO-8 there.
SPLORE_CART = """pico-8 cartridge // http://www.pico-8.com
version 41
__lua__
-- paperplane: this entry opens splore in pico-8
cls()
print("splore needs pico-8", 26, 54, 7)
print("settings > apps > install pico-8", 0, 66, 6)
function _update() end
"""


class Failed(Exception):
    def __init__(self, code, why):
        super().__init__(why)
        self.code = code


def members(z):
    """The three files' entries, by name: the shortest path where the zip has several."""
    found = {}
    for info in sorted(z.infolist(), key=lambda i: len(i.filename)):
        name = info.filename.rsplit("/", 1)[-1]
        if name in (PROGRAM, DATA, LICENCE) and not info.is_dir():
            found.setdefault(name, info)
    for name in (PROGRAM, DATA):
        if name not in found:
            raise Failed(EXIT_ZIP, f"zip: no {name}")
    for name, info in found.items():
        if info.flag_bits & 1 or not 0 < info.file_size <= FILE_MAX:
            raise Failed(EXIT_ZIP, f"zip: {name}: encrypted, empty or too big")
    return found


def is_arm64(z, info):
    with z.open(info) as fh:
        head = fh.read(20)
    return len(head) == 20 and head[:5] == b"\x7fELF\x02" and head[18:20] == b"\xb7\x00"


def zips(folder):
    """The folder's zips, the highest numbers in a name first (0.2.10 before 0.2.7)."""
    def key(name):
        return [(1, int(t), "") if t.isdecimal() else (0, 0, t) for t in re.findall(r"[0-9]+|[^0-9]+", name.lower())]
    return sorted((n for n in os.listdir(folder) if n.lower().endswith(".zip") and n[0] != "." and
                   os.path.isfile(os.path.join(folder, n))), key=key, reverse=True)


def put(folder, name, write):
    """name written whole and synced on the card, under its other name (PART)."""
    part = os.path.join(folder, PART + name)
    with open(part, "wb") as out:
        write(out)
        out.flush()
        os.fsync(out.fileno())
    os.chmod(part, 0o755 if name == PROGRAM else 0o644)


def clean(folder):
    for name in (LICENCE, DATA, SPLORE, PROGRAM):
        try:
            os.unlink(os.path.join(folder, PART + name))
        except OSError:
            pass


def install(path, folder):
    with zipfile.ZipFile(path) as z:
        found = members(z)
        if not is_arm64(z, found[PROGRAM]):
            raise Failed(EXIT_ZIP, f"zip: {PROGRAM} is not a 64-bit ARM program")
        need = sum(i.file_size for i in found.values()) + SPARE
        free = shutil.disk_usage(folder).free
        if free < need:
            raise Failed(EXIT_SPACE, f"{free} bytes free on the card, {need} needed")
        names = [n for n in (LICENCE, DATA) if n in found]
        for name in names + [PROGRAM]:
            with z.open(found[name]) as src:  # read to its end: zipfile checks its CRC there
                put(folder, name, lambda out: shutil.copyfileobj(src, out, CHUNK))
            print(f"{name}: {found[name].file_size} bytes", flush=True)
    if not os.path.exists(os.path.join(folder, SPLORE)):
        put(folder, SPLORE, lambda out: out.write(SPLORE_CART.encode("ascii")))
        names.append(SPLORE)
    for name in names + [PROGRAM]:
        os.replace(os.path.join(folder, PART + name), os.path.join(folder, name))
    os.sync()


def try_zip(name, folder):
    try:
        install(os.path.join(folder, name), folder)
    except Failed as exc:
        code, why = exc.code, exc
    except OSError as exc:  # without a number: the unpacker's word for damaged data
        code, why = {errno.ENOSPC: EXIT_SPACE, None: EXIT_ZIP}.get(exc.errno, EXIT_OTHER), exc
    except Exception as exc:  # what zipfile raises for a damaged one: BadZipFile, zlib.error, struct.error and more
        code, why = EXIT_ZIP, exc
    else:
        print(f"installed PICO-8 from {name!a}", flush=True)
        return EXIT_OK
    finally:
        clean(folder)
    print(f"{name!a}: {type(why).__name__}: {why}", file=sys.stderr, flush=True)
    return code


def main(argv):
    if len(argv) != 2:
        print("usage: pico8-install.py PICO8_FOLDER", file=sys.stderr)
        return EXIT_OTHER
    try:
        names = zips(argv[1])
    except OSError as exc:
        print(f"failed: {exc}", file=sys.stderr, flush=True)
        return EXIT_OTHER
    failed = EXIT_ZIP
    for name in names:
        code = try_zip(name, argv[1])
        if code in (EXIT_OK, EXIT_SPACE):  # with too little room no other one fits either
            return code
        if code == EXIT_OTHER:
            failed = code
    print(f"failed: PICO-8 for the Raspberry Pi installed from none of {len(names)} zips", file=sys.stderr, flush=True)
    return failed


if __name__ == "__main__":
    sys.exit(main(sys.argv))
