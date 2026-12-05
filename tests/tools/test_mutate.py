# SPDX-License-Identifier: MIT
"""Checks for tools/mutate.py: which planted bugs it makes, and what it leaves alone."""
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import mutate  # noqa: E402


def changes(line):
    """The mutated versions of one line of C."""
    src = ROOT / "tests/tools/_mutate_sample.c"
    src.write_text("int f(int a, int b)\n{\n" + line + "\n}\n")
    try:
        return {(m[2], m[3].strip()) for m in mutate.mutants_for(str(src.relative_to(ROOT)))}
    finally:
        src.unlink()


def test_operators():
    got = changes("    if (a < b && a != 3) return true;")
    assert ("< to <=", "if (a <= b && a != 3) return true;") in got
    assert ("&& to ||", "if (a < b || a != 3) return true;") in got
    assert ("!= to ==", "if (a < b && a == 3) return true;") in got
    assert ("3 to 4", "if (a < b && a != 4) return true;") in got
    assert ("true to false", "if (a < b && a != 3) return false;") in got


def test_leaves_strings_comments_and_pointers_alone():
    got = changes('    p->x = log("a < b && 1");   // 5 < 6')
    assert all("< to" not in name and "&&" not in name for name, _ in got)
    assert not any(name.startswith("5 to") or name.startswith("1 to") for name, _ in got)
    assert not any(name == "- to +" for name, _ in got)          # the -> of p->x


def test_array_sizes_are_skipped():
    got = changes("    char buf[64]; int n = 64;")
    assert ("64 to 65", "char buf[64]; int n = 65;") in got
    assert ("64 to 65", "char buf[65]; int n = 64;") not in got


def test_calls_can_be_deleted():
    assert ("delete call", ";") in changes("    save_alarms();")
    assert not any(n == "delete call" for n, _ in changes("    return save_alarms();"))
    assert not any(n == "delete call" for n, _ in changes("    x = save_alarms();"))


def test_every_file_has_tests():
    for f in mutate.FILES:
        assert mutate.tests_using(f), f"{f} isn't built by any host test"
