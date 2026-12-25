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
#       The layers of the libraries: a library uses only libraries built
#       before it, in the order of OV_LIB_DIRS in src/lib/makefile. No
#       library depends on one above it, there is no cycle.
#
#       scripts/check_dependencies.py           check, exit 1 on a violation
#       scripts/check_dependencies.py --graph   print what uses what
#
#       Checked are the includes (<ov_x/...>, "../../ov_x/...") of all
#       sources and headers of each library, its tests too.
#
#       ------------------------------------------------------------------------

import os
import re
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
LIB = os.path.join(ROOT, "src", "lib")

INCLUDE = re.compile(r'\s*#\s*include\s*[<"](?:\.\./)*(ov_[A-Za-z0-9_]+)/')
ORDER = re.compile(r"\s*OV_LIB_DIRS\s*\+?=\s*(\S+)")


def library_order():
    with open(os.path.join(LIB, "makefile")) as f:
        return [m.group(1) for m in map(ORDER.match, f) if m]


def uses(lib):
    """ {library used: [file:line, ...]} """
    found = {}
    for root, _, files in os.walk(os.path.join(LIB, lib)):
        for name in sorted(files):
            if not name.endswith((".c", ".h", ".inc")):
                continue
            path = os.path.join(root, name)
            with open(path, errors="replace") as f:
                for n, line in enumerate(f, 1):
                    m = INCLUDE.match(line)
                    if m and m.group(1) != lib:
                        found.setdefault(m.group(1), []).append(
                            "%s:%d" % (os.path.relpath(path, ROOT), n))
    return found


def main():
    order = library_order()
    position = {lib: i for i, lib in enumerate(order)}
    graph = {lib: uses(lib) for lib in order}

    if "--graph" in sys.argv:
        for lib in order:
            print("%-18s %s" % (lib, " ".join(
                sorted(graph[lib], key=lambda d: position.get(d, -1)))))
        return 0

    failed = 0
    for lib in order:
        for dep, where in sorted(graph[lib].items()):
            if dep not in position:
                continue  # not a library of this repository
            if position[dep] > position[lib]:
                print("[DEPEND ] %s uses %s, which is built after it:"
                      % (lib, dep))
                for w in where[:5]:
                    print("          " + w)
                failed = 1

    if failed:
        print("[DEPEND ] a library uses only those before it in "
              "src/lib/makefile (OV_LIB_DIRS)")
    else:
        print("[DEPEND ] %d libraries, each uses only those before it"
              % len(order))
    return failed


if __name__ == "__main__":
    sys.exit(main())
