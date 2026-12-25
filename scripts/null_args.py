#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Calls each function of the public headers of a library with arguments
which are all zero (NULL pointers, 0, empty structs).

The contract of the libraries is that a function refuses arguments it
cannot work with. This is checked here for the most common wrong
argument, without a test written by hand: for each library a program is
generated from the prototypes of its headers, built against the library
and run. Each call is done in a process of its own:

    ok       the function returned
    CRASH    it ended with a signal (a NULL which is not checked)
    TIMEOUT  it did not return within some seconds

    scripts/null_args.py [options] [library ...]     (default: all)

Exit code 1 if there is a CRASH or TIMEOUT which is not listed in --known
('<library> <function>' for each line).

With --variants each function is called some more times: with arguments
which are all "something" (a pointer to zeroed memory, a short string, a
function which does nothing, 1), and with each single argument zero and
the others something. These calls run the checks behind the first one.
Memory of zeros is no valid object, a function may crash there: such a
crash is no finding, the calls are done for the checks they reach only.

Functions whose prototype cannot be used (variadic ones, types which are
not known to the generated program) are left out and counted.
"""

import argparse
import concurrent.futures
import glob
import os
import platform
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# headers which are no part of a library: helpers of the tests
TEST_HEADER = re.compile(
    r"(testrun\.h|_test_interface\.h|^ov_test.*\.h|ov_mc_test_common\.h|"
    r"ov_vocs_test_db\.h)")

# Functions which are not called: they do not return, end or signal
# processes, wait for something by design, or restart the services of the host
SKIP = re.compile(
    r"(daemonize|_exit$|_abort|_kill|_fork|_spawn|_exec|_sleep|_wait_for|"
    r"_run$|_run_|_main$|signal|_shutdown$|_restart_services$|^main$)")

# (function, index of the parameter) -> expression, see something_of()
SOMETHING = {}
SOMETHING_COUNT = {}

KEYWORDS = {"if", "for", "while", "switch", "return", "sizeof", "defined"}

PROGRAM_HEAD = r"""
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif
#include <sys/wait.h>
#include <unistd.h>

%(includes)s

typedef void (*call)(void);

/* "something" for the calls of --variants */
static _Alignas(16) unsigned char BUF[1 << 16];
static char STR[4096] = "a";
static void *nothing(void) { return 0; }

static void flush_and_exit(int sig) {
    (void)sig;
    signal(SIGALRM, SIG_DFL);
    alarm(2);
    // exit, not _exit: the counters of the coverage are written
    exit(0);
}

%(calls)s

static const struct {
    const char *name;
    call function;
} CALLS[] = {
%(table)s
};

int main(int argc, char **argv) {

    const char *only = (1 < argc) ? argv[1] : 0;
    const char *dir = getenv("OV_NULL_ARGS_DIR");

    for (size_t i = 0; i < sizeof(CALLS) / sizeof(CALLS[0]); i++) {

        if (only && (0 != strcmp(only, CALLS[i].name)))
            continue;

        fflush(0);

        pid_t pid = fork();

        if (0 > pid)
            return 2;

        if (0 == pid) {

            /* On its own: no terminal, no group to signal, no file of
             * any size to write, and not for long */

            setsid();
            alarm(%(seconds)i);

#ifdef __linux__
            /* no sudo: nothing a call runs changes the host */
            if (0 != prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0))
                _exit(3);
#endif

            struct rlimit limit = {.rlim_cur = 1 << 20, .rlim_max = 1 << 20};
            setrlimit(RLIMIT_FSIZE, &limit);
            signal(SIGXFSZ, SIG_IGN);

            if (dir && (0 != chdir(dir)))
                _exit(3);

            if (!freopen("/dev/null", "r", stdin) ||
                !freopen("/dev/null", "w", stdout) ||
                !freopen("/dev/null", "w", stderr))
                _exit(3);

            if (strstr(CALLS[i].name, "#")) {

                /* a variant: it may crash, what it ran counts */
                alarm(2);
                signal(SIGSEGV, flush_and_exit);
                signal(SIGBUS, flush_and_exit);
                signal(SIGABRT, flush_and_exit);
                signal(SIGFPE, flush_and_exit);
                signal(SIGILL, flush_and_exit);
                signal(SIGPIPE, SIG_IGN);
            }

            CALLS[i].function();

            // exit, not _exit: the counters of the coverage are written
            exit(0);
        }

        int status = 0;

        if (pid != waitpid(pid, &status, 0))
            return 2;

        if (strstr(CALLS[i].name, "#"))
            continue;

        if (WIFSIGNALED(status) && (SIGALRM == WTERMSIG(status)))
            printf("TIMEOUT %%s\n", CALLS[i].name);
        else if (WIFSIGNALED(status))
            printf("CRASH %%s signal %%i\n", CALLS[i].name, WTERMSIG(status));
        else
            printf("ok %%s\n", CALLS[i].name);
    }

    return 0;
}
"""


def strip_comments(text):

    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    text = re.sub(r"//[^\n]*", " ", text)
    # preprocessor lines, with their continuations
    text = re.sub(r"(?m)^[ \t]*#(?:[^\n\\]|\\\n|\\.)*", " ", text)
    return text


def remove_bodies(text):
    """Without anything between braces: bodies of inline functions and of
    structs, so what is left ends with ';' at the level of the file"""

    out = []
    depth = 0

    for c in text:
        if c == "{":
            depth += 1
            if depth == 1:
                out.append("{}")
        elif c == "}":
            depth = max(0, depth - 1)
        elif depth == 0:
            out.append(c)

    return "".join(out)


def split_parameters(text):

    parts = []
    depth = 0
    current = ""

    for c in text:
        if c == "," and depth == 0:
            parts.append(current.strip())
            current = ""
            continue
        if c in "([":
            depth += 1
        elif c in ")]":
            depth -= 1
        current += c

    if current.strip():
        parts.append(current.strip())

    return parts


def zero_of(parameter):
    """An expression which is the zero of a parameter, None if unknown"""

    if parameter == "...":
        return None

    # function pointers and arrays are pointers
    if "(" in parameter or "[" in parameter:
        return "0"

    words = parameter.replace("*", " * ").split()

    if not words:
        return None

    if words[-1] == "*":
        return "0"

    if "*" in words:
        # a pointer with a name
        return "0"

    # by value: the type is all but the name
    qualifiers = {"const", "volatile", "struct", "enum", "union", "unsigned",
                  "signed", "long", "short", "restrict", "register"}

    type_words = [w for w in words]

    if len(words) >= 2 and words[-2] not in {"struct", "enum", "union"}:
        if not (words[-1] in {"int", "char", "long", "short", "double",
                              "float", "unsigned", "signed"}):
            type_words = words[:-1]

    type_words = [w for w in type_words
                  if w not in {"const", "volatile", "register", "restrict"}]

    if not type_words:
        return None

    if all(w in qualifiers for w in type_words) and not (
            set(type_words) & {"unsigned", "signed", "long", "short"}):
        return None

    return "(%s){0}" % " ".join(type_words)


def something_of(parameter, zero):
    """An expression which is not the zero of a parameter"""

    if zero is None:
        return None

    if "(" in parameter:
        return "(void *)nothing"

    if zero == "0":
        words = parameter.replace("*", " * ").split()
        if "char" in words and words.count("*") == 1:
            return "STR"
        return "(void *)BUF"

    # by value: a scalar is 1, a struct has its first member set
    return zero[:-3] + "{1}"


def prototypes_of(header):

    with open(header, errors="replace") as f:
        text = remove_bodies(strip_comments(f.read()))

    found = []

    for statement in text.split(";"):

        statement = " ".join(statement.split())

        if not statement or "{}" in statement:
            continue

        if statement.startswith(("typedef", "extern \"C\"", "static")):
            continue

        match = re.match(r"^([\w\s\*]+?[\s\*])(\w+)\s*\((.*)\)$", statement)

        if not match:
            continue

        result, name, parameters = match.groups()

        if (name in KEYWORDS or "(" in result or SKIP.search(name)
                or name.startswith("_") or "inline" in result.split()):
            continue

        parameters = parameters.strip()

        if parameters in ("", "void"):
            arguments = []
        else:
            arguments = [zero_of(p) for p in split_parameters(parameters)]
            for p, zero in zip(split_parameters(parameters), arguments):
                SOMETHING[(name, len(SOMETHING_COUNT.setdefault(name, [])))] \
                    = something_of(p, zero)
                SOMETHING_COUNT[name].append(1)

        found.append((name, arguments))

    return found


def variants_of(name, arguments):
    """[(id of the call, arguments)]: all zero, all something, each single
    one zero"""

    other = [SOMETHING.get((name, i)) for i in range(len(arguments))]
    calls = [(name, arguments)]

    if not arguments or None in other or len(other) != len(arguments):
        return calls

    calls.append((name + "#all", other))

    if len(arguments) > 1:
        for i in range(len(arguments)):
            mixed = list(other)
            mixed[i] = arguments[i]
            calls.append(("%s#%i" % (name, i), mixed))

    return calls


def generate(lib, functions, headers, seconds, disabled, variants=False):

    includes = "\n".join("#include <%s/%s>" % (lib, os.path.basename(h))
                         for h in headers)
    calls = []
    table = []

    for name, arguments in functions:

        if None in arguments:
            continue

        todo = variants_of(name, arguments) if variants else [
            (name, arguments)]

        for call, values in todo:

            if call in disabled:
                continue

            # one for each line: a compiler error names the call
            symbol = call.replace("#", "__")
            calls.append("static void call_%s(void) { (void)%s(%s); } // %s" %
                         (symbol, name, ", ".join(values), call))
            table.append('    {"%s", call_%s},' % (call, symbol))

    text = PROGRAM_HEAD % {"includes": includes, "calls": "\n".join(calls),
                           "table": "\n".join(table), "seconds": seconds}

    # a void function cannot be cast to void by all compilers without a
    # warning, warnings are off for the program anyway
    return text, len(table)


def compiler_flags(lib):

    flags = ["-std=c11", "-w", "-D_DEFAULT_SOURCE", "-D_POSIX_C_SOURCE=200809",
             "-D_XOPEN_SOURCE=500",
             "-DOV_VERSION=\"0\"", "-DOV_VERSION_BUILD_ID=\"0\"",
             "-DOV_VERSION_COMMIT_ID=\"0\"", "-DOV_VERSION_BUILD_DATE=\"0\"",
             "-DOV_VERSION_COMPILER=\"0\"",
             "-I" + os.path.join(ROOT, "build", "include"),
             "-I" + os.path.join(ROOT, "build")]

    if platform.system() == "Darwin":
        flags += ["-D_DARWIN_C_SOURCE=__DARWIN_C_FULL"]

    for package in ("openssl", "opus", "libsrtp2"):
        try:
            out = subprocess.run(["pkg-config", "--cflags", package],
                                 capture_output=True, text=True)
            if out.returncode == 0:
                flags += out.stdout.split()
        except OSError:
            pass

    return flags


def linker_flags(lib, edition):

    libdir = os.path.join(ROOT, "build", "lib")
    flags = ["-L" + libdir, "-l" + lib + edition]

    if os.environ.get("OV_COVERAGE"):
        flags += ["--coverage"]

    # a function which is declared, and not part of the library
    if platform.system() == "Darwin":
        flags += ["-Wl,-undefined,dynamic_lookup", "-Wl,-rpath," + libdir]
    else:
        flags += ["-Wl,--unresolved-symbols=ignore-all",
                  "-Wl,-rpath," + libdir]

    return flags


def defined_symbols(lib, edition):
    """Names the library defines, None if they cannot be listed"""

    libdir = os.path.join(ROOT, "build", "lib")

    for path in glob.glob(os.path.join(libdir, "lib%s%s.*" % (lib, edition))):
        try:
            out = subprocess.run(["nm", "-g", "--defined-only", path],
                                 capture_output=True, text=True)
            if out.returncode != 0:
                out = subprocess.run(["nm", "-gU", path],
                                     capture_output=True, text=True)
        except OSError:
            return None
        if out.returncode == 0 and out.stdout:
            strip = 1 if platform.system() == "Darwin" else 0
            return {line.split()[-1][strip:]
                    for line in out.stdout.split("\n") if line.split()}

    return None


def check(lib, args):

    # ov_source_file is a library in src/tools
    headers = sorted(h for h in glob.glob(
        os.path.join(ROOT, "src", "*", lib, "include", "*.h"))
        if not TEST_HEADER.search(os.path.basename(h)))

    functions = []
    seen = set()

    for header in headers:
        for name, arguments in prototypes_of(header):
            if name not in seen:
                seen.add(name)
                functions.append((name, arguments))

    # declared by a header, defined nowhere: nothing to call
    undefined = []
    symbols = defined_symbols(lib, args.edition)

    if symbols is not None:
        undefined = [n for n, _ in functions if n not in symbols]
        functions = [f for f in functions if f[0] in symbols]

    unusable = sum(1 for _, a in functions if None in a)

    out = os.path.join(args.out, lib)
    os.makedirs(os.path.join(out, "cwd"), exist_ok=True)

    source = os.path.join(out, "null_args.c")
    program = os.path.join(out, "null_args.run")

    disabled = set()
    bad_headers = set()
    cc = os.environ.get("CC", "cc")

    # all errors of a run are needed, to leave out what causes them
    version = subprocess.run([cc, "--version"], capture_output=True,
                             text=True).stdout
    all_errors = "-ferror-limit=0" if "clang" in version else "-fmax-errors=0"

    # Compile, leave out what the compiler refuses, again
    for _ in range(12):

        use = [h for h in headers if h not in bad_headers]
        text, count = generate(lib, functions, use, args.seconds, disabled,
                               args.variants)

        with open(source, "w") as f:
            f.write(text)

        result = subprocess.run(
            [cc] + compiler_flags(lib) + [all_errors, "-o", program, source] +
            linker_flags(lib, args.edition),
            capture_output=True, text=True, errors="replace")

        if result.returncode == 0:
            break

        lines = text.split("\n")
        progress = False

        for match in re.finditer(r"null_args\.c:(\d+):\d+: (?:fatal )?error",
                                 result.stderr):
            line = lines[int(match.group(1)) - 1]
            call = re.match(r"static void call_\w+\(void\).* // (\S+)$", line)
            include = re.match(r"#include <[^/]+/(.+)>", line)

            if call and call.group(1) not in disabled:
                disabled.add(call.group(1))
                progress = True
            elif include:
                for h in headers:
                    if os.path.basename(h) == include.group(1):
                        bad_headers.add(h)
                        progress = True

        # an error within a header: the header is left out
        for match in re.finditer(r"/([\w]+\.h):\d+:\d+: (?:fatal )?error",
                                 result.stderr):
            for h in headers:
                if os.path.basename(h) == match.group(1) and (
                        h not in bad_headers):
                    bad_headers.add(h)
                    progress = True

        if not progress:
            with open(os.path.join(out, "compile.log"), "w") as f:
                f.write(result.stderr)
            return lib, 0, len(functions), [], "does not compile"

    else:
        return lib, 0, len(functions), [], "does not compile"

    env = dict(os.environ)
    env["OV_NULL_ARGS_DIR"] = os.path.join(out, "cwd")
    libdir = os.path.join(ROOT, "build", "lib")

    if platform.system() == "Darwin":
        env["DYLD_LIBRARY_PATH"] = libdir
    else:
        env["LD_LIBRARY_PATH"] = libdir + ":" + env.get("LD_LIBRARY_PATH", "")

    result = subprocess.run([program], env=env, cwd=ROOT,
                            stdin=subprocess.DEVNULL, capture_output=True,
                            text=True, errors="replace")

    with open(os.path.join(out, "result.txt"), "w") as f:
        f.write(result.stdout)

    findings = [line.split()[:2] for line in result.stdout.split("\n")
                if line.startswith(("CRASH", "TIMEOUT"))]
    findings += [["UNDEFINED", name] for name in undefined]

    left_out = unusable + len(disabled)

    if disabled:
        with open(os.path.join(out, "left_out.txt"), "w") as f:
            for name in sorted(disabled):
                f.write(name + "\n")

    return lib, count, left_out, findings, None


def main():

    parser = argparse.ArgumentParser(description=__doc__.split("\n")[1])
    parser.add_argument("libraries", nargs="*")
    parser.add_argument("--out",
                        default=os.path.join(ROOT, "build", "null_args"))
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    parser.add_argument("--seconds", type=int, default=5,
                        help="seconds a call may take (default 5)")
    parser.add_argument("--edition", default=os.environ.get("OV_EDITION", "2"))
    parser.add_argument("--variants", action="store_true",
                        help="call with other arguments than zeros, too")
    parser.add_argument("--known")
    parser.add_argument("--max-left-out", type=int, default=None,
                        help="fail if more than N functions are left out")
    args = parser.parse_args()

    libraries = args.libraries

    if not libraries:
        libraries = sorted(
            os.path.basename(os.path.dirname(os.path.dirname(p)))
            for p in glob.glob(os.path.join(ROOT, "src", "lib", "*",
                                            "include", "")))
        libraries = [l for l in libraries if l != "ov_test"]
        libraries = sorted(libraries + ["ov_source_file"])  # in src/tools

        if platform.system() == "Darwin":
            libraries = [l for l in libraries if l != "ov_os_linux"]
        else:
            libraries = [l for l in libraries if l != "ov_os_macOS"]

    known = set()

    if args.known and os.path.exists(args.known):
        with open(args.known) as f:
            for line in f:
                parts = line.split("#")[0].split()
                if len(parts) >= 2:
                    known.add((parts[0], parts[1]))

    new = []
    errors = 0
    calls = 0
    left_out = 0

    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:

        for lib, count, skipped, findings, error in pool.map(
                lambda l: check(l, args), libraries):

            calls += count
            left_out += skipped

            if error:
                errors += 1
                print("[NULL   ] %s: %s, see %s" %
                      (lib, error, os.path.join(args.out, lib, "compile.log")))
                continue

            for kind, name in findings:
                if (lib, name) in known:
                    continue
                new.append((lib, name))
                print("[NULL   ] %s %s %s" % (kind, lib, name))

    print("[NULL   ] %i functions called with zero arguments, %i left out, "
          "%i findings" % (calls, left_out, len(new)))

    if args.max_left_out is not None and left_out > args.max_left_out:
        print("[NULL   ] left out %i exceeds --max-left-out %i" %
              (left_out, args.max_left_out))
        return 1

    return 1 if (new or errors) else 0


if __name__ == "__main__":
    sys.exit(main())
