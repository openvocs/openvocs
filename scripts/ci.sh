#!/usr/bin/env bash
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
#       The steps of the continuous integration, to be run by any CI system
#       (see .gitlab-ci.yml) and by hand:
#
#       scripts/ci.sh plain          build, run all tests
#       scripts/ci.sh asan           the same with AddressSanitizer and UBSan
#       scripts/ci.sh tsan           build with ThreadSanitizer, run the tests
#                                    of CI_TSAN_LIBS
#       scripts/ci.sh netns          tests which create an interface again, in
#                                    a network of their own: as root on Linux,
#                                    in no job of the CI (its containers may
#                                    not), by hand before a release
#       scripts/ci.sh fuzz [seconds] build the fuzzers, run their seeds, fuzz
#                                    each parser for some seconds (default 60)
#       scripts/ci.sh lint           static analysis (clang-tidy / cppcheck,
#                                    findings against
#                                    scripts/ci_clang_tidy_known.txt),
#                                    layers of the libraries
#       scripts/ci.sh lint-scripts   the part of lint which builds nothing:
#                                    layers of the libraries, shellcheck,
#                                    the tests of the scripts themselves
#       scripts/ci.sh doc            API documentation (doxygen) to
#                                    build/doc/html, warnings against
#                                    scripts/ci_doc_known.txt
#       scripts/ci.sh conformance    TOML and YAML parsers of ov_value
#                                    against toml-test and yaml-test-suite,
#                                    ov_mp3 against lame and mpg123,
#                                    ov_amr_wb against vo-amrwbenc and
#                                    opencore-amrwb (test/conformance)
#       scripts/ci.sh smoke          start the services as processes, log in
#                                    at ov_mfa over TLS, start ov_cc with a
#                                    temporary DB and its services, which
#                                    get their configuration from it, end
#                                    them (scripts/smoke_test.py)
#       scripts/ci.sh e2e            ov_cc, vocs, ICE proxy, mixers and voice
#                                    detection at this host, and voice
#                                    clients without a browser: login,
#                                    loops, audio from one client to another
#                                    one, services which are gone and back
#                                    (scripts/e2e_test.py, test/e2e)
#       scripts/ci.sh mixed          e2e with services of different releases:
#                                    ov_cc of the last release with the other
#                                    services of this tree, and the other way
#                                    round (scripts/ci_former_releases.txt)
#       scripts/ci.sh soak [minutes] the services run for some time (default
#                                    30), clients come and go: memory, threads,
#                                    file descriptors and logs may not grow
#                                    (scripts/soak_test.py)
#       scripts/ci.sh coverage       build with --coverage, run all tests,
#                                    run them again with failing
#                                    allocations (see fault), call the
#                                    functions with zeros (see nullargs),
#                                    run the inputs of the fuzzers
#                                    (scripts/fuzz_coverage.py), report the
#                                    lines and branches run for each
#                                    library, fail below the minimum of
#                                    scripts/ci_coverage_min.txt
#       scripts/ci.sh coverage I/N   part I of N of it, for N jobs side by side
#                                    (N at least 2): 1 is all but the failing
#                                    allocations, which 2 to N share. To
#                                    build/ci/coverage-shards/I
#       scripts/ci.sh coverage-report
#                                    the report of these parts, builds nothing
#       scripts/ci.sh nullargs       call each function of the public
#                                    headers with zero arguments
#                                    (scripts/null_args.py): a crash fails
#       scripts/ci.sh fault          run each test again and again, each
#                                    time with another allocation which
#                                    fails (scripts/fault_inject.py): a
#                                    crash which is not listed in
#                                    scripts/ci_fault_known.txt fails
#       scripts/ci.sh abi            verify -fvisibility=hidden symbol
#                                    hygiene and abidiff ABI compatibility
#                                    against abi/ baseline (scripts/check_abi.sh,
#                                    tested before by scripts/test_abi.sh). The
#                                    baseline is required on support/<line> and
#                                    for tags of a line of abi/lts_lines. Where
#                                    there is none one is made below build/ci, and
#                                    this build is compared with it
#       scripts/ci.sh rights         nothing but the rights of the checkout, see
#                                    CI_CHECKOUT_RIGHTS
#
#       A step fails if a test fails which is not listed for the step in
#       scripts/ci_known_failures.txt. A listed test which passes is reported:
#       remove it from the list. One which died by a signal (not by its timeout)
#       is not run again: it crashed, whether it passes the next time or not.
#
#       A step which ends with an exit code of 129 and more found nothing: a tool
#       (doxygen, cppcheck, ...) died by a signal itself.
#
#       The steps build with different compiler flags into the same build
#       directory: IT IS CLEANED whenever the step changes (but build/fuzz and
#       build/former).
#
#       CI_JOBS         processes used to build and to run tests (default 4)
#       CI_TEST_TIMEOUT seconds a test program may run (default 600)
#       CI_KILL_AFTER   seconds after which a test which does not end by the
#                       SIGTERM of its timeout is killed (default 30)
#       CI_CHECKOUT_RIGHTS
#                       private: group and others may not write to the checkout
#                       (default if CI is set, else nothing is changed);
#                       open: they may, as where git runs with umask 0 (the
#                       GitLab runner), but only the owner gets into the
#                       checkout. See checkout_rights
#       CI_STRICT_TIMEOUT  1: a test which hung, and passed alone then, fails the
#                       step (default: 1 for support/*, else 0)
#       CI_TSAN_LIBS    libraries & services tested by tsan (default: 34 libs + ov_mfa)
#       CI_FAULT_BUDGET seconds of fault injection for one test (default 100)
#       CI_STRICT_FLAKY 1: a step fails if a test failed next to the others and
#                       passed only when run again alone (flaky); default 0:
#                       such tests are listed at the end of the step, the
#                       result of the run alone counts
#       OV_E2E_MULTICAST 1: e2e fails where multicast is not delivered,
#                       0: its checks which need multicast are skipped
#                       (default: skipped if it is not delivered)
#       OV_SOAK_FDS     1: soak fails at its start if it cannot read the file
#                       descriptors of the services (default: not checked, which
#                       is told)
#       OV_TEST_KEEP    1: smoke and e2e keep configs and logs of the services
#       FUZZ_CC         compiler of the fuzzers (default clang)
#       GCOV            gcov of the compiler (default: gcov, on macOS
#                       xcrun llvm-cov gcov)
#
#       ------------------------------------------------------------------------

set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT" || exit 1

# shellcheck disable=SC1091
source env.sh > /dev/null

CI_JOBS="${CI_JOBS:-4}"
CI_TEST_TIMEOUT="${CI_TEST_TIMEOUT:-600}"
CI_KILL_AFTER="${CI_KILL_AFTER:-30}"
if [ "$(uname -s)" = "Darwin" ]; then
    _DEFAULT_TSAN_OS_LIB="ov_os_macOS"
else
    _DEFAULT_TSAN_OS_LIB="ov_os_linux"
fi
case "${CI_COMMIT_REF_NAME:-}/${CI_MERGE_REQUEST_TARGET_BRANCH_NAME:-}" in
    support/* | */support/*) CI_STRICT_TIMEOUT="${CI_STRICT_TIMEOUT:-1}" ;;
esac
CI_TSAN_LIBS="${CI_TSAN_LIBS:-ov_arch ov_log ov_base ov_value ov_xml ov_net ov_sdp ov_rtp ov_encryption ov_mp3 ov_amr_wb ov_codec ov_os ov_format ov_http ov_sip ov_io ov_media ov_auth ov_license ov_loop ov_worm ov_ice ov_ice_proxy ov_ldap ov_vocs_db ov_interconnect ov_vad ov_merge ov_webauthn ov_app ov_mixer ov_pcm16s ov_pcm_gen ov_vocs ov_core ${_DEFAULT_TSAN_OS_LIB} ov_mfa}"
KNOWN="$ROOT/scripts/ci_known_failures.txt"
COVERAGE_MIN="$ROOT/scripts/ci_coverage_min.txt"
RESULTS="$ROOT/build/ci"

#------------------------------------------------------------------------------

# The rights of the files of the checkout are no property of the commit: git
# creates them as the umask says, 022 by hand and for packages, 0 at the
# GitLab runner. A test which needs a file nobody else may write to (a key, a
# plugin, a configuration) passed by hand and failed there, twice after a
# release was made. No test may depend on them, it creates what it needs. So:
#
# - private, what the CI uses for each step: the rights of an ordinary clone.
#   What the runner does by accident decides about no pipeline.
# - open, what the pre-push hook uses: each file and directory is writable by
#   everybody. This finds the test which depends on the rights, before the
#   push, and more than the runner did (there it was one of many reasons to
#   be red). The CI hides nothing by "private" that is not looked for here.
#
# With "open" the checkout itself is closed for group and others: they do not
# get to what they could change.
function checkout_rights() {

    local mode="${CI_CHECKOUT_RIGHTS:-}"
    [ -z "$mode" ] && [ -n "${CI:-}" ] && mode="private"

    case "$mode" in
        "") ;;
        private)
            umask 022
            find "$ROOT" -name .git -prune -o \( -type f -o -type d \) \
                -perm -020 -exec chmod go-w {} + -o \
                \( -type f -o -type d \) -perm -002 -exec chmod go-w {} + ||
                echo "[CI     ] some files of the checkout stay writable for others"
            ;;
        open)
            chmod go-rwx "$ROOT" &&
                find "$ROOT" -mindepth 1 \( -name .git -o \
                    -path "$ROOT/build" \) -prune -o \
                    \( -type f -o -type d \) -exec chmod go+rwX {} +
            ;;
        *)
            echo "[CI     ] CI_CHECKOUT_RIGHTS=$mode: private or open" >&2
            return 1
            ;;
    esac
}

#------------------------------------------------------------------------------

# ov_app_plugins loads no plugin of a file or directory up to / which the
# group or others may write to. A runner checks out with umask 0000 (GitLab
# docker: 0777), so the test plugin is refused there. checkout_rights takes
# them from the checkout, not from the directories above. In CI the write bits
# are taken from the plugins, their directory and its parents in the
# checkout and in the directory of the runner's checkouts ($CI_BUILDS_DIR:
# the job's own checkout, jobs/<id>, is made by the runner with 0777); by
# hand it is only told, nothing of the machine is changed.
function plugins_owned_safely() {

    local dir="$ROOT/build/test/ov_app/plugins"
    [ -d "$dir" ] || return 0

    local paths=()
    while IFS= read -r f; do
        paths+=("$f")
    done < <(find "$dir" -maxdepth 1 -type f)

    local d
    d="$(cd "$dir" && pwd -P)"
    while :; do
        paths+=("$d")
        [ "$d" = "/" ] && break
        d="$(dirname "$d")"
    done

    local root_real
    root_real="$(cd "$ROOT" && pwd -P)"

    # (a pattern which matches nothing when not in CI)
    local builds_real="$root_real"
    if [ -n "${CI_BUILDS_DIR:-}" ] && [ -d "$CI_BUILDS_DIR" ]; then
        builds_real="$(cd "$CI_BUILDS_DIR" && pwd -P)"
    fi

    local p mode
    for p in "${paths[@]}"; do
        mode="$(stat -c %a "$p" 2> /dev/null || stat -f %Lp "$p" 2> /dev/null)"
        [ -n "$mode" ] && (( 8#$mode & 8#022 )) || continue
        case "$p" in
            "$root_real"|"$root_real"/*|"$builds_real"|"$builds_real"/*)
                if [ -n "${CI:-}" ] && chmod go-w "$p" 2> /dev/null; then
                    echo "[CI     ] $p: group/others may not write (plugins)"
                    continue
                fi
                ;;
        esac
        echo "[CI     ] WARNING $p: group/others may write," \
            "ov_app_plugins refuses the test plugins"
    done
}

#------------------------------------------------------------------------------

function build() {

    local step="$1"
    local sanitize="$2"

    # Objects of another step were compiled with other flags. A build
    # without a mark was made by a plain "make". What the fuzzers found
    # (build/fuzz) and the former releases (build/former) are kept.
    local built="plain"
    [ -f build/.ci_step ] && built="$(cat build/.ci_step)"

    # lint: clang writes the compile command of each object (-MJ)
    local cc=()
    [ "$step" = "lint" ] && cc=(CC=clang)

    local coverage=""
    [ "$step" = "coverage" ] && coverage=1

    # The mark of the step is not enough: a "make" by hand with other flags
    # (OV_SANITIZE=...) left its objects behind, the link failed. The
    # makefile notes the mode of each build in build/.ov_build_kind.
    local mode=""
    mode="$(env ${cc[@]+"${cc[@]}"} OV_SANITIZE="$sanitize" \
        OV_COVERAGE="$coverage" \
        make -s --no-print-directory print-OV_BUILD_KIND)"
    mode="${mode#OV_BUILD_KIND = }"

    if [ -f build/.ov_build_kind ] &&
        [ "$(cat build/.ov_build_kind)" != "$mode" ]; then
        built="$built, $(cat build/.ov_build_kind)"
    fi

    if [ -d build ] && [ "$built" != "$step" ]; then
        echo "[CI     ] cleaning the build of step $built"
        find build -mindepth 1 -maxdepth 1 ! -name fuzz ! -name former -exec rm -rf {} +
    fi

    mkdir -p build
    echo "$step" > build/.ci_step

    echo "[CI     ] building ($step)"

    # The log is written outside build/: a build which removes build/ took
    # its log along, the failure was not shown. Copied into build/ after.
    local log
    log="$(mktemp "${TMPDIR:-/tmp}/ov_ci_build.XXXXXX")"

    local failed=0
    env ${cc[@]+"${cc[@]}"} OV_SANITIZE="$sanitize" OV_COVERAGE="$coverage" \
        make -j "$CI_JOBS" > "$log" 2>&1 || failed=1

    [ -d build ] || echo "[CI     ] build/ was removed during the build"
    mkdir -p build
    cp "$log" build/ci_build.log
    rm -f "$log"

    if [ $failed -ne 0 ]; then
        # not "error": file names as ov_stun_error_code.c match it
        if ! grep -E -B2 -A12 -m5 \
            "error:|undefined reference|Undefined symbols|No rule to make" \
            build/ci_build.log; then
            # a failure without a compiler message: its end tells
            tail -n 40 build/ci_build.log
        fi
        echo "[CI     ] BUILD FAILED, see build/ci_build.log"
        exit 1
    fi
}

#------------------------------------------------------------------------------

# Runs one test program, prints "<result> <lib>/<test>"
function run_one() {

    local run="$1"
    local name="${run#"$ROOT"/build/test/}"
    name="${name%.run}"

    local log="$RESULTS/${name//\//_}.log"
    local wrap=()

    # The directories above the checkout, up to the builds of the runner,
    # are made writable for all again by a job which starts meanwhile on
    # the same volume (runner entries of one token): ov_app_plugins then
    # refuses the test plugins. Taken away once more before each test.
    if [ -n "${CI:-}" ] && [ -n "${CI_BUILDS_REAL:-}" ]; then
        local up="$CI_ROOT_REAL"
        while :; do
            case "$up" in
                "$CI_BUILDS_REAL" | "$CI_BUILDS_REAL"/*) ;;
                *) break ;;
            esac
            chmod go-w "$up" 2> /dev/null
            [ "$up" = "$CI_BUILDS_REAL" ] && break
            up="$(dirname "$up")"
        done
    fi

    # ThreadSanitizer of some compilers does not cope with the address
    # space layout randomization of newer kernels
    if [ "${CI_STEP}" = "tsan" ] && setarch -R true 2> /dev/null; then
        wrap=(setarch -R)
    fi

    local began=$SECONDS
    local timeout_cmd=""
    if command -v timeout > /dev/null 2>&1; then
        timeout_cmd="timeout"
    elif command -v gtimeout > /dev/null 2>&1; then
        timeout_cmd="gtimeout"
    fi

    # set by env right before the test: macOS drops DYLD_* variables when
    # it starts a system program, as bash, xargs or its /usr/bin/timeout
    if [ -n "${CI_PRELOAD:-}" ]; then
        wrap+=(env "DYLD_INSERT_LIBRARIES=$CI_PRELOAD")
    fi

    if [ -n "$timeout_cmd" ]; then
        # -k: one which ignores or blocks SIGTERM is killed (exit code 137)
        "$timeout_cmd" -k "$CI_KILL_AFTER" "$CI_TEST_TIMEOUT" ${wrap[@]+"${wrap[@]}"} "$run" < /dev/null > "$log" 2>&1
    else
        ${wrap[@]+"${wrap[@]}"} "$run" < /dev/null > "$log" 2>&1
    fi
    local rc=$?

    local result="pass"

    # 137 before the time is up: killed by somebody else (out of memory)
    if [ $rc -eq 124 ] ||
        { [ $rc -eq 137 ] && [ $((SECONDS - began)) -ge "$CI_TEST_TIMEOUT" ]; }; then
        result="TIMEOUT"
    elif grep -aq "ERROR: AddressSanitizer\|ERROR: UndefinedBehaviorSanitizer\|runtime error:\|WARNING: ThreadSanitizer" "$log"; then
        result="SANITIZER"
    elif grep -aq "ERROR: LeakSanitizer" "$log"; then
        # A check which failed returns before the test frees what it has: the
        # leak is no finding of its own, run again as any failed check. A
        # leak without a failed check is one.
        if grep -aEq '^[[:space:]]*\[(FAIL|ERROR)\][[:space:]]' "$log"; then
            result="FAIL+LEAK"
        else
            result="SANITIZER"
        fi
    elif [ $rc -gt 128 ] && [ $rc -le 192 ]; then
        # SIGSEGV, SIGABRT, ...
        result="SIG$(kill -l $((rc - 128)) 2> /dev/null || echo "$((rc - 128))")"
    elif [ $rc -ne 0 ]; then
        result="FAIL"
    fi

    echo "$result $name"
}

export -f run_one
export ROOT RESULTS CI_TEST_TIMEOUT CI_KILL_AFTER CI_PRELOAD

# (for run_one: the checkout and the builds of the runner without links)
CI_ROOT_REAL="$(cd "$ROOT" && pwd -P)"
CI_BUILDS_REAL=""
if [ -n "${CI_BUILDS_DIR:-}" ] && [ -d "$CI_BUILDS_DIR" ]; then
    CI_BUILDS_REAL="$(cd "$CI_BUILDS_DIR" && pwd -P)"
fi
export CI_ROOT_REAL CI_BUILDS_REAL

#------------------------------------------------------------------------------

function run_tests() {

    local step="$1"
    shift
    local libs=("$@")

    export CI_STEP="$step"

    # the tests are their own shared library, and load libraries with
    # globals of the same name: no error of this code
    export ASAN_OPTIONS="allocator_may_return_null=1:detect_odr_violation=0:${ASAN_OPTIONS:-}"
    export UBSAN_OPTIONS="print_stacktrace=1:${UBSAN_OPTIONS:-}"
    export TSAN_OPTIONS="allocator_may_return_null=1:second_deadlock_stack=1:${TSAN_OPTIONS:-}"

    rm -rf "$RESULTS"
    mkdir -p "$RESULTS"

    export CI_PRELOAD=""
    if [ "$step" = "asan" ] && [ "$(uname)" = "Darwin" ]; then
        macos_keep_libraries_loaded || return 1
    fi

    local runs=()

    if [ ${#libs[@]} -eq 0 ]; then
        while IFS= read -r f; do
            [ -n "$f" ] && runs+=("$f")
        done < <(find "$ROOT/build/test" -name '*.run' | sort)
    else
        for lib in "${libs[@]}"; do
            # (renamed, or misspelled: its tests would be run by nobody)
            if [ ! -d "$ROOT/build/test/$lib" ]; then
                echo "[CI     ] no tests of $lib in build/test"
                return 1
            fi
            while IFS= read -r f; do
                [ -n "$f" ] && runs+=("$f")
            done < <(find "$ROOT/build/test/$lib" -name '*.run' | sort)
        done
    fi

    # tests with timing run alone under ThreadSanitizer
    local jobs="$CI_JOBS"
    [ "$step" = "tsan" ] && jobs=1

    # e.g. a build without tests, or a lib which does not exist
    if [ ${#runs[@]} -eq 0 ]; then
        echo "[CI     ] no test programs found: ${libs[*]:-build/test}"
        return 1
    fi

    plugins_owned_safely

    echo "[CI     ] running ${#runs[@]} test programs ($step, $jobs at a time)"

    printf '%s\n' "${runs[@]}" |
        xargs -P "$jobs" -I{} bash -c 'run_one "$@"' _ {} |
        sort -k2 > "$RESULTS/first.txt"

    # xargs ends if a shell it started is killed (out of memory): the tests which
    # were not started then are no passed ones
    local ran
    ran="$(grep -c . "$RESULTS/first.txt")"
    if [ "$ran" -ne "${#runs[@]}" ]; then
        echo "[CI     ] $step: only $ran of ${#runs[@]} test programs have a result, the others did not run"
        return 1
    fi

    # Tests use ports and timers: what failed next to other tests is run
    # once more, alone. The result of that run counts; one which passes then
    # is flaky, listed at the end (CI_STRICT_FLAKY=1: it fails the step).
    # What a sanitizer found is not run again, but a leak of a test whose
    # check failed (FAIL+LEAK, see run_one). Neither is one which died by a
    # signal (SIG...): a race which crashes once in many runs is no flaky test.
    : > "$RESULTS/results.txt"
    local flaky=()
    local retry

    while read -r result name; do

        if [ "$result" != "pass" ] && [ "$result" != "SANITIZER" ] &&
            [ "${result#SIG}" = "$result" ] && [ "$jobs" != "1" ]; then
            echo "[CI     ] [FLAKY] $name failed in parallel, retrying serially" >&2
            retry="$(run_one "$ROOT/build/test/$name.run")"
            echo "$retry" >> "$RESULTS/results.txt"
            [ "${retry%% *}" = "pass" ] && flaky+=("$name ($result)")
        else
            echo "$result $name" >> "$RESULTS/results.txt"
        fi

    done < "$RESULTS/first.txt"

    # known failures of this step: "<step> <lib>/<test>"
    local known
    known="$(grep -v '^ *#' "$KNOWN" 2> /dev/null | awk -v s="$step" '$1 == s {print $2}')"

    local new=0 fixed=0 failed=0 passed=0

    while read -r result name; do

        local is_known=0
        grep -qx "$name" <<< "$known" && is_known=1

        if [ "$result" = "pass" ]; then
            passed=$((passed + 1))
            if [ $is_known -eq 1 ]; then
                echo "[FIXED  ] $name passes: remove it from $(basename "$KNOWN")"
                fixed=$((fixed + 1))
            fi
        else
            failed=$((failed + 1))
            if [ $is_known -eq 1 ]; then
                echo "[KNOWN  ] $result $name"
            else
                echo "[NEW    ] $result $name"
                # the failed checks, the errors the program logged (e.g. why
                # a plugin was refused) and what a sanitizer found
                local log="$RESULTS/${name//\//_}.log"
                {
                    grep -a -m6 "ERROR\]\|Assertion" "$log"
                    grep -a -m6 "\[error\]" "$log"
                    grep -a -m4 "SUMMARY:\|runtime error:\|ERROR: [A-Za-z]*Sanitizer" "$log"
                } | cut -c1-240 | sed 's/^/          /'
                new=$((new + 1))
            fi
        fi

    done < "$RESULTS/results.txt"

    echo "[CI     ] $step: $passed passed, $failed failed ($new new, $fixed fixed), logs in build/ci"

    # what was not checked here, e.g. for want of root or multicast
    local skipped
    skipped="$(grep -aEh '^[[:space:]]*\[SKIP\]|(: |- |check |check [0-9]+ )skipped$' "$RESULTS"/*.log 2> /dev/null |
        cut -c1-160 | LC_ALL=C sort | uniq -c)"
    if [ -n "$skipped" ]; then
        echo "[CI     ] $step: skipped by the tests:"
        sed 's/^/          /' <<< "$skipped"
    fi

    local strict_failed=0
    # A test which hangs once in many runs may be a deadlock: in an LTS line it is
    # looked at, not run again until it passes
    if [ "${CI_STRICT_TIMEOUT:-0}" = "1" ] &&
        [[ "${flaky[*]:-}" == *"(TIMEOUT)"* ]]; then
        echo "[CI     ] $step: a test hung once, which fails the step here"
        strict_failed=1
    fi
    if [ ${#flaky[@]} -gt 0 ]; then
        echo "[WARNING] $step: ${#flaky[@]} flaky (failed in parallel, passed alone): ${flaky[*]}"
        if [ "${CI_STRICT_FLAKY:-0}" = "1" ]; then
            echo "[CI     ] $step: CI_STRICT_FLAKY=1, flaky tests fail the step"
            strict_failed=1
        fi
    fi

    [ $new -eq 0 ] && [ $fixed -eq 0 ] && [ $strict_failed -eq 0 ]
}

#------------------------------------------------------------------------------

# AddressSanitizer of macOS keeps the redzones of the globals of a library
# poisoned when dlclose unloads it. A library loaded later to the same
# address is then reported when dyld reads its header (ov_plugin_system_test,
# ov_codec_factory_test load and close libraries). Linux unpoisons them.
# Under asan on macOS, the tests run with a dlclose which unloads nothing.
function macos_keep_libraries_loaded() {

    local src="$RESULTS/keep_libraries_loaded.c"
    local lib="$RESULTS/keep_libraries_loaded.dylib"

    cat > "$src" << 'EOF_C'
#include <dlfcn.h>

static int keep_loaded(void *handle) {
    (void)handle;
    return 0;
}

__attribute__((used)) static struct {
    const void *replacement;
    const void *replaced;
} interpose[] __attribute__((section("__DATA,__interpose"))) = {
    {(const void *)keep_loaded, (const void *)dlclose}};
EOF_C

    if ! cc -shared -o "$lib" "$src"; then
        echo "[CI     ] could not build $lib"
        return 1
    fi

    export CI_PRELOAD="$lib"
}

#------------------------------------------------------------------------------

# Coverage of one library: coverage_one <src/lib/name> <build/obj/name>
#
# Counted is the code which is shipped. Not counted are
#
# - the tests (*_test.c) and the helpers of the tests, which are built for
#   the tests only and are no part of a library: *_test_interface.c,
#   ov_test_*.c, ov_mc_test_common.c and ov_vocs_test_db.c,
# - the branches of OV_ASSERT (and of ASSERT_LIST_INVARIANTS, which is made
#   of it): the one for the failure of an assertion is not to be reached
#   by any test of correct code.
function coverage_one() {

    local src="$1"
    local obj="$2"
    local report="$RESULTS/coverage/${src//\//_}"

    if ! (cd "$ROOT/$src" && gcovr --root . --object-directory "$obj" "$obj" \
        --gcov-executable "$CI_GCOV" --gcov-ignore-parse-errors=all \
        --filter 'src/' --filter 'include/' --exclude '.*_test\.c$' \
        --exclude '.*_test_interface\.c$' --exclude '(.*/)?ov_test_[a-z_]*\.c$' \
        --exclude '.*/ov_mc_test_common\.c$' \
        --exclude '.*/ov_vocs_test_db\.c$' \
        --exclude-branches-by-pattern '.*((GCOV|LCOV)_EXCL_BR_LINE|\b(OV_ASSERT|ASSERT_LIST_INVARIANTS)\().*' \
        ${CI_COVERAGE_TRACE:+--json "$CI_COVERAGE_TRACE/${src//\//_}.json"} \
        --json-summary "$report.json" > "$report.log" 2>&1); then
        echo "[CI     ] gcovr FAILED for $src, see build/ci/coverage/${src//\//_}.log"
        return 1
    fi
}

export -f coverage_one

# coverage_merge NAME: the reports of one library of all parts as one
function coverage_merge() {

    local report="$RESULTS/coverage/$1"
    local part
    local traces=()

    for part in "$RESULTS"/coverage-shards/*/"$1.json"; do
        traces+=(--add-tracefile "$part")
    done
    if ! gcovr --root "$ROOT" "${traces[@]}" \
        --merge-mode-functions=separate \
        --json-summary "$report.json" > "$report.log" 2>&1; then
        echo "[CI     ] gcovr FAILED for $1, see build/ci/coverage/$1.log"
        return 1
    fi
}

export -f coverage_merge

#------------------------------------------------------------------------------

# Sums up the .gcda files of a coverage build: lines and branches run for
# each library, the service and the tools. Fails if a total is below the
# minimum of scripts/ci_coverage_min.txt (lines <percent>, branches
# <percent>): raise it when the coverage rises, never lower it.
function coverage_report() {

    if ! command -v gcovr > /dev/null 2>&1; then
        echo "[CI     ] gcovr is not installed (apt install gcovr / pip install gcovr)"
        return 1
    fi

    local gcov="${GCOV:-gcov}"
    if [ -z "${GCOV:-}" ] && [ "$(uname)" = "Darwin" ]; then
        gcov="xcrun llvm-cov gcov"
    fi

    echo "[CI     ] summing up the coverage"

    # gcov runs where a library was compiled, its directory: clang does not
    # note that directory in the .gcno files. One report for each library,
    # service and tool: what its tests run of it, not of themselves.
    export CI_GCOV="$gcov"
    mkdir -p "$RESULTS/coverage"
    # (now: run_tests removes what is in RESULTS)
    [ -z "${CI_COVERAGE_TRACE:-}" ] || mkdir -p "$CI_COVERAGE_TRACE"

    local obj name src
    local pairs=()
    for obj in "$ROOT"/build/obj/*/; do

        name="$(basename "$obj")"
        [ "$name" = "ov_test" ] && continue
        ls "$obj"*.gcda > /dev/null 2>&1 || continue

        for src in src/lib src/service src/tools; do
            if [ -d "$ROOT/$src/$name/src" ]; then
                pairs+=("$src/$name ${obj%/}")
                break
            fi
        done
    done

    # gcovr of one library at a time: its workers share temporary files
    # of sources several tests include
    if ! printf '%s\n' "${pairs[@]}" |
        xargs -P "$CI_JOBS" -L 1 bash -c 'coverage_one "$@"' _; then
        return 1
    fi
    # (a part of the coverage says nothing about the minimum)
    [ -z "${CI_COVERAGE_TRACE:-}" ] || return 0
    coverage_judge
}

# the sum of build/ci/coverage/*.json
function coverage_judge() {

    local min_lines min_branches
    min_lines="$(awk '$1 == "lines" {print $2}' "$COVERAGE_MIN" 2> /dev/null)"
    min_branches="$(awk '$1 == "branches" {print $2}' "$COVERAGE_MIN" 2> /dev/null)"

    python3 - "$RESULTS/coverage" "${min_lines:-0}" "${min_branches:-0}" << 'EOF_PY'
import glob, json, os, sys

min_lines, min_branches = float(sys.argv[2]), float(sys.argv[3])

# one report for each of src/lib/<lib>, src/service/<x>, src/tools/<x>
parts = {}
for path in glob.glob(os.path.join(sys.argv[1], "*.json")):
    r = json.load(open(path))
    name = os.path.basename(path)[:-5].replace("src_", "", 1).replace("_", "/", 1)
    parts[name] = [r["line_covered"], r["line_total"],
                   r["branch_covered"], r["branch_total"]]

def pct(a, b):
    return 100.0 * a / b if b else 100.0

print("          %-32s %8s %8s %9s" % ("", "lines", "branches", "of lines"))
for name in sorted(parts, key=lambda n: pct(parts[n][0], parts[n][1])):
    c = parts[name]
    print("          %-32s %7.1f%% %7.1f%% %9d" %
          (name, pct(c[0], c[1]), pct(c[2], c[3]), c[1]))

total = [sum(c[i] for c in parts.values()) for i in range(4)]
lines = pct(total[0], total[1])
branches = pct(total[2], total[3])
print("[CI     ] coverage: lines %.1f%% (minimum %.1f%%), branches %.1f%% "
      "(minimum %.1f%%), reports in build/ci/coverage"
      % (lines, min_lines, branches, min_branches))

if lines < min_lines or branches < min_branches:
    print("[CI     ] COVERAGE BELOW THE MINIMUM of scripts/ci_coverage_min.txt")
    sys.exit(1)
EOF_PY
}

#------------------------------------------------------------------------------

function fuzz() {

    local seconds="${1:-60}"
    shift 2>/dev/null || true
    local fuzz_cc="${FUZZ_CC:-clang}"
    local failed=0
    local lib
    local libs=()

    # the fuzzers use the headers a build puts to build/include
    if [ ! -e build/include/ov_log/ov_log.h ]; then
        build plain ""
    fi

    if [ $# -gt 0 ]; then
        libs=("$@")
    else
        # one directory of fuzzers for each library which has some
        for lib in $(cd "$ROOT/test/fuzz" && ls); do
            libs+=("$lib")
        done
    fi

    for lib in "${libs[@]}"; do

        # (some suites spell it Makefile: both are a suite, which only a
        # file system without case would have told)
        if [ ! -e "$ROOT/test/fuzz/$lib/makefile" ] &&
            [ ! -e "$ROOT/test/fuzz/$lib/Makefile" ]; then
            if [ $# -gt 0 ]; then
                echo "[CI     ] unknown fuzz suite: $lib"
                failed=1
            fi
            continue
        fi

        fuzz_library "$lib" "$seconds" "$fuzz_cc" || failed=1

    done

    if [ $failed -eq 0 ]; then
        echo "[CI     ] fuzz: nothing found"
    else
        echo "[CI     ] fuzz: FAILED, see build/ci_fuzz_*.log and test/fuzz/ov_base/README.md"
    fi

    return $failed
}

#------------------------------------------------------------------------------

function fuzz_library() {

    local lib="$1"
    local seconds="$2"
    local fuzz_cc="$3"
    local dir="$ROOT/test/fuzz/$lib"
    local failed=0

    echo "[CI     ] building fuzzers of $lib"

    if ! make -C "$dir" -j "$CI_JOBS" FUZZ_CC="$fuzz_cc" > "build/ci_fuzz_build_$lib.log" 2>&1; then
        grep -B2 -A12 -m5 "error" "build/ci_fuzz_build_$lib.log"
        echo "[CI     ] BUILD OF FUZZERS FAILED, see build/ci_fuzz_build_$lib.log"
        exit 1
    fi

    echo "[CI     ] $lib: seeds and corpus"
    FUZZ_MUTATE=0 make -C "$dir" FUZZ_CC="$fuzz_cc" replay || failed=1

    local have_libfuzzer=""
    if printf 'int LLVMFuzzerTestOneInput(const unsigned char *d, unsigned long s){(void)d;(void)s;return 0;}\n' | \
        "$fuzz_cc" -x c -fsanitize=fuzzer - -o /dev/null 2>/dev/null; then
        have_libfuzzer="yes"
    fi

    if [ -n "$have_libfuzzer" ]; then
        echo "[CI     ] $lib: fuzzing, $seconds s for each target"
        # -k: a finding of one fuzzer does not stop the others
        make -C "$dir" -k -j "$CI_JOBS" FUZZ_CC="$fuzz_cc" FUZZ_SECONDS="$seconds" \
            run > "build/ci_fuzz_$lib.log" 2>&1 || failed=1
    elif [ "${CI:-}" = "true" ] || [ "${CI_STRICT:-0}" = "1" ]; then
        echo "[CI     ] ERROR: libFuzzer (-fsanitize=fuzzer) unavailable in CI for $fuzz_cc"
        failed=1
    else
        echo "[CI     ] $lib: standalone ASan+UBSan smoke fuzzing (${FUZZ_MUTATE:-2000} mutations/target)"
        make -C "$dir" -k -j "$CI_JOBS" FUZZ_CC="$fuzz_cc" FUZZ_MUTATE="${FUZZ_MUTATE:-2000}" \
            smoke > "build/ci_fuzz_$lib.log" 2>&1 || failed=1
    fi

    grep -a "FUZZ_CHECK failed\|SUMMARY:" "build/ci_fuzz_$lib.log" | sort | uniq -c

    local findings
    findings="$(find "build/fuzz/$lib/libfuzzer/findings" -type f \
        \( -name 'crash-*' -o -name 'leak-*' -o -name 'oom-*' \
           -o -name 'timeout-*' -o -name 'slow-unit-*' \) 2> /dev/null)"

    if [ -n "$findings" ]; then
        echo "[CI     ] inputs of findings:"
        echo "$findings" | sed 's/^/          /'
        failed=1
    fi

    return $failed
}

#------------------------------------------------------------------------------

#------------------------------------------------------------------------------

# A tool which failed: did it die by a signal? Then it found nothing, and
# did not look at everything. (125: xargs, whose command did)
function tool_died() {

    local tool="$1"
    local rc="$2"

    [ "$rc" -gt 128 ] || { [ "$rc" -eq 125 ] && [ "$tool" = "clang-tidy" ]; } ||
        return 1
    echo "[CI     ] $tool died by a signal (exit code $rc): no finding, but" \
        "not all is checked"
}

# lint: the sources, and the scripts. The exit code is the one of a tool which
# died if nothing else failed.
function lint() {

    local rc=0
    local scripts=0

    lint_sources || rc=$?
    lint_scripts || scripts=$?

    if [ "$rc" -eq 0 ] || { [ "$rc" -gt 128 ] && [ "$scripts" -ne 0 ]; }; then
        rc=$scripts
    fi
    return "$rc"
}

function lint_sources() {

    local failed=0
    local died=0
    local rc=0

    # a build of its own: objects of another step have no compile command
    build lint ""

    echo "[CI     ] assembling compile_commands.json"
    {
        echo "["
        find build/obj -name '*.o.json' -print0 | xargs -0 cat | sed '$s/,$//'
        echo "]"
    } > build/compile_commands.json

    # absolute sources: findings name the file of the repository, not
    # ./src/x.c of some library; without the flags of Apple's clang (after
    # -Xclang) no other clang-tidy knows
    python3 - build/compile_commands.json << 'PY'
import json, os, sys
APPLE = ("-clang-vendor-feature=", "-fno-odr-hash-protocols",
         "-Wno-error=allocator-wrappers", "-Werror=allocator-wrappers")
path = sys.argv[1]
commands = json.load(open(path))
for c in commands:
    source = os.path.normpath(os.path.join(c["directory"], c["file"]))
    out = []
    for a in c.get("arguments", []):
        if a.startswith(APPLE):
            if out and out[-1] == "-Xclang":
                out.pop()
            continue
        out.append(source if a == c["file"] else a)
    c["arguments"], c["file"] = out, source
json.dump(commands, open(path, "w"), indent=1)
PY

    local commands
    commands="$(find build/obj -name '*.o.json' | wc -l | tr -d ' ')"
    if [ "$commands" -eq 0 ]; then
        echo "[CI     ] no compile commands: nothing to analyse"
        return 1
    fi

    if command -v clang-tidy > /dev/null 2>&1; then
        echo "[CI     ] running clang-tidy"
        local files=()
        while IFS= read -r f; do
            [ -n "$f" ] && files+=("$f")
        # the sources this build compiled, no tests nor their helpers
        # (*_test_interface.c): a source of another platform (ov_os_linux on
        # macOS) has no compile command
        done < <(python3 -c '
import json, os, sys
root = os.getcwd()
for e in json.load(open("build/compile_commands.json")):
    f = os.path.normpath(os.path.join(e["directory"], e["file"]))
    r = os.path.relpath(f, root)
    if r.startswith(("src/lib/", "src/service/", "src/tools/")) and \
            not r.endswith(("_test.c", "_test_interface.c")):
        print(r)
' | sort -u)
        # the exit code is not the verdict: the known findings are
        printf '%s\n' "${files[@]}" | xargs -P "$CI_JOBS" -n 8 \
            clang-tidy -p build --quiet > build/ci_clang_tidy.log 2>&1 || rc=$?
        tool_died clang-tidy "$rc" && died=139
        sed -i.bak "s|$ROOT/||g" build/ci_clang_tidy.log &&
            rm -f build/ci_clang_tidy.log.bak

        # a file without its compile command is not analysed at all
        if grep -q "Compile command not found" build/ci_clang_tidy.log; then
            echo "[CI     ] clang-tidy found no compile command of:"
            grep -o "Skipping [^ ]*\.c" build/ci_clang_tidy.log | head -n 10 |
                sed 's/^Skipping /          /'
            failed=1
        fi
        # an error of the compiler: nothing of the file analysed
        if grep -E "\[clang-diagnostic-error\]|error: unknown argument" \
            build/ci_clang_tidy.log > /dev/null; then
            echo "[CI     ] clang-tidy could not compile:"
            grep -m 10 "clang-diagnostic-error\|unknown argument" \
                build/ci_clang_tidy.log | sed 's/^/          /'
            failed=1
        fi
        echo "[CI     ] clang-tidy: $commands objects (see build/ci_clang_tidy.log)"
        python3 scripts/check_clang_tidy.py build/ci_clang_tidy.log \
            scripts/ci_clang_tidy_known.txt || failed=1
    else
        echo "[CI     ] clang-tidy not installed"
        if [ "${CI:-}" = "true" ] || [ "${CI_STRICT:-0}" = "1" ]; then
            failed=1
        fi
    fi

    # cppcheck does not define the macros of a compiler (__GNUC__, the
    # architecture): the #error guards of ov_arch / ov_version would fire
    if command -v cppcheck > /dev/null 2>&1; then
        echo "[CI     ] running cppcheck"
        rc=0
        cppcheck -j "$CI_JOBS" --std=c11 --enable=warning,performance,portability \
            --error-exitcode=1 --inline-suppr --suppress=missingIncludeSystem \
            --suppress=preprocessorErrorDirective \
            --project=build/compile_commands.json \
            -i src/lib/ov_test > build/ci_cppcheck.log 2>&1 || rc=$?
        if tool_died cppcheck "$rc"; then
            died="$rc"
        elif [ "$rc" -ne 0 ]; then
            echo "[CI     ] cppcheck reported errors (see build/ci_cppcheck.log):"
            head -n 40 build/ci_cppcheck.log
            failed=1
        fi
    else
        echo "[CI     ] cppcheck not installed"
        if [ "${CI:-}" = "true" ] || [ "${CI_STRICT:-0}" = "1" ]; then
            failed=1
        fi
    fi

    [ $failed -eq 0 ] && return "$died"
    return 1
}

function lint_scripts() {

    local failed=0
    local died=0
    local rc=0

    # the layers of the libraries and magic-byte uniqueness
    python3 scripts/check_dependencies.py || failed=1
    python3 scripts/check_magic_bytes.py || failed=1

    mkdir -p build

    # the scripts root runs: ov_config.sh, those of the packages, of the CI
    if command -v shellcheck > /dev/null 2>&1; then
        echo "[CI     ] running shellcheck"
        {
            shellcheck -S warning -s sh \
                resources/debian/scripts/ov_config_service.sh \
                resources/debian/scripts/ov_relink_units.sh \
                resources/debian/*/preinst resources/debian/*/postinst \
                resources/debian/*/prerm resources/debian/*/postrm \
                src/service/ov_cc/scripts/ov_cc_modules.sh &&
            shellcheck -S warning -s bash \
                resources/debian/scripts/ov_config.sh \
                scripts/ci*.sh scripts/install_hooks.sh scripts/hooks/* \
                scripts/test_hooks.sh scripts/package_deb.sh \
                scripts/check_abi.sh scripts/sign_packages.sh scripts/build_repo.sh \
                scripts/release_tag.sh scripts/test_packaging_signing.sh \
                scripts/test_release_tag.sh scripts/test_ci.sh \
                scripts/test_abi.sh scripts/lts_line.sh scripts/dist_suffix.sh \
                scripts/test_module_line.sh scripts/check_support.sh \
                scripts/test_support.sh \
                scripts/publish_packages.sh scripts/test_versions.sh \
                scripts/copyright.sh scripts/test_copyright.sh \
                test/conformance/run.sh
        } > build/ci_shellcheck.log 2>&1 || rc=$?
        if tool_died shellcheck "$rc"; then
            died="$rc"
        elif [ "$rc" -ne 0 ]; then
            echo "[CI     ] shellcheck reported errors (see build/ci_shellcheck.log):"
            head -n 40 build/ci_shellcheck.log
            failed=1
        fi
    else
        echo "[CI     ] shellcheck not installed"
        if [ "${CI:-}" = "true" ] || [ "${CI_STRICT:-0}" = "1" ]; then
            failed=1
        fi
    fi

    echo "[CI     ] running packaging & release-tag self-tests"
    if ! bash "$ROOT/scripts/test_packaging_signing.sh"; then
        echo "[CI     ] test_packaging_signing.sh failed"
        failed=1
    fi
    if ! bash "$ROOT/scripts/test_release_tag.sh"; then
        echo "[CI     ] test_release_tag.sh failed"
        failed=1
    fi

    if ! bash "$ROOT/scripts/test_versions.sh"; then
        echo "[CI     ] test_versions.sh failed"
        failed=1
    fi

    if ! bash "$ROOT/scripts/test_copyright.sh"; then
        echo "[CI     ] test_copyright.sh failed"
        failed=1
    fi

    if ! bash "$ROOT/scripts/test_support.sh"; then
        echo "[CI     ] test_support.sh failed"
        failed=1
    fi
    # the branch of a line with long term support, or a merge request to it
    local branch="${CI_MERGE_REQUEST_TARGET_BRANCH_NAME:-${CI_COMMIT_BRANCH:-}}"
    if [[ "$branch" == support/* ]] &&
        ! bash "$ROOT/scripts/check_support.sh" "$branch" \
            "${CI_MERGE_REQUEST_DIFF_BASE_SHA:-}"; then
        failed=1
    fi

    if ! python3 "$ROOT/scripts/soak_test.py" --self-test > build/ci_soak.log; then
        cat build/ci_soak.log
        failed=1
    fi

    # (the whole test is run by the step abi, here where its tools are)
    if ! CI="" bash "$ROOT/scripts/test_abi.sh"; then
        echo "[CI     ] test_abi.sh failed"
        failed=1
    fi

    if ! bash "$ROOT/scripts/test_ci.sh"; then
        echo "[CI     ] test_ci.sh failed"
        failed=1
    fi
    if ! bash "$ROOT/scripts/test_hooks.sh"; then
        echo "[CI     ] test_hooks.sh failed"
        failed=1
    fi

    [ $failed -eq 0 ] && return "$died"
    return 1
}

#------------------------------------------------------------------------------

checkout_rights || exit 1

case "${1:-}" in

    rights) ;;

    plain)
        build plain ""
        run_tests plain
        ;;

    asan)
        build asan "address,undefined"
        run_tests asan
        ;;

    tsan)
        # ThreadSanitizer (gcc 13 / clang 18) crashes at start on kernels
        # with more than 28 bits of mmap randomization; setarch -R turns the
        # randomization off, which a docker container (seccomp) refuses
        if [ "$(uname)" = "Linux" ] && ! setarch -R true 2> /dev/null; then
            rnd="$(cat /proc/sys/vm/mmap_rnd_bits 2> /dev/null || echo "?")"
            if [ "$rnd" = "?" ] || [ "$rnd" -gt 28 ]; then
                echo "[CI     ] tsan: vm.mmap_rnd_bits=$rnd and setarch -R not permitted:"
                echo "[CI     ] ThreadSanitizer can not run here. Set vm.mmap_rnd_bits=28 on"
                echo "[CI     ] the runner host, or allow personality() in the container"
                echo "[CI     ] (seccomp profile / security_opt of the runner)."
                exit 1
            fi
        fi
        build tsan "thread"
        # shellcheck disable=SC2086
        run_tests tsan $CI_TSAN_LIBS
        ;;

    netns)
        # tests which delete an interface and create it again: each makes a
        # network of its own, and is skipped by the other steps without root
        if [ "$(uname)" != "Linux" ] || [ "$(id -u)" != 0 ] ||
            ! unshare -n ip link add dummy0 type dummy; then
            echo "[CI     ] netns: root on Linux, which may create networks and"
            echo "[CI     ] interfaces, is required (CAP_SYS_ADMIN, CAP_NET_ADMIN,"
            echo "[CI     ] the kernel module dummy): no test was run"
            exit 1
        fi
        build plain ""
        netns_failed=0
        netns_count=0
        mkdir -p "$RESULTS"
        for source in $(grep -rl --include='*_test.c' CLONE_NEWNET src/lib); do
            library="${source#src/lib/}"
            library="${library%%/*}"
            name="$(basename "$source" .c)"
            log="$RESULTS/netns_$name.log"
            run="$(find "build/test/$library" -name "$name.run" | head -n 1)"
            netns_count=$((netns_count + 1))
            if ! timeout 600 "${run:-false}" > "$log" 2>&1; then
                echo "[CI     ] netns: FAILED: $source, see $log"
                netns_failed=1
            elif grep -qiE "not root|root on Linux.* required" "$log"; then
                echo "[CI     ] netns: SKIPPED ITS TEST: $source, see $log"
                netns_failed=1
            else
                echo "[CI     ] netns: passed: $source"
            fi
        done
        if [ "$netns_count" = 0 ]; then
            echo "[CI     ] netns: FAILED: no test found"
            exit 1
        fi
        exit "$netns_failed"
        ;;

    fuzz)
        shift
        fuzz "$@"
        ;;

    lint)
        lint
        ;;

    lint-scripts)
        lint_scripts
        ;;

    js)
        test_file="$ROOT/test/js/voice_client_test.mjs"
        if [ ! -f "$test_file" ]; then
            echo "[CI     ] ERROR: JS test file not found: $test_file" >&2
            exit 1
        fi
        if command -v node > /dev/null 2>&1; then
            # Node before 22 loads .js files without a package.json as CommonJS:
            # copy src/HTML under build/js/ with {"type":"module"} so tests import
            # unmodified browser ESM files.
            rm -rf "$ROOT/build/js"
            mkdir -p "$ROOT/build/js"
            printf '{"type":"module"}\n' > "$ROOT/build/js/package.json"
            cp -R "$ROOT/src/HTML" "$ROOT/build/js/HTML"
            echo "[CI     ] running JS tests ($test_file, node $(node --version))"
            OV_HTML_ROOT="$ROOT/build/js/HTML/" node --test "$test_file"
            exit $?
        fi
        jsc_bin=""
        if command -v jsc > /dev/null 2>&1; then
            jsc_bin="$(command -v jsc)"
        elif [ -x "/System/Library/Frameworks/JavaScriptCore.framework/Versions/Current/Helpers/jsc" ]; then
            jsc_bin="/System/Library/Frameworks/JavaScriptCore.framework/Versions/Current/Helpers/jsc"
        fi
        if [ -n "$jsc_bin" ]; then
            echo "[CI     ] running JS tests ($test_file, jsc)"
            # jsc ends with 0 as well if a test never settles (a promise
            # nobody resolves): only the summary, written after the last
            # test, tells that all of them ran
            mkdir -p "$ROOT/build"
            js_log="$ROOT/build/ci_js.log"
            js_rc=0
            "$jsc_bin" -m "$test_file" > "$js_log" 2>&1 || js_rc=$?
            cat "$js_log"
            js_sum="$(sed -nE 's/^JS tests: ([0-9]+)\/([0-9]+) passed$/\1 \2/p' \
                "$js_log" | tail -n 1)"
            if [ -z "$js_sum" ]; then
                echo "[CI     ] JS tests did not run to their end: no summary" \
                    "(a test which never settles?), exit code $js_rc"
                exit 1
            fi
            if [ "${js_sum% *}" != "${js_sum#* }" ] || [ "${js_sum#* }" = 0 ]; then
                echo "[CI     ] JS tests: ${js_sum% *} of ${js_sum#* } passed"
                exit 1
            fi
            exit "$js_rc"
        fi
        echo "[CI     ] ERROR: neither node nor jsc is installed" >&2
        exit 1
        ;;

    doc)
        if ! command -v doxygen > /dev/null 2>&1; then
            echo "[CI     ] doxygen not installed"
            exit 1
        fi
        rm -rf build/doc && mkdir -p build/doc
        doc_rc=0
        doxygen Doxyfile || doc_rc=$?
        if [ "$doc_rc" -ne 0 ]; then
            tool_died doxygen "$doc_rc" && exit "$doc_rc"
            exit 1
        fi
        echo "[CI     ] doc: build/doc/html/index.html"
        python3 scripts/check_doc.py build/doc/warnings.log \
            scripts/ci_doc_known.txt
        ;;

    conformance)
        build plain ""
        test/conformance/run.sh
        ;;

    smoke)
        build plain ""
        python3 scripts/smoke_test.py
        ;;

    e2e)
        build plain ""
        python3 scripts/e2e_test.py
        ;;

    mixed)
        build plain ""
        failed=0
        versions="$(awk '/^[0-9].* mixed/ { print $1 }' \
            scripts/ci_former_releases.txt)"
        if [ -z "$versions" ]; then
            echo "[CI     ] mixed: no release in scripts/ci_former_releases.txt"
            exit 1
        fi
        for version in $versions; do
            former="$(scripts/ci_former_release.sh "$version" | tail -n 1)"
            if [ ! -x "$former/build/bin/ov_cc" ]; then
                echo "[CI     ] mixed: $version could not be built"
                failed=1
                continue
            fi
            for services in cc vocs,proxy,mixer,vad,merge; do
                echo "[CI     ] mixed: $services of $version, the others of this tree"
                OV_TEST_OTHER_TREE="$former" OV_TEST_OTHER_SERVICES="$services" \
                    python3 scripts/e2e_test.py || failed=1
            done
        done
        exit "$failed"
        ;;

    soak)
        build plain ""
        python3 scripts/soak_test.py "${2:-30}"
        ;;

    coverage)
        part="${2:-}"
        if [ -n "$part" ]; then
            if ! [[ "$part" =~ ^([1-9][0-9]*)/([1-9][0-9]*)$ ]] ||
                [ "${BASH_REMATCH[2]}" -lt 2 ] ||
                [ "${BASH_REMATCH[1]}" -gt "${BASH_REMATCH[2]}" ]; then
                echo "[CI     ] coverage: '$part' is no part, e.g. 1/4"
                exit 2
            fi
            index="${BASH_REMATCH[1]}"
            count="${BASH_REMATCH[2]}"
            export CI_COVERAGE_TRACE="$RESULTS/coverage-shards/$index"
            rm -rf "${CI_COVERAGE_TRACE:?}"
        fi
        build coverage ""
        if [ -n "$part" ]; then
            # what a former run left would be counted again
            find build/obj -name '*.gcda' -delete
            if [ "$index" -gt 1 ]; then
                tests=()
                number=0
                for file in "$ROOT"/build/test/*/*.run; do
                    if [ "$((number % (count - 1)))" -eq "$((index - 2))" ]; then
                        tests+=("$file")
                    fi
                    number=$((number + 1))
                done
                "$ROOT/scripts/fault_inject.py" --jobs "$CI_JOBS" \
                    --budget "${CI_FAULT_BUDGET:-100}" --timeout 15 \
                    --out "$RESULTS/fault" "${tests[@]}" || true
                coverage_report
                exit $?
            fi
        fi
        # a failing test is reported by plain, here it only counts less
        run_tests coverage
        # the code which handles a failing allocation is run by the fault
        # injection only; what crashes there is reported by the step fault
        [ -n "$part" ] || "$ROOT/scripts/fault_inject.py" --jobs "$CI_JOBS" \
            --budget "${CI_FAULT_BUDGET:-100}" --timeout 15 \
            --out "$RESULTS/fault" "$ROOT"/build/test/*/*.run || true
        # and the checks of the arguments by calls with zeros
        OV_COVERAGE=1 "$ROOT/scripts/null_args.py" --variants \
            --jobs "$CI_JOBS" --out "$RESULTS/null_args" || true
        # and what the inputs of the fuzzers run
        "$ROOT/scripts/fuzz_coverage.py" --jobs "$CI_JOBS" \
            --out "$RESULTS/fuzz_coverage" || true
        coverage_report
        ;;

    coverage-report)
        shopt -s nullglob
        parts=("$RESULTS"/coverage-shards/*/)
        # each one has to be there: with one missing it would be too low, or
        # the minimum judged by a part of the libraries
        if [ "${#parts[@]}" -ne "${2:-${#parts[@]}}" ] ||
            [ "${#parts[@]}" -eq 0 ]; then
            echo "[CI     ] coverage-report: ${#parts[@]} parts, not ${2:-some}"
            exit 1
        fi
        export ROOT RESULTS
        rm -rf "${RESULTS:?}/coverage"
        mkdir -p "$RESULTS/coverage"
        if ! find "$RESULTS/coverage-shards" -name '*.json' -exec basename {} .json \; |
            sort -u | xargs -P "$CI_JOBS" -I NAME bash -c 'coverage_merge "$1"' _ NAME; then
            exit 1
        fi
        coverage_judge
        ;;

    nullargs)
        build plain ""
        "$ROOT/scripts/null_args.py" --jobs "$CI_JOBS" \
            --out "$RESULTS/null_args"
        ;;

    fault)
        build plain ""
        "$ROOT/scripts/fault_inject.py" --jobs "$CI_JOBS" \
            --budget "${CI_FAULT_BUDGET:-100}" --timeout 15 \
            --out "$RESULTS/fault" --known "$ROOT/scripts/ci_fault_known.txt" \
            "$ROOT"/build/test/*/*.run
        ;;

    abi)
        # a comparison is worth what the test of the check says
        "$ROOT/scripts/test_abi.sh" || exit 1
        failed=0
        # the line this is for: of the tag, the branch or the target of the MR
        line="${CI_COMMIT_TAG:-${CI_MERGE_REQUEST_TARGET_BRANCH_NAME:-${CI_COMMIT_BRANCH:-}}}"
        required=()
        case "$line" in
            v*-*) ;; # a release candidate
            support/*) required=(--require-baseline) ;;
            v*) ! "$ROOT/scripts/lts_line.sh" "$line" || required=(--require-baseline) ;;
        esac
        build plain ""
        # a module built with one patch release of a line runs with each other
        bash "$ROOT/scripts/test_module_line.sh" || failed=1
        # No baseline yet: one is made in each run and this build is compared with
        # it, strictly. Else abidw and the types of the real headers would be tried
        # for the first time when the line is cut. The one of X.Y.0 of a line with
        # long term support is taken from the artifacts of the job
        # (RELEASE_POLICY.md). (A patch release of such a line gets none.)
        version="$(make -s --no-print-directory print-OV_VERSION)"
        version="${version#OV_VERSION = }"
        if [ ! -e "$ROOT/abi/$(uname -m)/BASELINE" ]; then
            baseline="$RESULTS/abi_try"
            if "$ROOT/scripts/lts_line.sh" "$version"; then
                baseline="$RESULTS/abi"
                [ "${version##*.}" = 0 ] || baseline=""
            fi
            if [ -n "$baseline" ]; then
                complete=()
                if [ "${CI:-}" = "true" ] || command -v abidiff > /dev/null 2>&1; then
                    complete=(--require-baseline)
                fi
                rm -rf "${baseline:?}"
                for command in baseline "check --strict"; do
                    # shellcheck disable=SC2086
                    "$ROOT/scripts/check_abi.sh" $command \
                        ${complete[@]+"${complete[@]}"} \
                        --lib-dir "$ROOT/build/lib" \
                        --headers-dir "$ROOT/build/include" \
                        --baseline-dir "$baseline" \
                        --suppression "$ROOT/abi/abignore" || exit 1
                done
                echo "[CI     ] abi: $version has no baseline, made and compared: ${baseline#"$ROOT"/}"
            fi
        fi
        "$ROOT/scripts/check_abi.sh" check ${required[@]+"${required[@]}"} \
            --lib-dir "$ROOT/build/lib" \
            --headers-dir "$ROOT/build/include" \
            --baseline-dir "$ROOT/abi" \
            --suppression "$ROOT/abi/abignore" || failed=1
        exit "$failed"
        ;;

    *)
        sed -n '/^#       The steps/,/^#       FUZZ_CC/p' "${BASH_SOURCE[0]}" | sed 's/^#       //'
        exit 2
        ;;
esac
