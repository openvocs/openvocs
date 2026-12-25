#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Allocation fault injection for the tests, see test/fault/ov_fault_alloc.c.

Runs each test program again and again with the fault library preloaded.
Each run lets one allocation fail, at a site which did not fail before,
until there is no site left (or --max-runs / --budget is reached).

A run in which the test FAILS is fine: an allocation failed, the checks of
the test do not hold. A run which CRASHES (exit code 99 of the library, or
a signal) or which does not end is a finding: it is listed with the site,
its backtrace is in the log of the test. A run which does not end is
listed and does not fail the call: most of them are tests which wait for
an answer that cannot come any more. A crash within a function of the
test itself (test_*, check_*, *_test) is none of the code under test: the
test used a result without checking it. It is counted, not listed.

    scripts/fault_inject.py [options] build/test/ov_base/*.run

Exit code 1 if there is a finding which is not listed in --known, or if a
test was not looked at: it fails or does not end without a failure as well, or
no allocation of all tests failed (the library is not loaded).
"""

import argparse
import concurrent.futures
import glob
import os
import platform
import re
import signal
import subprocess
import sys
import threading
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SOURCE = os.path.join(ROOT, "test", "fault", "ov_fault_alloc.c")


def build_library(out_dir):

    os.makedirs(out_dir, exist_ok=True)

    mac = platform.system() == "Darwin"
    lib = os.path.join(out_dir, "ov_fault_alloc." + ("dylib" if mac else "so"))

    if (os.path.exists(lib)
            and os.path.getmtime(lib) >= os.path.getmtime(SOURCE)):
        return lib

    cmd = [os.environ.get("CC", "cc"), "-O1", "-g", "-fPIC", "-shared",
           "-fno-optimize-sibling-calls", "-o", lib, SOURCE]

    if not mac:
        cmd += ["-ldl"]

    subprocess.run(cmd, check=True)
    return lib


RUNNING = set()
RUNNING_LOCK = threading.Lock()


def kill_group(process):
    """The process, and what it started: they are a group of their own"""

    try:
        os.killpg(process.pid, signal.SIGKILL)
    except (ProcessLookupError, PermissionError):
        pass


def run_test(run, env, timeout):
    """Exit code of a test program, or "timeout". What it started ends with
    it then: a child which is left keeps its ports, and its processor, for
    all runs to come."""

    process = subprocess.Popen([run], cwd=ROOT, env=env,
                               stdin=subprocess.DEVNULL,
                               stdout=subprocess.DEVNULL,
                               stderr=subprocess.DEVNULL,
                               start_new_session=True)

    with RUNNING_LOCK:
        RUNNING.add(process)

    try:
        return process.wait(timeout=timeout)
    except subprocess.TimeoutExpired:
        # (not waited for yet: its id is not the one of another group)
        kill_group(process)
        process.wait()
        return "timeout"
    finally:
        with RUNNING_LOCK:
            RUNNING.discard(process)


def kill_running(signum, _frame):
    """The tests are no longer in the group of the terminal"""

    for process in list(RUNNING):
        kill_group(process)
    os._exit(128 + signum)


FUNCTION = re.compile(
    r"(?m)^[A-Za-z_][^\n;(){}=]*?\b([A-Za-z_]\w*)\s*"
    r"\((?:[^;{}()]|\([^()]*\))*\)\s*\{")


def functions_of_test(name):
    """Names of the functions which are defined by the source of a test
    (build/test/<lib>/<test>.run is built of .../<lib>/**/<test>.c)"""

    lib, test = os.path.split(name)
    found = set()

    for kind in ("lib", "service", "tools"):
        pattern = os.path.join(ROOT, "src", kind, lib, "**", test + ".c")
        for path in glob.glob(pattern, recursive=True):
            try:
                with open(path, errors="replace") as f:
                    text = f.read()
            except OSError:
                continue

            found.update(FUNCTION.findall(text))

            # helpers of the tests it includes
            for header in re.findall(r'#include "([^"]*test[^"]*\.h)"', text):
                try:
                    with open(os.path.join(os.path.dirname(path), header),
                              errors="replace") as f:
                        found.update(FUNCTION.findall(f.read()))
                except OSError:
                    pass

    return found - {"if", "for", "while", "switch"}


def crashed_in_test(log, functions):
    """True if the last crash of log is one within a function of a test"""

    try:
        with open(log, errors="replace") as f:
            text = f.read()
    except OSError:
        return False

    block = text.split("[ov_fault] CRASH")[-1]

    for line in block.split("\n")[1:]:

        # macOS: "3   name.run   0x0000  symbol + 12"
        # glibc: "path(symbol+0x12) [0x0000]"
        symbol = None
        parts = line.split()

        if len(parts) >= 4 and parts[0].isdigit():
            symbol = parts[3]
            # the handler of the signal, or a function of the C library
            # which was called with the NULL
            if parts[1].startswith(("libsystem", "libc.", "libc+", "dyld",
                                    "ov_fault_alloc", "linux-vdso", "ld-")):
                continue
        elif "(" in line and ")" in line:
            symbol = line.split("(", 1)[1].split(")", 1)[0].split("+")[0]
            if "/libc." in line or "/libc-" in line:
                continue

        if not symbol:
            continue

        # variants gcc makes: name.constprop.0, name.isra.0, name.cold
        symbol = symbol.split(".", 1)[0]

        if symbol in ("on_crash", "_sigtramp") or symbol.startswith("fault_"):
            continue

        return (symbol.startswith(("test_", "check_", "testrun"))
                or symbol.endswith("_test") or symbol in functions)

    return False


def lines_of(path):

    try:
        with open(path, errors="replace") as f:
            return [line.rstrip("\n") for line in f]
    except OSError:
        return []


# of the end of a test which was not looked at
NOT_RUN = "without a failure: "


def inject(run, lib, args):

    name = os.path.relpath(run, os.path.join(ROOT, "build", "test"))
    name = name[:-4] if name.endswith(".run") else name
    flat = name.replace(os.sep, "_")

    state = os.path.join(args.out, flat + ".sites")
    log = os.path.join(args.out, flat + ".log")

    if not args.resume:
        for path in (state, log):
            if os.path.exists(path):
                os.remove(path)

    env = dict(os.environ)
    env["OV_FAULT_STATE"] = state
    env["OV_FAULT_LOG"] = log
    env["OV_FAULT_DEPTH"] = str(args.depth)
    env["OV_FAULT_REARM"] = str(args.rearm)
    env["OV_FAULT_KINDS"] = args.kinds

    # allocations and crashes of the test itself are none of the code
    # under test
    functions = functions_of_test(name)
    env["OV_FAULT_SKIP"] = ",".join(sorted(functions))[:60000]

    if platform.system() == "Darwin":
        env["DYLD_INSERT_LIBRARIES"] = lib
        env["DYLD_LIBRARY_PATH"] = os.path.join(ROOT, "build", "lib")
    else:
        env["LD_PRELOAD"] = lib
        env["LD_LIBRARY_PATH"] = (os.path.join(ROOT, "build", "lib") + ":" +
                                  env.get("LD_LIBRARY_PATH", ""))

    findings = []
    hangs = []
    test_crashes = 0
    runs = 0

    # How long the test takes if nothing fails: some tests run for half a
    # minute, and a fixed timeout below that reports each of their runs as
    # one which did not end.
    plain = dict(env)
    plain.pop("DYLD_INSERT_LIBRARIES", None)
    plain.pop("LD_PRELOAD", None)
    limit = max(10 * args.timeout, 300)
    start = time.time()

    result = run_test(run, plain, limit)

    # (once more: a test which depends on the time, while others run)
    if result not in (0, "timeout"):
        start = time.time()
        result = run_test(run, plain, limit)

    if result != 0:
        return (name, 0, 0, NOT_RUN + ("does not end" if result == "timeout"
                                       else "exit code %s" % result),
                [], 0, [])

    timeout = max(args.timeout, 3 * (time.time() - start) + 5)

    start = time.time()
    ended = "all sites"

    while True:

        if runs >= args.max_runs:
            ended = "max runs"
            break

        if time.time() - start > args.budget:
            ended = "budget"
            break

        before = len(lines_of(state))
        result = run_test(run, env, timeout)

        runs += 1

        sites = lines_of(state)

        if len(sites) == before:
            # nothing failed in this run: no site is left
            break

        # with --rearm several sites failed, the crash is one of the last
        site = sites[-1]

        if result == "timeout" or result == 99 or (
                isinstance(result, int) and result < 0):

            if result == 99 and crashed_in_test(log, functions):
                test_crashes += 1
                continue

            if result == "timeout":
                hangs.append("%s | %s" % (name, site))
                continue

            findings.append("%s %s | %s" % (name, result, site))

            with open(log, "a") as f:
                f.write("[ov_fault] %s after the failure of %s\n" %
                        (result, site))

    return (name, runs, len(lines_of(state)), ended, findings, test_crashes,
            hangs)


def main():

    parser = argparse.ArgumentParser(description=__doc__.split("\n")[1])
    parser.add_argument("tests", nargs="+", help="test programs (*.run)")
    parser.add_argument("--out", default=os.path.join(ROOT, "build", "fault"))
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    parser.add_argument("--depth", type=int, default=3,
                        help="frames which make a site (default 3)")
    parser.add_argument("--kinds", default="alloc,io",
                        help="what fails: alloc, or alloc,io for files, "
                        "sockets, threads and clocks as well (default)")
    parser.add_argument("--rearm", type=int, default=500,
                        help="allocations after a failure until the next "
                        "site fails in the same run, 0: one failure for "
                        "each run (default 500)")
    parser.add_argument("--max-runs", type=int, default=400,
                        help="runs of one test at most (default 400)")
    parser.add_argument("--budget", type=float, default=300,
                        help="seconds for one test at most (default 300)")
    parser.add_argument("--timeout", type=float, default=120,
                        help="seconds one run may take at least, more for "
                        "a test which takes long without a failure: 3 "
                        "times as long plus 5 seconds (default 120)")
    parser.add_argument("--resume", action="store_true",
                        help="keep the sites of a former call")
    parser.add_argument("--known", help="file of findings which are known, "
                        "'<test> <site key>' for each line")
    args = parser.parse_args()

    lib = build_library(args.out)

    for signum in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP):
        signal.signal(signum, kill_running)

    known = set()
    if args.known:
        for line in lines_of(args.known):
            parts = line.split("#")[0].split()
            if len(parts) >= 2:
                known.add((parts[0], parts[1]))

    total_runs = 0
    total_sites = 0
    findings = []
    hangs = []
    test_crashes = 0
    cut = []
    not_run = []

    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:

        futures = [pool.submit(inject, os.path.abspath(t), lib, args)
                   for t in args.tests]

        for future in concurrent.futures.as_completed(futures):

            (name, runs, sites, ended, found, in_test,
             hung) = future.result()
            hangs += hung
            test_crashes += in_test
            total_runs += runs
            total_sites += sites
            findings += found

            if ended.startswith(NOT_RUN):
                not_run.append("%s (%s)" % (name, ended))
            elif ended != "all sites":
                cut.append("%s (%s after %i sites)" % (name, ended, sites))

    print("[FAULT  ] %i sites failed in %i runs of %i tests, %i crashes "
          "within the tests themselves" %
          (total_sites, total_runs, len(args.tests), test_crashes))

    for item in sorted(cut):
        print("[FAULT  ] not finished: " + item)

    for item in sorted(hangs):
        print("[FAULT  ] did not end: " + item)

    new = []
    for item in sorted(findings):
        parts = item.split()
        if (parts[0], parts[3]) in known:
            continue
        new.append(item)
        print("[FAULT  ] CRASH " + item)

    failed = False

    for item in sorted(not_run):
        print("[FAULT  ] ERROR: not looked at: " + item)
        failed = True

    if total_sites == 0:
        print("[FAULT  ] ERROR: no allocation failed: nothing was looked at")
        failed = True

    if new:
        print("[FAULT  ] %i findings, logs in %s" % (len(new), args.out))
        failed = True

    if failed:
        return 1

    return 0


if __name__ == "__main__":
    sys.exit(main())
