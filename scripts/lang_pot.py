#!/usr/bin/env python3
"""The menu's texts for translation: every string inside a marker of src/core/lang.h (T, N_, TN, TC, NC_) in src/,
written as lang/menu.pot, the template each lang/<code>.po follows. Run with python3 -I:

  python3 -I scripts/lang_pot.py            write lang/menu.pot
  python3 -I scripts/lang_pot.py --check    exit 1 when lang/menu.pot is not what the sources give

Entries are in the order of their first use (by file name, then line), each with the files it is in ("#: file"; no
line numbers, so that the template changes only when a text does). A
marker's arguments are string literals only (adjacent literals join, as in C); anything else is an error."""
import argparse
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "src")
POT = os.path.join(ROOT, "lang", "menu.pot")
# The marker and its arguments: what is a text, what the context, and what a count (TN's third, any expression).
MARKERS = {"T": ("msgid",), "N_": ("msgid",), "TN": ("msgid", "msgid_plural", None), "TC": ("msgctxt", "msgid"),
           "NC_": ("msgctxt", "msgid")}
# lang.h defines the markers: its own lines are not texts.
SKIP = {os.path.join("core", "lang.h")}

ESCAPES = {"n": "\n", "t": "\t", "\\": "\\", '"': '"', "'": "'", "r": "\r", "a": "\a", "0": "\0"}


class PotError(Exception):
    pass


def tokens(text):
    """C tokens with their line: ("str", value), ("id", name), ("p", char). Comments, preprocessor lines and char
    literals are skipped."""
    i, line, n = 0, 1, len(text)
    bol = True
    while i < n:
        c = text[i]
        if c == "\n":
            line += 1
            i += 1
            bol = True
            continue
        if c in " \t\r\f\v":
            i += 1
            continue
        if bol and c == "#":  # a preprocessor line, with its continuations; a #define's body may hold markers
            j, start_line = i, line
            while j < n and text[j] != "\n":
                if text[j] == "\\" and j + 1 < n and text[j + 1] == "\n":
                    j += 2
                    line += 1
                    continue
                if text.startswith("/*", j):  # a comment, possibly over several lines: part of the line
                    k = text.find("*/", j + 2)
                    if k < 0:
                        raise PotError(f"line {line}: an unclosed comment")
                    line += text.count("\n", j, k)
                    j = k + 2
                    continue
                if text.startswith("//", j):
                    while j < n and text[j] != "\n":
                        j += 1
                    break
                j += 1
            body = re.sub(r"/\*.*?\*/", " ", text[i:j], flags=re.S)
            m = re.match(r"#\s*define\s+\w+(\([^)]*\))?", body)
            if m:  # a #define's body: its tokens, at their line
                for t in tokens(body[m.end():].replace("\\\n", " \n")):
                    yield t[0], t[1], start_line + t[2] - 1
            i = j
            continue
        bol = False
        if text.startswith("//", i):
            while i < n and text[i] != "\n":
                i += 1
            continue
        if text.startswith("/*", i):
            j = text.find("*/", i + 2)
            if j < 0:
                raise PotError(f"line {line}: an unclosed comment")
            line += text.count("\n", i, j)
            i = j + 2
            continue
        if c == '"':
            j, out = i + 1, []
            while j < n and text[j] != '"':
                if text[j] == "\n":
                    raise PotError(f"line {line}: a string across lines")
                if text[j] == "\\":
                    e = text[j + 1]
                    if e == "x":
                        m = re.match(r"[0-9a-fA-F]+", text[j + 2:])
                        out.append(chr(int(m.group(), 16)))
                        j += 2 + len(m.group())
                        continue
                    if e == "0" and text[j + 2:j + 3].isdigit():
                        m = re.match(r"[0-7]{1,3}", text[j + 1:])
                        out.append(chr(int(m.group(), 8)))
                        j += 1 + len(m.group())
                        continue
                    out.append(ESCAPES.get(e, e))
                    j += 2
                    continue
                out.append(text[j])
                j += 1
            yield "str", "".join(out), line
            i = j + 1
            continue
        if c == "'":
            j = i + 1
            while j < n and text[j] != "'":
                j += 2 if text[j] == "\\" else 1
            i = j + 1
            continue
        if c.isalpha() or c == "_":
            m = re.match(r"\w+", text[i:])
            yield "id", m.group(), line
            i += len(m.group())
            continue
        yield "p", c, line
        i += 1


def utf8_text(s):
    """A C literal's characters are its bytes (the sources are UTF-8): back to text."""
    try:
        return s.encode("latin-1").decode("utf-8")
    except (UnicodeEncodeError, UnicodeDecodeError):
        return s


def entries_of(path, rel):
    with open(path, encoding="utf-8") as fh:
        text = fh.read().encode("utf-8").decode("latin-1")  # bytes as characters: escapes and UTF-8 alike
    toks = list(tokens(text))
    out = []
    for k, (kind, val, line) in enumerate(toks):
        if kind != "id" or val not in MARKERS or k + 1 >= len(toks) or toks[k + 1][:2] != ("p", "("):
            continue
        if k and toks[k - 1][0] == "p" and toks[k - 1][1] in ".>":  # a member called T
            continue
        if k and toks[k - 1][:2] in (("id", "define"),):
            continue
        # The arguments: split at top-level commas up to the closing parenthesis.
        args, cur, depth, j = [], [], 0, k + 2
        while j < len(toks):
            t = toks[j]
            if t[0] == "p" and t[1] in "([{":
                depth += 1
            elif t[0] == "p" and t[1] in ")]}":
                if depth == 0:
                    break
                depth -= 1
            if t[0] == "p" and t[1] == "," and depth == 0:
                args.append(cur)
                cur = []
            else:
                cur.append(t)
            j += 1
        args.append(cur)
        roles = MARKERS[val]
        if len(args) != len(roles):
            raise PotError(f"{rel}:{line}: {val}() takes {len(roles)} arguments")
        e = {"ref": rel, "line": line}
        for role, arg in zip(roles, args):
            if role is None:
                continue
            if not arg or any(t[0] != "str" for t in arg):
                raise PotError(f"{rel}:{line}: {val}()'s {role} is not a string literal")
            e[role] = utf8_text("".join(t[1] for t in arg))
        out.append(e)
    return out


def extract(src=SRC):
    """Every entry, merged by (msgctxt, msgid): a list of dicts with msgctxt, msgid, msgid_plural, refs."""
    merged = {}
    for d, dirs, names in os.walk(src):
        dirs.sort()
        for name in sorted(names):
            if not name.endswith((".c", ".h")):
                continue
            path = os.path.join(d, name)
            rel = os.path.relpath(path, src)
            if rel in SKIP:
                continue
            try:
                found = entries_of(path, os.path.join("src", rel))
            except PotError as exc:
                raise PotError(f"src/{rel}: {exc}") from None
            for e in found:
                key = (e.get("msgctxt"), e["msgid"])
                if key not in merged:
                    merged[key] = {"msgctxt": e.get("msgctxt"), "msgid": e["msgid"], "msgid_plural": e.get("msgid_plural"),
                                   "refs": []}
                m = merged[key]
                if e.get("msgid_plural") and m["msgid_plural"] and e["msgid_plural"] != m["msgid_plural"]:
                    raise PotError(f"{e['ref']}:{e['line']}: {e['msgid']!r} has two plural forms")
                m["msgid_plural"] = m["msgid_plural"] or e.get("msgid_plural")
                if e["ref"] not in m["refs"]:
                    m["refs"].append(e["ref"])
    for m in merged.values():
        if m["msgid"] == "":
            raise PotError(f"{m['refs'][0]}: an empty text")
    return list(merged.values())


def po_quote(s):
    s = s.replace("\\", "\\\\").replace('"', '\\"').replace("\t", "\\t").replace("\r", "\\r")
    if "\n" in s[:-1]:
        parts = s.split("\n")
        lines = [p + "\\n" for p in parts[:-1]] + ([parts[-1]] if parts[-1] else [])
        return '""\n' + "\n".join(f'"{x}"' for x in lines)
    return '"' + s.replace("\n", "\\n") + '"'


HEADER = """# SPDX-License-Identifier: GPL-3.0-or-later
# The PaperPlane menu's texts.
# Made by scripts/lang_pot.py from src/: do not edit.
msgid ""
msgstr ""
"Content-Type: text/plain; charset=UTF-8\\n"
"Content-Transfer-Encoding: 8bit\\n"
"""


def pot_text(entries):
    out = [HEADER]
    for e in entries:
        out.append("")
        refs = e["refs"]
        for i in range(0, len(refs), 4):
            out.append("#: " + " ".join(refs[i:i + 4]))
        if "%" in e["msgid"] or (e["msgid_plural"] and "%" in e["msgid_plural"]):
            out.append("#, c-format")
        if e["msgctxt"] is not None:
            out.append("msgctxt " + po_quote(e["msgctxt"]))
        out.append("msgid " + po_quote(e["msgid"]))
        if e["msgid_plural"]:
            out.append("msgid_plural " + po_quote(e["msgid_plural"]))
            out.append('msgstr[0] ""')
            out.append('msgstr[1] ""')
        else:
            out.append('msgstr ""')
    return "\n".join(out) + "\n"


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args()
    try:
        text = pot_text(extract())
    except PotError as exc:
        sys.exit(f"lang_pot: {exc}")
    if args.check:
        try:
            with open(POT, encoding="utf-8") as fh:
                same = fh.read() == text
        except OSError:
            same = False
        if not same:
            sys.exit("lang_pot: lang/menu.pot is not what src/ gives: python3 -I scripts/lang_pot.py")
        return
    os.makedirs(os.path.dirname(POT), exist_ok=True)
    with open(POT, "w", encoding="utf-8") as fh:
        fh.write(text)


if __name__ == "__main__":
    main()
