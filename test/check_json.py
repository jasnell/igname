#!/usr/bin/env python3
"""Compares igname_json output with the in.json files of the YAML test suite.

usage: check_json.py <igname_json binary> <suite-dir>
"""

import json
import os
import re
import subprocess
import sys


def load_stream(text):
    decoder = json.JSONDecoder()
    values, i = [], 0
    while True:
        while i < len(text) and text[i].isspace():
            i += 1
        if i >= len(text):
            return values
        value, i = decoder.raw_decode(text, i)
        values.append(value)


def main():
    binary, root = sys.argv[1], sys.argv[2]
    passed = failed = skipped = 0
    for name in sorted(os.listdir(root)):
        if not re.fullmatch(r"[0-9A-Z]{4}", name):
            continue
        base = os.path.join(root, name)
        dirs = [base] if os.path.exists(os.path.join(base, "in.yaml")) else [
            os.path.join(base, d) for d in sorted(os.listdir(base))]
        for d in dirs:
            json_path = os.path.join(d, "in.json")
            if not os.path.exists(json_path) or os.path.exists(
                    os.path.join(d, "error")):
                continue
            with open(json_path, encoding="utf-8") as f:
                expected = load_stream(f.read())
            proc = subprocess.run([binary, os.path.join(d, "in.yaml")],
                                  capture_output=True)
            test_id = os.path.relpath(d, root)
            if proc.returncode == 3:
                skipped += 1
                continue
            try:
                actual = [json.loads(line) for line in
                          proc.stdout.decode("utf-8").splitlines()]
            except ValueError as e:
                actual = f"<invalid JSON: {e}>"
            if proc.returncode == 0 and actual == expected:
                passed += 1
            else:
                failed += 1
                print(f"FAIL {test_id}: expected {expected!r}, got {actual!r}"
                      f" {proc.stderr.decode().strip()}")
    print(f"passed {passed}, failed {failed}, skipped {skipped}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
