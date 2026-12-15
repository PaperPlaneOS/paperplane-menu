# SPDX-License-Identifier: GPL-3.0-or-later
"""Content stamps for the suites' steps that run only when what they read has changed (tests/run_untranslated.py,
tests/run_build_theme.py): SHA-256s of the repository's files under some paths (every file git tracks or would track
there, as the working tree has it), of tools' versions and of a step's outputs on disk. Anything that cannot be read
raises, so that a caller runs its step."""
import hashlib
import os
import subprocess

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)


def file_sha256(path):
    """A file's SHA-256 (a link's: of its target's name)."""
    if os.path.islink(path):
        return hashlib.sha256(b"link:" + os.readlink(path).encode("utf-8", "surrogateescape")).hexdigest()
    h = hashlib.sha256()
    with open(path, "rb") as fh:
        for block in iter(lambda: fh.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def repo_files(pathspecs):
    """The repository's files under pathspecs, tracked or untracked and not ignored, sorted."""
    out = subprocess.run(["git", "-C", ROOT, "ls-files", "-z", "--cached", "--others", "--exclude-standard", "--"]
                         + list(pathspecs), capture_output=True, check=True).stdout
    return sorted(set(p for p in out.decode("utf-8", "surrogateescape").split("\0") if p))


def inputs_sha256(pathspecs, extra=b"", files=()):
    """The SHA-256 of extra (arguments, tools' versions), every repository file under pathspecs and every file of files
    (paths from the repository's root, out/ ones included): each one's path and content. And the number of files."""
    h = hashlib.sha256()
    h.update(extra + b"\n")
    n = 0
    for rel in repo_files(pathspecs) + sorted(files):
        full = os.path.join(ROOT, rel)
        if os.path.islink(full) or os.path.isfile(full):
            digest = file_sha256(full)
        elif not os.path.lexists(full):
            digest = "gone"  # tracked, deleted in the working tree
        else:
            continue  # a folder (another git tree's): none here
        h.update(rel.encode("utf-8", "surrogateescape") + b"\0" + digest.encode() + b"\n")
        n += 1
    return h.hexdigest(), n


def command_output(argv):
    """A tool's answer (its version), or "none: <why>" when it is not there; part of a stamp."""
    try:
        r = subprocess.run(argv, capture_output=True, timeout=60)  # hang guard: a version query answers at once
        return r.stdout + r.stderr + f"\nexit {r.returncode}".encode()
    except (OSError, subprocess.SubprocessError) as e:
        return f"none: {type(e).__name__}".encode()


def outputs_sha256(dirs):
    """{path from the repository's root: SHA-256} of every file under dirs (out/ folders); a missing folder has none."""
    got = {}
    for d in dirs:
        top = os.path.join(ROOT, d)
        for base, subdirs, names in os.walk(top):
            subdirs.sort()
            for n in sorted(names):
                full = os.path.join(base, n)
                got[os.path.relpath(full, ROOT)] = file_sha256(full)
    return got
