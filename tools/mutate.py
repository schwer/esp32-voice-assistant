#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Plant small bugs in firmware code and check that the host tests catch them.

Each "mutant" is a copy of the code with one small change: `<` becomes `<=`, `&&`
becomes `||`, a number goes up by one, `true` becomes `false`, a call is deleted.
For each one the affected host tests (tests/host) are rebuilt and run. A mutant the
tests fail on is "caught"; one they still pass on "survived" and is listed, because
it points at behaviour no test checks. Some survivors change nothing that matters
(a buffer one byte bigger), so the goal is a score that doesn't drop, not 100%.

    python3 tools/mutate.py                     # all files in FILES, compare with the baseline
    python3 tools/mutate.py --sample 50         # a quick look: 50 random mutants
    python3 tools/mutate.py --update-baseline   # record the current scores

Mutants that don't compile are left out of the score. Runs in a scratch copy of the
repository, so the working tree is never changed.
"""
import argparse
import json
import multiprocessing
import os
import random
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BASELINE = ROOT / "tests/mutation/baseline.json"

# The scheduling and study code the host tests cover.
FILES = [
    "components/clock/clock_engine.c",
    "components/clock/clock_logic.c",
    "components/appointments/calendar_logic.c",
    "components/appointments/appointments.c",
    "components/conversations/conversations.c",
]

TOLERANCE = 1.0          # percentage points a file's score may drop before the run fails
TEST_TIMEOUT_S = 20      # a mutant that makes a test hang counts as caught

# Faster builds than the normal test run: no sanitizers, no optimisation, no warnings
# (a mutant often warns; that isn't what we're measuring).
MAKE_VARS = ["CFLAGS=-std=c11 -O0 -g -w", "SAN="]

# ---------------------------------------------------------------- finding mutants

REPLACEMENTS = [
    # (name, pattern, replacement); patterns avoid <<, >>, ->, <=, ++, += and friends.
    ("< to <=", r"(?<![<>=!-])<(?![<=])", "<="),
    ("<= to <", r"(?<![<>])<=", "<"),
    ("> to >=", r"(?<![<>=!-])>(?![>=])", ">="),
    (">= to >", r"(?<![<>])>=", ">"),
    ("== to !=", r"==", "!="),
    ("!= to ==", r"!=", "=="),
    ("&& to ||", r"&&", "||"),
    ("|| to &&", r"\|\|", "&&"),
    ("+ to -", r"(?<![+])\+(?![+=])", "-"),
    ("- to +", r"(?<![-])-(?![->=])", "+"),
    ("true to false", r"\btrue\b", "false"),
    ("false to true", r"\bfalse\b", "true"),
    ("drop !", r"!(?!=)", ""),
]
NUMBER = re.compile(r"(?<![\w.])(\d+)(?![\w.])")
CALL_LINE = re.compile(r"^(\s*)(?!return\b|if\b|while\b|for\b|switch\b|sizeof\b|else\b)[A-Za-z_]\w*\(.*\);\s*$")


def code_mask(line):
    """The line with string and char literal contents and // comments blanked out, so
    patterns only match code. Same length as the input."""
    out, i, quote = [], 0, None
    while i < len(line):
        c = line[i]
        if quote:
            if c == "\\" and i + 1 < len(line):
                out += "  "
                i += 2
                continue
            out.append(c if c == quote else " ")
            if c == quote:
                quote = None
        elif c in "\"'":
            quote = c
            out.append(c)
        elif line.startswith("//", i):
            out.append(" " * (len(line) - i))
            break
        else:
            out.append(c)
        i += 1
    return "".join(out)


def in_brackets(masked, pos):
    """Inside [...] (array sizes and indexes: mostly equivalent mutants)."""
    depth = 0
    for c in masked[:pos]:
        depth += c == "["
        depth -= c == "]"
    return depth > 0


def mutants_for(path):
    """[(path, line_no, description, new_line)] for one file."""
    lines = (ROOT / path).read_text().split("\n")
    found = []
    in_block_comment = False
    for n, line in enumerate(lines):
        stripped = line.strip()
        if in_block_comment:
            in_block_comment = "*/" not in line
            continue
        if stripped.startswith("/*"):
            in_block_comment = "*/" not in stripped
            continue
        if not stripped or stripped.startswith(("#", "//", "*")):
            continue
        masked = code_mask(line)
        for name, pattern, repl in REPLACEMENTS:
            for m in re.finditer(pattern, masked):
                new = line[:m.start()] + repl + line[m.end():]
                found.append((path, n + 1, name, new))
        for m in NUMBER.finditer(masked):
            if in_brackets(masked, m.start()):
                continue
            v = int(m.group(1))
            for w in ([1] if v == 0 else [0, v + 1] if v == 1 else [v + 1]):
                found.append((path, n + 1, f"{v} to {w}", line[:m.start()] + str(w) + line[m.end():]))
        cm = CALL_LINE.match(masked)
        if cm and "=" not in masked:
            found.append((path, n + 1, "delete call", cm.group(1) + ";"))
    return found


# ---------------------------------------------------------------- running them

def tests_using(path):
    """Host tests whose sources include `path`, from the SRC_<test> lines of the Makefile."""
    tests = []
    for line in (ROOT / "tests/host/Makefile").read_text().splitlines():
        m = re.match(r"SRC_(\w+)\s*:=(.*)", line)
        if m and ("$(ROOT)/" + path) in m.group(2).split():
            tests.append(m.group(1))
    return tests


def make_copy(parent):
    """A scratch copy of what the host tests need, built once."""
    work = Path(tempfile.mkdtemp(dir=parent))
    shutil.copytree(ROOT / "components", work / "components")
    shutil.copytree(ROOT / "tests/host", work / "tests/host", ignore=shutil.ignore_patterns("build"))
    r = subprocess.run(["make", "-s", "-C", str(work / "tests/host"), "build", *MAKE_VARS],
                       capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit("the unmutated tests don't build:\n" + r.stdout + r.stderr)
    return work


_work = None


def _init_worker(parent):
    global _work
    _work = make_copy(parent)


def run_mutant(mutant):
    """'caught', 'survived' or 'no build'."""
    path, line_no, _, new_line = mutant
    host = _work / "tests/host"
    target = _work / path
    original = target.read_text()
    lines = original.split("\n")
    lines[line_no - 1] = new_line
    tests = tests_using(path)
    try:
        target.write_text("\n".join(lines))
        for t in tests:
            (host / "build" / f"test_{t}").unlink(missing_ok=True)
        r = subprocess.run(["make", "-s", "-C", str(host), "build", *MAKE_VARS], capture_output=True, text=True)
        if r.returncode != 0:
            return "no build"
        for t in tests:
            try:
                p = subprocess.run([f"./build/test_{t}"], cwd=host, capture_output=True, timeout=TEST_TIMEOUT_S)
            except subprocess.TimeoutExpired:
                return "caught"
            if p.returncode != 0:
                return "caught"
        return "survived"
    finally:
        target.write_text(original)
        for t in tests:                   # rebuilt from the original next time
            (host / "build" / f"test_{t}").unlink(missing_ok=True)


# ---------------------------------------------------------------- report

def score(s):
    counted = s["caught"] + s["survived"]
    return 100.0 * s["caught"] / counted if counted else 100.0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--sample", type=int, help="run only this many random mutants (no baseline check)")
    ap.add_argument("--file", action="append", help="only this file (repeatable)")
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 2)
    ap.add_argument("--update-baseline", action="store_true", help="write the scores to " + str(BASELINE.relative_to(ROOT)))
    ap.add_argument("--json", help="also write every result to this file")
    args = ap.parse_args()

    files = args.file or FILES
    for f in files:
        if not tests_using(f):
            sys.exit(f"{f}: no host test builds it (see SRC_ lines in tests/host/Makefile)")
    mutants = [m for f in files for m in mutants_for(f)]
    if args.sample:
        random.seed(1)
        mutants = random.sample(mutants, min(args.sample, len(mutants)))
    print(f"{len(mutants)} mutants in {len(files)} files, {args.jobs} at a time", flush=True)

    start = time.time()
    with tempfile.TemporaryDirectory(prefix="mutate-") as parent, \
            multiprocessing.Pool(args.jobs, initializer=_init_worker, initargs=(parent,)) as pool:
        results = []
        for i, r in enumerate(pool.imap(run_mutant, mutants, chunksize=4)):
            results.append(r)
            if (i + 1) % 100 == 0:
                print(f"  {i + 1}/{len(mutants)} ({time.time() - start:.0f} s)", flush=True)

    per_file = {f: {"caught": 0, "survived": 0, "no build": 0} for f in files}
    survivors = []
    for m, r in zip(mutants, results):
        per_file[m[0]][r] += 1
        if r == "survived":
            survivors.append(m)

    baseline = json.loads(BASELINE.read_text()) if BASELINE.exists() else {}
    report = ["## Planted bugs caught by the host tests", "",
              "| File | Caught | Survived | Didn't build | Score | Baseline |", "| --- | --- | --- | --- | --- | --- |"]
    failed = []
    for f in files:
        s = per_file[f]
        base = baseline.get(f, {}).get("score")
        report.append(f"| `{f}` | {s['caught']} | {s['survived']} | {s['no build']} | {score(s):.1f}% | "
                      + (f"{base:.1f}%" if base is not None else "none") + " |")
        if not args.sample and base is not None and score(s) < base - TOLERANCE:
            failed.append(f"{f}: {score(s):.1f}% is below the baseline {base:.1f}%")
    report += ["", f"{len(mutants)} mutants in {time.time() - start:.0f} s.", ""]
    if survivors:
        report += ["### Survivors (changes no test noticed)", "", "| Where | Change | Line after the change |", "| --- | --- | --- |"]
        for path, line_no, name, new in survivors:
            shown = new.strip()[:100].replace("|", "\\|")      # a | would end the table cell
            report.append(f"| `{path}:{line_no}` | {name} | `{shown}` |")
    text = "\n".join(report)
    print(text)
    if os.environ.get("GITHUB_STEP_SUMMARY"):
        with open(os.environ["GITHUB_STEP_SUMMARY"], "a") as fh:
            fh.write(text + "\n")
    if args.json:
        Path(args.json).write_text(json.dumps(
            [{"file": m[0], "line": m[1], "change": m[2], "result": r} for m, r in zip(mutants, results)], indent=1))

    if args.update_baseline and not args.sample:
        for f in files:
            baseline[f] = {"score": round(score(per_file[f]), 1), **per_file[f]}
        BASELINE.parent.mkdir(parents=True, exist_ok=True)
        BASELINE.write_text(json.dumps(baseline, indent=2, sort_keys=True) + "\n")
        print(f"baseline written to {BASELINE.relative_to(ROOT)}")
    elif failed:
        print("\nThe tests catch fewer planted bugs than before:\n  " + "\n  ".join(failed))
        print("Add tests for the survivors above, or if the drop is expected, run with --update-baseline.")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
