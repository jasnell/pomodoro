#!/usr/bin/env python3
"""Runs the toml-test suite against pomodoro_json.

usage: check_suite.py <pomodoro_json binary> <toml-test dir> [version]

Every valid case must parse, and its output must match the expected JSON
(floats and datetimes are compared by value). Every invalid case must be
rejected with exit status 1 (not a crash). `version` selects the file list
(tests/files-toml-<version>, default 1.1.0).
"""

import json
import math
import os
import re
import subprocess
import sys

TAGS = {"string", "integer", "float", "bool", "datetime", "datetime-local",
        "date-local", "time-local"}


def is_leaf(v):
    return (isinstance(v, dict) and set(v) == {"type", "value"} and
            isinstance(v["type"], str) and isinstance(v["value"], str) and
            v["type"] in TAGS)


def norm_datetime(s):
    s = s.upper().replace(" ", "T")
    m = re.fullmatch(r"(.*?\d\d:\d\d:\d\d)(?:\.(\d+))?(Z|[+-]\d\d:\d\d)?", s)
    if not m:
        return s
    base, frac, off = m.groups()
    frac = (frac or "").rstrip("0")
    if off in ("+00:00", "-00:00"):
        off = "Z"
    return base + ("." + frac if frac else "") + (off or "")


def same(expected, actual):
    if is_leaf(expected):
        if not is_leaf(actual) or actual["type"] != expected["type"]:
            return False
        e, a = expected["value"], actual["value"]
        t = expected["type"]
        if t == "float":
            fe, fa = float(e), float(a)
            if math.isnan(fe):
                return math.isnan(fa)
            return fe == fa
        if t == "integer":
            return int(e) == int(a)
        if t.startswith("date") or t.startswith("time"):
            return norm_datetime(e) == norm_datetime(a)
        return e == a
    if isinstance(expected, dict):
        return (isinstance(actual, dict) and not is_leaf(actual) and
                set(expected) == set(actual) and
                all(same(expected[k], actual[k]) for k in expected))
    if isinstance(expected, list):
        return (isinstance(actual, list) and len(expected) == len(actual) and
                all(same(e, a) for e, a in zip(expected, actual)))
    return False


def main():
    binary, root = sys.argv[1], sys.argv[2]
    version = sys.argv[3] if len(sys.argv) > 3 else "1.1.0"
    tests = os.path.join(root, "tests")
    with open(os.path.join(tests, f"files-toml-{version}"),
              encoding="utf-8") as f:
        files = [l.strip() for l in f if l.strip().endswith(".toml")]
    passed = failed = 0
    for name in files:
        path = os.path.join(tests, name)
        proc = subprocess.run([binary, path], capture_output=True)
        err = proc.stderr.decode("utf-8", "replace").strip()
        if name.startswith("valid/"):
            with open(path[:-5] + ".json", encoding="utf-8") as f:
                expected = json.load(f)
            ok = False
            if proc.returncode == 0:
                try:
                    actual = json.loads(proc.stdout.decode("utf-8"))
                    ok = same(expected, actual)
                except ValueError as e:
                    err = f"invalid JSON output: {e}"
            if not ok:
                print(f"FAIL {name}: {err or proc.stdout.decode()[:300]}")
        else:
            ok = proc.returncode == 1
            if not ok:
                print(f"FAIL {name}: accepted (status {proc.returncode})")
        if ok:
            passed += 1
        else:
            failed += 1
    print(f"toml-test {version}: passed {passed}, failed {failed}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
