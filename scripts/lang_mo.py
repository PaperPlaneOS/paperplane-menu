#!/usr/bin/env python3
"""The menu's catalogues: lang/<code>.po read, checked against lang/menu.pot, and written as GNU MO files (little-endian,
revision 0, no hash table) for src/core/lang.c. Run with python3 -I:

  python3 -I scripts/lang_mo.py --check            every catalogue against the template (below); exit 1 on a fault
  python3 -I scripts/lang_mo.py lang/es.po OUT.mo  one catalogue, checked, written to OUT.mo

The checks: every template entry is translated in every catalogue (not empty, not fuzzy) and no catalogue has an entry
the template lacks; each translation keeps its English text's printf conversions (same kinds, same arguments, in order
or numbered); plural entries have the language's number of forms; each header's Plural-Forms is the menu's rule
(LANGS). make_frontend.py packs the catalogues with mo_bytes."""
import os
import re
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LANG_DIR = os.path.join(ROOT, "lang")
POT = os.path.join(LANG_DIR, "menu.pot")
# The catalogues and their plural rules (src/core/lang.c plural_index): English is the key and has none.
LANGS = {"es": "nplurals=2; plural=(n != 1);", "pt": "nplurals=2; plural=(n > 1);", "zh": "nplurals=1; plural=0;"}


class PoError(Exception):
    pass


def unquote(s, where):
    if len(s) < 2 or s[0] != '"' or s[-1] != '"':
        raise PoError(f"{where}: not a quoted string")
    out, i, body = [], 0, s[1:-1]
    while i < len(body):
        c = body[i]
        if c == "\\":
            e = body[i + 1:i + 2]
            m = {"n": "\n", "t": "\t", "r": "\r", "\\": "\\", '"': '"', "a": "\a"}
            if e not in m:
                raise PoError(f"{where}: an unknown escape \\{e}")
            out.append(m[e])
            i += 2
            continue
        if c == '"':
            raise PoError(f"{where}: a bare quote")
        out.append(c)
        i += 1
    return "".join(out)


def parse(path):
    """The entries of a PO file: dicts with msgctxt, msgid, msgid_plural, msgstr (a list), fuzzy, refs, line."""
    with open(path, encoding="utf-8") as fh:
        lines = fh.read().split("\n")
    name = os.path.basename(path)
    entries, cur, field = [], None, None

    def fresh():
        return {"msgctxt": None, "msgid": None, "msgid_plural": None, "msgstr": {}, "fuzzy": False, "refs": [], "line": 0}

    def push(e):
        if e["msgid"] is None:
            raise PoError(f"{name}:{e['line']}: an entry without msgid")
        n = max(e["msgstr"]) + 1 if e["msgstr"] else 0
        e["msgstr"] = [e["msgstr"].get(i, "") for i in range(n)]
        entries.append(e)

    notes = fresh()
    for n, raw in enumerate(lines, 1):
        line = raw.strip()
        where = f"{name}:{n}"
        if not line or line.startswith("#"):
            if cur is not None and cur["msgstr"]:
                push(cur)
                cur, field = None, None
            if line.startswith("#~"):
                raise PoError(f"{where}: an obsolete entry")
            if line.startswith("#,") and "fuzzy" in line:
                notes["fuzzy"] = True
            elif line.startswith("#:"):
                notes["refs"] += line[2:].split()
            continue
        m = re.match(r'(msgctxt|msgid_plural|msgid|msgstr(?:\[(\d+)\])?)\s+(".*")$', line)
        if m:
            kw, idx, val = m.group(1), m.group(2), unquote(m.group(3), where)
            if kw in ("msgctxt", "msgid") and cur is not None and cur["msgstr"]:
                push(cur)
                cur = None
            if cur is None:
                cur, notes = notes, fresh()
                cur["line"] = n
            if kw.startswith("msgstr"):
                field = ("msgstr", int(idx) if idx is not None else 0)
                cur["msgstr"][field[1]] = val
            else:
                if cur[kw] is not None:
                    raise PoError(f"{where}: {kw} twice in an entry")
                field = (kw, None)
                cur[kw] = val
            continue
        if line.startswith('"') and cur is not None and field is not None:
            val = unquote(line, where)
            if field[0] == "msgstr":
                cur["msgstr"][field[1]] += val
            else:
                cur[field[0]] += val
            continue
        raise PoError(f"{where}: cannot read {line[:40]!r}")
    if cur is not None:
        push(cur)
    seen = set()
    for e in entries:
        key = (e["msgctxt"], e["msgid"])
        if key in seen:
            raise PoError(f"{name}:{e['line']}: {e['msgid']!r} twice")
        seen.add(key)
    return entries


def header(entries):
    for e in entries:
        if e["msgid"] == "" and e["msgctxt"] is None:
            return dict(l.split(":", 1) for l in e["msgstr"][0].split("\n") if ":" in l)
    return {}


CONV = re.compile(r"%(?:(\d+)\$)?([-+ #0']*)(\*|\d+)?(?:\.(\*|\d+))?(hh|h|ll|l|L|j|z|t)?([diouxXfFeEgGaAcspn%])")


def conversions(s):
    """The printf conversions by argument: a list of (length, kind), or None for a form lang.c refuses."""
    out, numbered, n = {}, None, 0
    for m in CONV.finditer(s):
        pos, _flags, width, prec, length, conv = m.groups()
        if conv == "%":
            continue
        if conv == "n":
            return None
        is_num = pos is not None
        if numbered is not None and numbered != is_num:
            return None
        numbered = is_num
        for star in (width, prec):  # a '*' width or precision: an int argument before the conversion
            if star == "*":
                if is_num:
                    return None
                out[n] = ("", "d")
                n += 1
        at = int(pos) - 1 if is_num else n
        kind = {"i": "d", "o": "u", "x": "u", "X": "u", "F": "f", "e": "f", "E": "f", "g": "f", "G": "f", "a": "f",
                "A": "f"}.get(conv, conv)
        if at < 0 or at >= 8 or at in out:
            return None
        out[at] = (length or "", kind)
        n += 1
    if sorted(out) != list(range(len(out))):
        return None
    return [out[i] for i in range(len(out))]


def check(code, po_entries, pot_entries):
    """The faults of catalogue code against the template: a list of lines."""
    faults = []
    rule = LANGS[code]
    h = header(po_entries)
    if h.get("Plural-Forms", "").strip() != rule:
        faults.append(f"{code}: Plural-Forms is not {rule!r}")
    nforms = int(re.search(r"nplurals=(\d+)", rule).group(1))
    have = {(e["msgctxt"], e["msgid"]): e for e in po_entries if e["msgid"] != "" or e["msgctxt"] is not None}
    want = {(e["msgctxt"], e["msgid"]): e for e in pot_entries if e["msgid"] != "" or e["msgctxt"] is not None}
    for key in want:
        if key not in have:
            faults.append(f"{code}: missing {key[1]!r}" + (f" (context {key[0]!r})" if key[0] else ""))
    for key, e in have.items():
        if key not in want:
            faults.append(f"{code}: not in the template: {key[1]!r}")
            continue
        t = want[key]
        if e["fuzzy"]:
            faults.append(f"{code}: fuzzy: {key[1]!r}")
        if (e["msgid_plural"] or None) != (t["msgid_plural"] or None):
            faults.append(f"{code}: plural form differs from the template: {key[1]!r}")
        forms = e["msgstr"]
        if e["msgid_plural"] and len(forms) != nforms:
            faults.append(f"{code}: {key[1]!r} has {len(forms)} plural forms, want {nforms}")
        if not e["msgid_plural"] and len(forms) != 1:
            faults.append(f"{code}: {key[1]!r} has plural forms")
        for i, s in enumerate(forms):
            if not s:
                faults.append(f"{code}: empty: {key[1]!r}")
                continue
            en = key[1] if not e["msgid_plural"] or i == 0 else e["msgid_plural"]
            ce, cs = conversions(en), conversions(s)
            if ce is None or cs is None or ce != cs:
                faults.append(f"{code}: printf conversions differ: {en!r} -> {s!r}")
    return faults


def mo_bytes(entries):
    """A catalogue's MO file: the header and every translated, non-fuzzy entry, keys in byte order."""
    pairs = []
    for e in entries:
        if e["fuzzy"] or not all(e["msgstr"]) or not e["msgstr"]:
            continue
        key = e["msgid"].encode()
        if e["msgctxt"] is not None:
            key = e["msgctxt"].encode() + b"\x04" + key
        if e["msgid_plural"]:
            key += b"\0" + e["msgid_plural"].encode()
        pairs.append((key, b"\0".join(s.encode() for s in e["msgstr"])))
    pairs.sort(key=lambda p: p[0].split(b"\0")[0])
    n = len(pairs)
    orig_at, tr_at = 28, 28 + 8 * n
    data_at = tr_at + 8 * n
    blob, otab, ttab = bytearray(), [], []
    for k, _ in pairs:
        otab.append((len(k), data_at + len(blob)))
        blob += k + b"\0"
    for _, v in pairs:
        ttab.append((len(v), data_at + len(blob)))
        blob += v + b"\0"
    out = struct.pack("<7I", 0x950412DE, 0, n, orig_at, tr_at, 0, data_at)
    out += b"".join(struct.pack("<2I", *x) for x in otab) + b"".join(struct.pack("<2I", *x) for x in ttab)
    return bytes(out + blob)


def catalogue(code):
    """Catalogue code, checked against the template, as MO bytes. PoError with its faults otherwise."""
    pot = parse(POT)
    po = parse(os.path.join(LANG_DIR, code + ".po"))
    faults = check(code, po, pot)
    if faults:
        raise PoError("\n".join(faults))
    return mo_bytes(po)


def check_all():
    pot = parse(POT)
    faults = []
    for code in LANGS:
        try:
            faults += check(code, parse(os.path.join(LANG_DIR, code + ".po")), pot)
        except (OSError, PoError) as exc:
            faults.append(f"{code}: {exc}")
    return faults


def main():
    if sys.argv[1:] == ["--check"]:
        faults = check_all()
        for f in faults:
            print(f)
        sys.exit(1 if faults else 0)
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    code = os.path.splitext(os.path.basename(sys.argv[1]))[0]
    try:
        pot = parse(POT)
        po = parse(sys.argv[1])
        faults = check(code, po, pot)
    except (OSError, PoError) as exc:
        sys.exit(f"lang_mo: {exc}")
    if faults:
        sys.exit("lang_mo:\n" + "\n".join(faults))
    with open(sys.argv[2], "wb") as fh:
        fh.write(mo_bytes(po))


if __name__ == "__main__":
    main()
