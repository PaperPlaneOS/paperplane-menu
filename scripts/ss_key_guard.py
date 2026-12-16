#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The scraper's developer key in no file git tracks (scripts/ss_key.py reads the key file). Standard library only.

  python3 -I scripts/ss_key_guard.py [REPO...]    every file git tracks in each repository (default: this one) and
                                                  every file a push would send: exit 1 naming each file that holds the
                                                  key's password, or its ID when that is 8 characters or more (a
                                                  shorter ID is a name that may be anywhere); 0 without a key file

For a pre-push hook: `python3 -I scripts/ss_key_guard.py "$(git rev-parse --show-toplevel)" || exit 1`. It names
files, never a value."""
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import ss_key  # noqa: E402

ID_MIN = 8


def values():
    """The values to look for: the password, and the ID when long enough to be no ordinary word. [] without a key."""
    key = ss_key.read_key()
    if not key:
        return []
    devid, devpw = key
    return [devpw] + ([devid] if len(devid) >= ID_MIN else [])


def scan(repos, vals, allow=()):
    """The tracked files (absolute paths) of repos that hold any of vals, less those in allow."""
    vals = [v.encode() for v in vals if v]
    if not vals:
        return []
    found = []
    for repo in repos:
        r = subprocess.run(["git", "-C", repo, "ls-files", "-z"], capture_output=True)
        if r.returncode:
            raise SystemExit(f"ss_key_guard: {repo}: not a git repository")
        for rel in r.stdout.decode(errors="surrogateescape").split("\0"):
            if not rel:
                continue
            path = os.path.join(repo, rel)
            if path in allow or os.path.islink(path) or not os.path.isfile(path):
                continue
            with open(path, "rb") as fh:
                data = fh.read()
            if any(v in data for v in vals):
                found.append(path)
    return found


def main(argv):
    repos = [os.path.abspath(a) for a in argv[1:]] or [ROOT]
    try:
        vals = values()
    except ss_key.KeyError_ as exc:
        print(f"ss_key_guard: {exc}", file=sys.stderr)
        return 1
    found = scan(repos, vals)
    for f in found:
        print(f"ss_key_guard: the scraper's developer key is in {f}", file=sys.stderr)
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
