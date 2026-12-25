#!/usr/bin/env bash
#
#       ------------------------------------------------------------------------
#
#       Copyright (c) 2026 Spacecomms GmbH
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
#       Tests scripts/check_support.sh. Run by scripts/ci.sh lint-scripts.
#
#       ------------------------------------------------------------------------

set -euo pipefail

SOURCE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TMP="$(mktemp -d "${TMPDIR:-/tmp}/ov_test_support.XXXXXX")"
trap 'rm -rf -- "${TMP:?}"' EXIT

REPO="$TMP/repo"
PLUGIN_H="$REPO/src/lib/ov_app/include/ov_app_plugin.h"
export OV_SUPPORT_ROOT="$REPO"
mkdir -p "$REPO/makefiles" "$REPO/abi/x86_64" "$(dirname "$PLUGIN_H")"
git -C "$TMP" init -q repo
git -C "$REPO" config user.name test
git -C "$REPO" config user.email test@example.com
git -C "$REPO" config commit.gpgsign false
git -C "$REPO" config tag.gpgsign false

function version() {
    printf 'OV_VERSION_MAJOR      := %s\nOV_VERSION_MINOR      := %s\nOV_VERSION_PATCH      := %s\n' \
        "$1" "$2" "$3" > "$REPO/makefiles/makefile_version.mk"
}

RELEASE='## Version 4.8.0 - 2030-01-01\n\n### ADDED\n\n- a'

# changelog SECTION: before the one of 4.8.0
function changelog() {
    printf '# Changelog\n\n%b\n\n%b\n' "$1" "$RELEASE" > "$REPO/changelog.md"
}

function commit() {
    git -C "$REPO" add -A
    git -C "$REPO" commit -q -m "$1"
}

failed=0

# check EXIT_CODE WHAT [BRANCH [BASE]]
function check() {
    local RC=0
    bash "$SOURCE/check_support.sh" "${3:-support/4.8}" "${4:-}" \
        > "$TMP/log" 2>&1 || RC=$?
    if [ "$RC" != "$1" ]; then
        echo "[TEST   ] FAIL: check_support.sh: $2 (exit code $RC)" >&2
        cat "$TMP/log" >&2
        failed=1
    fi
}

echo 4.8 > "$REPO/abi/lts_lines"
echo one > "$REPO/abi/x86_64/BASELINE"
echo "#define OV_APP_PLUGIN_VERSION 4" > "$PLUGIN_H"
version 4 8 0
printf '# Changelog\n\n%b\n' "$RELEASE" > "$REPO/changelog.md"
commit "Release 4.8.0"
git -C "$REPO" tag v4.8.0
check 0 "the .0 release"
check 1 "another line" support/4.9
check 1 "no name of a line" support/x

changelog '## Unreleased\n\n### FIXED\n\n- b'
check 0 "a fix"
changelog '## Unreleased\n\n### FIXED'
check 1 "no entry"
changelog '## Unreleased\n\n### ADDED\n\n- b'
check 1 "a feature"
changelog '## Version 4.8.1 - 2030-02-01\n\n### FIXED\n\n- b'
check 1 "the changelog is of another version"
version 4 8 1
check 0 "a patch release"
version 4 9 0
check 1 "the version is of another line"
version 4 8 1
echo "# none" > "$REPO/abi/lts_lines"
check 1 "the line is not in abi/lts_lines"
echo 4.8 > "$REPO/abi/lts_lines"
echo two > "$REPO/abi/x86_64/BASELINE"
check 1 "another baseline"
git -C "$REPO" tag -d v4.8.0 > /dev/null
check 1 "another baseline, and no tag to compare it with"
echo one > "$REPO/abi/x86_64/BASELINE"
commit "Release 4.8.1"
git clone -q "$REPO" "$TMP/origin"
git -C "$TMP/origin" tag v4.8.0 "$(git -C "$REPO" log --format=%H \
    --grep='^Release 4.8.0$' | head -n 1)"
git -C "$REPO" remote add origin "$TMP/origin"
check 0 "the tag is fetched"

BASE="$(git -C "$REPO" rev-parse HEAD)"
echo "int a;" > "$REPO/src/a.c"
commit "no entry"
check 1 "a change of src/ without an entry" support/4.8 "$BASE"
changelog '## Unreleased\n\n### FIXED\n\n- c'
commit "entry"
check 0 "a change of src/ with an entry" support/4.8 "$BASE"
echo "#define OV_APP_PLUGIN_VERSION 5" > "$PLUGIN_H"
commit "plugin"
check 1 "another version of the plugins" support/4.8 "$BASE"
check 1 "a base nobody has" support/4.8 \
    0123456789012345678901234567890123456789

# the clone of a job: the last commit only, the base is fetched
git -C "$REPO" push -q origin HEAD:refs/heads/line
git -C "$TMP/origin" config uploadpack.allowAnySHA1InWant true
git clone -q --depth 1 --no-tags --branch line "file://$TMP/origin" "$TMP/shallow"
git -C "$TMP/shallow" fetch -q --depth 1 origin tag v4.8.0
export OV_SUPPORT_ROOT="$TMP/shallow"
check 1 "a base which is not in the clone, another version of the plugins" \
    support/4.8 "$BASE"
grep -q "OV_APP_PLUGIN_VERSION changed" "$TMP/log" || {
    echo "[TEST   ] FAIL: check_support.sh: the base was not fetched" >&2
    failed=1
}

[ "$failed" -eq 0 ] || exit 1
echo "[TEST   ] PASS: check_support.sh: what a commit of support/<line> has to keep"
