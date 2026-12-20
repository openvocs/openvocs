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
#
#       Prints the results of json_bench as tables:
#
#       report.py TIMES.csv HEAP.csv
#
#       Each library is compared with ov_value within the same run, then the
#       median of the runs is taken: the runs differ more than the libraries
#       within one do.
#
#       ------------------------------------------------------------------------

import csv
import sys
from collections import defaultdict
from statistics import median

BASE = "ov_value"


def read(path):
    """{file: {library: [[bytes, value, ...] of each run]}}"""
    result = defaultdict(lambda: defaultdict(list))
    with open(path, encoding="utf-8") as lines:
        for row in csv.reader(lines):
            result[row[0]][row[1]].append([float(x) for x in row[2:]])
    return result


def table(title, data, cell):
    if not data:
        return
    libraries = list(next(iter(data.values())))
    print(f"\n{title}\n")
    print("| file | " + " | ".join(libraries) + " |")
    print("|---|" + "---:|" * len(libraries))
    for name, runs in data.items():
        cells = (cell(runs[lib], runs[BASE]) for lib in libraries)
        print(f"| {name} | " + " | ".join(cells) + " |")


def throughput(column):
    def cell(runs, base):
        speed = median(run[0] / run[column] * 1000 for run in runs)
        factor = median(b[column] / r[column] for r, b in zip(runs, base))
        return f"{speed:.0f} (x{factor:.2f})"

    return cell


def main():
    if len(sys.argv) != 3:
        sys.exit("usage: report.py TIMES.csv HEAP.csv")

    times = read(sys.argv[1])
    table("Parse, MB/s (speed compared with ov_value)", times, throughput(1))
    table("Encode, MB of the input/s (speed compared with ov_value)", times,
          throughput(2))
    table("Heap of the parsed tree, bytes for each byte of input",
          read(sys.argv[2]),
          lambda runs, _: f"{runs[0][1] / runs[0][0]:.2f}")


if __name__ == "__main__":
    main()
