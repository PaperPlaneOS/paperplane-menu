"""The systems each chip ships, read from the menu's own source, for the scripts and tests that depend on
the set of systems (src/core/systems.h: one list per chip; src/core/systems.c: the one table of every system).
Read as text, nothing compiled. Import it with this folder on sys.path.

  chip_systems("rk3326")  the folders of that chip's list, in its order on screen
  system_cores()          {folder: core file name} for every row of the table that has a core
  chip_cores("h700")      the core files that chip's systems use, each once, in list order
  core_less()             the rows with no core (NULL): Ports, whose entries are scripts (src/features/ports.h)
  system_ext()            {folder: its first file extension} for every row of the table
"""
import os
import re

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CHIPS = ("rk3326", "h700")  # Makefile PLATFORM rk3326; h700


def _read(rel):
    with open(os.path.join(ROOT, rel)) as fh:
        return fh.read()


def chip_systems(chip):
    """src/core/systems.h's PP_SYSTEMS_<CHIP>(X): its X(<folder>) items, continuation lines included."""
    text = _read(os.path.join("src", "core", "systems.h")).replace("\\\n", " ")
    m = re.search(r"^#define PP_SYSTEMS_%s\(X\)(.*)$" % chip.upper(), text, re.M)
    if not m:
        raise SystemExit(f"src/core/systems.h: no list for chip {chip}")
    return re.findall(r"X\((\w+)\)", m.group(1))


def _rows():
    """src/core/systems.c's rows: #define PP_SYS_<folder> { "<folder>", "<title>", "<core>" or NULL, ..."""
    rows = re.findall(r'^#define PP_SYS_(\w+)\s+\{ "(\w+)",\s+"[^"]*",\s+(?:"([^"]+)"|(NULL))', _read(os.path.join("src", "core", "systems.c")), re.M)
    out = {}
    for name, folder, core, null in rows:
        if name != folder:
            raise SystemExit(f"src/core/systems.c: PP_SYS_{name} is the row of {folder}")
        out[folder] = None if null else core
    return out


def system_cores():
    return {folder: core for folder, core in _rows().items() if core is not None}


def core_less():
    return [folder for folder, core in _rows().items() if core is None]


def chip_cores(chip):
    cores, out, none = system_cores(), [], core_less()
    for s in chip_systems(chip):
        if s in none:
            continue
        if s not in cores:
            raise SystemExit(f"src/core/systems.h: {s} in the {chip} list has no row in src/core/systems.c")
        if cores[s] not in out:
            out.append(cores[s])
    return out


def system_ext():
    """{folder: the first extension of its row's list}: an ex_<name> array, or a list written in the row."""
    text = _read(os.path.join("src", "core", "systems.c")).replace("\\\n", " ")
    arrays = dict(re.findall(r'static const char \*const (ex_\w+)\[\]\s*=\s*\{\s*"([^"]+)"', text))
    out = {}
    for folder, rest in re.findall(r'^#define PP_SYS_\w+\s+\{ "(\w+)",(.*)$', text, re.M):
        m = re.search(r'\b(ex_\w+)\b', rest)
        if m and m.group(1) in arrays:
            out[folder] = arrays[m.group(1)]
            continue
        m = re.search(r'\(const char \*const\[\]\)\{[^}]*?"([^"]+)"', rest)
        if not m:
            raise SystemExit(f"src/core/systems.c: no extension found for {folder}")
        out[folder] = m.group(1)
    return out
