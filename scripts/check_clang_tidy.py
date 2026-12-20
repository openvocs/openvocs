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
#       The findings of clang-tidy against those known, as
#       scripts/ci_known_failures.txt for the tests: a new finding fails,
#       a known one which is gone is reported to be removed from the list.
#       The list only shrinks; its goal is empty.
#
#       scripts/check_clang_tidy.py LOG KNOWN            check
#       scripts/check_clang_tidy.py LOG KNOWN --write    write KNOWN from LOG
#
#       A finding is <file> <check>, counted; lines are left out, they move
#       with each change of the file.
#
#       ------------------------------------------------------------------------

import collections
import re
import sys

FINDING = re.compile(
    r"^(?:\./)?(\S+?):(\d+):(\d+): (?:warning|error): .* \[([^\]]+)\]$")


def findings(log):
    seen = set()
    count = collections.Counter()
    with open(log, errors="replace") as f:
        for line in f:
            m = FINDING.match(line.rstrip())
            if not m:
                continue
            path, row, col, checks = m.groups()
            check = checks.split(",")[0]
            # a header is analysed with each source including it
            if (path, row, col, check) in seen:
                continue
            seen.add((path, row, col, check))
            count[(path, check)] += 1
    return count


def known(path):
    count = collections.Counter()
    try:
        with open(path) as f:
            for line in f:
                line = line.split("#")[0].split()
                if len(line) == 3:
                    count[(line[0], line[1])] = int(line[2])
    except FileNotFoundError:
        pass
    return count


def main():
    if len(sys.argv) < 3:
        print(__doc__ or "usage: check_clang_tidy.py LOG KNOWN [--write]")
        return 2

    found = findings(sys.argv[1])

    if "--write" in sys.argv:
        with open(sys.argv[2], "w") as f:
            f.write("# Findings of clang-tidy (scripts/ci.sh lint) not fixed "
                    "yet: <file> <check> <count>\n"
                    "# Remove what is fixed, never add: a new finding is "
                    "fixed or, where the\n# code is right, marked with "
                    "NOLINT(<check>) and the reason.\n\n")
            for (path, check), n in sorted(found.items()):
                f.write("%s %s %d\n" % (path, check, n))
        print("[TIDY   ] %d findings written to %s"
              % (sum(found.values()), sys.argv[2]))
        return 0

    listed = known(sys.argv[2])
    new = fixed = 0

    for key in sorted(set(found) | set(listed)):
        have, may = found.get(key, 0), listed.get(key, 0)
        if have > may:
            print("[NEW    ] %s %s: %d, known %d" % (key[0], key[1], have, may))
            new += 1
        elif have < may:
            print("[FIXED  ] %s %s: %d, known %d - lower it in %s"
                  % (key[0], key[1], have, may, sys.argv[2]))
            fixed += 1

    print("[TIDY   ] %d findings, %d known; %d new, %d fixed"
          % (sum(found.values()), sum(listed.values()), new, fixed))
    return 1 if new or fixed else 0


if __name__ == "__main__":
    sys.exit(main())
