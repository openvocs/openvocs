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
#       The warnings of doxygen (scripts/ci.sh doc) against those known: a
#       new one fails, a known one which is gone is reported to be removed
#       from the list. The list only shrinks; its goal is empty.
#
#       scripts/check_doc.py LOG KNOWN            check
#       scripts/check_doc.py LOG KNOWN --write    write KNOWN from LOG
#
#       Counted per header: "undocumented" (a function, type, macro without
#       documentation) and "error" (a broken comment: unknown command,
#       @param of no parameter, \ref to nothing, ...).
#
#       ------------------------------------------------------------------------

import collections
import os
import re
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
WARNING = re.compile(r"^(.+?):\d+: warning: (.*)$")


def warnings(log):
    count = collections.Counter()
    with open(log, errors="replace") as f:
        for line in f:
            m = WARNING.match(line.rstrip())
            if not m:
                continue
            path = os.path.relpath(os.path.abspath(m.group(1)), ROOT)
            kind = ("undocumented" if "is not documented" in m.group(2)
                    else "error")
            count[(path, kind)] += 1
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
        print("usage: check_doc.py LOG KNOWN [--write]")
        return 2

    found = warnings(sys.argv[1])

    if "--write" in sys.argv:
        with open(sys.argv[2], "w") as f:
            f.write("# Warnings of doxygen (scripts/ci.sh doc) not fixed yet:"
                    " <header> <kind> <count>\n# Lower what is fixed, never "
                    "raise: a new function is documented.\n\n")
            for (path, kind), n in sorted(found.items()):
                f.write("%s %s %d\n" % (path, kind, n))
        print("[DOC    ] %d warnings written to %s"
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

    total = collections.Counter()
    for (_, kind), n in found.items():
        total[kind] += n
    print("[DOC    ] %d undocumented, %d errors; %d new, %d fixed"
          % (total["undocumented"], total["error"], new, fixed))
    return 1 if new or fixed else 0


if __name__ == "__main__":
    sys.exit(main())
