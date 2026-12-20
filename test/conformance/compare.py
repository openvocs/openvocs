#!/usr/bin/env python3
#
#       ------------------------------------------------------------------------
#
#       Copyright 2026 German Aerospace Center DLR e.V. (GSOC)
#
#       Licensed under the Apache License, Version 2.0 (the "License");
#       you may not use this file except in compliance with the License.
#       You may obtain a copy of the License at
#
#               http://www.apache.org/licenses/LICENSE-2.0
#
#       Unless required by applicable law or agreed to in writing, software
#       distributed under the License is distributed on an "AS IS" BASIS,
#       WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
#       See the License for the specific language governing permissions and
#       limitations under the License.
#
#       This file is part of the openvocs project. http://openvocs.org
#
#       ------------------------------------------------------------------------
#
#       Runs the cases of a conformance suite through ov_value_conformance:
#
#       compare.py toml <driver> <toml-test dir> <known failures>
#       compare.py yaml <driver> <yaml-test-suite dir> <known failures>
#
#       Prints each case which fails and is not listed as known, and each
#       listed case which passes. Exit 1 if there is one of either.
#
#       ------------------------------------------------------------------------

import json
import math
import os
import re
import subprocess
import sys


SANITIZER_MARKERS = ("AddressSanitizer", "LeakSanitizer", "UndefinedBehaviorSanitizer", "runtime error:")


def is_crash_or_sanitizer(rc, stderr):
    if rc < 0:
        return True
    if rc not in (0, 1):
        return True
    return any(m in stderr for m in SANITIZER_MARKERS)


def run(driver, fmt, path):
    try:
        p = subprocess.run([driver, fmt, path], capture_output=True,
                           timeout=10)
    except subprocess.TimeoutExpired:
        return None, "timeout", True
    stderr = p.stderr.decode(errors="replace").strip()
    if is_crash_or_sanitizer(p.returncode, stderr):
        return None, f"CRASH/SANITIZER (rc={p.returncode}): {stderr[:200]}", True
    if p.returncode != 0:
        return None, stderr, False
    return p.stdout.decode(errors="replace"), None, False


# ------------------------------------------------------------------- TOML --

DATETIME = {"datetime", "datetime-local", "date-local", "time-local"}


def toml_float(text):
    t = text.lower().replace("_", "")
    if t.lstrip("+-") == "nan":
        return math.nan
    if t.lstrip("+-") == "inf":
        return -math.inf if t.startswith("-") else math.inf
    return float(t)


def norm_datetime(text):
    """ T and Z upper case, fractions of a second without trailing zeros
        (toml-test writes milliseconds: .6 is .600) """
    text = text.replace(" ", "T").replace("t", "T").replace("z", "Z")
    m = re.match(r"^(.*:\d\d)\.(\d+)(.*)$", text)
    if m:
        frac = m.group(2).rstrip("0")
        text = m.group(1) + ("." + frac if frac else "") + m.group(3)
    return text


def toml_equal(want, got):
    """ want: tagged JSON of toml-test, got: tagged JSON of the driver.
        ov_value has no date/time type: a date/time is its text """

    if isinstance(want, dict) and set(want) == {"type", "value"}:
        if not (isinstance(got, dict) and set(got) == {"type", "value"}):
            return False
        wt, gt = want["type"], got["type"]
        if wt in DATETIME:
            return gt == "string" and \
                norm_datetime(got["value"]) == norm_datetime(want["value"])
        if wt != gt:
            return False
        if wt == "integer":
            return int(want["value"]) == int(got["value"])
        if wt == "float":
            a, b = toml_float(want["value"]), toml_float(got["value"])
            return (math.isnan(a) and math.isnan(b)) or a == b
        return want["value"] == got["value"]

    if isinstance(want, dict):
        return isinstance(got, dict) and set(want) == set(got) and \
            all(toml_equal(want[k], got[k]) for k in want)

    if isinstance(want, list):
        return isinstance(got, list) and len(want) == len(got) and \
            all(toml_equal(a, b) for a, b in zip(want, got))

    return False


def toml_cases(root):
    """ the cases of TOML 1.0.0 (tests/files-toml-1.0.0) """
    tests = os.path.join(root, "tests")
    with open(os.path.join(tests, "files-toml-1.0.0")) as f:
        names = [line.strip() for line in f if line.strip().endswith(".toml")]
    for name in sorted(names):
        yield name[:-5], os.path.join(tests, name)


def check_toml(driver, root):
    for case, path in toml_cases(root):
        out, err, fatal = run(driver, "toml", path)
        if fatal:
            yield case, err
            continue
        if case.startswith("valid/"):
            if out is None:
                yield case, "refused: " + err
                continue
            with open(path[:-5] + ".json") as f:
                want = json.load(f)
            if not toml_equal(want, json.loads(out)):
                yield case, "another value: " + out.strip()[:200]
            else:
                yield case, None
        else:
            yield case, (None if out is None else "accepted")


# ------------------------------------------------------------------- YAML --

def json_documents(text):
    dec = json.JSONDecoder()
    docs, pos = [], 0
    while True:
        while pos < len(text) and text[pos].isspace():
            pos += 1
        if pos >= len(text):
            return docs
        value, pos = dec.raw_decode(text, pos)
        docs.append(value)


def yaml_cases(root):
    """ each directory with an in.yaml; those of a case with several parts
        are its subdirectories (ABCD/00, ABCD/01, ...) """
    for name in sorted(os.listdir(root)):
        d = os.path.join(root, name)
        if not os.path.isdir(d) or name.startswith((".", "name", "tags")):
            continue
        if os.path.exists(os.path.join(d, "in.yaml")):
            yield name, d
        else:
            for sub in sorted(os.listdir(d)):
                if os.path.exists(os.path.join(d, sub, "in.yaml")):
                    yield name + "/" + sub, os.path.join(d, sub)


def json_strict_equal(a, b):
    """Strict JSON equality: Python's == treats 1 == True and 0 == False."""
    if isinstance(a, bool) or isinstance(b, bool):
        return type(a) is type(b) and a == b
    if isinstance(a, (int, float)) and isinstance(b, (int, float)):
        if math.isnan(a) and math.isnan(b):
            return True
        return a == b
    if type(a) is not type(b):
        return False
    if isinstance(a, list):
        return len(a) == len(b) and all(json_strict_equal(x, y) for x, y in zip(a, b))
    if isinstance(a, dict):
        return a.keys() == b.keys() and all(json_strict_equal(a[k], b[k]) for k in a)
    return a == b


def check_yaml(driver, root):
    for case, d in yaml_cases(root):
        path = os.path.join(d, "in.yaml")
        out, err, fatal = run(driver, "yaml", path)
        if fatal:
            yield case, err
            continue
        if os.path.exists(os.path.join(d, "error")):
            yield case, (None if out is None else "accepted")
            continue
        json_path = os.path.join(d, "in.json")
        if not os.path.exists(json_path):
            # no JSON form (complex keys, ...): parsed, not compared
            yield case, (None if out is not None else "refused: " + err)
            continue
        if out is None:
            yield case, "refused: " + err
            continue
        with open(json_path, encoding="utf-8") as f:
            want = json_documents(f.read())
        got = [json.loads(line) for line in out.splitlines() if line.strip()]
        yield case, (None if json_strict_equal(want, got) else
                     "another value: " + json.dumps(got)[:200])


# ------------------------------------------------------------------- main --

def main():
    fmt, driver, root, known_path = sys.argv[1:5]

    known = set()
    if os.path.exists(known_path):
        with open(known_path) as f:
            known = {line.split()[0] for line in f
                     if line.strip() and not line.startswith("#")}

    check = check_toml if fmt == "toml" else check_yaml
    passed = failed = new = fixed = 0

    for case, problem in check(driver, root):
        if problem is None:
            passed += 1
            if case in known:
                print("[FIXED  ] %s %s passes: remove it from %s"
                      % (fmt, case, os.path.basename(known_path)))
                fixed += 1
        else:
            failed += 1
            if case not in known:
                print("[NEW    ] %s %s: %s" % (fmt, case, problem))
                new += 1

    print("[CONFORM] %s: %d passed, %d failed (%d known, %d new), %d fixed"
          % (fmt, passed, failed, failed - new, new, fixed))
    return 1 if (new or fixed) else 0


if __name__ == "__main__":
    sys.exit(main())
