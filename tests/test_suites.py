#!/usr/bin/env python3
"""tests/suites.json against the files its steps and jobs run: every out/ path they read is known to the runner's
preflight. Run with: python3 -I tests/test_suites.py (--paths: each step's and job's out/ paths, for a look).

A path is known when it is one of the step's or job's "needs" or "uses" inputs (or a folder or file under one, or a
folder above one), or one of "outputs": what the prepare steps and the jobs make themselves. The files of a step or
job: those its argv names, then in turn every script they run or source and every test module a Python file imports
(comment lines left out).
PaperPlane's tools/run_suites.py checks the inputs before anything runs (its preflight), so a job without its
RetroArch fails in seconds, not after its timeouts."""
import json
import os
import re
import sys
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SPEC = os.path.join(ROOT, "tests", "suites.json")
SELF = "tests/test_suites.py"  # its examples are not reads

# A repository script a shell script or an argv runs or sources: sh/bash/./python3 [-I] <file>, also as /repo/<file>
# inside a container.
RUNS = re.compile(r"(?:^|[\s;&|(`\"'])(?:sh|bash|\.|python3(?:\s+-I)?)\s+(?:/repo/|\"?\$PWD/)?((?:tests|scripts)/[\w./-]+\.(?:sh|py))")
# A Python import of a sibling test module: import x, from x import y, import x as y.
IMPORT = re.compile(r"^\s*(?:from\s+(\w+)\s+import|import\s+(\w+))", re.M)
# out/... in a script or text: after a start, a space, a quote or punctuation, /repo/ or $PWD/ (not $out/, not a/out/).
OUT = re.compile(r"out/[\w.-]*(?:/[\w.-]+)*")
OUT_BEFORE = (" ", "\t", "\n", '"', "'", "=", "(", ":", ";", ",", "`")
OUT_PREFIX = ("/repo/", "$PWD/", "$here/", "${PWD}/")
# out/ in Python: "out", "a", "b" (os.path.join's arguments).
PY_OUT = re.compile(r"\"out\"((?:\s*,\s*\"[^\"]+\")+)")


def code(text):
    """The text without its comment lines."""
    return "\n".join(line for line in text.splitlines() if not line.lstrip().startswith("#"))


def files_of(argv):
    """The repository files the argv runs, and in turn every script they run or source and every test module a Python
    file imports. The build scripts a Python test runs (scripts/*.py) are not followed: what a test reads is in its own
    text."""
    todo = [a for a in argv if os.path.isfile(os.path.join(ROOT, a))] + RUNS.findall(" ".join(argv))
    seen = set()
    while todo:
        rel = os.path.normpath(todo.pop())
        if rel in seen or rel == SELF or not os.path.isfile(os.path.join(ROOT, rel)):
            continue
        seen.add(rel)
        with open(os.path.join(ROOT, rel), errors="replace") as fh:
            text = code(fh.read())
        if rel.endswith(".py"):
            todo += [f"tests/{a or b}.py" for a, b in IMPORT.findall(text)]
        else:
            todo += RUNS.findall(text)
    return sorted(seen)


def out_paths(text):
    """The out/ paths a file names: each as far as it is fixed text (cut where a variable starts)."""
    found = set()
    for m in OUT.finditer(text):
        before = text[:m.start()]
        if before and not before.endswith(OUT_BEFORE) and not before.endswith(OUT_PREFIX):
            continue
        path = m.group(0)
        tail = text[m.end():m.end() + 1]
        if tail in ("$", "{"):
            path += "*"  # a name that goes on in a variable: out/host-$X, out/frontend-h700${DEVICE...}
        found.add(path.rstrip("."))
    for m in PY_OUT.finditer(text):
        found.add("out/" + "/".join(re.findall(r"\"([^\"]+)\"", m.group(1))))
    return {p for p in found if p not in ("out/", "out/*")}


def known(path, paths):
    """True if path (a name ending in * stands for any name it begins) is one of paths, under one or above one."""
    stem = path[:-1] if path.endswith("*") else None
    for k in paths:
        if stem is not None:
            if k.startswith(stem) or stem.startswith(k + "/"):
                return True
        elif path == k or path.startswith(k + "/") or k.startswith(path.rstrip("/") + "/"):
            return True
    return False


def load():
    with open(SPEC) as fh:
        return json.load(fh)


def reads(spec):
    """{step or job name: {out/ path: [the files that name it]}}."""
    out = {}
    for item in spec.get("prepare", []) + spec["jobs"]:
        paths = {}
        for rel in files_of(item["argv"]):
            with open(os.path.join(ROOT, rel), errors="replace") as fh:
                for p in out_paths(code(fh.read())):
                    paths.setdefault(p, []).append(rel)
        for arg in item["argv"]:
            for p in out_paths(arg):
                paths.setdefault(p, []).append("argv")
        out[item["name"]] = paths
    return out


class SuiteInputs(unittest.TestCase):
    def test_every_out_path_a_job_reads_is_known_to_the_preflight(self):
        spec = load()
        outputs = spec.get("outputs", [])
        unknown = []
        found = reads(spec)
        for item in spec.get("prepare", []) + spec["jobs"]:
            mine = [p for name in item.get("needs", []) + item.get("uses", []) for p in spec["inputs"][name]["paths"]]
            for path, where in sorted(found[item["name"]].items()):
                if not known(path, mine + outputs):
                    unknown.append(f"{item['name']}: {path} ({', '.join(sorted(set(where)))})")
        self.assertEqual(unknown, [], "out/ paths read but neither an input of the job (\"needs\" or \"uses\") nor "
                                      "in \"outputs\" (tests/suites.json)")

    def test_inputs_are_out_paths_or_settings(self):
        spec = load()
        for name, inp in spec["inputs"].items():
            for path in inp["paths"]:
                self.assertTrue(path.startswith(("out/", "$")), f"{name}: {path}")
            self.assertTrue(inp["build"].strip(), name)

    def test_every_input_is_used_and_every_output_is_named_somewhere(self):
        spec = load()
        named = {n for item in spec.get("prepare", []) + spec["jobs"] for n in item.get("needs", []) + item.get("uses", [])}
        self.assertEqual(sorted(set(spec["inputs"]) - named), [])
        everything = set()
        for paths in reads(spec).values():
            everything.update(paths)
        for path in spec.get("outputs", []):
            self.assertTrue(any(known(p, [path]) for p in everything), f"outputs: {path} is named by no step or job")

    def test_every_step_and_job_has_a_time_limit(self):
        spec = load()
        for item in spec.get("prepare", []) + spec["jobs"]:
            self.assertIsInstance(item.get("limit"), (int, float), item["name"])

    def test_the_layout_shares_cover_every_combination_once(self):
        """--check cross (the full tier's part of the fonts and sizes matrix) runs whole in one job, or in shares
        (tests/layout_tour.py --part K/N) whose jobs hold every K from 1 to N of one N; so does --check turned, and
        --check sizes and --check fonts where a job runs them."""
        argvs = [" ".join(j["argv"]) for j in load()["jobs"]]
        for what in ("cross", "sizes", "fonts", "turned"):
            parts = sorted((int(k), int(n)) for a in argvs for k, n in re.findall(rf"--check {what} --part (\d+)/(\d+)", a))
            whole = sum(len(re.findall(rf"--check {what}\b(?! --part)", a)) for a in argvs)
            if parts:
                n = parts[0][1]
                self.assertEqual((parts, whole), ([(k, n) for k in range(1, n + 1)], 0), what)
            elif what in ("cross", "turned") or whole:
                self.assertEqual(whole, 1, what)

    def test_the_scan_finds_the_ways_scripts_name_out_paths(self):
        self.assertEqual(out_paths('cp /repo/out/retroarch/retroarch x; a=$out/args; "$PWD":/repo -v x/out/y\n'
                                   'ls out/frontend-h700${DEVICE:+-x} out/host-$P os.path.join(ROOT, "out", "cores")'),
                         {"out/retroarch/retroarch", "out/frontend-h700*", "out/host-*", "out/cores"})
        self.assertTrue(known("out/frontend-h700*", ["out/frontend-h700-rg34xx"]))
        self.assertTrue(known("out/device", ["out/device/pp-media"]))
        self.assertTrue(known("out/cores/gpsp_libretro.so", ["out/cores"]))
        self.assertFalse(known("out/core", ["out/cores"]))


if __name__ == "__main__":
    if sys.argv[1:] == ["--paths"]:
        for name, paths in reads(load()).items():
            print(name)
            for path, where in sorted(paths.items()):
                print(f"  {path}  ({', '.join(sorted(set(where)))})")
        sys.exit(0)
    unittest.main()
