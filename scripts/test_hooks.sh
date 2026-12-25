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
#       Tests scripts/hooks/pre-push: what it runs, what it does if a tool is
#       missing or crashes, and two pushes at the same time. In a temporary
#       repository whose scripts/ci.sh only notes its calls. Run by
#       scripts/ci.sh lint, by hand: scripts/test_hooks.sh
#
#       ------------------------------------------------------------------------

set -u

SOURCE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TMP="$(mktemp -d "${TMPDIR:-/tmp}/ov_test_hooks.XXXXXX")"
trap 'rm -rf "$TMP"' EXIT

failed=0

# this may run within a hook, and with the environment of one
unset OV_PRE_PUSH OV_PRE_PUSH_DOXYGEN OV_PRE_PUSH_CLANG_TIDY OV_PRE_PUSH_WAIT \
    CI_CHECKOUT_RIGHTS
# shellcheck disable=SC2046
unset $(git rev-parse --local-env-vars)
export GIT_CONFIG_GLOBAL=/dev/null GIT_CONFIG_SYSTEM=/dev/null

REPO="$TMP/repo"
CALLS="$TMP/calls"
LOCK="$REPO/.git/ov-pre-push.lock"
export CALLS

mkdir -p "$TMP/bin" "$REPO/scripts"
git -C "$REPO" init -q

# ends as $TMP/<step> says, one exit code for each call (0 without it)
cat > "$REPO/scripts/ci.sh" << 'EOF_CI'
#!/usr/bin/env bash
case "" in
    lint-scripts) ;;
esac
echo "$1 $(git rev-parse HEAD) ${CI_CHECKOUT_RIGHTS:-} stdin=$(cat | wc -c | tr -d ' ')" >> "$CALLS"
codes="$(dirname "$CALLS")/$1"
[ -s "$codes" ] || exit 0
code="$(head -n 1 "$codes")"
sed 1d "$codes" > "$codes.new" && mv "$codes.new" "$codes"
[ "$code" -gt 128 ] && kill -"$((code - 128))" $$
exit "$code"
EOF_CI
chmod 0755 "$REPO/scripts/ci.sh"

function commit() {
    git -C "$REPO" add -A
    git -C "$REPO" -c user.name=t -c user.email=t@localhost \
        commit -q --allow-empty --no-verify -m "$1"
    git -C "$REPO" rev-parse HEAD
}
FIRST="$(commit first)"
SECOND="$(commit second)"
ZERO="0000000000000000000000000000000000000000"

# the tools of the CI, by their versions
for t in node clang cppcheck shellcheck; do
    printf '#!/bin/sh\nexit 0\n' > "$TMP/bin/$t"
done
printf '#!/bin/sh\necho 1.9.8\n' > "$TMP/bin/doxygen"
printf '#!/bin/sh\necho "Ubuntu LLVM version 18.1.3"\n' > "$TMP/bin/clang-tidy"
chmod 0755 "$TMP/bin"/*

# check WHAT EXIT_CODE CALLS PATTERN: push both commits (or REFS), the steps run
# are CALLS, and PATTERN is told
REFS="refs/heads/a $FIRST refs/heads/a $ZERO
refs/heads/b $SECOND refs/heads/b $ZERO"

function check() {

    local RC=0 RAN

    : > "$CALLS"
    (cd "$REPO" && printf '%s\n' "$REFS" | PATH="$TMP/bin:$PATH" \
        bash "$SOURCE/hooks/pre-push" origin url) > "$TMP/log" 2>&1 || RC=$?
    RAN="$(cut -d' ' -f1 "$CALLS" | tr '\n' ' ')"

    if [ "$RC" != "$2" ] || [ "$RAN" != "$3" ] || ! grep -q -- "$4" "$TMP/log"; then
        echo "[TEST   ] FAIL: pre-push: $1 (exit code $RC, ran: $RAN)" >&2
        sed 's/^/          /' "$TMP/log" >&2
        failed=1
    fi
    if [ "$1" != "${1#locked}" ]; then return; fi
    if [ -e "$LOCK" ]; then
        echo "[TEST   ] FAIL: pre-push: $1: the lock is left" >&2
        failed=1
    fi
    rm -f "$TMP"/plain "$TMP"/js "$TMP"/doc "$TMP"/lint
}

ALL="plain js doc lint "

check "each commit" 0 "$ALL$ALL" "plain for b"
if [ "$(grep -c "^[a-z]* $FIRST open stdin=0\$" "$CALLS")" != 4 ] ||
    [ "$(grep -c "^[a-z]* $SECOND open stdin=0\$" "$CALLS")" != 4 ]; then
    echo "[TEST   ] FAIL: pre-push: the commit, its rights or stdin:" >&2
    sed 's/^/          /' "$CALLS" >&2
    failed=1
fi

REFS="refs/heads/a $FIRST refs/heads/a $ZERO"
echo 1 > "$TMP/plain"
check "a test which fails" 1 "plain " "FAILS scripts/ci.sh plain, not pushed"
echo 1 > "$TMP/lint"
check "a finding of lint" 1 "$ALL" "FAILS scripts/ci.sh lint, not pushed"
echo 138 > "$TMP/doc"
check "doxygen crashes once" 0 "plain js doc doc lint " "a crash, no finding"
printf '138\n1\n' > "$TMP/doc"
check "it crashes, and has a finding then" 1 "plain js doc doc " "FAILS scripts/ci.sh doc"
printf '138\n138\n' > "$TMP/doc"
check "it crashes twice" 0 "plain js doc doc lint " "WARNING: scripts/ci.sh doc crashed twice"
printf '139\n139\n' > "$TMP/plain"
check "the tests crash twice" 1 "plain plain " "FAILS scripts/ci.sh plain"

printf '#!/bin/sh\necho "LLVM version 21.1.0"\n' > "$TMP/bin/clang-tidy"
check "another clang-tidy" 0 "plain js doc lint-scripts " \
    "clang-tidy 21, the CI has 18.*: scripts/ci.sh lint skipped but"
printf '#!/bin/sh\necho 1.18.0\n' > "$TMP/bin/doxygen"
check "another doxygen" 0 "plain js lint-scripts " \
    "doxygen 1.18, the CI has 1.9 .*scripts/ci.sh doc skipped"

# a push which runs, one which is gone, one which died before it wrote its pid
sleep 60 &
OTHER=$!
mkdir "$LOCK" && echo "$OTHER" > "$LOCK/pid"
export OV_PRE_PUSH_WAIT=1
check "locked by another push" 1 "" "another push (process $OTHER) still runs"
kill "$OTHER"
wait "$OTHER" 2> /dev/null
export OV_PRE_PUSH_WAIT=30
check "the other one is gone" 0 "plain js lint-scripts " "which is gone ($OTHER)"
mkdir "$LOCK"
check "a lock without a pid" 0 "plain js lint-scripts " "which is gone (no pid)"

[ "$failed" = 0 ] && echo "[TEST   ] PASS: pre-push: steps, crashes, two pushes"
exit "$failed"
