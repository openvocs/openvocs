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
#       This file is part of the openvocs project. https://openvocs.org
#
#       ------------------------------------------------------------------------
#
#       Tests scripts/ci.sh itself: how it judges test programs which fail,
#       leak or hang, and JS tests which do not run to their end. In a
#       temporary tree, with programs which only print what such ones print.
#       Run by scripts/ci.sh lint, by hand: scripts/test_ci.sh
#
#       ------------------------------------------------------------------------

set -u

# (those of the CI, or of the pre-push hook, which run this)
unset CI CI_CHECKOUT_RIGHTS CI_BUILDS_DIR

SOURCE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TMP="$(mktemp -d "${TMPDIR:-/tmp}/ov_test_ci.XXXXXX")"
trap 'rm -rf "$TMP"' EXIT

failed=0

LEAK="==1==ERROR: LeakSanitizer: detected memory leaks"

mkdir -p "$TMP/scripts" "$TMP/bin"
cp "$SOURCE/ci.sh" "$TMP/scripts/ci.sh"
: > "$TMP/env.sh"
: > "$TMP/scripts/ci_known_failures.txt"
printf 'all:\n\t@:\nprint-OV_BUILD_KIND:\n\t@echo "OV_BUILD_KIND = test"\n' \
    > "$TMP/makefile"

# program NAME: a test program with the script of stdin
function program() {
    local RUN="$TMP/build/test/lib/$1.run"
    mkdir -p "$TMP/build/test/lib"
    { echo '#!/usr/bin/env bash'; cat; } > "$RUN"
    chmod 0755 "$RUN"
}

# check WHAT EXIT_CODE PATTERN: ci.sh asan ends with it, prints PATTERN
function check() {

    local WHAT="$1" EXPECTED="$2" PATTERN="$3" RC=0

    echo asan > "$TMP/build/.ci_step"
    CI_JOBS=2 CI_TEST_TIMEOUT=2 CI_KILL_AFTER=1 CI_STRICT_FLAKY=0 CI='' \
        bash "$TMP/scripts/ci.sh" asan > "$TMP/log" 2>&1 || RC=1

    if [ "$RC" != "$EXPECTED" ] || ! grep -q -- "$PATTERN" "$TMP/log"; then
        echo "[TEST   ] FAIL: ci.sh: $WHAT (exit code $RC)" >&2
        sed 's/^/          /' "$TMP/log" >&2
        failed=1
    fi
    rm -rf "$TMP/build"
}

program passes <<< 'exit 0'
check "a test which passes" 0 "1 passed, 0 failed"

program killer <<< 'kill -KILL "$(ps -o ppid= -p "$PPID" | tr -d " ")"; exit 0'
for NAME in one two three four five; do program "$NAME" <<< 'exit 1'; done
check "a shell of xargs is killed, tests do not run" 1 "the others did not run"

program skips <<< 'printf "\t[SKIP] \ttest_x no multicast here\n"; exit 0'
check "a test which skips is named" 0 "test_x no multicast here"

# Each suite of test/fuzz is in the matrix of both jobs: one in no list is
# fuzzed by nobody, and nothing tells
for JOB in fuzz fuzz-long; do
    LISTED="$(awk -v job="$JOB:" '
        /^[^ #]/ { within = ($1 == job) }
        within && !/^ *#/' "$SOURCE/../.gitlab-ci.yml")"
    for SUITE in "$SOURCE"/../test/fuzz/*/; do
        SUITE="$(basename "$SUITE")"
        if ! grep -qE "(^|[ \"])$SUITE([ \"]|\$)" <<< "$LISTED"; then
            echo "[TEST   ] FAIL: test/fuzz/$SUITE is not in the job $JOB of .gitlab-ci.yml" >&2
            failed=1
        fi
    done
done

# The job publish needs each job of the pipeline of a tag, else it puts packages to
# the registry while a test still runs, or after it failed. Not those of the
# schedule, coverage (of coverage-report) and package (package-release for a tag)
JOBS="$(sed -n 's/^\([a-z][a-z-]*\):$/\1/p' "$SOURCE/../.gitlab-ci.yml" |
    grep -vxE 'workflow|stages|variables|default')"
NEEDED="$(awk '/^[^ #]/ { within = ($1 == "publish:") }
    within && $1 == "-" && $2 == "job:" { print $3 }' "$SOURCE/../.gitlab-ci.yml")"
for JOB in $JOBS; do
    case "$JOB" in
        soak | soak-release | fault | fuzz-long | coverage | package | publish) continue ;;
    esac
    if ! grep -qxF -- "$JOB" <<< "$NEEDED"; then
        echo "[TEST   ] FAIL: the job publish of .gitlab-ci.yml does not need $JOB" >&2
        failed=1
    fi
done
[ "$(wc -w <<< "$JOBS")" -gt 15 ] || {
    echo "[TEST   ] FAIL: the jobs of .gitlab-ci.yml are not found" >&2
    failed=1
}

# The jobs remove the checkouts of others which are older than -mmin: a job which
# may take longer (soak-release) has to touch its own, or the job it extends does
SHORT="$(awk '
    /^[^ #]/ { job = $1; sub(/:$/, "", job) }
    /^ *#/ { next }
    match($0, /-mmin [+][0-9]+/) { limit = substr($0, RSTART + 7, RLENGTH - 7) + 0 }
    $1 == "extends:" { base[job] = $2 }
    $1 == "timeout:" && !/: [0-9]+ (hour|minute)s?$/ { print job " (timeout not read)" }
    $1 == "timeout:" { minutes[job] = $2 * ($3 ~ /^hour/ ? 60 : 1) }
    /touch "[$]CI_BUILDS_DIR.*[$]CI_JOB_ID"/ { touched[job] = 1 }
    END {
        if (!limit) print "(no limit found)"
        for (job in minutes)
            if ((minutes[job] >= limit) && !touched[job] && !touched[base[job]])
                print job
    }' "$SOURCE/../.gitlab-ci.yml")"
[ -z "$SHORT" ] || {
    echo "[TEST   ] FAIL: other jobs remove the checkout while it runs: $SHORT" >&2
    failed=1
}

# ci.sh abi without a baseline: one is made, and the build is compared with it
printf 'all:\n\t@:\nprint-OV_BUILD_KIND:\n\t@echo "OV_BUILD_KIND = test"\nprint-OV_VERSION:\n\t@echo "OV_VERSION = $(VERSION)"\n' \
    > "$TMP/makefile"
cp "$SOURCE/lts_line.sh" "$TMP/scripts/lts_line.sh"
mkdir "$TMP/abi"
echo 4.8 > "$TMP/abi/lts_lines"
for NAME in test_abi test_module_line; do
    printf '#!/bin/sh\nexit 0\n' > "$TMP/scripts/$NAME.sh"
done
cat > "$TMP/scripts/check_abi.sh" << EOF_SH
#!/usr/bin/env bash
echo "\$*" >> "$TMP/abi_calls"
! grep -qx -- "\$1" "$TMP/abi_fails"
EOF_SH
chmod 0755 "$TMP"/scripts/*.sh

# abi_step WHAT EXIT_CODE VERSION FAILS CALLS: which command of check_abi.sh fails,
# and what was called: command and baseline
function abi_step() {

    local RC=0 CALLS

    echo "$4" > "$TMP/abi_fails"
    : > "$TMP/abi_calls"
    mkdir -p "$TMP/build"
    echo plain > "$TMP/build/.ci_step"
    CI=true VERSION="$3" bash "$TMP/scripts/ci.sh" abi > "$TMP/log" 2>&1 || RC=1
    CALLS="$(sed -E 's,^([a-z]+) .*--baseline-dir [^ ]*/ov_test_ci\.[^/]*/([^ ]+).*,\1:\2,' \
        "$TMP/abi_calls" | tr '\n' ' ')"
    if [ "$RC" != "$2" ] || [ "$CALLS" != "$5" ]; then
        echo "[TEST   ] FAIL: ci.sh abi: $1 (exit code $RC): $CALLS" >&2
        sed 's/^/          /' "$TMP/log" >&2
        failed=1
    fi
}
abi_step "no baseline" 0 4.7.0 none \
    "baseline:build/ci/abi_try check:build/ci/abi_try check:abi "
grep "abi_try" "$TMP/abi_calls" | grep -v -- "--require-baseline" && {
    echo "[TEST   ] FAIL: ci.sh abi: a baseline without types is enough" >&2
    failed=1
}
abi_step "a baseline which cannot be made" 1 4.7.0 baseline \
    "baseline:build/ci/abi_try "
abi_step "the build differs from its own baseline" 1 4.7.0 check \
    "baseline:build/ci/abi_try check:build/ci/abi_try "
abi_step "the .0 release of an LTS line: for the artifacts" 0 4.8.0 none \
    "baseline:build/ci/abi check:build/ci/abi check:abi "
abi_step "a patch release of an LTS line gets no baseline" 0 4.8.1 none "check:abi "
mkdir "$TMP/abi/$(uname -m)"
: > "$TMP/abi/$(uname -m)/BASELINE"
abi_step "a baseline which is committed" 0 4.8.0 none "check:abi "
rm -rf "$TMP/build"

program leaks <<< "echo '$LEAK'; exit 23"
check "a leak in a test which passes" 1 "\[NEW    \] SANITIZER lib/leaks"

# (each of these passes when it is run again)
program leaks_once <<< "[ -e '$TMP/build/again' ] && exit 0
touch '$TMP/build/again'; echo '$LEAK'; exit 23"
check "a leak in a test which passes is not run again" 1 \
    "\[NEW    \] SANITIZER lib/leaks_once"

program flaky <<< "[ -e '$TMP/build/again' ] && exit 0
touch '$TMP/build/again'
printf '\t[ERROR]\tf line:1 errno:NONE message: \n'; echo '$LEAK'; exit 23"
check "a failed check which leaks, passes alone" 0 \
    "1 flaky .*: lib/flaky (FAIL+LEAK)"

program crash_once <<< "[ -e '$TMP/build/again' ] && exit 0
touch '$TMP/build/again'; kill -SEGV \$\$"
check "a test which dies by a signal once" 1 "\[NEW    \] SIGSEGV lib/crash_once"

program killed_once <<< "[ -e '$TMP/build/again' ] && exit 0
touch '$TMP/build/again'; kill -KILL \$\$"
check "a test which is killed before its time is up" 1 \
    "\[NEW    \] SIGKILL lib/killed_once"

program fails <<< "printf '\t[FAIL]\tf line:1 errno:NONE message: \n'
echo '$LEAK'; exit 23"
check "a failed check which leaks, each time" 1 "\[NEW    \] FAIL+LEAK lib/fails"

program asan <<< "[ -e '$TMP/build/again' ] && exit 0
touch '$TMP/build/again'
printf '\t[ERROR]\tf line:1 errno:NONE message: \n'
echo '==1==ERROR: AddressSanitizer: heap-use-after-free'; echo '$LEAK'; exit 1"
check "another finding next to a failed check and a leak" 1 \
    "\[NEW    \] SANITIZER lib/asan"

if command -v timeout > /dev/null 2>&1 || command -v gtimeout > /dev/null 2>&1; then
    # (twice: next to the others, and alone)
    program hangs <<< "trap '' TERM; for _ in \$(seq 100); do sleep 0.2; done; exit 0"
    SECONDS=0
    check "a test which ignores SIGTERM" 1 "\[NEW    \] TIMEOUT lib/hangs"
    if [ "$SECONDS" -ge 20 ]; then
        echo "[TEST   ] FAIL: ci.sh: a test which ignores SIGTERM is not killed" >&2
        failed=1
    fi
fi

#-------------------------------------------------------------------------------

# the rights of the checkout: ci.sh rights

# rights WHAT RIGHTS CI MODE...: of a file, a directory, and the checkout
function rights() {

    local WHAT="$1" RIGHTS="$2" SET_CI="$3" FILE GOT=""

    chmod 0777 "$TMP" "$TMP/open" && chmod 0666 "$TMP/open/file"
    CI_CHECKOUT_RIGHTS="$RIGHTS" CI="$SET_CI" bash "$TMP/scripts/ci.sh" rights
    for FILE in "$TMP/open/file" "$TMP/open" "$TMP"; do
        GOT="$GOT $(stat -c %a "$FILE" 2> /dev/null || stat -f %Lp "$FILE")"
    done
    if [ "$GOT" != " $4 $5 $6" ]; then
        echo "[TEST   ] FAIL: ci.sh: $WHAT:$GOT" >&2
        failed=1
    fi
}

mkdir "$TMP/open"
: > "$TMP/open/file"
rights "the checkout of a runner (umask 0)" "" true 644 755 755
rights "nothing is changed by hand" "" "" 666 777 777
rights "open: closed for others, writable within" open "" 666 777 700
rights "open, in the CI" open true 666 777 700
chmod 0700 "$TMP"

#-------------------------------------------------------------------------------

# fault_inject.py: a test which does not end takes along what it started
printf '#!/bin/sh\nsleep 60 &\necho $! > "$OUT"\nwait\n' > "$TMP/starts"
chmod 0755 "$TMP/starts"
if ! OUT="$TMP/pid" python3 -B - "$SOURCE" "$TMP/starts" << 'EOF_PY'
import os, sys, time
sys.path.insert(0, sys.argv[1])
import fault_inject

started = time.time()
if fault_inject.run_test(sys.argv[2], dict(os.environ), 3) != "timeout":
    sys.exit("no timeout")
with open(os.environ["OUT"]) as f:
    pid = int(f.read())
while time.time() < started + 13:
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        sys.exit(0)
    time.sleep(0.1)
os.kill(pid, 9)
sys.exit("the child of a test which was killed runs on")
EOF_PY
then
    echo "[TEST   ] FAIL: fault_inject.py: a test which does not end" >&2
    failed=1
fi

#-------------------------------------------------------------------------------

# fault_inject.py: a test which fails without a failed allocation was not looked at
printf '#!/bin/sh\nexit 127\n' > "$TMP/fails"
chmod 0755 "$TMP/fails"
if python3 -B "$SOURCE/fault_inject.py" --out "$TMP/fault" "$TMP/fails" \
        > "$TMP/log" 2>&1 || ! grep -q "not looked at: .*exit code 127" "$TMP/log"; then
    echo "[TEST   ] FAIL: fault_inject.py: a test which does not run" >&2
    sed 's/^/          /' "$TMP/log" >&2
    failed=1
fi

#-------------------------------------------------------------------------------

# fault_inject.py: a crash within a function of the test is none of the code under
# test, also if gcc made a variant of the function
if ! python3 -B - "$SOURCE" "$TMP/crash" << 'EOF_PY'
import sys
sys.path.insert(0, sys.argv[1])
import fault_inject

def crash_of(symbol):
    with open(sys.argv[2], "w") as f:
        f.write("[ov_fault] CRASH signal 11\n"
                "0   ov_fault_alloc.so  0x7f01 ? + 0\n"
                "1   libc.so.6          0x7f02 ? + 0\n"
                "2   ov_x_test.run      0x5501 %s + 0\n"
                "3   ov_x_test.run      0x5502 test_x + 0\n" % symbol)
    return fault_inject.crashed_in_test(sys.argv[2], {"helper"})

for name in ("helper", "helper.constprop.0", "helper.cold", "test_x.part.0"):
    if not crash_of(name):
        sys.exit("a crash in %s of the test is a finding" % name)
for name in ("ov_x_create", "ov_x_create.constprop.0", "helper_of_lib", "?"):
    if crash_of(name):
        sys.exit("a crash in %s is no finding" % name)
EOF_PY
then
    echo "[TEST   ] FAIL: fault_inject.py: crashes in the test itself" >&2
    failed=1
fi

#-------------------------------------------------------------------------------

# ci_docker.sh: the containers have no .git, they get the time of the commit
printf '#!/bin/sh\necho "$@" >> "%s/engine"\n' "$TMP" > "$TMP/engine.sh"
chmod 0755 "$TMP/engine.sh"
cp "$SOURCE/ci_docker.sh" "$TMP/scripts/ci_docker.sh"
SOURCE_DATE_EPOCH=1234567890 CI_ENGINE="$TMP/engine.sh" CI_STEPS=package \
    bash "$TMP/scripts/ci_docker.sh" test:1 > "$TMP/log" 2>&1
if ! grep -q "^run .*-e SOURCE_DATE_EPOCH=1234567890 " "$TMP/engine"; then
    echo "[TEST   ] FAIL: ci_docker.sh: no SOURCE_DATE_EPOCH for the package" >&2
    failed=1
fi
rm -rf "$TMP/build"

#-------------------------------------------------------------------------------

# js, with a jsc which prints what a run prints (and no node)
mkdir -p "$TMP/test/js"
: > "$TMP/test/js/voice_client_test.mjs"
for t in bash cat dirname find grep mkdir rm sed tail uname; do
    ln -s "$(command -v "$t")" "$TMP/bin/$t"
done

# check_js WHAT EXIT_CODE JSC_EXIT_CODE OUTPUT
function check_js() {

    local RC=0

    printf '#!%s\nprintf "%%b" "%s"\nexit %s\n' "$(command -v bash)" "$4" "$3" \
        > "$TMP/bin/jsc"
    chmod 0755 "$TMP/bin/jsc"
    PATH="$TMP/bin" "$TMP/bin/bash" "$TMP/scripts/ci.sh" js > "$TMP/log" 2>&1 || RC=1

    if [ "$RC" != "$2" ]; then
        echo "[TEST   ] FAIL: ci.sh js: $1 (exit code $RC)" >&2
        sed 's/^/          /' "$TMP/log" >&2
        failed=1
    fi
}

check_js "all passed" 0 0 'PASS: a\nJS tests: 2/2 passed\n'
check_js "a test never settles" 1 0 'PASS: a\n'
check_js "one failed" 1 0 'JS tests: 1/2 passed\n'
check_js "no test" 1 0 'JS tests: 0/0 passed\n'
check_js "all passed, but it crashed" 1 3 'JS tests: 2/2 passed\n'

[ "$failed" = 0 ] && echo "[TEST   ] PASS: ci.sh: flaky, crashing, leaking and hanging tests, JS tests, rights"
exit "$failed"
