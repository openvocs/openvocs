#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Runs the inputs of the fuzzers (test/fuzz/<suite>/seeds, and the corpus of
build/fuzz if there is one) against the libraries of build/lib.

The fuzzers are built by their makefiles with the sources of the
libraries and the sanitizers, which is what finds errors. What their
inputs run within the libraries is not seen by the coverage of the tests
that way. Here each fuzzer is built once more, without sanitizers, with
the standalone driver, and linked against the libraries the tests use:
run after a build with coverage, its inputs count for the coverage.

    scripts/fuzz_coverage.py [--mutations N] [suite ...]

A fuzzer which cannot be built this way (it needs parts which the
libraries do not export) is left out and listed. Exit code 1 if a fuzzer
fails with one of its inputs.
"""

import argparse
import concurrent.futures
import glob
import os
import platform
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FUZZ = os.path.join(ROOT, "test", "fuzz")
SHARED = os.path.join(FUZZ, "ov_base")


def pkg_config(what, package):

    try:
        out = subprocess.run(["pkg-config", what, package],
                             capture_output=True, text=True)
    except OSError:
        return []

    return out.stdout.split() if out.returncode == 0 else []


def flags(suite, edition):

    mac = platform.system() == "Darwin"
    libdir = os.path.join(ROOT, "build", "lib")

    compile_flags = [
        "-std=c11", "-g", "-O1", "-w", "-D_DEFAULT_SOURCE",
        "-D_POSIX_C_SOURCE=200809", "-D_XOPEN_SOURCE=500",
        "-DOPENVOCS_ROOT=\"%s\"" % ROOT,
        "-DOV_VERSION=\"fuzz\"", "-DOV_VERSION_BUILD_ID=\"0\"",
        "-DOV_VERSION_COMMIT_ID=\"0\"", "-DOV_VERSION_BUILD_DATE=\"0\"",
        "-DOV_VERSION_COMPILER=\"cc\"",
        "-DOV_PLUGINS_INSTALLDIR=\"/usr/lib/openvocs/plugins\"",
        "-DOV_TEST_RESOURCE_DIR=\"%s/build/test/%s/resources/\"" %
        (ROOT, suite),
        "-I" + os.path.join(ROOT, "build"),
        "-I" + os.path.join(ROOT, "build", "include"),
        "-I" + SHARED, "-I" + os.path.join(FUZZ, suite),
        "-I" + os.path.join(ROOT, "src", "lib", suite, "src"),
        "-I" + os.path.join(ROOT, "src", "tools", suite, "src"),
    ]

    if mac:
        compile_flags += ["-D_DARWIN_C_SOURCE=__DARWIN_C_FULL"]

    link_flags = ["-L" + libdir, "-Wl,-rpath," + libdir]

    for lib in sorted(glob.glob(os.path.join(libdir, "libov_*%s.so" % edition))
                      + glob.glob(os.path.join(libdir,
                                               "libov_*%s.dylib" % edition))):
        name = os.path.basename(lib)[3:].rsplit(".", 1)[0]
        link_flags += ["-l" + name]

    for package in ("openssl", "opus", "libsrtp2"):
        compile_flags += pkg_config("--cflags", package)
        link_flags += pkg_config("--libs", package)

    link_flags += ["-lm", "-pthread"]

    if not mac:
        link_flags += ["-ldl", "-Wl,--no-as-needed"]

    return compile_flags, link_flags


def chunks(items, size):

    for i in range(0, len(items), size):
        yield items[i:i + size]


def run_target(source, args):

    suite = os.path.basename(os.path.dirname(source))
    target = os.path.basename(source)[len("fuzz_"):-2]
    name = "%s/%s" % (suite, target)

    out = os.path.join(args.out, suite)
    os.makedirs(out, exist_ok=True)

    program = os.path.join(out, "fuzz_" + target)
    compile_flags, link_flags = flags(suite, args.edition)

    built = subprocess.run(
        [os.environ.get("CC", "cc")] + compile_flags +
        ["-o", program, source, os.path.join(SHARED, "standalone.c")] +
        link_flags, capture_output=True, text=True, errors="replace")

    if built.returncode != 0:
        with open(program + ".build.log", "w") as f:
            f.write(built.stderr)
        return name, "not built", 0

    inputs = []

    for directory in (os.path.join(FUZZ, suite, "seeds", target),
                      os.path.join(ROOT, "build", "fuzz", suite, "corpus",
                                   target)):
        if os.path.isdir(directory):
            inputs += sorted(p for p in glob.glob(os.path.join(directory, "*"))
                             if os.path.isfile(p))

    if not inputs:
        return name, "no inputs", 0

    env = dict(os.environ)
    env["FUZZ_SEED"] = "1"
    libdir = os.path.join(ROOT, "build", "lib")

    if platform.system() == "Darwin":
        env["DYLD_LIBRARY_PATH"] = libdir
    else:
        env["LD_LIBRARY_PATH"] = libdir + ":" + env.get("LD_LIBRARY_PATH", "")

    work = os.path.join(out, target + ".cwd")
    os.makedirs(work, exist_ok=True)

    result = "ok"

    for index, part in enumerate(chunks(inputs, 400)):

        # the mutations are made of the first inputs, which are the seeds
        env["FUZZ_MUTATE"] = str(args.mutations if index == 0 else 0)

        try:
            code = subprocess.run([program] + part, cwd=work, env=env,
                                  stdin=subprocess.DEVNULL,
                                  stdout=subprocess.DEVNULL,
                                  stderr=subprocess.DEVNULL,
                                  timeout=args.timeout).returncode
        except subprocess.TimeoutExpired:
            code = "timeout"

        if code != 0:
            result = "FAILED (%s)" % code

    return name, result, len(inputs)


def main():

    parser = argparse.ArgumentParser(description=__doc__.split("\n")[1])
    parser.add_argument("suites", nargs="*")
    parser.add_argument("--out",
                        default=os.path.join(ROOT, "build", "fuzz_coverage"))
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    parser.add_argument("--mutations", type=int, default=2000,
                        help="mutations of the seeds to run (default 2000)")
    parser.add_argument("--timeout", type=float, default=300)
    parser.add_argument("--edition", default=os.environ.get("OV_EDITION", "2"))
    args = parser.parse_args()

    sources = []

    for suite in args.suites or sorted(os.listdir(FUZZ)):
        sources += sorted(glob.glob(os.path.join(FUZZ, suite, "fuzz_*.c")))

    done = 0
    inputs = 0
    failed = []
    left_out = []

    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:

        for name, result, count in pool.map(lambda s: run_target(s, args),
                                            sources):
            inputs += count

            if result == "ok":
                done += 1
            elif result.startswith("FAILED"):
                failed.append("%s %s" % (name, result))
            else:
                left_out.append("%s (%s)" % (name, result))

    print("[FUZZCOV] %i fuzzers ran %i inputs" % (done, inputs))

    if left_out:
        print("[FUZZCOV] left out: " + ", ".join(left_out))

    for item in failed:
        print("[FUZZCOV] " + item)

    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
